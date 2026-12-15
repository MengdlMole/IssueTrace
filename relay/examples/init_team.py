# SPDX-License-Identifier: GPL-3.0-or-later
"""Create the one-time local Relay configuration without overwriting an existing team."""
import hashlib
import json
import os
from pathlib import Path
import secrets
import sys


def main():
    if len(sys.argv) != 2:
        raise SystemExit("Usage: init_team.py DATA_DIRECTORY")
    data = Path(sys.argv[1])
    data.mkdir(mode=0o700, parents=True, exist_ok=True)
    path = data / "members.json"
    if (data / "relay.sqlite3").exists() or path.exists():
        raise SystemExit("Existing database or members.json found. No changes made.")
    team = {"groups": {"triage": "待分流", "payments": "支付与退款"}, "members": []}
    tokens = {}
    for name, role in (("relay-owner", "super_admin"), ("admin", "admin")):
        token = secrets.token_hex(32)
        tokens[name] = token
        team["members"].append(dict(id=name, label=name, role=role,
                                    tokenSha256=hashlib.sha256(token.encode()).hexdigest()))
    with open(path, "x", encoding="utf-8", opener=lambda p, flags: os.open(p, flags, 0o600)) as file:
        json.dump(team, file, ensure_ascii=False, indent=2)
    print("Save these private tokens now. Only their hashes are stored in members.json.")
    for name, token in tokens.items():
        print(name, token)


if __name__ == "__main__":
    main()
