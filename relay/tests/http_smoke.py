# SPDX-License-Identifier: GPL-3.0-or-later
import concurrent.futures
from contextlib import closing
import csv
import hashlib
import io
import json
import os
from pathlib import Path
import socket
import sqlite3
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
tokens = {actor: actor + "x" * 40 for actor in ("alice", "bob", "assistant", "hidden-owner")}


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
                     "role": {"alice": "admin", "hidden-owner": "super_admin"}.get(actor, "user"),
                     "tokenSha256": hashlib.sha256(token.encode()).hexdigest()}
                    for actor, token in tokens.items()],
    }), encoding="utf-8")
    port = free_port()
    origin = f"http://127.0.0.1:{port}"
    http = request.build_opener(request.ProxyHandler({}))

    def call(path, actor=None, payload=None, status=200, cookie=None, key=None):
        headers = {"Authorization": "Bearer " + tokens[actor]} if actor else {}
        if key is not None:
            headers["Idempotency-Key"] = key
        if cookie:
            headers["Cookie"] = cookie
        data = None
        if isinstance(payload, bytes):
            headers["Content-Type"] = "application/octet-stream"
            data = payload
        elif payload is not None:
            headers["Content-Type"] = "application/json"
            data = json.dumps(payload).encode("utf-8")
        try:
            with http.open(request.Request(origin + path, data=data, headers=headers), timeout=3) as response:
                assert response.status == status, (response.status, status)
                if path.endswith("/material"):
                    assert response.headers["Content-Type"] == "application/zip"
                    assert response.headers["Content-Disposition"].startswith("attachment;")
                    return response.read()
                if response.headers.get_content_type() == "application/octet-stream":
                    assert "filename*=UTF-8''" in response.headers["Content-Disposition"]
                    return response.read()
                if response.headers.get_content_type() == "text/csv":
                    return list(csv.DictReader(io.StringIO(response.read().decode("utf-8-sig"))))
                return response.read() if path in ("/", "/relay.css", "/relay.js", "/markdown-it.min.js") else json.load(response)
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
    stop(process)
    tokens["late-owner"] = "late" + "x" * 40
    changed_bootstrap = json.loads(config.read_text(encoding="utf-8"))
    changed_bootstrap["groups"] = {"other": "Changed bootstrap"}
    changed_bootstrap["members"].append({"id": "late-owner", "label": "Late owner", "role": "super_admin",
        "tokenSha256": hashlib.sha256(tokens["late-owner"].encode()).hexdigest()})
    config.write_text(json.dumps(changed_bootstrap), encoding="utf-8")
    process = start()
    try:
        assert b"IssueTrace Relay" in call("/")
        assert b"renderEvent" in call("/relay.js")
        assert b"#detail-view" in call("/relay.css")
        assert b"markdown-it" in call("/")
        assert call("/markdown-it.min.js")
        call("/api/v1/events", status=401)
        call("/api/v1/capabilities", status=401)
        call("/api/v1/session", payload={}, status=401)
        assert call("/api/v1/context", "bob")["actor"] == "bob"
        call("/api/v1/context", "late-owner", status=401)
        owner_context = call("/api/v1/context", "hidden-owner")
        assert owner_context["role"] == "super_admin" and set(owner_context["groups"]) == {"triage"}
        assert call("/api/v1/context", cookie=browser_session("hidden-owner"))["role"] == "super_admin"
        for actor in ("alice", "bob", "assistant"):
            assert all(member["id"] != "hidden-owner" for member in call("/api/v1/context", actor)["members"])
            capabilities = call("/api/v1/capabilities", actor)
            assert capabilities["target"] == "relay" and capabilities["apiVersion"] == 1
            assert capabilities["identity"]["id"] == actor
            assert capabilities["identity"]["automation"] == (actor == "assistant")
            assert capabilities["permissions"] == {"createEvent": True, "appendRecord": False}
            assert capabilities["writeIdempotency"] is True
            assert capabilities["page"] == {"parameter": "cursor", "responseField": "nextCursor"}
            assert "followup" in capabilities["filters"]
            assert "hidden-owner" not in json.dumps(capabilities)
        assert call("/api/v1/capabilities", "hidden-owner")["permissions"]["createEvent"] is False
        for actor in ("alice", "hidden-owner"):
            assert all(member["id"] != "hidden-owner" for member in call("/api/v1/admin", actor)["members"])
            call("/api/v1/admin", actor, {"type": "rotateToken", "id": "hidden-owner"}, 404)
            call("/api/v1/admin", actor, {"type": "rotateToken", "id": "_hidden-owner"}, 404)
            call("/api/v1/admin", actor,
                 {"type": "addMember", "id": "manual-owner", "label": "Manual", "role": "super_admin"}, 400)
        call("/api/v1/events", "hidden-owner", {"title": "Hidden", "group": "triage"}, 403)
        browser = browser_session("alice")
        assert call("/api/v1/context", cookie=browser)["role"] == "admin"
        assert "members" in call("/api/v1/admin", cookie=browser)
        call("/api/v1/session/logout", payload={}, cookie=browser)
        call("/api/v1/context", status=401, cookie=browser)
        submission = {"title": "支付超时", "queue": "triage", "tags": ["支付"]}
        created = call("/api/v1/events", "assistant", submission, 201, key="submit-1")
        assert call("/api/v1/events", "assistant", submission, 201, key="submit-1") == created
        call("/api/v1/events", "assistant", {**submission, "title": "Other"}, 409, key="submit-1")
        endpoint = "/api/v1/events/" + str(created["id"])
        action = endpoint + "/actions"
        call(action, "hidden-owner", {"type": "claim", "revision": 0, "checkpointMinutes": 5}, 403)
        call(action, "assistant",
             {"type": "propose", "revision": 0, "recipient": "_hidden-owner", "offerMinutes": 5}, 400)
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
        working_endpoint = f"/api/v1/events/{new['id']}"
        handler = working["owner"]
        peer = "alice" if handler == "bob" else "bob"
        upload = working_endpoint + "/attachments?" + parse.urlencode({"kind": "log", "name": "网关日志.txt"})
        content = b"req\x00\x01\xff\n"
        call(upload, peer, content, 403)
        call(upload, handler, b"", 400)
        uploaded = call(upload, handler, content, 201)
        assert uploaded["revision"] == working["revision"] + 1
        assert uploaded["history"][-1]["type"] == "attachment"
        attachment = uploaded["attachments"][0]
        assert attachment["name"] == "网关日志.txt" and attachment["kind"] == "log"
        attachment_path = f"{working_endpoint}/attachments/{attachment['id']}"
        assert call(attachment_path, peer) == content
        call(attachment_path, status=401)
        call(f"{endpoint}/attachments/{attachment['id']}", handler, status=404)
        with zipfile.ZipFile(io.BytesIO(call(working_endpoint + "/material", handler))) as material:
            manifest = json.loads(material.read("manifest.json"))
            recorded = manifest["attachments"][0]
            assert recorded["path"].startswith("logs/")
            assert material.read(recorded["path"]) == content
            assert material.testzip() is None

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
        report = call("/api/v1/events/report?by=group&group=triage", "assistant")
        assert report["total"] == 105 and report["buckets"] == [{"key": "triage", "count": 105}]
        exported = call("/api/v1/events/export?group=triage&format=csv", "assistant")
        assert len(exported) == 105 and all(row["group"] == "triage" for row in exported)
        assert call("/api/v1/events/report?by=tag&tag=" + parse.quote("支付"), "assistant")["buckets"] == [
            {"key": "支付", "count": 1}]
        call("/api/v1/events/export", status=401)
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
        assert call(attachment_path, peer) == content
        call(admin, "alice", {"type": "deleteGroup", "id": "payments"}, 409)
        call(admin, "alice", {"type": "saveGroup", "id": "ops", "label": "运维"})
        classify = {"revision": done["revision"], "group": "ops", "tags": ["支付"]}
        call(endpoint + "/classification", "bob", classify, 403)
        classified = call(endpoint + "/classification", "hidden-owner", classify)
        assert classified["group"] == "ops" and classified["tags"] == ["支付"]
        assert classified["completedAt"] == done["completedAt"] and classified["history"][-1]["type"] == "classify"
        assert classified["history"][-1]["actor"] == "@system"
        assert "hidden-owner" not in json.dumps(call(endpoint, "bob"))
        call(endpoint + "/classification", "alice", classify, 409)
        assert [item["id"] for item in search(group="ops", tag="支付", sort="completed",
            dateField="completed", **{"from": done["completedAt"]})["events"]] == [done["id"]]
        moved = call(f"/api/v1/events/{payment_event['id']}/classification", "alice",
                     {"revision": 0, "group": "ops", "tags": []})
        assert moved["tags"] == []
        call(admin, "alice", {"type": "deleteGroup", "id": "payments"})
        assert "payments" not in call(admin, "alice")["groups"]

        queued = call("/api/v1/events", "alice", {"title": "等待分流", "group": "ops"}, 201)
        overdue = call("/api/v1/events", "alice", {"title": "需要催办", "group": "ops"}, 201)
        overdue_action = f"/api/v1/events/{overdue['id']}/actions"
        call(overdue_action, "bob", {"type": "claim", "revision": 0, "checkpointMinutes": 1})
        call(overdue_action, "bob", {"type": "propose", "revision": 1, "recipient": "alice", "offerMinutes": 1})
        now = int(time.time())
        with closing(sqlite3.connect(root / "relay.sqlite3")) as database, database:
            database.execute("UPDATE events SET created_at=? WHERE id=?", (now - 90000, queued["id"]))
            database.execute("UPDATE events SET created_at=? WHERE id=?", (now - 120, overdue["id"]))
            database.execute("UPDATE actions SET time=? WHERE event_id=?", (now - 120, overdue["id"]))
        report = call("/api/v1/events?followup=1&group=ops", "assistant")
        followups = {item["id"]: item for item in report["events"]}
        assert followups[queued["id"]]["followupActions"][0]["reason"] == "unclaimed"
        assert followups[queued["id"]]["followupActions"][0]["recipient"] is None
        entry = followups[overdue["id"]]
        assert entry["nextCheckpointAt"] == now - 60
        assert {reminder["reason"] for reminder in entry["followupActions"]} == {"checkpoint", "handoff"}
        assert all(item["recipient"] == "bob" and item["overdueSeconds"] >= 60 for item in entry["followupActions"])
        call("/api/v1/context", status=401, cookie=browser)
    finally:
        stop(process)
    config.unlink()
    process = start()
    try:
        restored = call(endpoint, "bob")
        assert call("/api/v1/events", "assistant", submission, 201, key="submit-1") == created
        assert restored == classified
        assert restored["conclusion"] == "验证通过"
        call(action, "bob", {"type": "progress", "revision": classified["revision"], "text": "Too late"}, 409)
        context = call("/api/v1/context", "carol")
        assert context["tags"] == [] and "payments" not in context["groups"]
        assert "payments" not in context["groupLabels"]
        assert call(f"/api/v1/events/{payment_event['id']}", "carol")["group"] == "ops"
        assert call(attachment_path, peer) == content
        assert call("/api/v1/context", "hidden-owner")["role"] == "super_admin"
        call("/api/v1/context", "old-carol", status=401)
    finally:
        stop(process)

    # Simulate a 0.4.1 database whose team settings were already saved in the UI.
    with closing(sqlite3.connect(root / "relay.sqlite3")) as database, database:
        stored = json.loads(database.execute("SELECT value FROM team_settings WHERE id=1").fetchone()[0])
        stored.pop("bootstrapComplete")
        stored["members"] = [person for person in stored["members"] if person["role"] != "super_admin"]
        database.execute("UPDATE team_settings SET value=? WHERE id=1", (json.dumps(stored),))
    config.write_text(json.dumps(changed_bootstrap), encoding="utf-8")
    process = start()
    try:
        assert call("/api/v1/context", "late-owner")["role"] == "super_admin"
        assert call("/api/v1/context", "carol")["role"] == "user"
        assert call("/api/v1/context", "bob")["groups"] == {"triage": "Request intake", "ops": "运维"}
    finally:
        stop(process)
