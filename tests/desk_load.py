"""Run the Desk UI with a temporary workspace and paged loopback fixture."""
import json
import os
import subprocess
import sys
import threading
from http.server import BaseHTTPRequestHandler, HTTPServer
from urllib.parse import parse_qs, urlsplit


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        url = urlsplit(self.path)
        query = parse_qs(url.query)
        if url.path == "/api/v1/capabilities":
            result = dict(target="relay", apiVersion=1, instanceId="a" * 32,
                          identity=dict(id="alice", role="user"), inboxViews=["incoming"])
        elif query.get("inbox") == ["incoming"]:
            result = dict(events=[])
        else:
            assert url.path == "/api/v1/events" and query.get("owner") == ["alice"]
            start = int(query.get("cursor", ["1"])[0])
            result = dict(events=[dict(id=i, revision=1 + (i % 2 == 0), owner="alice",
                                       status="inProgress", title=f"事件 {i}")
                                  for i in range(start, start + 100)],
                          nextCursor=str(start + 100) if start < 901 else None)
        self.send_response(200)
        self.end_headers()
        self.wfile.write(json.dumps(result).encode())


if __name__ == "__main__":
    with HTTPServer(("127.0.0.1", 0), Handler) as server:
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            subprocess.run([sys.argv[1], "--verify-team-load", f"http://127.0.0.1:{server.server_port}"],
                           env=dict(os.environ, QT_QPA_PLATFORM="offscreen"), check=True, timeout=60)
        finally:
            server.shutdown()
