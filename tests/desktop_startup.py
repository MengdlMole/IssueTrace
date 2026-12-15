"""Exercise the production entry point without touching the user's workspace."""

from contextlib import closing
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile


with tempfile.TemporaryDirectory(prefix="issuetrace-startup-") as directory:
    workspace = Path(directory) / "workspace"
    marker = Path(directory) / ".issuetrace-health-test"
    # This formerly created sample records in whichever workspace the app opened.
    subprocess.run([sys.argv[1], "--verify-scroll-layout", "--update-health-marker", str(marker)],
                   env={**os.environ, "QT_QPA_PLATFORM": "offscreen",
                        "ISSUETRACE_WORKSPACE": str(workspace), "ISSUETRACE_EXIT_AFTER_HEALTH": "1"},
                   timeout=20, check=True)
    assert marker.read_text().strip() == f"IssueTrace {sys.argv[2]} started"
    with closing(sqlite3.connect(workspace / "issuetrace.db")) as db:
        assert db.execute("SELECT count(*) FROM issues").fetchone() == (0,)
