#!/usr/bin/env python3
"""Suíte automatizada do firmware Trabalho (-DPRODUTO=trabalho) no simulador SDL.

Uso:
  python tools/simulador/testar_trabalho.py
"""
from datetime import datetime
import os
import subprocess
import sys
from PIL import Image, ImageChops, ImageDraw

RAIZ = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
SIM_DIR = os.path.join(RAIZ, "tools", "simulador")
EXE_TRAB = os.path.join(SIM_DIR, "build-trabalho", "simulador.exe")
CAP_DIR = os.path.join(SIM_DIR, "capturas", "trabalho-e2e")


def run_cmds(exe, cmds, extra_env=None, timeout=60):
    env = os.environ.copy()
    env["PATH"] = r"C:\msys64\ucrt64\bin;" + env.get("PATH", "")
    env.setdefault("SDL_VIDEODRIVER", "dummy")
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
    return p.stdout


def diff_ratio(path_a, path_b):
    ia = Image.open(path_a).convert("RGB")
    ib = Image.open(path_b).convert("RGB")
    diff = ImageChops.difference(ia, ib)
    px = (diff.get_flattened_data if hasattr(diff, "get_flattened_data") else diff.getdata)()
    changed = sum(1 for r, g, b in px if r + g + b > 15)
    return changed / max(1, len(px))


def make_grid(png_dir, names, cols, grid_name):
    rows = (len(names) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * 480, rows * 504), (16, 16, 20))
    draw = ImageDraw.Draw(sheet)
    for idx, fn in enumerate(names):
        r, c = divmod(idx, cols)
        im = Image.open(os.path.join(png_dir, fn)).convert("RGB")
        sheet.paste(im.resize((480, 480)), (c * 480, r * 504 + 24))
        draw.text((c * 480 + 8, r * 504 + 4), fn, fill=(246, 234, 219))
    grid = os.path.join(png_dir, grid_name)
    sheet.save(grid)
    return grid


