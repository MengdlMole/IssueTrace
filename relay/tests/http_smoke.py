# SPDX-License-Identifier: GPL-3.0-or-later
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time
from urllib import error, request

server, source = sys.argv[1:]
source = Path(source)
web_dir = source / "web" if (source / "web").is_dir() else source / "share" / "issuetrace-relay"
cli_dir = source / "cli" if (source / "cli").is_dir() else source / "bin"
tokens = {actor: actor + "x" * 40 for actor in ("alice", "bob", "assistant")}


def free_port():
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        return listener.getsockname()[1]


with tempfile.TemporaryDirectory(prefix="issuetrace-测试-") as directory:
    root = Path(directory)
    config = root / "members.json"
    config.write_text(json.dumps({
        "queues": {"triage": "Request intake"},
        "members": [{"id": actor, "label": actor.upper(), "automation": actor == "assistant",
                     "tokenSha256": hashlib.sha256(token.encode()).hexdigest()}
                    for actor, token in tokens.items()],
    }), encoding="utf-8")
    port = free_port()
    origin = f"http://127.0.0.1:{port}"
    http = request.build_opener(request.ProxyHandler({}))

    def call(path, actor=None, payload=None, status=200):
        headers = {"Authorization": "Bearer " + tokens[actor]} if actor else {}
        data = None
        if payload is not None:
            headers["Content-Type"] = "application/json"
            data = json.dumps(payload).encode("utf-8")
        try:
            with http.open(request.Request(origin + path, data=data, headers=headers), timeout=3) as response:
                assert response.status == status, (response.status, status)
                return response.read() if path in ("/", "/relay.css", "/relay.js") else json.load(response)
        except error.HTTPError as exc:
            assert exc.code == status, (exc.code, status, exc.read().decode("utf-8"))
            return json.load(exc)

    def start():
        process = subprocess.Popen(
            [server, str(root / "relay.sqlite3"), str(config), str(web_dir), str(port)],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        )
        try:
            for _ in range(45):
                if process.poll() is not None:
                    raise RuntimeError(process.communicate())
                try:
                    call("/health")
                    return process
                except OSError:
                    time.sleep(0.05)
            raise RuntimeError("Relay health check timed out")
        except BaseException:
            stop(process)
            raise

    def stop(process):
        process.terminate()
        try:
            process.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.communicate()

    process = start()
    try:
        assert b"IssueTrace Relay" in call("/")
        assert b"renderEvent" in call("/relay.js")
        assert b".workspace" in call("/relay.css")
        call("/api/v1/events", status=401)
        assert call("/api/v1/context", "bob")["actor"] == "bob"
        created = call("/api/v1/events", "assistant",
                       {"title": "支付超时", "queue": "triage", "tags": ["支付"]}, 201)
        endpoint = "/api/v1/events/" + str(created["id"])
        action = endpoint + "/actions"
        call(action, "assistant", {"type": "claim", "revision": 0, "checkpointMinutes": 5}, 403)
        call(action, "assistant", {"type": "propose", "revision": 0, "recipient": "alice", "offerMinutes": 5})
        call(action, "bob", {"type": "accept", "revision": 1, "checkpointMinutes": 5}, 409)
        call(action, "alice", {"type": "accept", "revision": 1, "checkpointMinutes": 5})
        call(action, "alice", {"type": "effort", "revision": 2, "minutes": 12})
        call(action, "alice", {"type": "progress", "revision": 3, "text": "已确认日志", "actor": "bob"})
        call(action, "alice", {"type": "propose", "revision": 4, "recipient": "assistant", "offerMinutes": 5})
        call(action, "assistant", {"type": "accept", "revision": 5, "checkpointMinutes": 5})
        call(action, "assistant", {"type": "progress", "revision": 6, "text": "影响已确认"})
        call(action, "assistant", {"type": "propose", "revision": 7, "recipient": "bob", "offerMinutes": 5})
        call(action, "bob", {"type": "accept", "revision": 8, "checkpointMinutes": 5})
        done = call(action, "bob", {"type": "complete", "revision": 9, "text": "验证通过"})
        assert done["status"] == "completed" and done["effortMinutes"] == 12
        assert done["history"][3]["actor"] == "alice"
        assert [stage["owner"] for stage in done["stages"]] == ["alice", "assistant", "bob"]
        new = call("/api/v1/events", "alice", {"title": "Next issue", "queue": "triage"}, 201)
        call(f"/api/v1/events/{new['id']}/actions", "assistant",
             {"type": "propose", "revision": 0, "recipient": "bob", "offerMinutes": 5}, 403)

        def claim(actor):
            try:
                call(f"/api/v1/events/{new['id']}/actions", actor,
                     {"type": "claim", "revision": 0, "checkpointMinutes": 5})
                return True
            except AssertionError as exc:
                if exc.args[0][0] != 409:
                    raise
                return False

        with concurrent.futures.ThreadPoolExecutor(2) as pool:
            assert sum(pool.map(claim, ("alice", "bob"))) == 1
        cli_result = subprocess.check_output(
            [sys.executable, str(cli_dir / "issuetrace-relay-cli"), "list", "--status", "completed"],
            env={**os.environ, "ISSUETRACE_RELAY_URL": origin, "ISSUETRACE_RELAY_TOKEN": tokens["bob"]},
            text=True, encoding="utf-8",
        )
        assert json.loads(cli_result)["events"][0]["title"] == "支付超时"
    finally:
        stop(process)
    process = start()
    try:
        restored = call(endpoint, "bob")
        assert restored == done
        assert restored["conclusion"] == "验证通过"
        call(action, "bob", {"type": "progress", "revision": 10, "text": "Too late"}, 409)
    finally:
        stop(process)
