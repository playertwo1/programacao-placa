# Baseado no VibePulse (github.com/niclasvestlund-YT/vibepulse) - Licenca MIT
"""Local token quota & agent panel server for ESP32-S3 AMOLED (U1, U2, V8)."""

from __future__ import annotations

import argparse
import contextlib
from datetime import UTC, datetime
import hashlib
import hmac
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import ipaddress
import json
import math
import os
from pathlib import Path
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid

from agent_scanner import LocalAgentScanner
from openusage_client import (
    get_openusage_status,
    parse_openusage_snapshot,
    read_openusage_quotas,
)

DEFAULT_HOST = "127.0.0.1"
DEFAULT_PORT = 8737
CLAUDE_CACHE_TTL_SEC = 240
CLAUDE_ERROR_CACHE_TTL_SEC = 60
CLAUDE_HTTP_TIMEOUT_SEC = 4
APPROVAL_TTL_SEC = 115
DANGER_HOLD_MS = 2000
INTERACTION_TS_WINDOW_SEC = 90
RELAY_MIN_INTERVAL_SEC = 300
OPENUSAGE_PROBE_INTERVAL_SEC = 30.0
MAX_BODY_BYTES = 65536
PAIRING_KEY_ENV = "TOKENSERVER_PAIRING_KEY"
PAIRING_KEY_FILE_ENV = "TOKENSERVER_KEY_FILE"

SHELL_META_TOKENS = (";", "|", "&", ">", "<", "`", "$(", "\n", "\r")

ANTHROPIC_USAGE_URL = "https://api.anthropic.com/api/oauth/usage"
ANTHROPIC_BETA_HEADER = "oauth-2025-04-20"

DANGEROUS_PATTERNS = (
    "rm ",
    "del ",
    "remove-item",
    "git push",
    "wrangler deploy",
    "publish",
    "format",
    "--force",
    "reset --hard",
)

ALLOWED_USAGE_KEYS = (
    "claudeSessionPct",
    "claudeSessionResetMin",
    "claudeWeekPct",
    "claudeWeekResetMin",
    "codexSessionPct",
    "codexSessionResetMin",
    "codexWeekPct",
    "codexWeekResetMin",
    "antigravitySessionPct",
    "antigravitySessionResetMin",
    "antigravityWeekPct",
    "antigravityWeekResetMin",
    "claudeStale",
    "codexStale",
    "antigravityStale",
    "updatedAt",
)

_claude_cache_lock = threading.Lock()
_claude_cache: dict[str, object] = {"ts": 0.0, "ttl": 0.0, "data": None}
_claude_refresh_in_flight = False
_claude_refresh_done_event: threading.Event | None = None

CODEX_READ_CHUNK_BYTES = 65536
_CODEX_MAX_WATCHED_FILES = 32
_CODEX_QUOTA_KEYS = (
    "codexSessionPct",
    "codexSessionResetMin",
    "codexWeekPct",
    "codexWeekResetMin",
    "codexStale",
)

_codex_cache_lock = threading.Lock()
_codex_cache: dict[str, object] = {
    "sessions_dir": None,
    "path": None,
    "parent_mtime_ns": None,
    "file_stat": None,
    "dir_mtimes": (),
    "watched_files": (),
    "rl": None,
}


def _clean_pct(value: object) -> int | float | None:
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        return None
    val = float(value)
    if not math.isfinite(val):
        return None
    if val < 0:
        val = 0.0
    elif val > 100:
        val = 100.0
    return int(val) if val.is_integer() else round(val, 1)


def _epoch_to_seconds(value: object) -> float | None:
    if isinstance(value, bool):
        return None
    if isinstance(value, (int, float)):
        val = float(value)
        if not math.isfinite(val) or val <= 0:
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


def _minutes_until(reset_val: object, now: float) -> tuple[int | None, bool]:
    """Return (remaining_minutes >= 0, expired)."""
    epoch_s = _epoch_to_seconds(reset_val)
    if epoch_s is None:
        return None, False
    diff = epoch_s - now
    if diff <= 0:
        return 0, True
    return max(0, int(round(diff / 60.0))), False


def _extract_codex_rate_limits(record: dict) -> dict | None:
    if not isinstance(record, dict):
        return None
    rec_type = record.get("type")
    payload = record.get("payload")
    if rec_type == "event_msg" and isinstance(payload, dict):
        if payload.get("type") == "token_count" and isinstance(payload.get("rate_limits"), dict):
            return payload["rate_limits"]
        return None
    if rec_type == "token_count" and isinstance(record.get("rate_limits"), dict):
        return record["rate_limits"]
    if isinstance(record.get("rate_limits"), dict):
        return record["rate_limits"]
    return None


def _has_primary_and_secondary(rl: dict) -> bool:
    primary = rl.get("primary")
    secondary = rl.get("secondary")
    return (
        isinstance(primary, dict)
        and isinstance(secondary, dict)
        and "used_percent" in primary
        and "resets_at" in primary
        and "used_percent" in secondary
        and "resets_at" in secondary
    )


def default_codex_sessions_dir() -> Path:
    codex_home = os.environ.get("CODEX_HOME")
    if codex_home:
        return Path(codex_home) / "sessions"
    user_profile = os.environ.get("USERPROFILE")
    base = Path(user_profile) if user_profile else Path.home()
    return base / ".codex" / "sessions"


def default_claude_credentials_path() -> Path:
    user_profile = os.environ.get("USERPROFILE")
    base = Path(user_profile) if user_profile else Path.home()
    return base / ".claude" / ".credentials.json"


def _format_codex_quota(rl: dict, now_ts: float) -> dict[str, object]:
    primary = rl["primary"]
    secondary = rl["secondary"]

    sess_pct = _clean_pct(primary.get("used_percent"))
    week_pct = _clean_pct(secondary.get("used_percent"))
    sess_min, sess_expired = _minutes_until(primary.get("resets_at"), now_ts)
    week_min, week_expired = _minutes_until(secondary.get("resets_at"), now_ts)

    stale = (
        sess_pct is None
        or week_pct is None
        or sess_min is None
        or week_min is None
        or sess_expired
        or week_expired
    )
    return {
        "codexSessionPct": sess_pct,
        "codexSessionResetMin": sess_min,
        "codexWeekPct": week_pct,
        "codexWeekResetMin": week_min,
        "codexStale": stale,
    }


def _scan_numeric_subdirs(parent: Path, width: int) -> list[Path]:
    dirs: list[tuple[str, Path]] = []
    try:
        with os.scandir(parent) as it:
            for entry in it:
                name = entry.name
                if len(name) != width or not name.isdigit():
                    continue
                try:
                    if entry.is_dir():
                        dirs.append((name, Path(entry.path)))
                except OSError:
                    continue
    except OSError:
        return []
    dirs.sort(key=lambda item: item[0], reverse=True)
    return [path for _, path in dirs]


def _iter_dated_day_dirs(root: Path):
    for year_dir in _scan_numeric_subdirs(root, 4):
        for month_dir in _scan_numeric_subdirs(year_dir, 2):
            yield from _scan_numeric_subdirs(month_dir, 2)


def _list_jsonl_in_dir(day_dir: Path) -> list[tuple[int, int, Path]]:
    items: list[tuple[int, int, Path]] = []
    try:
        with os.scandir(day_dir) as it:
            for entry in it:
                if not entry.name.endswith(".jsonl"):
                    continue
                try:
                    if not entry.is_file():
                        continue
                    st = entry.stat()
                except OSError:
                    continue
                items.append((st.st_mtime_ns, st.st_size, Path(entry.path)))
    except OSError:
        return []
    items.sort(key=lambda item: item[0], reverse=True)
    return items


def _iter_codex_jsonl_candidates(root: Path, scan_meta: dict[str, object] | None = None):
    """Yield (st_mtime_ns, st_size, path) in descending recency order."""
    day_iter = _iter_dated_day_dirs(root)
    first_day = next(day_iter, None)
    if first_day is not None:
        second_day = next(day_iter, None)
        recent_files = _list_jsonl_in_dir(first_day)
        recent_dirs = [first_day]
        if second_day is not None:
            recent_dirs.append(second_day)
            recent_files.extend(_list_jsonl_in_dir(second_day))
            recent_files.sort(key=lambda item: item[0], reverse=True)
        if scan_meta is not None:
            scan_meta["recent_dirs"] = recent_dirs
            scan_meta["recent_files"] = recent_files
        for mtime_ns, size, path in recent_files:
            yield mtime_ns, size, path
        for older_day in day_iter:
            for mtime_ns, size, path in _list_jsonl_in_dir(older_day):
                yield mtime_ns, size, path
        return

    fallback_files: list[tuple[int, int, Path]] = []
    try:
        for path in root.rglob("*.jsonl"):
            try:
                st = path.stat()
            except OSError:
                continue
            fallback_files.append((st.st_mtime_ns, st.st_size, path))
    except OSError:
        return
    fallback_files.sort(key=lambda item: item[0], reverse=True)
    if scan_meta is not None:
        scan_meta["recent_dirs"] = []
        scan_meta["recent_files"] = fallback_files
    for mtime_ns, size, path in fallback_files:
        yield mtime_ns, size, path


def _iter_lines_reversed(path: Path, chunk_size: int = CODEX_READ_CHUNK_BYTES):
    """Yield complete raw lines from end of file using backward chunked reads."""
    with path.open("rb") as fh:
        fh.seek(0, os.SEEK_END)
        pos = fh.tell()
        carry = b""
        while pos > 0:
            read_size = chunk_size if pos >= chunk_size else pos
            pos -= read_size
            fh.seek(pos)
            chunk = fh.read(read_size)
            buf = chunk + carry
            parts = buf.split(b"\n")
            carry = parts[0]
            for idx in range(len(parts) - 1, 0, -1):
                raw_line = parts[idx]
                if raw_line.endswith(b"\r"):
                    raw_line = raw_line[:-1]
                if raw_line:
                    yield raw_line
        if carry:
            raw_line = carry[:-1] if carry.endswith(b"\r") else carry
            if raw_line:
                yield raw_line


def _collect_watched_dirs(
    root: Path,
    matched_path: Path,
    recent_dirs: list[Path],
) -> tuple[tuple[Path, int], ...]:
    seen: set[Path] = set()
    dirs_to_watch: list[Path] = []

    def _add_ancestors(start: Path) -> None:
        cur = start
        while True:
            if cur not in seen:
                seen.add(cur)
                dirs_to_watch.append(cur)
            if cur == root or cur.parent == cur:
                break
            cur = cur.parent

    _add_ancestors(matched_path.parent)
    for dpath in recent_dirs:
        _add_ancestors(dpath)

    result: list[tuple[Path, int]] = []
    for dpath in dirs_to_watch:
        try:
            result.append((dpath, os.stat(dpath).st_mtime_ns))
        except OSError:
            return ()
    return tuple(result)


def _get_cached_codex_rl(root_key: str) -> dict | None:
    with _codex_cache_lock:
        if _codex_cache.get("sessions_dir") != root_key:
            return None
        cached_rl = _codex_cache.get("rl")
        cached_path = _codex_cache.get("path")
        cached_file_stat = _codex_cache.get("file_stat")
        cached_parent_mtime_ns = _codex_cache.get("parent_mtime_ns")
        dir_mtimes = _codex_cache.get("dir_mtimes")
        watched_files = _codex_cache.get("watched_files")

    if (
        not isinstance(cached_rl, dict)
        or not isinstance(cached_path, Path)
        or not isinstance(cached_file_stat, tuple)
        or not isinstance(cached_parent_mtime_ns, int)
        or not isinstance(dir_mtimes, tuple)
        or not dir_mtimes
        or not isinstance(watched_files, tuple)
        or not watched_files
    ):
        return None

    try:
        if os.stat(cached_path.parent).st_mtime_ns != cached_parent_mtime_ns:
            return None
        for dpath, expected_mtime_ns in dir_mtimes:
            if os.stat(dpath).st_mtime_ns != expected_mtime_ns:
                return None
        for fpath, expected_mtime_ns, expected_size in watched_files:
            st = os.stat(fpath)
            if (st.st_mtime_ns, st.st_size) != (expected_mtime_ns, expected_size):
                return None
    except OSError:
        return None

    return cached_rl


def read_codex_quota(
    sessions_dir: Path | None = None,
    now: float | None = None,
) -> dict[str, object]:
    """Read latest Codex primary (5h) and secondary (7d) rate limits from rollout JSONL files."""
    now_ts = time.time() if now is None else float(now)
    root = default_codex_sessions_dir() if sessions_dir is None else Path(sessions_dir)
    empty = {
        "codexSessionPct": None,
        "codexSessionResetMin": None,
        "codexWeekPct": None,
        "codexWeekResetMin": None,
        "codexStale": True,
    }
    if not root.exists():
        return empty

    root_key = os.path.normpath(os.fspath(root))
    cached_rl = _get_cached_codex_rl(root_key)
    if cached_rl is not None:
        return _format_codex_quota(cached_rl, now_ts)

    selected_rl: dict | None = None
    selected_meta: tuple[Path, int, int] | None = None
    fallback_rl: dict | None = None
    fallback_meta: tuple[Path, int, int] | None = None
    checked_files: list[tuple[Path, int, int]] = []
    scan_meta: dict[str, object] = {}

    for mtime_ns, size, path in _iter_codex_jsonl_candidates(root, scan_meta):
        if len(checked_files) <= _CODEX_MAX_WATCHED_FILES:
            checked_files.append((path, mtime_ns, size))
        try:
            for raw_line in _iter_lines_reversed(path):
                if b"rate_limits" not in raw_line:
                    continue
                try:
                    obj = json.loads(raw_line.decode("utf-8", errors="ignore"))
                except json.JSONDecodeError:
                    continue
                rl = _extract_codex_rate_limits(obj)
                if not rl or not _has_primary_and_secondary(rl):
                    continue
                limit_id = rl.get("limit_id")
                if limit_id in (None, "codex"):
                    selected_rl = rl
                    selected_meta = (path, mtime_ns, size)
                    break
                if fallback_rl is None:
                    fallback_rl = rl
                    fallback_meta = (path, mtime_ns, size)
        except OSError:
            continue
        if selected_rl is not None:
            break

    rl = selected_rl if selected_rl is not None else fallback_rl
    meta = selected_meta if selected_rl is not None else fallback_meta
    if rl is None:
        return empty

    if meta is not None:
        matched_path, matched_mtime_ns, matched_size = meta
        recent_dirs = scan_meta.get("recent_dirs")
        recent_files = scan_meta.get("recent_files")
        recent_dir_list = recent_dirs if isinstance(recent_dirs, list) else []
        watched_by_path: dict[Path, tuple[Path, int, int]] = {
            fpath: (fpath, fmtime, fsize) for fpath, fmtime, fsize in checked_files
        }
        if isinstance(recent_files, list):
            for fmtime, fsize, fpath in recent_files:
                if fpath not in watched_by_path:
                    watched_by_path[fpath] = (fpath, fmtime, fsize)
        if len(watched_by_path) <= _CODEX_MAX_WATCHED_FILES:
            dir_mtimes = _collect_watched_dirs(root, matched_path, recent_dir_list)
            if dir_mtimes:
                try:
                    parent_mtime_ns = os.stat(matched_path.parent).st_mtime_ns
                except OSError:
                    parent_mtime_ns = None
                if parent_mtime_ns is not None:
                    with _codex_cache_lock:
                        _codex_cache["sessions_dir"] = root_key
                        _codex_cache["path"] = matched_path
                        _codex_cache["parent_mtime_ns"] = parent_mtime_ns
                        _codex_cache["file_stat"] = (matched_mtime_ns, matched_size)
                        _codex_cache["dir_mtimes"] = dir_mtimes
                        _codex_cache["watched_files"] = tuple(watched_by_path.values())
                        _codex_cache["rl"] = rl

    return _format_codex_quota(rl, now_ts)


