"""Exercise the Desk client against a loopback fixture, without a Relay build."""
from http.server import BaseHTTPRequestHandler, HTTPServer
from io import BytesIO
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
from urllib.parse import urlsplit, parse_qs
import zipfile


class Handler(BaseHTTPRequestHandler):
    def do_POST(self):
        if self.path == "/api/v1/events/12/actions":
            assert self.headers["Authorization"] == "Bearer alice" + "x" * 40
            assert self.headers["Content-Type"] == "application/json"
            posts.append(json.loads(self.rfile.read(int(self.headers["Content-Length"]))))
            self.send_response(409 if mode == "taken" else 200)
            self.end_headers()
            self.wfile.write(b'{"id":12,"owner":"alice","revision":3,"status":"inProgress"}')
            return
        assert self.path == "/api/v1/events/12/desk-return"
        assert self.headers["Authorization"] == "Bearer alice" + "x" * 40
        assert self.headers["Content-Type"] == "application/octet-stream"
        posts.append(self.rfile.read(int(self.headers["Content-Length"])))
        if mode == "submit":
            self.server.key = self.headers["Idempotency-Key"]
            assert self.server.key
            self.send_error(502)
            return
        self.send_response(409 if mode == "race" else 200)
        self.end_headers()
        receipt = dict(id=12, owner="alice", revision=3)
        if mode == "propose":
            receipt["offer"] = dict(recipient="bob")
        if mode == "complete":
            receipt.update(status="completed", owner=None, stages=[dict(owner="alice")])
        self.wfile.write(json.dumps(receipt).encode())

    def do_GET(self):
        url = urlsplit(self.path)
        assert self.headers["Authorization"] == "Bearer alice" + "x" * 40
        assert "alice" + "x" * 40 not in self.path
        if mode == "expired" and url.path == "/api/v1/events":
            self.send_error(401)
            return
        if mode == "redirect":
            assert url.path == "/api/v1/capabilities"
            self.send_response(302)
            self.send_header("Location", "/forbidden")
            self.end_headers()
            return
        if url.path == "/api/v1/capabilities":
            reply = dict(target="relay", apiVersion=1, instanceId="a"*32, identity=dict(id="alice", role="user"),
                         deskReturn=dict(version=1, receipts=mode == "submit", onlineActionsV2=["propose", "complete"]),
                         inboxViews=[] if mode == "legacy" else ["available", "incoming"])
        elif url.path == "/api/v1/context":
            reply = dict(actor="alice", members=[dict(id="alice", label="Alice"), dict(id="bob", label="Bob")])
        elif url.path == "/api/v1/events/12/desk-return/receipt":
            assert mode == "submit" and self.headers["Idempotency-Key"] == self.server.key
            reply = dict(id=12, owner="alice", revision=3, submittedBy="alice", operation="progress")
        elif url.path == "/api/v1/events/12" and mode in ("history-final", "history-other"):
            reply = dict(id=12, revision=3, status="completed", owner=None, canDownload=True,
                         history=[dict(type="complete")],
                         stages=[dict(owner="alice" if mode == "history-final" else "bob")])
        elif url.path == "/api/v1/events/12":
            reply = dict(id=12, revision=4 if mode == "stale" else 2,
                         status="inProgress", owner="bob" if mode == "handoff" else "alice",
                         history=[dict(type="claim")], stages=[dict(owner="alice", effortMinutes=5)])
        elif url.path == "/api/v1/events" and "inbox" in parse_qs(url.query):
            query = parse_qs(url.query)
            assert "owner" not in query and "status" not in query
            assert query["inbox"] == [view]
            if mode == "poll":
                scans.append("incoming")
            offer = dict(sender="bob", recipient="alice") if view == "incoming" else None
            reply = dict(events=[dict(id=14 if mode == "poll" else 12,
                                      revision=1 + scans.count("incoming") if mode == "poll" else 2,
                                      title="测试", offer=offer,
                                      status="inProgress" if offer else "queued")])
        elif url.path == "/api/v1/events":
            query = parse_qs(url.query)
            assert query["owner"] == ["alice"] and query["status"] == ["inProgress"]
            more = "cursor" not in query
            if mode == "poll":
                scans.append("first" if more else "second")
                if scans.count("first") == 3:
                    self.send_error(503)
                    return
            if not more:
                assert query["cursor"] == ["123:13"]
            reply = dict(events=[dict(id=13 if more else 12, title="回调", status="inProgress",
                                      revision=2, owner="alice")], nextCursor="123:13" if more or mode == "repeated-cursor" else None)
        else:
            assert url.path == "/api/v1/events/12/material"
            manifest = dict(schema="issuetrace.relay-material", version=1, instanceId="a"*32, eventId=12,
                            revision=2, title="回调", tags=[], group="ops", handler="alice", attachments=[])
            if mode in ("submit", "available", "incoming", "propose", "complete", "history-final"):
                manifest["revision"] = 3
            else:
                manifest.update(mode)
            data = BytesIO()
            with zipfile.ZipFile(data, "w") as archive:
                for name in ["attachment/", "logs/", "event.md", "timeline.md"]:
                    archive.writestr(name, "" if name.endswith("/") else "内容")
                archive.writestr("manifest.json", json.dumps(manifest))
            reply = data.getvalue()
        self.send_response(200)
        self.end_headers()
        self.wfile.write(reply if isinstance(reply, bytes) else json.dumps(reply).encode())


