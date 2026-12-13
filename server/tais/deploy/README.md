# TAIS shared recorder on Lightsail

Target Ubuntu 24.04 amd64. Keep one durable FAA subscription per TRACON.
Only one instance of `tais-shared.service` may consume these queues. Never
start the single-queue unit, a parallel Java service or a manual Go consumer
against them. Spool locks cannot protect against a second consumer using
another directory or host.

## Preflight while Java is running

Work from `server/tais`. Keep the existing account `stars-tais`, persistent
spools below `/var/lib/tais-shared/`, Java runtime, AWS CLI v2 and
`/opt/stars/tais-shared.jar`. Leave these files in place.

- `/etc/stars/tais-shared.env` supplies TAIS_BUCKET, AWS_REGION, TAIS_VPN,
  TAIS_JMS_URL, SCDS_USERNAME, SCDS_PASSWORD and named overrides.
- `/etc/stars/tais-queues.json` contains distinct queue names and absolute
  existing spool directories. Each entry can select jmsUrlEnv, vpnEnv,
  usernameEnv and passwordEnv independently. Verify each resolved path
  stays under the writable tree and is writable by stars-tais.
- `/etc/stars/awscredentials` stays root-only. The unit uses
  `LoadCredential=aws:/etc/stars/awscredentials`,
  `AWS_SHARED_CREDENTIALS_FILE=%d/aws` and `AWS_EC2_METADATA_DISABLED=true`.
  Both drains use the same LoadCredential and metadata settings, resolving
  the credential through `$CREDENTIALS_DIRECTORY/aws` inside the transient
  unit. Avoid conflicting environment overrides. The existing identity
  needs s3:PutObject and s3:GetObject on `arn:aws:s3:::BUCKET/tais/v1/*`.
  No bucket, retention or policy changes are part of cutover.

