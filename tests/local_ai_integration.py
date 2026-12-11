import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time
from urllib import error, request
from xml.etree import ElementTree
import zipfile


cli = sys.argv[1]
token = "test-only-" + "x" * 40
http = request.build_opener(request.ProxyHandler({}))

with tempfile.TemporaryDirectory(prefix="issuetrace-local-ai-") as directory:
    root = Path(directory)
    workspace = root / "workspace"

    def command(action, *args):
        output = subprocess.check_output([cli, "local", action, "--workspace", str(workspace), *args])
        return json.loads(output)

    command("init")
    sample_id = command("create", "--title", "CLI sample", "--group", "Ops", "--tag", "triage")["event"]["id"]
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        port = listener.getsockname()[1]
    base = f"http://127.0.0.1:{port}/api/v1"

    def call(path, payload=None, auth=True, status=200, key=None):
        headers = {"Authorization": "Bearer " + token} if auth else {}
        if key is not None:
            headers["Idempotency-Key"] = key
        data = None
        if payload is not None:
            headers["Content-Type"] = "application/json"
            data = json.dumps(payload).encode()
        try:
            with http.open(request.Request(base + path, data=data, headers=headers), timeout=4) as response:
                assert response.status == status
                return json.load(response)
        except error.HTTPError as exc:
            assert exc.code == status, (exc.code, exc.read())
            return json.load(exc)

    payload = {"title": "API sample", "description": "private record", "group": "Ops/Relay", "tags": ["triage"]}
    sample_records = f"/events/{sample_id}/records"
    note = {"type": "note", "content": "已核对 **回调日志**"}
    for allow_create, allow_record in ((False, False), (True, False), (False, True), (True, True)):
        args = [cli, "local", "serve", "--workspace", str(workspace), "--port", str(port)]
        if allow_create:
            args.append("--allow-create")
        if allow_record:
            args.append("--allow-record")
        process = subprocess.Popen(args, env={**os.environ, "ISSUETRACE_DESK_TOKEN": token})
        try:
            for _ in range(50):
                try:
                    call("/events", auth=False, status=401)
                    break
                except error.URLError:
                    if process.poll() is not None:
                        raise
                    time.sleep(0.05)
            call("/capabilities", auth=False, status=401)
            capabilities = call("/capabilities")
            assert capabilities["target"] == "desk" and capabilities["apiVersion"] == 1
            assert capabilities["permissions"] == {"createEvent": allow_create, "appendRecord": allow_record}
            assert capabilities["writeIdempotency"] is True
            assert capabilities["page"] == {"parameter": "offset", "responseField": "nextOffset"}
            assert capabilities["timeUnits"] == {"rangeQuery": "unixSeconds", "event": "unixMilliseconds"}
            assert str(workspace) not in json.dumps(capabilities)
            if allow_create and allow_record:
                assert call("/events", payload, status=201, key="create-1") == original_create
                assert call(sample_records, note, status=201, key="record-note") == original_note
                assert len(call(f"/events/{sample_id}")["records"]) == 3
                continue
            if not allow_record:
                call(sample_records, note, status=403)
            if not allow_create:
                call("/events", payload, status=403)
            if allow_record:
                call(sample_records, note, auth=False, status=401)
                call("/events/missing/records", note, status=404)
                for bad in ({"type": "unknown", "content": "body"}, {"type": "note", "content": "　"},
                            {"type": "note", "content": 3}, {"type": "note", "content": "界" * 5462}):
                    call(sample_records, bad, status=400)
                assert call(f"/events/{sample_id}")["records"] == []
                records = {}
                for kind in ("note", "progress", "conclusion"):
                    body = {**note, "type": kind}
                    key = f"record-{kind}"
                    created = call(sample_records, body, status=201, key=key)
                    assert call(sample_records, body, status=201, key=key) == created
                    assert created["eventId"] == sample_id and created["type"] == kind
                    assert created["occurredAtMs"] > 0
                    records[created["entryId"]] = created
                    if kind == "note":
                        original_note = created
                call(sample_records, {**note, "content": "不相同"}, status=409, key="record-note")
                assert all("content" not in row for row in call(f"/events/{sample_id}")["records"])
                local = command("show", "--event", sample_id, "--include-content")
                assert {row["id"] for row in local["records"]} == records.keys()
                for row in local["records"]:
                    assert row["content"] == note["content"]
                    assert row["occurredAtMs"] == records[row["id"]]["occurredAtMs"]
            if not allow_create:
                continue
            call("/events", {"title": ""}, status=400, key="create-1")
            original_create = call("/events", payload, status=201, key="create-1")
            assert call("/events", payload, status=201, key="create-1") == original_create
            call("/events", {**payload, "title": "Other"}, status=409, key="create-1")
            event_id = original_create["event"]["id"]
            assert "description" not in call("/events/" + event_id)["event"]
            assert call(f"/events/{event_id}?includeContent=1")["event"]["description"] == "private record"
            assert call("/events?group=Ops&tag=triage&limit=1")["nextOffset"] == 1
            assert call("/events/report?by=group&group=Ops")["total"] == 2
            assert call("/events/export?group=Ops&tag=triage")["total"] == 2
            call("/events/report?from=2026-01-02&until=2026-01-01", status=400)
        finally:
            process.terminate()
            process.wait(timeout=5)

    workbook = root / "events.xlsx"
    summary = root / "summary.xlsx"
    assert command("export-table", "--group", "Ops", "--output", str(workbook))["total"] == 2
    assert command("report", "--by", "tag", "--tag", "triage", "--output", str(summary))["buckets"] == [
        {"key": "triage", "count": 2}]
    for file in (workbook, summary):
        with zipfile.ZipFile(file) as archive:
            assert "xl/worksheets/sheet1.xml" in archive.namelist()
            assert archive.testzip() is None
            if file == summary:
                sheet = ElementTree.fromstring(archive.read("xl/worksheets/sheet1.xml"))
                cell = sheet.find(".//{*}c[@r='B2']")
                assert cell.get("t", "n") == "n" and cell.find("{*}v").text == "2"
    batch = command("export", "--group", "Ops", "--overview-only", "--output", str(root))
    assert batch["total"] == 2
    assert all((Path(path) / "事件.md").is_file() for path in batch["archives"])
    full = command("export", "--query", "CLI sample", "--output", str(root))
    assert full["total"] == 1
    assert note["content"] in (Path(full["archives"][0]) / "时间线.md").read_text(encoding="utf-8")
