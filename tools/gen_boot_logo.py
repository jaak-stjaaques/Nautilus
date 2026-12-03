#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Draw NAUTILUS's boot logo and pack it into a small RGB565 run-length bitmap: assets/nautilus-boot.png
(240 x 240), assets/logo.png (480 x 480) and firmware/gen/nautilus_boot_logo.h (what the firmware draws).

The logo: a nautilus shell cut in half, its chambers growing along a logarithmic spiral. Eight pearls lie on one ray,
one on each whorl: a Shepard tone's eight partials, an octave (a turn) apart."""

import math
from itertools import groupby
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFont

root = Path(__file__).resolve().parent.parent
S = 4                                   # drawn 4x larger, then shrunk: smooth edges
BG = (10, 12, 24)                       # the firmware's C_BG
PEARL = (236, 226, 216)                 # C_PEARL: the voices
PEARL_DIM = (96, 94, 104)
CORAL = (248, 164, 112)                 # C_CORAL: the climb
SEA = (104, 204, 200)                   # C_SEA: the air
LILAC = (184, 160, 240)
KEY = (236, 234, 228)


def mix(c, a, base=BG):
    return tuple(round(base[i] + (c[i] - base[i]) * a) for i in range(3))


img = Image.new("RGB", (240 * S, 240 * S), BG)
d = ImageDraw.Draw(img)

CX, CY = 122, 90                        # the shell's heart
GROW = 3.0                              # a turn makes the shell 3x wider (a real nautilus: ~3)
B = math.log(GROW) / (2 * math.pi)
END = 4.0 * math.pi + 1.1               # where the spiral ends: the aperture
A = 66 / math.exp(B * END)              # the outer edge's radius there: 66


def r_at(t):
    return A * math.exp(B * t)


def xy(t, r=None):
    r = r_at(t) if r is None else r
    return (CX + r * math.cos(t)) * S, (CY - r * math.sin(t)) * S


# --- the glow of the sea behind it
for rr, a in [(84, 0.05), (72, 0.08), (60, 0.11)]:
    d.ellipse([(CX - rr) * S, (CY - rr) * S, (CX + rr) * S, (CY + rr) * S], fill=mix(SEA, a))

# --- the whorls, outermost last; each chamber filled, the nacre paler toward the opening
T0 = END - 6 * math.pi
step = 2 * math.pi / 13                 # a chamber every 1/13 of a turn
t = END
chambers = []
while t - step > T0 + 2 * math.pi:
    chambers.append((t - step, t))
    t -= step
chambers.reverse()
for k, (ta, tb) in enumerate(chambers):
    outer = [xy(ta + (tb - ta) * i / 12) for i in range(13)]
    inner = [xy(tb - (tb - ta) * i / 12 - 2 * math.pi) for i in range(13)]
    u = k / max(1, len(chambers) - 1)
    fill = mix(PEARL, 0.10 + 0.32 * u) if k % 2 else mix(LILAC, 0.10 + 0.28 * u)
    if k == len(chambers) - 1:          # the living chamber, open
        fill = mix(CORAL, 0.22)
    d.polygon(outer + inner, fill=fill)
# the walls between the chambers (septa): curved toward the opening
for ta, tb in chambers[:-1]:
    ro, ri = r_at(tb), r_at(tb - 2 * math.pi)
    pts = []
    for i in range(11):
        f = i / 10
        r = ri + (ro - ri) * f
        bend = 0.16 * math.sin(math.pi * f)
        pts.append(xy(tb - bend, r))
    d.line(pts, fill=mix(PEARL, 0.75), width=round(1.1 * S), joint="curve")
# the shell's own line, the spiral, bright
spiral = [xy(T0 + (END - T0) * i / 900) for i in range(901)]
d.line(spiral, fill=PEARL, width=round(2.0 * S), joint="curve")
# the aperture's lip
d.line([xy(END), xy(END - 2 * math.pi)], fill=PEARL, width=round(2.0 * S))
# the siphuncle: a coral thread through the chambers' middles
siph = []
for i in range(400):
    tt = T0 + 2 * math.pi + (END - T0 - 2 * math.pi) * i / 399
    siph.append(xy(tt, (r_at(tt) + r_at(tt - 2 * math.pi)) / 2 + 0.5))
