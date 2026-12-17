#!/usr/bin/env python3
"""Scanner leve de sessoes locais de agentes (Claude Code, Codex e Antigravity)
para alimentar o endpoint GET /api/agent-status (contrato v2) da placa ESP32-S3.
"""

from __future__ import annotations

import hashlib
import json
import os
import re
import stat
import threading
import time
from datetime import date, datetime, timedelta, UTC
from pathlib import Path
from typing import Any

ParseCache = dict[str, tuple[int, int, dict[str, Any]]]
TrackerClaudeFileCache = dict[str, tuple[int, int, date]]
TrackerCodexFileCache = dict[str, tuple[int, int, str, int | None]]
TrackerSealedCodexDays = dict[str, tuple[int, int, int]]

STATUS_VALIDADE_MS = 120_000
MAX_JOBS_PER_PROVIDER = 4
TAIL_BYTES = 16_384
CACHE_TTL_SEC = 1.5
HISTORY_WINDOW_SEC = 86_400
HISTORY_MAX_RECORDS = 64
HISTORY_CACHE_TTL_SEC = 5.0
MAX_TRACKER_WEEKS = 20
MAX_TRACKER_DAYS = MAX_TRACKER_WEEKS * 7
MAX_TRACKER_CACHE_TTL_SEC = 60.0
DATA_MINIMA_TS = 1_700_000_000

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
                        elif obj.get("type") == "response_item" and payload.get("type") == "function_call":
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
                            ) or age_ms > 60_000:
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


def _record_id(provider: str, key: str) -> str:
    return hashlib.sha256(f"{provider}:{key}".encode()).hexdigest()[:24]


def _parse_ts_seconds(value: Any) -> float | None:
    if isinstance(value, bool):
        return None
    if isinstance(value, (int, float)):
        val = float(value)
        if val <= 0:
            return None
        return val / 1000.0 if val > 1e11 else val
    if isinstance(value, str):
        raw = value.strip()
        if not raw:
            return None
        try:
            dt = datetime.fromisoformat(raw.replace("Z", "+00:00"))
        except ValueError:
            return None
        if dt.tzinfo is None:
            dt = dt.replace(tzinfo=UTC)
        return dt.timestamp()
    return None


def _session_duration_s(entry: Path, mtime: float) -> int:
    first = _read_first_line(entry)
    start_ts: float | None = None
    if first:
        try:
            obj = json.loads(first)
            if isinstance(obj, dict):
                start_ts = _parse_ts_seconds(obj.get("timestamp"))
                if start_ts is None and isinstance(obj.get("payload"), dict):
                    start_ts = _parse_ts_seconds(obj["payload"].get("timestamp"))
        except json.JSONDecodeError:
            pass
    if start_ts is None:
        try:
            st = entry.stat()
            start_ts = min(st.st_ctime, mtime)
        except OSError:
            return 0
    return max(0, min(HISTORY_WINDOW_SEC, int(mtime - start_ts)))


def _scan_claude_history(claude_projects_dir: Path, now_ts: float) -> list[dict[str, Any]]:
    if not claude_projects_dir.is_dir():
        return []
    records: list[dict[str, Any]] = []
    cutoff = now_ts - HISTORY_WINDOW_SEC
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
            if mtime < cutoff or mtime > now_ts + 300:
                continue
            age_ms = max(0, int((now_ts - mtime) * 1000))
            lines = _read_tail_lines(entry)
            project = _project_from_claude_slug(proj_dir.name)
            state = "working"
            summary = ""
            failure_reason = ""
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
                    content = msg.get("content")
                    if isinstance(content, list):
                        for item in content:
                            if not isinstance(item, dict):
                                continue
                            if item.get("type") == "text" and isinstance(item.get("text"), str):
                                txt = _sanitize_label(item["text"], 90)
                                if txt:
                                    summary = txt
                            elif item.get("type") == "tool_use" and not summary:
                                act = _normalize_activity(item.get("name"))
                                if act:
                                    summary = f"Atividade: {act}"
                if obj.get("isApiErrorMessage") or obj.get("type") == "error":
                    state = "error"
                    err_txt = obj.get("error") or obj.get("message")
                    if isinstance(err_txt, str):
                        failure_reason = _sanitize_label(err_txt, 90)
                ev_type = obj.get("type")
                if ev_type in ("assistant", "user", "api-request", "system", "progress"):
                    last_meaningful = obj

            if state != "error":
                if last_meaningful:
                    ev_type = last_meaningful.get("type")
                    msg = last_meaningful.get("message")
                    if ev_type == "assistant" and isinstance(msg, dict):
                        stop_reason = msg.get("stop_reason")
                        content = msg.get("content")
                        has_tool = isinstance(content, list) and any(
                            isinstance(x, dict) and x.get("type") == "tool_use" for x in content
                        )
                        if not has_tool and stop_reason is not None and stop_reason != "tool_use" and age_ms > 5_000:
                            state = "done"
                if age_ms > 90_000 and state == "working":
                    state = "done"

            if state == "working":
                continue

            records.append(
                {
                    "id": _record_id("claude", f"{proj_dir.name}/{entry.stem}"),
                    "provider": "claude",
                    "state": state,
                    "ended_at": int(mtime),
                    "duration_s": _session_duration_s(entry, mtime),
                    "project": project or "claude",
                    "summary": summary,
                    "failure_reason": failure_reason,
                }
            )
    return records


