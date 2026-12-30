# Nationwide ITWS recorder

Run one process on the existing nationwide durable SCDS queue. Never run
two consumers on that queue. TAIS continues to use separate subscriptions
per TRACON. The two programs share code in server/internal/recorder only.
Each process owns its connections, journals, lock, AWS SDK client and
single streaming level-1 zstd uploader.

## Ubuntu 24.04 amd64 release

Open **Actions → Go recorders → Run workflow**, select **main**, choose
`itws` for this recorder and click **Run workflow**. Choose `both` for TAIS and ITWS,
`coordination` for SMES and TDES, or `all` for all four. The default `none`
runs tests only. All services are tested before publication. Ordinary pushes and pull requests skip
packaging and uploads to save storage. Artifacts expire after **seven days**.
A manual run from another branch only tests.

On a workstation, set RUN_ID to the successful manual run number from
the URL (the digits after /runs/). Verify the branch and commit, then
download the artifact. Alternatively download itws-linux-amd64 from the
run summary and unzip it.

```sh
gh run view "$RUN_ID" -R jjplatzer/reds --json event,headBranch,headSha,conclusion
gh run download "$RUN_ID" -R jjplatzer/reds -n itws-linux-amd64
```

Transfer the tarball to a fresh directory on Lightsail. Compare its
SHA-256 with the **Package selected recorders** log before extracting.
Run the following there. Stop on any mismatch or missing library.
No Go compiler or GCC is needed. Check for ca-certificates and libssl3t64.

```sh
test "$(dpkg --print-architecture)" = amd64
sha256sum itws-linux-amd64.tar.gz
tar -xzf itws-linux-amd64.tar.gz
sha256sum -c SHA256SUMS
file itws
ldd itws
```