with tempfile.TemporaryDirectory() as directory, HTTPServer(("127.0.0.1", 0), Handler) as server:
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        if len(sys.argv) > 2:
            mode, view, scans = "poll", "incoming", []
            result = subprocess.run([sys.argv[2], "--verify-team-poll",
                                     f"http://127.0.0.1:{server.server_port}"],
                                    env=dict(os.environ, QT_QPA_PLATFORM="offscreen"),
                                    timeout=15, capture_output=True)
            assert result.returncode == 0, (result.stderr, scans)
            assert scans == ["first", "second", "incoming"] * 2 + ["first"], scans
        ids = []
        for mode in ["redirect", "repeated-cursor", dict(handler="bob"), dict(eventId=13), dict(revision=3),
                     dict(instanceId="b"*32), {}, {}]:
            result = subprocess.run([sys.argv[1], f"http://127.0.0.1:{server.server_port}", directory],
                                    timeout=15, capture_output=True)
            expected = 2 if mode in ("redirect", "repeated-cursor") else 5 if mode else 0
            assert result.returncode == expected, result.stderr
            if mode:
                assert not any(p.is_file() for p in (Path(directory)/"attachments").rglob("*"))
            else:
                ids.append(result.stdout.strip())
        assert ids[0] and ids[0] == ids[1]
        for mode in ["legacy", "taken", "available", "incoming"]:
            posts = []
            view = "incoming" if mode == "incoming" else "available"
            result = subprocess.run([sys.argv[1], f"http://127.0.0.1:{server.server_port}",
                                     str(Path(directory) / mode), view], timeout=15, capture_output=True)
            assert result.returncode == (2 if mode in ["legacy", "taken"] else 0), result.stderr
            command = dict(type="accept" if view == "incoming" else "claim", checkpointMinutes=120,
                           instanceId="a"*32, revision=2)
            assert posts == ([] if mode == "legacy" else [command])
        for mode, expected in [("disconnect", 0), ("expired", 2), ("other-team", 2)]:
            result = subprocess.run([sys.argv[1], f"http://127.0.0.1:{server.server_port}", directory,
                                     mode], timeout=15, capture_output=True)
            assert result.returncode == expected, result.stderr
        for mode in ("history", "history-other", "history-final"):
            subprocess.run([sys.argv[1], f"http://127.0.0.1:{server.server_port}",
                            str(Path(directory) / mode), mode], timeout=15, check=True)
        package = Path(directory) / "update.itr"
        for mode in ["preview", "handoff", "stale", "wrong-instance", "race", "submit"]:
            posts = []
            header = dict(schema="issuetrace.desk-return", version=1, revision=2, eventId=12,
                          instanceId=("b" if mode == "wrong-instance" else "a") * 32,
                          progress="已定位", minutes=0, attachments=[dict(name="test.log", size=2, kind="log")])
            package.write_bytes(json.dumps(header).encode() + b"\n\x00\xff")
            result = subprocess.run([sys.argv[1], f"http://127.0.0.1:{server.server_port}", directory,
                                     str(package), mode], timeout=15, capture_output=True)
            assert result.returncode == (0 if mode in ["preview", "submit"] else 2), result.stderr
            assert posts == ([package.read_bytes()] if mode in ["race", "submit"] else [])
            if mode == "submit":
                assert result.stdout.strip() == ids[0]
        for mode in ("complete", "propose"):
            posts = []
            subprocess.run([sys.argv[1], f"http://127.0.0.1:{server.server_port}", str(Path(directory) / mode),
                            str(package), mode], timeout=15, check=True)
            assert len(posts) == 1
            encoded, body = posts[0].split(b"\n", 1)
            expected = dict(header, version=2, operation=mode, text=header["progress"])
            del expected["progress"]
            if mode == "propose":
                expected.update(recipient="bob", offerMinutes=45)
            assert body == b"\x00\xff" and json.loads(encoded) == expected
    finally:
        server.shutdown()
        thread.join()
