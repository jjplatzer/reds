# TAIS recorder on Lightsail

The default deployment runs one service per input queue. A shared-JVM deployment is also available below. A single subscription can deliver any number of facilities. The recorder reads the source from each message and has no facility list. The repository-level config.yaml lists deployment facilities and defines the recording window. Use a separate subscribed queue if REDS must continue receiving the same feed.

1. Build with Java 21+ and Maven using `mvn -f server/tais/pom.xml package`. Install the shaded `target/stars-tais-1.0-SNAPSHOT.jar` as `/opt/stars/tais.jar` on Linux. Install Java 21+ and AWS CLI v2 with support for conditional PutObject and SHA-256 checksums. The service must find `aws` on PATH.
2. Run `cmake -DSTACK=stars-tais -P server/tais/deploy/bucket.cmake` with the target AWS region configured and use the ArchiveBucket output. Run it again after changing retention_days in config.yaml. The bucket expires objects under `tais/` based on that setting. Lifecycle removal is asynchronous. Use a separate deployment identity to manage the bucket. The runner needs `s3:PutObject` and `s3:GetObject` on the bucket's `tais/*` objects.
3. Create a root-owned, mode-0600 `/etc/stars/tais.env` with `TAIS_JMS_URL`, `TAIS_VPN`, `SCDS_USERNAME`, `SCDS_PASSWORD`, `TAIS_QUEUE`, `TAIS_BUCKET` and `AWS_REGION`. Provide AWS credentials accessible to the service through the AWS CLI credential chain. Install the unit in `/etc/systemd/system/tais.service`, then run `systemctl daemon-reload` and `systemctl enable --now tais.service`.
4. Put `/var/lib/stars-tais` on persistent storage. Size it for uncompressed ingress during the longest S3 outage you need to tolerate. Monitor free space, the oldest .ready file, broker backlog, and `journalctl -u tais`. The 512 MiB JVM heap and 1 GiB service limit leave headroom on a 4 GB instance. Measure peak traffic on the target instance before choosing how many queues to run there.

Five-minute UTC windows use recorder receipt time. Each object is a zstd-compressed JSON-lines segment under `tais/v1/FACILITY/YYYY/MM/DD/HH/HHmm-UUID.jsonl.zst`. A restart or 64 MiB journal rollover can produce multiple segments in one window. Group all matching parts for playback. Each line stores the original text or base64 bytes, JMS ID and timestamp, redelivery flag, XML root, facility, receipt time, and writer-scoped sequence. Replay in receipt order and use sequence within a writer to resolve ties. JMS delivery is at least once. Consumers can recognize redelivery by queue and JMS ID when available.

Unroutable deliveries are archived under `unknown`. A delivery above the REDS 10 MiB limit or an unsupported JMS body stops ingestion before acknowledgement and requires operator attention. Ordinary malformed XML remains in the archive. Local durable writes precede JMS acknowledgement, so a permanent loss of the spool volume before upload can lose acknowledged data. The uploader checks S3's SHA-256 before freeing a segment. Service restart recovers complete journal lines and retries using the original S3 key.

### Optional shared JVM and rollback

Build with the same Maven command above. Install the new shaded JAR **alongside** the
deployed one as `/opt/stars/tais-shared.jar`. Keep the old binary, units, environment
files, identities and persistent spool directories. Invoking the new JAR with no
arguments also runs the original single-queue mode. ITWS remains a separate service.

The shared entry point is `java -jar /opt/stars/tais-shared.jar --queues /etc/stars/tais-queues.json`.
Provide the existing broker URL, VPN, bucket, region and credential environment in
`/etc/stars/tais-shared.env` (root-owned, mode 0600). List actual subscribed queue
names and absolute persistent spool directories in the JSON file. For example:

```json
[
  {"queue":"actual-n90-queue","spool":"/var/lib/tais/n90"},
  {"queue":"actual-a90-queue","spool":"/var/lib/tais/a90","usernameEnv":"A90_USERNAME","passwordEnv":"A90_PASSWORD"}
]
```

