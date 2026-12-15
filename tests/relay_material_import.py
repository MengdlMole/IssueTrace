"""Exercise the Desk reader without building or starting the team service."""
from contextlib import closing
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile
import zipfile


with tempfile.TemporaryDirectory(prefix="desk-material-") as directory:
    root = Path(directory)
    workspace = root / "个人"
    archive = root / "事件.zip"
    log = b"diagnostic log"
    manifest = dict(schema="issuetrace.relay-material", version=1, instanceId="a" * 32,
                    eventId=12, revision=2, title="回调", description="原始描述", group="ops",
                    tags=["支付", "线上"], handler="alice", reporter="bob", progress="已领取",
                    attachments=[dict(kind="log", path="logs/1-测试.log", name="测试.log", size=len(log))])

    def run(command, *args, fail=False):
        result = subprocess.run([sys.argv[1], "local", command, "--workspace", str(workspace), *args],
                                capture_output=True, timeout=10)
        if fail:
            assert result.returncode != 0
            return
        assert result.returncode == 0, result.stderr
        return json.loads(result.stdout)

    def pack(**override):
        with zipfile.ZipFile(archive, "w") as z:
            z.writestr("logs/", "")
            z.writestr("attachment/", "")
            z.writestr("event.md", "事件")
            z.writestr("timeline.md", "进展 " + str(override.get("revision", 2)))
            z.writestr("logs/1-测试.log", log)
            z.writestr("manifest.json", json.dumps({**manifest, **override}))

    def read(fail=False):
        return run("import-relay", "--file", str(archive), fail=fail)

    run("init")
    pack(instanceId=None)
    read(fail=True)
    pack()
    archive.write_bytes(archive.read_bytes().replace(log, b"x" * len(log)))
    read(fail=True)
    assert not run("list")["events"]
    pack()
    with closing(sqlite3.connect(workspace / "issuetrace.db")) as db, db:
        db.execute("CREATE TRIGGER reject_link BEFORE INSERT ON relay_links "
                   "BEGIN SELECT RAISE(ABORT, 'rollback test'); END")
    read(fail=True)
    assert not run("list")["events"]
    assert not any(path.is_file() for path in (workspace / "attachments").rglob("*"))
    with closing(sqlite3.connect(workspace / "issuetrace.db")) as db, db:
        db.execute("DROP TRIGGER reject_link")
    first = read()
    local = first["eventId"]
    assert first["created"] and not read()["appended"]
    run("record", "--event", local, "--text", "本人笔记")
    with closing(sqlite3.connect(workspace / "issuetrace.db")) as db, db:
        db.execute("UPDATE issues SET title='个人标题' WHERE id=?", (local,))
    pack(revision=3, progress="新进展", title="团队标题")
    later = read()
    assert later["eventId"] == local and not later["created"] and later["appended"]
    pack()
    assert read()["revision"] == 3
    result = run("show", "--event", local, "--include-content")
    assert result["event"]["title"] == "个人标题"
    assert result["event"]["relay"] == {"instanceId": "a" * 32, "eventId": 12, "revision": 3}
    output = root / "回传.itr"
    args = ["--event", local, "--output", str(output), "--text", "已复现"]
    run("prepare-return", *args, "--attachment", "missing", fail=True)
    assert not output.exists()
    run("prepare-return", *args)
    header = json.loads(output.read_bytes())
    assert header["attachments"] == [] and "minutes" not in header
    run("prepare-return", *args, fail=True)
    output.unlink()
    chosen = next(item for row in result["records"] for item in row["attachments"] if item["name"] == "测试.log")
    run("prepare-return", *args, "--attachment", chosen["id"], "--minutes", "7")
    metadata, body = output.read_bytes().split(b"\n", 1)
    assert body == log and json.loads(metadata) == dict(schema="issuetrace.desk-return", version=1,
        instanceId="a"*32, eventId=12, revision=3, progress="已复现", minutes=7,
        attachments=[dict(name="测试.log", size=len(log), kind="log")])
    assert len(result["records"]) == 3
    assert any(row["content"] == "本人笔记" for row in result["records"])
    assert sum(len(row["attachments"]) for row in result["records"]) == 4
    with closing(sqlite3.connect(workspace / "issuetrace.db")) as db, db:
        db.execute("UPDATE issues SET deleted_at=1 WHERE id=?", (local,))
    read(fail=True)
    pack(instanceId="b" * 32)
    assert read()["eventId"] != local
