"""Prova da V0 no PC: o que a assinatura do ChatGPT oferece para a placa (D14).

Testa, com o token de login.py:
  1. fala -> texto  (/backend-api/transcribe) com um WAV
  2. texto -> resposta em texto  (/backend-api/codex/responses), medindo o tempo
  3. se alguma porta devolve voz (resposta em áudio)

Não imprime tokens. Uso:
  python tools/chatgpt_oauth/probe.py caminho/para/fala.wav [--model NOME]
"""
import argparse
import base64
import json
import pathlib
import sys
import time

import requests

HERE = pathlib.Path(__file__).parent
AUTH_FILE = HERE / "auth.json"
CLIENT_ID = "app_EMoamEEZ73f0CkXaXp7hrann"
BASE = "https://chatgpt.com/backend-api"
UA = "esp32-assistente/0.1"


def load_auth() -> dict:
    if not AUTH_FILE.exists():
        sys.exit("Rode antes: python tools/chatgpt_oauth/login.py")
    auth = json.loads(AUTH_FILE.read_text())
    if auth["expires_at"] - time.time() < 300 and auth.get("refresh_token"):
        r = requests.post("https://auth.openai.com/oauth/token", data={
            "grant_type": "refresh_token",
            "refresh_token": auth["refresh_token"],
            "client_id": CLIENT_ID,
        }, timeout=30)
        r.raise_for_status()
        t = r.json()
        auth["access_token"] = t["access_token"]
        auth["refresh_token"] = t.get("refresh_token", auth["refresh_token"])
        auth["expires_at"] = int(time.time()) + int(t.get("expires_in", 3600))
        AUTH_FILE.write_text(json.dumps(auth, indent=2))
        print("(token renovado)")
    return auth


def headers(auth: dict, json_body: bool = True) -> dict:
    h = {"Authorization": f"Bearer {auth['access_token']}", "originator": "codex_cli_rs", "User-Agent": UA}
    if auth.get("account_id"):
        h["ChatGPT-Account-Id"] = auth["account_id"]
    if json_body:
        h["Content-Type"] = "application/json"
    return h


def transcribe(auth: dict, wav: pathlib.Path) -> str | None:
    t0 = time.time()
    r = requests.post(f"{BASE}/transcribe", headers=headers(auth, False),
                      files={"file": ("audio.wav", wav.read_bytes(), "audio/wav")}, timeout=60)
    dt = time.time() - t0
    print(f"[1] transcrição: HTTP {r.status_code} em {dt:.2f} s")
    if r.status_code != 200:
        print("    ", r.text[:300])
        return None
    text = json.loads(r.content.decode("utf-8")).get("text", "").strip()
    print("    texto:", text)
    return text


def list_models(auth: dict) -> list[str]:
    r = requests.get(f"{BASE}/codex/models", params={"client_version": "1.0.0"}, headers=headers(auth), timeout=30)
    print(f"[2a] modelos disponíveis: HTTP {r.status_code}")
    if r.status_code != 200:
        return []
    try:
        models = [m.get("slug") or m.get("id") for m in r.json().get("models", [])]
    except Exception:
        models = []
    print("    ", ", ".join(m for m in models if m))
    return [m for m in models if m]


def respond(auth: dict, model: str, text: str, want_audio: bool = False) -> None:
    body = {
        "model": model,
        "instructions": "Você é um assistente de voz em português do Brasil. Responda em no máximo 2 frases curtas.",
        "input": [{"role": "user", "content": [{"type": "input_text", "text": text}]}],
        "stream": True,
        "store": False,
        "reasoning": {"effort": "low"},
    }
    if want_audio:
        body["modalities"] = ["text", "audio"]
        body["audio"] = {"voice": "alloy", "format": "pcm16"}
    t0 = time.time()
    first = None
    out, audio_bytes, kinds = [], 0, set()
    with requests.post(f"{BASE}/codex/responses", headers=headers(auth), json=body, stream=True, timeout=120) as r:
        label = "[3] resposta com voz" if want_audio else "[2b] resposta em texto"
        if r.status_code != 200:
            print(f"{label}: HTTP {r.status_code}", r.text[:300])
            return
        for raw in r.iter_lines():
            if not raw.startswith(b"data: "):
                continue
            try:
                ev = json.loads(raw[6:])
            except json.JSONDecodeError:
                continue
            kind = ev.get("type", "")
            kinds.add(kind)
            if kind == "response.output_text.delta":
                first = first or time.time()
                out.append(ev.get("delta", ""))
            elif "audio" in kind and "delta" in kind:
                first = first or time.time()
                audio_bytes += len(base64.b64decode(ev.get("delta", "")))
    total = time.time() - t0
    ttfb = (first - t0) if first else float("nan")
    print(f"{label}: primeiro pedaço em {ttfb:.2f} s, total {total:.2f} s")
    print("    texto:", "".join(out).strip())
    print("    áudio recebido:", f"{audio_bytes} bytes" if audio_bytes else "nenhum")
    print("    tipos de evento:", ", ".join(sorted(k for k in kinds if "audio" in k)) or "(nenhum de áudio)")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("wav", type=pathlib.Path)
    ap.add_argument("--model")
    a = ap.parse_args()
    auth = load_auth()
    text = transcribe(auth, a.wav) or "Que horas são?"
    models = list_models(auth)
    model = a.model or (models[0] if models else None)
    if not model:
        print("Sem modelo: passe --model NOME")
        return 1
    print("    usando modelo:", model)
    respond(auth, model, text)
    respond(auth, model, text, want_audio=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
