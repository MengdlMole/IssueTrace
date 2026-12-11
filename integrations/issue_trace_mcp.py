#!/usr/bin/env python3
"""Optional stdio adapter for IssueTrace Desk."""

import json
import os
from datetime import date
from typing import Literal
from urllib import error, parse, request

from mcp.server.fastmcp import FastMCP
from typing_extensions import TypedDict


class EventFilters(TypedDict, total=False):
    q: str
    owner: str
    status: str
    group: str
    tag: str
    dateField: Literal["created", "updated", "completed"]
    from_date: str
    until_date: str


class NoRedirect(request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


def event_path(event_id: str) -> str:
    if not event_id or not event_id.isascii() or not all(c.isalnum() or c in "-_" for c in event_id):
        raise ValueError("Invalid event ID")
    return "/events/" + event_id


def make_adapter(origin: str, token: str, allow_create: bool = False, allow_record: bool = False):
    endpoint = parse.urlsplit(origin)
    if (endpoint.scheme != "http" or endpoint.hostname not in ("localhost", "127.0.0.1") or
            endpoint.username is not None or endpoint.query or endpoint.fragment or endpoint.path.rstrip("/")):
        raise ValueError("Use the Desk loopback HTTP origin without a path or credentials")
    if not token:
        raise ValueError("Set the access token for the selected service")
    transport = request.build_opener(NoRedirect(), request.ProxyHandler({}))

    def call(path, filters=None, body=None, idempotency_key=None):
        url = origin.rstrip("/") + "/api/v1" + path
        if filters:
            url += "?" + parse.urlencode(filters)
        headers = {"Authorization": "Bearer " + token, "Accept": "application/json"}
        if idempotency_key is not None:
            headers["Idempotency-Key"] = idempotency_key
        data = None
        if body is not None:
            data = json.dumps(body, ensure_ascii=False).encode("utf-8")
            headers["Content-Type"] = "application/json"
        try:
            with transport.open(request.Request(url, data=data, headers=headers), timeout=20) as response:
                return json.load(response)
        except error.HTTPError as exc:
            try:
                message = json.loads(exc.read(4096)).get("error", exc.reason)
            except ValueError:
                message = exc.reason
            raise RuntimeError(f"IssueTrace HTTP {exc.code} ({message})") from None

    def parameters(filters):
        values = dict(filters or {})
        for tool_key, api_key in (("from_date", "from"), ("until_date", "until")):
            if value := values.pop(tool_key, None):
                values[api_key] = (date.fromisoformat(value) - date(1970, 1, 1)).days * 86400
        return values

    mcp = FastMCP("IssueTrace Desk")

    @mcp.tool()
    def get_capabilities() -> dict:
        """Check the selected service, authenticated identity, write permissions, and query conventions."""
        result = call("/capabilities")
        if result.get("target") != "desk":
            raise RuntimeError("Configured IssueTrace target does not match the connected service")
        permissions = result["permissions"]
        return {**result, "origin": origin.rstrip("/"), "mcpWrites": {
            "create_event": allow_create and permissions["createEvent"],
            "append_event_record": allow_record and permissions["appendRecord"],
        }}

    def write(path, body, tool, idempotency_key):
        capabilities = get_capabilities()
        if not capabilities["mcpWrites"][tool]:
            raise RuntimeError("Write is disabled for the connected Desk service")
        if idempotency_key is not None and not capabilities.get("writeIdempotency"):
            raise RuntimeError("The connected Desk service does not support idempotent writes")
        return call(path, body=body, idempotency_key=idempotency_key)

    @mcp.tool()
    def list_events(filters: EventFilters | None = None, page: str | None = None) -> dict:
        """Find events by title, owner, group, tag, status or UTC dates."""
        params = parameters(filters)
        if page is not None:
            params["offset"] = page
        return call("/events", params)

    @mcp.tool()
    def get_event(event_id: str, include_content: bool = False) -> dict:
        """Read one event. Desk returns record bodies only when include_content is true."""
        return call(event_path(event_id), {"includeContent": "1"} if include_content else {})

    @mcp.tool()
    def report_events(by: Literal["group", "tag", "status", "day", "month"] = "group",
                      filters: EventFilters | None = None) -> dict:
        """Count all matching events by group, tag, status, day or month in UTC."""
        return call("/events/report", {"by": by, **parameters(filters)})

    @mcp.tool()
    def export_event_table(filters: EventFilters | None = None) -> dict:
        """Return matching metadata rows as JSON for a table or external report."""
        return call("/events/export", parameters(filters))

    if allow_create:
        @mcp.tool()
        def create_event(title: str, group: str = "", tags: list[str] | None = None,
                         description: str = "", reporter: str = "", idempotency_key: str | None = None) -> dict:
            """Create a personal event. Reuse idempotency_key when retrying the same request."""
            payload = {"title": title, "description": description, "tags": tags or [], "group": group, "reporter": reporter}
            return write("/events", payload, "create_event", idempotency_key)

    if allow_record:
        @mcp.tool()
        def append_event_record(event_id: str, content: str,
                                type: Literal["note", "progress", "conclusion"] = "note",
                                idempotency_key: str | None = None) -> dict:
            """Append Markdown to a personal event. Reuse idempotency_key on retry."""
            return write(event_path(event_id) + "/records", {"type": type, "content": content},
                         "append_event_record", idempotency_key)

    return mcp


if __name__ == "__main__":
    if os.getenv("ISSUETRACE_TARGET", "desk") != "desk":
        raise SystemExit("Use the Relay package's integrations/issuetrace_relay_mcp.py for team events")
    make_adapter(
        os.getenv("ISSUETRACE_DESK_URL", "http://127.0.0.1:8410"),
        os.getenv("ISSUETRACE_DESK_TOKEN", ""),
        os.getenv("ISSUETRACE_DESK_ALLOW_CREATE", os.getenv("ISSUETRACE_ALLOW_CREATE")) == "1",
        os.getenv("ISSUETRACE_DESK_ALLOW_RECORD", os.getenv("ISSUETRACE_ALLOW_RECORD")) == "1",
    ).run(transport="stdio")