def _empty_claude_quota() -> dict[str, object]:
    return {
        "claudeSessionPct": None,
        "claudeSessionResetMin": None,
        "claudeWeekPct": None,
        "claudeWeekResetMin": None,
        "claudeStale": True,
    }


def _extract_claude_access_token(cred_path: Path) -> str | None:
    if not cred_path.exists():
        return None
    try:
        data = json.loads(cred_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return None
    if not isinstance(data, dict):
        return None
    oauth = data.get("claudeAiOauth")
    if not isinstance(oauth, dict):
        return None
    token = oauth.get("accessToken")
    if isinstance(token, str) and token.strip():
        return token.strip()
    return None


def _parse_claude_usage(payload: dict, now_ts: float) -> dict[str, object]:
    if not isinstance(payload, dict):
        return _empty_claude_quota()

    five_hour = payload.get("five_hour")
    seven_day = payload.get("seven_day")
    if not isinstance(five_hour, dict) and not isinstance(seven_day, dict):
        return _empty_claude_quota()

    sess_pct = _clean_pct(five_hour.get("utilization")) if isinstance(five_hour, dict) else None
    week_pct = _clean_pct(seven_day.get("utilization")) if isinstance(seven_day, dict) else None

    sess_min: int | None = None
    sess_expired = False
    if isinstance(five_hour, dict) and five_hour.get("resets_at") is not None:
        sess_min, sess_expired = _minutes_until(five_hour.get("resets_at"), now_ts)

    week_min: int | None = None
    week_expired = False
    if isinstance(seven_day, dict) and seven_day.get("resets_at") is not None:
        week_min, week_expired = _minutes_until(seven_day.get("resets_at"), now_ts)

    stale = (sess_pct is None and week_pct is None) or sess_expired or week_expired
    return {
        "claudeSessionPct": sess_pct,
        "claudeSessionResetMin": sess_min,
        "claudeWeekPct": week_pct,
        "claudeWeekResetMin": week_min,
        "claudeStale": stale,
    }


def _fetch_claude_quota(
    credentials_path: Path | None,
    now_ts: float,
) -> tuple[dict[str, object], float]:
    """Perform a single synchronous Claude OAuth usage fetch."""
    cred_path = default_claude_credentials_path() if credentials_path is None else Path(credentials_path)
    token = _extract_claude_access_token(cred_path)
    if not token:
        return _empty_claude_quota(), float(CLAUDE_CACHE_TTL_SEC)

    req = urllib.request.Request(
        ANTHROPIC_USAGE_URL,
        method="GET",
        headers={
            "Authorization": f"Bearer {token}",
            "anthropic-beta": ANTHROPIC_BETA_HEADER,
            "Accept": "application/json",
            "User-Agent": "tokenserver/1.0",
        },
    )
    # Clear token reference as soon as request is built.
    del token
    try:
        with urllib.request.urlopen(req, timeout=CLAUDE_HTTP_TIMEOUT_SEC) as resp:
            raw = resp.read().decode("utf-8", errors="replace")
        parsed = json.loads(raw)
        result = _parse_claude_usage(parsed, now_ts)
        ttl = float(CLAUDE_ERROR_CACHE_TTL_SEC if result.get("claudeStale") else CLAUDE_CACHE_TTL_SEC)
    except (urllib.error.URLError, urllib.error.HTTPError, TimeoutError, OSError, json.JSONDecodeError):
        result = _empty_claude_quota()
        ttl = float(CLAUDE_ERROR_CACHE_TTL_SEC)
    return result, ttl


def _complete_claude_refresh(
    done_event: threading.Event,
    result: dict[str, object] | None,
    ttl: float | None,
    ts: float,
) -> None:
    global _claude_refresh_in_flight, _claude_refresh_done_event
    with _claude_cache_lock:
        if result is not None and ttl is not None:
            _claude_cache["ts"] = ts
            _claude_cache["ttl"] = ttl
            _claude_cache["data"] = dict(result)
        _claude_refresh_in_flight = False
        if _claude_refresh_done_event is done_event:
            _claude_refresh_done_event = None
        done_event.set()


def read_claude_quota(
    credentials_path: Path | None = None,
    now: float | None = None,
    use_cache: bool = True,
    allow_blocking: bool = True,
) -> dict[str, object]:
    """Fetch Claude OAuth usage keeping credentials strictly in memory (240s single-flight cache)."""
    global _claude_refresh_in_flight, _claude_refresh_done_event
    now_ts = time.time() if now is None else float(now)
    wait_event: threading.Event | None = None
    done_event: threading.Event | None = None
    start_bg = False

    with _claude_cache_lock:
        cached_data = _claude_cache.get("data")
        cached_ts = float(_claude_cache.get("ts") or 0.0)
        cached_ttl = float(_claude_cache.get("ttl") or 0.0)
        if use_cache and isinstance(cached_data, dict) and (now_ts - cached_ts) < cached_ttl:
            return dict(cached_data)

        if use_cache and not allow_blocking:
            if isinstance(cached_data, dict):
                snapshot = dict(cached_data)
                snapshot["claudeStale"] = True
            else:
                snapshot = _empty_claude_quota()
            if not _claude_refresh_in_flight:
                _claude_refresh_in_flight = True
                done_event = threading.Event()
                _claude_refresh_done_event = done_event
                start_bg = True
        else:
            snapshot = None
            if _claude_refresh_in_flight and _claude_refresh_done_event is not None:
                wait_event = _claude_refresh_done_event
            else:
                _claude_refresh_in_flight = True
                done_event = threading.Event()
                _claude_refresh_done_event = done_event

    if use_cache and not allow_blocking:
        if start_bg and done_event is not None:
            def _bg_worker(ev: threading.Event) -> None:
                result_res: dict[str, object] | None = None
                ttl_res: float | None = None
                try:
                    result_res, ttl_res = _fetch_claude_quota(credentials_path, now_ts)
                except Exception:
                    pass
                finally:
                    ts_val = time.time() if now is None else now_ts
                    _complete_claude_refresh(ev, result_res, ttl_res, ts_val)

            try:
                thread = threading.Thread(
                    target=_bg_worker,
                    args=(done_event,),
                    name="claude-quota-refresh",
                    daemon=True,
                )
                thread.start()
            except Exception:
                _complete_claude_refresh(done_event, None, None, now_ts)
        assert snapshot is not None
        return snapshot

    if wait_event is not None:
        wait_event.wait()
        with _claude_cache_lock:
            cached_data = _claude_cache.get("data")
            return dict(cached_data) if isinstance(cached_data, dict) else _empty_claude_quota()

    assert done_event is not None
    result_res: dict[str, object] | None = None
    ttl_res: float | None = None
    try:
        result_res, ttl_res = _fetch_claude_quota(credentials_path, now_ts)
    finally:
        ts_val = time.time() if now is None else now_ts
        _complete_claude_refresh(done_event, result_res, ttl_res, ts_val)

    return dict(result_res) if isinstance(result_res, dict) else _empty_claude_quota()


def read_tokens(
    sessions_dir: Path | None = None,
    credentials_path: Path | None = None,
    now: float | None = None,
    use_claude_cache: bool = True,
    use_openusage: bool = True,
    allow_blocking: bool = False,
) -> dict[str, object]:
    """Return VibePulse-compatible token usage snapshot (with local OpenUsage integration)."""
    now_ts = time.time() if now is None else float(now)
    effective_blocking = True if not use_claude_cache else allow_blocking
    ou = (
        read_openusage_quotas(
            now=now_ts,
            use_cache=use_claude_cache,
            allow_blocking=effective_blocking,
        )
        if use_openusage
        else {}
    )
    ou_has_fresh_claude = bool(
        ou
        and (ou.get("claudeSessionPct") is not None or ou.get("claudeWeekPct") is not None)
        and not ou.get("claudeStale")
    )
    if ou_has_fresh_claude:
        claude = _empty_claude_quota()
    else:
        claude = read_claude_quota(
            credentials_path=credentials_path,
            now=now_ts,
            use_cache=use_claude_cache,
            allow_blocking=effective_blocking,
        )

    ou_has_fresh_codex = (
        bool(ou)
        and (ou.get("codexSessionPct") is not None or ou.get("codexWeekPct") is not None)
        and not ou.get("codexStale")
        and all(k in ou for k in _CODEX_QUOTA_KEYS)
    )
    if ou_has_fresh_codex:
        codex = {k: ou[k] for k in _CODEX_QUOTA_KEYS}
    else:
        codex = read_codex_quota(sessions_dir=sessions_dir, now=now_ts)

    merged: dict[str, object] = {
        "claudeSessionPct": claude["claudeSessionPct"],
        "claudeSessionResetMin": claude["claudeSessionResetMin"],
        "claudeWeekPct": claude["claudeWeekPct"],
        "claudeWeekResetMin": claude["claudeWeekResetMin"],
        "codexSessionPct": codex["codexSessionPct"],
        "codexSessionResetMin": codex["codexSessionResetMin"],
        "codexWeekPct": codex["codexWeekPct"],
        "codexWeekResetMin": codex["codexWeekResetMin"],
        "antigravitySessionPct": None,
        "antigravitySessionResetMin": None,
        "antigravityWeekPct": None,
        "antigravityWeekResetMin": None,
        "claudeStale": bool(claude["claudeStale"]),
        "codexStale": bool(codex["codexStale"]),
        "antigravityStale": True,
        "updatedAt": int(now_ts),
    }

    # OpenUsage local tem prioridade quando conectado e com leitura valida (incluindo Antigravity)
    if ou:
        if ou.get("antigravitySessionPct") is not None or ou.get("antigravityWeekPct") is not None:
            for k in (
                "antigravitySessionPct",
                "antigravitySessionResetMin",
                "antigravityWeekPct",
                "antigravityWeekResetMin",
                "antigravityStale",
            ):
                if k in ou:
                    merged[k] = ou[k]
        if (ou.get("claudeSessionPct") is not None or ou.get("claudeWeekPct") is not None) and (
            not ou.get("claudeStale") or merged["claudeStale"]
        ):
            for k in ("claudeSessionPct", "claudeSessionResetMin", "claudeWeekPct", "claudeWeekResetMin", "claudeStale"):
                if k in ou:
                    merged[k] = ou[k]
        if (ou.get("codexSessionPct") is not None or ou.get("codexWeekPct") is not None) and (
            not ou.get("codexStale") or merged["codexStale"]
        ):
            for k in ("codexSessionPct", "codexSessionResetMin", "codexWeekPct", "codexWeekResetMin", "codexStale"):
                if k in ou:
                    merged[k] = ou[k]

    return merged


def build_usage_payload(tokens: dict) -> dict[str, object]:
    """Keep ONLY allowed numeric, boolean, or None fields (rejecting any string/token)."""
    if not isinstance(tokens, dict):
        return {}
    clean: dict[str, object] = {}
    for key in ALLOWED_USAGE_KEYS:
        if key not in tokens:
            continue
        val = tokens[key]
        if val is None or isinstance(val, bool | int) or (isinstance(val, float) and math.isfinite(val)):
            clean[key] = val
    return clean


def _truncate_utf8(text: str, max_bytes: int) -> str:
    raw = text.encode("utf-8")
    if len(raw) <= max_bytes:
        return text
    return raw[:max_bytes].decode("utf-8", errors="ignore")


def sanitize_project(raw: object) -> str:
    """Return only the leaf directory name of cwd/project (never a full path)."""
    if not isinstance(raw, str):
        return ""
    cleaned = raw.strip().rstrip("/\\")
    if not cleaned:
        return ""
    # Normalize slashes so both Windows and POSIX paths yield only the final segment.
    normalized = cleaned.replace("\\", "/")
    name = Path(normalized).name.replace(":", "")
    if name in ("", ".", ".."):
        return ""
    return _truncate_utf8(name, 64)


def is_dangerous_command(command: str) -> bool:
    if not command:
        return False
    lowered = command.lower()
    return any(pattern in lowered for pattern in DANGEROUS_PATTERNS)


def has_shell_metacharacters(command: str) -> bool:
    if not command:
        return False
    return any(token in command for token in SHELL_META_TOKENS)


def compute_view_sha256(view_fields: dict[str, object]) -> str:
    canonical = json.dumps(
        view_fields,
        sort_keys=True,
        separators=(",", ":"),
        ensure_ascii=False,
    ).encode("utf-8")
    return hashlib.sha256(canonical).hexdigest()


def compute_hmac_hex(key: str, message: str) -> str:
    return hmac.new(
        key.encode("utf-8"),
        message.encode("utf-8"),
        hashlib.sha256,
    ).hexdigest()


def _extract_pairing_key_from_file(path: Path) -> str:
    if not path.is_file():
        return ""
    try:
        raw = path.read_text(encoding="utf-8").strip()
    except OSError:
        return ""
    if not raw:
        return ""
    try:
        parsed = json.loads(raw)
    except json.JSONDecodeError:
        return raw.splitlines()[0].strip()
    if isinstance(parsed, dict):
        for field in ("k", "pairing_key", "key"):
            val = parsed.get(field)
            if isinstance(val, str) and val.strip():
                return val.strip()
    return ""


def _default_pairing_key_candidates(
    local_state_path: Path | None = None,
    app_data_path: Path | None = None,
) -> list[tuple[str, Path]]:
    candidates: list[tuple[str, Path]] = []
    if app_data_path is not None:
        candidates.append(("app_data", Path(app_data_path)))
    else:
        local_app_data = os.environ.get("LOCALAPPDATA", "").strip()
        if local_app_data:
            candidates.append(("app_data", Path(local_app_data) / "ProgramacaoPlaca" / "pairing.json"))
    candidates.append(
        (
            "local_state",
            Path(local_state_path)
            if local_state_path is not None
            else Path(__file__).resolve().parent / "pairing.state.json",
        )
    )
    return candidates


def _default_pairing_key_paths() -> list[Path]:
    return [path for _, path in _default_pairing_key_candidates()]


def _pairing_file_candidates(
    key_file: Path | None = None,
    local_state_path: Path | None = None,
    app_data_path: Path | None = None,
) -> list[tuple[str, Path]]:
    files: list[tuple[str, Path]] = []
    if key_file is not None:
        files.append(("cli_file", Path(key_file)))
    env_file = os.environ.get(PAIRING_KEY_FILE_ENV, "").strip()
    if env_file:
        files.append(("env_file", Path(env_file)))
    files.extend(
        _default_pairing_key_candidates(
            local_state_path=local_state_path,
            app_data_path=app_data_path,
        )
    )
    return files


def _collect_shadowed_sources(
    remaining_candidates: list[tuple[str, Path]],
) -> list[str]:
    shadowed: list[str] = []
    for source, candidate in remaining_candidates:
        if _extract_pairing_key_from_file(candidate):
            shadowed.append(source)
    return shadowed


def _resolve_pairing_key_details(
    key_file: Path | None = None,
    local_state_path: Path | None = None,
    app_data_path: Path | None = None,
) -> tuple[str, str, list[str]]:
    """Resolve board pairing key, active source label, and shadowed lower-precedence sources."""
    file_candidates = _pairing_file_candidates(
        key_file=key_file,
        local_state_path=local_state_path,
        app_data_path=app_data_path,
    )
    env_key = os.environ.get(PAIRING_KEY_ENV, "").strip()
    if env_key:
        return env_key, "env", _collect_shadowed_sources(file_candidates)
    if key_file is not None:
        key = _extract_pairing_key_from_file(Path(key_file))
        if not key:
            return "", "none", []
        return key, "cli_file", _collect_shadowed_sources(file_candidates[1:])
    env_file = os.environ.get(PAIRING_KEY_FILE_ENV, "").strip()
    if env_file:
        key = _extract_pairing_key_from_file(Path(env_file))
        if not key:
            return "", "none", []
        return key, "env_file", _collect_shadowed_sources(file_candidates[1:])
    for idx, (source, candidate) in enumerate(file_candidates):
        key = _extract_pairing_key_from_file(candidate)
        if key:
            return key, source, _collect_shadowed_sources(file_candidates[idx + 1 :])
    return "", "none", []


def _resolve_pairing_key_with_source(
    key_file: Path | None = None,
    local_state_path: Path | None = None,
    app_data_path: Path | None = None,
) -> tuple[str, str]:
    """Resolve board pairing key and non-secret source label without logging secrets."""
    key, source, _ = _resolve_pairing_key_details(
        key_file=key_file,
        local_state_path=local_state_path,
        app_data_path=app_data_path,
    )
    return key, source


def load_pairing_key(key_file: Path | None = None) -> str:
    """Load board room pairing key from env var or local config file without logging secrets."""
    key, _ = _resolve_pairing_key_with_source(key_file=key_file)
    return key


class PairingKeyStore:
    """Thread-safe pairing key store with mtime-based reload and non-secret status reporting."""

    def __init__(
        self,
        static_key: str | None = None,
        key_file: Path | None = None,
        local_state_path: Path | None = None,
        app_data_path: Path | None = None,
    ) -> None:
        self._lock = threading.Lock()
        self._static_override = static_key is not None
        self._key = (static_key or "").strip() if self._static_override else ""
        self._source = ("static" if self._key else "none") if self._static_override else "none"
        self._shadowed_sources: list[str] = []
        self._key_file = Path(key_file) if key_file is not None else None
        self._local_state_path = Path(local_state_path) if local_state_path is not None else None
        self._app_data_path = Path(app_data_path) if app_data_path is not None else None
        self._signature: tuple[object, ...] | None = None
        if not self._static_override:
            self._refresh_locked()

    def _candidate_signature(self) -> tuple[object, ...]:
        env_key = os.environ.get(PAIRING_KEY_ENV, "").strip()
        env_part: object = (
            ("env", len(env_key), hashlib.sha256(env_key.encode("utf-8")).digest())
            if env_key
            else ("env", 0, b"")
        )
        files = _pairing_file_candidates(
            key_file=self._key_file,
            local_state_path=self._local_state_path,
            app_data_path=self._app_data_path,
        )
        parts: list[object] = [env_part]
        for source, path in files:
            try:
                st = path.stat()
                parts.append((source, str(path), True, st.st_mtime_ns, st.st_size))
            except OSError:
                parts.append((source, str(path), False, 0, 0))
        return tuple(parts)

    def _refresh_locked(self) -> None:
        if self._static_override:
            return
        sig = self._candidate_signature()
        if sig == self._signature:
            return
        self._key, self._source, self._shadowed_sources = _resolve_pairing_key_details(
            key_file=self._key_file,
            local_state_path=self._local_state_path,
            app_data_path=self._app_data_path,
        )
        self._signature = sig

    def get_key(self) -> str:
        with self._lock:
            self._refresh_locked()
            return self._key

    @staticmethod
    def _format_key_hint(key: str) -> str | None:
        if len(key) < 8:
            return None
        return f"{key[:4]}...{key[-4:]}"

    def get_status(self) -> dict[str, object]:
        with self._lock:
            self._refresh_locked()
            configured = bool(self._key)
            return {
                "configured": configured,
                "source": self._source if configured else "none",
                "shadowed_sources": list(self._shadowed_sources) if configured else [],
                "key_hint": self._format_key_hint(self._key) if configured else None,
            }


class AgentState:
    """Thread-safe state for single-use v2 permission approvals."""

    def __init__(self, approval_ttl_sec: float = APPROVAL_TTL_SEC) -> None:
        self._lock = threading.Lock()
        self._approval_ttl_sec = float(approval_ttl_sec)
        self._agent = ""
        self._project = ""
        self._pending_v2: dict[str, object] | None = None
        self._pending_mono: float = 0.0
        self._decisions: dict[str, tuple[str, float]] = {}

    def _prune_locked(self, now_mono: float) -> None:
        if self._pending_v2 is not None and (now_mono - self._pending_mono) >= self._approval_ttl_sec:
            req_id = str(self._pending_v2["request_id"])
            self._decisions[req_id] = ("expired", now_mono)
            self._pending_v2 = None
        cutoff = now_mono - 600.0
        stale_ids = [k for k, (_, ts) in self._decisions.items() if ts < cutoff]
        for k in stale_ids:
            del self._decisions[k]

    def get_pending_v2(self) -> dict[str, object] | None:
        now_mono = time.monotonic()
        with self._lock:
            self._prune_locked(now_mono)
            if self._pending_v2 is None:
                return None
            return dict(self._pending_v2)

    def handle_event(self, body: dict) -> tuple[int, dict[str, object]]:
        if not isinstance(body, dict):
            return 400, {"ok": False, "error": "invalid json"}
        event = str(body.get("event") or "").strip().lower()
        agent = str(body.get("agent") or "").strip()
        project = sanitize_project(body.get("cwd") or body.get("project") or "")
        now_mono = time.monotonic()
        now_epoch = int(time.time())

        with self._lock:
            self._prune_locked(now_mono)
            if agent:
                self._agent = agent
            if project:
                self._project = project

            if event in ("stop", "notify", "clear"):
                return 200, {"ok": True}

            if event == "permission":
                tool = str(body.get("tool") or "").strip()
                command = str(body.get("command") or "")
                req_id = str(body.get("id") or "").strip() or uuid.uuid4().hex

                if self._pending_v2 is not None:
                    prev_id = str(self._pending_v2["request_id"])
                    if prev_id != req_id:
                        self._decisions[prev_id] = ("expired", now_mono)

                raw_provider = str(body.get("provider") or agent or self._agent or "claude").strip().lower()
                provider = "codex" if "codex" in raw_provider else "claude"
                raw_kind = str(body.get("kind") or "permission").strip().lower()
                kind = "question" if raw_kind == "question" else "permission"

                dangerous = is_dangerous_command(command) or is_dangerous_command(tool)
                shell_meta = has_shell_metacharacters(command)

                explicit_can_approve = (
                    body.get("can_approve") if isinstance(body.get("can_approve"), bool) else None
                )
                if kind == "question":
                    can_approve = bool(explicit_can_approve) if explicit_can_approve is not None else False
                elif provider == "codex":
                    safe_codex = not dangerous and not shell_meta
                    can_approve = safe_codex and (explicit_can_approve is not False)
                else:
                    can_approve = explicit_can_approve is not False

                raw_hold = body.get("hold_ms")
                if isinstance(raw_hold, int) and not isinstance(raw_hold, bool) and 0 <= raw_hold <= 10000:
                    hold_ms = raw_hold
                else:
                    hold_ms = DANGER_HOLD_MS if dangerous else 0

                proj_label = _truncate_utf8(project or self._project, 64)
                raw_title = str(body.get("title") or "").strip() or (
                    f"Permissao: {tool}" if tool else "Decisao pendente"
                )
                title = _truncate_utf8(raw_title, 96)
                subtitle = _truncate_utf8(str(body.get("subtitle") or "").strip(), 64)
                raw_prompt = str(body.get("prompt") if body.get("prompt") is not None else command).strip()
                prompt = _truncate_utf8(raw_prompt, 256)
                tool_label = _truncate_utf8(tool, 40)
                raw_opts = body.get("options_total")
                options_total = (
                    raw_opts
                    if isinstance(raw_opts, int) and not isinstance(raw_opts, bool) and 0 <= raw_opts <= 999
                    else 0
                )
                expires_at = int(now_epoch + max(1, int(math.ceil(self._approval_ttl_sec))))

                view_fields: dict[str, object] = {
                    "request_id": req_id,
                    "provider": provider,
                    "kind": kind,
                    "project": proj_label,
                    "title": title,
                    "subtitle": subtitle,
                    "prompt": prompt,
                    "tool": tool_label,
                    "options_total": options_total,
                    "expires_at": expires_at,
                    "can_approve": can_approve,
                    "hold_ms": hold_ms,
                }
                view_sha256 = compute_view_sha256(view_fields)
                pending_v2 = dict(view_fields)
                pending_v2["view_sha256"] = view_sha256

                self._pending_v2 = pending_v2
                self._pending_mono = now_mono
                self._decisions[req_id] = ("pending", now_mono)
                return 200, {
                    "ok": True,
                    "id": req_id,
                    "pending": dict(pending_v2),
                }

            return 400, {"ok": False, "error": "unknown event"}

    def resolve_interaction(
        self,
        request_id: str,
        provider: str,
        view_sha256: str,
        verdict: str,
    ) -> tuple[int, dict[str, object]]:
        verdict_map = {
            "approve": "allow",
            "deny": "deny",
            "terminal": "terminal",
        }
        mapped = verdict_map.get(verdict)
        if mapped is None:
            return 400, {"ok": False, "error": "invalid verdict"}

        now_mono = time.monotonic()
        with self._lock:
            self._prune_locked(now_mono)
            if self._pending_v2 is None or self._pending_v2.get("request_id") != request_id:
                return 409, {"ok": False, "error": "expired, resolved, or unknown request_id"}
            if self._pending_v2.get("provider") != provider:
                return 403, {"ok": False, "error": "provider mismatch"}
            expected_hash = str(self._pending_v2.get("view_sha256") or "")
            if not hmac.compare_digest(expected_hash, view_sha256):
                return 403, {"ok": False, "error": "view_sha256 mismatch"}
            if verdict == "approve" and not bool(self._pending_v2.get("can_approve")):
                return 403, {"ok": False, "error": "approval not allowed for this request"}

            self._pending_v2 = None
            self._decisions[request_id] = (mapped, now_mono)
            return 200, {"ok": True, "id": request_id, "verdict": verdict, "decision": mapped}

    def panic_deny(self) -> tuple[int, dict[str, object]]:
        now_mono = time.monotonic()
        with self._lock:
            self._prune_locked(now_mono)
            if self._pending_v2 is not None:
                req_id = str(self._pending_v2["request_id"])
                self._pending_v2 = None
                self._decisions[req_id] = ("deny", now_mono)
                return 200, {"ok": True, "denied": True, "id": req_id}
            return 200, {"ok": True, "denied": False, "id": None}

    def get_decision(self, req_id: str) -> tuple[int, dict[str, object]]:
        clean_id = req_id.strip()
        if not clean_id:
            return 400, {"ok": False, "error": "missing id"}
        now_mono = time.monotonic()
        with self._lock:
            self._prune_locked(now_mono)
            if self._pending_v2 is not None and self._pending_v2.get("request_id") == clean_id:
                status = "pending"
            else:
                entry = self._decisions.get(clean_id)
                status = entry[0] if entry is not None else "expired"
            return 200, {"id": clean_id, "decision": status, "status": status}


def is_loopback_peer(client_address: object) -> bool:
    if not isinstance(client_address, tuple) or not client_address:
        return False
    host = client_address[0]
    if not isinstance(host, str) or not host:
        return False
    try:
        addr = ipaddress.ip_address(host)
    except ValueError:
        return False
    if isinstance(addr, ipaddress.IPv6Address) and addr.ipv4_mapped is not None:
        addr = addr.ipv4_mapped
    return addr == ipaddress.IPv4Address("127.0.0.1") or addr == ipaddress.IPv6Address("::1")


def make_handler(
    agent_state: AgentState,
    sessions_dir: Path | None = None,
    credentials_path: Path | None = None,
    scanner: LocalAgentScanner | None = None,
    pairing_key: str | None = None,
    pairing_key_file: Path | None = None,
    pairing_key_store: PairingKeyStore | None = None,
) -> type[BaseHTTPRequestHandler]:
    active_scanner = scanner or LocalAgentScanner(codex_sessions_dir=sessions_dir)
    key_store = pairing_key_store or PairingKeyStore(static_key=pairing_key, key_file=pairing_key_file)

    class TokenServerHandler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, format: str, *args: object) -> None:  # noqa: A002
            # Never log headers, request bodies, or query parameters.
            return

        def _log_auth_rejection(self, status: int, route: str, reason: str) -> None:
            # Redacted auth audit line: never print keys, HMACs, headers, or request bodies.
            ts = datetime.now(UTC).strftime("%Y-%m-%dT%H:%M:%SZ")
            print(
                f"[{ts}] auth rejected status={status} route={route} reason={reason}",
                file=sys.stderr,
                flush=True,
            )

        def _send_json(self, status: int, payload: dict[str, object]) -> None:
            raw = json.dumps(payload, ensure_ascii=False).encode("utf-8")
            self.send_response(status)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(raw)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(raw)

        def _read_json_body(self) -> dict | None:
            raw_len = self.headers.get("Content-Length")
            if not raw_len:
                return {}
            try:
                length = int(raw_len)
            except ValueError:
                return None
            if length < 0 or length > MAX_BODY_BYTES:
                return None
            if length == 0:
                return {}
            raw = self.rfile.read(length)
            try:
                parsed = json.loads(raw.decode("utf-8"))
            except (UnicodeDecodeError, json.JSONDecodeError):
                return None
            return parsed if isinstance(parsed, dict) else None

        def _require_loopback(self) -> bool:
            if is_loopback_peer(self.client_address):
                return True
            self._send_json(403, {"ok": False, "error": "loopback only"})
            return False

        def do_GET(self) -> None:
            parsed = urllib.parse.urlparse(self.path)
            path = parsed.path

            if path in ("/api/ping", "/v1/ping"):
                self._send_json(
                    200,
                    {
                        "ok": True,
                        "service": "lumen-bridge",
                        "pairing": key_store.get_status(),
                        "openusage": get_openusage_status(),
                    },
                )
                return

            if path == "/api/agent-status":
                snapshot = dict(active_scanner.get_agent_status_v2())
                snapshot["pending"] = agent_state.get_pending_v2()
                self._send_json(200, snapshot)
                return

            if path == "/api/tokens":
                data = read_tokens(
                    sessions_dir=sessions_dir,
                    credentials_path=credentials_path,
                )
                self._send_json(200, data)
                return

            if path == "/api/max-tracker":
                tokens_data = read_tokens(
                    sessions_dir=sessions_dir,
                    credentials_path=credentials_path,
                )
                tracker = active_scanner.get_max_tracker_20w(current_tokens=tokens_data)
                self._send_json(200, tracker)
                return

            if path == "/api/agent-history":
                history = active_scanner.get_agent_history_24h()
                self._send_json(200, history)
                return

            if path == "/api/agents/decision":
                if not self._require_loopback():
                    return
                qs = urllib.parse.parse_qs(parsed.query)
                req_id = (qs.get("id") or [""])[0]
                status, body = agent_state.get_decision(req_id)
                self._send_json(status, body)
                return

            self._send_json(404, {"error": "not found"})

        def _handle_interaction(self, request_id: str, body: dict) -> None:
            active_pairing_key = key_store.get_key()
            if not active_pairing_key:
                self._log_auth_rejection(401, "/api/interaction", "pairing_key_not_configured")
                self._send_json(401, {"ok": False, "error": "pairing key not configured"})
                return

            provided_hmac = body.get("hmac")
            if not isinstance(provided_hmac, str) or not provided_hmac.strip():
                self._log_auth_rejection(401, "/api/interaction", "missing_hmac")
                self._send_json(401, {"ok": False, "error": "missing hmac"})
                return

            provider = body.get("provider")
            view_sha256 = body.get("view_sha256")
            verdict = body.get("verdict")
            ts = body.get("ts")

            if (
                not isinstance(provider, str)
                or provider not in ("claude", "codex")
                or not isinstance(view_sha256, str)
                or not view_sha256
                or not isinstance(verdict, str)
                or verdict not in ("approve", "deny", "terminal")
                or isinstance(ts, bool)
                or not isinstance(ts, int)
            ):
                self._send_json(400, {"ok": False, "error": "invalid interaction payload"})
                return

            msg = f"v2|{provider}|{request_id}|{view_sha256}|{verdict}|{ts}"
            expected_hmac = compute_hmac_hex(active_pairing_key, msg)
            if not hmac.compare_digest(expected_hmac, provided_hmac):
                self._log_auth_rejection(401, "/api/interaction", "invalid_hmac")
                self._send_json(401, {"ok": False, "error": "invalid hmac"})
                return

            if abs(int(time.time()) - ts) > INTERACTION_TS_WINDOW_SEC:
                self._log_auth_rejection(403, "/api/interaction", "timestamp_out_of_window")
                self._send_json(403, {"ok": False, "error": "timestamp out of window"})
                return

            status, resp = agent_state.resolve_interaction(
                request_id=request_id,
                provider=provider,
                view_sha256=view_sha256,
                verdict=verdict,
            )
            if status in (401, 403):
                self._log_auth_rejection(status, "/api/interaction", "interaction_forbidden")
            self._send_json(status, resp)

        def _handle_panic(self, body: dict) -> None:
            active_pairing_key = key_store.get_key()
            if not active_pairing_key:
                self._log_auth_rejection(401, "/api/panic", "pairing_key_not_configured")
                self._send_json(401, {"ok": False, "error": "pairing key not configured"})
                return

            provided_hmac = body.get("hmac")
            if not isinstance(provided_hmac, str) or not provided_hmac.strip():
                self._log_auth_rejection(401, "/api/panic", "missing_hmac")
                self._send_json(401, {"ok": False, "error": "missing hmac"})
                return

            verdict = body.get("verdict")
            ts = body.get("ts")
            if verdict != "deny" or isinstance(ts, bool) or not isinstance(ts, int):
                self._send_json(400, {"ok": False, "error": "invalid panic payload"})
                return

            msg = f"panic|deny|{ts}"
            expected_hmac = compute_hmac_hex(active_pairing_key, msg)
            if not hmac.compare_digest(expected_hmac, provided_hmac):
                self._log_auth_rejection(401, "/api/panic", "invalid_hmac")
                self._send_json(401, {"ok": False, "error": "invalid hmac"})
                return

            if abs(int(time.time()) - ts) > INTERACTION_TS_WINDOW_SEC:
                self._log_auth_rejection(403, "/api/panic", "timestamp_out_of_window")
                self._send_json(403, {"ok": False, "error": "timestamp out of window"})
                return

            status, resp = agent_state.panic_deny()
            if status in (401, 403):
                self._log_auth_rejection(status, "/api/panic", "panic_forbidden")
            self._send_json(status, resp)

        def do_POST(self) -> None:
            parsed = urllib.parse.urlparse(self.path)
            path = parsed.path

            if path == "/api/agents/event":
                if not self._require_loopback():
                    return
                body = self._read_json_body()
                if body is None:
                    self._send_json(400, {"ok": False, "error": "invalid json body"})
                    return
                status, resp = agent_state.handle_event(body)
                self._send_json(status, resp)
                return

            if path == "/api/panic":
                body = self._read_json_body()
                if body is None:
                    self._send_json(400, {"ok": False, "error": "invalid json body"})
                    return
                self._handle_panic(body)
                return

            if path.startswith("/api/interaction/"):
                request_id = path[len("/api/interaction/"):]
                if request_id and "/" not in request_id:
                    body = self._read_json_body()
                    if body is None:
                        self._send_json(400, {"ok": False, "error": "invalid json body"})
                        return
                    self._handle_interaction(request_id, body)
                    return

            self._send_json(404, {"error": "not found"})

    return TokenServerHandler


