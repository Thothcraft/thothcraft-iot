#!/usr/bin/env python3
"""Render the Thoth Cell mark (website cell-geometry.ts) to PNG/ICO
for the desktop app + room1 dashboard."""
from PIL import Image, ImageDraw

FACES = {
    "top": [(32, 6), (54.5, 19), (32, 32), (9.5, 19)],
    "left": [(9.5, 19), (32, 32), (32, 58), (9.5, 45)],
    "right": [(32, 32), (54.5, 19), (54.5, 45), (32, 58)],
}
LATTICE = [
    (24.5, 10.33, 47, 23.33), (17, 14.67, 39.5, 27.67),
    (39.5, 10.33, 17, 23.33), (47, 14.67, 24.5, 27.67),
    (9.5, 27.67, 32, 40.67), (9.5, 36.33, 32, 49.33),
    (17, 23.33, 17, 49.33), (24.5, 27.67, 24.5, 53.67),
    (32, 40.67, 54.5, 27.67), (32, 49.33, 54.5, 36.33),
    (39.5, 27.67, 39.5, 53.67), (47, 23.33, 47, 49.33),
]
# dark-background variant (matches phone launcher icon look)
COLORS = {
    "top": (0x3A, 0x37, 0x2E, 255),
    "left": (0xF4, 0xF1, 0xE9, 255),
    "right": (0xA3, 0x50, 0x2E, 255),
    "lat_light": (17, 17, 15, 71),       # on cream face
    "lat_dark": (244, 241, 233, 81),     # on dark/rust faces
    "nucleus": (0xF4, 0xF1, 0xE9, 255),
    "edge": (0xF4, 0xF1, 0xE9, 255),
    "bg": (0x24, 0x2B, 0x38, 255),       # rounded-square bg (matches launcher)
}


def render(size=512, with_bg=True):
    S = size / 64.0
    img = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    if with_bg:
        r = int(size * 0.18)
        d.rounded_rectangle([0, 0, size - 1, size - 1], radius=r, fill=COLORS["bg"])
    def pts(poly):
        return [(x * S, y * S) for x, y in poly]
    margin = 5  # scale cell to fill with padding
    pad = size * 0.16
    k = (size - 2 * pad) / 64.0
    off = pad

    def P(poly):
        return [(x * k + off, y * k + off) for x, y in poly]

    for face, col in (("top", COLORS["top"]), ("left", COLORS["left"]), ("right", COLORS["right"])):
        d.polygon(P(FACES[face]), fill=col)
    # lattice — lines 0-3 top face, 4-7 left face, 8-11 right face
    for i, (x1, y1, x2, y2) in enumerate(LATTICE):
        col = COLORS["lat_light"] if 4 <= i <= 7 else COLORS["lat_dark"]
        d.line([(x1 * k + off, y1 * k + off), (x2 * k + off, y2 * k + off)],
               fill=col, width=max(1, int(0.9 * k)))
    # nucleus at shared vertex (32,32)
    r = 4.2 * k
    cx, cy = 32 * k + off, 32 * k + off
    d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=COLORS["nucleus"])
    return img


for size, path in [
    (256, r"C:/Users/ggad/Desktop/thothcraft/thothcraft-omi/desktop/windows/resources/icon.png"),
    (256, r"C:/Users/ggad/Desktop/thothcraft/_rpi/thoth-cell-256.png"),
    (48, r"C:/Users/ggad/Desktop/thothcraft/_rpi/thoth-cell-48.png"),
]:
    render(size).save(path)
    print("wrote", path)

# multi-size .ico
img = render(256)
img.save(r"C:/Users/ggad/Desktop/thothcraft/thothcraft-omi/desktop/windows/resources/icon.ico",
         sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
print("wrote icon.ico")
