# TAIS shared recorder on Lightsail

Target Ubuntu 24.04 amd64. Keep one durable FAA subscription per TRACON.
Only one instance of `tais-shared.service` may consume these queues. Never
start the single-queue unit, a parallel service or a manual Go consumer
against them. Spool locks cannot protect against a second consumer using
another directory or host.

## Optional TAIS archive headers

New v1 JSONL deliveries include `headers` when Solace supplies recognized
JMSDD Rev E user properties. The recorder keeps strings, integers and
booleans as supplied, including zero and false. Read long identifiers with
an integer-preserving JSON decoder. Missing headers are normal for older
archives and feeds that omit properties.

- Stream identity uses `msgType`, `tracon`, `srcTracon`, `sendTo`,
  `blockAtFAA` and `mex`. Compare `msgSeqID` only within this combination.
  The top-level `sequence` remains the recorder's own counter.
- Other retained properties are `globalID`, `starsSeqNum`, `starsSourceID`,
  `starsTime`, `starsTimeSync`, `safaRcvTimestamp`, `safaTimeSync`,
  `timestamp`, `timeline`, `version`, `srcVersion`, `pubNode`, `ttl`
  and `persistent`.

These fields do not affect XML routing, subscription selection, acknowledgements
or playback. No new queue or configuration is required. After updating, check
which properties reach the subscription using a local copy of a new part.
This prints only field names and counts.

```sh
zstd -dc part.jsonl.zst | jq -r '(.headers // {}) | keys[]' | sort | uniq -c
```

## Ubuntu 24.04 amd64 release

Open **Actions → Go recorders → Run workflow**, select **main**, choose
`tais` for this recorder and click **Run workflow**. Choose `both` for TAIS and ITWS,
`coordination` for SMES and TDES, or `all` for all four. The default `none`
runs tests only. All services are tested before publication. Ordinary pushes and pull requests skip
packaging and uploads to save storage. Artifacts expire after **seven days**.
A manual run from another branch only tests.

On a workstation, set RUN_ID to the successful manual run number from
the URL (the digits after /runs/). Verify the branch and commit, then
download the artifact. Alternatively download tais-linux-amd64 from the
run summary and unzip it.

```sh
gh run view "$RUN_ID" -R jjplatzer/reds --json event,headBranch,headSha,conclusion
gh run download "$RUN_ID" -R jjplatzer/reds -n tais-linux-amd64
```

Transfer the tarball to a fresh directory on Lightsail. Compare its
SHA-256 with the **Package selected recorders** log before extracting.
Run the following there. Stop on any mismatch or missing library.
No Go compiler or GCC is needed. Check for ca-certificates and libssl3t64.

```sh
test "$(dpkg --print-architecture)" = amd64
sha256sum tais-linux-amd64.tar.gz
tar -xzf tais-linux-amd64.tar.gz
sha256sum -c SHA256SUMS
file tais
ldd tais
```

Keep the existing account `stars-tais`, persistent
spools below `/var/lib/tais-shared/`, and Go binary /opt/stars/tais. Leave these files in place.

- `/etc/stars/tais-shared.env` supplies TAIS_BUCKET, AWS_REGION, TAIS_VPN,
  TAIS_JMS_URL, SCDS_USERNAME, SCDS_PASSWORD and named overrides.
- `/etc/stars/tais-queues.json` contains distinct queue names and absolute
  existing spool directories. Each entry can select jmsUrlEnv, vpnEnv,
  usernameEnv and passwordEnv independently. Verify each resolved path
  stays under the writable tree and is writable by stars-tais.
- `/etc/stars/awscredentials` stays root-only. The unit uses
  `LoadCredential=aws:/etc/stars/awscredentials`,
  `AWS_SHARED_CREDENTIALS_FILE=%d/aws` and `AWS_EC2_METADATA_DISABLED=true`.
  The drain uses the same LoadCredential and metadata settings, resolving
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

Before updating, retain the previous binary and unit. Stop tais-shared,
run `sudo deploy/drain` with the outgoing Go binary and require an
empty spool except for lock files. From the extracted directory run

```sh
sudo install -m 0755 tais /opt/stars/tais
sudo systemd-analyze verify deploy/tais-shared.service
```

Keep the existing unit if unchanged. Reload systemd after any unit change.
Start only tais-shared and verify one consumer per queue and verified keys
through two five-minute windows. Reverse the procedure to restore the
previous Go version. Never clear pending journals after a failed drain.

Historical migration and rollback notes for the retired JVM service are
preserved in this file at commit f923c52. Keep those server backups until
the operator closes the rollback period.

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

## Historical five-minute replay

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
`TAIS_BENCH_JSONL=/path/to/sample go test ./internal/recorder -run '^$' -bench Compression -benchmem`.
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
