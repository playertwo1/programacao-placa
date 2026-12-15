#!/usr/bin/env python3
"""Scanner leve de sessoes locais de agentes (Claude Code, Codex e Antigravity)
para alimentar o endpoint GET /api/agent-status (contrato v2) da placa ESP32-S3.
"""

from __future__ import annotations

import json
import re
import threading
import time
from datetime import datetime, timedelta
from pathlib import Path
from typing import Any

STATUS_VALIDADE_MS = 120_000
MAX_JOBS_PER_PROVIDER = 4
TAIL_BYTES = 16_384
CACHE_TTL_SEC = 1.5

_INVALID_LABEL_RE = re.compile(r"[/\\:\r\n\t]+")
_PROJETOS_RE = re.compile(r"projetos[/\\]+([A-Za-z0-9._-]+)", re.IGNORECASE)


def _sanitize_label(text: str | None, max_len: int = 40) -> str:
    if not text:
        return ""
    cleaned = _INVALID_LABEL_RE.sub(" ", str(text)).strip()
    return cleaned[:max_len]


def _read_tail_lines(path: Path, max_bytes: int = TAIL_BYTES) -> list[str]:
    try:
        size = path.stat().st_size
        with path.open("rb") as f:
            if size > max_bytes:
                f.seek(size - max_bytes)
                raw = f.read()
                nl = raw.find(b"\n")
                if nl != -1:
                    raw = raw[nl + 1 :]
            else:
                raw = f.read()
        return raw.decode("utf-8", errors="replace").splitlines()
    except OSError:
        return []


def _read_first_line(path: Path, max_bytes: int = 4096) -> str:
    try:
        with path.open("rb") as f:
            raw = f.read(max_bytes)
        nl = raw.find(b"\n")
        if nl != -1:
            raw = raw[:nl]
        return raw.decode("utf-8", errors="replace").strip()
    except OSError:
        return ""


def _project_from_claude_slug(slug: str) -> str:
    # Ex.: C--Users-notefael-projetos-coucou -> coucou
    m = re.search(r"projetos-(.+)$", slug, re.IGNORECASE)
    if m:
        return _sanitize_label(m.group(1))
    parts = [p for p in slug.split("-") if p]
    return _sanitize_label(parts[-1] if parts else slug)


def _short_model(model: str | None) -> str:
    if not model:
        return ""
    low = model.lower()
    if "opus" in low:
        return "opus"
    if "sonnet" in low:
        return "sonnet"
    if "haiku" in low:
        return "haiku"
    return _sanitize_label(model, 24)


def _normalize_activity(tool_name: str | None) -> str:
    if not tool_name:
        return ""
    low = tool_name.lower()
    if any(k in low for k in ("read", "view", "cat")):
        return "read"
    if any(k in low for k in ("edit", "write", "patch", "replace")):
        return "edit"
    if any(k in low for k in ("grep", "glob", "search", "find")):
        return "search"
    if any(k in low for k in ("test", "pytest")):
        return "test"
    if any(k in low for k in ("build", "compil")):
        return "build"
    if any(k in low for k in ("bash", "shell", "command", "exec", "run")):
        return "bash"
    return _sanitize_label(tool_name, 20)


def _scan_claude(claude_projects_dir: Path, now_ts: float) -> list[dict[str, Any]]:
    if not claude_projects_dir.is_dir():
        return []
    jobs: list[dict[str, Any]] = []
    cutoff = now_ts - (STATUS_VALIDADE_MS / 1000.0)
    try:
        proj_dirs = list(claude_projects_dir.iterdir())
    except OSError:
        return []

    for proj_dir in proj_dirs:
        if not proj_dir.is_dir():
            continue
        try:
            entries = list(proj_dir.iterdir())
        except OSError:
            continue
        for entry in entries:
            if not entry.is_file() or entry.suffix != ".jsonl":
                continue
            try:
                mtime = entry.stat().st_mtime
            except OSError:
                continue
            if mtime < cutoff:
                continue
            age_ms = max(0, int((now_ts - mtime) * 1000))
            if age_ms > STATUS_VALIDADE_MS:
                continue

            lines = _read_tail_lines(entry)
            project = _project_from_claude_slug(proj_dir.name)
            model = ""
            activity = ""
            state = "working"
            last_meaningful: dict[str, Any] | None = None

            for ln in lines:
                if not ln.strip():
                    continue
                try:
                    obj = json.loads(ln)
                except json.JSONDecodeError:
                    continue
                if not isinstance(obj, dict):
                    continue
                cwd = obj.get("cwd")
                if isinstance(cwd, str) and cwd.strip():
                    project = _sanitize_label(Path(cwd.strip().replace("\\", "/")).name) or project
                msg = obj.get("message")
                if isinstance(msg, dict):
                    m = msg.get("model")
                    if isinstance(m, str) and m:
                        model = _short_model(m)
                    content = msg.get("content")
                    if isinstance(content, list):
                        for item in content:
                            if isinstance(item, dict) and item.get("type") == "tool_use":
                                activity = _normalize_activity(item.get("name"))
                ev_type = obj.get("type")
                if ev_type in ("assistant", "user", "api-request", "system", "progress"):
                    last_meaningful = obj

            if last_meaningful:
                ev_type = last_meaningful.get("type")
                msg = last_meaningful.get("message")
                if ev_type == "assistant" and isinstance(msg, dict):
                    stop_reason = msg.get("stop_reason")
                    content = msg.get("content")
                    has_tool = isinstance(content, list) and any(
                        isinstance(x, dict) and x.get("type") == "tool_use" for x in content
                    )
                    if (
                        not has_tool
                        and stop_reason is not None
                        and stop_reason != "tool_use"
                        and age_ms > 5_000
                    ):
                        state = "done"

            if age_ms > 90_000 and state == "working":
                state = "done"

            jobs.append(
                {
                    "task_id": entry.stem[:32],
                    "state": state,
                    "updated_ms": age_ms,
                    "project": project or "claude",
                    "model": model,
                    "effort": "",
                    "activity": activity if state == "working" else "",
                }
            )
    return jobs


