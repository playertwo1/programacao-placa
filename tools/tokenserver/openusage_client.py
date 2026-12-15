#!/usr/bin/env python3
"""Cliente local (somente loopback) para ler SnapshotV1 da ponte do OpenUsage.

Le bridgeUrl de %LOCALAPPDATA%\\OpenUsage.QuotaRouter\\router.json e o bearer token
do Windows Credential Manager (target 'openusage:quota-router'), mantendo o token
estritamente em memoria (nunca imprime, grava ou expoe o token).
"""

from __future__ import annotations

import ctypes
import ctypes.wintypes
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from typing import Any

CRED_TARGET = "openusage:quota-router"
CRED_TYPE_GENERIC = 1
DEFAULT_BRIDGE_URL = "http://127.0.0.1:18736"
CACHE_TTL_OK_SEC = 30.0
CACHE_TTL_ERR_SEC = 30.0
HTTP_TIMEOUT_SEC = 2.0
MAX_RESPONSE_BYTES = 256 * 1024

_cache_lock = threading.Lock()
_cache_state: dict[str, Any] = {
    "ts": 0.0,
    "ttl": 0.0,
    "quotas": None,
    "status": {"connected": False, "accounts": 0, "error": "not_checked"},
}
_refresh_in_flight = False
_refresh_done_event: threading.Event | None = None


def default_router_config_path() -> Path:
    local_app = os.environ.get("LOCALAPPDATA") or str(Path.home() / "AppData" / "Local")
    return Path(local_app) / "OpenUsage.QuotaRouter" / "router.json"


def _read_bridge_url(config_path: Path | None = None) -> str:
    path = default_router_config_path() if config_path is None else Path(config_path)
    if not path.is_file():
        return DEFAULT_BRIDGE_URL
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return DEFAULT_BRIDGE_URL
    if not isinstance(data, dict):
        return DEFAULT_BRIDGE_URL
    url = str(data.get("bridgeUrl") or "").strip().rstrip("/")
    if not url:
        return DEFAULT_BRIDGE_URL
    parsed = urllib.parse.urlparse(url)
    if parsed.scheme != "http" or parsed.hostname not in ("127.0.0.1", "localhost", "::1"):
        return DEFAULT_BRIDGE_URL
    return url


def _read_windows_credential(target: str = CRED_TARGET) -> str | None:
    if os.name != "nt":
        return None

    class _CREDENTIALW(ctypes.Structure):
        _fields_ = [
            ("Flags", ctypes.wintypes.DWORD),
            ("Type", ctypes.wintypes.DWORD),
            ("TargetName", ctypes.wintypes.LPWSTR),
            ("Comment", ctypes.wintypes.LPWSTR),
            ("LastWritten", ctypes.wintypes.FILETIME),
            ("CredentialBlobSize", ctypes.wintypes.DWORD),
            ("CredentialBlob", ctypes.POINTER(ctypes.c_ubyte)),
            ("Persist", ctypes.wintypes.DWORD),
            ("AttributeCount", ctypes.wintypes.DWORD),
            ("Attributes", ctypes.c_void_p),
            ("TargetAlias", ctypes.wintypes.LPWSTR),
            ("UserName", ctypes.wintypes.LPWSTR),
        ]

    advapi32 = ctypes.windll.advapi32
    advapi32.CredReadW.argtypes = [
        ctypes.wintypes.LPCWSTR,
        ctypes.wintypes.DWORD,
        ctypes.wintypes.DWORD,
        ctypes.POINTER(ctypes.POINTER(_CREDENTIALW)),
    ]
    advapi32.CredReadW.restype = ctypes.wintypes.BOOL
    advapi32.CredFree.argtypes = [ctypes.c_void_p]
    advapi32.CredFree.restype = None

    cred_ptr = ctypes.POINTER(_CREDENTIALW)()
    ok = advapi32.CredReadW(target, CRED_TYPE_GENERIC, 0, ctypes.byref(cred_ptr))
    if not ok or not cred_ptr:
        return None
    try:
        cred = cred_ptr.contents
        size = int(cred.CredentialBlobSize)
        if size <= 0 or not cred.CredentialBlob:
            return None
        raw = bytes(cred.CredentialBlob[:size])
        # OpenUsage.QuotaRouter grava UTF-16LE via StringToCoTaskMemUni
        try:
            token = raw.decode("utf-16-le").rstrip("\x00").strip()
            if token:
                return token
        except UnicodeDecodeError:
            pass
        token = raw.decode("utf-8", errors="ignore").rstrip("\x00").strip()
        return token or None
    finally:
        advapi32.CredFree(cred_ptr)


def _parse_iso_ts(value: Any) -> float | None:
    if not isinstance(value, str) or not value.strip():
        return None
    s = value.strip()
    if s.endswith("Z"):
        s = s[:-1] + "+00:00"
    try:
        dt = datetime.fromisoformat(s)
        if dt.tzinfo is None:
            dt = dt.replace(tzinfo=timezone.utc)
        return dt.timestamp()
    except ValueError:
        return None


