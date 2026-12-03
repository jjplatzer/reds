"""Run against the installed AWS CLI and a loopback S3 endpoint; no AWS account needed."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
from urllib.parse import parse_qs, urlparse
from xml.etree import ElementTree as ET

START = "2026-11-20T23:59:00Z"
PREFIX = "tais/v1/N90/2026/11/20/23/2355-"
NEXT = "tais/v1/N90/2026/11/21/00/0000-"
objects = {}
for i, (prefix, stamp) in enumerate([(PREFIX, START), (PREFIX, START),
                                     (NEXT, "2026-11-21T00:01:59.999999999Z"),
                                     (NEXT, "2026-11-21T00:02:00Z")]):
    key = prefix + f"00000000-0000-0000-0000-{i:012d}.jsonl.zst"
    envelope = dict(version=1, receivedAt=stamp, sequence=i, writer="test", queue="Q",
                    messageId=str(i), jmsTimestamp=0, redelivered=False, root="Track",
                    facility="N90", encoding="text", body="<Track/>")
    objects[key] = subprocess.check_output(["zstd", "-cq"], input=json.dumps(envelope).encode()+b"\n")


class Server(BaseHTTPRequestHandler):
    def do_GET(self):
        request = urlparse(self.path)
        query = parse_qs(request.query)
        if not self.headers.get("Authorization", "").startswith("AWS4-HMAC-SHA256"):
            self.send_error(403)
            return
        if request.path.rstrip("/") == "/archive" and query.get("list-type") == ["2"]:
            prefix = query["prefix"][0]
            keys = sorted(key for key in objects if key.startswith(prefix))
            offset = int(query.get("continuation-token", ["0"])[0])
            listing = ET.Element("ListBucketResult")
            more = offset + 1 < len(keys)
            ET.SubElement(listing, "IsTruncated").text = str(more).lower()
            if more:
                ET.SubElement(listing, "NextContinuationToken").text = str(offset + 1)
            for key in keys[offset:offset+1]:
                ET.SubElement(ET.SubElement(listing, "Contents"), "Key").text = key
            body = ET.tostring(listing)
        else:
            key = request.path.removeprefix("/archive/")
            if key not in objects:
                self.send_error(404)
                return
            body = objects[key]
        self.send_response(200)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


with tempfile.TemporaryDirectory() as tmp, ThreadingHTTPServer(("127.0.0.1", 0), Server) as server:
    threading.Thread(target=server.serve_forever, daemon=True).start()
    env = {k:v for k,v in os.environ.items() if not k.startswith(("AWS_", "STARS_TAIS"))}
    env.update(TAIS_BUCKET="archive", AWS_REGION="us-east-1", AWS_ACCESS_KEY_ID="fixture",
               AWS_SECRET_ACCESS_KEY="fixture", AWS_EC2_METADATA_DISABLED="true",
               AWS_CONFIG_FILE=str(Path(tmp)/"config"), AWS_SHARED_CREDENTIALS_FILE=str(Path(tmp)/"credentials"),
               AWS_ENDPOINT_URL_S3=f"http://127.0.0.1:{server.server_port}", NO_PROXY="127.0.0.1")
    run = subprocess.run([sys.argv[1], "N90", START], env=env, capture_output=True, text=True, timeout=75)
    server.shutdown()
    print(run.stderr, end="")
    if run.returncode or "3 deliveries in 180 seconds" not in run.stderr:
        raise SystemExit(1)
