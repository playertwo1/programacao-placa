import json
import sys
import threading
import urllib.request
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import tokenserver


SAMPLE_KEY_1 = "9f2a8b1c4d7e0123456789abcdef0123456789abcdef0123456789abcdef7c4e"
SAMPLE_KEY_2 = "abcd111122223333444455556666777788889999aaaabbbbccccddddeeee1234"


def test_pairing_key_store_unconfigured_returns_none_hint(tmp_path: Path, monkeypatch) -> None:
    monkeypatch.delenv(tokenserver.PAIRING_KEY_ENV, raising=False)
    monkeypatch.delenv(tokenserver.PAIRING_KEY_FILE_ENV, raising=False)

    missing_file = tmp_path / "pairing.json"
    store = tokenserver.PairingKeyStore(key_file=missing_file)
    status = store.get_status()

    assert status["configured"] is False
    assert status["source"] == "none"
    assert status["key_hint"] is None


def test_pairing_key_store_configured_returns_hint_and_hot_reloads(tmp_path: Path, monkeypatch) -> None:
    monkeypatch.delenv(tokenserver.PAIRING_KEY_ENV, raising=False)
    monkeypatch.delenv(tokenserver.PAIRING_KEY_FILE_ENV, raising=False)

    pairing_file = tmp_path / "pairing.json"
    pairing_file.write_text(json.dumps({"k": SAMPLE_KEY_1}), encoding="utf-8")

    store = tokenserver.PairingKeyStore(key_file=pairing_file)
    status = store.get_status()

    assert status["configured"] is True
    assert status["key_hint"] == "9f2a...7c4e"
    assert SAMPLE_KEY_1 not in json.dumps(status)

    # Simulate Tray saving a new key atomically
    tmp_file = tmp_path / "pairing.json.tmp"
    tmp_file.write_text(json.dumps({"k": SAMPLE_KEY_2}) + " ", encoding="utf-8")
    tmp_file.replace(pairing_file)

    reloaded = store.get_status()
    assert reloaded["configured"] is True
    assert reloaded["key_hint"] == "abcd...1234"
    assert SAMPLE_KEY_2 not in json.dumps(reloaded)


def test_api_ping_exposes_key_hint_without_leaking_full_key(tmp_path: Path, monkeypatch) -> None:
    monkeypatch.delenv(tokenserver.PAIRING_KEY_ENV, raising=False)
    monkeypatch.delenv(tokenserver.PAIRING_KEY_FILE_ENV, raising=False)

    pairing_file = tmp_path / "pairing.json"
    pairing_file.write_text(json.dumps({"k": SAMPLE_KEY_1}), encoding="utf-8")

    handler_cls = tokenserver.make_handler(
        tokenserver.AgentState(),
        pairing_key_file=pairing_file,
    )
    server = tokenserver.ThreadingHTTPServer(("127.0.0.1", 0), handler_cls)
    port = server.server_address[1]
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        with urllib.request.urlopen(f"http://127.0.0.1:{port}/api/ping", timeout=3) as resp:
            raw = resp.read().decode("utf-8")
            assert resp.status == 200

        assert SAMPLE_KEY_1 not in raw
        payload = json.loads(raw)
        assert payload["ok"] is True
        assert payload["service"] == "lumen-bridge"
        assert payload["pairing"]["configured"] is True
        assert payload["pairing"]["key_hint"] == "9f2a...7c4e"
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)
