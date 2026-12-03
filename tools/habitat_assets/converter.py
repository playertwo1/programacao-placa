#!/usr/bin/env python3
"""
Converte os temas e sprites originais do agent-habitat para blocos indexados (I8 + zlib)
em C para o firmware Programacao (480x288 = 1.5x nearest-neighbor sobre 320x192).

Uso:
  python tools/habitat_assets/converter.py
Gera:
  firmware/main/casa_artes_dados.h
  firmware/main/casa_artes_dados.c
"""
import hashlib
import json
import os
import struct
import zlib
from PIL import Image

REPO_RAIZ = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
ASSETS = os.path.abspath(os.path.join(REPO_RAIZ, "..", "agent-habitat", "assets"))
OUT_H = os.path.join(REPO_RAIZ, "firmware", "main", "casa_artes_dados.h")
OUT_C = os.path.join(REPO_RAIZ, "firmware", "main", "casa_artes_dados.c")

TEMAS = [
    ("cozy-cottage-v2", "Cozy Cottage v2"),
    ("cozy-cottage", "Cozy Cottage"),
    ("japanese-garden", "Jardim Japonês"),
    ("fantasy-village", "Vila Fantasia"),
]


def rgb565_le(r, g, b):
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def quantizar_i8_zlib(im: Image.Image):
    """Converte uma imagem RGBA em sprite indexado (0=transparente, 1..N=paleta RGBA) comprimido com zlib."""
    im = im.convert("RGBA")
    bbox = im.getbbox()
    if not bbox:
        return (0, 0, 0, 0, b"", b"")
    crop = im.crop(bbox)
    w, h = crop.size
    px = list(crop.get_flattened_data())

    # Preserva pixels exatamente distintos quando <= 255 cores
    unicas = []
    mapa = {}
    ok_exact = True
    out = bytearray(w * h)
    for i, c in enumerate(px):
        if c[3] < 16:
            out[i] = 0
        else:
            key = (c[0], c[1], c[2], c[3])
            idx = mapa.get(key)
            if idx is None:
                if len(unicas) >= 255:
                    ok_exact = False
                    break
                idx = len(unicas) + 1
                unicas.append(key)
                mapa[key] = idx
            out[i] = idx

    if not ok_exact:
        q = crop.quantize(colors=254, method=Image.Quantize.FASTOCTREE)
        qpal = q.getpalette()
        qdata = list(q.get_flattened_data())
        unicas = [(qpal[i * 3], qpal[i * 3 + 1], qpal[i * 3 + 2], 255) for i in range(254)]
        # Re-mapeia mantendo alfa original aproximado (opaco vs semitransparente)
        for i, c in enumerate(px):
            out[i] = 0 if c[3] < 96 else (qdata[i] + 1)

    pal_bytes = bytearray()
    for r, g, b, a in unicas:
        # Formato compacto RGBA (4 bytes por cor)
        pal_bytes.extend((r, g, b, a))

    comp = zlib.compress(bytes(out), 9)
    return (bbox[0], bbox[1], w, h, bytes(pal_bytes), comp)


class SpritePool:
    def __init__(self):
        self.sprites = []  # list of dicts
        self.blobs = bytearray()
        self.cache = {}

    def add_image(self, key: str, im: Image.Image):
        if key in self.cache:
            return self.cache[key]
        bx, by, w, h, pal, comp = quantizar_i8_zlib(im)
        # Deduplica por conteúdo comprimido + dimensões
        sig = hashlib.md5(struct.pack("<HHHH", bx, by, w, h) + pal + comp).digest()
        if sig in self.cache:
            idx = self.cache[sig]
            self.cache[key] = idx
            return idx

        pal_off = len(self.blobs)
        self.blobs.extend(pal)
        data_off = len(self.blobs)
        self.blobs.extend(comp)
        idx = len(self.sprites)
        self.sprites.append({
            "bx": bx, "by": by, "w": w, "h": h,
            "n_pal": len(pal) // 4,
            "pal_off": pal_off,
            "data_off": data_off,
            "data_len": len(comp),
            "raw_len": w * h,
        })
        self.cache[key] = idx
        self.cache[sig] = idx
        return idx

    def add_png(self, path: str, crop_box=None, resize=None):
        ckey = f"png:{path}:{crop_box}:{resize}"
        if ckey in self.cache:
            return self.cache[ckey]
        im = Image.open(path).convert("RGBA")
        if crop_box is not None:
            im = im.crop(crop_box)
        if resize is not None:
            im = im.resize(resize, Image.Resampling.NEAREST)
        return self.add_image(ckey, im)


