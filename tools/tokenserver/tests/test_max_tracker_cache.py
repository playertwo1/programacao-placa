import json
import os
import sys
from datetime import datetime, timedelta
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import agent_scanner


def _write_codex_log(path: Path, pct: float) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    record = {
        "type": "event_msg",
        "payload": {
            "type": "token_count",
            "rate_limits": {
                "primary": {"used_percent": pct},
                "secondary": {"used_percent": max(0.0, pct - 10.0)},
            },
        },
    }
    path.write_text(json.dumps(record) + "\n", encoding="utf-8")


def _append_codex_log(path: Path, pct: float) -> None:
    record = {
        "type": "event_msg",
        "payload": {
            "type": "token_count",
            "rate_limits": {
                "primary": {"used_percent": pct},
            },
        },
    }
    with open(path, "a", encoding="utf-8") as f:
        f.write(json.dumps(record) + "\n")


def _codex_day_dir(root: Path, dt: datetime) -> Path:
    return root / dt.strftime("%Y") / dt.strftime("%m") / dt.strftime("%d")


def _bump_mtime(path: Path, delta_ns: int = 10_000_000) -> None:
    st = path.stat()
    os.utime(path, ns=(st.st_atime_ns, st.st_mtime_ns + delta_ns))


def test_ttl_expiry_skips_past_day_tail_reads_and_picks_up_today_peaks(
    tmp_path: Path,
    monkeypatch,
) -> None:
    claude_dir = tmp_path / "claude"
    codex_dir = tmp_path / "codex"
    now_dt = datetime(2026, 6, 15, 14, 0, 0)
    now_ts = now_dt.timestamp()

    past_days = [now_dt - timedelta(days=offset) for offset in (1, 5, 30)]
    past_files: list[Path] = []
    for i, dt in enumerate(past_days):
        f = _codex_day_dir(codex_dir, dt) / f"session_{i}.jsonl"
        _write_codex_log(f, 40 + i * 15)
        past_files.append(f)

    today_file = _codex_day_dir(codex_dir, now_dt) / "today_a.jsonl"
    _write_codex_log(today_file, 35)

    read_paths: list[str] = []
    orig_read_tail = agent_scanner._read_tail_lines

    def spy_read_tail(path, max_bytes=agent_scanner.TAIL_BYTES, file_size=None):
        read_paths.append(str(path))
        return orig_read_tail(path, max_bytes=max_bytes, file_size=file_size)

    monkeypatch.setattr(agent_scanner, "_read_tail_lines", spy_read_tail)

    scanner = agent_scanner.LocalAgentScanner(
        claude_projects_dir=claude_dir,
        codex_sessions_dir=codex_dir,
        t3_providers_dir=tmp_path / "t3",
    )

    first = scanner.get_max_tracker_20w(now=now_ts)
    assert first["codex"]["days"][-1][0] == 35
    assert first["codex"]["days"][-2][0] == 40
    assert first["codex"]["days"][-6][0] == 55
    assert first["codex"]["days"][-31][0] == 70
    assert len(read_paths) == 4

    # Write a new peak to today's directory and advance past the 60s TTL.
    read_paths.clear()
    today_file_2 = _codex_day_dir(codex_dir, now_dt) / "today_b.jsonl"
    _write_codex_log(today_file_2, 88)

    after_ttl = now_ts + agent_scanner.MAX_TRACKER_CACHE_TTL_SEC + 5.0
    second = scanner.get_max_tracker_20w(now=after_ttl)

    # Zero tail reads on unchanged past-day files and unchanged today_a.jsonl.
    past_set = {str(p) for p in past_files}
    assert past_set.isdisjoint(read_paths)
    assert str(today_file) not in read_paths
    assert read_paths == [str(today_file_2)]

    # Updated today peak and preserved past-day peaks.
    assert second["codex"]["days"][-1][0] == 88
    assert second["codex"]["days"][-2][0] == 40
    assert second["codex"]["days"][-6][0] == 55
    assert second["codex"]["days"][-31][0] == 70

    # Output must match a fresh uncached scanner bit-for-bit.
    fresh = agent_scanner.LocalAgentScanner(
        claude_projects_dir=claude_dir,
        codex_sessions_dir=codex_dir,
        t3_providers_dir=tmp_path / "t3",
    ).get_max_tracker_20w(now=after_ttl)
    assert second == fresh