def _scan_codex(codex_sessions_dir: Path, now_ts: float) -> list[dict[str, Any]]:
    if not codex_sessions_dir.is_dir():
        return []
    jobs: list[dict[str, Any]] = []
    cutoff = now_ts - (STATUS_VALIDADE_MS / 1000.0)
    today = datetime.fromtimestamp(now_ts)
    candidate_dirs = [
        codex_sessions_dir / d.strftime("%Y") / d.strftime("%m") / d.strftime("%d")
        for d in (today, today - timedelta(days=1))
    ]

    for day_dir in candidate_dirs:
        if not day_dir.is_dir():
            continue
        try:
            entries = list(day_dir.iterdir())
        except OSError:
            continue
        for entry in entries:
            if not entry.is_file() or entry.suffix != ".jsonl":
                continue
            try:
                mtime = entry.stat().st_mtime
            except OSError:
                continue
            if mtime < cutoff:
                continue
            age_ms = max(0, int((now_ts - mtime) * 1000))
            if age_ms > STATUS_VALIDADE_MS:
                continue

            project = "codex"
            model = ""
            effort = ""
            activity = ""
            state = "working"

            first = _read_first_line(entry)
            if first:
                try:
                    meta = json.loads(first)
                    if isinstance(meta, dict):
                        payload = meta.get("payload")
                        if isinstance(payload, dict):
                            cwd = payload.get("cwd")
                            if isinstance(cwd, str) and cwd.strip():
                                project = _sanitize_label(Path(cwd.strip().replace("\\", "/")).name) or project
                            if isinstance(payload.get("model"), str):
                                model = _short_model(payload["model"])
                except json.JSONDecodeError:
                    pass

            lines = _read_tail_lines(entry)
            last_ev_type = ""
            for ln in lines:
                if not ln.strip():
                    continue
                try:
                    obj = json.loads(ln)
                except json.JSONDecodeError:
                    continue
                if not isinstance(obj, dict):
                    continue
                payload = obj.get("payload")
                if not isinstance(payload, dict):
                    continue
                if obj.get("type") == "turn_context":
                    if isinstance(payload.get("model"), str):
                        model = _short_model(payload["model"])
                    if isinstance(payload.get("effort"), str):
                        effort = _sanitize_label(payload["effort"], 12)
                    cwd = payload.get("cwd")
                    if isinstance(cwd, str) and cwd.strip():
                        project = _sanitize_label(Path(cwd.strip().replace("\\", "/")).name) or project
                elif obj.get("type") == "event_msg":
                    ptype = str(payload.get("type") or "")
                    if ptype in (
                        "task_started",
                        "agent_reasoning",
                        "exec_command_begin",
                        "patch_apply_begin",
                        "task_complete",
                        "turn_aborted",
                    ):
                        last_ev_type = ptype
                    if ptype == "exec_command_begin":
                        activity = "bash"
                    elif ptype == "patch_apply_begin":
                        activity = "edit"
                elif (
                    obj.get("type") == "response_item"
                    and payload.get("type") == "function_call"
                ):
                    activity = _normalize_activity(payload.get("name"))

            if last_ev_type == "task_complete":
                state = "done"
            elif last_ev_type == "turn_aborted":
                state = "canceled"
            elif age_ms > 90_000:
                state = "done"

            jobs.append(
                {
                    "task_id": entry.stem[-32:],
                    "state": state,
                    "updated_ms": age_ms,
                    "project": project,
                    "model": model,
                    "effort": effort,
                    "activity": activity if state == "working" else "",
                }
            )
    return jobs


