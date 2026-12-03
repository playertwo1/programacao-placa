#!/usr/bin/env python3
"""
Gera o pacote de moradores extras para o cartao microSD (/habitat/moradores.pack).
Inclui Calico e as variantes maiores do Atom (Atom Base QT, Cozy Chibi, Neon Cat,
Mad Scientist e Atom Orquestrador).

Uso:
  python tools/habitat_assets/gerar_pacote_sd.py [--out caminho/moradores.pack]
"""
import argparse
import json
import os
import struct
from PIL import Image

from converter import ASSETS, REPO_RAIZ, SpritePool

DEFAULT_OUT = os.path.join(REPO_RAIZ, "sim-data", "sdcard", "habitat", "moradores.pack")


def load_calico(pool: SpritePool):
    cdir = os.path.join(REPO_RAIZ, "..", "agent-habitat", "themes", "calico", "assets")

    def apng(fname, maxf=6):
        im = Image.open(os.path.join(cdir, fname))
        nf = getattr(im, "n_frames", 1)
        step = max(1, nf // maxf)
        out = []
        for fi in range(0, nf, step):
            if len(out) >= maxf:
                break
            im.seek(fi)
            fr = im.convert("RGBA").resize((120, 120), Image.Resampling.NEAREST)
            out.append(pool.add_image(f"calico:{fname}:{fi}", fr))
        return out

    return {
        "id": "calico",
        "nome": "Calico",
        "ox": -60,
        "oy": -108,
        "clips": [
            apng("calico-mini-crabwalk.apng", 6),
            apng("calico-working-typing.apng", 6),
            apng("calico-working-juggling.apng", 6),
            apng("calico-happy.apng", 6),
            apng("calico-notification.apng", 6),
            apng("calico-thinking.apng", 4),
        ],
    }


def load_atom_variant(pool: SpritePool, cat: dict, vid: str, label: str):
    vdir = os.path.join(ASSETS, "habitat", "actors", "atom-variantes", vid)

    def clip(key, maxf=6):
        c = cat[vid]["clips"][key]
        sheet = Image.open(os.path.join(vdir, c["sheet"])).convert("RGBA")
        fw, fh = c["frameInfo"]["w"], c["frameInfo"]["h"]
        cols = c["frameInfo"]["cols"]
        f0, f1 = c["frameInfo"]["loop"]
        step = max(1, (f1 - f0 + 1) // maxf)
        out = []
        for fi in range(f0, f1 + 1, step):
            if len(out) >= maxf:
                break
            r, col = fi // cols, fi % cols
            cell = sheet.crop((col * fw, r * fh, (col + 1) * fw, (r + 1) * fh)).resize(
                (96, 78), Image.Resampling.NEAREST
            )
            out.append(pool.add_image(f"sd:{vid}:{key}:{fi}", cell))
        return out

    return {
        "id": vid,
        "nome": label,
        "ox": -48,
        "oy": -69,
        "clips": [
            clip("exiting", 6),
            clip("busy", 6),
            clip("delegating", 6),
            clip("done", 6),
            clip("needs_approval", 6),
            clip("waiting_input", 4),
        ],
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=DEFAULT_OUT)
    args = ap.parse_args()

    cat_path = os.path.join(REPO_RAIZ, "..", "agent-habitat", "src", "habitat", "atom-resident-catalog.json")
    cat = json.load(open(cat_path, encoding="utf-8"))

    pool = SpritePool()
    actors = [load_calico(pool)]
    for vid, label in (
        ("atom-base-qt", "Atom Base QT"),
        ("atom-chibi", "Atom Cozy Chibi"),
        ("atom-neon-cat", "Atomic Neon Cat"),
        ("atom-mad-scientist", "Mad Scientist"),
        ("atom-orchestrator", "Atom Orquestrador"),
    ):
        actors.append(load_atom_variant(pool, cat, vid, label))

    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, "wb") as f:
        f.write(struct.pack("<4sHHI", b"HABP", 1, len(actors), len(pool.sprites)))
        for a in actors:
            nf = [len(c) for c in a["clips"]]
            flat = []
            for c in a["clips"]:
                flat.extend(c + [0] * (6 - len(c)))
            f.write(
                struct.pack(
                    "<24s28shh6B36H2x",
                    a["id"].encode("utf-8")[:23],
                    a["nome"].encode("utf-8")[:27],
                    a["ox"],
                    a["oy"],
                    *nf,
                    *flat,
                )
            )
        for sp in pool.sprites:
            f.write(
                struct.pack(
                    "<5H2x4I",
                    sp["bx"],
                    sp["by"],
                    sp["w"],
                    sp["h"],
                    sp["n_pal"],
                    sp["pal_off"],
                    sp["data_off"],
                    sp["data_len"],
                    sp["raw_len"],
                )
            )
        f.write(pool.blobs)

    sz = os.path.getsize(args.out)
    print(f"Pacote SD gerado: {args.out} ({len(actors)} moradores, {len(pool.sprites)} sprites, {sz} bytes = {sz/1024:.1f} KiB)")


if __name__ == "__main__":
    main()
