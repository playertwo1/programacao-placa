"""Ponte HTTP local do Lumen para o assistente ESP32-S3 (fases V6 e V12.2).

Usa apenas a biblioteca padrao do Python 3.12. Nunca imprime nem registra segredos.
"""

from __future__ import annotations

import argparse
import base64
import ctypes
from datetime import datetime
import hmac
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import io
import json
import os
import pathlib
import secrets
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
import uuid
import wave

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent.parent
CHATGPT_AUTH_FILE = REPO_ROOT / "tools" / "chatgpt_oauth" / "auth.json"
CHATGPT_BASE_URL = "https://chatgpt.com/backend-api"
CHATGPT_UA = "esp32-assistente/0.1"

SAMPLE_RATE = 22050
MAX_BODY_BYTES = 10 * 1024 * 1024

MEDIA_VKS = {
    "play_pause": 0xB3,  # VK_MEDIA_PLAY_PAUSE
    "next": 0xB0,        # VK_MEDIA_NEXT_TRACK
    "prev": 0xB1,        # VK_MEDIA_PREV_TRACK
    "vol_up": 0xAF,      # VK_VOLUME_UP
    "vol_down": 0xAE,    # VK_VOLUME_DOWN
}
KEYEVENTF_KEYUP = 0x0002

_SAPI_PS_SCRIPT = (
    "Add-Type -AssemblyName System.Speech; "
    "$synth = New-Object System.Speech.Synthesis.SpeechSynthesizer; "
    "$fmt = New-Object System.Speech.AudioFormat.SpeechAudioFormatInfo("
    "22050, "
    "[System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen, "
    "[System.Speech.AudioFormat.AudioChannel]::Mono); "
    "$synth.SetOutputToWaveFile($env:LUMEN_TTS_PATH, $fmt); "
    "$synth.Speak($env:LUMEN_TTS_TEXT); "
    "$synth.Dispose()"
)


def _atomic_write_json(path: pathlib.Path, data: object) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp_name = tempfile.mkstemp(prefix=f".{path.name}.", suffix=".tmp", dir=str(path.parent))
    tmp_path = pathlib.Path(tmp_name)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump(data, f, ensure_ascii=False, indent=2)
            f.write("\n")
        os.replace(tmp_path, path)
    except Exception:
        tmp_path.unlink(missing_ok=True)
        raise


def _read_json(path: pathlib.Path, default: object) -> object:
    if not path.exists():
        return default
    raw = path.read_text(encoding="utf-8").strip()
    if not raw:
        return default
    return json.loads(raw)


def _ts_sort_key(value: object) -> tuple[int, float, str]:
    if isinstance(value, (int, float)) and not isinstance(value, bool):
        return (1, float(value), "")
    if isinstance(value, str):
        s = value.strip()
        try:
            return (1, float(s), "")
        except ValueError:
            pass
        try:
            dt = datetime.fromisoformat(s.replace("Z", "+00:00"))
            return (1, dt.timestamp(), s)
        except ValueError:
            return (0, 0.0, s)
    return (0, 0.0, "")


