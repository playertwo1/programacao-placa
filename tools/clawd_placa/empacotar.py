#!/usr/bin/env python3
"""Empacota os quadros do gerar.mjs em C para o firmware (main/clawd_quadros.c/.h).

Todas as animações são recortadas no mesmo retângulo (a união do que aparece), indexadas numa paleta única
RGB565 (o fundo é preto, como a tela) e comprimidas com deflate cru, que a placa abre com o tinfl da ROM.
Quadros repetidos viram um só; a sequência diz qual quadro único mostrar a cada passo de 1/FPS s.

Uso: python empacotar.py <pasta-dos-quadros> <pasta-firmware-main>
"""
import json
import os
import sys
import zlib

from PIL import Image

MAX_W, MAX_H = 456, 440  # área da tela para o Clawd já ampliado (a barra do topo fica escondida)


def main():
    pasta, destino = sys.argv[1], sys.argv[2]
    roteiro = json.load(open(os.path.join(pasta, "roteiro.json"), encoding="utf-8"))
    quadros = {}
    caixa = None
    for nome, a in roteiro["animacoes"].items():
        lst = [Image.open(os.path.join(pasta, nome, f"{i:03d}.png")).convert("RGB") for i in range(a["quadros"])]
        quadros[nome] = lst
        for im in lst:
            b = im.point(lambda v: 255 if v > 8 else 0).convert("L").getbbox()
            if b:
                caixa = b if caixa is None else (min(caixa[0], b[0]), min(caixa[1], b[1]),
                                                 max(caixa[2], b[2]), max(caixa[3], b[3]))
    x0, y0, x1, y1 = caixa
    x0 -= x0 % 2
    y0 -= y0 % 2
    w, h = x1 - x0, y1 - y0
    w += w % 2
    h += h % 2
    k = min(MAX_W // w, MAX_H // h)

    # Paleta única: o antialias das partes giradas passa de 256 cores, então quantiza tudo junto (sem
    # pontilhado, para a pixel art continuar limpa) e indexa cada quadro com essa paleta.
    def rgb565(c):
        return ((c[0] & 0xF8) << 8) | ((c[1] & 0xFC) << 3) | (c[2] >> 3)

    cortes = {n: [im.crop((x0, y0, x0 + w, y0 + h)) for im in lst] for n, lst in quadros.items()}
    todos = [im for lst in cortes.values() for im in lst]
    mosaico = Image.new("RGB", (w, h * len(todos)))
    for i, im in enumerate(todos):
        mosaico.paste(im, (0, i * h))
    ref = mosaico.quantize(colors=255, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    cores = ref.getpalette()[: 3 * 256]
    paleta = [rgb565(cores[i * 3:i * 3 + 3]) for i in range(len(cores) // 3)]
    recortes = {n: [im.quantize(palette=ref, dither=Image.Dither.NONE).tobytes() for im in lst]
                for n, lst in cortes.items()}

    linhas_c = []
    nomes = list(recortes)
    total = 0
    for nome in nomes:
        unicos, seq = [], []
        for q in recortes[nome]:
            if q not in unicos:
                unicos.append(q)
            seq.append(unicos.index(q))
        c = zlib.compressobj(9, zlib.DEFLATED, -15)
        z = c.compress(b"".join(unicos)) + c.flush()
        total += len(z)
        nome_c = nome.upper()
        linhas_c.append(f"static const uint8_t z_{nome}[{len(z)}] = {{" + ",".join(str(b) for b in z) + "};")
        linhas_c.append(f"static const uint8_t s_{nome}[{len(seq)}] = {{" + ",".join(str(i) for i in seq) + "};")
        print(f"{nome}: {len(seq)} passos, {len(unicos)} quadros únicos, {len(z)} bytes")
    tabela = ",\n".join(
        f"    [CLAWD_{n.upper()}] = {{z_{n}, sizeof z_{n}, s_{n}, sizeof s_{n}, {len(set(s for s in range(0)))}}}"
        for n in nomes)
    # quantidade de quadros únicos por animação
    unicos_n = {n: len({q for q in recortes[n]}) for n in nomes}
    tabela = ",\n".join(
        f"    [CLAWD_{n.upper()}] = {{z_{n}, sizeof z_{n}, s_{n}, sizeof s_{n}, {unicos_n[n]}}}" for n in nomes)
    max_unicos = max(unicos_n.values())

    cab = f"""// Gerado por tools/clawd_placa/empacotar.py a partir do clawd-on-desk. Não editar à mão.
// Arte do Clawd: fan art do mascote da Anthropic (ver assets/LICENSE do clawd-on-desk), uso pessoal e não comercial.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define CLAWD_W {w}
#define CLAWD_H {h}
#define CLAWD_ESCALA {k}
#define CLAWD_FPS {roteiro['fps']}
#define CLAWD_MAX_UNICOS {max_unicos}

typedef enum {{
{chr(10).join(f'    CLAWD_{n.upper()},' for n in nomes)}
    CLAWD_N
}} clawd_anim_id_t;

typedef struct {{
    const uint8_t *z;       // quadros únicos (W*H índices cada), deflate cru
    uint32_t z_len;
    const uint8_t *seq;     // quadro único a mostrar em cada passo de 1/FPS s
    uint16_t passos;
    uint16_t unicos;
}} clawd_anim_t;

extern const uint16_t clawd_paleta[{len(paleta)}];
extern const clawd_anim_t clawd_anims[CLAWD_N];
"""
    corpo = f"""// Gerado por tools/clawd_placa/empacotar.py. Não editar à mão.
#include "clawd_quadros.h"

const uint16_t clawd_paleta[{len(paleta)}] = {{{",".join(f"0x{c:04x}" for c in paleta)}}};

{chr(10).join(linhas_c)}

const clawd_anim_t clawd_anims[CLAWD_N] = {{
{tabela}
}};
"""
    open(os.path.join(destino, "clawd_quadros.h"), "w", encoding="utf-8", newline="\n").write(cab)
    open(os.path.join(destino, "clawd_quadros.c"), "w", encoding="utf-8", newline="\n").write(corpo)
    print(f"recorte {w}x{h} (x{k} = {w * k}x{h * k}), {len(paleta)} cores, {total} bytes comprimidos")


if __name__ == "__main__":
    main()
