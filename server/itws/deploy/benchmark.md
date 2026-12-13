# ITWS recorder measurements

## Production Java baseline

Measured on Ubuntu 24.04 amd64 Lightsail with the nationwide subscription.
These measurements include live traffic and service overhead.

| Metric | Measurement |
|---|---:|
| Uptime | 33.424 hours |
| CPU time | 27,119.45 seconds |
| Mean CPU utilization | 22.54% of one core |
| Tasks | 18 |
| Restarts | 0 |
| Current cgroup memory | 207.11 MiB |
| Peak cgroup memory | 240.89 MiB |
| Approximate cgroup working set | 198.14 MiB |
| Anonymous memory | 192.48 MiB |
| Filesystem cache | 8.97 MiB |
| Process RSS | 192.84 MiB |
| Process PSS | 188.98 MiB |
| Swap | 0 MiB |

## Accelerated offline replay

The test used the two full UTC windows beginning 2026-12-12 18:00 and
18:05 from the existing nationwide archive. There were 68 parts, 34 sites,
845 consecutive deliveries from one writer, 7,113,567 decoded bytes.
All were text product 9850. Separate deterministic tests exercise binary,
gzip, multi-site, malformed and larger messages. No public fixtures or
production credentials were uploaded.

The drivers replayed those ten minutes **as a backlog** with recorded
timestamps. They sealed all journals before draining, injected a 503 on
the first PUT and immediately retried. They did not sleep for the original
intervals or model a live broker. Both generated 68 parts. All 845 records
matched the historical envelope including bodies, sequence, supplied
headers, site sets and timestamps (equivalent fractional second precision).
A local harness called the unchanged C++ loadWindow, decodeItws and render
for every product in each tree. Both decoded and constructed 845 grids.

| macOS arm64, one run | Java 23 | Go 1.26 |
|---|---:|---:|
| User + system seconds incl. children | 86.390 | 0.626 |
| CPU s / million messages, extrapolated | 102237 | 741 |
| CPU s / GiB decoded, extrapolated | 13040 | 94.5 |
| Median / peak parent RSS MiB | 99.6 / 115.9 | 20.4 / 23.3 |
| Ingest incl. seal, s | 3.982 | 2.143 |
| Ingest messages/s | 212 | 394 |
| Backlog archive time, s | 168.615 | 1.118 |
| Median HEAD completion from process launch, s | 81.00 | 3.25 |
| Wall s incl. drain and sampling | 172.76 | 3.86 |
| Compressed bytes | 497331 | 512685 |
| PUT / HEAD requests | 69 / 68 | 69 / 69 |
| Managed allocation MiB / message | 0.147 | 0.044 |
| GC collections | 4 | 14 |

Allocation totals are main-thread allocated bytes for Java (130071680)
and Go process TotalAlloc (39162904). These scopes differ and exclude
native SDK allocations. CLI startup dominates the old drain. The results
cannot predict steady-state CPU, PSS or cgroup working set. See README for
Linux measurement instructions. No authenticated production test was run.

The Go SDK supplies user properties through GetProperties. Replay supplied
the archived map. It cannot establish whether a live broker exposes every
provider-generated JMS field. In particular JMSXDeliveryCount, JMS_Solace_*
and Solace_JMS_Prop_IS_Reply_Message may be absent. The recorder does not
fabricate unavailable values. Check real headers during cutover. Playback
uses sites, the delivery envelope and the original body.

## Reproduction protocol

Use a private working directory on a machine with authorized local archive
copies. Obtain each site's 1800-* and 1805-* objects from
itws/v1/SITE/2026/12/12/18/. Decompress, de-duplicate by (writer,sequence),
check for conflicts and sort by sequence. Keep the input private. The
original data may expire under existing retention rules.

Use the historical baseline f923c52 in a separate checkout with its
original shaded ITWS artifact. For each input use a TextMessage proxy
returning body, messageId, jmsTimestamp, redelivered and the header map
through getPropertyNames and getObjectProperty. Call Delivery.archive
with the recorded receipt Instant, writer, sequence and queue. Rotate to
epoch at EOF. Serially call Upload.send on all ready parts with prefix
itws. The historical process used -Xms64m -Xmx512m.

For Go use GOMAXPROCS=2. Decode with json.Decoder.UseNumber, supply an
InboundMessage test double using the same fields and GetProperties, and
initialize a single ITWS queue to the recorded writer and first sequence
minus one. Call queue.record with each original receipt time. Call
batch.commit with disk.sync and a successful stub ACK every 64 messages
or 1 MiB, and at EOF. Rotate to epoch, call uploader.drain twice (first
fails). This deliberately measures the saturated path without a 20 ms
idle timer. Use a fresh directory per process.

Set AWS_ENDPOINT_URL_S3 to a loopback-only HTTP fixture, dummy access keys,
AWS_REGION=us-east-1, AWS_MAX_ATTEMPTS=1, AWS_EC2_METADATA_DISABLED=true,
and AWS_CONFIG_FILE and AWS_SHARED_CREDENTIALS_FILE to /dev/null. Use
bucket fixture. Require If-None-Match: *, verify x-amz-checksum-sha256
against the request body and return the checksum on HEAD. Store results
outside the measured process. Use wait4 user + system time and maxrss,
sample parent RSS every 40 ms, and time ingestion and draining separately.
Compare parsed records by sequence after decompressing every output and
normalizing trailing fractional timestamp zeros. The exact numerical
results depend on host filesystem and CLI startup costs.
