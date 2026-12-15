"""Crash a disposable SQLite writer and reopen the workspace with the real Desk CLI."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import closing
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile


def interrupted_writer(path, event):
    db = sqlite3.connect(path)
    db.execute("PRAGMA cache_size=4")
    db.execute("BEGIN IMMEDIATE")
    db.execute("UPDATE issues SET title=? WHERE id=?", ("uncommitted", event))
    db.execute("INSERT INTO metadata(key,value) VALUES('crash-probe', zeroblob(524288))")
    # Exercise recovery of uncommitted WAL frames without Python/SQLite cleanup.
    os._exit(73)


def verify(cli, workspace):
    def run(*args):
        result = subprocess.run([cli, "local", args[0], "--workspace", str(workspace), *args[1:]],
                                stdout=subprocess.PIPE, check=True, timeout=15)
        return json.loads(result.stdout)

    run("init")
    event = run("create", "--title", "已提交事件")["event"]["id"]
    db_path = workspace / "issuetrace.db"
    run("record", "--event", event, "--type", "note", "--text", "已保存")
    writer = subprocess.run([sys.executable, __file__, "--crash", str(db_path), event], timeout=10)
    assert writer.returncode == 73, writer.returncode
    assert run("show", "--event", event)["event"]["title"] == "已提交事件"

    def append(i):
        run("record", "--event", event, "--type", "progress", "--text", f"并发记录 {i}")

    with ThreadPoolExecutor(max_workers=3) as workers:
        list(workers.map(append, range(6)))
    assert len(run("show", "--event", event)["records"]) == 7
    with closing(sqlite3.connect(db_path)) as db:
        assert db.execute("PRAGMA integrity_check").fetchall() == [("ok",)]
        assert not db.execute("PRAGMA foreign_key_check").fetchall()
        assert not db.execute("SELECT 1 FROM metadata WHERE key='crash-probe'").fetchall()
        rows = db.execute("SELECT content_markdown FROM timeline_entries WHERE issue_id=?", (event,))
        assert sorted(row[0] for row in rows) == sorted(["已保存"] + [f"并发记录 {i}" for i in range(6)])


if __name__ == "__main__":
    if sys.argv[1] == "--crash":
        interrupted_writer(*sys.argv[2:])
    with tempfile.TemporaryDirectory(prefix="desk-recovery-") as directory:
        verify(sys.argv[1], Path(directory) / "工作区")
