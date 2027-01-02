# SFDPS recorder

One Solace session reads the Flight FIXM and Airspace AIXM queues. Use
separate durable subscriptions and one active consumer per queue. The ZLA
pilot uses ZLA as the flight source and all centers for airspace.

Enable the optional En Route General Message Publication queue with
`SFDPS_ERGMP_QUEUE`. It carries GH, HE, HO, HS and UI messages under
NAS-JMSDD-4309-001 Rev G §5.3.4. Expect long quiet intervals.

For nationwide altimeter data, add a Simple XML En Route Airspace Data
Publication subscription with HA and DBRTAI together. See NAS-JMSDD-4309-001
Rev G §§5.3.2.4 and 5.3.2.6. AIXM omits these products. Multiple centers
can report the same station. Preserve source, observation time, reported
value and missing reports when reconciling observations.

## Install on Ubuntu 24.04 amd64

Select `sfdps` in the Go recorders workflow on main. Verify the archive
digest against the workflow log, extract into an empty directory and run
`sha256sum -c SHA256SUMS` and `ldd sfdps`. Install CA certificates and
OpenSSL 3. Use a private bucket with the lifecycle rule in
`server/tais/deploy/bucket.yaml` and grant s3:PutObject and s3:GetObject
on `sfdps/v1/*`. Set the default AWS profile in /etc/stars/awscredentials.
Keep that file and /etc/stars/sfdps.env root-owned with mode 0600.

Example /etc/stars/sfdps.env

```ini
AWS_REGION=eu-central-1
SFDPS_BUCKET=<private bucket>
SFDPS_JMS_URL=tcps://ems4.swim.faa.gov:55443
SFDPS_VPN=FDPS
SFDPS_FIXM_QUEUE=<flight FIXM queue>
SFDPS_AIXM_QUEUE=<airspace AIXM queue>
# SFDPS_ERGMP_QUEUE=<optional general messages queue>
# SFDPS_ERADP_QUEUE=<optional airspace Simple XML queue>
SCDS_USERNAME=<username>
SCDS_PASSWORD=<password>
```

```sh
sudo install -D -m 0755 sfdps /opt/stars/sfdps
sudo install -m 0644 deploy/reds-sfdps-recorder.service /etc/systemd/system/
sudo systemd-analyze verify /etc/systemd/system/reds-sfdps-recorder.service
sudo systemctl daemon-reload
sudo systemctl enable --now reds-sfdps-recorder
sudo journalctl -fu reds-sfdps-recorder
```

Check per-stream counters and verified upload keys. Messages are acknowledged
after journal sync. Retries may duplicate deliveries. Watch free space under
/var/lib/stars-sfdps and broker retention during outages. Writes pause below
8 GiB free space. Before updates or queue changes stop the service and run
`sudo deploy/drain` with the outgoing binary. Verify the spool drained before
replacing the binary or configuration.

## Read the archive

Keys use `sfdps/v1/<FIXM|AIXM|ERADP|ERGMP>/YYYY/MM/DD/HH/HHMM-<uuid>.jsonl.zst`
by UTC receipt time. Read every part of each five-minute window, including
splits at 512 MiB and restarts. The zstd skippable index follows the SMES
layout. Fetch bytes 0–4095 and read the little-endian uint32 payload size
at offset 4. Read that many bytes from offset 8 as space-padded JSON.
Each source center or `unknown` maps to an absolute offset and compressed
length for one zstd frame. A streaming decoder can read the entire file.

Each row preserves the XML payload, receipt time, selected FDPS properties
and writer sequence. The queue field identifies the product. Facility is
the source center. Consumers must account for both track cadences and
authority flags. Treat the archive as private flight data.

## Reconstruct a center from archived FIXM

The optional OCaml command runs offline. The Go recorder writes the archive
independently. From the repository root, install zstd and use an OCaml 4.14
or newer switch with the following packages.

```sh
opam install dune xmlm base64 yojson ptime
dune runtest --root server/sfdps/replay
dune build --root server/sfdps/replay replay.exe
zstd -dc part1.jsonl.zst part2.jsonl.zst |
  server/sfdps/replay/_build/default/replay.exe ZLA > /private/path/zla.jsonl
```

Supply one bounded session in receipt order. Merge overlapping parts by
receipt time before replay. The process retains state per center and GUFI
for the session. It emits JSONL snapshots on supported updates. Use
`receivedAt` for availability, `at` for the event timestamp and
`position.at` for the last known position. A position can be older than
the event. No interpolation or automatic track expiry is applied.

Track updates (TH) include location, altitude, speed and controlling unit.
Repeated or older position timestamps are ignored. Handoffs (OH) keep the
pending receiver separate from the current controller. The tool also
handles interim altitude (LH), flight plan route text (FH, AH, HU), track
drops (RH), cancellations (CL) and arrivals (HV). Both authority classes
are retained with the original event flag. The tool represents the selected
center's view. It skips records without a GUFI, source, matching center or
timestamp and does not infer sector staffing or merge AIXM configuration.
Keep output under the same access controls as the source archive.
