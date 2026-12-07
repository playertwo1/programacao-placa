#!/usr/bin/env python3
"""Suíte automatizada do firmware Programação (-DPRODUTO=programacao) no simulador SDL.

A tela inicial é o Clawd (main/clawd.c), que reage aos agentes do Lumen; no simulador os agentes vêm das
fixtures (sim_fixtures.c) e a tecla K desliga o "PC".

Uso:
  python tools/simulador/testar_programacao.py
"""
import os
import subprocess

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
    p = subprocess.run([exe], cwd=SIM_DIR, input="\n".join(cmds) + "\n", text=True, capture_output=True,
                       env=env, timeout=timeout)
    assert p.returncode == 0, f"{exe} saiu com {p.returncode}:\n{p.stdout}\n{p.stderr}"
    assert SECRET not in p.stdout and SECRET not in p.stderr, "Segredo vazou nos logs!"
    return p.stdout


def limpar(directory):
    os.makedirs(directory, exist_ok=True)
    for fn in os.listdir(directory):
        if fn.endswith((".bmp", ".png")):
            os.remove(os.path.join(directory, fn))


def convert_bmps(directory):
    pngs = []
    for fn in sorted(os.listdir(directory)):
        if fn.endswith(".bmp"):
            bmp = os.path.join(directory, fn)
            Image.open(bmp).save(bmp[:-4] + ".png")
            os.remove(bmp)
            pngs.append(fn[:-4] + ".png")
    return pngs


def make_grid(png_dir, names, cols, grid_name):
    rows = (len(names) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * 480, rows * 504), (16, 16, 20))
    draw = ImageDraw.Draw(sheet)
    for idx, fn in enumerate(names):
        r, c = divmod(idx, cols)
        sheet.paste(Image.open(os.path.join(png_dir, fn)).convert("RGB").resize((480, 480)), (c * 480, r * 504 + 24))
        draw.text((c * 480 + 8, r * 504 + 4), fn, fill=(246, 234, 219))
    grid = os.path.join(png_dir, grid_name)
    sheet.save(grid)
    return grid


def acesos(directory, name, caixa):
    """Pixels não pretos na caixa (x0, y0, x1, y1)."""
    im = Image.open(os.path.join(directory, name + ".png")).convert("L").crop(caixa)
    return sum(1 for v in im.tobytes() if v > 24)


TOPO = (0, 0, 480, 60)       # só a barra do topo (o Clawd começa em y=70)
CLAWD = (18, 70, 462, 430)


def test_unit_and_default():
    print("[1/3] Auto-testes C (f1_f4_teste no programacao, orbit_teste no padrão)...")
    out_p = run_cmds(EXE_PROG, ["f1_f4_teste", "esperar 250", "sair"])
    assert "f1_f4_teste: tudo certo" in out_p, out_p
    out_d = run_cmds(EXE_DEF, ["orbit_teste", "esperar 250", "sair"])
    assert "orbit_teste: tudo certo" in out_d, out_d
    print("   OK: simulador programacao e padrao")


def test_sala_e_navegacao():
    print("[2/3] Clawd em tela cheia, barra que some, toque no Clawd, D7 sem voz, NEEDS YOU, faixa e Ajustes...")
    limpar(CAP_DIR)
    snap = lambda nome: f"snap capturas/programacao-e2e/{nome}.bmp"
    cmds = [
        "esperar 2500",
        snap("01_clawd_tela_cheia"),
        "toque 240 455",               # toque fora do Clawd mostra a barra do topo
        "esperar 400",
        snap("02_barra_visivel"),
        "esperar 5600",                # some sozinha depois de 5 s
        snap("03_barra_sumiu"),
        "toque 160 250",               # toque no Clawd: ele reage
        "esperar 500",
        snap("03b_reacao_toque"),
        "botao lateral",               # Programação não tem voz (D7)
        "esperar 300",
        snap("04_sem_voz_botao"),
        "tecla n",                     # pedido do agente pelo Lumen
        "esperar 400",
        snap("05_needs_you"),
        "toque 240 416",
        "esperar 350",
        "toque 352 400",               # "Deixar no PC"
        "esperar 2400",
        "tecla d",
        "esperar 300",
        "arrastar 400 240 80 240",     # nada à direita do Clawd
        "esperar 500",
        snap("06_ponta_direita"),
        "arrastar 80 240 400 240",     # sala -> Agentes
        "esperar 500",
        snap("07_agentes"),
        "toque 375 51",                # botão Histórico
        "esperar 500",
        snap("08_historico_sobreposto"),
        "tecla d",
        "esperar 300",
        "arrastar 80 240 400 240",
        "esperar 400",
        "arrastar 80 240 400 240",     # Agentes -> Uso
        "esperar 500",
        snap("09_uso"),
        "tecla d",
        "esperar 300",
        "tecla s",
        "esperar 400",
        snap("10_ajustes"),
        "toque 352 157",               # Saúde
        "esperar 400",
        snap("11_saude"),
        "sair",
    ]
    run_cmds(EXE_PROG, cmds, timeout=90)
    pngs = convert_bmps(CAP_DIR)
    assert len(pngs) == 12, pngs

    # Tela cheia: só o Clawd; o toque fora dele mostra a barra, que some depois.
    assert acesos(CAP_DIR, "01_clawd_tela_cheia", CLAWD) > 2000, "o Clawd não apareceu"
    assert acesos(CAP_DIR, "01_clawd_tela_cheia", TOPO) == 0, "a barra devia começar escondida"
    assert acesos(CAP_DIR, "02_barra_visivel", TOPO) > 50, "o toque não mostrou a barra"
    assert acesos(CAP_DIR, "03_barra_sumiu", TOPO) == 0, "a barra não sumiu"
    assert acesos(CAP_DIR, "06_ponta_direita", CLAWD) > 2000, "deslizar para a esquerda saiu do Clawd"
    grid = make_grid(CAP_DIR, pngs, 4, "_prancha_e2e.png")
    print(f"   OK: {len(pngs)} capturas ({grid})")


def test_sem_pc():
    print("[3/3] Sem dados dos agentes (PC desligado): o Clawd dorme...")
    d = os.path.join(CAP_DIR, "estados")
    limpar(d)
    run_cmds(EXE_PROG, ["esperar 1500", "snap capturas/programacao-e2e/estados/e1_dormindo.bmp", "sair"],
             extra_env={"SIM_SEM_USO": "1"})
    pngs = convert_bmps(d)
    assert acesos(d, "e1_dormindo", CLAWD) > 1000, "o Clawd sumiu sem dados"
    grid = make_grid(d, pngs, 1, "_prancha_estados.png")
    print(f"   OK: {len(pngs)} captura ({grid})")


def main():
    test_unit_and_default()
    test_sala_e_navegacao()
    test_sem_pc()
    print("Suíte Programação finalizada com sucesso.")


if __name__ == "__main__":
    main()