def _minutes_until_iso(resets_at: Any, now_ts: float) -> tuple[int | None, bool]:
    ts = _parse_iso_ts(resets_at)
    if ts is None:
        return None, False
    diff = ts - now_ts
    if diff <= 0:
        return 0, True
    return int(round(diff / 60.0)), False


def _clean_pct(value: Any) -> int | None:
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        return None
    v = int(round(float(value)))
    return max(0, min(100, v))


def _extract_pair(
    limits: list[dict[str, Any]],
    m5h: str,
    mwk: str,
    now_ts: float,
) -> dict[str, Any] | None:
    by_id: dict[str, dict[str, Any]] = {}
    for item in limits:
        if isinstance(item, dict) and isinstance(item.get("metricId"), str):
            by_id[item["metricId"].strip().lower()] = item

    l5 = by_id.get(m5h)
    lw = by_id.get(mwk)
    if not l5 and not lw:
        return None

    p5 = _clean_pct(l5.get("usedPercent")) if l5 else None
    pw = _clean_pct(lw.get("usedPercent")) if lw else None
    if p5 is None and pw is None:
        return None

    r5, exp5 = _minutes_until_iso(l5.get("resetsAt"), now_ts) if l5 else (None, False)
    rw, expw = _minutes_until_iso(lw.get("resetsAt"), now_ts) if lw else (None, False)

    stale = False
    for lim in (l5, lw):
        if lim:
            st = str(lim.get("status") or "").lower()
            if st in ("error", "stale", "expired", "unavailable"):
                stale = True
    if exp5 or expw:
        stale = True

    return {
        "session_pct": p5,
        "session_min": r5,
        "week_pct": pw,
        "week_min": rw,
        "stale": stale,
    }


def parse_openusage_snapshot(snapshot: dict[str, Any], now_ts: float | None = None) -> dict[str, Any]:
    """Converte SnapshotV1 do OpenUsage em campos compativeis com /api/tokens da placa."""
    now_val = time.time() if now_ts is None else float(now_ts)
    if not isinstance(snapshot, dict) or snapshot.get("schemaVersion") != 1:
        return {}
    accounts = snapshot.get("accounts")
    if not isinstance(accounts, list):
        return {}

    # Agrupa candidatos por provedor e escolhe a conta com melhor margem (menor uso)
    best: dict[str, dict[str, Any]] = {}

    for acc in accounts:
        if not isinstance(acc, dict):
            continue
        prov = str(acc.get("provider") or "").strip().lower()
        limits = acc.get("limits")
        if not isinstance(limits, list):
            continue

        pair: dict[str, Any] | None = None
        if prov in ("claude", "codex"):
            pair = _extract_pair(limits, "session", "weekly", now_val)
        elif prov == "antigravity":
            pair = _extract_pair(limits, "gemini-5h", "gemini-weekly", now_val)
            if pair is None:
                pair = _extract_pair(limits, "3p-5h", "3p-weekly", now_val)
        else:
            continue

        if pair is None:
            continue

        prev = best.get(prov)
        if prev is None:
            best[prov] = pair
        else:
            # Prefere conta nao-stale e com menor uso (mais margem disponivel)
            prev_key = (1 if prev["stale"] else 0, prev["week_pct"] if prev["week_pct"] is not None else 101, prev["session_pct"] if prev["session_pct"] is not None else 101)
            cur_key = (1 if pair["stale"] else 0, pair["week_pct"] if pair["week_pct"] is not None else 101, pair["session_pct"] if pair["session_pct"] is not None else 101)
            if cur_key < prev_key:
                best[prov] = pair

    out: dict[str, Any] = {}
    mapping = {
        "claude": ("claudeSessionPct", "claudeSessionResetMin", "claudeWeekPct", "claudeWeekResetMin", "claudeStale"),
        "codex": ("codexSessionPct", "codexSessionResetMin", "codexWeekPct", "codexWeekResetMin", "codexStale"),
        "antigravity": ("antigravitySessionPct", "antigravitySessionResetMin", "antigravityWeekPct", "antigravityWeekResetMin", "antigravityStale"),
    }
    for prov, keys in mapping.items():
        if prov in best:
            p = best[prov]
            out[keys[0]] = p["session_pct"]
            out[keys[1]] = p["session_min"]
            out[keys[2]] = p["week_pct"]
            out[keys[3]] = p["week_min"]
            out[keys[4]] = bool(p["stale"])
    return out


def get_openusage_status() -> dict[str, Any]:
    with _cache_lock:
        return dict(_cache_state["status"])