Entries inherit `SCDS_USERNAME` and `SCDS_PASSWORD` by default. Per-queue overrides
name environment variables containing the credentials. One group uses the same broker
URL, VPN, bucket and AWS identity. A queue can still deliver multiple facilities.
Use the supplied `tais-shared.service` with a dedicated Linux account that can access
each configured spool and the AWS credential chain. Pre-create directories on persistent
storage. For existing spools, provide access **in both directions**, including files
created with mode 0600 by either service. Using the same stable account is simplest.
Where legacy services have different or dynamic UIDs, use separate persistent shared-mode
spools and the drain procedure below rather than assuming ownership compatibility.

Each queue has a separate connection, CLIENT_ACKNOWLEDGE session, consumer, journal,
writer ID and reconnect loop. The original delivery handler writes the complete body
and forces the journal before acknowledgement. A failed write leaves the delivery
unacknowledged. Failure between the durable write and broker acknowledgement can
produce a duplicate. At most two facilities compress/upload concurrently. Upload
failures retain the sealed journal and the original object key for retry. Keep
sufficient disk for a broker catch-up or S3 outage. The sample heap limit is a JVM
setting, not a measured total memory requirement for 15 queues.

#### Stage a two-queue pilot on Ubuntu

The examples migrate A90 and N90. Run the build and install commands from the repository root on the server, or build locally and transfer the shaded JAR and unit file first. Use the existing recording bucket. Keep the original JAR and unit files in place.

Record the current service configuration and boot state before the switch. These commands show environment file paths without printing their contents.

```bash
for facility in a90 n90; do
  unit="reds-tais-recorder@${facility}.service"
  systemctl show "$unit" -p FragmentPath -p DropInPaths -p User -p DynamicUser -p StateDirectory -p EnvironmentFiles -p UnitFileState -p ActiveState
done
java -version
aws --version
```

Check the actual queue, spool, bucket, region and credential settings locally. Verify that the durable broker queues have sufficient retention and space for the cutover. If using separate old and new spools, identify how to drain the old recorder's final open or sealed segments **before** stopping it. A clear broker backlog alone does not establish that the last local segment reached S3.

```bash
mvn -f server/tais/pom.xml package
sudo install -D -m 0644 server/tais/target/stars-tais-1.0-SNAPSHOT.jar /opt/stars/tais-shared.jar
sudo install -m 0644 server/tais/deploy/tais-shared.service /etc/systemd/system/
getent passwd stars-tais >/dev/null || sudo useradd --system --user-group --no-create-home --shell /usr/sbin/nologin stars-tais
sudo install -d -m 0755 /etc/stars
```

The example below uses **new pilot spool directories**. For in-place reuse, substitute the verified legacy paths and stable service identity. Leave legacy spool ownership intact.

```bash
sudo install -d -o stars-tais -g stars-tais -m 0700 /var/lib/tais-shared/{a90,n90}
sudo touch /etc/stars/tais-shared.env
sudo chown root:root /etc/stars/tais-shared.env
sudo chmod 0600 /etc/stars/tais-shared.env
sudoedit /etc/stars/tais-shared.env
sudoedit /etc/stars/tais-queues.json
sudo chown root:stars-tais /etc/stars/tais-queues.json
sudo chmod 0640 /etc/stars/tais-queues.json
sudo systemctl daemon-reload
```

In the JSON example above, replace the queue names with their exact broker names and set the corresponding spool paths to `/var/lib/tais-shared/n90` and `/var/lib/tais-shared/a90`. In the environment file, enter one `NAME=value` per line for `TAIS_JMS_URL`, `TAIS_VPN`, `TAIS_BUCKET`, `AWS_REGION`, and the JMS credential variables used by those two entries. Use the existing AWS credential mechanism under the shared service identity.

#### Cut over and verify

Stop only the pilot instances and confirm both consumers disconnect at the broker before starting the shared unit. Keep this interval short. The spool lock protects a directory; two services with different directories can still compete for the same broker queue.

```bash
sudo systemctl disable --now reds-tais-recorder@{a90,n90}.service
systemctl is-active reds-tais-recorder@{a90,n90}.service
```