Keep /etc/stars/itws.env root-owned mode 0600. Keep ITWS_QUEUE, ITWS_JMS_URL, ITWS_VPN, SCDS_USERNAME,
SCDS_PASSWORD, ITWS_BUCKET and AWS_REGION unchanged. Confirm the FAA
compressed TLS port and smfs:// or tcps:// URI. Transport compression is
level 1. TLS 1.2 minimum, hostname, expiry and chain validation use
/etc/ssl/certs or ITWS_TRUST_STORE. Keep /etc/stars/awscredentials root-only.
The service and offline drain use LoadCredential=aws and disable EC2 metadata.
Require s3:PutObject and s3:GetObject on the existing itws/v1/* prefix.
Do not change lifecycle, bucket access or historical objects.

## Updating an existing Go installation

Retain the previous binary and unit. During an approved maintenance window,
stop reds-itws-recorder.service and run `sudo deploy/drain` using the
outgoing binary. Require an empty pending spool. From the extracted
directory install with `sudo install -m 0755 itws /opt/stars/itws`.
Keep the existing unit if unchanged. Start the service and follow the
validation checks below. Skip the historical migration and rollback steps.

## Historical migration preflight and backup

The existing dynamic user is reds-itws-recorder. StateDirectory=stars-itws
(mode 0700) manages /var/lib/stars-itws via /var/lib/private/stars-itws.
Use the public path and leave the symlink and ownership alone. The unit
retains TimeoutStopSec=90 and MemoryMax=1G. Recheck the approximately
70 GiB free space and broker retention before stopping. Record recent
keys, backlog and the original enablement state. If originally disabled, use start instead of enable --now. Stop on any error.

Inspect the actual unit and aws.conf privately on Lightsail. Do not copy
secrets into logs. Confirm the fragment path below. Use a fresh backup
directory and record its path for rollback.

```sh
set -eu
unit=reds-itws-recorder.service
base=/etc/systemd/system
dropin=$base/$unit.d/aws.conf
systemctl show "$unit" -p FragmentPath -p DropInPaths -p User -p DynamicUser -p StateDirectory -p UnitFileState
sudo systemctl cat "$unit"
sudo cat "$dropin"
sudo readlink -f /var/lib/stars-itws
df -h /var/lib
backup=$(sudo mktemp -d /root/itws-before-go.XXXXXXXX)
echo "$backup"
sudo cp -a "$base/$unit" "$dropin" /etc/stars/itws.env "$backup/"
sudo cmp "$dropin" "$backup/aws.conf"
sudo cmp "$base/$unit" "$backup/$unit"
sudo install -m 0755 itws /opt/stars/itws
sudo systemd-analyze verify "deploy/$unit"
```

Compare the credential ID and source, environment settings, resets and
any other directives with the new unit. It already loads
`aws:/etc/stars/awscredentials` and sets `AWS_SHARED_CREDENTIALS_FILE=%d/aws`.
Drop-ins are applied after the unit. Do not layer duplicate credential IDs
or conflicting overrides. The commands below assume inspection confirms
that aws.conf is fully superseded. If it contains needed settings, reconcile
them before proceeding and preserve the original separately. The transient
drains do not inherit service drop-ins. Confirm both use the inspected
credential source and identity. Back up the credential source securely.
Retain all server JARs, JDK 21, AWS CLI v2 and backups for rollback.

## Historical cutover only

The retired ITWS JAR at f923c52 **has no drain option**. Launching its
Main with --drain would attach a consumer. Use the following temporary
adapter only for that version. It locks and recovers the old spool and
calls the original uploader without invoking Main. The adapter compiled against the deployed JAR but has not run
on production. If rebuilding, use JDK 21 with the outgoing JAR. Transfer only Drain.class to /opt/stars/itws-rollback/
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

The adapter takes the same exclusive lock before constructing Spool.
Recovery truncates incomplete final lines, forces complete lines and seals
them as .ready. Upload.send recreates upload.zst, uses conditional PUT
and checks SHA-256 via HEAD even after PreconditionFailed. Cleanup follows
a match. A lost PUT response can require another drain. There is no retry
loop in this adapter. A local test against f923c52 with a stub CLI verified
lock contention, torn tails, lost responses, checksum mismatch and retry.

Stop the old unit and verify zero broker consumers. Temporarily disable
boot activation. Run the adapter under the original identity. Ensure AWS
CLI v2 is on the transient unit PATH. A previously committed PUT with
a lost HEAD must be retried using the original encoder.

```sh
sudo systemctl disable --now "$unit"
systemctl show "$unit" -p ActiveState -p MainPID   # inactive, 0
sudo find -L /var/lib/stars-itws -maxdepth 1 -type f -printf '%f\n'
```

Inspect before continuing. If upload.zst exists without its source journal,
or matching .open and .ready names coexist, stop and investigate before
recovery can overwrite them. Confirm no upload subprocess remains.

```sh
test "$(systemctl show -p ActiveState --value "$unit")" = inactive
sudo systemd-run --unit=reds-itws-recorder-outgoing --wait --collect --pipe --uid=reds-itws-recorder \
  -p DynamicUser=yes -p StateDirectory=stars-itws -p StateDirectoryMode=0700 \
  -p EnvironmentFile=/etc/stars/itws.env -p UMask=0077 \
  -p LoadCredential=aws:/etc/stars/awscredentials \
  --setenv=ITWS_SPOOL=/var/lib/stars-itws --setenv=AWS_EC2_METADATA_DISABLED=true \
  --setenv=AWS_PAGER= /bin/sh -ec '
    export AWS_SHARED_CREDENTIALS_FILE="$CREDENTIALS_DIRECTORY/aws"
    test -r "$AWS_SHARED_CREDENTIALS_FILE"
    test -n "$ITWS_BUCKET"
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
# Only after confirming aws.conf is fully superseded and backed up
sudo mv "$dropin" "$backup/aws.conf.disabled"
sudo install -m 0644 "deploy/$unit" "$base/$unit"
sudo systemctl daemon-reload
systemctl show "$unit" -p ExecStart -p DropInPaths -p User
sudo systemctl enable --now "$unit"
sudo journalctl -fu "$unit"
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
systemctl show "$unit" -p NRestarts -p CPUUsageNSec -p MemoryCurrent -p MemoryPeak
pid=$(systemctl show "$unit" -p MainPID --value)
sudo grep -E '^(Rss|Pss|Anonymous):' /proc/"$pid"/smaps_rollup
group=$(systemctl show "$unit" -p ControlGroup --value)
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
sudo systemctl disable --now "$unit"
sudo deploy/drain
sudo find -L /var/lib/stars-itws -type f ! -name lock ! -name aws.log -print
# Continue only if empty
# Use the recorded backup path and preflight variables
sudo cp -a "$backup/$unit" "$base/$unit"
sudo cp -a "$backup/aws.conf" "$dropin"
sudo cmp "$backup/aws.conf" "$dropin"
sudo systemctl daemon-reload
systemctl show "$unit" -p ExecStart -p DropInPaths -p User
sudo systemctl enable --now "$unit"
sudo journalctl -fu "$unit"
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
memory with real traffic. The 1 GiB service limit applies to the whole cgroup.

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