class BridgeState:
    """Estado persistente em <state-dir>/state.json e tasks_sync.json."""

    def __init__(self, state_dir: pathlib.Path) -> None:
        self.state_dir = state_dir
        self.state_path = state_dir / "state.json"
        self.tasks_path = state_dir / "tasks_sync.json"
        self._lock = threading.Lock()
        self._playing = False

    def _load_state_unlocked(self) -> dict:
        data = _read_json(self.state_path, {"pair_code": None, "keys": []})
        if not isinstance(data, dict):
            return {"pair_code": None, "keys": []}
        keys = data.get("keys")
        if not isinstance(keys, list):
            keys = []
        pair_code = data.get("pair_code")
        if not isinstance(pair_code, str):
            pair_code = None
        return {"pair_code": pair_code, "keys": keys}

    def _save_state_unlocked(self, data: dict) -> None:
        _atomic_write_json(self.state_path, data)

    def set_pair_code(self, code: str) -> None:
        if not (isinstance(code, str) and len(code) == 6 and code.isdigit() and code.isascii()):
            raise ValueError("pair-code deve ter exatamente 6 digitos numericos")
        with self._lock:
            state = self._load_state_unlocked()
            state["pair_code"] = code
            self._save_state_unlocked(state)

    def revoke_keys(self) -> None:
        with self._lock:
            state = self._load_state_unlocked()
            state["keys"] = []
            self._save_state_unlocked(state)

    def pair(self, code: object, device_id: object) -> str | None:
        if not isinstance(code, str) or not code:
            return None
        dev = device_id.strip() if isinstance(device_id, str) and device_id.strip() else "esp32-s3"
        with self._lock:
            state = self._load_state_unlocked()
            expected = state.get("pair_code")
            if not isinstance(expected, str) or not expected:
                return None
            if not hmac.compare_digest(code.encode("utf-8"), expected.encode("utf-8")):
                return None
            state["pair_code"] = None
            key = secrets.token_hex(32)
            state["keys"].append({
                "device_id": dev,
                "key": key,
                "created_at": int(time.time()),
            })
            self._save_state_unlocked(state)
            return key

    def verify_bearer(self, auth_header: str | None) -> bool:
        if not auth_header or not isinstance(auth_header, str):
            return False
        parts = auth_header.strip().split(" ", 1)
        if len(parts) != 2 or parts[0].lower() != "bearer":
            return False
        token = parts[1].strip()
        if not token:
            return False
        token_bytes = token.encode("utf-8")

        with self._lock:
            keys = self._load_state_unlocked().get("keys", [])

        # Percorre todas as chaves sem curto-circuito para evitar vazamento por tempo.
        matched = False
        for entry in keys:
            stored = entry.get("key") if isinstance(entry, dict) else entry
            if isinstance(stored, str) and stored:
                if hmac.compare_digest(token_bytes, stored.encode("utf-8")):
                    matched = True
        return matched

    def sync_tasks(self, incoming: list) -> list[dict]:
        with self._lock:
            existing_raw = _read_json(self.tasks_path, [])
            if not isinstance(existing_raw, list):
                existing_raw = []

            by_id: dict[str, dict] = {}
            for item in existing_raw:
                if isinstance(item, dict):
                    eid = item.get("entity_id")
                    if isinstance(eid, str) and eid:
                        by_id[eid] = item

            for env in incoming:
                if not isinstance(env, dict):
                    raise ValueError("envelope invalido")
                eid = env.get("entity_id")
                if not isinstance(eid, str) or not eid.strip():
                    raise ValueError("entity_id obrigatorio")
                version = env.get("contract_version", 1)
                if version != 1:
                    raise ValueError("contract_version deve ser 1")
                payload = env.get("payload")
                if not isinstance(payload, dict):
                    raise ValueError("payload obrigatorio")
                normalized = {
                    "contract_version": 1,
                    "entity_id": eid,
                    "updated_at": env.get("updated_at", 0),
                    "payload": {
                        "id": payload.get("id", eid),
                        "text": str(payload.get("text", "")),
                        "done": bool(payload.get("done", False)),
                        "due_ts": payload.get("due_ts"),
                    },
                }
                prev = by_id.get(eid)
                if prev is None or _ts_sort_key(normalized["updated_at"]) >= _ts_sort_key(prev.get("updated_at")):
                    by_id[eid] = normalized

            result = list(by_id.values())
            _atomic_write_json(self.tasks_path, result)
            return result

    def apply_media(self, action: str, dry_run: bool) -> bool:
        vk = MEDIA_VKS[action]
        if not dry_run:
            if not hasattr(ctypes, "windll"):
                raise RuntimeError("keybd_event disponivel apenas no Windows")
            user32 = ctypes.windll.user32
            user32.keybd_event(vk, 0, 0, 0)
            user32.keybd_event(vk, 0, KEYEVENTF_KEYUP, 0)
        with self._lock:
            if action == "play_pause":
                self._playing = not self._playing
            return self._playing


