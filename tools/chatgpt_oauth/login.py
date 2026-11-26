"""Login na assinatura do ChatGPT para a placa (D14).

Abre o navegador no login da OpenAI (mesmo fluxo PKCE que a Segunda Mente usa)
e grava os tokens em tools/chatgpt_oauth/auth.json, que está fora do git.

É um login separado do Codex do PC: o token de renovação gira a cada uso, então
a placa não pode compartilhar o mesmo login do Codex.

Uso:  python tools/chatgpt_oauth/login.py
"""
import base64
import hashlib
import http.server
import json
import pathlib
import secrets
import sys
import threading
import time
import urllib.parse
import webbrowser

import requests

CLIENT_ID = "app_EMoamEEZ73f0CkXaXp7hrann"
ISSUER = "https://auth.openai.com"
PORT = 1455
REDIRECT_URI = f"http://localhost:{PORT}/auth/callback"
AUTH_FILE = pathlib.Path(__file__).with_name("auth.json")


def b64url(data: bytes) -> str:
    return base64.urlsafe_b64encode(data).rstrip(b"=").decode()


def jwt_payload(token: str) -> dict:
    part = token.split(".")[1]
    return json.loads(base64.urlsafe_b64decode(part + "=" * (-len(part) % 4)))


def account_id_from(tokens: dict) -> str | None:
    for key in ("id_token", "access_token"):
        tok = tokens.get(key)
        if not tok:
            continue
        try:
            p = jwt_payload(tok)
        except Exception:
            continue
        acc = p.get("chatgpt_account_id") or p.get("https://api.openai.com/auth", {}).get("chatgpt_account_id")
        if acc:
            return acc
    return None


def main() -> int:
    state = secrets.token_urlsafe(32)
    verifier = secrets.token_urlsafe(64)
    challenge = b64url(hashlib.sha256(verifier.encode()).digest())
    url = f"{ISSUER}/oauth/authorize?" + urllib.parse.urlencode({
        "response_type": "code",
        "client_id": CLIENT_ID,
        "redirect_uri": REDIRECT_URI,
        "scope": "openid profile email offline_access",
        "code_challenge": challenge,
        "code_challenge_method": "S256",
        "id_token_add_organizations": "true",
        "codex_cli_simplified_flow": "true",
        "state": state,
    })

    result: dict = {}
    done = threading.Event()

    class Handler(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            q = urllib.parse.parse_qs(urllib.parse.urlparse(self.path).query)
            if q.get("state", [None])[0] != state:
                msg = "Estado inválido. Rode o login de novo."
            elif "error" in q:
                result["error"] = q["error"][0]
                msg = "Login recusado: " + q["error"][0]
            elif "code" in q:
                result["code"] = q["code"][0]
                msg = "Login feito. Pode fechar esta aba."
            else:
                msg = "Sem código na resposta."
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.end_headers()
            self.wfile.write(f"<html><body><h2>{msg}</h2></body></html>".encode())
            done.set()

        def log_message(self, *a):
            pass

    try:
        server = http.server.HTTPServer(("127.0.0.1", PORT), Handler)
    except OSError:
        print(f"A porta {PORT} está em uso (o login do Codex está aberto?). Feche e tente de novo.")
        return 1
    threading.Thread(target=server.serve_forever, daemon=True).start()
    print("Abrindo o navegador para o login do ChatGPT...")
    webbrowser.open(url)
    if not done.wait(300):
        print("Tempo esgotado (5 min).")
        return 1
    server.shutdown()
    if "code" not in result:
        print("Login não concluído:", result.get("error", "sem código"))
        return 1

    r = requests.post(f"{ISSUER}/oauth/token", data={
        "grant_type": "authorization_code",
        "code": result["code"],
        "redirect_uri": REDIRECT_URI,
        "client_id": CLIENT_ID,
        "code_verifier": verifier,
    }, timeout=30)
    if r.status_code != 200:
        print("Falha ao trocar o código pelo token: HTTP", r.status_code)
        return 1
    tokens = r.json()
    data = {
        "access_token": tokens["access_token"],
        "refresh_token": tokens.get("refresh_token"),
        "id_token": tokens.get("id_token"),
        "account_id": account_id_from(tokens),
        "expires_at": int(time.time()) + int(tokens.get("expires_in", 3600)),
    }
    AUTH_FILE.write_text(json.dumps(data, indent=2))
    print(f"Tokens gravados em {AUTH_FILE} (fora do git).")
    print("Conta encontrada:", "sim" if data["account_id"] else "não")
    print("Validade do token de acesso: %.1f dias" % ((data["expires_at"] - time.time()) / 86400))
    return 0


if __name__ == "__main__":
    sys.exit(main())
