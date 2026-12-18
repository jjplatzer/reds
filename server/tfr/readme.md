# Nationwide TFR observations

The standalone Go collector polls the FAA WFS, national TFR list and individual NOTAM XML documents every five minutes. Its persistent HTTP service supports both live geometry and historical playback. A long-running service keeps the endpoints available and lets pending uploads retry while collection continues. The Go module uses the standard library. The service invokes zstd and AWS CLI v2 as child processes.

## Archive and time

All display modes share one archive in the existing private playback bucket.

```text
tfr/v1/latest.json.zst
tfr/v1/snapshots/YYYY/MM/DD/HH/YYYYMMDDHHmmss.nnnnnnnnn-SHA256.json.zst
tfr/v1/index/REVERSESTAMP-SHA256
```

The version-1 JSON envelope extends the original local snapshot. All times are UTC.

| Field | Meaning |
| --- | --- |
| version, lastSuccess, pollSeconds | Schema version, observation time at successful completion of FAA collection, configured poll cadence |
| source, listSource, detailSource | WFS URL, list URL and XML URL template |
| featureCount, notamCount | WFS feature count and distinct full WFS NOTAM keys. The national list can include additional notices without geometry. |
| geojson | Complete enriched FeatureCollection with original coordinates, holes, WFS properties, ARTCC, category, location and schedules for individual polygon parts |
| list | Complete FAA national list with original IDs, descriptions and creation dates |
| details | Map keyed by short NOTAM ID. Each entry contains original XML, available HTTP validators and parsed areas in XML order with FAA area ID and schedule. Each area also carries its available altitude values, references, units and inclusion flags. Polygon part schedules carry areaIndices into this array when a match exists. XML retains vertical limits, units, altitude references, inclusivity, identifiers, replacement relationships and source wording where provided. |

Observation time determines what REDS knew. For playback time *t*, select the latest archived observation at or before *t*, then evaluate its area intervals at *t*. Intervals include their start and exclude their end. Future restrictions are collected. Daily and overnight UTC recurrences are expanded within their validity bounds. Unsupported schedules, uncertain bounds and unmatched polygon parts are explicitly unknown. Coincident areas can have disjoint windows. The FAA XML and geometry retain the source information for later interpretation.

The collector matches each WFS outer ring to XML within the same NOTAM. It requires equal vertex counts and a one-to-one cyclic alignment in either direction, allowing up to 0.5 m per vertex for coordinate precision differences. Identical XML footprints share their schedules. Multiple distinct matches leave the polygon unknown. This applies at collection time. Historical playback retains the associations stored in each immutable snapshot.

A subsequent observation can remove or amend a restriction. Earlier observations continue to describe the earlier publication. A normal polling interval introduces up to roughly one poll of uncertainty after an upstream change, plus download time. FAA publication delay, inconsistent publication across the three feeds and outages can extend that gap. Changes made and withdrawn between polls may never be observed. The list has no independent total or snapshot transaction across feeds. The collector checks WFS totals, list membership, XML identity and structure. An empty observation requires a count-confirmed empty WFS collection and an explicit empty national list.

The uploader compresses each observation once, fsyncs and renames a pending file, then uploads it in observation order. The filename includes SHA-256 of the compressed bytes. Conditional PUT prevents replacement of historical objects. A HEAD checksum must match before publishing the empty index marker, updating latest or removing the pending file. Retrying after a lost response uses the same keys and checksum. Equal observation times use the lexicographically smallest digest. Use **one writer per bucket prefix**, with a persistent locked spool. This also serializes updates to latest. The current bucket template has retention rules for TAIS and ITWS only. TFR history accumulates until an operator establishes a coordinated retention policy for snapshots and markers.

## HTTP playback contract

Bind to loopback by default. Give REDS the HTTPS address of a read-only reverse proxy to these GET endpoints. Keep the bucket private and the AWS credential chain on the service. The repository's TAIS/ITWS deployment provisions a private S3 bucket and its desktop readers use bucket listing. This service performs listing on the server. An existing CloudFront distribution can front the HTTP origin. Forward the complete `at` query string and disable caching for these dynamic paths, including error responses.

| Endpoint | Response |
| --- | --- |
| /v1/snapshot | Latest locally collected complete envelope, including an observation awaiting upload |
| /v1/tfrs | Original live GeoJSON endpoint and freshness headers |
| /v1/status, /healthz | Readiness, last success, freshness, pending files/bytes, free disk and last refresh/upload error. Health returns 503 when degraded. |
| /v1/lookup?at=RFC3339 | Lightweight archive discovery returning observedAt, private object key and compressed SHA-256. A client can reuse a previously downloaded observation when its digest matches. |
| /v1/playback?at=RFC3339 | JSON with snapshot, stale, parts and areas. parts[feature][polygon] is active, inactive or unknown. Polygon holes belong to their outer polygon. areas[NOTAM][area] gives the equivalent status for XML areas, including list-only notices. |

Lookups cost one bounded S3 list request. The index represents UTC year through nanosecond with each digit complemented (0 ↔ 9). Listing the index prefix with StartAfter equal to the complemented query stamp and MaxKeys=1 returns the correct predecessor across hours, days and outages. Playback additionally downloads and verifies that immutable object. Forward and backward seeks use the same rule. Re-evaluate the selected snapshot's schedules when moving the playback clock even if the digest stays the same.