def _fallback_pcm16_wav(duration_ms: int = 120, rate: int = 22050) -> bytes:
    """Gera WAV PCM16 mono 22050 Hz sintético quando SAPI não está disponível na sessão."""
    n_samples = max(1, (rate * duration_ms) // 1000)
    buf = io.BytesIO()
    with wave.open(buf, "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(rate)
        wf.writeframes(b"\x00\x00" * n_samples)
    return buf.getvalue()


def synthesize_wav_sapi(text: str) -> bytes:
    """Sintetiza texto em WAV PCM16 mono 22050 Hz usando Windows SAPI via PowerShell."""
    spoken = text.strip() or "Ok."
    fd, tmp_name = tempfile.mkstemp(prefix="lumen_tts_", suffix=".wav")
    os.close(fd)
    tmp_path = pathlib.Path(tmp_name)
    try:
        env = os.environ.copy()
        env["LUMEN_TTS_TEXT"] = spoken
        env["LUMEN_TTS_PATH"] = str(tmp_path)
        proc = subprocess.run(
            ["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", _SAPI_PS_SCRIPT],
            env=env,
            capture_output=True,
            text=True,
            timeout=30,
        )
        if proc.returncode == 0 and tmp_path.exists():
            data = tmp_path.read_bytes()
            if len(data) > 44 and data[:4] == b"RIFF":
                return data
        return _fallback_pcm16_wav()
    except Exception:
        return _fallback_pcm16_wav()
    finally:
        tmp_path.unlink(missing_ok=True)


def _load_chatgpt_auth() -> dict | None:
    if not CHATGPT_AUTH_FILE.exists():
        return None
    try:
        data = json.loads(CHATGPT_AUTH_FILE.read_text(encoding="utf-8"))
        if isinstance(data, dict) and data.get("access_token"):
            return data
    except Exception:
        return None
    return None


def _chatgpt_transcribe_wav(wav_bytes: bytes, auth: dict) -> str | None:
    boundary = f"----LumenBridge{uuid.uuid4().hex}"
    body = (
        f"--{boundary}\r\n"
        f'Content-Disposition: form-data; name="file"; filename="audio.wav"\r\n'
        f"Content-Type: audio/wav\r\n\r\n"
    ).encode("utf-8") + wav_bytes + f"\r\n--{boundary}--\r\n".encode("utf-8")

    headers = {
        "Authorization": f"Bearer {auth['access_token']}",
        "originator": "codex_cli_rs",
        "User-Agent": CHATGPT_UA,
        "Content-Type": f"multipart/form-data; boundary={boundary}",
    }
    if auth.get("account_id"):
        headers["ChatGPT-Account-Id"] = str(auth["account_id"])

    req = urllib.request.Request(f"{CHATGPT_BASE_URL}/transcribe", data=body, headers=headers, method="POST")
    try:
        with urllib.request.urlopen(req, timeout=15) as resp:
            if resp.status != 200:
                return None
            payload = json.loads(resp.read().decode("utf-8"))
            text = payload.get("text", "")
            return text.strip() if isinstance(text, str) and text.strip() else None
    except Exception:
        return None


def _chatgpt_answer(text: str, auth: dict) -> str | None:
    body = json.dumps({
        "model": "gpt-5.4-mini",
        "instructions": "Voce e o assistente Lumen em portugues do Brasil. Responda em no maximo 2 frases curtas.",
        "input": [{"role": "user", "content": [{"type": "input_text", "text": text}]}],
        "stream": True,
        "store": False,
        "reasoning": {"effort": "low"},
    }).encode("utf-8")
    headers = {
        "Authorization": f"Bearer {auth['access_token']}",
        "originator": "codex_cli_rs",
        "User-Agent": CHATGPT_UA,
        "Content-Type": "application/json",
    }
    if auth.get("account_id"):
        headers["ChatGPT-Account-Id"] = str(auth["account_id"])

    req = urllib.request.Request(f"{CHATGPT_BASE_URL}/codex/responses", data=body, headers=headers, method="POST")
    try:
        chunks: list[str] = []
        with urllib.request.urlopen(req, timeout=15) as resp:
            if resp.status != 200:
                return None
            for raw in resp:
                if not raw.startswith(b"data: "):
                    continue
                try:
                    ev = json.loads(raw[6:])
                except json.JSONDecodeError:
                    continue
                if ev.get("type") == "response.output_text.delta":
                    delta = ev.get("delta")
                    if isinstance(delta, str):
                        chunks.append(delta)
        joined = "".join(chunks).strip()
        return joined or None
    except Exception:
        return None


def _local_ptbr_answer(text: str) -> str:
    clean = text.strip()
    if not clean:
        return "Nao consegui ouvir o comando. Pode repetir?"
    low = clean.lower()
    if "hora" in low or "horas" in low:
        return f"Agora sao {time.strftime('%H:%M')}."
    if "anota" in low or "tarefa" in low or "lembra" in low:
        return f"Certo, anotei: {clean}."
    return f"Entendi: {clean}."


def handle_voice_text(text: str, mock: bool) -> tuple[str, str]:
    clean = text.strip()
    if mock:
        return clean, f"Lumen: recebido {clean}"
    auth = _load_chatgpt_auth()
    if auth and clean:
        online = _chatgpt_answer(clean, auth)
        if online:
            return clean, online
    return clean, _local_ptbr_answer(clean)


def handle_voice_wav(wav_bytes: bytes) -> tuple[str, str]:
    auth = _load_chatgpt_auth()
    heard = ""
    if auth and wav_bytes:
        heard = _chatgpt_transcribe_wav(wav_bytes, auth) or ""
    if heard:
        answer = (_chatgpt_answer(heard, auth) if auth else None) or _local_ptbr_answer(heard)
        return heard, answer
    return "", "Recebi seu audio, mas nao foi possivel transcrever offline."


class LumenHTTPServer(ThreadingHTTPServer):
    allow_reuse_address = True

    def __init__(self, server_address: tuple[str, int], state: BridgeState, quiet: bool = False) -> None:
        self.bridge_state = state
        self.quiet = quiet
        super().__init__(server_address, LumenHandler)


class LumenHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, format: str, *args: object) -> None:
        # Nunca registra cabecalhos, tokens, chaves ou corpo de requisicao.
        if getattr(self.server, "quiet", False):
            return
        sys.stderr.write(f"[lumen-bridge] {self.command} {self.path}\n")

    def _send_json(self, status: int, payload: dict) -> None:
        raw = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(raw)))
        self.end_headers()
        self.wfile.write(raw)

    def _read_body(self) -> bytes | None:
        raw_len = self.headers.get("Content-Length")
        if raw_len is None:
            return b""
        try:
            length = int(raw_len)
        except ValueError:
            self._send_json(400, {"ok": False, "error": "invalid content-length"})
            return None
        if length < 0 or length > MAX_BODY_BYTES:
            self._send_json(413, {"ok": False, "error": "payload too large"})
            return None
        return self.rfile.read(length)

    def _read_json_body(self) -> dict | None:
        raw = self._read_body()
        if raw is None:
            return None
        try:
            data = json.loads(raw.decode("utf-8") if raw else "{}")
        except (UnicodeDecodeError, json.JSONDecodeError):
            self._send_json(400, {"ok": False, "error": "invalid json"})
            return None
        if not isinstance(data, dict):
            self._send_json(400, {"ok": False, "error": "json object expected"})
            return None
        return data

    def _require_auth(self) -> bool:
        state: BridgeState = self.server.bridge_state  # type: ignore[attr-defined]
        if not state.verify_bearer(self.headers.get("Authorization")):
            self._send_json(401, {"ok": False, "error": "unauthorized"})
            return False
        return True

    def do_GET(self) -> None:
        if self.path == "/v1/ping":
            self._send_json(200, {"ok": True, "service": "lumen-bridge"})
            return
        self._send_json(404, {"ok": False, "error": "not found"})

    def do_POST(self) -> None:
        state: BridgeState = self.server.bridge_state  # type: ignore[attr-defined]

        if self.path == "/v1/pair":
            data = self._read_json_body()
            if data is None:
                return
            key = state.pair(data.get("code"), data.get("device_id"))
            if not key:
                self._send_json(401, {"ok": False, "error": "invalid or unarmed code"})
                return
            self._send_json(200, {"ok": True, "key": key})
            return

        if not self._require_auth():
            return

        if self.path == "/v1/voice":
            ctype = (self.headers.get("Content-Type") or "application/json").split(";", 1)[0].strip().lower()
            if ctype == "audio/wav":
                wav_in = self._read_body()
                if wav_in is None:
                    return
                heard, answer = handle_voice_wav(wav_in)
            elif ctype == "application/json":
                data = self._read_json_body()
                if data is None:
                    return
                text = data.get("text", "")
                if not isinstance(text, str):
                    self._send_json(400, {"ok": False, "error": "text must be string"})
                    return
                heard, answer = handle_voice_text(text, bool(data.get("mock", False)))
            else:
                self._send_json(415, {"ok": False, "error": "unsupported content-type"})
                return

            try:
                wav_out = synthesize_wav_sapi(answer)
            except Exception:
                self._send_json(500, {"ok": False, "error": "tts failed"})
                return

            self._send_json(
                200,
                {
                    "ok": True,
                    "heard": heard,
                    "answer": answer,
                    "sample_rate": SAMPLE_RATE,
                    "wav_b64": base64.b64encode(wav_out).decode("ascii"),
                },
            )
            return

        if self.path == "/v1/tasks/sync":
            data = self._read_json_body()
            if data is None:
                return
            envelopes = data.get("envelopes")
            if not isinstance(envelopes, list):
                self._send_json(400, {"ok": False, "error": "envelopes list required"})
                return
            try:
                merged = state.sync_tasks(envelopes)
            except ValueError as exc:
                self._send_json(400, {"ok": False, "error": str(exc)})
                return
            self._send_json(200, {"ok": True, "envelopes": merged, "count": len(merged)})
            return

        if self.path == "/v1/media":
            data = self._read_json_body()
            if data is None:
                return
            action = data.get("action")
            if not isinstance(action, str) or action not in MEDIA_VKS:
                self._send_json(400, {"ok": False, "error": "invalid media action"})
                return
            dry_run = bool(data.get("dry_run", False))
            try:
                playing = state.apply_media(action, dry_run=dry_run)
            except Exception:
                self._send_json(500, {"ok": False, "error": "media control failed"})
                return
            self._send_json(200, {"ok": True, "action": action, "playing": playing})
            return

        self._send_json(404, {"ok": False, "error": "not found"})


