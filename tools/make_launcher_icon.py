"""Draws the launcher's icon, launcher/raidou.ico: an original emblem made entirely by this script (nothing from the
game): a round crest, a gold ring on ink with a five-petal blossom inside and a crimson heart.

  python tools/make_launcher_icon.py [--out launcher/raidou.ico] [--preview <sheet.png>]

Every size (16, 24, 32, 48, 64, 128, 256) is drawn on its own, 8x supersampled and then reduced, so the small ones
stay crisp: below 48 px the petals lose their notches and the fine inner ring is left out. --preview also writes a
sheet of all sizes (1x and 4x, on dark and light) to check them by eye. Needs Pillow.
"""
import argparse
import math
import os

from PIL import Image, ImageDraw

INK = (0x15, 0x13, 0x1A, 255)
GOLD = (0xC8, 0xA1, 0x5A, 255)
GOLD_DIM = (0x8C, 0x73, 0x40, 255)
CRIMSON = (0xA3, 0x33, 0x3D, 255)
SIZES = (16, 24, 32, 48, 64, 128, 256)
SS = 8   # supersampling factor


def ellipse(cx, cy, a, b, angle, n=128):
    """The outline of an ellipse with half-axes a (along angle) and b, as polygon points."""
    ca, sa = math.cos(angle), math.sin(angle)
    pts = []
    for i in range(n):
        t = 2 * math.pi * i / n
        x, y = a * math.cos(t), b * math.sin(t)
        pts.append((cx + x * ca - y * sa, cy + x * sa + y * ca))
    return pts


def disc(d, cx, cy, r, fill):
    d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=fill)


def emblem(size):
    big = size * SS
    img = Image.new('RGBA', (big, big), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    c = big / 2
    detail = size >= 48
    px = SS   # one output pixel, in supersampled units

    # The ink disc and the gold ring round it (at least ~1.3 px wide at 16 px).
    r_disc = c - 0.25 * px
    disc(d, c, c, r_disc, INK)
    ring = max(0.075 * big, 1.3 * px)
    r_ring = r_disc - (0.03 * big if detail else 0.35 * px)
    disc(d, c, c, r_ring, GOLD)
    disc(d, c, c, r_ring - ring, INK)
    if detail:   # a fine dim ring inside, like the second line of a crest
        r_fine = r_ring - ring - 0.045 * big
        disc(d, c, c, r_fine, GOLD_DIM)
        disc(d, c, c, r_fine - max(0.012 * big, 0.8 * px), INK)

    # Five petals: ellipses pointing outwards, one straight up.
    dist = 0.18 * big if detail else 0.17 * big
    a = 0.122 * big if detail else 0.14 * big     # half length (radial)
    b = 0.098 * big if detail else 0.105 * big    # half width
    for k in range(5):
        ang = -math.pi / 2 + k * 2 * math.pi / 5
        d.polygon(ellipse(c + dist * math.cos(ang), c + dist * math.sin(ang), a, b, ang), fill=GOLD)
    if detail:
        for k in range(5):
            ang = -math.pi / 2 + k * 2 * math.pi / 5
            # a notch at each tip (a blossom, not a star) ...
            tip = dist + a
            disc(d, c + tip * math.cos(ang), c + tip * math.sin(ang), 0.03 * big, INK)
            # ... and a thin ink line between neighbouring petals, from the heart outwards
            mid = ang + math.pi / 5
            w = max(0.014 * big, 0.9 * px)
            r0, r1 = 0.06 * big, dist + 0.2 * a
            d.line([(c + r0 * math.cos(mid), c + r0 * math.sin(mid)), (c + r1 * math.cos(mid), c + r1 * math.sin(mid))],
                   fill=INK, width=int(round(w)))

    # The heart: crimson, with an ink rim when there is room for one.
    r_heart = 0.07 * big if detail else 0.075 * big
    if detail:
        disc(d, c, c, r_heart + 0.022 * big, INK)
    disc(d, c, c, r_heart, CRIMSON)
    return img.resize((size, size), Image.Resampling.LANCZOS)


def preview(frames, path):
    pad = 12
    w = sum(s * 4 + pad for s in SIZES) + pad
    h = 2 * (256 * 4 // 4 + 0) + 4 * pad + 2 * 64 * 4
    sheet = Image.new('RGBA', (max(w, 1400), 1500), (0xE9, 0xE2, 0xD0, 255))
    dark = Image.new('RGBA', (sheet.width, sheet.height // 2), INK)
    sheet.paste(dark, (0, 0))
    for row, y0 in ((0, pad), (1, sheet.height // 2 + pad)):
        x = pad
        for s, im in zip(SIZES, frames):   # 1x
            sheet.alpha_composite(im, (x, y0))
            x += s + pad
        x = pad
        y = y0 + 256 + pad
        for s, im in zip(SIZES[:5], frames[:5]):   # 4x, nearest: the pixels as they are
            up = im.resize((s * 4, s * 4), Image.Resampling.NEAREST)
            sheet.alpha_composite(up, (x, y))
            x += s * 4 + pad
    sheet.save(path)


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--out', default=os.path.join(here, '..', 'launcher', 'raidou.ico'))
    ap.add_argument('--preview', help='also write a sheet of all sizes to this PNG')
    args = ap.parse_args()
    frames = [emblem(s) for s in SIZES]
    out = os.path.normpath(args.out)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    frames[-1].save(out, format='ICO', sizes=[(s, s) for s in SIZES], append_images=frames[:-1])
    with Image.open(out) as ico:   # each size must be our own drawing, not a reduction of the 256 one
        got = sorted(ico.info.get('sizes', set()))
        assert got == [(s, s) for s in SIZES], got
        for s, f in zip(SIZES, frames):
            ico.size = (s, s)
            assert ico.convert('RGBA').tobytes() == f.tobytes(), f'{s} px frame differs'
    print(f'{out}: {", ".join(str(s) for s in SIZES)} px')
    if args.preview:
        preview(frames, args.preview)
        print(f'preview: {args.preview}')


if __name__ == '__main__':
    main()