When both report `inactive` and their broker connections are gone:

```bash
sudo systemctl start tais-shared.service
sudo journalctl -u tais-shared.service --since '10 minutes ago' --no-pager
systemctl show tais-shared.service -p ActiveState -p MemoryCurrent -p MemoryPeak -p NRestarts
sudo find /var/lib/tais-shared -name '*.ready' -printf '%TY-%Tm-%Td %TH:%TM %p\n' | sort
```

Look for a `Connected to TAIS queue …` entry for **each** configured queue. After the next five-minute UTC rollover with traffic, check for `Archived tais/v1/A90/…` and `Archived tais/v1/N90/…`, confirm the objects are readable in playback, and verify any outstanding legacy segments were archived. Watch broker queue depth, oldest-message age, oldest sealed file and CPU burst capacity through a busy period. When available, use an independently subscribed reference feed to compare JMS IDs and bodies across the cutover. A running service alone cannot establish message completeness.

Once verified, run `sudo systemctl enable tais-shared.service`. To expand, prepare the additional entries and spool directories first. Stop the corresponding old consumers, confirm disconnection, then restart the shared unit with the expanded JSON. A restart briefly disconnects every queue in that group.

#### Roll back

```bash
sudo systemctl disable --now tais-shared.service
systemctl is-active tais-shared.service
```

Confirm the shared consumers have disconnected. With **separate spools**, restart the old consumers immediately on their original directories. Drain the shared spools independently. With **reused spools**, restart the compatible legacy consumers against those directories and let them recover and upload the pending segments; only one process may hold a spool lock.

```bash
sudo systemctl start reds-tais-recorder@{a90,n90}.service
systemctl is-active reds-tais-recorder@{a90,n90}.service
```

Restore boot enablement only for units that were enabled before the pilot, using `sudo systemctl enable UNIT`. For separate shared spools, the following one-shot drain uses the same service account and environment file as the pilot. Keep the pilot JSON pointing at those directories until the drain succeeds.

```bash
sudo systemd-run --wait --collect --pipe --uid=stars-tais \
  --property=EnvironmentFile=/etc/stars/tais-shared.env --property=UMask=0077 \
  --setenv=AWS_PAGER= /usr/bin/java -jar /opt/stars/tais-shared.jar \
  --drain /etc/stars/tais-queues.json
```

On an upload or checksum error, retain the spool, correct the cause and rerun the drain. Confirm that the old services are consuming and archiving again, including records around the handover. Preserve the S3 objects written by both versions.

### Reading recordings in the desktop app

Set `TAIS_BUCKET` to the ArchiveBucket output and launch STARS with AWS CLI v2 on PATH. The CLI uses the normal AWS credential chain, including `AWS_PROFILE` and `AWS_REGION`. Give the playback identity `s3:ListBucket` for the `tais/v1/*` prefixes and `s3:GetObject` for objects under those prefixes. The bucket stays private.

For offline playback, set `STARS_TAIS_DIR` to a local directory containing the same `tais/v1/...` tree. This takes precedence over S3. With neither source configured the app continues to support weather-only playback.

`net/tais.h` exposes a per-pane cache for the source TRACON. On start or seek it prepares three minutes ahead using whole five-minute recorder windows. The cache refreshes listings for late uploads, reuses immutable parts, and retains the previous window for ten seconds after crossing a boundary. Read a half-open interval with `between(fromNs, untilNs)` on the owning thread. A missing result means the interval is not cached. A successful empty result is an archive gap. Deliveries retain their JMS metadata and decoded XML or binary bytes; redeliveries are preserved. Initial transport readiness includes both TAIS and weather, with the existing 60-second timeout.

To check a deployed bucket or a local archive independently of the radar, build `cmake --build build --target taischeck`, then run `build/net/taischeck N90 2026-11-20T23:59:00Z` with a UTC time in the recording. To exercise signed requests and paginated listings offline, run `python3 net/tests/s3.py build/net/taischeck` with AWS CLI v2 and zstd installed.