def test_midnight_rollover_rescans_yesterday_once_before_sealing(
    tmp_path: Path,
    monkeypatch,
) -> None:
    codex_dir = tmp_path / "codex"
    late_night = datetime(2026, 6, 15, 23, 58, 0)
    day1_file = _codex_day_dir(codex_dir, late_night) / "late.jsonl"
    _write_codex_log(day1_file, 42)

    read_paths: list[str] = []
    orig_read_tail = agent_scanner._read_tail_lines

    def spy_read_tail(path, max_bytes=agent_scanner.TAIL_BYTES, file_size=None):
        read_paths.append(str(path))
        return orig_read_tail(path, max_bytes=max_bytes, file_size=file_size)

    monkeypatch.setattr(agent_scanner, "_read_tail_lines", spy_read_tail)

    scanner = agent_scanner.LocalAgentScanner(
        claude_projects_dir=tmp_path / "claude",
        codex_sessions_dir=codex_dir,
        t3_providers_dir=tmp_path / "t3",
    )

    before_midnight = scanner.get_max_tracker_20w(now=late_night.timestamp())
    assert before_midnight["codex"]["days"][-1][0] == 42
    assert "2026-06-15" not in scanner._tracker_sealed_codex_days

    # Late-night append to the existing file (does not change parent directory mtime).
    _append_codex_log(day1_file, 93)
    _bump_mtime(day1_file)

    # First scan after midnight: 2026-06-15 is now yesterday and must be scanned one final time.
    read_paths.clear()
    after_midnight = datetime(2026, 6, 16, 0, 1, 0)
    rollover_res = scanner.get_max_tracker_20w(now=after_midnight.timestamp())
    assert str(day1_file) in read_paths
    assert rollover_res["codex"]["days"][-2][0] == 93
    assert "2026-06-15" in scanner._tracker_sealed_codex_days

    # Next scan after TTL expires: 2026-06-15 is sealed, so zero tail reads occur.
    read_paths.clear()
    later = after_midnight + timedelta(seconds=agent_scanner.MAX_TRACKER_CACHE_TTL_SEC + 5)
    steady_res = scanner.get_max_tracker_20w(now=later.timestamp())
    assert read_paths == []
    assert steady_res["codex"]["days"][-2][0] == 93


def test_backfill_invalidates_sealed_past_day_and_reuses_unchanged_file_cache(
    tmp_path: Path,
    monkeypatch,
) -> None:
    codex_dir = tmp_path / "codex"
    now_dt = datetime(2026, 6, 15, 12, 0, 0)
    old_dt = now_dt - timedelta(days=10)
    old_dir = _codex_day_dir(codex_dir, old_dt)
    existing_file = old_dir / "existing.jsonl"
    _write_codex_log(existing_file, 50)

    read_paths: list[str] = []
    orig_read_tail = agent_scanner._read_tail_lines

    def spy_read_tail(path, max_bytes=agent_scanner.TAIL_BYTES, file_size=None):
        read_paths.append(str(path))
        return orig_read_tail(path, max_bytes=max_bytes, file_size=file_size)

    monkeypatch.setattr(agent_scanner, "_read_tail_lines", spy_read_tail)

    scanner = agent_scanner.LocalAgentScanner(
        claude_projects_dir=tmp_path / "claude",
        codex_sessions_dir=codex_dir,
        t3_providers_dir=tmp_path / "t3",
    )

    first = scanner.get_max_tracker_20w(now=now_dt.timestamp())
    assert first["codex"]["days"][-11][0] == 50

    # Backfill a new file into the sealed past-day directory and ensure dir mtime advances.
    read_paths.clear()
    backfill_file = old_dir / "backfill.jsonl"
    _write_codex_log(backfill_file, 96)
    _bump_mtime(old_dir)

    t2 = now_dt.timestamp() + agent_scanner.MAX_TRACKER_CACHE_TTL_SEC + 5.0
    second = scanner.get_max_tracker_20w(now=t2)

    # Only the new backfill file should be read; existing_file hits the per-file cache.
    assert read_paths == [str(backfill_file)]
    assert second["codex"]["days"][-11][0] == 96

    # Delete the backfill file -> dir mtime changes, deleted file is pruned, peak drops back to 50.
    read_paths.clear()
    backfill_file.unlink()
    _bump_mtime(old_dir, delta_ns=20_000_000)

    t3 = t2 + agent_scanner.MAX_TRACKER_CACHE_TTL_SEC + 5.0
    third = scanner.get_max_tracker_20w(now=t3)
    assert read_paths == []
    assert str(backfill_file) not in scanner._tracker_codex_file_cache
    assert third["codex"]["days"][-11][0] == 50


def test_claude_file_cache_tracks_and_prunes_deleted_files(tmp_path: Path) -> None:
    claude_dir = tmp_path / "claude"
    proj_dir = claude_dir / "proj-a"
    proj_dir.mkdir(parents=True)

    now_dt = datetime(2026, 6, 15, 12, 0, 0)
    now_ts = now_dt.timestamp()

    f1 = proj_dir / "s1.jsonl"
    f2 = proj_dir / "s2.jsonl"
    f1.write_text('{"type": "assistant"}\n', encoding="utf-8")
    f2.write_text('{"type": "assistant"}\n', encoding="utf-8")
    os.utime(f1, (now_ts, now_ts))
    os.utime(f2, (now_ts, now_ts))

    scanner = agent_scanner.LocalAgentScanner(
        claude_projects_dir=claude_dir,
        codex_sessions_dir=tmp_path / "codex",
        t3_providers_dir=tmp_path / "t3",
    )

    res1 = scanner.get_max_tracker_20w(now=now_ts)
    assert res1["claude"]["days"][-1] == [-1, 1]
    assert set(scanner._tracker_claude_file_cache) == {str(f1), str(f2)}

    # Delete f2 and refresh after TTL.
    f2.unlink()
    t2 = now_ts + agent_scanner.MAX_TRACKER_CACHE_TTL_SEC + 5.0
    res2 = scanner.get_max_tracker_20w(now=t2)
    assert res2["claude"]["days"][-1] == [-1, 1]
    assert set(scanner._tracker_claude_file_cache) == {str(f1)}
