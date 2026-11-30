# SPDX-License-Identifier: GPL-3.0-or-later
import concurrent.futures
import hashlib
import io
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time
import zipfile
from urllib import error, parse, request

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
                     "role": "admin" if actor == "alice" else "user",
                     "tokenSha256": hashlib.sha256(token.encode()).hexdigest()}
                    for actor, token in tokens.items()],
    }), encoding="utf-8")
    port = free_port()
    origin = f"http://127.0.0.1:{port}"
    http = request.build_opener(request.ProxyHandler({}))

    def call(path, actor=None, payload=None, status=200, cookie=None):
        headers = {"Authorization": "Bearer " + tokens[actor]} if actor else {}
        if cookie:
            headers["Cookie"] = cookie
        data = None
        if payload is not None:
            headers["Content-Type"] = "application/json"
            data = json.dumps(payload).encode("utf-8")
        try:
            with http.open(request.Request(origin + path, data=data, headers=headers), timeout=3) as response:
                assert response.status == status, (response.status, status)
                if path.endswith("/material"):
                    assert response.headers["Content-Type"] == "application/zip"
                    assert response.headers["Content-Disposition"].startswith("attachment;")
                    return response.read()
                return response.read() if path in ("/", "/relay.css", "/relay.js") else json.load(response)
        except error.HTTPError as exc:
            assert exc.code == status, (exc.code, status, exc.read().decode("utf-8"))
            return json.load(exc)

    def browser_session(actor):
        login = request.Request(origin + "/api/v1/session", data=b"{}", headers={
            "Authorization": "Bearer " + tokens[actor], "Content-Type": "application/json",
        })
        with http.open(login, timeout=3) as response:
            cookie = response.headers["Set-Cookie"]
            assert all(flag in cookie for flag in ("HttpOnly", "Secure", "SameSite=Strict", "Path=/api/v1/"))
            assert tokens[actor] not in cookie
            return cookie.split(";", 1)[0]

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
        assert b"#detail-view" in call("/relay.css")
        call("/api/v1/events", status=401)
        call("/api/v1/session", payload={}, status=401)
        assert call("/api/v1/context", "bob")["actor"] == "bob"
        browser = browser_session("alice")
        assert call("/api/v1/context", cookie=browser)["role"] == "admin"
        assert "members" in call("/api/v1/admin", cookie=browser)
        call("/api/v1/session/logout", payload={}, cookie=browser)
        call("/api/v1/context", status=401, cookie=browser)
        created = call("/api/v1/events", "assistant",
                       {"title": "支付超时", "queue": "triage", "tags": ["支付"]}, 201)
        endpoint = "/api/v1/events/" + str(created["id"])
        action = endpoint + "/actions"
        call(endpoint + "/material", "alice", status=403)
        call(action, "assistant", {"type": "claim", "revision": 0, "checkpointMinutes": 5}, 403)
        call(action, "assistant", {"type": "propose", "revision": 0, "recipient": "alice", "offerMinutes": 5})
        call(action, "bob", {"type": "accept", "revision": 1, "checkpointMinutes": 5}, 409)
        call(action, "alice", {"type": "accept", "revision": 1, "checkpointMinutes": 5})
        call(action, "alice", {"type": "effort", "revision": 2, "minutes": 12})
        call(action, "alice", {"type": "progress", "revision": 3, "text": "已确认日志", "actor": "bob"})
        with zipfile.ZipFile(io.BytesIO(call(endpoint + "/material", "alice"))) as material:
            assert material.testzip() is None
            assert set(material.namelist()) == {"event.md", "timeline.md", "manifest.json", "attachment/", "logs/"}
            manifest = json.loads(material.read("manifest.json"))
            assert manifest["schema"] == "issuetrace.relay-material" and manifest["version"] == 1
            assert manifest["eventId"] == created["id"] and manifest["revision"] == 4
            assert manifest["handler"] == "alice" and manifest["completedAt"] is None
            assert "已确认日志" in material.read("event.md").decode("utf-8")
            assert "接受接力" in material.read("timeline.md").decode("utf-8")
        call(action, "alice", {"type": "propose", "revision": 4, "recipient": "assistant", "offerMinutes": 5})
        call(action, "assistant", {"type": "accept", "revision": 5, "checkpointMinutes": 5})
        call(action, "assistant", {"type": "progress", "revision": 6, "text": "影响已确认"})
        call(action, "assistant", {"type": "propose", "revision": 7, "recipient": "bob", "offerMinutes": 5})
        call(action, "bob", {"type": "accept", "revision": 8, "checkpointMinutes": 5})
        done = call(action, "bob", {"type": "complete", "revision": 9, "text": "验证通过"})
        assert done["status"] == "completed" and done["effortMinutes"] == 12
        assert done["history"][3]["actor"] == "alice"
        assert [stage["owner"] for stage in done["stages"]] == ["alice", "assistant", "bob"]
        call(endpoint + "/material", "alice", status=403)
        with zipfile.ZipFile(io.BytesIO(call(endpoint + "/material", "bob"))) as material:
            assert json.loads(material.read("manifest.json"))["completedAt"] == done["completedAt"]
            assert "验证通过" in material.read("event.md").decode("utf-8")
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
        working = call(f"/api/v1/events/{new['id']}", "alice")

        def search(**query):
            return call("/api/v1/events?" + parse.urlencode(query), "alice")

        assert [item["id"] for item in search(q="next ISSUE", owner=working["owner"], group="triage")["events"]] == [new["id"]]
        assert [item["id"] for item in search(q="超时", tag="支付", status="completed",
            dateField="completed", **{"from": done["completedAt"], "until": done["completedAt"] + 1})["events"]] == [done["id"]]
        assert search(dateField="completed", until=done["completedAt"])["events"] == []
        assert search(tag="付")["events"] == []
        assert search(sort="completed", order="asc")["events"][0]["id"] == done["id"]
        assert search(sort="completed", order="desc")["events"][0]["id"] == done["id"]
        call("/api/v1/events?from=2&until=1", "alice", status=400)
        call("/api/v1/events?sort=created&cursor=wrong", "alice", status=400)
        cli_result = subprocess.check_output(
            [sys.executable, str(cli_dir / "issuetrace-relay-cli"), "list", "--status", "completed"],
            env={**os.environ, "ISSUETRACE_RELAY_URL": origin, "ISSUETRACE_RELAY_TOKEN": tokens["bob"]},
            text=True, encoding="utf-8",
        )
        assert json.loads(cli_result)["events"][0]["title"] == "支付超时"
        batch_ids = []
        for index in range(103):
            item = call("/api/v1/events", "alice", {"title": f"分页 {index}", "group": "triage"}, 201)
            batch_ids.append(item["id"])
        page = search(q="分页", sort="created", order="asc")
        assert page["nextCursor"] and [item["id"] for item in page["events"]] == batch_ids[:100]
        tail = search(q="分页", sort="created", order="asc", cursor=page["nextCursor"])
        assert tail["nextCursor"] is None and [item["id"] for item in tail["events"]] == batch_ids[100:]
        assert [item["id"] for item in search(q="支付超时", sort="created", order="desc")["events"]] == [done["id"]]
        legacy = search(q="分页")
        assert [item["id"] for item in search(q="分页", before=legacy["nextBefore"])["events"]] == batch_ids[2::-1]
        assert done["group"] == done["queue"] == "triage"
        admin = "/api/v1/admin"
        group = {"type": "saveGroup", "id": "payments", "label": "支付业务"}
        call(admin, status=401)
        call(admin, "bob", status=403)
        call(admin, "bob", group, 403)
        call(admin, "assistant", group, 403)
        call(admin, "alice", group)
        call(admin, "alice", group, 409)
        call(admin, "alice", {"type": "addTag", "tag": "回调"})
        issued = call(admin, "alice", {"type": "addMember", "id": "carol", "label": "小陈", "role": "user"})
        tokens["carol"] = issued["token"]
        assert len(tokens["carol"]) == 64
        context = call("/api/v1/context", "carol")
        assert context["role"] == "user" and context["groups"]["payments"] == "支付业务"
        assert context["tags"] == ["回调"]
        assert all("tokenSha256" not in member for member in call(admin, "alice")["members"])
        call("/api/v1/events", "carol", {"title": "No", "group": "payments", "tags": ["未知"]}, 400)
        payment_event = call("/api/v1/events", "carol",
                             {"title": "支付回调", "group": "payments", "tags": ["回调"]}, 201)
        assert [event["id"] for event in call("/api/v1/events?group=payments", "alice")["events"]] == [payment_event["id"]]
        call(admin, "alice", {"type": "saveGroup", "id": "payments", "label": "支付", "edit": True})
        call(admin, "alice", {"type": "archiveGroup", "id": "payments"})
        call(admin, "alice", {"type": "archiveGroup", "id": "triage"}, 400)
        call("/api/v1/events", "carol", {"title": "No", "group": "payments"}, 400)
        call(admin, "alice", {"type": "removeTag", "tag": "回调"})
        tokens["old-carol"] = tokens["carol"]
        browser = browser_session("carol")
        call(admin, status=403, cookie=browser)
        tokens["carol"] = call(admin, "alice", {"type": "rotateToken", "id": "carol"})["token"]
        call("/api/v1/context", "old-carol", status=401)
        call("/api/v1/context", status=401, cookie=browser)
    finally:
        stop(process)
    process = start()
    try:
        restored = call(endpoint, "bob")
        assert restored == done
        assert restored["conclusion"] == "验证通过"
        call(action, "bob", {"type": "progress", "revision": 10, "text": "Too late"}, 409)
        context = call("/api/v1/context", "carol")
        assert context["tags"] == [] and "payments" not in context["groups"]
        assert context["groupLabels"]["payments"] == "支付"
        assert call(f"/api/v1/events/{payment_event['id']}", "carol")["tags"] == ["回调"]
        call("/api/v1/context", "old-carol", status=401)
    finally:
        stop(process)
