"""Builds src/app/track-finance.ico: the sidebar's brand mark (accent rounded square, white "tf").

Each size is drawn on its own at 8x and downsampled, so the small sizes stay crisp.
Run: python tools/make_icon.py   (needs Pillow and Segoe UI Bold)
"""
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ACCENT = (0x5B, 0x4B, 0xDB, 255)  # theme accent (Theme.cpp)
FONT = "C:/Windows/Fonts/segoeuib.ttf"
SIZES = [16, 20, 24, 32, 40, 48, 64, 128, 256]
SS = 8
OUT = Path(__file__).resolve().parent.parent / "src" / "app" / "track-finance.ico"


def render(size: int) -> Image.Image:
    s = size * SS
    img = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    pad = 0 if size <= 20 else round(s / 32)  # small sizes use the whole cell
    d.rounded_rectangle([pad, pad, s - 1 - pad, s - 1 - pad], radius=round(s * 0.24), fill=ACCENT)

    font = ImageFont.truetype(FONT, round(s * 0.62))
    l, t, r, b = d.textbbox((0, 0), "tf", font=font)
    x = (s - (r - l)) / 2 - l
    y = (s - (b - t)) / 2 - t
    d.text((x, y), "tf", font=font, fill=(255, 255, 255, 255))
    return img.resize((size, size), Image.LANCZOS)


def main() -> None:
    images = [render(n) for n in SIZES]
    images[-1].save(OUT, format="ICO", sizes=[(n, n) for n in SIZES], append_images=images[:-1])
    print(f"wrote {OUT}")


if __name__ == "__main__":
    main()
