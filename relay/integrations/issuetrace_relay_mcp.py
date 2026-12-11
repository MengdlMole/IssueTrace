#!/usr/bin/env python3
"""Optional stdio adapter for IssueTrace Relay."""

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
    followup: bool


class NoRedirect(request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


def event_path(event_id: str) -> str:
    if not event_id.isascii() or not event_id.isdecimal() or event_id.startswith("0"):
        raise ValueError("Use the numeric Relay event ID without the # prefix")
    return "/events/" + event_id


def make_adapter(origin: str, token: str, allow_create: bool = False, allow_http: bool = False):
    endpoint = parse.urlsplit(origin)
    if not endpoint.hostname or endpoint.username is not None or endpoint.query or endpoint.fragment or endpoint.path.rstrip("/"):
        raise ValueError("Configure a Relay origin without a path, credentials or query")
    local = endpoint.hostname in ("localhost", "127.0.0.1", "::1")
    if endpoint.scheme not in ("http", "https"):
        raise ValueError("Use HTTPS or explicitly enabled HTTP")
    if endpoint.scheme == "http" and not local:
        if not allow_http:
            raise ValueError("Plain Relay LAN access requires ISSUETRACE_RELAY_ALLOW_HTTP=1")
        ipaddress.ip_address(endpoint.hostname)
    if not token:
        raise ValueError("Set the access token for the selected service")
    handlers = [NoRedirect()]
    if endpoint.scheme == "http" or local:
        handlers.append(request.ProxyHandler({}))
    transport = request.build_opener(*handlers)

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
        followup = values.pop("followup", None)
        if followup:
            values["followup"] = "1"
        for tool_key, api_key in (("from_date", "from"), ("until_date", "until")):
            if value := values.pop(tool_key, None):
                values[api_key] = (date.fromisoformat(value) - date(1970, 1, 1)).days * 86400
        return values

    mcp = FastMCP("IssueTrace Relay")

    @mcp.tool()
    def get_capabilities() -> dict:
        """Check the selected service, authenticated identity, write permissions, and query conventions."""
        result = call("/capabilities")
        if result.get("target") != "relay":
            raise RuntimeError("Configured IssueTrace target does not match the connected service")
        permissions = result["permissions"]
        return {**result, "origin": origin.rstrip("/"), "mcpWrites": {
            "create_event": allow_create and permissions["createEvent"],
        }}

    @mcp.tool()
    def get_relay_catalog(include_members: bool = False) -> dict:
        """Look up active group IDs and allowed tags. Request member IDs only when needed."""
        context = call("/context")
        catalog = {"groups": context["groups"], "tags": context["tags"]}
        if include_members:
            catalog["members"] = context["members"]
        return catalog

    @mcp.tool()
    def list_events(filters: EventFilters | None = None, page: str | None = None) -> dict:
        """Find events by title, owner, group, tag, status or UTC dates. Relay supports followup=true."""
        params = parameters(filters)
        if page is not None:
            params["cursor"] = page
        return call("/events", params)

    @mcp.tool()
    def get_event(event_id: str) -> dict:
        """Read one Relay event and its history. Relay always returns the allowed detail."""
        return {"event": call(event_path(event_id))}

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
                         description: str = "", idempotency_key: str | None = None) -> dict:
            """Submit a team event using an active group ID. Reuse idempotency_key on retry."""
            if not group:
                raise ValueError("Relay requires a group ID from the team catalog")
            capabilities = get_capabilities()
            if not capabilities["mcpWrites"]["create_event"]:
                raise RuntimeError("Event creation is disabled for the connected Relay identity")
            if idempotency_key is not None and not capabilities.get("writeIdempotency"):
                raise RuntimeError("The connected Relay service does not support idempotent writes")
            payload = {"title": title, "description": description, "tags": tags or [], "group": group}
            return {"event": call("/events", body=payload, idempotency_key=idempotency_key)}

    return mcp


if __name__ == "__main__":
    if os.getenv("ISSUETRACE_TARGET", "relay") != "relay":
        raise SystemExit("This adapter connects to IssueTrace Relay")
    make_adapter(
        os.getenv("ISSUETRACE_RELAY_URL", "http://127.0.0.1:8400"),
        os.getenv("ISSUETRACE_RELAY_TOKEN", ""),
        os.getenv("ISSUETRACE_RELAY_ALLOW_CREATE", os.getenv("ISSUETRACE_ALLOW_CREATE")) == "1",
        os.getenv("ISSUETRACE_RELAY_ALLOW_HTTP", os.getenv("ISSUETRACE_ALLOW_HTTP")) == "1",
    ).run(transport="stdio")
