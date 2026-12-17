import json
import os
import sys
from datetime import datetime, timedelta
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import agent_scanner


def _write_codex_session(path: Path, used_percent: float | None = None) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    lines = [json.dumps({"type": "session_meta", "payload": {"id": path.stem}})]
    if used_percent is not None:
        lines.append(
            json.dumps(
                {
                    "type": "event_msg",
                    "payload": {
                        "type": "token_count",
                        "rate_limits": {"primary": {"used_percent": used_percent}},
                    },
                }
            )
        )
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def test_codex_peak_cache_avoids_reparsing_and_invalidates_on_change(
    tmp_path: Path, monkeypatch
) -> None:
    now_dt = datetime(2026, 6, 15, 12, 0, 0)
    now_ts = now_dt.timestamp()
    codex_dir = tmp_path / "codex_sessions"

    day0 = now_dt.date()
    day1 = day0 - timedelta(days=1)
    day5 = day0 - timedelta(days=5)

    file_today = (
        codex_dir / day0.strftime("%Y") / day0.strftime("%m") / day0.strftime("%d") / "sess_a.jsonl"
    )
    file_yesterday = (
        codex_dir / day1.strftime("%Y") / day1.strftime("%m") / day1.strftime("%d") / "sess_b.jsonl"
    )
    file_no_limits = (
        codex_dir / day5.strftime("%Y") / day5.strftime("%m") / day5.strftime("%d") / "sess_c.jsonl"
    )

    _write_codex_session(file_today, used_percent=42.0)
    _write_codex_session(file_yesterday, used_percent=85.0)
    _write_codex_session(file_no_limits, used_percent=None)

    scanner = agent_scanner.LocalAgentScanner(
        claude_projects_dir=tmp_path / "claude_empty",
        codex_sessions_dir=codex_dir,
        t3_providers_dir=tmp_path / "t3_empty",
    )

    extract_calls: list[Path] = []
    json_loads_calls: list[str] = []
    orig_extract = agent_scanner._extract_codex_max_pct
    orig_json_loads = agent_scanner.json.loads

    def spy_extract(path: Path) -> int | None:
        extract_calls.append(path)
        return orig_extract(path)

    def spy_json_loads(s: str, *args, **kwargs):
        json_loads_calls.append(s)
        return orig_json_loads(s, *args, **kwargs)

    monkeypatch.setattr(agent_scanner, "_extract_codex_max_pct", spy_extract)
    monkeypatch.setattr(agent_scanner.json, "loads", spy_json_loads)

    # First scan: parses all 3 files (including the file with no rate_limits -> None).
    res1 = scanner.get_max_tracker_20w(now=now_ts, use_cache=True)
    assert len(extract_calls) == 3
    assert len(json_loads_calls) == 2  # only the 2 files with "rate_limits" lines call json.loads
    assert res1["codex"]["days"][-1] == [42, 1]
    assert res1["codex"]["days"][-2] == [85, 2]
    assert res1["codex"]["days"][-6] == [-1, 1]
    assert len(scanner._codex_peak_cache) == 3
    assert scanner._codex_peak_cache[str(file_no_limits)][2] is None

    # Second scan after the 60s TTL expires: unchanged files must not be re-parsed.
    extract_calls.clear()
    json_loads_calls.clear()
    after_ttl_ts = now_ts + agent_scanner.MAX_TRACKER_CACHE_TTL_SEC + 5.0
    res2 = scanner.get_max_tracker_20w(now=after_ttl_ts, use_cache=True)
    assert extract_calls == []
    assert json_loads_calls == []
    assert res2 == res1

    # Modify file_today: only file_today should be invalidated and re-parsed.
    _write_codex_session(file_today, used_percent=97.0)
    st = file_today.stat()
    os.utime(file_today, ns=(st.st_atime_ns, st.st_mtime_ns + 1_000_000))

    extract_calls.clear()
    json_loads_calls.clear()
    after_mod_ts = after_ttl_ts + agent_scanner.MAX_TRACKER_CACHE_TTL_SEC + 5.0
    res3 = scanner.get_max_tracker_20w(now=after_mod_ts, use_cache=True)
    assert extract_calls == [file_today]
    assert len(json_loads_calls) == 1
    assert res3["codex"]["days"][-1] == [97, 2]
    assert res3["codex"]["days"][-2] == [85, 2]
    assert res3["codex"]["days"][-6] == [-1, 1]

    # Deleting a file prunes its entry from _codex_peak_cache on the next refresh.
    file_no_limits.unlink()
    extract_calls.clear()
    after_del_ts = after_mod_ts + agent_scanner.MAX_TRACKER_CACHE_TTL_SEC + 5.0
    res4 = scanner.get_max_tracker_20w(now=after_del_ts, use_cache=True)
    assert extract_calls == []
    assert str(file_no_limits) not in scanner._codex_peak_cache
    assert len(scanner._codex_peak_cache) == 2
    assert res4["codex"]["days"][-6] == [-1, -1]


def test_codex_peak_cache_handles_stat_oserror_mid_scan(tmp_path: Path, monkeypatch) -> None:
    now_dt = datetime(2026, 6, 15, 12, 0, 0)
    now_ts = now_dt.timestamp()
    codex_dir = tmp_path / "codex_sessions"

    day0 = now_dt.date()
    day_dir = codex_dir / day0.strftime("%Y") / day0.strftime("%m") / day0.strftime("%d")
    file_ok = day_dir / "ok.jsonl"
    file_vanished = day_dir / "vanished.jsonl"
    _write_codex_session(file_ok, used_percent=63.0)
    _write_codex_session(file_vanished, used_percent=99.0)

    orig_stat = Path.stat

    def flaky_stat(self: Path, *args, **kwargs):
        if self == file_vanished:
            raise FileNotFoundError(str(self))
        return orig_stat(self, *args, **kwargs)

    # Note: Path.is_file() also calls stat() internally; simulate the race where
    # is_file() succeeds and the subsequent entry.stat() raises OSError.
    orig_is_file = Path.is_file

    def flaky_is_file(self: Path, *args, **kwargs) -> bool:
        if self == file_vanished:
            return True
        return orig_is_file(self, *args, **kwargs)

    monkeypatch.setattr(Path, "is_file", flaky_is_file)
    monkeypatch.setattr(Path, "stat", flaky_stat)

    scanner = agent_scanner.LocalAgentScanner(
        claude_projects_dir=tmp_path / "claude_empty",
        codex_sessions_dir=codex_dir,
        t3_providers_dir=tmp_path / "t3_empty",
    )

    res = scanner.get_max_tracker_20w(now=now_ts, use_cache=True)
    assert res["codex"]["days"][-1] == [63, 1]
    assert str(file_ok) in scanner._codex_peak_cache
    assert str(file_vanished) not in scanner._codex_peak_cache
