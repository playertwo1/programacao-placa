#!/usr/bin/env python3
"""Scanner leve de sessoes locais de agentes (Claude Code, Codex e Antigravity)
para alimentar o endpoint GET /api/agent-status (contrato v2) da placa ESP32-S3.
"""

from __future__ import annotations

import json
import os
import re
import stat
import threading
import time
from datetime import datetime, timedelta
from pathlib import Path
from typing import Any

ParseCache = dict[str, tuple[int, int, dict[str, Any]]]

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


def _read_tail_lines(
    path: Path | str,
    max_bytes: int = TAIL_BYTES,
    file_size: int | None = None,
) -> list[str]:
    try:
        size = Path(path).stat().st_size if file_size is None else file_size
        with open(path, "rb") as f:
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


def _read_first_line(path: Path | str, max_bytes: int = 4096) -> str:
    try:
        with open(path, "rb") as f:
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


def _scan_claude(
    claude_projects_dir: Path,
    now_ts: float,
    parse_cache: ParseCache | None = None,
    cache_updates: ParseCache | None = None,
    seen_keys: set[str] | None = None,
) -> list[dict[str, Any]]:
    jobs: list[dict[str, Any]] = []
    cutoff = now_ts - (STATUS_VALIDADE_MS / 1000.0)
    try:
        proj_it = os.scandir(claude_projects_dir)
    except OSError:
        return []

    with proj_it:
        for proj_entry in proj_it:
            try:
                if not proj_entry.is_dir():
                    continue
                file_it = os.scandir(proj_entry.path)
            except OSError:
                continue
            with file_it:
                for entry in file_it:
                    stem, suffix = os.path.splitext(entry.name)
                    if suffix != ".jsonl":
                        continue
                    try:
                        if not entry.is_file():
                            continue
                        st = entry.stat()
                    except OSError:
                        continue
                    mtime = st.st_mtime
                    if mtime < cutoff:
                        continue
                    age_ms = max(0, int((now_ts - mtime) * 1000))
                    if age_ms > STATUS_VALIDADE_MS:
                        continue

                    cache_key = entry.path
                    if seen_keys is not None:
                        seen_keys.add(cache_key)

                    cached = parse_cache.get(cache_key) if parse_cache is not None else None
                    if (
                        cached is not None
                        and cached[0] == st.st_mtime_ns
                        and cached[1] == st.st_size
                    ):
                        meta = cached[2]
                    else:
                        lines = _read_tail_lines(cache_key, file_size=st.st_size)
                        project = _project_from_claude_slug(proj_entry.name)
                        model = ""
                        activity = ""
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

                        done_after_5s = False
                        if last_meaningful:
                            ev_type = last_meaningful.get("type")
                            msg = last_meaningful.get("message")
                            if ev_type == "assistant" and isinstance(msg, dict):
                                stop_reason = msg.get("stop_reason")
                                content = msg.get("content")
                                has_tool = isinstance(content, list) and any(
                                    isinstance(x, dict) and x.get("type") == "tool_use" for x in content
                                )
                                if not has_tool and (
                                    stop_reason == "end_turn"
                                    or (stop_reason is not None and stop_reason != "tool_use")
                                ):
                                    done_after_5s = True

                        meta = {
                            "project": project or "claude",
                            "model": model,
                            "activity": activity,
                            "done_after_5s": done_after_5s,
                        }
                        target_cache = cache_updates if cache_updates is not None else parse_cache
                        if target_cache is not None:
                            target_cache[cache_key] = (st.st_mtime_ns, st.st_size, meta)

                    state = "working"
                    if meta["done_after_5s"] and age_ms > 5_000:
                        state = "done"
                    if age_ms > 90_000 and state == "working":
                        state = "done"

                    jobs.append(
                        {
                            "task_id": stem[:32],
                            "state": state,
                            "updated_ms": age_ms,
                            "project": meta["project"],
                            "model": meta["model"],
                            "effort": "",
                            "activity": meta["activity"] if state == "working" else "",
                        }
                    )
    return jobs


def _scan_codex(
    codex_sessions_dir: Path,
    now_ts: float,
    parse_cache: ParseCache | None = None,
    cache_updates: ParseCache | None = None,
    seen_keys: set[str] | None = None,
) -> list[dict[str, Any]]:
    jobs: list[dict[str, Any]] = []
    cutoff = now_ts - (STATUS_VALIDADE_MS / 1000.0)
    today = datetime.fromtimestamp(now_ts)
    candidate_dirs = [
        codex_sessions_dir / d.strftime("%Y") / d.strftime("%m") / d.strftime("%d")
        for d in (today, today - timedelta(days=1))
    ]

    for day_dir in candidate_dirs:
        try:
            file_it = os.scandir(day_dir)
        except OSError:
            continue
        with file_it:
            for entry in file_it:
                stem, suffix = os.path.splitext(entry.name)
                if suffix != ".jsonl":
                    continue
                try:
                    if not entry.is_file():
                        continue
                    st = entry.stat()
                except OSError:
                    continue
                mtime = st.st_mtime
                if mtime < cutoff:
                    continue
                age_ms = max(0, int((now_ts - mtime) * 1000))
                if age_ms > STATUS_VALIDADE_MS:
                    continue

                cache_key = entry.path
                if seen_keys is not None:
                    seen_keys.add(cache_key)

                cached = parse_cache.get(cache_key) if parse_cache is not None else None
                if (
                    cached is not None
                    and cached[0] == st.st_mtime_ns
                    and cached[1] == st.st_size
                ):
                    meta = cached[2]
                else:
                    project = "codex"
                    model = ""
                    effort = ""
                    activity = ""

                    first = _read_first_line(cache_key)
                    if first:
                        try:
                            meta_obj = json.loads(first)
                            if isinstance(meta_obj, dict):
                                payload = meta_obj.get("payload")
                                if isinstance(payload, dict):
                                    cwd = payload.get("cwd")
                                    if isinstance(cwd, str) and cwd.strip():
                                        project = _sanitize_label(Path(cwd.strip().replace("\\", "/")).name) or project
                                    if isinstance(payload.get("model"), str):
                                        model = _short_model(payload["model"])
                        except json.JSONDecodeError:
                            pass

                    lines = _read_tail_lines(cache_key, file_size=st.st_size)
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
                        elif obj.get("type") == "response_item":
                            if payload.get("type") == "function_call":
                                activity = _normalize_activity(payload.get("name"))

                    meta = {
                        "project": project,
                        "model": model,
                        "effort": effort,
                        "activity": activity,
                        "last_ev_type": last_ev_type,
                    }
                    target_cache = cache_updates if cache_updates is not None else parse_cache
                    if target_cache is not None:
                        target_cache[cache_key] = (st.st_mtime_ns, st.st_size, meta)

                state = "working"
                last_ev_type = meta["last_ev_type"]
                if last_ev_type == "task_complete":
                    state = "done"
                elif last_ev_type == "turn_aborted":
                    state = "canceled"
                elif age_ms > 90_000:
                    state = "done"

                jobs.append(
                    {
                        "task_id": stem[-32:],
                        "state": state,
                        "updated_ms": age_ms,
                        "project": meta["project"],
                        "model": meta["model"],
                        "effort": meta["effort"],
                        "activity": meta["activity"] if state == "working" else "",
                    }
                )
    return jobs