def main():
    assert os.path.exists(EXE_TRAB), f"Falta {EXE_TRAB} — rode .\\compilar.ps1 -Produto trabalho"
    os.makedirs(CAP_DIR, exist_ok=True)

    print("[1/6] Testes de núcleo (orbit_teste + f1_f4_teste)...")
    out = run_cmds(EXE_TRAB, [
        "orbit_teste",
        "f1_f4_teste",
        "esperar 300",
        "sair",
    ])
    assert "orbit_teste: tudo certo" in out, out
    assert "f1_f4_teste: tudo certo" in out, out
    assert "FALHA" not in out and "FAIL" not in out, out

    print("[2/6] Páginas do Trabalho (0..6) + Configurações 2x2...")
    bmps = [os.path.join(CAP_DIR, f"pag_{i}.bmp") for i in range(7)]
    cfg_bmp = os.path.join(CAP_DIR, "cfg_2x2.bmp")
    sobre_bmp = os.path.join(CAP_DIR, "cfg_sobre.bmp")
    eco_bmp = os.path.join(CAP_DIR, "eco_2x4.bmp")
    eco_3h_bmp = os.path.join(CAP_DIR, "eco_3h.bmp")
    cmds = ["esperar 200", "orbit_revisao basico", "orbit_agenda v2"]
    for i in range(7):
        cmds += [f"trabalho_pag {i}", "esperar 250", f"snap {bmps[i]}"]
    cmds += [
        "tecla s", "esperar 250", f"snap {cfg_bmp}",
        "toque 352 286", "esperar 250", f"snap {sobre_bmp}",
        "sair",
    ]
    out = run_cmds(EXE_TRAB, cmds)
    assert "ERR snap" not in out, out
    for i in range(1, 7):
        d = diff_ratio(bmps[0], bmps[i])
        assert d > 0.02, f"Página {i} indistinguível da página 0 ({d:.4f})"
    assert diff_ratio(bmps[6], cfg_bmp) > 0.05, "Configurações não abriu sobre Trabalho"
    assert diff_ratio(cfg_bmp, sobre_bmp) > 0.05, "Card Sobre na grade 2x2 não abriu"

    out_eco = run_cmds(EXE_TRAB, [
        "esperar 200", "tecla s", "esperar 250",
        "toque 352 178", "esperar 250",
        "toque 128 388", "esperar 250",
        "toque 240 384", "esperar 250", f"snap {eco_bmp}",
        "toque 405 245", "esperar 250", f"snap {eco_3h_bmp}",
        "sair",
    ])
    assert "ERR snap" not in out_eco, out_eco
    assert diff_ratio(cfg_bmp, eco_bmp) > 0.05, "Painel Descanso econômico não abriu"
    assert diff_ratio(eco_bmp, eco_3h_bmp) > 0.001, "Botão 3 h em Descanso econômico não selecionou"

    print("[3/6] Fluxo de Mensagens (histórico anterior + gerar opções + envio ok/falha)...")
    msg_det = os.path.join(CAP_DIR, "msg_det.bmp")
    msg_hist = os.path.join(CAP_DIR, "msg_hist.bmp")
    msg_back = os.path.join(CAP_DIR, "msg_back.bmp")
    msg_op = os.path.join(CAP_DIR, "msg_opcoes.bmp")
    msg_ok = os.path.join(CAP_DIR, "msg_envio.bmp")
    out = run_cmds(EXE_TRAB, [
        "trabalho_pag 1", "esperar 250",
        "ui_teste 2", "esperar 250", f"snap {msg_det}",
        "toque 120 350", "esperar 450", f"snap {msg_hist}",
        "toque 120 350", "esperar 250", f"snap {msg_back}",
        "ui_teste 3", "esperar 350", f"snap {msg_op}",
        "ui_teste 4", "esperar 200",
        "ui_teste 5", "esperar 350", f"snap {msg_ok}",
        "orbit_falha_envio 1",
        "ui_teste 2", "esperar 200",
        "ui_teste 3", "esperar 250",
        "ui_teste 4", "esperar 150",
        "ui_teste 5", "esperar 300",
        "sair",
    ])
    assert "ERR snap" not in out, out
    assert diff_ratio(bmps[1], msg_det) > 0.02, "Detalhe da mensagem não abriu"
    assert diff_ratio(msg_det, msg_hist) > 0.02, "Histórico (Ver anteriores) não carregou/renderizou"
    assert diff_ratio(msg_det, msg_back) < 0.02, "Botão Última msg não voltou à visualização inicial"
    assert diff_ratio(msg_det, msg_op) > 0.01, "Opções geradas não renderizaram"

    print("[4/6] Meu Dia (+ Nova / detalhe / adiar) & Agenda (editar / alarme / done)...")
    md_v2 = os.path.join(CAP_DIR, "md_v2.bmp")
    md_nova = os.path.join(CAP_DIR, "md_nova.bmp")
    ag_det = os.path.join(CAP_DIR, "ag_det.bmp")
    ag_edit = os.path.join(CAP_DIR, "ag_edit.bmp")
    out = run_cmds(EXE_TRAB, [
        "orbit_tarefas v2-pagina1", "esperar 150",
        "trabalho_pag 2", "esperar 250", f"snap {md_v2}",
        "toque 402 57", "esperar 250", f"snap {md_nova}",
        "trabalho_pag 2", "esperar 200",
        "ui_teste 0", "esperar 200",
        "ui_teste 1", "esperar 250",
        "trabalho_pag 3", "esperar 250",
        "ui_teste 7", "esperar 250", f"snap {ag_det}",
        "toque 240 220", "esperar 250", f"snap {ag_edit}",
        "sair",
    ])
    assert "ERR snap" not in out, out
    assert diff_ratio(md_v2, md_nova) > 0.02, "Modal + Nova do Meu Dia não abriu"
    assert diff_ratio(bmps[3], ag_det) > 0.02, "Detalhe de Agenda não abriu"
    assert diff_ratio(ag_det, ag_edit) > 0.01, "Modal Editar da Agenda não abriu"

    print("[5/6] Revisar: aprovar retorno pede data, rejeitar pede 2 toques, depois some...")
    rv_ini = os.path.join(CAP_DIR, "rv_inicial.bmp")
    rv_prazo = os.path.join(CAP_DIR, "rv_prazo.bmp")
    rv_apos = os.path.join(CAP_DIR, "rv_apos_aprovar.bmp")
    rv_arm = os.path.join(CAP_DIR, "rv_rejeitar_armado.bmp")
    rv_oport = os.path.join(CAP_DIR, "rv_filtro_oport.bmp")
    rv_vazio = os.path.join(CAP_DIR, "rv_vazio.bmp")
    out = run_cmds(EXE_TRAB, [
        "orbit_revisao basico", "esperar 100",
        "trabalho_pag 4", "esperar 250", f"snap {rv_ini}",
        "ui_teste 8", "esperar 250", f"snap {rv_prazo}",
        "toque 351 160", "esperar 400", f"snap {rv_apos}",
        "ui_teste 9", "esperar 250", f"snap {rv_arm}",
        "ui_teste 9", "esperar 300",
        "toque 390 113", "esperar 300", f"snap {rv_oport}",
        "orbit_revisao vazio", "esperar 1300", f"snap {rv_vazio}",
        "sair",
    ])
    assert "ERR snap" not in out, out
    assert "Falha ao salvar" not in out, out
    assert diff_ratio(rv_ini, rv_prazo) > 0.05, "Aprovar retorno sem data não abriu 'Para quando?'"
    assert diff_ratio(rv_ini, rv_apos) > 0.005, "Item aprovado não saiu da lista"
    assert diff_ratio(rv_apos, rv_arm) > 0.001, "Rejeitar não pediu confirmação"
    assert diff_ratio(rv_apos, rv_oport) > 0.005, "Filtro Oportunidades não mudou a lista"
    assert diff_ratio(rv_ini, rv_vazio) > 0.02, "Estado vazio de Revisar não apareceu"

    # Um item de cada tipo: cor do ponto/rótulo e texto do botão principal mudam por categoria.
    tipos = [os.path.join(CAP_DIR, f"rv_tipo_{i}.bmp") for i in range(7)]
    cmds = ["orbit_revisao tipos", "esperar 100", "trabalho_pag 4", "esperar 250", f"snap {tipos[0]}"]
    for t in tipos[1:]:
        cmds += ["toque 418 323", "esperar 250", f"snap {t}"]
    out = run_cmds(EXE_TRAB, cmds + ["sair"])
    assert "ERR snap" not in out, out
    for i in range(1, 7):
        assert diff_ratio(tipos[i - 1], tipos[i]) > 0.005, f"Revisar: item {i + 1} de tipos não apareceu"
    grid_tipos = make_grid(CAP_DIR, [os.path.basename(t) for t in tipos] + ["rv_inicial.bmp"], 4, "rv_tipos.png")
    print(f"  grade de tipos: {grid_tipos}")

    print("[6/6] Regressão Bug crítico #1: Alarme sobre Trabalho (ocultar -> Parar -> restaurar)...")
    agora = datetime.now()
    al_antes = os.path.join(CAP_DIR, "al_antes.bmp")
    al_toca = os.path.join(CAP_DIR, "al_tocando.bmp")
    al_depois = os.path.join(CAP_DIR, "al_depois.bmp")
    out = run_cmds(EXE_TRAB, [
        "trabalho_pag 0", "esperar 300", f"snap {al_antes}",
        f"alarme {agora.hour:02d} {agora.minute:02d} Bug1_Overlay",
        "esperar 1600", f"snap {al_toca}",
        "toque 349 430", "esperar 350", f"snap {al_depois}",
        "sair",
    ])
    assert "ERR snap" not in out, out
    d_toca = diff_ratio(al_antes, al_toca)
    d_rest = diff_ratio(al_antes, al_depois)
    d_clear = diff_ratio(al_toca, al_depois)
    assert d_toca > 0.05, f"Alarme não ocultou trabalho_ui / s_rem_view não apareceu (diff={d_toca:.4f})"
    assert d_clear > 0.05, f"Botão Parar não dispensou o alarme (diff={d_clear:.4f})"
    assert d_rest < 0.05, f"trabalho_ui não restaurou após Parar (diff={d_rest:.4f})"

    names = [
        "pag_0.bmp", "pag_1.bmp", "pag_2.bmp", "pag_3.bmp",
        "pag_4.bmp", "rv_prazo.bmp", "rv_filtro_oport.bmp", "msg_opcoes.bmp",
        "ag_det.bmp", "cfg_2x2.bmp", "al_tocando.bmp", "rv_vazio.bmp",
    ]
    grid = make_grid(CAP_DIR, names, 4, "grid_trabalho.png")
    print(f"testar_trabalho: TUDO CERTO! (al_toca diff={d_toca:.3f}, restaurado diff={d_rest:.3f}; grade: {grid})")


if __name__ == "__main__":
    main()
