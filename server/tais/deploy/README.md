# TAIS recorder

Use one pre-provisioned durable FAA queue **per TRACON**. Do not combine
facility subscriptions or attach another consumer to the same queue.
Subscription scope is configured at the broker. REDS preserves even unexpected
facilities and malformed XML. The shared process opens a Solace service per
distinct TLS host list, VPN, username and password. Each queue has its own
ordered client-acknowledged flow, writer UUID, sequence, spool lock and retry
loop. A connection failure affects all flows sharing that service.

## Build and configuration

Build natively on a matching glibc Linux host (amd64 or arm64), with Go
1.25+, a C toolchain, CA certificates and OpenSSL installed. The official
Solace SDK and streaming zstd use cgo. From `server/tais` run

```sh
go mod verify
go test -race ./...
go vet ./...
CGO_ENABLED=1 go build -trimpath -o /tmp/tais .
ldd /tmp/tais
sudo install -m 0755 /tmp/tais /opt/stars/tais
```

Keep the existing private bucket, region, retention settings and credentials.
Use a stable unprivileged `stars-tais` account. Pre-create distinct absolute
spool directories on persistent local storage, mode 0700 owned by that
account. Match the unit's ReadWritePaths to their parent directories.
Keep /etc/stars/tais-shared.env root-owned, mode 0600. Set

- `TAIS_JMS_URL` to the FAA-provided **compressed TLS** endpoint (smfs://
  or tcps://, including the assigned port). Comma-separated hosts are allowed.
  REDS sets Solace transport compression level 1 and TLS 1.2 minimum with
  certificate, expiry and hostname checks. `TAIS_TRUST_STORE` can override
  the default /etc/ssl/certs directory. Confirm the endpoint with the provider
  before cutover. See [FAA SCDS guidance §3.1.3](https://www.faa.gov/sites/faa.gov/files/air_traffic/technology/swim/governance/SCDS-Guideline-Document_v1.1_09.11.2024#page=7).
- `TAIS_VPN`, `SCDS_USERNAME`, `SCDS_PASSWORD` and any other variables
  named by the queue configuration.
- `TAIS_BUCKET` and `AWS_REGION`. The AWS SDK uses its default credential
  chain. ProtectHome hides home directories. For file credentials use
  `AWS_SHARED_CREDENTIALS_FILE=/etc/stars/tais-credentials` readable only
  by the service account and root. Grant s3:PutObject and s3:GetObject
  on `arn:aws:s3:::BUCKET/tais/v1/*` for conditional writes and checksum HEAD.
  No list, delete, public access or AWS CLI is needed by Go.

Example /etc/stars/tais-queues.json (readable by stars-tais)

```json
[
  {"queue":"actual-n90-queue","spool":"/var/lib/tais/n90"},
  {"queue":"actual-mia-queue","spool":"/var/lib/tais/mia"},
  {"queue":"actual-a90-queue","spool":"/var/lib/tais/a90","jmsUrlEnv":"SECONDARY_URL","vpnEnv":"SECONDARY_VPN","usernameEnv":"SECONDARY_USER","passwordEnv":"SECONDARY_PASSWORD"}
]
```

All four overrides are optional and independent. Remove credential and VPN
overrides to share defaults across endpoints. With no arguments the binary
uses `TAIS_QUEUE` and `TAIS_SPOOL` instead of JSON. The alternative
tais.service uses /etc/stars/tais.env and its own systemd StateDirectory.
Never enable both modes for the same queues.

## Cutover and rollback

1. Save the active unit, enablement state, JAR, environment and JSON. Keep
   Java and AWS CLI v2 available for rollback. The previous sources are at
   `79e945e`. Check the broker backlog limit and disk space before stopping.
   Leave ITWS, TFR and the bucket configuration alone.
2. Stop the old TAIS consumers. Drain with the **outgoing** version before
   switching encoders. A PUT can already have committed even if HEAD failed,
   and different zstd implementations can produce different checksums.
   For an existing shared Java unit run

```sh
sudo systemctl stop tais-shared
sudo systemd-run --wait --collect --pipe --uid=stars-tais \
  -p EnvironmentFile=/etc/stars/tais-shared.env -p UMask=0077 \
  --setenv=AWS_PAGER= /usr/bin/java -jar /opt/stars/tais-shared.jar \
  --drain /etc/stars/tais-queues.json
```

3. Confirm success and no pending journals. For multiple legacy units,
   disable them and drain each spool using its original identity and a
   corresponding one-entry JSON. Use separate spools for incompatible UIDs.
   From `server/tais` install the reviewed unit

```sh
sudo systemd-analyze verify deploy/tais-shared.service
sudo install -m 0644 deploy/tais-shared.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now tais-shared
sudo journalctl -fu tais-shared
```

4. Check for one receiving log per queue, broker backlog and redeliveries,
   verified keys after a five-minute boundary, disk space and oldest
   .ready age. With a separate read identity verify a logged key

```sh
aws s3api head-object --bucket "$TAIS_BUCKET" --key "$KEY" --checksum-mode ENABLED
aws s3 cp "s3://$TAIS_BUCKET/$KEY" - | zstd -t
```

5. To roll back, stop Go and use its offline drain (no Solace settings
   required). Restore the saved unit, identity, configuration and boot
   enablement, then daemon-reload and start the previous service.

```sh
sudo systemctl stop tais-shared
sudo systemd-run --wait --collect --pipe --uid=stars-tais \
  -p EnvironmentFile=/etc/stars/tais-shared.env -p UMask=0077 \
  /opt/stars/tais --drain /etc/stars/tais-queues.json
# After restoring the previous files
sudo systemctl daemon-reload
sudo systemctl start tais-shared
```

If either drain fails, retain the entire spool and retry with that binary.
If immediate resumption is necessary, use separate empty spools and drain
the originals separately. Never overwrite an existing object. Check playback
on both sides of the handover.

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

## Local comparison

macOS arm64, Java 23 (-Xms64m -Xmx512m) versus Go 1.26 (GOMAXPROCS=2).
Local drivers replayed the same N90 and MIA XML in ten parallel queues,
five copies each. Each driver restarted the journal halfway and repeated
one message per queue as redelivered. A loopback S3 stub failed the first
PUT with 503, checked conditional headers and SHA-256, then served HEAD.
Both runs verified every body, sequence, message ID, sender timestamp and
redelivery flag after decompression. No real broker or AWS calls were used.

| workload | recorder | CPU s | median / peak RSS MiB | records/s | journal syncs | compressed bytes |
|---|---|---:|---:|---:|---:|---:|
| 3,010 paced | Java | 56.46 | 117.9 / 121.8 | 19.8 | 3,020 | 5,175,120 |
| 3,010 paced | Go | 2.25 | 19.1 / 22.1 | 29.2 | 3,030 | 5,250,092 |
| 1,010 catch-up | Java | 25.56 | 129.6 / 130.0 | 39.7 | 1,020 | 1,791,711 |
| 1,010 catch-up | Go | 0.26 | 25.6 / 28.4 | 1,246 | 87 | 1,792,470 |

Pacing was 333 ms per queue, matching the sampled peak. Rates include
startup and draining all parts (40 paced, 20 catch-up). CPU is wait4 user
plus system time including CLI child work. RSS samples cover the parent
only. Sync counts include recovery, excluding directories and compressed
files, counted in Go and derived from Java's per-record force and reopen.
The high number of AWS CLI launches dominates this comparison. Normal
five-minute windows, real network latency and SDK flow buffers can materially
change results. Sparse messages still require individual syncs.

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
