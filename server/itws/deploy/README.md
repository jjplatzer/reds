# ITWS recorder

One worker consumes a Solace JMS queue carrying any number of ITWS sites and products. Build from the checkout with Java 21+ and Maven:

    mvn -f server/itws/pom.xml package

Install the shaded target/stars-itws-1.0-SNAPSHOT.jar as /opt/stars/itws.jar and install AWS CLI v2 on the service PATH. Use an ITWS subscription queue dedicated to this recorder. Set the following in a root-owned, mode-0600 /etc/stars/itws.env:

    ITWS_JMS_URL=...
    ITWS_VPN=...
    ITWS_QUEUE=...
    SCDS_USERNAME=...
    SCDS_PASSWORD=...
    ITWS_BUCKET=<existing TAIS archive bucket name>
    AWS_REGION=<bucket region>

Give the worker AWS credentials through the CLI credential chain with s3:PutObject and s3:GetObject on the existing bucket's itws/* objects. Update the existing bucket stack using server/tais/deploy/bucket.cmake with its deployed stack name and region to apply the itws/ lifecycle rule and the retention period from config.yaml. Install itws.service in /etc/systemd/system, run systemctl daemon-reload, then systemctl enable --now itws. Put its dedicated /var/lib/stars-itws spool on persistent disk.

## Archive format

Objects have keys of the form itws/v1/SITE/YYYY/MM/DD/HH/HHmm-UUID.jsonl.zst. Windows use recorder receipt time in UTC. Read every part sharing the five-minute prefix. Size rollover (64 MiB of JSON lines) or recovery can yield multiple parts. Idle windows produce no empty objects.

Each line contains version, receivedAt, writer, sequence, queue, messageId, jmsTimestamp, redelivered, headers (JMS application properties), sites, encoding, and body. Text bodies retain their original characters. Byte bodies retain their original bytes as base64, including gzip encoding when supplied. Site partitions use product_header_itws_sites in the XML product header, then the ITWSsite message property if the XML supplies no usable sites. Unroutable messages go under unknown. A multi-site product is indexed once under each declared site with identical writer/sequence. Site is the ITWS feed identifier, which can differ from the airport, radar source or STARS facility.

The recorder stores every product type. The original geometry, TRP, rotation, offsets, grid padding, source and product timestamps remain available for playback. REDS applies rotation about the TRP including the grid offsets for its N90/JFK projection.

Delivery is at least once. JMS acknowledgement follows durable writes to every site partition. Use queue and JMS ID to identify broker redeliveries when available. Completed parts retry under a stable key until S3 confirms their SHA-256 checksum. Monitor oldest .ready age, disk space and broker backlog; 256 MiB of remaining spool space is the recorder's stop threshold. Unsupported JMS body types and deliveries over 32 MiB stop ingestion before acknowledgement.

## Desktop playback

For a facility served by a site in `swim.itws.facilities` in config.yaml, select **Use ITWS WX** in the radar window's Settings menu or press **Option+Shift+W** (Alt+Shift+W on other platforms). The switch applies to that window. Playback uses the same AWS CLI credentials and bucket as TAIS by default. Set `ITWS_BUCKET` for a separate bucket, or `STARS_ITWS_DIR` for an offline archive root containing `itws/v1/...`. A shared offline root set via `STARS_TAIS_DIR` also works. A playback identity needs ListBucket for the ITWS prefixes and GetObject on the matching objects.

The renderer uses precipitation product 9850. Its six levels follow the existing WX buttons, brightness settings, and stipple selection. An archive gap, expired product, or clear grid leaves the scope clear while ITWS is selected. Toggle the setting off to return to MRMS.
