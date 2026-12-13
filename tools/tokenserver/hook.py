"""Claude Code / Codex hook bridge to local tokenserver (V8)."""

from __future__ import annotations

import argparse
import json
import os
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid

DEFAULT_SERVER_URL = os.environ.get("TOKENSERVER_URL", "http://127.0.0.1:8737").rstrip("/")
APPROVAL_TIMEOUT_SEC = 115.0
POLL_INTERVAL_SEC = 0.5
HTTP_TIMEOUT_SEC = 3.0


def _read_input_payload(argv_extra: list[str]) -> dict | None:
    raw = ""
    if not sys.stdin.isatty():
        raw = sys.stdin.read().strip()
    if not raw and argv_extra:
        raw = argv_extra[0].strip()
    if not raw:
        return None
    try:
        data = json.loads(raw)
    except json.JSONDecodeError:
        return None
    return data if isinstance(data, dict) else None


def _extract_command(payload: dict) -> str:
    if isinstance(payload.get("command"), str) and payload["command"].strip():
        return payload["command"].strip()
    tool_input = payload.get("tool_input")
    if isinstance(tool_input, dict):
        for key in ("command", "cmd", "file_path", "path"):
            val = tool_input.get(key)
            if isinstance(val, str) and val.strip():
                return val.strip()
        try:
            return json.dumps(tool_input, ensure_ascii=False)[:300]
        except TypeError:
            return ""
    return ""


def _normalize_event(payload: dict, agent_override: str | None = None) -> tuple[str, dict]:
    raw_name = str(
        payload.get("hook_event_name") or payload.get("event") or payload.get("type") or ""
    ).strip()
    lowered = raw_name.lower()

    if lowered in ("stop", "agent-turn-complete"):
        event = "stop"
    elif lowered in ("notification", "notify"):
        event = "notify"
    elif lowered in ("permissionrequest", "permission_request", "permission"):
        event = "permission"
    elif lowered == "clear":
        event = "clear"
    elif payload.get("tool_name") or payload.get("tool"):
        event = "permission"
    else:
        event = "notify"

    agent = (agent_override or str(payload.get("agent") or "")).strip()
    if not agent:
        agent = "codex" if lowered == "agent-turn-complete" else "claude"

    cwd = str(payload.get("cwd") or payload.get("project") or os.getcwd())
    tool = str(payload.get("tool_name") or payload.get("tool") or "").strip()
    command = _extract_command(payload) if event == "permission" else ""
    req_id = str(payload.get("id") or "").strip() or uuid.uuid4().hex

    body = {
        "event": event,
        "agent": agent,
        "cwd": cwd,
        "tool": tool,
        "command": command,
        "id": req_id,
    }
    return event, body


def _post_event(server_url: str, body: dict) -> dict | None:
    data = json.dumps(body, ensure_ascii=False).encode("utf-8")
    req = urllib.request.Request(
        f"{server_url}/api/agents/event",
        data=data,
        method="POST",
        headers={"Content-Type": "application/json; charset=utf-8"},
    )
    try:
        with urllib.request.urlopen(req, timeout=HTTP_TIMEOUT_SEC) as resp:
            return json.loads(resp.read().decode("utf-8"))
    except (urllib.error.URLError, urllib.error.HTTPError, TimeoutError, OSError, json.JSONDecodeError):
        return None


def _poll_decision(server_url: str, req_id: str, timeout_sec: float = APPROVAL_TIMEOUT_SEC) -> str:
    deadline = time.monotonic() + timeout_sec
    encoded_id = urllib.parse.quote(req_id, safe="")
    url = f"{server_url}/api/agents/decision?id={encoded_id}"

    while time.monotonic() < deadline:
        req = urllib.request.Request(url, method="GET")
        try:
            with urllib.request.urlopen(req, timeout=HTTP_TIMEOUT_SEC) as resp:
                data = json.loads(resp.read().decode("utf-8"))
            decision = str(data.get("decision") or data.get("status") or "").lower()
            if decision in ("allow", "deny", "terminal", "expired"):
                return decision
        except (urllib.error.URLError, urllib.error.HTTPError, TimeoutError, OSError, json.JSONDecodeError):
            return "expired"

        remaining = deadline - time.monotonic()
        if remaining <= 0:
            break
        time.sleep(min(POLL_INTERVAL_SEC, remaining))

    return "expired"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Bridge Claude/Codex hooks to tokenserver")
    parser.add_argument("--url", default=DEFAULT_SERVER_URL, help="tokenserver base URL")
    parser.add_argument("--agent", default=None, help="Override agent name (claude|codex)")
    args, unknown = parser.parse_known_args(argv)

    payload = _read_input_payload(unknown)
    if payload is None:
        return 0

    server_url = args.url.rstrip("/")
    event, body = _normalize_event(payload, agent_override=args.agent)
    resp = _post_event(server_url, body)
    if resp is None:
        # Server offline: exit silently without auto-approving.
        return 0

    if event != "permission":
        return 0

    req_id = str(resp.get("id") or body["id"])
    decision = _poll_decision(server_url, req_id, timeout_sec=APPROVAL_TIMEOUT_SEC)

    if decision == "allow":
        out = {
            "hookSpecificOutput": {
                "hookEventName": "PermissionRequest",
                "decision": {"behavior": "allow"},
            }
        }
        print(json.dumps(out))
    elif decision == "deny":
        out = {
            "hookSpecificOutput": {
                "hookEventName": "PermissionRequest",
                "decision": {
                    "behavior": "deny",
                    "message": "Negado pelo usuario no painel",
                },
            }
        }
        print(json.dumps(out))
    # If terminal, expired, or unknown: exit 0 with no stdout so terminal prompt stays active (never auto-approve).
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
