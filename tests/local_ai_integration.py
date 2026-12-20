import json
import os
from pathlib import Path
import socket
import sqlite3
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
    sample = command("create", "--title", "CLI sample", "--group", " /Ops// ", "--tag", "triage",
                     "--owner", " 张三 111 ", "--service", "gateway", "--event-version", "1.2",
                     "--ticket", "INC-12", "--priority", "high")["event"]
    sample_id = sample["id"]
    expected = {"owner": "张三 111", "service": "gateway", "version": "1.2", "ticket": "INC-12", "priority": "high"}
    assert sample["group"] == "Ops" and expected.items() <= sample.items()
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

    payload = {**expected, "title": "API sample", "description": "private record",
               "group": " Ops // Relay /", "tags": ["triage", "urgent", "triage"]}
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
            assert set(expected) <= set(capabilities["createFields"])
            assert capabilities["page"] == {"parameter": "cursor", "responseField": "nextCursor"}
            assert capabilities["timeUnits"] == {"rangeQuery": "unixSeconds", "event": "unixMilliseconds"}
            assert str(workspace) not in json.dumps(capabilities)
            if allow_create and allow_record:
                assert call("/events", payload, status=201, key="create-1") == original_create
                assert call(sample_records, note, status=201, key="record-note") == original_note
                assert len(call(f"/events/{sample_id}")["records"]) == 3
                first = call("/events?group=Ops&limit=1")
                cursor = first["nextCursor"]
                remaining, = {sample_id, event_id} - {first["events"][0]["id"]}
                time.sleep(0.03)
                call(f"/events/{remaining}/records", note, status=201)
                assert call("/events?group=Ops&limit=1")["events"][0]["id"] == remaining
                second = call("/events?group=Ops&cursor=" + cursor)
                assert [row["id"] for row in second["events"]] == [remaining]
                assert second["nextCursor"] is None
                call("/events?group=Other&cursor=" + cursor, status=400)
                call("/events?group=Ops&offset=1&cursor=" + cursor, status=400)
                call("/events?cursor=expired:1", status=410)
                start = int(time.time() * 1000) - 90000
                db = sqlite3.connect(workspace / "issuetrace.db")
                try:
                    # Opening a second CLI process reconciles totals against the session ledger.
                    db.executemany("INSERT INTO issue_time_sessions "
                                   "(id,issue_id,started_at,ended_at,created_at,updated_at) VALUES(?,?,?,?,?,?)",
                                   [("closed", sample_id, start - 7000, start, start, start),
                                    ("running", sample_id, start, None, start, start)])
                    db.execute("UPDATE issues SET timer_started_at=?,tracked_milliseconds=7000 WHERE id=?",
                               (start, sample_id))
                    db.commit()
                    timed = call(f"/events/{sample_id}")["event"]
                    assert timed["timerRunning"] and timed["timerStartedAtMs"] == start
                    assert timed["settledMs"] == 7000
                    assert timed["trackedMs"] == 7000 + timed["asOfMs"] - start
                finally:
                    db.close()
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
                if os.getenv("ISSUETRACE_TEST_MCP") == "1":
                    import asyncio
                    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "integrations"))
                    from issue_trace_mcp import make_adapter, draft_context

                    adapter = make_adapter(base.removesuffix("/api/v1"), token)
                    for purpose in ("personal", "progress", "handoff", "closure"):
                        args = {"event_id": sample_id, "purpose": purpose}
                        prompt = asyncio.run(adapter.get_prompt("draft_event", args))
                        assert "prepare_event_draft" in prompt.messages[0].content.text
                        result = asyncio.run(adapter.call_tool("prepare_event_draft", args))
                        context = result[1] if isinstance(result, tuple) else json.loads(result[0].text)
                        assert context["draftOnly"] and context["nextOffset"] is None
                        assert {r["type"] for r in context["records"]} == (
                            {"note", "progress", "conclusion"} if purpose == "personal"
                            else {"progress", "conclusion"})
                        assert ("description" in context["event"]) == (purpose == "personal")
                    chosen = next(key for key, row in records.items() if row["type"] == "progress")
                    stamp = local["event"]["updatedAtMs"]
                    params = dict(event_id=sample_id, purpose="handoff", record_ids=[chosen],
                                  expected_updated_at_ms=stamp)
                    result = asyncio.run(adapter.call_tool("prepare_event_draft", params))
                    subset = result[1] if isinstance(result, tuple) else json.loads(result[0].text)
                    assert subset["maxBodyUtf8Bytes"] == 16384
                    assert [r["id"] for r in subset["records"]] == [chosen]
                    assert "conclusion" not in subset["event"] and "description" not in subset["event"]
                    for ids, version in (([], stamp), ([chosen, chosen], stamp), (["missing"], stamp),
                                         ([original_note["entryId"]], stamp), ([chosen], stamp - 1)):
                        try:
                            draft_context(local, "handoff", 0, ids, version)
                        except ValueError:
                            continue
                        raise AssertionError("Invalid selection should never widen draft scope")
                    assert len(call(f"/events/{sample_id}")["records"]) == 3
                    rows = [{"id": str(i), "type": "progress", "content": "x" * 1500,
                             "occurredAtMs": i, "attachments": [{"name": "private.txt"}]} for i in range(21)]
                    first = draft_context({"event": sample, "records": rows}, "handoff", 0)
                    assert first["nextOffset"] == 20 and len(first["truncatedSources"]) == 20
                    assert first["records"][0]["id"] == "20" and "private.txt" not in json.dumps(first)
            if not allow_create:
                continue
            call("/events", {"title": ""}, status=400, key="create-1")
            call("/events", {**payload, "priority": "unknown"}, status=400, key="create-1")
            original_create = call("/events", payload, status=201, key="create-1")
            assert call("/events", payload, status=201, key="create-1") == original_create
            call("/events", {**payload, "title": "Other"}, status=409, key="create-1")
            event_id = original_create["event"]["id"]
            stored = call("/events?tag=urgent&group=Ops/Relay")["events"]
            assert len(stored) == 1 and stored[0]["id"] == event_id
            assert stored[0]["tags"] == ["triage", "urgent"] and expected.items() <= stored[0].items()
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
        {"key": "triage", "count": 2}, {"key": "urgent", "count": 1}]
    for file in (workbook, summary):
        with zipfile.ZipFile(file) as archive:
            assert "xl/worksheets/sheet1.xml" in archive.namelist()
            assert archive.testzip() is None
            if file == workbook:
                sheet = ElementTree.fromstring(archive.read("xl/worksheets/sheet1.xml"))
                durations = [float(c.find("{*}v").text) for c in sheet.findall(".//{*}c")
                             if c.get("r") in ("K2", "K3")]
                assert max(durations) >= timed["trackedMs"]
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

    # Restrict the snapshot at export, not merely in the browser.
    title = "值班 </script><b>交接</b>"
    event = command("create", "--group", "report-only", "--title", title,
                    "--text", "private description")["event"]
    command("record", "--event", event["id"], "--type", "progress", "--text", "first progress")
    command("record", "--event", event["id"], "--type", "progress", "--text", "last progress")
    def html_rows(name, *args):
        target = root / name
        result = command("export-html", "--group", "report-only", "--output", str(target), *args)
        page = target.read_text(encoding="utf-8")
        assert result["total"] == 1 and title not in page and "CLI sample" not in page
        assert "private description" not in page and "first progress" not in page
        data = json.loads(page.split('<script id="data" type="application/json">')[1].split("</script>")[0])
        assert len(data["rows"]) == 1 and data["rows"][0]["title"] == title
        return data["rows"][0]
    brief = html_rows("概要.html")
    assert "progress" not in brief and "conclusion" not in brief
    detailed = html_rows("report.html", "--include-content")
    assert detailed["progress"] == "last progress" and detailed["conclusion"] == ""
    saved = (root / "report.html").read_bytes()
    try:
        command("export-html", "--output", str(root / "report.html"))
        raise AssertionError("overwrote previous report")
    except subprocess.CalledProcessError:
        assert (root / "report.html").read_bytes() == saved