def build():
    pool = SpritePool()
    temas_c = []

    for slug, nome in TEMAS:
        tdir = os.path.join(ASSETS, "habitat", slug)
        m = json.load(open(os.path.join(tdir, "habitat-manifest.json"), encoding="utf-8"))

        shadow = pool.add_png(os.path.join(tdir, m["layers"]["shadow"]))
        backdrop = pool.add_png(os.path.join(tdir, m["layers"]["backdrop"]))
        night = pool.add_png(os.path.join(tdir, m["layers"]["cottageNight"]))
        amber = pool.add_png(os.path.join(tdir, m["layers"]["cottageAmber"]))
        fg = pool.add_png(os.path.join(tdir, m["layers"]["foreground"]))

        door_cfg = m["layers"]["door"]
        door_frames = [
            pool.add_png(os.path.join(tdir, door_cfg["frames"][k]))
            for k in ("closed", "opening", "open", "closing")
        ]

        smoke_cfg = m["layers"]["smoke"]
        smoke_frames = [
            pool.add_png(os.path.join(tdir, f)) for f in smoke_cfg["frames"][:4]
        ]

        trees_cfg = m["trees"]
        tw, th = trees_cfg["frame"]["width"], trees_cfg["frame"]["height"]
        trees_path = os.path.join(tdir, trees_cfg["file"])
        # Extrai os pares de árvores (até 6 colunas, ou todas)
        tree_frames = [
            pool.add_png(trees_path, (c * tw, 0, (c + 1) * tw, th))
            for c in range(trees_cfg["count"])
        ]

        garden_cfg = m["garden"]
        gw, gh = garden_cfg["frame"]["width"], garden_cfg["frame"]["height"]
        garden_path = os.path.join(tdir, garden_cfg["file"])
        garden_items = []
        for gname in ("bench", "campfire", "kitten", "mailbox"):
            it = garden_cfg["items"][gname]
            col = it["col"]
            spr = pool.add_png(garden_path, (col * gw, 0, (col + 1) * gw, gh))
            garden_items.append((spr, it["x"] - gw // 2, it["y"] - gh))

        helpers_cfg = m["helpers"]
        hw, hh = helpers_cfg["frame"]["width"], helpers_cfg["frame"]["height"]
        helpers_path = os.path.join(tdir, helpers_cfg["file"])
        helper_spr = []
        for prov in ("claude", "codex", "antigravity"):
            row = helpers_cfg["rows"][prov]
            for fcol in range(2):
                spr = pool.add_png(helpers_path, (fcol * hw, row * hh, (fcol + 1) * hw, (row + 1) * hh))
                helper_spr.append(spr)

        stations = []
        for prov in ("claude", "codex", "antigravity"):
            st = m["stations"][prov]
            pr = st["props"]
            pspr = pool.add_png(os.path.join(tdir, pr["file"]))
            stations.append({
                "ax": st["anchor"]["x"], "ay": st["anchor"]["y"],
                "px": pr["x"], "py": pr["y"],
                "prop_spr": pspr,
            })

        temas_c.append({
            "slug": slug, "nome": nome,
            "shadow": shadow, "backdrop": backdrop, "night": night, "amber": amber, "fg": fg,
            "door_x": door_cfg["x"], "door_y": door_cfg["y"], "door_frames": door_frames,
            "smoke_x": smoke_cfg["x"], "smoke_y": smoke_cfg["y"], "smoke_frames": smoke_frames,
            "tree_lx": trees_cfg["left"]["x"] - tw // 2, "tree_ly": trees_cfg["left"]["y"] - th,
            "tree_rx": trees_cfg["right"]["x"] - tw // 2, "tree_ry": trees_cfg["right"]["y"] - th,
            "tree_frames": tree_frames,
            "garden_items": garden_items,
            "helper_spr": helper_spr,
            "helper_ox": helpers_cfg["offset"]["x"] - hw // 2,
            "helper_oy": helpers_cfg["offset"]["y"] - hh,
            "helper_sp": helpers_cfg["spacing"],
            "stations": stations,
            "door_ax": m["doorAnchor"]["x"], "door_ay": m["doorAnchor"]["y"],
        })

    # Objetos comuns: done-sign (4 frames 36x30? let us read width/4), done-icons (3 icons), lampiao, vaso
    ds_im = Image.open(os.path.join(ASSETS, "habitat", "comum", "done-sign.png")).convert("RGBA")
    dsw, dsh = ds_im.size[0] // 4, ds_im.size[1]
    done_sign = [pool.add_image(f"ds:{i}", ds_im.crop((i * dsw, 0, (i + 1) * dsw, dsh))) for i in range(4)]

    di_im = Image.open(os.path.join(ASSETS, "habitat", "comum", "done-icons.png")).convert("RGBA")
    diw, dih = di_im.size[0] // 3, di_im.size[1]
    done_icons = [pool.add_image(f"di:{i}", di_im.crop((i * diw, 0, (i + 1) * diw, dih))) for i in range(3)]

    lampiao = pool.add_png(os.path.join(ASSETS, "habitat", "objetos", "lampiao.png"))
    vaso = pool.add_png(os.path.join(ASSETS, "habitat", "objetos", "vaso.png"))

    # Atores em 1.5x (480x288):
    # Clawd: 144x144 (ancora -72, -130)
    # Cloudling: 192x156 (ancora -96, -100)
    # Atom: 96x78 (ancora -48, -69)
    def load_gif_frames(fname, sz, maxf):
        gp = os.path.join(ASSETS, "gif", fname)
        im = Image.open(gp)
        nf = getattr(im, "n_frames", 1)
        step = max(1, nf // maxf)
        out = []
        for fi in range(0, nf, step):
            if len(out) >= maxf:
                break
            im.seek(fi)
            fr = im.convert("RGBA").resize(sz, Image.Resampling.NEAREST)
            out.append(pool.add_image(f"gif:{fname}:{fi}:{sz}", fr))
        return out

    def load_atom_frames(name, maxf):
        ap = os.path.join(ASSETS, "habitat", "actors", "atom")
        meta = json.load(open(os.path.join(ap, f"{name}.json"), encoding="utf-8"))
        sheet = Image.open(os.path.join(ap, f"{name}.webp")).convert("RGBA")
        fw, fh = meta["w"], meta["h"]
        cols = meta["cols"]
        loop = meta.get("loop")
        if loop and len(loop) == 2:
            f0, f1 = loop[0], loop[1]
        else:
            f0, f1 = 0, len(meta["durations"]) - 1
        span = max(1, f1 - f0 + 1)
        step = max(1, span // maxf)
        out = []
        for fi in range(f0, f1 + 1, step):
            if len(out) >= maxf:
                break
            r, c = fi // cols, fi % cols
            cell = sheet.crop((c * fw, r * fh, (c + 1) * fw, (r + 1) * fh)).resize((96, 78), Image.Resampling.NEAREST)
            out.append(pool.add_image(f"atom:{name}:{fi}", cell))
        return out

    def load_atom_variant_frames(vid, clip_key, maxf):
        cat_path = os.path.join(REPO_RAIZ, "..", "agent-habitat", "src", "habitat", "atom-resident-catalog.json")
        cat = json.load(open(cat_path, encoding="utf-8"))
        c = cat[vid]["clips"][clip_key]
        vdir = os.path.join(ASSETS, "habitat", "actors", "atom-variantes", vid)
        sheet = Image.open(os.path.join(vdir, c["sheet"])).convert("RGBA")
        fw, fh = c["frameInfo"]["w"], c["frameInfo"]["h"]
        cols = c["frameInfo"]["cols"]
        f0, f1 = c["frameInfo"]["loop"]
        span = max(1, f1 - f0 + 1)
        step = max(1, span // maxf)
        out = []
        for fi in range(f0, f1 + 1, step):
            if len(out) >= maxf:
                break
            r, col = fi // cols, fi % cols
            cell = sheet.crop((col * fw, r * fh, (col + 1) * fw, (r + 1) * fh)).resize((96, 78), Image.Resampling.NEAREST)
            out.append(pool.add_image(f"avar:{vid}:{clip_key}:{fi}", cell))
        return out

    def load_orbita_svg(svg_name):
        import re
        from PIL import ImageDraw
        path = os.path.join(ASSETS, "habitat", "actors", "orbita", svg_name)
        txt = open(path, encoding="utf-8").read()
        im = Image.new("RGBA", (32, 32), (0, 0, 0, 0))
        draw = ImageDraw.Draw(im)
        # Suporta <path fill='...' d='...'/> e <g fill='...'><path d="..."/></g>
        blocks = []
        for m in re.finditer(r"<g[^>]*fill=['\"](#[0-9a-fA-F]{6})['\"][^>]*>(.*?)</g>", txt):
            col = m.group(1)
            for pm in re.finditer(r"d=['\"]([^'\"]+)['\"]", m.group(2)):
                blocks.append((col, pm.group(1)))
        txt_nog = re.sub(r"<g[^>]*>.*?</g>", "", txt)
        for pm in re.finditer(r"<path[^>]*fill=['\"](#[0-9a-fA-F]{6})['\"][^>]*d=['\"]([^'\"]+)['\"]", txt_nog):
            blocks.append((pm.group(1), pm.group(2)))
        for col_hex, d_str in blocks:
            rgb = (int(col_hex[1:3], 16), int(col_hex[3:5], 16), int(col_hex[5:7], 16), 255)
            for sub in d_str.split("M"):
                sub = sub.strip()
                if not sub:
                    continue
                tokens = re.findall(r"[hvHV]|-?\d+", sub)
                if len(tokens) < 2:
                    continue
                x, y = int(tokens[0]), int(tokens[1])
                pts = [(x, y)]
                ti = 2
                while ti + 1 < len(tokens):
                    op = tokens[ti]
                    val = int(tokens[ti + 1])
                    ti += 2
                    if op == "h": x += val
                    elif op == "H": x = val
                    elif op == "v": y += val
                    elif op == "V": y = val
                    pts.append((x, y))
                if len(pts) >= 3:
                    # Converte contorno SVG de grade de pixels [x0, x1) x [y0, y1) para inclusivo Pillow
                    xs = [p[0] for p in pts]
                    ys = [p[1] for p in pts]
                    if len(pts) == 4:
                        draw.rectangle([min(xs), min(ys), max(xs) - 1, max(ys) - 1], fill=rgb)
                    else:
                        # Scanline exata por paridade para polígono ortogonal 32x32
                        edges = []
                        for k in range(len(pts)):
                            x1, y1 = pts[k]
                            x2, y2 = pts[(k + 1) % len(pts)]
                            if x1 == x2 and y1 != y2:
                                edges.append((x1, min(y1, y2), max(y1, y2)))
                        for py in range(32):
                            cx = sorted(ex for ex, ey0, ey1 in edges if ey0 <= py < ey1)
                            for k in range(0, len(cx) - 1, 2):
                                for px in range(cx[k], cx[k + 1]):
                                    im.putpixel((px, py), rgb)
        scaled = im.resize((96, 96), Image.Resampling.NEAREST)
        return [pool.add_image(f"orbita:{svg_name}", scaled)]

    # Clips por morador: [0]=WALK, [1]=WORK, [2]=WORK2, [3]=DONE, [4]=ATTN, [5]=IDLE
    actors = [
        {
            "id": "clawd", "nome": "Clawd", "ox": -72, "oy": -130,
            "clips": [
                load_gif_frames("clawd-carrying.gif", (144, 144), 6),
                load_gif_frames("clawd-typing.gif", (144, 144), 6),
                load_gif_frames("clawd-building.gif", (144, 144), 6),
                load_gif_frames("clawd-happy.gif", (144, 144), 6),
                load_gif_frames("clawd-notification.gif", (144, 144), 6),
                load_gif_frames("clawd-idle.gif", (144, 144), 4),
            ],
        },
        {
            "id": "cloudling", "nome": "Cloudling", "ox": -96, "oy": -100,
            "clips": [
                load_gif_frames("cloudling-carrying.gif", (192, 156), 6),
                load_gif_frames("cloudling-typing.gif", (192, 156), 6),
                load_gif_frames("cloudling-building.gif", (192, 156), 6),
                load_gif_frames("cloudling-attention.gif", (192, 156), 6),
                load_gif_frames("cloudling-notification.gif", (192, 156), 6),
                load_gif_frames("cloudling-idle.gif", (192, 156), 4),
            ],
        },
        {
            "id": "atom", "nome": "Atom clássico", "ox": -48, "oy": -69,
            "clips": [
                load_atom_frames("exploring", 6),
                load_atom_frames("working", 6),
                load_atom_frames("typing", 6),
                load_atom_frames("happy", 6),
                load_atom_frames("listening", 6),
                load_atom_frames("watching", 4),
            ],
        },
        {
            "id": "orbita", "nome": "Órbita", "ox": -48, "oy": -88,
            "clips": [
                load_orbita_svg("trabalho.svg"),
                load_orbita_svg("trabalho.svg"),
                load_orbita_svg("trabalho.svg"),
                load_orbita_svg("concluido.svg"),
                load_orbita_svg("atencao.svg"),
                load_orbita_svg("trabalho.svg"),
            ],
        },
    ]

    for vid, vlabel in (
        ("atom-v2", "Atom V2"),
        ("atom-hydrogen", "Atom Hydrogen"),
        ("atom-carbon", "Atom Carbon"),
        ("atom-neon", "Atom Neon"),
    ):
        w_fr = load_atom_variant_frames(vid, "busy", 4)
        a_fr = load_atom_variant_frames(vid, "needs_approval", 4)
        actors.append({
            "id": vid, "nome": vlabel, "ox": -48, "oy": -69,
            "clips": [
                load_atom_variant_frames(vid, "exiting", 4),
                w_fr,
                w_fr,
                load_atom_variant_frames(vid, "done", 4),
                a_fr,
                a_fr,
            ],
        })

    # Escreve .h e .c
    h_lines = [
        "#pragma once",
        "// Gerado por tools/habitat_assets/converter.py a partir de agent-habitat/assets (D6).",
        "#include <stdint.h>",
        "",
        "#define CASA_TEMAS_N 4",
        f"#define CASA_ATORES_N {len(actors)}",
        "#define CASA_CLIP_WALK 0",
        "#define CASA_CLIP_WORK 1",
        "#define CASA_CLIP_WORK2 2",
        "#define CASA_CLIP_DONE 3",
        "#define CASA_CLIP_ATTN 4",
        "#define CASA_CLIP_IDLE 5",
        "#define CASA_CLIPS_N 6",
        "#define CASA_CLIP_MAX_FRAMES 6",
        "",
        "typedef struct {",
        "    uint16_t bx, by, w, h;",
        "    uint16_t n_pal;",
        "    uint32_t pal_off;",
        "    uint32_t data_off;",
        "    uint32_t data_len;",
        "    uint32_t raw_len;",
        "} casa_sprite_t;",
        "",
        "typedef struct {",
        "    int16_t ax, ay;",
        "    int16_t px, py;",
        "    uint16_t prop_spr;",
        "} casa_estacao_t;",
        "",
        "typedef struct {",
        "    uint16_t spr;",
        "    int16_t x, y;",
        "} casa_jardim_item_t;",
        "",
        "typedef struct {",
        "    const char *nome;",
        "    uint16_t shadow, backdrop, night, amber, fg;",
        "    int16_t door_x, door_y;",
        "    uint16_t door_frames[4];",
        "    int16_t smoke_x, smoke_y;",
        "    uint16_t smoke_frames[4];",
        "    int16_t tree_lx, tree_ly, tree_rx, tree_ry;",
        "    uint16_t tree_frames[6];",
        "    casa_jardim_item_t garden[4];",
        "    uint16_t helpers[6];",
        "    int16_t helper_ox, helper_oy, helper_sp;",
        "    casa_estacao_t stations[3];",
        "    int16_t door_ax, door_ay;",
        "} casa_tema_t;",
        "",
        "typedef struct {",
        "    const char *id;",
        "    const char *nome;",
        "    int16_t ox, oy;",
        "    uint8_t n_frames[CASA_CLIPS_N];",
        "    uint16_t frames[CASA_CLIPS_N][CASA_CLIP_MAX_FRAMES];",
        "} casa_ator_art_t;",
        "",
        f"extern const casa_sprite_t k_casa_sprites[{len(pool.sprites)}];",
        f"extern const uint8_t k_casa_blobs[{len(pool.blobs)}];",
        "extern const casa_tema_t k_casa_temas[CASA_TEMAS_N];",
        f"extern const casa_ator_art_t k_casa_atores[{len(actors)}];",
        "extern const uint16_t k_casa_done_sign[4];",
        "extern const uint16_t k_casa_done_icons[3];",
        "extern const uint16_t k_casa_lampiao;",
        "extern const uint16_t k_casa_vaso;",
    ]
    with open(OUT_H, "w", encoding="utf-8") as f:
        f.write("\n".join(h_lines) + "\n")

    c_lines = [
        '#include "casa_artes_dados.h"',
        "",
        f"const casa_sprite_t k_casa_sprites[{len(pool.sprites)}] = {{",
    ]
    for sp in pool.sprites:
        c_lines.append(
            f"    {{{sp['bx']}, {sp['by']}, {sp['w']}, {sp['h']}, {sp['n_pal']}, "
            f"{sp['pal_off']}u, {sp['data_off']}u, {sp['data_len']}u, {sp['raw_len']}u}},"
        )
    c_lines.append("};")
    c_lines.append("")
    c_lines.append(f"const uint8_t k_casa_blobs[{len(pool.blobs)}] = {{")
    for i in range(0, len(pool.blobs), 24):
        chunk = pool.blobs[i:i + 24]
        c_lines.append("    " + ", ".join(f"0x{b:02x}" for b in chunk) + ",")
    c_lines.append("};")
    c_lines.append("")
    c_lines.append("const casa_tema_t k_casa_temas[CASA_TEMAS_N] = {")
    for t in temas_c:
        df = ", ".join(str(x) for x in t["door_frames"])
        sf = ", ".join(str(x) for x in t["smoke_frames"])
        tf = ", ".join(str(x) for x in t["tree_frames"])
        gi = ", ".join(f"{{{s}, {x}, {y}}}" for s, x, y in t["garden_items"])
        hp = ", ".join(str(x) for x in t["helper_spr"])
        st = ", ".join(f"{{{s['ax']}, {s['ay']}, {s['px']}, {s['py']}, {s['prop_spr']}}}" for s in t["stations"])
        c_lines.append(
            f'    {{"{t["nome"]}", {t["shadow"]}, {t["backdrop"]}, {t["night"]}, {t["amber"]}, {t["fg"]}, '
            f'{t["door_x"]}, {t["door_y"]}, {{{df}}}, {t["smoke_x"]}, {t["smoke_y"]}, {{{sf}}}, '
            f'{t["tree_lx"]}, {t["tree_ly"]}, {t["tree_rx"]}, {t["tree_ry"]}, {{{tf}}}, '
            f'{{{gi}}}, {{{hp}}}, {t["helper_ox"]}, {t["helper_oy"]}, {t["helper_sp"]}, '
            f'{{{st}}}, {t["door_ax"]}, {t["door_ay"]}}},'
        )
    c_lines.append("};")
    c_lines.append("")
    c_lines.append(f"const casa_ator_art_t k_casa_atores[{len(actors)}] = {{")
    for a in actors:
        nf = ", ".join(str(len(c)) for c in a["clips"])
        fr_rows = []
        for c in a["clips"]:
            padded = c + [0] * (6 - len(c))
            fr_rows.append("{" + ", ".join(str(x) for x in padded) + "}")
        c_lines.append(f'    {{"{a["id"]}", "{a["nome"]}", {a["ox"]}, {a["oy"]}, {{{nf}}}, {{{", ".join(fr_rows)}}}}},')
    c_lines.append("};")
    c_lines.append("")
    c_lines.append(f"const uint16_t k_casa_done_sign[4] = {{{', '.join(str(x) for x in done_sign)}}};")
    c_lines.append(f"const uint16_t k_casa_done_icons[3] = {{{', '.join(str(x) for x in done_icons)}}};")
    c_lines.append(f"const uint16_t k_casa_lampiao = {lampiao};")
    c_lines.append(f"const uint16_t k_casa_vaso = {vaso};")

    with open(OUT_C, "w", encoding="utf-8") as f:
        f.write("\n".join(c_lines) + "\n")

    print(f"Gerado: {len(pool.sprites)} sprites unicos, blob={len(pool.blobs)} bytes ({len(pool.blobs)/1024:.1f} KiB)")


if __name__ == "__main__":
    build()
