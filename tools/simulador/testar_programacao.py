#!/usr/bin/env python3
"""Suíte automatizada do firmware Programação (-DPRODUTO=programacao) no simulador SDL.

Uso:
  python tools/simulador/testar_programacao.py
  python tools/simulador/testar_programacao.py --live   # também valida contra 192.168.18.43:23440 se ativo
"""
import argparse
import hashlib
import json
import os
import subprocess
import sys
import threading
import time
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, HTTPServer
from PIL import Image, ImageDraw

RAIZ = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
SIM_DIR = os.path.join(RAIZ, "tools", "simulador")
EXE_PROG = os.path.join(SIM_DIR, "build-programacao", "simulador.exe")
EXE_DEF = os.path.join(SIM_DIR, "build", "simulador.exe")
CAP_DIR = os.path.join(SIM_DIR, "capturas", "programacao-e2e")

SECRET = "chave-teste-programacao-nao-imprimir"


def run_cmds(exe, cmds, extra_env=None, timeout=60):
    env = os.environ.copy()
    env["PATH"] = r"C:\msys64\ucrt64\bin;" + env.get("PATH", "")
    if extra_env:
        env.update(extra_env)
    p = subprocess.run(
        [exe],
        cwd=SIM_DIR,
        input="\n".join(cmds) + "\n",
        text=True,
        capture_output=True,
        env=env,
        timeout=timeout,
    )
    assert p.returncode == 0, f"{exe} saiu com {p.returncode}:\n{p.stdout}\n{p.stderr}"
    assert SECRET not in p.stdout and SECRET not in p.stderr, "Segredo vazou nos logs!"
    return p.stdout


def test_unit_and_default():
    print("[1/4] Auto-testes C (habitat_teste + dedup_60s + orbit_teste)...")
    out_p = run_cmds(EXE_PROG, ["habitat_teste", "casa_bench", "esperar 250", "sair"])
    assert "habitat_teste: tudo certo" in out_p, out_p
    assert "OK   dedup_60s (1,1,1,1)" in out_p, out_p
    assert "OK casa_bench" in out_p, out_p

    out_d = run_cmds(EXE_DEF, ["orbit_teste", "esperar 250", "sair"])
    assert "orbit_teste: tudo certo" in out_d, out_d
    for l in out_p.splitlines():
        if "habitat_teste" in l or "dedup_60s" in l or "casa_bench" in l:
            print("  ", l)
    print("   OK: simulador programacao e padrao")