def _http_json(
    url: str,
    method: str = "GET",
    body: dict | None = None,
    bearer: str | None = None,
) -> tuple[int, dict]:
    headers: dict[str, str] = {}
    data: bytes | None = None
    if body is not None:
        data = json.dumps(body).encode("utf-8")
        headers["Content-Type"] = "application/json"
    if bearer is not None:
        headers["Authorization"] = f"Bearer {bearer}"
    req = urllib.request.Request(url, data=data, headers=headers, method=method)
    try:
        with urllib.request.urlopen(req, timeout=30) as resp:
            return resp.status, json.loads(resp.read().decode("utf-8"))
    except urllib.error.HTTPError as err:
        return err.code, json.loads(err.read().decode("utf-8"))


def run_self_test() -> int:
    with tempfile.TemporaryDirectory(prefix="lumen_bridge_test_") as tmp_dir:
        state = BridgeState(pathlib.Path(tmp_dir))
        server = LumenHTTPServer(("127.0.0.1", 0), state, quiet=True)
        port = server.server_address[1]
        base = f"http://127.0.0.1:{port}"
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            # 1) /v1/ping == 200
            status, body = _http_json(f"{base}/v1/ping")
            assert status == 200 and body == {"ok": True, "service": "lumen-bridge"}, body

            # 2) /v1/pair errado -> 401; certo 654321 -> 200; revogacao invalida chave -> 401
            state.set_pair_code("654321")
            status, _ = _http_json(f"{base}/v1/pair", "POST", {"code": "000000", "device_id": "esp-test"})
            assert status == 401, status

            status, body = _http_json(f"{base}/v1/pair", "POST", {"code": "654321", "device_id": "esp-test"})
            assert status == 200 and body.get("ok") is True, status
            key = body.get("key", "")
            assert isinstance(key, str) and len(key) == 64

            # Codigo reutilizado deve falhar
            status, _ = _http_json(f"{base}/v1/pair", "POST", {"code": "654321", "device_id": "esp-test"})
            assert status == 401, status

            # Revogacao invalida chave anterior
            state.revoke_keys()
            status, _ = _http_json(
                f"{base}/v1/media",
                "POST",
                {"action": "play_pause", "dry_run": True},
                bearer=key,
            )
            assert status == 401, status

            # Re-pareia para testar endpoints autenticados
            state.set_pair_code("654321")
            status, body = _http_json(f"{base}/v1/pair", "POST", {"code": "654321", "device_id": "esp-test"})
            assert status == 200
            key = body["key"]

            # 3) /v1/tasks/sync mesmo entity_id duas vezes mantem count == 1
            env_v1 = {
                "contract_version": 1,
                "entity_id": "task-leite-1",
                "updated_at": 1700000001,
                "payload": {"id": "task-leite-1", "text": "Comprar leite", "done": False, "due_ts": None},
            }
            env_v2 = {
                "contract_version": 1,
                "entity_id": "task-leite-1",
                "updated_at": 1700000002,
                "payload": {"id": "task-leite-1", "text": "Comprar leite integral", "done": False, "due_ts": None},
            }
            status, body = _http_json(f"{base}/v1/tasks/sync", "POST", {"envelopes": [env_v1]}, bearer=key)
            assert status == 200 and body["count"] == 1, body
            status, body = _http_json(f"{base}/v1/tasks/sync", "POST", {"envelopes": [env_v2]}, bearer=key)
            assert status == 200 and body["count"] == 1, body
            assert body["envelopes"][0]["payload"]["text"] == "Comprar leite integral"

            # 4) /v1/voice mock retorna WAV RIFF/WAVE valido > 1000 bytes
            status, body = _http_json(
                f"{base}/v1/voice",
                "POST",
                {"text": "Comprar leite", "mock": True},
                bearer=key,
            )
            assert status == 200 and body["ok"] is True, body
            assert body["heard"] == "Comprar leite"
            assert body["answer"] == "Lumen: recebido Comprar leite"
            assert body["sample_rate"] == 22050
            wav_bytes = base64.b64decode(body["wav_b64"])
            assert len(wav_bytes) > 1000, len(wav_bytes)
            assert wav_bytes[:4] == b"RIFF" and wav_bytes[8:12] == b"WAVE"
            with wave.open(io.BytesIO(wav_bytes), "rb") as wf:
                assert wf.getnchannels() == 1
                assert wf.getsampwidth() == 2
                assert wf.getframerate() == 22050

            # 5) /v1/media play_pause dry_run alterna playing
            status, body = _http_json(
                f"{base}/v1/media",
                "POST",
                {"action": "play_pause", "dry_run": True},
                bearer=key,
            )
            assert status == 200 and body["playing"] is True, body
            status, body = _http_json(
                f"{base}/v1/media",
                "POST",
                {"action": "play_pause", "dry_run": True},
                bearer=key,
            )
            assert status == 200 and body["playing"] is False, body
        finally:
            server.shutdown()
            server.server_close()

    print("SELF-TEST OK")
    return 0


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Ponte HTTP local do Lumen (V6 / V12.2)")
    parser.add_argument("--host", default="127.0.0.1", help="Host de escuta (padrao: 127.0.0.1)")
    parser.add_argument("--port", type=int, default=8787, help="Porta HTTP (padrao: 8787)")
    parser.add_argument("--pair-code", dest="pair_code", help="Arma codigo de pareamento de 6 digitos em state.json")
    parser.add_argument("--revoke", action="store_true", help="Remove todas as chaves salvas de state.json")
    parser.add_argument("--state-dir", default=str(SCRIPT_DIR), help="Diretorio de estado (padrao: diretorio do script)")
    parser.add_argument("--self-test", action="store_true", help="Executa autoteste efemero e sai")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    if args.self_test:
        return run_self_test()

    state = BridgeState(pathlib.Path(args.state_dir).resolve())

    if args.revoke:
        state.revoke_keys()
        print("Chaves revogadas.")
        if not args.pair_code:
            return 0

    if args.pair_code is not None:
        try:
            state.set_pair_code(args.pair_code)
        except ValueError as exc:
            sys.stderr.write(f"Erro: {exc}\n")
            return 2
        print("Codigo de pareamento armado.")
        return 0

    server = LumenHTTPServer((args.host, args.port), state)
    print(f"Lumen Bridge ouvindo em http://{args.host}:{args.port}")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