d.line(siph, fill=mix(CORAL, 0.7), width=round(1.0 * S), joint="curve")

# --- pearls on one ray, a whorl apart: a Shepard tone's partials, an octave apart (the window: the middle ones the
# brightest; the inner ones are too small to see, as the lowest partials are too quiet to hear)
RAY = END - 1.1 - 0.12
for k, w in enumerate([0.45, 1.0, 0.75, 0.35, 0.15]):
    tt = RAY - 2 * math.pi * k
    rr = r_at(tt) - (r_at(tt) - r_at(tt - 2 * math.pi)) * 0.5
    if rr < 1.2:
        continue
    size = min(rr * 0.42, 1.0 + 3.2 * w)
    x, y = xy(tt, rr)
    d.ellipse([x - (size + 1.2) * S, y - (size + 1.2) * S, x + (size + 1.2) * S, y + (size + 1.2) * S], fill=mix(CORAL, 0.4 + 0.6 * w))
    d.ellipse([x - size * S, y - size * S, x + size * S, y + size * S], fill=mix(KEY, 0.45 + 0.55 * w))

# --- the name, spaced
font = ImageFont.truetype(str(root / "assets/fonts/IBMPlexMono-Medium.ttf"), 24 * S)
text = "NAUTILUS"
gap = 5 * S
widths = [d.textlength(ch, font=font) for ch in text]
total = sum(widths) + gap * (len(text) - 1)
x = (240 * S - total) / 2
for ch, w in zip(text, widths):
    d.text((x, 168 * S), ch, font=font, fill=KEY)
    x += w + gap
small = ImageFont.truetype(str(root / "assets/fonts/IBMPlexMono-Medium.ttf"), 9 * S)
sub = "EVERY TURN AN OCTAVE"
d.text(((240 * S - d.textlength(sub, font=small)) / 2, 198 * S), sub, font=small, fill=mix(CORAL, 0.85))

image = img.resize((240, 240), Image.LANCZOS)
image = image.quantize(colors=56, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE).convert("RGB")
image.save(root / "assets/nautilus-boot.png")
image.resize((480, 480), Image.NEAREST).save(root / "assets/logo.png")

background = Image.new("RGB", image.size, image.getpixel((0, 0)))
left, top_, right, bottom = ImageChops.difference(image, background).getbbox()


def rgb565(pixel):
    red, green, blue = pixel
    return ((red >> 3) << 11) | ((green >> 2) << 5) | (blue >> 3)


pixels = map(rgb565, image.crop((left, top_, right, bottom)).get_flattened_data())
runs = []
for colour, group in groupby(pixels):
    n = sum(1 for _ in group)
    while n > 65535:
        runs.append((65535, colour))
        n -= 65535
    runs.append((n, colour))
lines = []
for start in range(0, len(runs), 6):
    lines.append("    " + ", ".join(f"{count}, 0x{colour:04x}" for count, colour in runs[start:start + 6]) + ",")
header = (
    "/* Generated by tools/gen_boot_logo.py (assets/nautilus-boot.png). */\n"
    f"#define BOOT_LOGO_X {left}u\n"
    f"#define BOOT_LOGO_Y {top_}u\n"
    f"#define BOOT_LOGO_WIDTH {right - left}u\n"
    f"#define BOOT_LOGO_HEIGHT {bottom - top_}u\n"
    "static const uint16_t boot_logo_runs[] = {\n"
    + "\n".join(lines) + "\n};\n"
)
(root / "firmware/gen/nautilus_boot_logo.h").write_text(header)
print(f"{len(runs)} runs, box {left},{top_} {right - left}x{bottom - top_}")
