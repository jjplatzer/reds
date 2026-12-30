# Nationwide SMES recorder

One Solace session reads two durable STDDS subscriptions with separate
journals. AT carries ASDE-X/ASSC position reports and SE carries surface
movement events. Preserve the order of AT deltas within each airport. Wait
for a full report for each track after a gap before applying deltas.

## Lightsail installation

Use Ubuntu 24.04 amd64 with CA certificates and OpenSSL 3. In the **Go
recorders** workflow on main, select `smes` or `coordination`. Download
`smes-linux-amd64`, compare the tarball digest with the workflow log and
extract into an empty directory. Check `sha256sum -c SHA256SUMS` and
`ldd smes` before installation.

Use a private bucket with the `smes/v1/` expiration rule from
`server/tais/deploy/bucket.yaml`. The AWS identity needs `s3:PutObject`
and `s3:GetObject` for `smes/v1/*`. Set up the default profile in
`/etc/stars/awscredentials`. Keep both that file and `/etc/stars/smes.env`
root-owned with mode 0600. Supply these environment settings in the latter.

```ini
AWS_REGION=eu-central-1
SMES_BUCKET=<private bucket>
SMES_JMS_URL=tcps://ems4.swim.faa.gov:55443
SMES_VPN=STDDS
SMES_AT_QUEUE=<position reports queue>
SMES_SE_QUEUE=<surface movement events queue>
SCDS_USERNAME=<username>
SCDS_PASSWORD=<password>
```

Use one consumer per queue. The unit manages `SMES_SPOOL` under
`/var/lib/stars-smes`. TLS verifies the host, expiry and trust chain
using `/etc/ssl/certs` or `SMES_TRUST_STORE`.

```sh
sudo install -D -m 0755 smes /opt/stars/smes
sudo install -m 0644 deploy/reds-smes-recorder.service /etc/systemd/system/
sudo systemd-analyze verify /etc/systemd/system/reds-smes-recorder.service
sudo systemctl daemon-reload
sudo systemctl enable --now reds-smes-recorder
sudo journalctl -fu reds-smes-recorder
```

Check the minute counters for received and acknowledged deliveries and the
verified keys after the next five-minute boundary. Acknowledgement follows
journal sync. Each part stays local until a conditional PUT and checksum
verification succeed. Retries can duplicate deliveries. Watch free disk
during S3 outages. Below 8 GiB the recorder pauses writes and retries,
leaving affected deliveries unacknowledged. Check broker retention too.

To update or roll back, stop the unit, run `sudo deploy/drain` with the
outgoing binary and confirm the spool is drained before replacing it.
Keep spools and credentials in place. Start the unit and verify delivery.

## Reading the archive

Keys use `smes/v1/<stream>/YYYY/MM/DD/HH/HHMM-<uuid>.jsonl.zst` in UTC
by receipt time. Each nonempty five-minute window normally produces one
object per stream. Read all parts after restarts or 512 MiB journal splits.

Fetch bytes 0–4095. The first eight bytes are two little-endian uint32
values, zstd skippable magic `0x184D2A50` and the index payload size.
Fetch additional bytes if the payload extends past that page. Decode the
space-padded JSON object starting at byte 8. Each airport maps to
`[absoluteOffset, compressedLength]` for one complete zstd frame.
Request that inclusive byte range ending at offset plus length minus one.
A normal streaming zstd decoder can also read the whole file.

Each decompressed line preserves the original message body (text or
base64), selected JMS properties, receipt time and writer sequence.
`queue` is the stream code. `facility` is the normalized airport from the
JMS header or `unknown` when absent or invalid. Preserve original headers
when checking sequence continuity within a publication stream.