def _default_relay_secret_path() -> Path:
    return Path(__file__).resolve().parents[2] / "tools" / "relay" / "segredo.json"


def _load_relay_secret(secret_path: Path | None = None) -> tuple[str, str]:
    path = _default_relay_secret_path() if secret_path is None else Path(secret_path)
    if not path.exists():
        return "", ""
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return "", ""
    if not isinstance(data, dict):
        return "", ""
    url = str(data.get("url") or "").strip()
    key = str(data.get("key") or "").strip()
    return url, key


def publish_relay_once(
    relay_url: str = "",
    secret_path: Path | None = None,
    sessions_dir: Path | None = None,
    credentials_path: Path | None = None,
) -> bool:
    """Publish sanitized usage numbers via PUT <URL>/v1/usage without printing any key."""
    sec_url, sec_key = _load_relay_secret(secret_path)
    base_url = (relay_url or sec_url).strip().rstrip("/")
    if not base_url:
        print("relay publish skipped: no URL configured", file=sys.stderr)
        return False

    payload = build_usage_payload(
        read_tokens(
            sessions_dir=sessions_dir,
            credentials_path=credentials_path,
            allow_blocking=True,
        )
    )
    body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
    headers = {
        "Content-Type": "application/json; charset=utf-8",
        "User-Agent": "tokenserver/1.0",
    }
    if sec_key:
        headers["Authorization"] = f"Bearer {sec_key}"
    del sec_key

    req = urllib.request.Request(f"{base_url}/v1/usage", data=body, method="PUT", headers=headers)
    del headers
    try:
        with urllib.request.urlopen(req, timeout=8) as resp:
            print(f"relay publish ok (HTTP {resp.status})")
            return 200 <= resp.status < 300
    except urllib.error.HTTPError as exc:
        print(f"relay publish failed (HTTP {exc.code})", file=sys.stderr)
        return False
    except (urllib.error.URLError, TimeoutError, OSError):
        print("relay publish failed (network error)", file=sys.stderr)
        return False