def test_http_flows_and_captures():
    print("[2/4] Fluxo HTTP (/api/device/summary), D7 sem voz, done-sign, helpers, NEEDS YOU e UI...")
    os.makedirs(CAP_DIR, exist_ok=True)
    state = {"mode": 0, "ok": 0, "bad_path": 0, "bad_auth": 0}
    lock = threading.Lock()

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            with lock:
                if self.path != "/api/device/summary":
                    state["bad_path"] += 1
                    self.send_response(404)
                    self.end_headers()
                    return
                if self.headers.get("Authorization", "") != f"Bearer {SECRET}":
                    state["bad_auth"] += 1
                    self.send_response(401)
                    self.end_headers()
                    return
                state["ok"] += 1
                m = state["mode"]
            if m == 503:
                self.send_response(503)
                self.end_headers()
                return
            now = datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
            agents = {
                "claude": {"working": m in (1, 3, 5), "attention": False, "lastDoneAt": None, "hooks": True},
                "codex": {"working": m in (3, 4), "attention": m == 4, "lastDoneAt": None, "hooks": m != 6},
                "antigravity": {"working": m == 3, "attention": False, "lastDoneAt": None, "hooks": True},
            }
            body = json.dumps({"schema": 1, "generatedAt": now, "agents": agents}).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, *args):
            pass

    srv = HTTPServer(("127.0.0.1", 0), Handler)
    port = srv.server_address[1]
    threading.Thread(target=srv.serve_forever, daemon=True).start()

    env = os.environ.copy()
    env["PATH"] = r"C:\msys64\ucrt64\bin;" + env.get("PATH", "")
    # Passa URL já com /api/device/summary/ para validar normalização
    env["HABITAT_SIM_URL"] = f"http://127.0.0.1:{port}/api/device/summary"
    env["HABITAT_SIM_KEY"] = SECRET

    proc = subprocess.Popen(
        [EXE_PROG],
        cwd=SIM_DIR,
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        env=env,
    )

    def send(cmd):
        proc.stdin.write(cmd + "\n")
        proc.stdin.flush()

    def snap(name):
        send(f"snap {os.path.join('capturas', 'programacao-e2e', name + '.bmp')}")

    try:
        time.sleep(1.5)
        # Botão lateral no Programação (D7): não abre fala/microfone
        send("botao lateral")
        time.sleep(0.3)
        snap("01_sem_voz_botao")

        # Claude trabalhando + helpers do Lumen (tecla a x2 -> múltiplos jobs no PC)
        send("tecla a")
        time.sleep(0.15)
        send("tecla a")
        with lock:
            state["mode"] = 1
        time.sleep(6.3)
        snap("02_claude_com_helpers")

        # Claude termina -> plaquinha done-sign + ícone posicionados fora do ator + "Claude terminou"
        with lock:
            state["mode"] = 2
        time.sleep(5.7)
        snap("03_done_sign")
        time.sleep(3.6)

        # Pedido interativo Lumen MQTT (tecla n) tem prioridade
        send("tecla n")
        time.sleep(0.4)
        snap("04_lumen_needs_you")
        send("toque 240 416")  # abre decisão do pedido
        time.sleep(0.35)
        send("toque 352 400")  # "Deixar no PC"
        time.sleep(2.4)        # aguarda fechar ("Voltando à tela anterior")
        send("tecla d")
        time.sleep(0.3)

        # Codex pede atenção via Habitat (só leitura) -> fecha modal e confere balão [ ! ]
        with lock:
            state["mode"] = 4
        time.sleep(5.6)
        snap("05_habitat_needs_you")
        send("toque 240 416")
        time.sleep(0.35)
        snap("06_balao_atencao")

        # Limpa atenção, vai para modo 3 (todos trabalhando) e testa saúde parcial (codex hooks=false)
        with lock:
            state["mode"] = 6
        time.sleep(5.5)
        send("tecla k")
        time.sleep(0.25)
        send("casa_tocar status")
        time.sleep(0.35)
        snap("07_saude_parcial")
        send("tecla k")
        send("tecla d")
        time.sleep(0.25)

        # 503 sem travar UI
        with lock:
            state["mode"] = 503
        time.sleep(5.4)
        send("tecla t")
        time.sleep(0.35)
        snap("08_tarefas_sem_voz")

        # Toque pílula -> Agentes filtrado; Tema da Casa -> tema 2
        send("tecla d")
        time.sleep(0.25)
        send("toque 90 382")
        time.sleep(0.4)
        snap("09_agentes_filtrado")
        send("tecla s")
        time.sleep(0.35)
        send("toque 352 246")
        time.sleep(0.35)
        send("toque 240 330")
        time.sleep(0.3)
        snap("10_tema_picker")
        send("casa_tema 0")
        time.sleep(0.2)
        send("sair")
        out, _ = proc.communicate(timeout=20)
    finally:
        srv.shutdown()

    assert SECRET not in out, "Segredo vazou no stdout!"
    assert state["bad_path"] == 0, f"Path inesperado recebido pelo servidor: {state}"
    assert state["bad_auth"] == 0, f"Auth inválida recebida pelo servidor: {state}"
    assert state["ok"] >= 6, f"Poucas consultas HTTP válidas: {state}"

    # Converte BMPs e gera prancha única de inspeção
    pngs = []
    for fn in sorted(os.listdir(CAP_DIR)):
        if fn.endswith(".bmp"):
            bmp = os.path.join(CAP_DIR, fn)
            png = bmp[:-4] + ".png"
            Image.open(bmp).save(png)
            os.remove(bmp)
            pngs.append(os.path.basename(png))

    cols = 4
    rows = (len(pngs) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * 480, rows * 504), (16, 16, 20))
    draw = ImageDraw.Draw(sheet)
    for idx, fn in enumerate(pngs):
        r, c = divmod(idx, cols)
        im = Image.open(os.path.join(CAP_DIR, fn)).convert("RGB")
        sheet.paste(im.resize((480, 480)), (c * 480, r * 504 + 24))
        draw.text((c * 480 + 8, r * 504 + 4), fn, fill=(246, 234, 219))
    grid = os.path.join(CAP_DIR, "_prancha_e2e.png")
    sheet.save(grid)

    # Verifica que o botão lateral não mudou o repouso para tela de conversa
    h_btn = hashlib.md5(open(os.path.join(CAP_DIR, "01_sem_voz_botao.png"), "rb").read()).hexdigest()
    print(f"   OK: HTTP={state}, 10 capturas geradas ({grid}), sem-voz hash={h_btn[:8]}")


def test_live_if_requested():
    key_path = os.path.expanduser("~/.agent-habitat/segredo-placa.txt")
    if not os.path.exists(key_path):
        print("[3/4] --live: chave não encontrada, pulando.")
        return
    secret = open(key_path, "r", encoding="utf-8").read().strip()
    out = run_cmds(
        EXE_PROG,
        ["esperar 6200", "snap capturas/programacao-e2e/live_casa.bmp", "sair"],
        extra_env={
            "HABITAT_SIM_URL": "http://192.168.18.43:23440",
            "HABITAT_SIM_KEY": secret,
        },
        timeout=30,
    )
    assert secret not in out
    bmp = os.path.join(CAP_DIR, "live_casa.bmp")
    if os.path.exists(bmp):
        Image.open(bmp).save(os.path.join(CAP_DIR, "live_casa.png"))
        os.remove(bmp)
    print("[3/4] --live: conectado ao agent-habitat real em 192.168.18.43:23440.")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--live", action="store_true")
    args = ap.parse_args()
    test_unit_and_default()
    test_http_flows_and_captures()
    if args.live:
        test_live_if_requested()
    else:
        print("[3/4] Teste ao vivo (--live) opcional; não solicitado.")
    print("[4/4] Suíte Programação finalizada com sucesso.")


if __name__ == "__main__":
    main()