An HTTP 200 response with zero features and an empty list means confirmed empty. HTTP 404 means no indexed observation at or before the timestamp. A snapshot older than three of its recorded polling intervals yields 200 with stale=true. HTTP 400 indicates an invalid timestamp. HTTP 503 indicates an unavailable archive or a busy playback reader. Retry busy reads. Historical endpoints never fall back to the live cache. Only one historical request runs at a time to bound memory and CLI processes.

## Build and installation

For Linux amd64, open **Actions → TFR collector**. Relevant pushes to `main` publish a build after race tests and vet pass. To refresh it manually, choose **Run workflow** on `main`. Pull requests and other branches only run validation. The workflow never deploys.

Download and extract `reds-tfr-linux-amd64-<run ID>-<attempt>` from the successful run. On the Lightsail host, run the following in the extracted directory before installation. The install step restores executable permissions.

```sh
sha256sum -c SHA256SUMS && install -m 0755 reds-tfr /tmp/reds-tfr
```

After a successful upload, the workflow removes older main-branch TFR deployment artifacts. The remaining artifact expires after 30 days. Keep a separate copy of the previous binary for rollback.

Alternatively, build directly from `server/tfr` with Go 1.22 or newer and zstd installed.

```sh
go test -race ./...
CGO_ENABLED=0 GOOS=linux GOARCH=amd64 go build -trimpath -o /tmp/reds-tfr .
```

Use GOARCH=arm64 for an ARM Lightsail instance (check with uname -m). Install the matching Linux zstd binary and a current AWS CLI v2 with s3api put-object --if-none-match and SHA-256 checksum support on the service PATH. Provision a dedicated system user and protected configuration directory. Example installation on the host:

```sh
sudo useradd --system --home-dir /var/lib/reds-tfr --shell /usr/sbin/nologin reds-tfr
sudo install -d /opt/stars /etc/stars
sudo install -m 0755 /tmp/reds-tfr /opt/stars/reds-tfr
sudo install -m 0644 reds-tfr.service /etc/systemd/system/
sudo install -m 0600 /dev/null /etc/stars/tfr.env
```

Create the environment file only on first installation. Preserve the existing file on upgrades. Example /etc/stars/tfr.env:

```ini
TFR_BUCKET=existing-playback-bucket
AWS_REGION=us-east-1
TFR_POLL_INTERVAL=5m
TFR_XML_WORKERS=3
TFR_HTTP_ADDR=127.0.0.1:8790
TFR_STATE_PATH=/var/lib/reds-tfr/snapshot.json
TFR_SPOOL=/var/lib/reds-tfr/pending
TFR_SPOOL_BYTES=1073741824
```

Set the bucket and its actual region. Follow the TAIS/ITWS AWS CLI credential chain with a dedicated identity. For a credentials file, set AWS_SHARED_CREDENTIALS_FILE to an absolute path readable only by reds-tfr outside /home, for example /etc/stars/tfr-credentials. Substitute the bucket name in policy.json and grant that identity the included list, get and put permissions. The existing bucket uses SSE-S3. Its public-access blocks can remain enabled. The service requires no JMS credentials. Unset TFR_BUCKET for a local-only manual run. The installed archive unit requires a nonempty bucket.

TFR_XML_WORKERS accepts 1–8 and the poll interval must be at least one minute. TFR_ALLOW_EMPTY=false can further disallow confirmed empty observations. HTTP requests have a 40-second timeout and each collection has a poll-interval deadline. XML uses conditional requests when the server supplies validators. Limits include 32 MiB for WFS, 4 MiB for the list, 2 MiB per XML, 32 MiB aggregate XML and 200 distinct detail downloads. Archives use one compression thread. Upload retries back off from one second to five minutes.

Place the spool and state on persistent storage. The default spool cap is 1 GiB with a 256 MiB filesystem reserve. On exhaustion collection reports failure and preserves pending files. New observations can be missed until space is available. Monitor /healthz and free space, restore S3 connectivity or increase storage, then allow recovery. Restart naturally replays the pending queue. Keep the spool with its original bucket during recovery.

```sh
sudo systemctl daemon-reload
sudo systemctl enable --now reds-tfr
curl -fsS http://127.0.0.1:8790/healthz
journalctl -u reds-tfr -n 40
```

To verify an archived observation using an authorized operator identity and the service URL:

```sh
base=http://127.0.0.1:8790
at=$(date -u +%Y-%m-%dT%H:%M:%SZ)
curl -fsSG "$base/v1/lookup" --data-urlencode "at=$at" > /tmp/tfr-lookup.json
key=$(jq -er .key /tmp/tfr-lookup.json)
aws s3api head-object --bucket "$TFR_BUCKET" --key "$key" --checksum-mode ENABLED
aws s3api get-object --bucket "$TFR_BUCKET" --key "$key" /tmp/tfr-verified.zst
test "$(sha256sum /tmp/tfr-verified.zst | cut -d' ' -f1)" = "$(jq -r .sha256 /tmp/tfr-lookup.json)"
zstd -dc /tmp/tfr-verified.zst | jq '{version,lastSuccess,featureCount,notamCount}'
curl -fsSG "$base/v1/playback" --data-urlencode "at=$at" | jq '{stale,observed:.snapshot.lastSuccess}'
```

Before upgrades, retain the previous binary, unit and environment. To roll back, stop reds-tfr, preserve /var/lib/reds-tfr (including pending files), restore the saved files, run systemctl daemon-reload and start reds-tfr. If rolling back the first installation, disable the unit with systemctl disable --now reds-tfr and keep the spool and bucket objects for recovery. The legacy live-only binary cannot drain this spool.