def run_publish_relay(relay_url: str, once: bool) -> int:
    ok = publish_relay_once(relay_url=relay_url)
    if once:
        return 0 if ok else 1
    while True:
        time.sleep(RELAY_MIN_INTERVAL_SEC)
        publish_relay_once(relay_url=relay_url)


def _http_json(url: str, method: str = "GET", body: dict | None = None) -> tuple[int, dict]:
    data = None if body is None else json.dumps(body).encode("utf-8")
    headers = {"Content-Type": "application/json"} if body is not None else {}
    req = urllib.request.Request(url, data=data, method=method, headers=headers)
    try:
        with urllib.request.urlopen(req, timeout=5) as resp:
            return resp.status, json.loads(resp.read().decode("utf-8"))
    except urllib.error.HTTPError as exc:
        return exc.code, json.loads(exc.read().decode("utf-8"))


def run_self_test() -> int:
    with tempfile.TemporaryDirectory(prefix="tokenserver_test_") as tmp_dir:
        tmp = Path(tmp_dir)

        # 1) Synthetic Codex rollout parser (valid + stale when resets_at passed)
        sess_dir = tmp / "codex_sessions" / "2026" / "11" / "27"
        sess_dir.mkdir(parents=True, exist_ok=True)
        rollout_file = sess_dir / "rollout-synthetic.jsonl"
        now_s = int(time.time())
        valid_event = {
            "timestamp": "2026-11-27T00:00:00Z",
            "type": "event_msg",
            "payload": {
                "type": "token_count",
                "rate_limits": {
                    "limit_id": "codex",
                    "primary": {"used_percent": 35.0, "resets_at": now_s + 1800},
                    "secondary": {"used_percent": 60.0, "resets_at": (now_s + 7200) * 1000},
                },
            },
        }
        rollout_file.write_text(json.dumps(valid_event) + "\n", encoding="utf-8")
        codex_ok = read_codex_quota(sessions_dir=tmp / "codex_sessions", now=float(now_s))
        assert codex_ok["codexSessionPct"] == 35, codex_ok
        assert codex_ok["codexSessionResetMin"] == 30, codex_ok
        assert codex_ok["codexWeekPct"] == 60, codex_ok
        assert codex_ok["codexWeekResetMin"] == 120, codex_ok
        assert codex_ok["codexStale"] is False, codex_ok

        stale_event = {
            "type": "event_msg",
            "payload": {
                "type": "token_count",
                "rate_limits": {
                    "primary": {"used_percent": 50.0, "resets_at": now_s - 60},
                    "secondary": {"used_percent": 70.0, "resets_at": now_s + 3600},
                },
            },
        }
        rollout_file.write_text(json.dumps(stale_event) + "\n", encoding="utf-8")
        codex_stale = read_codex_quota(sessions_dir=tmp / "codex_sessions", now=float(now_s))
        assert codex_stale["codexSessionResetMin"] == 0, codex_stale
        assert codex_stale["codexStale"] is True, codex_stale

        # 1b) 64 KiB chunk boundary lines (split UTF-8 & >64 KiB line)
        boundary_root = tmp / "codex_boundary"
        boundary_dir = boundary_root / "2026" / "11" / "27"
        boundary_dir.mkdir(parents=True, exist_ok=True)
        boundary_file = boundary_dir / "rollout-boundary.jsonl"
        utf8_padding = "é🚀" * 18000  # > 64 KiB multi-byte UTF-8 line crossing chunk boundaries
        boundary_event = {
            "type": "event_msg",
            "payload": {
                "type": "token_count",
                "note": utf8_padding,
                "rate_limits": {
                    "limit_id": "codex",
                    "primary": {"used_percent": 17.5, "resets_at": now_s + 2400},
                    "secondary": {"used_percent": 44.0, "resets_at": now_s + 14400},
                },
            },
        }
        tail_filler = json.dumps({"type": "filler", "text": "a" * 30000}) + "\n"
        boundary_file.write_text(
            "not-json-at-all\n"
            + json.dumps(boundary_event, ensure_ascii=False)
            + "\n"
            + tail_filler
            + tail_filler
            + tail_filler,
            encoding="utf-8",
        )
        codex_boundary = read_codex_quota(sessions_dir=boundary_root, now=float(now_s))
        assert codex_boundary["codexSessionPct"] == 17.5, codex_boundary
        assert codex_boundary["codexSessionResetMin"] == 40, codex_boundary
        assert codex_boundary["codexWeekPct"] == 44, codex_boundary
        assert codex_boundary["codexWeekResetMin"] == 240, codex_boundary
        assert codex_boundary["codexStale"] is False, codex_boundary

        # 1c) Cache reuse recomputes reset minutes/stale from caller now, and invalidates on new files
        codex_later = read_codex_quota(sessions_dir=boundary_root, now=float(now_s + 600))
        assert codex_later["codexSessionResetMin"] == 30, codex_later
        assert codex_later["codexStale"] is False, codex_later
        codex_expired = read_codex_quota(sessions_dir=boundary_root, now=float(now_s + 3000))
        assert codex_expired["codexSessionResetMin"] == 0, codex_expired
        assert codex_expired["codexStale"] is True, codex_expired

        newer_file = boundary_dir / "rollout-newer.jsonl"
        newer_event = {
            "type": "event_msg",
            "payload": {
                "type": "token_count",
                "rate_limits": {
                    "limit_id": "codex",
                    "primary": {"used_percent": 82.0, "resets_at": now_s + 1200},
                    "secondary": {"used_percent": 91.0, "resets_at": now_s + 7200},
                },
            },
        }
        newer_file.write_text(json.dumps(newer_event) + "\n", encoding="utf-8")
        os.utime(newer_file, (now_s + 10, now_s + 10))
        codex_new_file = read_codex_quota(sessions_dir=boundary_root, now=float(now_s))
        assert codex_new_file["codexSessionPct"] == 82, codex_new_file
        assert codex_new_file["codexWeekPct"] == 91, codex_new_file

        # New day directory invalidates cache
        next_day_dir = boundary_root / "2026" / "11" / "28"
        next_day_dir.mkdir(parents=True, exist_ok=True)
        next_day_file = next_day_dir / "rollout-next-day.jsonl"
        next_day_event = {
            "type": "event_msg",
            "payload": {
                "type": "token_count",
                "rate_limits": {
                    "limit_id": "codex",
                    "primary": {"used_percent": 11.0, "resets_at": now_s + 1800},
                    "secondary": {"used_percent": 22.0, "resets_at": now_s + 3600},
                },
            },
        }
        next_day_file.write_text(json.dumps(next_day_event) + "\n", encoding="utf-8")
        os.utime(next_day_file, (now_s + 20, now_s + 20))
        codex_next_day = read_codex_quota(sessions_dir=boundary_root, now=float(now_s))
        assert codex_next_day["codexSessionPct"] == 11, codex_next_day
        assert codex_next_day["codexWeekPct"] == 22, codex_next_day

        # Midnight rollover: yesterday's file written after today's file wins
        os.utime(newer_file, (now_s + 30, now_s + 30))
        codex_rollover = read_codex_quota(sessions_dir=boundary_root, now=float(now_s))
        assert codex_rollover["codexSessionPct"] == 82, codex_rollover

        # 1d) limit_id preference and fallback_rl across files
        limit_root = tmp / "codex_limit_id"
        limit_day = limit_root / "2026" / "11" / "27"
        limit_day.mkdir(parents=True, exist_ok=True)
        other_only_file = limit_day / "rollout-newest-other.jsonl"
        other_event = {
            "type": "event_msg",
            "payload": {
                "type": "token_count",
                "rate_limits": {
                    "limit_id": "other_limit",
                    "primary": {"used_percent": 99.0, "resets_at": now_s + 1800},
                    "secondary": {"used_percent": 98.0, "resets_at": now_s + 3600},
                },
            },
        }
        other_only_file.write_text(json.dumps(other_event) + "\n", encoding="utf-8")
        os.utime(other_only_file, (now_s + 100, now_s + 100))
        codex_fallback_only = read_codex_quota(sessions_dir=limit_root, now=float(now_s))
        assert codex_fallback_only["codexSessionPct"] == 99, codex_fallback_only

        older_codex_file = limit_day / "rollout-older-codex.jsonl"
        older_codex_event = {
            "type": "event_msg",
            "payload": {
                "type": "token_count",
                "rate_limits": {
                    "limit_id": "codex",
                    "primary": {"used_percent": 25.0, "resets_at": now_s + 1800},
                    "secondary": {"used_percent": 33.0, "resets_at": now_s + 3600},
                },
            },
        }
        older_codex_file.write_text(json.dumps(older_codex_event) + "\n", encoding="utf-8")
        os.utime(older_codex_file, (now_s + 50, now_s + 50))
        codex_preferred = read_codex_quota(sessions_dir=limit_root, now=float(now_s))
        assert codex_preferred["codexSessionPct"] == 25, codex_preferred
        assert codex_preferred["codexWeekPct"] == 33, codex_preferred

        # 1e) Non-dated directory fallback (flat .jsonl files)
        flat_root = tmp / "codex_flat"
        flat_root.mkdir(parents=True, exist_ok=True)
        flat_file = flat_root / "rollout-flat.jsonl"
        flat_file.write_text(json.dumps(valid_event) + "\n", encoding="utf-8")
        codex_flat = read_codex_quota(sessions_dir=flat_root, now=float(now_s))
        assert codex_flat["codexSessionPct"] == 35, codex_flat
        assert codex_flat["codexWeekPct"] == 60, codex_flat

        # 1f) OpenUsage short-circuit skips read_codex_quota when fresh & complete
        orig_read_ou = globals()["read_openusage_quotas"]
        orig_read_codex = globals()["read_codex_quota"]
        codex_calls = 0

        def _counting_codex(*args, **kwargs):
            nonlocal codex_calls
            codex_calls += 1
            return orig_read_codex(*args, **kwargs)

        try:
            globals()["read_codex_quota"] = _counting_codex
            globals()["read_openusage_quotas"] = lambda **kwargs: {
                "codexSessionPct": 12,
                "codexSessionResetMin": 45,
                "codexWeekPct": 24,
                "codexWeekResetMin": 900,
                "codexStale": False,
            }
            tok_short = read_tokens(
                sessions_dir=flat_root,
                credentials_path=tmp / "missing_credentials.json",
                now=float(now_s),
                use_claude_cache=False,
                use_openusage=True,
            )
            assert codex_calls == 0, f"Expected read_codex_quota skip, got {codex_calls} calls"
            assert tok_short["codexSessionPct"] == 12, tok_short
            assert tok_short["codexWeekPct"] == 24, tok_short
            assert tok_short["codexStale"] is False, tok_short

            # Stale OpenUsage must still invoke read_codex_quota
            globals()["read_openusage_quotas"] = lambda **kwargs: {
                "codexSessionPct": 12,
                "codexSessionResetMin": 0,
                "codexWeekPct": 24,
                "codexWeekResetMin": 0,
                "codexStale": True,
            }
            tok_stale_ou = read_tokens(
                sessions_dir=flat_root,
                credentials_path=tmp / "missing_credentials.json",
                now=float(now_s),
                use_claude_cache=False,
                use_openusage=True,
            )
            assert codex_calls == 1, f"Expected read_codex_quota call on stale OU, got {codex_calls}"
            assert tok_stale_ou["codexSessionPct"] == 35, tok_stale_ou
            assert tok_stale_ou["codexStale"] is False, tok_stale_ou

            # Incomplete OpenUsage (missing a key) must still invoke read_codex_quota
            globals()["read_openusage_quotas"] = lambda **kwargs: {
                "codexSessionPct": 19,
                "codexStale": False,
            }
            tok_partial_ou = read_tokens(
                sessions_dir=flat_root,
                credentials_path=tmp / "missing_credentials.json",
                now=float(now_s),
                use_claude_cache=False,
                use_openusage=True,
            )
            assert codex_calls == 2, f"Expected read_codex_quota call on partial OU, got {codex_calls}"
            assert tok_partial_ou["codexSessionPct"] == 19, tok_partial_ou
            assert tok_partial_ou["codexWeekPct"] == 60, tok_partial_ou
        finally:
            globals()["read_openusage_quotas"] = orig_read_ou
            globals()["read_codex_quota"] = orig_read_codex

        print("1) Codex rollout parser, cache & OpenUsage short-circuit OK")

        # 2) Removed legacy routes return 404, hook events succeed, and missing key fails closed
        state = AgentState()
        for removed_attr in ("_pending", "_your_turn", "_turn_seq", "get_snapshot", "dismiss_turn", "decide"):
            assert not hasattr(state, removed_attr), f"Unexpected legacy member: {removed_attr}"
        handler_cls = make_handler(
            state,
            sessions_dir=tmp / "codex_sessions",
            credentials_path=tmp / "missing_credentials.json",
        )
        server = ThreadingHTTPServer(("127.0.0.1", 0), handler_cls)
        port = server.server_address[1]
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            base = f"http://127.0.0.1:{port}"
            for ev_name in ("stop", "notify", "clear"):
                st, ev_resp = _http_json(
                    f"{base}/api/agents/event",
                    method="POST",
                    body={"event": ev_name, "agent": "claude", "cwd": r"C:\secret\path\meu-projeto"},
                )
                assert st == 200 and ev_resp == {"ok": True}, (ev_name, st, ev_resp)

            st, ev_perm = _http_json(
                f"{base}/api/agents/event",
                method="POST",
                body={
                    "event": "permission",
                    "agent": "claude",
                    "cwd": r"C:\secret\path\meu-projeto",
                    "tool": "Bash",
                    "command": "git push --force origin main",
                    "id": "req-1",
                },
            )
            assert st == 200 and ev_perm["ok"] is True and ev_perm["id"] == "req-1", ev_perm
            assert "pendingApproval" not in ev_perm, ev_perm
            assert ev_perm["pending"]["request_id"] == "req-1", ev_perm
            assert ev_perm["pending"]["project"] == "meu-projeto", ev_perm
            assert ev_perm["pending"]["hold_ms"] == DANGER_HOLD_MS, ev_perm

            st, _ = _http_json(f"{base}/api/agents")
            assert st == 404, f"Expected 404 on GET /api/agents, got {st}"

            # Legacy /api/agents/decide route must be retired (404) and never mutate pending state
            st, _ = _http_json(
                f"{base}/api/agents/decide",
                method="POST",
                body={"id": "req-1", "decision": "allow"},
            )
            assert st == 404, f"Expected 404 on POST /api/agents/decide, got {st}"

            st, _ = _http_json(f"{base}/api/agents/turn/dismiss", method="POST", body={})
            assert st == 404, f"Expected 404 on POST /api/agents/turn/dismiss, got {st}"

            # Legacy route attempts leave pending state untouched
            st, poll = _http_json(f"{base}/api/agents/decision?id=req-1")
            assert st == 200 and poll["decision"] == "pending", poll

            # Missing pairing key fails closed (401)
            st, _ = _http_json(
                f"{base}/api/interaction/req-1",
                method="POST",
                body={
                    "provider": "claude",
                    "view_sha256": ev_perm["pending"]["view_sha256"],
                    "verdict": "approve",
                    "ts": int(time.time()),
                    "hmac": "0" * 64,
                },
            )
            assert st == 401, f"Expected 401 without pairing key on /api/interaction, got {st}"

            st, _ = _http_json(
                f"{base}/api/panic",
                method="POST",
                body={"verdict": "deny", "ts": int(time.time()), "hmac": "0" * 64},
            )
            assert st == 401, f"Expected 401 without pairing key on /api/panic, got {st}"

            # New permission event expires previous pending request_id
            st, ev_perm2 = _http_json(
                f"{base}/api/agents/event",
                method="POST",
                body={
                    "event": "permission",
                    "agent": "claude",
                    "tool": "Bash",
                    "command": "echo hi",
                    "id": "req-2",
                },
            )
            assert st == 200 and ev_perm2["id"] == "req-2", ev_perm2
            st, poll_old = _http_json(f"{base}/api/agents/decision?id=req-1")
            assert st == 200 and poll_old["decision"] == "expired", poll_old
            print("2) Legacy routes 404 & hook event cycle OK")
        finally:
            server.shutdown()
            server.server_close()

        # 3) build_usage_payload strips string/token keys
        dirty = {
            "claudeSessionPct": 12,
            "claudeSessionResetMin": 45,
            "claudeWeekPct": "secret-token-leak",
            "claudeWeekResetMin": None,
            "codexSessionPct": 22,
            "codexSessionResetMin": 100,
            "codexWeekPct": 69,
            "codexWeekResetMin": 2000,
            "claudeStale": False,
            "codexStale": False,
            "updatedAt": 1700000000,
            "accessToken": "sk-ant-should-not-pass",
            "refresh_token": "rt-should-not-pass",
        }
        cleaned = build_usage_payload(dirty)
        assert "accessToken" not in cleaned and "refresh_token" not in cleaned
        assert "claudeWeekPct" not in cleaned
        assert all(
            v is None or isinstance(v, (bool, int, float)) for v in cleaned.values()
        ), cleaned
        print("3) build_usage_payload filter OK")

        # 4) Real local read_tokens() printing ONLY numeric/boolean/None fields
        real_safe = build_usage_payload(read_tokens())
        print("4) Real read_tokens() sanitized output:", json.dumps(real_safe))

        # 5) /api/agent-status v2 scanner test
        import agent_scanner as _agent_scanner_mod

        base_ts = float(now_s)
        claude_dir = tmp / "claude_projects" / "C--Users-test-projetos-meu-app"
        claude_dir.mkdir(parents=True)
        claude_file = claude_dir / "sess-claude-1.jsonl"
        claude_file.write_text(
            json.dumps({
                "type": "assistant",
                "cwd": r"C:\Users\test\projetos\meu-app",
                "message": {
                    "role": "assistant",
                    "model": "claude-opus-5-5",
                    "content": [{"type": "tool_use", "name": "Bash"}],
                },
            }) + "\n",
            encoding="utf-8",
        )
        os.utime(claude_file, (base_ts - 1.0, base_ts - 1.0))

        codex_day = datetime.fromtimestamp(base_ts)
        codex_day_dir = (
            tmp
            / "codex_sessions"
            / codex_day.strftime("%Y")
            / codex_day.strftime("%m")
            / codex_day.strftime("%d")
        )
        codex_day_dir.mkdir(parents=True)
        codex_file = codex_day_dir / "rollout-codex-1.jsonl"
        codex_file.write_text(
            json.dumps({
                "type": "session_meta",
                "payload": {"cwd": r"C:\Users\test\projetos\codex-app", "model": "gpt-5-codex"},
            }) + "\n"
            + json.dumps({
                "type": "event_msg",
                "payload": {"type": "exec_command_begin"},
            }) + "\n",
            encoding="utf-8",
        )
        os.utime(codex_file, (base_ts - 1.0, base_ts - 1.0))

        t3_dir = tmp / "t3_providers" / "antigravity" / "inst1" / "antigravity-acp" / "brain" / "conv-agy-1" / ".system_generated" / "logs"
        t3_dir.mkdir(parents=True)
        agy_file = t3_dir / "transcript.jsonl"
        agy_file.write_text(
            json.dumps({
                "type": "PLANNER_RESPONSE",
                "model": "gemini-4-neon-medium",
                "toolCalls": [{"name": "edit_file"}],
                "workspace": r"C:\Users\test\projetos\programacao-placa",
            }) + "\n",
            encoding="utf-8",
        )
        os.utime(agy_file, (base_ts - 1.0, base_ts - 1.0))

        test_scanner = LocalAgentScanner(
            claude_projects_dir=tmp / "claude_projects",
            codex_sessions_dir=tmp / "codex_sessions",
            t3_providers_dir=tmp / "t3_providers",
        )
        st_v2 = test_scanner.get_agent_status_v2(now=base_ts, use_cache=False)
        assert st_v2["v"] == 2 and st_v2["seq"] >= 1, st_v2
        assert st_v2["agents"]["claude"]["active_count"] == 1, st_v2
        assert st_v2["agents"]["claude"]["jobs"][0]["project"] == "meu-app", st_v2
        assert st_v2["agents"]["claude"]["jobs"][0]["model"] == "opus", st_v2
        assert st_v2["agents"]["claude"]["jobs"][0]["activity"] == "bash", st_v2
        assert st_v2["agents"]["codex"]["active_count"] == 1, st_v2
        assert st_v2["agents"]["codex"]["jobs"][0]["project"] == "codex-app", st_v2
        assert st_v2["agents"]["codex"]["jobs"][0]["activity"] == "bash", st_v2
        assert st_v2["agents"]["antigravity"]["active_count"] == 1, st_v2
        assert st_v2["agents"]["antigravity"]["jobs"][0]["project"] == "programacao-placa", st_v2
        assert len(test_scanner._parse_cache) == 3, test_scanner._parse_cache

        # Verify parse-cache hits, invalidation on writes, age transitions, and stale pruning
        orig_scanner_loads = _agent_scanner_mod.json.loads
        parse_calls = 0

        def _counting_loads(*args, **kwargs):
            nonlocal parse_calls
            parse_calls += 1
            return orig_scanner_loads(*args, **kwargs)

        _agent_scanner_mod.json.loads = _counting_loads
        try:
            # 5a) Unchanged files hit parse cache (0 json.loads calls)
            st_hit = test_scanner.get_agent_status_v2(now=base_ts + 0.5, use_cache=False)
            assert parse_calls == 0, f"Expected 0 json.loads on parse-cache hit, got {parse_calls}"
            assert st_hit["agents"]["claude"]["jobs"][0]["updated_ms"] == 1500, st_hit

            # 5b) File writes invalidate cache and re-parse updated metadata
            claude_file.write_text(
                json.dumps({
                    "type": "assistant",
                    "cwd": r"C:\Users\test\projetos\novo-app",
                    "message": {
                        "role": "assistant",
                        "model": "claude-sonnet-4-5",
                        "stop_reason": "end_turn",
                        "content": [{"type": "text", "text": "done"}],
                    },
                }) + "\n",
                encoding="utf-8",
            )
            os.utime(claude_file, (base_ts + 2.0, base_ts + 2.0))
            agy_file.write_text(
                json.dumps({
                    "type": "PLANNER_RESPONSE",
                    "model": "gemini-4-neon-medium",
                    "workspace": r"C:\Users\test\projetos\programacao-placa",
                }) + "\n",
                encoding="utf-8",
            )
            os.utime(agy_file, (base_ts + 2.0, base_ts + 2.0))

            st_reparse = test_scanner.get_agent_status_v2(now=base_ts + 3.0, use_cache=False)
            assert parse_calls == 2, f"Expected 2 json.loads after modifying 2 files, got {parse_calls}"
            assert st_reparse["agents"]["claude"]["jobs"][0]["project"] == "novo-app", st_reparse
            assert st_reparse["agents"]["claude"]["jobs"][0]["model"] == "sonnet", st_reparse
            assert st_reparse["agents"]["claude"]["jobs"][0]["state"] == "working", st_reparse
            assert st_reparse["agents"]["antigravity"]["jobs"][0]["state"] == "working", st_reparse

            # 5c) Age-based working -> done transitions still fire on cache hits
            parse_calls = 0
            st_age_claude = test_scanner.get_agent_status_v2(now=base_ts + 9.0, use_cache=False)
            assert parse_calls == 0, f"Expected 0 json.loads on age transition, got {parse_calls}"
            assert st_age_claude["agents"]["claude"]["jobs"][0]["state"] == "done", st_age_claude
            assert st_age_claude["agents"]["claude"]["jobs"][0]["activity"] == "", st_age_claude
            assert st_age_claude["agents"]["antigravity"]["jobs"][0]["state"] == "working", st_age_claude
            assert st_age_claude["agents"]["codex"]["jobs"][0]["state"] == "working", st_age_claude

            st_age_agy = test_scanner.get_agent_status_v2(now=base_ts + 15.0, use_cache=False)
            assert parse_calls == 0, f"Expected 0 json.loads on antigravity age transition, got {parse_calls}"
            assert st_age_agy["agents"]["antigravity"]["jobs"][0]["state"] == "done", st_age_agy
            assert st_age_agy["agents"]["antigravity"]["jobs"][0]["activity"] == "", st_age_agy

            st_age_codex = test_scanner.get_agent_status_v2(now=base_ts + 95.0, use_cache=False)
            assert parse_calls == 0, f"Expected 0 json.loads on codex age transition, got {parse_calls}"
            assert st_age_codex["agents"]["codex"]["jobs"][0]["state"] == "done", st_age_codex
            assert st_age_codex["agents"]["codex"]["jobs"][0]["activity"] == "", st_age_codex

            # 5d) Stale-entry pruning when files are deleted or age out past STATUS_VALIDADE_MS
            claude_file.unlink()
            test_scanner.get_agent_status_v2(now=base_ts + 96.0, use_cache=False)
            assert str(claude_file) not in test_scanner._parse_cache, test_scanner._parse_cache
            assert len(test_scanner._parse_cache) == 2, test_scanner._parse_cache

            st_expired = test_scanner.get_agent_status_v2(now=base_ts + 200.0, use_cache=False)
            assert len(test_scanner._parse_cache) == 0, test_scanner._parse_cache
            assert st_expired["agents"]["claude"]["jobs"] == [], st_expired
            assert st_expired["agents"]["codex"]["jobs"] == [], st_expired
            assert st_expired["agents"]["antigravity"]["jobs"] == [], st_expired
        finally:
            _agent_scanner_mod.json.loads = orig_scanner_loads
        print("5) /api/agent-status v2 scanner OK")

        # 6) OpenUsage SnapshotV1 parser test (multi-account best margin + Antigravity)
        future_iso = datetime.fromtimestamp(now_s + 3600, tz=UTC).isoformat()
        snap_v1 = {
            "schemaVersion": 1,
            "accounts": [
                {
                    "accountId": "acc-claude-1",
                    "provider": "claude",
                    "limits": [
                        {"metricId": "session", "usedPercent": 80.0, "resetsAt": future_iso, "status": "ok"},
                        {"metricId": "weekly", "usedPercent": 95.0, "resetsAt": future_iso, "status": "ok"},
                    ],
                },
                {
                    "accountId": "acc-claude-2",
                    "provider": "claude",
                    "limits": [
                        {"metricId": "session", "usedPercent": 15.0, "resetsAt": future_iso, "status": "ok"},
                        {"metricId": "weekly", "usedPercent": 30.0, "resetsAt": future_iso, "status": "ok"},
                    ],
                },
                {
                    "accountId": "acc-agy-1",
                    "provider": "antigravity",
                    "limits": [
                        {"metricId": "gemini-5h", "usedPercent": 22.0, "resetsAt": future_iso, "status": "ok"},
                        {"metricId": "gemini-weekly", "usedPercent": 41.0, "resetsAt": future_iso, "status": "ok"},
                    ],
                },
            ],
        }
        ou_parsed = parse_openusage_snapshot(snap_v1, now_ts=float(now_s))
        assert ou_parsed["claudeSessionPct"] == 15 and ou_parsed["claudeWeekPct"] == 30, ou_parsed
        assert ou_parsed["antigravitySessionPct"] == 22 and ou_parsed["antigravityWeekPct"] == 41, ou_parsed
        assert ou_parsed["antigravitySessionResetMin"] == 60 and ou_parsed["antigravityStale"] is False, ou_parsed
        print("6) OpenUsage SnapshotV1 parser OK")

        # 7) Firmware HMAC test vectors (firmware/main/mqtt_link.c)
        vec_key = "sala-teste-0123456789abcdef"
        vec_interaction = compute_hmac_hex(
            vec_key,
            "v2|claude|0123456789abcdef0123456789abcdef|"
            "4fbdd5c99cef1cade65275db18604ee0d507b553fb36449836bb41c023d46c5b|approve|1800000000",
        )
        assert vec_interaction == "96d4e9778cb63332edea0d9501beb0217d57680eed346d270cd31856d18fe0b5", vec_interaction
        vec_panic = compute_hmac_hex(vec_key, "panic|deny|1800000000")
        assert vec_panic == "238d10d1c0aa7760b690d1b5bb4de4fae910779f583465aaa8fa82886bbd43c6", vec_panic

        # Pairing key loading from QR JSON format ("k" field)
        test_key = "a1b2c3d4e5f60718293a4b5c6d7e8f90a1b2c3d4e5f60718293a4b5c6d7e8f90"
        qr_file = tmp / "pairing.state.json"
        qr_file.write_text(json.dumps({"t": "sm-mqtt", "v": 1, "k": test_key}), encoding="utf-8")
        assert load_pairing_key(qr_file) == test_key

        # PairingKeyStore precedence: env > cli_file > env_file > app_data > local_state,
        # plus fallback to local_state and hot reload when app_data is written.
        saved_env = {
            k: os.environ.get(k)
            for k in (PAIRING_KEY_ENV, PAIRING_KEY_FILE_ENV, "LOCALAPPDATA")
        }
        try:
            for k in (PAIRING_KEY_ENV, PAIRING_KEY_FILE_ENV):
                os.environ.pop(k, None)
            fake_appdata = tmp / "appdata"
            os.environ["LOCALAPPDATA"] = str(fake_appdata)
            cand_sources = [src for src, _ in _default_pairing_key_candidates()]
            assert cand_sources == ["app_data", "local_state"], cand_sources

            legacy_key = "11" * 32
            tray_key = "22" * 32
            env_file_key = "33" * 32
            cli_file_key = "44" * 32
            env_direct_key = "55" * 32

            iso_local = tmp / "iso_local" / "pairing.state.json"
            iso_local.parent.mkdir(parents=True, exist_ok=True)
            iso_appdata = fake_appdata / "ProgramacaoPlaca" / "pairing.json"
            iso_env_file = tmp / "env_key.json"
            iso_cli_file = tmp / "cli_key.json"

            # 7a) Fallback to local_state when app_data is absent
            iso_local.write_text(json.dumps({"k": legacy_key}), encoding="utf-8")
            pstore = PairingKeyStore(local_state_path=iso_local, app_data_path=iso_appdata)
            assert pstore.get_key() == legacy_key
            assert pstore.get_status() == {
                "configured": True,
                "source": "local_state",
                "shadowed_sources": [],
                "key_hint": PairingKeyStore._format_key_hint(legacy_key),
            }, pstore.get_status()

            # 7b) Hot reload when app_data is created -> app_data precedes local_state
            iso_appdata.parent.mkdir(parents=True, exist_ok=True)
            iso_appdata.write_text(json.dumps({"k": tray_key}), encoding="utf-8")
            assert pstore.get_key() == tray_key
            st_appdata = pstore.get_status()
            assert st_appdata == {
                "configured": True,
                "source": "app_data",
                "shadowed_sources": ["local_state"],
                "key_hint": PairingKeyStore._format_key_hint(tray_key),
            }, st_appdata
            # Never leak key material in status
            assert tray_key not in json.dumps(st_appdata) and legacy_key not in json.dumps(st_appdata)

            # 7c) Empty app_data falls back to local_state
            iso_appdata.write_text("{}", encoding="utf-8")
            assert pstore.get_key() == legacy_key
            assert pstore.get_status() == {
                "configured": True,
                "source": "local_state",
                "shadowed_sources": [],
                "key_hint": PairingKeyStore._format_key_hint(legacy_key),
            }, pstore.get_status()

            # Restore app_data for override checks
            iso_appdata.write_text(json.dumps({"k": tray_key}), encoding="utf-8")
            assert pstore.get_key() == tray_key

            # 7d) TOKENSERVER_KEY_FILE (env_file) overrides app_data & local_state
            iso_env_file.write_text(json.dumps({"k": env_file_key}), encoding="utf-8")
            os.environ[PAIRING_KEY_FILE_ENV] = str(iso_env_file)
            assert pstore.get_key() == env_file_key
            assert pstore.get_status() == {
                "configured": True,
                "source": "env_file",
                "shadowed_sources": ["app_data", "local_state"],
                "key_hint": PairingKeyStore._format_key_hint(env_file_key),
            }, pstore.get_status()

            # 7e) --pairing-key-file (cli_file) overrides env_file, app_data & local_state
            iso_cli_file.write_text(json.dumps({"k": cli_file_key}), encoding="utf-8")
            cli_store = PairingKeyStore(
                key_file=iso_cli_file,
                local_state_path=iso_local,
                app_data_path=iso_appdata,
            )
            assert cli_store.get_key() == cli_file_key
            assert cli_store.get_status() == {
                "configured": True,
                "source": "cli_file",
                "shadowed_sources": ["env_file", "app_data", "local_state"],
                "key_hint": PairingKeyStore._format_key_hint(cli_file_key),
            }, cli_store.get_status()

            # 7f) TOKENSERVER_PAIRING_KEY (env) overrides everything
            os.environ[PAIRING_KEY_ENV] = env_direct_key
            assert cli_store.get_key() == env_direct_key
            st_env = cli_store.get_status()
            assert st_env == {
                "configured": True,
                "source": "env",
                "shadowed_sources": ["cli_file", "env_file", "app_data", "local_state"],
                "key_hint": PairingKeyStore._format_key_hint(env_direct_key),
            }, st_env
            assert env_direct_key not in json.dumps(st_env)

            # 7g) End-to-end HTTP verification: hot-reload switches /api/ping, /api/interaction, /api/panic
            os.environ.pop(PAIRING_KEY_ENV, None)
            os.environ.pop(PAIRING_KEY_FILE_ENV, None)
            iso_appdata.unlink()
            http_store = PairingKeyStore(local_state_path=iso_local, app_data_path=iso_appdata)
            http_state = AgentState()
            http_handler = make_handler(
                http_state,
                sessions_dir=tmp / "codex_sessions",
                credentials_path=tmp / "missing_credentials.json",
                scanner=test_scanner,
                pairing_key_store=http_store,
            )
            http_srv = ThreadingHTTPServer(("127.0.0.1", 0), http_handler)
            http_port = http_srv.server_address[1]
            http_thr = threading.Thread(target=http_srv.serve_forever, daemon=True)
            http_thr.start()
            try:
                http_base = f"http://127.0.0.1:{http_port}"
                st, ping_legacy = _http_json(f"{http_base}/api/ping")
                assert st == 200 and ping_legacy["pairing"] == {
                    "configured": True,
                    "source": "local_state",
                    "shadowed_sources": [],
                    "key_hint": PairingKeyStore._format_key_hint(legacy_key),
                }, (st, ping_legacy)

                # Save tray key (app_data) without restarting server
                iso_appdata.write_text(json.dumps({"k": tray_key}), encoding="utf-8")
                st, ping_tray = _http_json(f"{http_base}/api/ping")
                assert st == 200 and ping_tray["pairing"] == {
                    "configured": True,
                    "source": "app_data",
                    "shadowed_sources": ["local_state"],
                    "key_hint": PairingKeyStore._format_key_hint(tray_key),
                }, (st, ping_tray)

                # Create pending event and verify stale legacy_key is rejected (401) while tray_key succeeds (200)
                st, ev_hr = _http_json(
                    f"{http_base}/api/agents/event",
                    method="POST",
                    body={"event": "permission", "agent": "claude", "tool": "Bash", "command": "ls"},
                )
                assert st == 200, ev_hr
                hr_id = str(ev_hr["id"])
                hr_hash = str(ev_hr["pending"]["view_sha256"])
                hr_ts = int(time.time())

                stale_hmac = compute_hmac_hex(legacy_key, f"v2|claude|{hr_id}|{hr_hash}|approve|{hr_ts}")
                st, _ = _http_json(
                    f"{http_base}/api/interaction/{hr_id}",
                    method="POST",
                    body={
                        "provider": "claude",
                        "view_sha256": hr_hash,
                        "verdict": "approve",
                        "ts": hr_ts,
                        "hmac": stale_hmac,
                    },
                )
                assert st == 401, f"Expected 401 for stale local_state key, got {st}"

                fresh_hmac = compute_hmac_hex(tray_key, f"v2|claude|{hr_id}|{hr_hash}|approve|{hr_ts}")
                st, ok_inter = _http_json(
                    f"{http_base}/api/interaction/{hr_id}",
                    method="POST",
                    body={
                        "provider": "claude",
                        "view_sha256": hr_hash,
                        "verdict": "approve",
                        "ts": hr_ts,
                        "hmac": fresh_hmac,
                    },
                )
                assert st == 200 and ok_inter["decision"] == "allow", (st, ok_inter)

                # /api/panic also accepts only app_data key
                stale_panic = compute_hmac_hex(legacy_key, f"panic|deny|{hr_ts}")
                st, _ = _http_json(
                    f"{http_base}/api/panic",
                    method="POST",
                    body={"verdict": "deny", "ts": hr_ts, "hmac": stale_panic},
                )
                assert st == 401, f"Expected 401 for stale local_state panic key, got {st}"

                fresh_panic = compute_hmac_hex(tray_key, f"panic|deny|{hr_ts}")
                st, ok_panic = _http_json(
                    f"{http_base}/api/panic",
                    method="POST",
                    body={"verdict": "deny", "ts": hr_ts, "hmac": fresh_panic},
                )
                assert st == 200 and ok_panic["ok"] is True, (st, ok_panic)
            finally:
                http_srv.shutdown()
                http_srv.server_close()
        finally:
            for k, v in saved_env.items():
                if v is None:
                    os.environ.pop(k, None)
                else:
                    os.environ[k] = v

        print("7) Firmware HMAC vectors, pairing precedence & hot-reload OK")

        # 8) v2 pending, signed /api/interaction/<id>, safety gates, /api/panic, and expiry
        v2_state = AgentState()
        v2_handler = make_handler(
            v2_state,
            sessions_dir=tmp / "codex_sessions",
            credentials_path=tmp / "missing_credentials.json",
            scanner=test_scanner,
            pairing_key=test_key,
        )
        v2_server = ThreadingHTTPServer(("127.0.0.1", 0), v2_handler)
        v2_port = v2_server.server_address[1]
        v2_thread = threading.Thread(target=v2_server.serve_forever, daemon=True)
        v2_thread.start()
        try:
            v2_base = f"http://127.0.0.1:{v2_port}"

            # Initially pending is None
            st, snap0 = _http_json(f"{v2_base}/api/agent-status")
            assert st == 200 and snap0["pending"] is None, snap0

            # Submit permission event without explicit id -> 32-char lowercase hex request_id
            st, ev1 = _http_json(
                f"{v2_base}/api/agents/event",
                method="POST",
                body={
                    "event": "permission",
                    "agent": "claude",
                    "cwd": r"C:\Users\test\projetos\meu-app",
                    "tool": "Bash",
                    "command": "pytest -q",
                },
            )
            assert st == 200, ev1
            req_id = ev1["id"]
            assert len(req_id) == 32 and all(c in "0123456789abcdef" for c in req_id), req_id

            # GET /api/agent-status returns live v2 pending without mutating cached scanner payload
            st, snap1 = _http_json(f"{v2_base}/api/agent-status")
            assert st == 200 and isinstance(snap1["pending"], dict), snap1
            pend = snap1["pending"]
            assert pend["request_id"] == req_id, pend
            assert len(pend["view_sha256"]) == 64 and all(
                c in "0123456789abcdef" for c in pend["view_sha256"]
            ), pend
            assert pend["provider"] == "claude", pend
            assert pend["project"] == "meu-app", pend
            assert pend["can_approve"] is True and pend["hold_ms"] == 0, pend
            assert pend["expires_at"] >= int(time.time()) + 3, pend
            # Scanner internal cache must still have pending=None
            assert test_scanner.get_agent_status_v2(use_cache=True)["pending"] is None

            view_hash = pend["view_sha256"]
            ts_now = int(time.time())

            # Reject invalid HMAC (401)
            st, _ = _http_json(
                f"{v2_base}/api/interaction/{req_id}",
                method="POST",
                body={
                    "provider": "claude",
                    "view_sha256": view_hash,
                    "verdict": "approve",
                    "ts": ts_now,
                    "hmac": "0" * 64,
                },
            )
            assert st == 401, f"Expected 401 for bad hmac, got {st}"

            # Reject timestamp outside ±90s (403)
            ts_old = ts_now - 120
            hmac_old = compute_hmac_hex(test_key, f"v2|claude|{req_id}|{view_hash}|approve|{ts_old}")
            st, _ = _http_json(
                f"{v2_base}/api/interaction/{req_id}",
                method="POST",
                body={
                    "provider": "claude",
                    "view_sha256": view_hash,
                    "verdict": "approve",
                    "ts": ts_old,
                    "hmac": hmac_old,
                },
            )
            assert st == 403, f"Expected 403 for expired ts, got {st}"

            # Reject mismatched view_sha256 (403)
            bad_hash = "f" * 64
            hmac_bad_hash = compute_hmac_hex(test_key, f"v2|claude|{req_id}|{bad_hash}|approve|{ts_now}")
            st, _ = _http_json(
                f"{v2_base}/api/interaction/{req_id}",
                method="POST",
                body={
                    "provider": "claude",
                    "view_sha256": bad_hash,
                    "verdict": "approve",
                    "ts": ts_now,
                    "hmac": hmac_bad_hash,
                },
            )
            assert st == 403, f"Expected 403 for view_sha256 mismatch, got {st}"

            # Valid approve -> allow, clears pending, single-use (replay -> 409)
            hmac_ok = compute_hmac_hex(test_key, f"v2|claude|{req_id}|{view_hash}|approve|{ts_now}")
            st, res_ok = _http_json(
                f"{v2_base}/api/interaction/{req_id}",
                method="POST",
                body={
                    "provider": "claude",
                    "view_sha256": view_hash,
                    "verdict": "approve",
                    "ts": ts_now,
                    "hmac": hmac_ok,
                },
            )
            assert st == 200 and res_ok["decision"] == "allow", (st, res_ok)

            st, dec_poll = _http_json(f"{v2_base}/api/agents/decision?id={req_id}")
            assert st == 200 and dec_poll["decision"] == "allow", dec_poll

            st, snap_after = _http_json(f"{v2_base}/api/agent-status")
            assert st == 200 and snap_after["pending"] is None, snap_after

            st, _ = _http_json(
                f"{v2_base}/api/interaction/{req_id}",
                method="POST",
                body={
                    "provider": "claude",
                    "view_sha256": view_hash,
                    "verdict": "approve",
                    "ts": ts_now,
                    "hmac": hmac_ok,
                },
            )
            assert st == 409, f"Expected 409 on single-use replay, got {st}"

            # Safety gate: dangerous Codex command disables can_approve and sets hold_ms; approve -> 403, terminal -> 200
            st, ev_codex = _http_json(
                f"{v2_base}/api/agents/event",
                method="POST",
                body={
                    "event": "permission",
                    "agent": "codex",
                    "cwd": r"C:\Users\test\projetos\meu-app",
                    "tool": "shell",
                    "command": "rm -rf /tmp/foo && echo done",
                },
            )
            assert st == 200, ev_codex
            codex_id = ev_codex["id"]
            codex_pend = ev_codex["pending"]
            assert codex_pend["provider"] == "codex", codex_pend
            assert codex_pend["can_approve"] is False and codex_pend["hold_ms"] == DANGER_HOLD_MS, codex_pend

            codex_hash = codex_pend["view_sha256"]
            hmac_codex_approve = compute_hmac_hex(
                test_key, f"v2|codex|{codex_id}|{codex_hash}|approve|{ts_now}"
            )
            st, _ = _http_json(
                f"{v2_base}/api/interaction/{codex_id}",
                method="POST",
                body={
                    "provider": "codex",
                    "view_sha256": codex_hash,
                    "verdict": "approve",
                    "ts": ts_now,
                    "hmac": hmac_codex_approve,
                },
            )
            assert st == 403, f"Expected 403 when can_approve is False, got {st}"

            hmac_codex_term = compute_hmac_hex(
                test_key, f"v2|codex|{codex_id}|{codex_hash}|terminal|{ts_now}"
            )
            st, res_term = _http_json(
                f"{v2_base}/api/interaction/{codex_id}",
                method="POST",
                body={
                    "provider": "codex",
                    "view_sha256": codex_hash,
                    "verdict": "terminal",
                    "ts": ts_now,
                    "hmac": hmac_codex_term,
                },
            )
            assert st == 200 and res_term["decision"] == "terminal", (st, res_term)
            st, dec_term = _http_json(f"{v2_base}/api/agents/decision?id={codex_id}")
            assert st == 200 and dec_term["decision"] == "terminal", dec_term

            # Long prompt (200 bytes) preserved in full for view_sha256, and dangerous Codex can_approve=False can be denied
            long_cmd = (
                "rm -rf ./build/artifacts && git push --force origin release/v2.4 --tags "
                "--verbose --atomic --progress --set-upstream --force-with-lease "
                "refs/heads/release/v2.4:refs/heads/release/v2.4 --no-verify12345"
            )
            assert len(long_cmd.encode("utf-8")) == 200, len(long_cmd.encode("utf-8"))
            st, ev_long = _http_json(
                f"{v2_base}/api/agents/event",
                method="POST",
                body={
                    "event": "permission",
                    "agent": "codex",
                    "cwd": r"C:\Users\test\projetos\meu-app",
                    "tool": "shell",
                    "command": long_cmd,
                },
            )
            assert st == 200, ev_long
            long_id = ev_long["id"]
            long_pend = ev_long["pending"]
            assert long_pend["prompt"] == long_cmd, long_pend["prompt"]
            assert long_pend["can_approve"] is False, long_pend
            expected_long_fields = {k: v for k, v in long_pend.items() if k != "view_sha256"}
            assert long_pend["view_sha256"] == compute_view_sha256(expected_long_fields), long_pend
            hmac_codex_deny = compute_hmac_hex(
                test_key, f"v2|codex|{long_id}|{long_pend['view_sha256']}|deny|{ts_now}"
            )
            st, res_deny = _http_json(
                f"{v2_base}/api/interaction/{long_id}",
                method="POST",
                body={
                    "provider": "codex",
                    "view_sha256": long_pend["view_sha256"],
                    "verdict": "deny",
                    "ts": ts_now,
                    "hmac": hmac_codex_deny,
                },
            )
            assert st == 200 and res_deny["decision"] == "deny", (st, res_deny)
            st, dec_deny = _http_json(f"{v2_base}/api/agents/decision?id={long_id}")
            assert st == 200 and dec_deny["decision"] == "deny", dec_deny

            # Over-256-byte prompt truncates cleanly at 256 UTF-8 bytes
            over_cmd = "echo " + ("é" * 150)
            st, ev_over = _http_json(
                f"{v2_base}/api/agents/event",
                method="POST",
                body={
                    "event": "permission",
                    "agent": "claude",
                    "cwd": r"C:\Users\test\projetos\meu-app",
                    "tool": "Bash",
                    "command": over_cmd,
                },
            )
            assert st == 200, ev_over
            over_prompt = ev_over["pending"]["prompt"]
            assert len(over_prompt.encode("utf-8")) <= 256 and len(over_prompt.encode("utf-8")) > 200, len(over_prompt.encode("utf-8"))
            over_fields = {k: v for k, v in ev_over["pending"].items() if k != "view_sha256"}
            assert ev_over["pending"]["view_sha256"] == compute_view_sha256(over_fields)
            hmac_over_deny = compute_hmac_hex(
                test_key, f"v2|claude|{ev_over['id']}|{ev_over['pending']['view_sha256']}|deny|{ts_now}"
            )
            st, _ = _http_json(
                f"{v2_base}/api/interaction/{ev_over['id']}",
                method="POST",
                body={
                    "provider": "claude",
                    "view_sha256": ev_over["pending"]["view_sha256"],
                    "verdict": "deny",
                    "ts": ts_now,
                    "hmac": hmac_over_deny,
                },
            )
            assert st == 200, st

            # POST /api/panic denies active pending request
            st, ev_panic = _http_json(
                f"{v2_base}/api/agents/event",
                method="POST",
                body={
                    "event": "permission",
                    "agent": "claude",
                    "cwd": r"C:\Users\test\projetos\meu-app",
                    "tool": "Bash",
                    "command": "git push --force origin main",
                },
            )
            assert st == 200 and ev_panic["pending"]["hold_ms"] == DANGER_HOLD_MS, ev_panic
            panic_id = ev_panic["id"]

            # Reject bad panic HMAC
            st, _ = _http_json(
                f"{v2_base}/api/panic",
                method="POST",
                body={"verdict": "deny", "ts": ts_now, "hmac": "0" * 64},
            )
            assert st == 401, f"Expected 401 on bad panic hmac, got {st}"

            hmac_panic_ok = compute_hmac_hex(test_key, f"panic|deny|{ts_now}")
            st, res_panic = _http_json(
                f"{v2_base}/api/panic",
                method="POST",
                body={"verdict": "deny", "ts": ts_now, "hmac": hmac_panic_ok},
            )
            assert st == 200 and res_panic["denied"] is True and res_panic["id"] == panic_id, (st, res_panic)
            st, dec_panic = _http_json(f"{v2_base}/api/agents/decision?id={panic_id}")
            assert st == 200 and dec_panic["decision"] == "deny", dec_panic
            st, snap_panic = _http_json(f"{v2_base}/api/agent-status")
            assert st == 200 and snap_panic["pending"] is None, snap_panic
            print("8) v2 pending, signed /api/interaction, safety gates & /api/panic OK")
        finally:
            v2_server.shutdown()
            v2_server.server_close()

        # 9) Expiry rule test
        exp_state = AgentState(approval_ttl_sec=0.05)
        st, ev_exp = exp_state.handle_event(
            {"event": "permission", "agent": "claude", "tool": "Bash", "command": "ls"}
        )
        assert st == 200 and exp_state.get_pending_v2() is not None
        time.sleep(0.08)
        assert exp_state.get_pending_v2() is None
        st, dec_exp = exp_state.get_decision(str(ev_exp["id"]))
        assert st == 200 and dec_exp["decision"] == "expired", dec_exp
        print("9) Pending expiry rule OK")

        # 10) Loopback enforcement on local-only routes & LAN access on ESP32 routes
        assert is_loopback_peer(("127.0.0.1", 12345)) is True
        assert is_loopback_peer(("::1", 12345, 0, 0)) is True
        assert is_loopback_peer(("::ffff:127.0.0.1", 12345, 0, 0)) is True
        assert is_loopback_peer(("192.168.1.50", 12345)) is False
        assert is_loopback_peer(("10.0.0.5", 12345)) is False
        assert is_loopback_peer(("fe80::1", 12345, 0, 0)) is False
        assert is_loopback_peer(("0.0.0.0", 12345)) is False
        assert is_loopback_peer(("", 12345)) is False

        lan_state = AgentState()
        st, lan_ev = lan_state.handle_event(
            {
                "event": "permission",
                "agent": "claude",
                "cwd": r"C:\Users\test\projetos\meu-app",
                "tool": "Bash",
                "command": "pytest -q",
            }
        )
        assert st == 200, lan_ev
        lan_req_id = str(lan_ev["id"])
        lan_view_hash = str(lan_ev["pending"]["view_sha256"])

        base_lan_handler = make_handler(
            lan_state,
            sessions_dir=tmp / "codex_sessions",
            credentials_path=tmp / "missing_credentials.json",
            scanner=test_scanner,
            pairing_key=test_key,
        )

        class SimulatedLanHandler(base_lan_handler):
            def __init__(self, request, client_address, server):
                super().__init__(request, ("192.168.1.50", client_address[1]), server)

        lan_server = ThreadingHTTPServer(("127.0.0.1", 0), SimulatedLanHandler)
        lan_port = lan_server.server_address[1]
        lan_thread = threading.Thread(target=lan_server.serve_forever, daemon=True)
        lan_thread.start()
        try:
            lan_base = f"http://127.0.0.1:{lan_port}"

            # Local-only routes must reject non-loopback peers with HTTP 403
            st, _ = _http_json(
                f"{lan_base}/api/agents/event",
                method="POST",
                body={"event": "stop", "agent": "claude", "cwd": r"C:\secret\app"},
            )
            assert st == 403, f"Expected 403 for LAN POST /api/agents/event, got {st}"

            st, _ = _http_json(f"{lan_base}/api/agents/decision?id={lan_req_id}")
            assert st == 403, f"Expected 403 for LAN GET /api/agents/decision, got {st}"

            st, _ = _http_json(f"{lan_base}/api/agents/turn/dismiss", method="POST", body={})
            assert st == 404, f"Expected 404 for retired LAN POST /api/agents/turn/dismiss, got {st}"

            st, _ = _http_json(f"{lan_base}/api/agents")
            assert st == 404, f"Expected 404 for retired LAN GET /api/agents, got {st}"

            # Retired legacy decide route must return 404 from LAN peer and leave pending untouched
            st, _ = _http_json(
                f"{lan_base}/api/agents/decide",
                method="POST",
                body={"id": lan_req_id, "decision": "allow"},
            )
            assert st == 404, f"Expected 404 for LAN POST /api/agents/decide, got {st}"
            assert lan_state.get_decision(lan_req_id)[1]["decision"] == "pending"

            # LAN-facing ESP32 routes must remain accessible
            st, ping_res = _http_json(f"{lan_base}/api/ping")
            assert st == 200 and ping_res["ok"] is True, (st, ping_res)

            st, v1_ping_res = _http_json(f"{lan_base}/v1/ping")
            assert st == 200 and v1_ping_res["ok"] is True, (st, v1_ping_res)

            st, tok_res = _http_json(f"{lan_base}/api/tokens")
            assert st == 200 and "updatedAt" in tok_res, (st, tok_res)

            st, status_res = _http_json(f"{lan_base}/api/agent-status")
            assert st == 200 and status_res["pending"]["request_id"] == lan_req_id, (st, status_res)

            st, mt_res = _http_json(f"{lan_base}/api/max-tracker")
            assert st == 200 and mt_res["v"] == 1 and mt_res["weeks"] == 20, (st, mt_res)
            for prov in ("claude", "codex"):
                days = mt_res[prov]["days"]
                assert len(days) == 140, f"{prov} days len={len(days)}"
                for peak, act in days:
                    assert isinstance(peak, int) and -1 <= peak <= 100, (prov, peak)
                    assert isinstance(act, int) and -1 <= act <= 2, (prov, act)
            assert mt_res["codex"]["days"][-1][0] >= 35, mt_res["codex"]["days"][-1]

            # Add finished sessions older than 95s to verify /api/agent-history 24h schema
            old_ts = time.time() - 180
            done_claude = tmp / "claude_projects" / "C--Users-test-projetos-bento" / "done-sess.jsonl"
            done_claude.parent.mkdir(parents=True, exist_ok=True)
            done_claude.write_text(
                json.dumps(
                    {
                        "type": "assistant",
                        "cwd": r"C:\Users\test\projetos\bento",
                        "message": {
                            "model": "claude-opus-4-6",
                            "stop_reason": "end_turn",
                            "content": [{"type": "text", "text": "Concluiu ajuste de teste"}],
                        },
                    }
                )
                + "\n",
                encoding="utf-8",
            )
            os.utime(done_claude, (old_ts, old_ts))

            st, hist_res = _http_json(f"{lan_base}/api/agent-history")
            assert st == 200 and hist_res["v"] == 1 and isinstance(hist_res["partial"], bool), (st, hist_res)
            gen_at = hist_res["generated_at"]
            assert isinstance(gen_at, int) and gen_at >= 1_700_000_000, hist_res
            recs = hist_res["records"]
            assert len(recs) >= 1, hist_res
            seen_ids = set()
            for r in recs:
                assert len(r["id"]) == 24 and all(c in "0123456789abcdef" for c in r["id"]), r
                assert r["id"] not in seen_ids, r
                seen_ids.add(r["id"])
                assert r["provider"] in ("claude", "codex", "antigravity"), r
                assert r["state"] in ("done", "interrupted", "canceled", "cancelled", "error", "failed"), r
                assert gen_at - 86400 <= r["ended_at"] <= gen_at, r
            assert any(r["provider"] == "claude" and r["project"] == "bento" for r in recs), recs

            # Signed POST /api/interaction/<id> from LAN peer succeeds
            ts_lan = int(time.time())
            hmac_lan = compute_hmac_hex(
                test_key, f"v2|claude|{lan_req_id}|{lan_view_hash}|approve|{ts_lan}"
            )
            st, inter_res = _http_json(
                f"{lan_base}/api/interaction/{lan_req_id}",
                method="POST",
                body={
                    "provider": "claude",
                    "view_sha256": lan_view_hash,
                    "verdict": "approve",
                    "ts": ts_lan,
                    "hmac": hmac_lan,
                },
            )
            assert st == 200 and inter_res["decision"] == "allow", (st, inter_res)

            # Signed POST /api/panic from LAN peer succeeds
            hmac_lan_panic = compute_hmac_hex(test_key, f"panic|deny|{ts_lan}")
            st, panic_res = _http_json(
                f"{lan_base}/api/panic",
                method="POST",
                body={"verdict": "deny", "ts": ts_lan, "hmac": hmac_lan_panic},
            )
            assert st == 200 and panic_res["ok"] is True, (st, panic_res)
            print("10) Loopback enforcement & LAN ESP32 routes OK")
        finally:
            lan_server.shutdown()
            lan_server.server_close()

        # 11) Non-blocking /api/tokens, single-flight caching, OpenUsage skip & blocking relay publish
        import openusage_client as _ou_mod

        def _wait_in_flight(timeout: float = 3.0) -> None:
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                if not _ou_mod._refresh_in_flight and not _claude_refresh_in_flight:
                    return
                time.sleep(0.01)

        def _clear_quota_caches() -> None:
            with _ou_mod._cache_lock:
                _ou_mod._cache_state["ts"] = 0.0
                _ou_mod._cache_state["ttl"] = 0.0
                _ou_mod._cache_state["quotas"] = None
                _ou_mod._cache_state["status"] = {"connected": False, "accounts": 0, "error": "not_checked"}
            with _claude_cache_lock:
                _claude_cache["ts"] = 0.0
                _claude_cache["ttl"] = 0.0
                _claude_cache["data"] = None

        _wait_in_flight()

        class _MockResp:
            def __init__(self, payload: dict) -> None:
                self._raw = json.dumps(payload).encode("utf-8")
                self.status = 200

            def read(self, n: int = -1) -> bytes:
                return self._raw if n < 0 else self._raw[:n]

            def __enter__(self) -> _MockResp:
                return self

            def __exit__(self, *args) -> None:
                return None

        nb_cred = tmp / "claude_creds_nonblocking.json"
        nb_cred.write_text(
            json.dumps({"claudeAiOauth": {"accessToken": "synthetic-test-token"}}),
            encoding="utf-8",
        )
        orig_ou_urlopen = _ou_mod.urllib.request.urlopen
        orig_ts_urlopen = urllib.request.urlopen
        orig_ou_cred = _ou_mod._read_windows_credential

        call_counts = {"openusage": 0, "anthropic": 0, "relay": 0}
        count_lock = threading.Lock()
        relay_captured: dict[str, object] = {}
        mock_cfg = {"ou_delay": 0.0, "ou_empty": False, "cl_delay": 0.25}

        def _mock_urlopen(req, timeout=None):
            url = req.full_url if hasattr(req, "full_url") else str(req)
            if "/companion/v1/snapshot" in url:
                with count_lock:
                    call_counts["openusage"] += 1
                if mock_cfg["ou_delay"] > 0:
                    time.sleep(mock_cfg["ou_delay"])
                if mock_cfg["ou_empty"]:
                    return _MockResp({"schemaVersion": 1, "accounts": []})
                fut = datetime.fromtimestamp(time.time() + 3600, tz=UTC).isoformat()
                return _MockResp(
                    {
                        "schemaVersion": 1,
                        "accounts": [
                            {
                                "accountId": "acc-ou-1",
                                "provider": "claude",
                                "limits": [
                                    {"metricId": "session", "usedPercent": 19.0, "resetsAt": fut, "status": "ok"},
                                    {"metricId": "weekly", "usedPercent": 38.0, "resetsAt": fut, "status": "ok"},
                                ],
                            }
                        ],
                    }
                )
            if "api.anthropic.com" in url:
                with count_lock:
                    call_counts["anthropic"] += 1
                if mock_cfg["cl_delay"] > 0:
                    time.sleep(mock_cfg["cl_delay"])
                fut = datetime.fromtimestamp(time.time() + 3600, tz=UTC).isoformat()
                return _MockResp(
                    {
                        "five_hour": {"utilization": 42.0, "resets_at": fut},
                        "seven_day": {"utilization": 77.0, "resets_at": fut},
                    }
                )
            if "/v1/usage" in url:
                with count_lock:
                    call_counts["relay"] += 1
                body_bytes = req.data if hasattr(req, "data") and req.data else b"{}"
                relay_captured.clear()
                relay_captured.update(json.loads(body_bytes.decode("utf-8")))
                return _MockResp({"ok": True})
            return orig_ts_urlopen(req, timeout=timeout)

        try:
            _ou_mod.urllib.request.urlopen = _mock_urlopen
            urllib.request.urlopen = _mock_urlopen
            _ou_mod._read_windows_credential = lambda target=_ou_mod.CRED_TARGET: "synthetic-ou-token"

            assert _ou_mod.CACHE_TTL_ERR_SEC == 30.0, _ou_mod.CACHE_TTL_ERR_SEC

            # 11a) Fresh OpenUsage skips Anthropic calls completely
            _clear_quota_caches()
            call_counts["openusage"] = call_counts["anthropic"] = 0
            now_nb = time.time()
            with _ou_mod._cache_lock:
                _ou_mod._cache_state["ts"] = now_nb
                _ou_mod._cache_state["ttl"] = _ou_mod.CACHE_TTL_OK_SEC
                _ou_mod._cache_state["quotas"] = {
                    "claudeSessionPct": 19,
                    "claudeSessionResetMin": 60,
                    "claudeWeekPct": 38,
                    "claudeWeekResetMin": 120,
                    "claudeStale": False,
                }
            t_start = time.perf_counter()
            tok_fresh_ou = read_tokens(
                sessions_dir=tmp / "codex_sessions",
                credentials_path=nb_cred,
                now=now_nb + 1.0,
            )
            dt_fresh_ou = time.perf_counter() - t_start
            _wait_in_flight()
            assert dt_fresh_ou < 0.1, f"Expected fast return with fresh OpenUsage, took {dt_fresh_ou:.3f}s"
            assert call_counts["anthropic"] == 0, f"Expected 0 Anthropic calls, got {call_counts['anthropic']}"
            assert tok_fresh_ou["claudeSessionPct"] == 19 and tok_fresh_ou["claudeStale"] is False, tok_fresh_ou

            # 11b) Expired caches return immediately without blocking GET /api/tokens
            _clear_quota_caches()
            call_counts["openusage"] = call_counts["anthropic"] = 0
            mock_cfg.update({"ou_delay": 0.3, "ou_empty": True, "cl_delay": 0.3})
            with _claude_cache_lock:
                _claude_cache["ts"] = time.time() - 600.0
                _claude_cache["ttl"] = float(CLAUDE_CACHE_TTL_SEC)
                _claude_cache["data"] = {
                    "claudeSessionPct": 11,
                    "claudeSessionResetMin": 30,
                    "claudeWeekPct": 22,
                    "claudeWeekResetMin": 90,
                    "claudeStale": False,
                }
            nb_state = AgentState()
            nb_server = ThreadingHTTPServer(
                ("127.0.0.1", 0),
                make_handler(nb_state, sessions_dir=tmp / "codex_sessions", credentials_path=nb_cred),
            )
            nb_port = nb_server.server_address[1]
            nb_thread = threading.Thread(target=nb_server.serve_forever, daemon=True)
            nb_thread.start()
            try:
                t_start = time.perf_counter()
                with orig_ts_urlopen(f"http://127.0.0.1:{nb_port}/api/tokens", timeout=2.0) as resp:
                    nb_status = resp.status
                    nb_body = json.loads(resp.read().decode("utf-8"))
                dt_nb_http = time.perf_counter() - t_start
                assert nb_status == 200, nb_status
                assert dt_nb_http < 0.15, f"GET /api/tokens blocked for {dt_nb_http:.3f}s"
                assert nb_body["claudeSessionPct"] == 11 and nb_body["claudeStale"] is True, nb_body
                _wait_in_flight()
                # Cache should now hold the background-refreshed Claude reading
                with orig_ts_urlopen(f"http://127.0.0.1:{nb_port}/api/tokens", timeout=2.0) as resp:
                    nb_body2 = json.loads(resp.read().decode("utf-8"))
                assert nb_body2["claudeSessionPct"] == 42 and nb_body2["claudeStale"] is False, nb_body2
            finally:
                nb_server.shutdown()
                nb_server.server_close()

            # 11c) Concurrent cache misses trigger at most one upstream call per provider
            _clear_quota_caches()
            call_counts["openusage"] = call_counts["anthropic"] = 0
            mock_cfg.update({"ou_delay": 0.2, "ou_empty": True, "cl_delay": 0.2})
            conc_threads = [
                threading.Thread(
                    target=read_tokens,
                    kwargs={"sessions_dir": tmp / "codex_sessions", "credentials_path": nb_cred},
                )
                for _ in range(5)
            ]
            for th in conc_threads:
                th.start()
            for th in conc_threads:
                th.join()
            _wait_in_flight()
            assert call_counts["openusage"] == 1, f"Expected 1 OpenUsage call, got {call_counts['openusage']}"
            assert call_counts["anthropic"] == 1, f"Expected 1 Anthropic call, got {call_counts['anthropic']}"

            # 11d) publish_relay_once still performs a blocking read for fresh upstream data
            _clear_quota_caches()
            call_counts["openusage"] = call_counts["anthropic"] = call_counts["relay"] = 0
            mock_cfg.update({"ou_delay": 0.05, "ou_empty": True, "cl_delay": 0.15})
            relay_ok = publish_relay_once(
                relay_url="http://127.0.0.1:19999",
                sessions_dir=tmp / "codex_sessions",
                credentials_path=nb_cred,
            )
            assert relay_ok is True, "Expected publish_relay_once to succeed"
            assert call_counts["relay"] == 1, call_counts
            assert relay_captured.get("claudeSessionPct") == 42 and relay_captured.get("claudeWeekPct") == 77, relay_captured
            print("11) Non-blocking /api/tokens, single-flight caching & blocking relay publish OK")
        finally:
            _wait_in_flight()
            _ou_mod.urllib.request.urlopen = orig_ou_urlopen
            urllib.request.urlopen = orig_ts_urlopen
            _ou_mod._read_windows_credential = orig_ou_cred
            _clear_quota_caches()

    print("SELF-TEST OK")
    return 0


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="ESP32-S3 local token & agent server")
    parser.add_argument("--host", default=DEFAULT_HOST, help="Bind host (127.0.0.1 or 0.0.0.0)")
    parser.add_argument("--port", type=int, default=DEFAULT_PORT, help="Bind port (default 8737)")
    parser.add_argument(
        "--publish-relay",
        nargs="?",
        const="",
        default=None,
        metavar="URL",
        help="Publish sanitized usage numbers to <URL>/v1/usage (max 1x/300s)",
    )
    parser.add_argument(
        "--once",
        action="store_true",
        help="Publish once and exit when using --publish-relay",
    )
    parser.add_argument(
        "--pairing-key-file",
        default=None,
        metavar="PATH",
        help="Optional JSON/text file containing the 64-char hex board pairing key",
    )
    parser.add_argument(
        "--self-test",
        action="store_true",
        help="Run built-in self-tests in a temp directory",
    )
    return parser.parse_args(argv)


