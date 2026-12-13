# Nationwide ITWS recorder

Run one process on the existing nationwide durable SCDS queue. Never run
two consumers on that queue. TAIS continues to use separate subscriptions
per TRACON. The two programs share code in server/internal/recorder only.
Each process owns its connections, journals, lock, AWS SDK client and
single streaming level-1 zstd uploader.

## Ubuntu 24.04 amd64

From server/ on a matching builder use Go 1.25+, build-essential and cgo.
The SDK bundles the native Solace library. Install ca-certificates and
libssl3t64 on the instance. The recorder needs neither external compression
tools nor an AWS CLI. TFR remains a separate module.

```sh
test "$(dpkg --print-architecture)" = amd64
go mod verify
go test -race ./...
go vet ./...
CGO_ENABLED=1 go build -trimpath -o /tmp/itws ./itws
file /tmp/itws
ldd /tmp/itws
sha256sum /tmp/itws
```

Transfer the binary and deployment files securely. Check the digest on
the target. Commands below run from server/itws. Keep /etc/stars/itws.env
root-owned mode 0600. Keep ITWS_QUEUE, ITWS_JMS_URL, ITWS_VPN, SCDS_USERNAME,
SCDS_PASSWORD, ITWS_BUCKET and AWS_REGION unchanged. Confirm the FAA
compressed TLS port and smfs:// or tcps:// URI. Transport compression is
level 1. TLS 1.2 minimum, hostname, expiry and chain validation use
/etc/ssl/certs or ITWS_TRUST_STORE. Keep /etc/stars/awscredentials root-only.
The service and offline drain use LoadCredential=aws and disable EC2 metadata.
Require s3:PutObject and s3:GetObject on the existing itws/v1/* prefix.
Do not change lifecycle, bucket access or historical objects.

Review the effective unit and overrides locally. The supplied files assume
the original dynamic itws account, StateDirectory=stars-itws, persistent
/var/lib/stars-itws and an enabled /etc/systemd/system/itws.service.
If the deployed account, credential source or paths differ, match the
service, both drain procedures and rollback commands before proceeding.
Check broker queue retention and free space. Save queue depth and recent
keys. Stop on any error.

```sh
systemctl show itws -p FragmentPath -p DropInPaths -p User -p DynamicUser -p StateDirectory -p UnitFileState
df -h /var/lib
sudo install -m 0755 /tmp/itws /opt/stars/itws
sudo systemd-analyze verify deploy/itws.service
sudo install -d -m 0700 /root/itws-before-go
sudo cp -an /etc/systemd/system/itws.service /etc/stars/itws.env /root/itws-before-go/
```

Keep a separate backup of any drop-ins and the original credential file.
Check that backups are current before use. Do not remove any existing JAR,
runtime, AWS CLI or rollback files from Lightsail during migration.

## Historical cutover only

The retired ITWS JAR at f923c52 **has no drain option**. Launching its
Main with --drain would attach a consumer. Use the following temporary
adapter only for that version. It locks and recovers the old spool and
calls the original uploader without invoking Main. Compile it before
stopping the service on an isolated JDK 21 builder with a copy of the
outgoing JAR. Transfer only Drain.class to /opt/stars/itws-rollback/
(mode 0644, root-owned). Keep the original /opt/stars/itws.jar in place.

```sh
cat > Drain.java <<'JAVA'
import java.nio.file.*;
import java.nio.channels.FileChannel;
class Drain {
 public static void main(String[] args) throws Exception {
  var dir = Path.of(System.getenv("ITWS_SPOOL"));
  try (var ch = FileChannel.open(dir.resolve("lock"), StandardOpenOption.CREATE, StandardOpenOption.WRITE);
       var lock = ch.tryLock()) {
   if (lock == null) throw new IllegalStateException("spool busy");
   new Spool(dir);
   var up = new Upload(dir, System.getenv("ITWS_BUCKET"), "itws");
   try (var files = Files.newDirectoryStream(dir, "*.ready")) {
    for (var file : files) up.send(file);
   }
  }
 }
}
JAVA
javac --release 21 -cp itws.jar Drain.java
```

Stop the old unit and verify zero broker consumers. Temporarily disable
boot activation. Run the adapter under the original identity. Ensure AWS
CLI v2 is on the transient unit PATH. A previously committed PUT with
a lost HEAD must be retried using the original encoder.

```sh
sudo systemctl disable --now itws.service
systemctl show itws -p ActiveState -p MainPID   # inactive, 0
sudo systemd-run --unit=itws-outgoing --wait --collect --pipe --uid=itws \
  -p DynamicUser=yes -p StateDirectory=stars-itws -p StateDirectoryMode=0700 \
  -p EnvironmentFile=/etc/stars/itws.env -p UMask=0077 \
  -p LoadCredential=aws:/etc/stars/awscredentials \
  --setenv=ITWS_SPOOL=/var/lib/stars-itws --setenv=AWS_EC2_METADATA_DISABLED=true \
  --setenv=AWS_PAGER= /bin/sh -ec '
    export AWS_SHARED_CREDENTIALS_FILE="$CREDENTIALS_DIRECTORY/aws"
    exec /usr/bin/java -cp /opt/stars/itws-rollback:/opt/stars/itws.jar Drain'
sudo find -L /var/lib/stars-itws -type f ! -name lock ! -name aws.log -print
```

Require successful exit and no pending files. Investigate any upload.zst,
.open, .ready or other unexpected file. Never delete unverified data or
switch encoders on a pending spool. On failure retain the original unit
and retry the outgoing drain.

## Start and validate

Run the offline Go check with the unit stopped. It requires the existing
spool, bucket and region and never contacts the broker. An empty drain
alone cannot verify S3 access.

```sh
sudo deploy/drain
sudo install -m 0644 deploy/itws.service /etc/systemd/system/
sudo systemctl daemon-reload
systemctl show itws -p ExecStart
sudo systemctl enable --now itws
sudo journalctl -fu itws
```

Confirm one nationwide flow, decreasing backlog, advancing received and
acknowledged totals, and expected site prefixes across at least two full
UTC windows. Compare site coverage with a similar historical interval.
Investigate repeated reconnects, redelivery, growing unknown partitions
and oldest pending file age. Verify a logged key with a read-only identity
and compare playback immediately before and after the switch, including
a backward seek through the boundary.

```sh
aws s3api head-object --bucket "$ITWS_BUCKET" --key "$KEY" --checksum-mode ENABLED
systemctl show itws -p NRestarts -p CPUUsageNSec -p MemoryCurrent -p MemoryPeak
pid=$(systemctl show itws -p MainPID --value)
sudo grep -E '^(Rss|Pss|Anonymous):' /proc/"$pid"/smaps_rollup
group=$(systemctl show itws -p ControlGroup --value)
cat /sys/fs/cgroup"$group"/{cpu.stat,memory.current,memory.peak,memory.stat}
```

Sample regularly during catch-up and steady operation. Divide the change
in CPUUsageNSec by elapsed nanoseconds for core usage. Report anon, file
and inactive_file separately. Total cgroup memory includes filesystem cache.
See [offline measurements](benchmark.md).

## Rollback during the migration period

Stop Go, confirm the queue is detached and run the Go drain before
restoring the saved unit. If failed, reset the failed state after stopping.
Keep the entire spool and retry with the same binary on any failure.
Never start the previous service until the pending-file check is empty.

```sh
sudo systemctl disable --now itws
sudo deploy/drain
sudo find -L /var/lib/stars-itws -type f ! -name lock ! -name aws.log -print
# Continue only if empty
sudo cp -a /root/itws-before-go/itws.service /etc/systemd/system/
sudo systemctl daemon-reload
systemctl show itws -p ExecStart
sudo systemctl enable --now itws
sudo journalctl -fu itws
```

Verify the restored command, single consumer, backlog, keys and playback.
No historical data migration is needed. Leave TAIS and TFR running.

## Durability and archive contract

The recorder retains all SDK user properties. Some provider-generated JMS
flags and counts may be absent. Verify live metadata as described in
[the historical comparison](benchmark.md) before retiring rollback artifacts.

The SDK callback hands off in queue order without an application buffer.
The pinned SDK stops and resumes its persistent flow at 50/40 queued
messages with additional native messages in flight (default transport
window 255). This is a count bound, not a byte ceiling. Check native
memory with real traffic. No application memory limit is imposed.

Each delivery is encoded once and copied to every sorted, unique site.
Open files are capped at 128. Eviction or rollover syncs before sealing.
A group commits after 64 messages, 1 MiB or 20 ms. **Every dirty site
must sync before the first ACK**. On append, sync or ACK failure the flow
stops, torn final lines are removed, complete records retained and unacked
deliveries may recur. SIGTERM can leave recoverable pending files.
Counters report queue deliveries but archived counts verified site copies,
including recovered parts. These counts can legitimately differ.

The worker scans directories in bounded batches. It retries saved compressed
artifacts before new work, using conditional PUT and matching SHA-256 HEAD
before cleanup. Backoff caps at one minute. Provision persistent disk for
raw outage volume plus compression workspace. Free-space checks budget
encoded writes above a 256 MiB reserve. Other writers can still exhaust
disk. Losing the volume before archival can lose acknowledged records.

## Archive format

Objects have keys of the form itws/v1/SITE/YYYY/MM/DD/HH/HHmm-UUID.jsonl.zst. Windows use recorder receipt time in UTC. Read every part sharing the five-minute prefix. Size rollover (64 MiB of JSON lines) or recovery can yield multiple parts. Idle windows produce no empty objects.

Each line contains version, receivedAt, writer, sequence, queue, messageId, jmsTimestamp, redelivered, headers (JMS application properties), sites, encoding, and body. Text bodies retain their original characters. Byte bodies retain their original bytes as base64, including gzip encoding when supplied. Site partitions use product_header_itws_sites in the XML product header, then the ITWSsite message property if the XML supplies no usable sites. Unroutable messages go under unknown. A multi-site product is indexed once under each declared site with identical writer/sequence. Site is the ITWS feed identifier, which can differ from the airport, radar source or STARS facility.

The recorder stores every product type. The original geometry, TRP, rotation, offsets, grid padding, source and product timestamps remain available for playback. REDS applies rotation about the TRP including the grid offsets for its N90/JFK projection.


## Desktop playback

Use the existing ITWS weather selection for a mapped facility. Set
STARS_ITWS_DIR to an offline root containing itws/v1/... or use the existing
ITWS_BUCKET playback source. REDS renders precipitation product 9850 and
archives other products unchanged. Verify original TRP, rotation, offsets,
timestamps, clear grids and expiry against the previous window.
