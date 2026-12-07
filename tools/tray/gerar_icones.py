#!/usr/bin/env python3
"""Gera os icones pixel art do Clawd (clawd.ico, clawd_on.ico, clawd_off.ico)."""
from pathlib import Path
from PIL import Image, ImageDraw

OUT_DIR = Path(__file__).resolve().parent / "assets"
OUT_DIR.mkdir(parents=True, exist_ok=True)

# 16x16 pixel art do Clawd (caranguejinho coral)
# . = transparente, B = fundo escuro, C = coral principal, L = coral claro,
# D = coral sombra, E = olho escuro, T = tela/antena
GRID = [
    "................",
    "....BBBBBBBB....",
    "..BBBBBBBBBBBB..",
    ".BBBBBBBBBBBBBB.",
    ".BBBBLLLLLLBBBB.",
    ".BBBLCCCCCCLBBB.",
    ".BBCCCCCCCCCCBB.",
    ".BCCCCCCCCCCCCB.",
    ".BCCECCCCCCECCB.",
    ".BCCECCCCCCECCB.",
    ".BCCCCCCCCCCCCB.",
    ".BBDDDDDDDDDDBB.",
    ".BBBDDBDDDBDBBB.",
    "..BBDDBBBBDDDB..",
    "....BBBBBBBB....",
    "................",
]

PALETTE = {
    ".": (0, 0, 0, 0),
    "B": (22, 18, 28, 255),       # fundo escuro arredondado
    "L": (244, 152, 122, 255),    # highlight coral
    "C": (224, 122, 95, 255),     # coral Clawd
    "D": (176, 84, 62, 255),      # sombra / patinhas
    "E": (26, 20, 18, 255),       # olhos
}


def make_icon(badge_color=None) -> Image.Image:
    base = Image.new("RGBA", (16, 16), (0, 0, 0, 0))
    px = base.load()
    for y, row in enumerate(GRID):
        for x, ch in enumerate(row):
            px[x, y] = PALETTE[ch]

    img = base.resize((256, 256), Image.Resampling.NEAREST)
    if badge_color is not None:
        draw = ImageDraw.Draw(img)
        # Borda escura + bolinha de status no canto inferior direito
        draw.ellipse((164, 164, 252, 252), fill=(18, 16, 22, 255))
        draw.ellipse((176, 176, 240, 240), fill=badge_color)
    return img


def save_ico(img: Image.Image, path: Path) -> None:
    sizes = [(16, 16), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)]
    img.save(path, format="ICO", sizes=sizes)


def main() -> None:
    base = make_icon(None)
    on = make_icon((64, 224, 128, 255))     # verde vivo
    off = make_icon((239, 68, 68, 255))     # vermelho

    save_ico(base, OUT_DIR / "clawd.ico")
    save_ico(on, OUT_DIR / "clawd_on.ico")
    save_ico(off, OUT_DIR / "clawd_off.ico")
    base.save(OUT_DIR / "clawd_preview.png")
    print("Icones gerados em:", OUT_DIR)


if __name__ == "__main__":
    main()