def start_openusage_probe(
    stop_event: threading.Event,
    interval_sec: float = OPENUSAGE_PROBE_INTERVAL_SEC,
    probe_fn=None,
) -> threading.Thread:
    """Start a background daemon thread to probe OpenUsage on startup and periodically."""
    runner = (lambda: read_openusage_quotas(use_cache=False)) if probe_fn is None else probe_fn

    def _loop() -> None:
        while not stop_event.is_set():
            with contextlib.suppress(Exception):
                runner()
            if stop_event.wait(interval_sec):
                break

    thread = threading.Thread(
        target=_loop,
        name="openusage-probe",
        daemon=True,
    )
    thread.start()
    return thread


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    if args.self_test:
        return run_self_test()
    if args.publish_relay is not None:
        return run_publish_relay(args.publish_relay, once=args.once)

    state = AgentState()
    key_file = Path(args.pairing_key_file) if args.pairing_key_file else None
    server = ThreadingHTTPServer(
        (args.host, args.port),
        make_handler(state, pairing_key_file=key_file),
    )
    stop_probe = threading.Event()
    probe_thread = start_openusage_probe(stop_probe)
    print(f"tokenserver listening on http://{args.host}:{args.port}")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        stop_probe.set()
        server.shutdown()
        server.server_close()
        probe_thread.join(timeout=3.0)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
