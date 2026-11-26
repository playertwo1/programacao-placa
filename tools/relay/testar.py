"""Teste da V1 (D22): o backend do ChatGPT aceita chamadas vindas do Worker na Cloudflare?

Antes: python tools/chatgpt_oauth/login.py (login novo, só para o relay).
Uso:   python tools/relay/testar.py [--vezes 3]

O script:
1. grava o token de renovação de auth.json como segredo do Worker (CHATGPT_REFRESH_TOKEN);
2. mede N vezes a chamada direta do PC (transcrição + primeiro pedaço da resposta);
3. mede N vezes a mesma coisa pelo Worker;
4. apaga auth.json: dali em diante o token de renovação mora só no Worker.

Nenhum token é impresso. A chave e o endereço do Worker ficam em tools/relay/segredo.json (fora do git).
"""
import argparse
import json
import os
import pathlib
import statistics
import subprocess
import sys
import tempfile
import time

import requests

ROOT = pathlib.Path(__file__).resolve().parents[2]
AUTH_FILE = ROOT / "tools" / "chatgpt_oauth" / "auth.json"
SECRET_FILE = ROOT / "tools" / "relay" / "segredo.json"
BASE = "https://chatgpt.com/backend-api"
UA = "esp32-assistente/0.1"
MODEL = "gpt-6-luna"
FRASE = "Anota comprar leite."


def fala_wav() -> bytes:
    """Gera a frase de teste com a voz do Windows, 16 kHz mono (como a placa)."""
    out = pathlib.Path(tempfile.gettempdir()) / "relay_teste.wav"
    ps = (
        "Add-Type -AssemblyName System.Speech;"
        "$s = New-Object System.Speech.Synthesis.SpeechSynthesizer;"
        "$f = New-Object System.Speech.AudioFormat.SpeechAudioFormatInfo(16000, "
        "[System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen, [System.Speech.AudioFormat.AudioChannel]::Mono);"
        f"$s.SetOutputToWaveFile('{out}', $f); $s.Speak('{FRASE}'); $s.Dispose()"
    )
    subprocess.run(["powershell", "-NoProfile", "-Command", ps], check=True)
    return out.read_bytes()


def corpo_resposta(texto: str) -> dict:
    return {
        "model": MODEL,
        "instructions": "Responda em português do Brasil em 1 frase curta.",
        "input": [{"role": "user", "content": [{"type": "input_text", "text": texto}]}],
        "stream": True,
        "store": False,
        "reasoning": {"effort": "low"},
    }


def rodada(url_transcribe: str, url_responses: str, hdr: dict, wav: bytes) -> dict:
    t0 = time.time()
    r = requests.post(url_transcribe, headers=hdr,
                      files={"file": ("audio.wav", wav, "audio/wav")}, timeout=60)
    t1 = time.time()
    if r.status_code != 200:
        return {"erro": f"transcrição HTTP {r.status_code}: {r.text[:200]}"}
    texto = r.json().get("text", "")
    extra = {k: r.headers.get(k) for k in ("X-Relay-Token-Ms", "X-Relay-Upstream-Ms") if r.headers.get(k)}

    h = dict(hdr, **{"Content-Type": "application/json", "Accept": "text/event-stream"})
    t2 = time.time()
    primeiro = None
    resposta = ""
    with requests.post(url_responses, headers=h, json=corpo_resposta(texto or FRASE),
                       stream=True, timeout=60) as s:
        if s.status_code != 200:
            return {"erro": f"resposta HTTP {s.status_code}: {s.text[:200]}"}
        for bruto in s.iter_lines():
            linha = bruto.decode("utf-8", "replace")
            if not linha.startswith("data: "):
                continue
            try:
                ev = json.loads(linha[6:])
            except json.JSONDecodeError:
                continue
            if ev.get("type") == "response.output_text.delta":
                primeiro = primeiro or time.time()
                resposta += ev.get("delta", "")
            elif ev.get("type") in ("response.completed", "response.done", "response.failed", "error"):
                break
    return {
        "ouvido": texto,
        "resposta": resposta.strip(),
        "transcricao_ms": round((t1 - t0) * 1000),
        "primeiro_pedaco_ms": round(((primeiro or time.time()) - t2) * 1000),
        "total_ms": round(((primeiro or time.time()) - t0) * 1000),
        **extra,
    }


def gravar_segredo(nome: str, valor: str) -> None:
    p = subprocess.run(f"npx wrangler secret put {nome}", input=valor.encode(), capture_output=True,
                       shell=True, cwd=ROOT / "relay")
    if p.returncode != 0:
        sys.exit(f"não consegui gravar {nome} no Worker")


def resumo(nome: str, rs: list[dict]) -> None:
    ok = [r for r in rs if "erro" not in r]
    print(f"\n== {nome}: {len(ok)}/{len(rs)} ok")
    for r in rs:
        print("  ", {k: v for k, v in r.items() if k != "resposta"} if "erro" not in r else r["erro"])
    if ok:
        for k in ("transcricao_ms", "primeiro_pedaco_ms", "total_ms"):
            print(f"   mediana {k}: {statistics.median(r[k] for r in ok)}")
        print("   exemplo de resposta:", ok[-1]["resposta"][:120])


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--vezes", type=int, default=3)
    a = ap.parse_args()

    if not AUTH_FILE.exists():
        sys.exit("Rode antes: python tools/chatgpt_oauth/login.py")
    auth = json.loads(AUTH_FILE.read_text())
    seg = json.loads(SECRET_FILE.read_text())

    print("Gravando o token de renovação como segredo do Worker...")
    gravar_segredo("CHATGPT_REFRESH_TOKEN", auth["refresh_token"])

    wav = fala_wav()
    print(f"Áudio de teste: {len(wav)} bytes")

    direto = {"Authorization": f"Bearer {auth['access_token']}", "originator": "codex_cli_rs", "User-Agent": UA}
    if auth.get("account_id"):
        direto["ChatGPT-Account-Id"] = auth["account_id"]
    relay = {"Authorization": f"Bearer {seg['key']}", "User-Agent": UA}

    rs_direto = [rodada(f"{BASE}/transcribe", f"{BASE}/codex/responses", direto, wav) for _ in range(a.vezes)]
    rs_relay = [rodada(f"{seg['url']}/v1/transcribe", f"{seg['url']}/v1/responses", relay, wav)
                for _ in range(a.vezes)]
    resumo("direto do PC", rs_direto)
    resumo("pelo Worker", rs_relay)

    AUTH_FILE.unlink()
    print(f"\n{AUTH_FILE.name} apagado: o token de renovação agora mora só no Worker.")
    return 0 if all("erro" not in r for r in rs_relay) else 1


if __name__ == "__main__":
    sys.exit(main())