def _scan_codex_history(codex_sessions_dir: Path, now_ts: float) -> list[dict[str, Any]]:
    if not codex_sessions_dir.is_dir():
        return []
    records: list[dict[str, Any]] = []
    cutoff = now_ts - HISTORY_WINDOW_SEC
    today = datetime.fromtimestamp(now_ts)
    candidate_dirs = [
        codex_sessions_dir / d.strftime("%Y") / d.strftime("%m") / d.strftime("%d")
        for d in (today, today - timedelta(days=1), today - timedelta(days=2))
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
            if mtime < cutoff or mtime > now_ts + 300:
                continue
            age_ms = max(0, int((now_ts - mtime) * 1000))

            project = "codex"
            state = "working"
            summary = ""
            first = _read_first_line(entry)
            if first:
                try:
                    meta = json.loads(first)
                    if isinstance(meta, dict) and isinstance(meta.get("payload"), dict):
                        cwd = meta["payload"].get("cwd")
                        if isinstance(cwd, str) and cwd.strip():
                            project = _sanitize_label(Path(cwd.strip().replace("\\", "/")).name) or project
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
                    msg = payload.get("last_agent_message") or payload.get("message")
                    if isinstance(msg, str) and msg.strip():
                        summary = _sanitize_label(msg, 90)
                elif obj.get("type") == "response_item" and payload.get("type") == "function_call" and not summary:
                    act = _normalize_activity(payload.get("name"))
                    if act:
                        summary = f"Atividade: {act}"

            if last_ev_type == "task_complete":
                state = "done"
            elif last_ev_type == "turn_aborted":
                state = "canceled"
            elif age_ms > 90_000:
                state = "done"

            if state == "working":
                continue

            records.append(
                {
                    "id": _record_id("codex", entry.stem),
                    "provider": "codex",
                    "state": state,
                    "ended_at": int(mtime),
                    "duration_s": _session_duration_s(entry, mtime),
                    "project": project,
                    "summary": summary,
                    "failure_reason": "",
                }
            )
    return records


def _scan_antigravity_history(t3_providers_dir: Path, now_ts: float) -> list[dict[str, Any]]:
    if not t3_providers_dir.is_dir():
        return []
    records: list[dict[str, Any]] = []
    cutoff = now_ts - HISTORY_WINDOW_SEC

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
                if mtime < cutoff or mtime > now_ts + 300:
                    continue
                age_ms = max(0, int((now_ts - mtime) * 1000))
                project = "antigravity"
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
                    t = str(obj.get("type") or "")
                    if t:
                        last_type = t
                    if t == "PLANNER_RESPONSE":
                        tc = obj.get("toolCalls") or obj.get("tool_calls")
                        last_has_tools = bool(tc)
                    elif t in ("TOOL_CALL", "RUN_COMMAND"):
                        last_has_tools = True

                if last_type == "PLANNER_RESPONSE" and not last_has_tools and age_ms > 10_000 or age_ms > 60_000:
                    state = "done"

                if state == "working":
                    continue

                records.append(
                    {
                        "id": _record_id("antigravity", conv.name),
                        "provider": "antigravity",
                        "state": state,
                        "ended_at": int(mtime),
                        "duration_s": _session_duration_s(tr, mtime),
                        "project": project,
                        "summary": "",
                        "failure_reason": "",
                    }
                )
    return records


def _extract_codex_max_pct(path: Path | str, file_size: int | None = None) -> int | None:
    best: float | None = None
    for ln in _read_tail_lines(path, max_bytes=32_768, file_size=file_size):
        if "rate_limits" not in ln:
            continue
        try:
            obj = json.loads(ln)
        except json.JSONDecodeError:
            continue
        if not isinstance(obj, dict):
            continue
        payload = obj.get("payload")
        rl = None
        if obj.get("type") == "event_msg" and isinstance(payload, dict) and payload.get("type") == "token_count":
            rl = payload.get("rate_limits")
        elif isinstance(obj.get("rate_limits"), dict):
            rl = obj.get("rate_limits")
        if not isinstance(rl, dict):
            continue
        for key in ("primary", "secondary"):
            bucket = rl.get(key)
            if isinstance(bucket, dict):
                pct = bucket.get("used_percent")
                if isinstance(pct, (int, float)) and not isinstance(pct, bool):
                    val = max(0.0, min(100.0, float(pct)))
                    if best is None or val > best:
                        best = val
    return int(round(best)) if best is not None else None


def _pack_provider_tracker(counts: list[int], peaks: list[int]) -> dict[str, Any]:
    earliest = -1
    for i in range(MAX_TRACKER_DAYS):
        if counts[i] > 0 or peaks[i] >= 0:
            earliest = i
            break

    days: list[list[int]] = []
    peak_samples: list[int] = []
    max_days = 0
    max_weeks = 0

    for i in range(MAX_TRACKER_DAYS):
        p = peaks[i]
        c = counts[i]
        if p >= 0:
            p = max(0, min(100, int(p)))
            act = 2 if c >= 3 or p >= 80 else 1
            peak_samples.append(p)
            if p >= 100:
                max_days += 1
        elif c > 0:
            p = -1
            act = 2 if c >= 3 else 1
        elif earliest >= 0 and i >= earliest:
            p = -1
            act = 0
        else:
            p = -1
            act = -1
        days.append([p, act])

    for w in range(MAX_TRACKER_WEEKS):
        week_slice = days[w * 7 : (w + 1) * 7]
        if any(d[0] >= 100 for d in week_slice):
            max_weeks += 1

    avg_peak = round(sum(peak_samples) / len(peak_samples), 1) if peak_samples else -1
    return {
        "avgPeakPct": avg_peak,
        "maxWeeks": max_weeks,
        "maxDays": max_days,
        "days": days,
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
        self._history_cached_at = 0.0
        self._history_cached_payload: dict[str, Any] | None = None
        self._tracker_cached_at = 0.0
        self._tracker_cached_payload: dict[str, Any] | None = None
        self._parse_cache: ParseCache = {}
        self._tracker_claude_file_cache: TrackerClaudeFileCache = {}
        self._tracker_codex_file_cache: TrackerCodexFileCache = {}
        self._tracker_sealed_codex_days: TrackerSealedCodexDays = {}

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

    def get_agent_history_24h(
        self,
        now: float | None = None,
        use_cache: bool = True,
    ) -> dict[str, Any]:
        now_ts = time.time() if now is None else float(now)
        with self._lock:
            if (
                use_cache
                and self._history_cached_payload is not None
                and (now_ts - self._history_cached_at) < HISTORY_CACHE_TTL_SEC
            ):
                return self._history_cached_payload

        generated_at = max(int(now_ts), DATA_MINIMA_TS)
        raw_records = (
            _scan_claude_history(self.claude_projects_dir, now_ts)
            + _scan_codex_history(self.codex_sessions_dir, now_ts)
            + _scan_antigravity_history(self.t3_providers_dir, now_ts)
        )
        by_id: dict[str, dict[str, Any]] = {}
        min_ended = generated_at - HISTORY_WINDOW_SEC
        for rec in raw_records:
            rec_id = str(rec.get("id") or "")
            if len(rec_id) != 24:
                continue
            ended_at = int(rec.get("ended_at") or generated_at)
            if ended_at < min_ended:
                continue
            if ended_at > generated_at:
                ended_at = generated_at
            rec["ended_at"] = ended_at
            prev = by_id.get(rec_id)
            if prev is None or ended_at > int(prev["ended_at"]):
                by_id[rec_id] = rec

        deduped = sorted(by_id.values(), key=lambda r: (-int(r["ended_at"]), str(r["id"])))
        partial = len(deduped) > HISTORY_MAX_RECORDS
        payload = {
            "v": 1,
            "generated_at": generated_at,
            "partial": partial,
            "records": deduped[:HISTORY_MAX_RECORDS],
        }
        with self._lock:
            if use_cache:
                self._history_cached_at = now_ts
                self._history_cached_payload = payload
        return payload

    def get_max_tracker_20w(
        self,
        now: float | None = None,
        use_cache: bool = True,
        current_tokens: dict[str, Any] | None = None,
    ) -> dict[str, Any]:
        now_ts = time.time() if now is None else float(now)
        with self._lock:
            if (
                use_cache
                and self._tracker_cached_payload is not None
                and (now_ts - self._tracker_cached_at) < MAX_TRACKER_CACHE_TTL_SEC
            ):
                return self._tracker_cached_payload
            claude_file_cache_snapshot = dict(self._tracker_claude_file_cache)
            codex_file_cache_snapshot = dict(self._tracker_codex_file_cache)
            sealed_codex_days_snapshot = dict(self._tracker_sealed_codex_days)

        today = datetime.fromtimestamp(now_ts).date()
        today_key = today.isoformat()
        claude_counts = [0] * MAX_TRACKER_DAYS
        claude_peaks = [-1] * MAX_TRACKER_DAYS
        codex_counts = [0] * MAX_TRACKER_DAYS
        codex_peaks = [-1] * MAX_TRACKER_DAYS

        seen_claude_keys: set[str] = set()
        claude_cache_updates: TrackerClaudeFileCache = {}
        claude_dir_scanned = False
        if self.claude_projects_dir.is_dir():
            try:
                proj_it = os.scandir(self.claude_projects_dir)
            except OSError:
                proj_it = None
            if proj_it is not None:
                claude_dir_scanned = True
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
                                if not entry.name.endswith(".jsonl"):
                                    continue
                                try:
                                    if not entry.is_file():
                                        continue
                                    st = entry.stat()
                                except OSError:
                                    continue
                                cache_key = entry.path
                                seen_claude_keys.add(cache_key)
                                cached_claude = claude_file_cache_snapshot.get(cache_key)
                                if (
                                    cached_claude is not None
                                    and cached_claude[0] == st.st_mtime_ns
                                    and cached_claude[1] == st.st_size
                                ):
                                    d = cached_claude[2]
                                else:
                                    d = datetime.fromtimestamp(st.st_mtime).date()
                                    claude_cache_updates[cache_key] = (
                                        st.st_mtime_ns,
                                        st.st_size,
                                        d,
                                    )
                                delta = (today - d).days
                                if 0 <= delta < MAX_TRACKER_DAYS:
                                    claude_counts[MAX_TRACKER_DAYS - 1 - delta] += 1
        else:
            claude_dir_scanned = True

        valid_date_keys: set[str] = set()
        walked_codex_dirs: dict[str, set[str]] = {}
        missing_codex_dates: set[str] = set()
        codex_file_cache_updates: TrackerCodexFileCache = {}
        sealed_codex_days_updates: TrackerSealedCodexDays = {}
        codex_root_exists = self.codex_sessions_dir.is_dir()

        if codex_root_exists:
            for delta in range(MAX_TRACKER_DAYS):
                d = today - timedelta(days=delta)
                date_key = d.isoformat()
                valid_date_keys.add(date_key)
                day_dir = self.codex_sessions_dir / d.strftime("%Y") / d.strftime("%m") / d.strftime("%d")
                try:
                    dir_st = os.stat(day_dir)
                except OSError:
                    missing_codex_dates.add(date_key)
                    continue
                if not stat.S_ISDIR(dir_st.st_mode):
                    missing_codex_dates.add(date_key)
                    continue
                idx = MAX_TRACKER_DAYS - 1 - delta
                if delta > 0:
                    sealed = sealed_codex_days_snapshot.get(date_key)
                    if sealed is not None and sealed[0] == dir_st.st_mtime_ns:
                        codex_counts[idx] = sealed[1]
                        codex_peaks[idx] = sealed[2]
                        continue
                try:
                    file_it = os.scandir(day_dir)
                except OSError:
                    continue
                seen_in_dir: set[str] = set()
                day_count = 0
                day_peak = -1
                with file_it:
                    for entry in file_it:
                        if not entry.name.endswith(".jsonl"):
                            continue
                        try:
                            if not entry.is_file():
                                continue
                            st = entry.stat()
                        except OSError:
                            continue
                        cache_key = entry.path
                        seen_in_dir.add(cache_key)
                        day_count += 1
                        cached_codex = codex_file_cache_snapshot.get(cache_key)
                        if (
                            cached_codex is not None
                            and cached_codex[0] == st.st_mtime_ns
                            and cached_codex[1] == st.st_size
                        ):
                            pct = cached_codex[3]
                        else:
                            pct = _extract_codex_max_pct(cache_key, file_size=st.st_size)
                            codex_file_cache_updates[cache_key] = (
                                st.st_mtime_ns,
                                st.st_size,
                                date_key,
                                pct,
                            )
                        if pct is not None and pct > day_peak:
                            day_peak = pct
                codex_counts[idx] = day_count
                codex_peaks[idx] = day_peak
                walked_codex_dirs[date_key] = seen_in_dir
                if delta > 0:
                    sealed_codex_days_updates[date_key] = (
                        dir_st.st_mtime_ns,
                        day_count,
                        day_peak,
                    )

        if isinstance(current_tokens, dict):
            for key in ("claudeSessionPct", "claudeWeekPct"):
                val = current_tokens.get(key)
                if isinstance(val, (int, float)) and not isinstance(val, bool):
                    iv = max(0, min(100, int(round(float(val)))))
                    if iv > claude_peaks[-1]:
                        claude_peaks[-1] = iv
            for key in ("codexSessionPct", "codexWeekPct"):
                val = current_tokens.get(key)
                if isinstance(val, (int, float)) and not isinstance(val, bool):
                    iv = max(0, min(100, int(round(float(val)))))
                    if iv > codex_peaks[-1]:
                        codex_peaks[-1] = iv

        claude_pack = _pack_provider_tracker(claude_counts, claude_peaks)
        codex_pack = _pack_provider_tracker(codex_counts, codex_peaks)

        active_any = [
            (claude_pack["days"][i][1] > 0 or codex_pack["days"][i][1] > 0)
            for i in range(MAX_TRACKER_DAYS)
        ]
        streak = 0
        pos = MAX_TRACKER_DAYS - 1
        if pos >= 0 and not active_any[pos] and pos > 0 and active_any[pos - 1]:
            pos -= 1
        while pos >= 0 and active_any[pos]:
            streak += 1
            pos -= 1

        payload = {
            "v": 1,
            "weeks": MAX_TRACKER_WEEKS,
            "stale": False,
            "codingStreakDays": streak,
            "claude": claude_pack,
            "codex": codex_pack,
        }
        with self._lock:
            if claude_dir_scanned:
                for k in list(self._tracker_claude_file_cache):
                    if k not in seen_claude_keys:
                        del self._tracker_claude_file_cache[k]
                self._tracker_claude_file_cache.update(claude_cache_updates)

            if not codex_root_exists:
                self._tracker_sealed_codex_days.clear()
                self._tracker_codex_file_cache.clear()
            else:
                for date_key in list(self._tracker_sealed_codex_days):
                    if (
                        date_key not in valid_date_keys
                        or date_key == today_key
                        or date_key in missing_codex_dates
                    ):
                        del self._tracker_sealed_codex_days[date_key]
                self._tracker_sealed_codex_days.update(sealed_codex_days_updates)

                for path_key, entry_val in list(self._tracker_codex_file_cache.items()):
                    entry_date = entry_val[2]
                    if (
                        entry_date not in valid_date_keys
                        or entry_date in missing_codex_dates
                        or (entry_date in walked_codex_dirs and path_key not in walked_codex_dirs[entry_date])
                    ):
                        del self._tracker_codex_file_cache[path_key]
                self._tracker_codex_file_cache.update(codex_file_cache_updates)

            if use_cache:
                self._tracker_cached_at = now_ts
                self._tracker_cached_payload = payload
        return payload