def _scan_antigravity(
    t3_providers_dir: Path,
    now_ts: float,
    parse_cache: ParseCache | None = None,
    cache_updates: ParseCache | None = None,
    seen_keys: set[str] | None = None,
) -> list[dict[str, Any]]:
    jobs: list[dict[str, Any]] = []
    cutoff = now_ts - (STATUS_VALIDADE_MS / 1000.0)

    try:
        prov_it = os.scandir(t3_providers_dir)
    except OSError:
        return []

    with prov_it:
        for pentry in prov_it:
            if not pentry.name.lower().startswith("antigravity"):
                continue
            try:
                if not pentry.is_dir():
                    continue
                inst_it = os.scandir(pentry.path)
            except OSError:
                continue
            with inst_it:
                for ientry in inst_it:
                    try:
                        if not ientry.is_dir():
                            continue
                        brain_dir = os.path.join(ientry.path, "antigravity-acp", "brain")
                        conv_it = os.scandir(brain_dir)
                    except OSError:
                        continue
                    with conv_it:
                        for conv_entry in conv_it:
                            try:
                                if not conv_entry.is_dir():
                                    continue
                            except OSError:
                                continue
                            tr_path = os.path.join(
                                conv_entry.path, ".system_generated", "logs", "transcript.jsonl"
                            )
                            try:
                                st = os.stat(tr_path)
                            except OSError:
                                continue
                            if not stat.S_ISREG(st.st_mode):
                                continue
                            mtime = st.st_mtime
                            if mtime < cutoff:
                                continue
                            age_ms = max(0, int((now_ts - mtime) * 1000))
                            if age_ms > STATUS_VALIDADE_MS:
                                continue

                            if seen_keys is not None:
                                seen_keys.add(tr_path)

                            cached = parse_cache.get(tr_path) if parse_cache is not None else None
                            if (
                                cached is not None
                                and cached[0] == st.st_mtime_ns
                                and cached[1] == st.st_size
                            ):
                                meta = cached[2]
                            else:
                                model = ""
                                project = "antigravity"
                                activity = ""
                                last_type = ""
                                last_has_tools = False

                                lines = _read_tail_lines(tr_path, file_size=st.st_size)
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

                                meta = {
                                    "project": project,
                                    "model": model,
                                    "activity": activity,
                                    "last_type": last_type,
                                    "last_has_tools": last_has_tools,
                                }
                                target_cache = cache_updates if cache_updates is not None else parse_cache
                                if target_cache is not None:
                                    target_cache[tr_path] = (st.st_mtime_ns, st.st_size, meta)

                            state = "working"
                            if (
                                meta["last_type"] == "PLANNER_RESPONSE"
                                and not meta["last_has_tools"]
                                and age_ms > 10_000
                            ):
                                state = "done"
                            elif age_ms > 60_000:
                                state = "done"

                            jobs.append(
                                {
                                    "task_id": conv_entry.name[:32],
                                    "state": state,
                                    "updated_ms": age_ms,
                                    "project": meta["project"],
                                    "model": meta["model"],
                                    "effort": "",
                                    "activity": meta["activity"] if state == "working" else "",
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
        self._parse_cache: ParseCache = {}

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
            cache_snapshot = dict(self._parse_cache)

        cache_updates: ParseCache = {}
        seen_keys: set[str] = set()
        claude_jobs = _scan_claude(
            self.claude_projects_dir,
            now_ts,
            parse_cache=cache_snapshot,
            cache_updates=cache_updates,
            seen_keys=seen_keys,
        )
        codex_jobs = _scan_codex(
            self.codex_sessions_dir,
            now_ts,
            parse_cache=cache_snapshot,
            cache_updates=cache_updates,
            seen_keys=seen_keys,
        )
        agy_jobs = _scan_antigravity(
            self.t3_providers_dir,
            now_ts,
            parse_cache=cache_snapshot,
            cache_updates=cache_updates,
            seen_keys=seen_keys,
        )

        with self._lock:
            for k in list(self._parse_cache):
                if k not in seen_keys:
                    del self._parse_cache[k]
            self._parse_cache.update(cache_updates)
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
