# Nationwide TDES recorder

One Solace session reads the durable STDDS Tower Departure Event queue
(DE). Clearance delivery does not establish a STARS departure release.
Treat optional enhanced flight-plan data marked stale accordingly.

## Lightsail installation

Use Ubuntu 24.04 amd64 with CA certificates and OpenSSL 3. In the **Go
recorders** workflow on main, select `tdes` or `coordination`. Download
`tdes-linux-amd64`, compare the tarball digest with the workflow log and
extract into an empty directory. Check `sha256sum -c SHA256SUMS` and
`ldd tdes` before installation.

Use a private bucket with the `tdes/v1/` expiration rule from
`server/tais/deploy/bucket.yaml`. The AWS identity needs `s3:PutObject`
and `s3:GetObject` for `tdes/v1/*`. Set up the default profile in
`/etc/stars/awscredentials`. Keep both that file and `/etc/stars/tdes.env`
root-owned with mode 0600. Supply these environment settings in the latter.

```ini
AWS_REGION=eu-central-1
TDES_BUCKET=<private bucket>
TDES_JMS_URL=tcps://ems4.swim.faa.gov:55443
TDES_VPN=STDDS
TDES_DE_QUEUE=<tower departure events queue>
SCDS_USERNAME=<username>
SCDS_PASSWORD=<password>
```

Use one consumer per queue. The unit manages `TDES_SPOOL` under
`/var/lib/stars-tdes`. TLS verifies the host, expiry and trust chain
using `/etc/ssl/certs` or `TDES_TRUST_STORE`.

```sh
sudo install -D -m 0755 tdes /opt/stars/tdes
sudo install -m 0644 deploy/reds-tdes-recorder.service /etc/systemd/system/
sudo systemd-analyze verify /etc/systemd/system/reds-tdes-recorder.service
sudo systemctl daemon-reload
sudo systemctl enable --now reds-tdes-recorder
sudo journalctl -fu reds-tdes-recorder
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

Keys use `tdes/v1/<stream>/YYYY/MM/DD/HH/HHMM-<uuid>.jsonl.zst` in UTC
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
