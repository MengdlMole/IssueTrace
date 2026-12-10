#!/usr/bin/env python3
"""Optional stdio adapter for a single IssueTrace Desk or Relay instance."""

import ipaddress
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


def make_adapter(target: str, origin: str, token: str, allow_create: bool, allow_http: bool,
                 allow_record: bool = False):
    if target not in ("desk", "relay"):
        raise ValueError("ISSUETRACE_TARGET must be desk or relay")
    endpoint = parse.urlsplit(origin)
    if not endpoint.hostname or endpoint.username is not None or endpoint.query or endpoint.fragment or endpoint.path.rstrip("/"):
        raise ValueError("Configure an IssueTrace origin without a path, credentials or query")
    local = endpoint.hostname in ("localhost", "127.0.0.1", "::1")
    if target == "desk" and (not local or endpoint.scheme != "http"):
        raise ValueError("Desk uses a local loopback HTTP origin")
    if endpoint.scheme not in ("http", "https"):
        raise ValueError("Use HTTPS or explicitly enabled HTTP")
    if endpoint.scheme == "http" and not local:
        if not allow_http:
            raise ValueError("Plain Relay LAN access requires ISSUETRACE_ALLOW_HTTP=1")
        ipaddress.ip_address(endpoint.hostname)
    if not token:
        raise ValueError("Set the access token for the selected service")
    handlers = [NoRedirect()]
    if endpoint.scheme == "http" or local:
        handlers.append(request.ProxyHandler({}))
    transport = request.build_opener(*handlers)

    def call(path, filters=None, body=None):
        url = origin.rstrip("/") + "/api/v1" + path
        if filters:
            url += "?" + parse.urlencode(filters)
        headers = {"Authorization": "Bearer " + token, "Accept": "application/json"}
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

    mcp = FastMCP(f"IssueTrace {target.title()}")

    @mcp.tool()
    def list_events(filters: EventFilters | None = None, page: str | None = None) -> dict:
        """Find events by title, owner, group, tag, status or inclusive/exclusive UTC dates."""
        params = parameters(filters)
        if page is not None:
            params["offset" if target == "desk" else "cursor"] = page
        return call("/events", params)

    @mcp.tool()
    def get_event(event_id: str, include_content: bool = False) -> dict:
        """Read one event. Desk returns record bodies only when include_content is true."""
        result = call(event_path(event_id), {"includeContent": "1"} if include_content else {})
        return {"event": result} if target == "relay" else result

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
                         description: str = "", reporter: str = "") -> dict:
            """Create an event when explicitly requested. Relay requires a configured group ID."""
            payload = {"title": title, "description": description, "tags": tags or []}
            if target == "relay":
                if not group:
                    raise ValueError("Relay requires a group ID from the team configuration")
                payload["group"] = group
            else:
                payload.update(group=group, reporter=reporter)
            result = call("/events", body=payload)
            return {"event": result} if target == "relay" else result

    if target == "desk" and allow_record:
        @mcp.tool()
        def append_event_record(event_id: str, content: str,
                                type: Literal["note", "progress", "conclusion"] = "note") -> dict:
            """Append Markdown to a Desk event and return the record ID and timestamp."""
            return call(event_path(event_id) + "/records", body={"type": type, "content": content})

    return mcp


if __name__ == "__main__":
    target = os.getenv("ISSUETRACE_TARGET", "desk")
    prefix = "ISSUETRACE_" + target.upper()
    default_port = 8410 if target == "desk" else 8400
    make_adapter(target, os.getenv(prefix + "_URL", f"http://127.0.0.1:{default_port}"),
                 os.getenv(prefix + "_TOKEN", ""), os.getenv("ISSUETRACE_ALLOW_CREATE") == "1",
                 os.getenv("ISSUETRACE_ALLOW_HTTP") == "1",
                 os.getenv("ISSUETRACE_ALLOW_RECORD") == "1").run(transport="stdio")