Confirm the assigned **compressed TLS** port with the provider. The SDK
uses Solace transport compression level 1 (SESSION_COMPRESSION_LEVEL),
independent of archive compression. smfs:// and tcps:// hosts, including
comma-separated lists, use TLS 1.2 minimum with chain, expiry and hostname
checks. The trust directory defaults to /etc/ssl/certs with optional
TAIS_TRUST_STORE override. See [FAA SCDS guidance §3.1.3](https://www.faa.gov/sites/faa.gov/files/air_traffic/technology/swim/governance/SCDS-Guideline-Document_v1.1_09.11.2024#page=7).

Build natively on a matching Ubuntu builder with Go 1.25+, build-essential
and cgo. Avoid compiling on a busy recorder. The pinned Solace SDK bundles
the native client and DataDog/zstd builds its C encoder. Check the target
for glibc, OpenSSL 3 (libssl3t64) and ca-certificates. OpenSSL can be
loaded dynamically, so ldd alone does not establish TLS compatibility.
On the Ubuntu 24.04 amd64 Actions runner, ldd resolved libc.so.6 and
libm.so.6 via /lib64/ld-linux-x86-64.so.2. The unit passed systemd-analyze
verify. With disposable credentials it recovered an open journal, signed
a loopback S3 upload, verified HEAD and negotiated TLS 1.3 twice after a
forced disconnect. This checks the sandbox without authenticating to FAA.

```sh
test "$(dpkg --print-architecture)" = amd64
go mod verify
go test -race ./...
go vet ./...
CGO_ENABLED=1 go build -trimpath -o /tmp/tais .
file /tmp/tais
ldd /tmp/tais
sha256sum /tmp/tais
```

Transfer the verified binary to the instance, compare the SHA-256, then
run the following from the matching checkout. Stop on any error. Review
the current unit and drop-ins locally without copying secrets into logs.
The commands assume the Java fragment is /etc/systemd/system/tais-shared.service
and the unit is enabled. Resolve conflicting ExecStart, credential or
sandbox overrides before proceeding. Use the actual original enablement
state when restoring. The unit allows writes under /var/lib/tais-shared,
uses private temporary directories and hides home directories.

```sh
systemctl show tais-shared -p FragmentPath -p DropInPaths -p UnitFileState -p User
sudo -u stars-tais test -r /etc/stars/tais-queues.json
sudo test -r /opt/stars/tais-shared.jar
sudo test -r /etc/stars/awscredentials
df -h /var/lib/tais-shared
sudo install -m 0755 /tmp/tais /opt/stars/tais
sudo systemd-analyze verify deploy/tais-shared.service
sudo install -d -m 0700 /root/tais-java-backup
sudo test ! -e /root/tais-java-backup/tais-shared.service
sudo cp -a /etc/systemd/system/tais-shared.service /root/tais-java-backup/
```

## Staged handover

1. Record queue depth, redelivery rate, latest verified keys and disk space.
   Confirm that broker retention and quotas can absorb the outage for **all**
   queues. Prefer a separate staging subscription for prolonged tests. For
   a production canary choose a short observation period inside the backlog
   budget. If the budget cannot cover a canary, use a separate test queue
   before scheduling the handover.
2. Disable automatic boot activation temporarily. Stop Java, confirm zero
   consumers on each queue at the broker and drain with the outgoing JAR.
   Wait for success. An interrupted PUT may already have committed, and
   recompression by another encoder can produce a different digest.

```sh
sudo systemctl disable --now tais-shared.service
systemctl show tais-shared -p ActiveState -p MainPID  # inactive, 0
sudo deploy/drain java
sudo find /var/lib/tais-shared -type f \( -name '*.open' -o -name '*.ready*' \) -print
```

3. Require an empty pending-file list. Run the Go offline check on the
   empty spools. Both drain commands run as stars-tais, take spool locks
   and never connect to Solace. Empty drains cannot prove S3 permissions.
   Create a temporary one-entry copy of the JSON for a canary. This example
   selects the first queue. Keep the original file unchanged.

```sh
sudo deploy/drain go
sudo install -m 0644 deploy/tais-shared.service /etc/systemd/system/
sudo install -d -m 0755 /run/systemd/system/tais-shared.service.d
sudo python3 - <<'PY'
import json, os
os.umask(0o077)
with open('/etc/stars/tais-queues.json') as src, open('/run/tais-canary.json', 'x') as out:
    json.dump([json.load(src)[0]], out)
PY
sudo chown stars-tais /run/tais-canary.json
printf '%s\n' '[Service]' 'ExecStart=' 'ExecStart=/opt/stars/tais --queues /run/tais-canary.json' |
  sudo tee /run/systemd/system/tais-shared.service.d/99-canary.conf
sudo systemctl daemon-reload
systemctl show tais-shared -p ExecStart
sudo systemctl start tais-shared
sudo journalctl -u tais-shared --since '5 minutes ago'
```

4. Verify exactly one intended consumer, advancing ACKs, plausible payload
   volume and no retry loop. Watch the other queues' backlog. If there is
   room, observe a verified upload at rollover. Otherwise stop promptly and
   verify the sealed part during drain. On failure follow rollback below.
5. Stop the canary, confirm the flow has closed and drain Go using the
   original full queue file. Remove only the temporary override. Verify
   the effective ExecStart points at /etc/stars/tais-queues.json.

```sh
sudo systemctl stop tais-shared
sudo deploy/drain go
sudo rm -f /run/systemd/system/tais-shared.service.d/99-canary.conf /run/tais-canary.json
sudo systemctl daemon-reload
systemctl show tais-shared -p ExecStart
sudo systemctl enable --now tais-shared
sudo journalctl -fu tais-shared
```

Verify one attached flow per queue, decreasing backlog, and matching S3
checksums after at least two full five-minute windows. Check playback across
both transitions. With a separate read identity inspect a logged object.

```sh
aws s3api head-object --bucket "$TAIS_BUCKET" --key "$KEY" --checksum-mode ENABLED
aws s3 cp "s3://$TAIS_BUCKET/$KEY" - | zstd -t
```

## Rollback from either Go stage

Stop Go and verify no remaining consumers. If the unit failed, clear the
failed state after stopping it with `sudo systemctl reset-failed tais-shared`. Require a successful **Go** drain and no
pending files before restoring Java. Never run either drain while a recorder
is active. On any drain failure preserve all files, fix the cause and retry
the same drain. Do not start the other encoder on a pending spool.

```sh
sudo systemctl disable --now tais-shared.service
systemctl show tais-shared -p ActiveState -p MainPID
sudo deploy/drain go
sudo find /var/lib/tais-shared -type f \( -name '*.open' -o -name '*.ready*' \) -print
# Continue only if empty
sudo rm -f /run/systemd/system/tais-shared.service.d/99-canary.conf /run/tais-canary.json
sudo cp -a /root/tais-java-backup/tais-shared.service /etc/systemd/system/
sudo systemctl daemon-reload
systemctl show tais-shared -p ExecStart
sudo systemctl enable --now tais-shared
sudo journalctl -fu tais-shared
```

Confirm /opt/stars/tais-shared.jar is running, queues are draining and
verified objects resume. Preserve all existing archive keys.

## Receiver audit and monitoring

Solace JMS SolMessage reads the application ID and sender timestamp.
JMSDecoder copies the broker redelivery flag. The Go v1.10.1 SDK reads
the same fields with GetApplicationMessageID, GetSenderTimestamp (Unix
milliseconds) and IsRedelivered. Missing IDs remain null and absent sender
times zero. receivedAt is the callback's UTC receipt time. JMS text and
binary bodies use text and base64 respectively. Confirm actual provider
messages during canary, especially IDs, facility routing and timestamps.

Java requested a four-message receive window. The pinned Go persistent
receiver exposes no equivalent setting. Its underlying C flow defaults to
255 in transit and the SDK stops/resumes at 50/40 queued deliveries.
Additional in-flight messages can still arrive. The application handoff is
unbuffered. These are message counts, not a byte ceiling. Check native
memory and broker unacknowledged limits during backlog recovery.

A service is shared only for identical TLS host list, VPN and credentials.
Each queue has a separate durable flow. The SDK retries the connection
up to three times at five-second intervals after a connection loss. A terminal interruption rebuilds
the group. A lost flow alone retries individually. Each queue logs
process totals once a minute and on exit. received counts handed-off
deliveries, redelivered is a subset, payload_bytes counts decoded bytes,
acknowledged counts successful client ACK calls and reconnects counts
successful transport recoveries and replacement flow starts. archived
and compressed_bytes advance after checksum verification and journal
removal, including pending records recovered from a previous process.
Counters reset on restart. Do not infer loss from a momentary mismatch.

## Durability and playback

The receiver stops reading when the journal falls behind. Each queue syncs
after 64 messages, 1 MiB of payload or a 20 ms timer, whichever comes first.
Only then does it acknowledge in order. A disconnect or crash can duplicate
a suffix. Preserve duplicates and use queue and message ID where available.
A missing body, invalid UTF-8 text or delivery over 10 MiB blocks progress
without acknowledgement. Investigate repeated retries. Malformed XML and
arbitrary bytes remain archived, under unknown when unroutable.

Five-minute receipt-time windows and 64 MiB rollover produce one or more
`tais/v1/FACILITY/YYYY/MM/DD/HH/HHmm-UUID.jsonl.zst` objects. Each v1
line carries UTC receivedAt, writer, sequence, queue, messageId, jmsTimestamp,
redelivered, root, facility, encoding and original body (text or base64).
Merge parts by receipt time and writer sequence. The unchanged desktop
`taischeck` can read an offline tree via STARS_TAIS_DIR.

Startup truncates only torn final lines. One worker streams level-1 zstd,
persists the compressed artifact with its SHA-256, retries conditional PUT
with backoff and requires a matching HEAD checksum before cleanup. Budget
for raw ingress throughout the longest outage plus compression workspace
and a 256 MiB reserve. Free space is rechecked on writes after one second
or at most 4 MiB per queue, with extra allowance for a large record.
Other writers can still exhaust disk. Failed writes are never acknowledged.
Losing the spool volume before upload can lose acknowledged messages.

## Five-minute replay

One 300-second replay per implementation on macOS arm64, Java 23
(-Xms64m -Xmx512m) and Go 1.26 (GOMAXPROCS=2). Five queues replayed
a complete N90 window (522 messages each) and five replayed MIA (557
each). Both drivers used the original within-window offsets at real speed,
aligned to a common UTC window. Each recorder produced exactly ten objects,
one per queue. There were no forced rollovers, disconnects or retries.
Both runs verified all 5,395 bodies, sequence numbers, sender timestamps,
message IDs and redelivery flags after decompression.

| Recorder | CPU seconds | Median / peak RSS MiB | Elapsed incl. upload | Journal syncs | Compressed bytes |
|---|---:|---:|---:|---:|---:|
| Java | 24.21 | 112.1 / 122.1 | 313.2 s | 5,395 | 8,684,000 |
| Go | 4.50 | 19.5 / 22.8 | 301.9 s | 5,360 | 8,961,643 |

Both sustained 18.0 deliveries/s combined. Go used 81.4% less CPU and
produced 3.2% more compressed bytes. Most interarrival times exceeded
20 ms, so grouping saved few syncs. Go syncs were instrumented and Java
counts follow its per-message force. Directory and artifact syncs excluded.
CPU is wait4 user plus system time including Java's 20 AWS CLI launches.
RSS is parent process only, sampled every half-second with peak from wait4.
Local drivers used simulated deliveries and loopback S3 with conditional
PUT and SHA-256 HEAD verification. The results include driver overhead
but exclude broker buffers, authenticated traffic and real S3 latency.
These are workload measurements, not a Linux memory or CPU guarantee.

Ten passes over 15,655,415 bytes of N90 JSONL with the Go streaming encoder
averaged 21.28, 21.28 and 23.51 ms CPU for levels 1, 2 and 3. Outputs were
974,404, 931,443 and 905,053 bytes. Level 1 favors a small working set.
Repeat the compression comparison on a private decompressed journal with
`TAIS_BENCH_JSONL=/path/to/sample go test -run '^$' -bench Compression -benchmem`.
Separately, two native SDK services connected to a local TLS 1.3 test peer
that closed after the first frame, repeated five times. Process-wide native
malloc bytes in use rose from 242,128 to 1,107,696 and returned to 790,000
after each pair. This includes TLS and runtime overhead and excludes
authenticated message flows.

Linux cgroup usage and production targets remain unverified. On an isolated
Linux test broker, replay identical queues through both units separately
for multiple windows, including backlog, reconnect and upload outage.
Sample the following before, during and after recovery. Compare CPU deltas,
memory.current and memory.peak including child processes and page cache,
and use a native heap profiler on a separate run to isolate SDK allocations.

```sh
group=$(systemctl show -p ControlGroup --value tais-shared)
cd "/sys/fs/cgroup$group"
cat cpu.stat memory.current memory.peak memory.stat
```