def _fetch_openusage_quotas(
    config_path: Path | None,
    now_ts: float,
) -> tuple[dict[str, Any], dict[str, Any], float]:
    """Perform a single synchronous fetch from the local OpenUsage bridge."""
    base_url = _read_bridge_url(config_path)
    token = _read_windows_credential(CRED_TARGET)
    if not token:
        status = {"connected": False, "accounts": 0, "error": "not_paired"}
        quotas: dict[str, Any] = {}
        ttl = CACHE_TTL_ERR_SEC
    else:
        req = urllib.request.Request(
            f"{base_url}/companion/v1/snapshot",
            method="GET",
            headers={
                "Authorization": f"Bearer {token}",
                "Accept": "application/json",
                "User-Agent": "programacao-placa-tokenserver/1.0",
            },
        )
        del token
        try:
            with urllib.request.urlopen(req, timeout=HTTP_TIMEOUT_SEC) as resp:
                raw = resp.read(MAX_RESPONSE_BYTES + 1)
            if len(raw) > MAX_RESPONSE_BYTES:
                status = {"connected": False, "accounts": 0, "error": "too_large"}
                quotas = {}
                ttl = CACHE_TTL_ERR_SEC
            else:
                snap = json.loads(raw.decode("utf-8", errors="replace"))
                quotas = parse_openusage_snapshot(snap, now_ts=now_ts)
                acc_count = len(snap.get("accounts") or []) if isinstance(snap, dict) else 0
                status = {"connected": True, "accounts": acc_count, "error": ""}
                ttl = CACHE_TTL_OK_SEC
        except urllib.error.HTTPError as exc:
            status = {"connected": False, "accounts": 0, "error": f"http_{exc.code}"}
            quotas = {}
            ttl = CACHE_TTL_ERR_SEC
        except (urllib.error.URLError, TimeoutError, OSError, json.JSONDecodeError):
            status = {"connected": False, "accounts": 0, "error": "bridge_unavailable"}
            quotas = {}
            ttl = CACHE_TTL_ERR_SEC

    return quotas, status, ttl


def _complete_openusage_refresh(
    done_event: threading.Event,
    quotas: dict[str, Any] | None,
    status: dict[str, Any] | None,
    ttl: float | None,
    ts: float,
) -> None:
    global _refresh_in_flight, _refresh_done_event
    with _cache_lock:
        if quotas is not None and status is not None and ttl is not None:
            _cache_state["ts"] = ts
            _cache_state["ttl"] = ttl
            _cache_state["quotas"] = dict(quotas)
            _cache_state["status"] = dict(status)
        _refresh_in_flight = False
        if _refresh_done_event is done_event:
            _refresh_done_event = None
        done_event.set()


def read_openusage_quotas(
    config_path: Path | None = None,
    now: float | None = None,
    use_cache: bool = True,
    allow_blocking: bool = True,
) -> dict[str, Any]:
    """Consulta a ponte local do OpenUsage (loopback) com cache curto e single-flight."""
    global _refresh_in_flight, _refresh_done_event
    now_ts = time.time() if now is None else float(now)
    wait_event: threading.Event | None = None
    done_event: threading.Event | None = None
    start_bg = False

    with _cache_lock:
        cached = _cache_state["quotas"]
        cached_snapshot = dict(cached) if isinstance(cached, dict) else {}
        if use_cache and (now_ts - float(_cache_state["ts"])) < float(_cache_state["ttl"]):
            return cached_snapshot

        if use_cache and not allow_blocking:
            if not _refresh_in_flight:
                _refresh_in_flight = True
                done_event = threading.Event()
                _refresh_done_event = done_event
                start_bg = True
        else:
            if _refresh_in_flight and _refresh_done_event is not None:
                wait_event = _refresh_done_event
            else:
                _refresh_in_flight = True
                done_event = threading.Event()
                _refresh_done_event = done_event

    if use_cache and not allow_blocking:
        if start_bg and done_event is not None:
            def _bg_worker(ev: threading.Event) -> None:
                quotas_res: dict[str, Any] | None = None
                status_res: dict[str, Any] | None = None
                ttl_res: float | None = None
                try:
                    quotas_res, status_res, ttl_res = _fetch_openusage_quotas(config_path, now_ts)
                except Exception:
                    pass
                finally:
                    ts_val = time.time() if now is None else now_ts
                    _complete_openusage_refresh(ev, quotas_res, status_res, ttl_res, ts_val)

            try:
                thread = threading.Thread(
                    target=_bg_worker,
                    args=(done_event,),
                    name="openusage-refresh",
                    daemon=True,
                )
                thread.start()
            except Exception:
                _complete_openusage_refresh(done_event, None, None, None, now_ts)
        return cached_snapshot

    if wait_event is not None:
        wait_event.wait()
        with _cache_lock:
            cached = _cache_state["quotas"]
            return dict(cached) if isinstance(cached, dict) else {}

    assert done_event is not None
    quotas_res: dict[str, Any] | None = None
    status_res: dict[str, Any] | None = None
    ttl_res: float | None = None
    try:
        quotas_res, status_res, ttl_res = _fetch_openusage_quotas(config_path, now_ts)
    finally:
        ts_val = time.time() if now is None else now_ts
        _complete_openusage_refresh(done_event, quotas_res, status_res, ttl_res, ts_val)

    return dict(quotas_res) if isinstance(quotas_res, dict) else {}