def _scan_antigravity(t3_providers_dir: Path, now_ts: float) -> list[dict[str, Any]]:
    if not t3_providers_dir.is_dir():
        return []
    jobs: list[dict[str, Any]] = []
    cutoff = now_ts - (STATUS_VALIDADE_MS / 1000.0)

    try:
        provider_dirs = [
            d for d in t3_providers_dir.iterdir()
            if d.is_dir() and d.name.lower().startswith("antigravity")
        ]
    except OSError:
        return []

    for pdir in provider_dirs:
        try:
            instance_dirs = [d for d in pdir.iterdir() if d.is_dir()]
        except OSError:
            continue
        for inst in instance_dirs:
            brain_dir = inst / "antigravity-acp" / "brain"
            if not brain_dir.is_dir():
                continue
            try:
                conv_dirs = [d for d in brain_dir.iterdir() if d.is_dir()]
            except OSError:
                continue
            for conv in conv_dirs:
                tr = conv / ".system_generated" / "logs" / "transcript.jsonl"
                if not tr.is_file():
                    continue
                try:
                    mtime = tr.stat().st_mtime
                except OSError:
                    continue
                if mtime < cutoff:
                    continue
                age_ms = max(0, int((now_ts - mtime) * 1000))
                if age_ms > STATUS_VALIDADE_MS:
                    continue

                model = ""
                project = "antigravity"
                activity = ""
                state = "working"
                last_type = ""
                last_has_tools = False

                lines = _read_tail_lines(tr)
                for ln in lines:
                    if not ln.strip():
                        continue
                    m_proj = _PROJETOS_RE.search(ln)
                    if m_proj:
                        project = _sanitize_label(m_proj.group(1)) or project
                    try:
                        obj = json.loads(ln)
                    except json.JSONDecodeError:
                        continue
                    if not isinstance(obj, dict):
                        continue
                    if isinstance(obj.get("model"), str) and obj["model"]:
                        model = _short_model(obj["model"])
                    t = str(obj.get("type") or "")
                    if t:
                        last_type = t
                    if t == "PLANNER_RESPONSE":
                        tc = obj.get("toolCalls") or obj.get("tool_calls")
                        last_has_tools = bool(tc)
                        if isinstance(tc, list) and tc and isinstance(tc[-1], dict):
                            activity = _normalize_activity(tc[-1].get("name"))
                    elif t in ("TOOL_CALL", "RUN_COMMAND"):
                        last_has_tools = True
                        activity = _normalize_activity(obj.get("name") or t)

                if (
                    last_type == "PLANNER_RESPONSE" and not last_has_tools and age_ms > 10_000
                ) or age_ms > 60_000:
                    state = "done"

                jobs.append(
                    {
                        "task_id": conv.name[:32],
                        "state": state,
                        "updated_ms": age_ms,
                        "project": project,
                        "model": model,
                        "effort": "",
                        "activity": activity if state == "working" else "",
                    }
                )
    return jobs


def _sort_and_pack(jobs: list[dict[str, Any]]) -> dict[str, Any]:
    # Deduplicate by task_id keeping the freshest entry
    by_id: dict[str, dict[str, Any]] = {}
    for j in jobs:
        tid = str(j.get("task_id") or "")
        prev = by_id.get(tid)
        if prev is None or int(j.get("updated_ms", 0)) < int(prev.get("updated_ms", 0)):
            by_id[tid] = j
    deduped = list(by_id.values())
    priority = {"working": 0, "waiting": 1, "error": 2, "done": 3, "canceled": 4}
    deduped.sort(key=lambda x: (priority.get(x["state"], 9), x["updated_ms"]))
    active_count = sum(1 for x in deduped if x["state"] == "working")
    return {
        "active_count": active_count,
        "jobs": deduped[:MAX_JOBS_PER_PROVIDER],
    }


class LocalAgentScanner:
    """Thread-safe cached scanner for Claude Code, Codex, and Antigravity sessions."""

    def __init__(
        self,
        claude_projects_dir: Path | None = None,
        codex_sessions_dir: Path | None = None,
        t3_providers_dir: Path | None = None,
    ) -> None:
        home = Path.home()
        self.claude_projects_dir = claude_projects_dir or (home / ".claude" / "projects")
        self.codex_sessions_dir = codex_sessions_dir or (home / ".codex" / "sessions")
        self.t3_providers_dir = t3_providers_dir or (home / ".t3" / "userdata" / "providers")
        self._lock = threading.Lock()
        self._seq = 0
        self._cached_at = 0.0
        self._cached_payload: dict[str, Any] | None = None

    def get_agent_status_v2(
        self,
        now: float | None = None,
        use_cache: bool = True,
    ) -> dict[str, Any]:
        now_ts = time.time() if now is None else float(now)
        with self._lock:
            if (
                use_cache
                and self._cached_payload is not None
                and (now_ts - self._cached_at) < CACHE_TTL_SEC
            ):
                return self._cached_payload

        claude_jobs = _scan_claude(self.claude_projects_dir, now_ts)
        codex_jobs = _scan_codex(self.codex_sessions_dir, now_ts)
        agy_jobs = _scan_antigravity(self.t3_providers_dir, now_ts)

        with self._lock:
            self._seq += 1
            payload = {
                "v": 2,
                "seq": self._seq,
                "agents": {
                    "claude": _sort_and_pack(claude_jobs),
                    "codex": _sort_and_pack(codex_jobs),
                    "antigravity": _sort_and_pack(agy_jobs),
                },
                "pending": None,
            }
            if use_cache:
                self._cached_at = now_ts
                self._cached_payload = payload
            return payload
