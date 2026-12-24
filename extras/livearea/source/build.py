#!/usr/bin/env python3
"""Rebuild the packaged LiveArea art.

title.png is the game's blackopstitle_ipad texture. key_art.jpg is the same key art without the logo;
it only fills in what the logo hides.

Usage: build.py [preview.png]
Requires Pillow and NumPy. Bump content-rev in template.xml whenever the art changes.
"""

import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageOps

SOURCE = Path(__file__).resolve().parent
OUT = SOURCE.parent
LOGO_BOX = (500, 335, 1540, 775)  # logo bounds in title.png
FACE_X = 1022  # horizontal centre of the zombie in title.png
KEY_ART_SCALE, KEY_ART_X, KEY_ART_Y = 0.7405, 276.2, 19.1  # title = key_art * scale + (x, y)
EMBLEM_BOX = (690, 540, 930, 670)  # insignia on the chest in key_art.jpg, painted out
BG_SCALE = 0.42  # with BG_TOP, keeps the face between the page icons (end at y=68) and the gate (starts at y=134)
BG_TOP = -30
GATE_SIZE = (280, 158)
GATE_LOGO = (140, 61, 180)  # centre x, centre y, width; the shell leaves y=5-117 free between its border and Start
SMOKE_BOX = (140, 55, 620, 325)  # plain red smoke in title.png


def save(image, name):
    """The shell only accepts 8-bit indexed PNGs."""
    if image.mode == "RGBA":
        indexed = image.quantize(256, method=Image.Quantize.FASTOCTREE)
    else:
        palette = image.quantize(256, method=Image.Quantize.MEDIANCUT, kmeans=3)
        indexed = image.quantize(palette=palette, dither=Image.Dither.FLOYDSTEINBERG)
    indexed.save(OUT / name, optimize=True, bits=8)


def extract_logo(title):
    """The logo is neutral grey while the art behind it is pure red, so min(r, g, b) isolates it."""
    key = np.asarray(title.crop(LOGO_BOX)).astype(float).min(axis=2)
    alpha = np.clip((key - 10) * 3, 0, 255)
    logo = Image.fromarray(np.dstack([key, key, key, alpha]).astype("uint8"))
    return logo.crop(logo.getbbox())


def match_levels(source, reference, values):
    """Monotonic grade that gives `source` the tonal distribution of `reference`, applied to `values`."""
    quantiles = np.linspace(0, 1, 400)
    x, unique = np.unique(np.quantile(source, quantiles), return_index=True)
    return np.interp(values, x, np.quantile(reference, quantiles)[unique])


def build_background(title):
    """Replace the logo with the matching piece of key_art.jpg, graded to the title's red palette."""
    key_art = Image.open(SOURCE / "key_art.jpg").convert("L")
    emblem = Image.new("L", key_art.size, 255)
    ImageDraw.Draw(emblem).rectangle(EMBLEM_BOX, fill=0)
    emblem = emblem.filter(ImageFilter.GaussianBlur(18))
    key_art = ImageChops.multiply(key_art, emblem)
    inverse = (1 / KEY_ART_SCALE, 0, -KEY_ART_X / KEY_ART_SCALE, 0, 1 / KEY_ART_SCALE, -KEY_ART_Y / KEY_ART_SCALE)
    clean = np.asarray(key_art.transform(title.size, Image.Transform.AFFINE, inverse, Image.BICUBIC)).astype(float)

    art = np.asarray(title).astype(float)
    x0, y0, x1, y1 = LOGO_BOX
    mask = Image.new("L", title.size, 0)
    ImageDraw.Draw(mask).rounded_rectangle((x0 - 25, y0 - 22, x1 + 20, y1 + 20), 30, fill=255)
    mask = np.asarray(mask.filter(ImageFilter.GaussianBlur(9))).astype(float)[..., None] / 255

    # Grade using the sleeves and shoulders, which both images show around the logo.
    overlap = np.zeros(clean.shape, bool)
    overlap[230:900, 330:1720] = True
    overlap[y0 - 40 : y1 + 40, x0 - 40 : x1 + 40] = False
    patch = np.dstack([match_levels(clean[overlap], art[..., c][overlap], clean) for c in range(3)])
    art = Image.fromarray((art * (1 - mask) + patch * mask).clip(0, 255).astype("uint8"))

    art = art.resize((round(title.width * BG_SCALE), round(title.height * BG_SCALE)), Image.LANCZOS)
    left = round(FACE_X * BG_SCALE) - 420
    art = np.asarray(art.crop((left, BG_TOP, left + 840, BG_TOP + 500))).astype(float)
    return Image.fromarray(art.astype("uint8"))


def place_logo(logo, size, center_x, center_y, logo_width):
    """The logo on a transparent canvas, at 4x the final size."""
    logo = logo.resize((logo_width * 4, round(logo.height * logo_width * 4 / logo.width)), Image.LANCZOS)
    layer = Image.new("RGBA", (size[0] * 4, size[1] * 4))
    layer.alpha_composite(logo, (round(center_x * 4 - logo.width / 2), round(center_y * 4 - logo.height / 2)))
    return layer


def logo_shadow(layer, blur, strength):
    shadow = layer.getchannel("A").filter(ImageFilter.MaxFilter(11)).filter(ImageFilter.GaussianBlur(blur))
    return shadow.point(lambda value: min(255, int(value * strength)))


def build_gate(logo):
    """Only the logo and its shadow: the background shows through the rest of the gate."""
    layer = place_logo(logo, GATE_SIZE, *GATE_LOGO)
    gate = Image.new("RGBA", layer.size)
    gate.putalpha(logo_shadow(layer, 10, 1.2))
    gate.alpha_composite(layer)
    return gate.resize(GATE_SIZE, Image.LANCZOS)


def build_icon(title, logo):
    """The logo over the title's red smoke, with a margin so the round bubble does not cut it."""
    layer = place_logo(logo, (128, 128), 64, 64, 100)
    smoke = ImageOps.fit(title.crop(SMOKE_BOX), layer.size, Image.LANCZOS)
    y, x = np.mgrid[0 : layer.height, 0 : layer.width]
    distance = np.hypot(x / 4 - 64, y / 4 - 64) / 72
    shade = np.clip(1.3 - 0.85 * distance**1.5, 0.12, 1)
    icon = Image.fromarray((np.asarray(smoke) * shade[..., None]).astype("uint8"))
    for blur, strength in ((20, 0.9), (4, 1.3)):
        icon.paste((0, 0, 0), (0, 0), logo_shadow(layer, blur, strength))
    icon.paste(layer, (0, 0), layer)
    return icon.resize((128, 128), Image.LANCZOS).filter(ImageFilter.UnsharpMask(0.8, 50, 0))


def main():
    title = Image.open(SOURCE / "title.png").convert("RGB")
    background = build_background(title)
    logo = extract_logo(title)
    gate = build_gate(logo)
    icon = build_icon(title, logo)

    width = round(title.height * 960 / 544)
    left = FACE_X - width // 2
    boot = title.crop((left, 0, left + width, title.height)).resize((960, 544), Image.LANCZOS)

    save(background, "bg0.png")
    save(gate, "startup.png")
    save(boot, "pic0.png")
    save(icon, "icon0.png")

    if len(sys.argv) > 1:
        screen = Image.new("RGB", (960, 544))
        for name, position in (("bg0", (60, 44)), ("startup", (340, 183))):
            layer = Image.open(OUT / f"{name}.png").convert("RGBA")
            screen.paste(layer, position, layer)
        screen.save(sys.argv[1])


if __name__ == "__main__":
    main()
