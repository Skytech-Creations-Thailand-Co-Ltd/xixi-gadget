"""Qi Bao Bao • layered weather mascot animation. Pillow 10+, NumPy."""

from pathlib import Path
from functools import lru_cache
import math, struct, zlib, zipfile, numpy as np
from PIL import Image, ImageDraw
from math import sin, cos, pi

N = [7, 8, 8, 4, 5, 8, 6, 6, 6, 8, 8, 8, 8, 8, 8, 8, 6, 6]
S = 2
cream = ("#fffdf2", "#fff8ed", "#b8c5dc")
sky = ("#d6f5ff", "#79caff", "#246cc8")
white = ("#ffffff", "#edf7ff", "#8fb8e8")
gold = ("#fff894", "#ffce46", "#eb8237")


def color(h):
    return np.array(list(bytes.fromhex(h[1:])))


@lru_cache(None)
def puff(w, h, palette, pear=0):
    w, h = int(w * S), int(h * S)
    y, x = np.mgrid[-h:h, -w:w]
    y = y / h
    x = x / w / (1 + pear * y)
    rad = np.sqrt(x * x + y * y)
    light = np.clip(0.32 + 0.21 * x + 0.36 * y + 0.65 * rad**4, 0, 1)
    a, b, c = map(color, palette)
    rgb = (
        a
        + (b - a) * np.minimum(1, light[..., None] * 1.85)
        + (c - b) * np.maximum(0, (light[..., None] - 0.54) / 0.46)
    )
    rgb += np.maximum(0, 1 - np.abs(rad - 0.955) * 40)[..., None] * 19
    return Image.fromarray(
        np.dstack(
            (np.clip(rgb, 0, 255), np.clip((1 - rad) * min(w, h), 0, 1) * 255)
        ).astype("uint8")
    )


def voice_cues(im, r, c):
    if r not in (6, 7, 8):
        return im
    # Hand-drawn state cues stay readable even at hatchling size.
    overlay = Image.new("RGBA", (576, 624))
    pen = ImageDraw.Draw(overlay)
    edge = "#184167"

    def oval(x, y, w, h, fill, outline=None, stroke=2):
        pen.ellipse(
            ((x - w) * 3, (y - h) * 3, (x + w) * 3, (y + h) * 3),
            fill,
            outline,
            stroke * 3,
        )

    def arc(x, y, k, start, end, color):
        for stroke, col in ((6, edge), (3, color)):
            pen.arc(
                ((x - k) * 3, (y - k) * 3, (x + k) * 3, (y + k) * 3),
                start,
                end,
                col,
                3 * stroke,
            )

    if r == 6:
        # A tiny cyan microphone at the ear and inward sound.
        x, y = 33, 99
        oval(x, y, 6, 11, "#5bfff2", edge)
        for w, col in ((7, edge), (3, "#b6fffa")):
            pen.line((x * 3, 111 * 3, x * 3, 119 * 3), col, w * 3)
            pen.line((26 * 3, 119 * 3, 40 * 3, 119 * 3), col, w * 3)
        arc(x, y + 3, 14, 0, 180, "#c4fffc")
        for i in range(3 - c % 3):
            arc(43, 97, 19 + i * 8, 145, 215, "#86fff4")
    if r == 7:
        x, y = 145, 45
        for n in range(1 + c % 3):
            arc(x, y, 14 + 10 * n, 218, 322, "#ffca4d")
        pen.line((x * 3, y * 3, x * 3, (y + 14) * 3), edge, 6 * 3)
        oval(x, y, 5, 5, "#ffcf61", edge)
    if r == 8:
        oval(122, 57, 3, 3, "#fff", edge, 1)
        oval(132, 48, 5, 5, "#fff", edge, 1)
        oval(150, 29, 30, 17, "#fff", edge)
        for i in range(1 + c // 2):
            oval(136 + 14 * i, 29, 4, 4, "#344582")
    im.alpha_composite(overlay.resize(im.size, Image.Resampling.LANCZOS))
    return im


def draw(s, r, c):
    t = 2 * pi * c / N[r]
    a, b = sin(t), cos(t)
    run = r in (1, 2)
    side = -1 if r == 2 else 1 if r == 1 else 0
    asleep = r == 13 or (r == 17 and c == 5)
    low = r == 17 and c == 4
    sad = r in (5, 12) or (r == 17 and c in (3, 4))
    full = r == 17 and c == 0
    jump = r in (4, 15)
    lean = side * 6 + (-5 * a if r in (3, 5, 14) else 0)
    dy = -round((18 if jump else 6 if run else 0) * abs(sin(t / 2 if jump else t))) + (
        4 if sad else 0
    )
    im = Image.new("RGBA", (192 * S, 208 * S))

    def stamp(x, y, w, h, p=cream, angle=0, pear=0):
        tile = puff(w, h, p, pear)
        if angle:
            tile = tile.rotate(angle, expand=True, resample=Image.Resampling.BILINEAR)
        im.alpha_composite(
            tile, (round(x * S - tile.width / 2), round(y * S - tile.height / 2))
        )

    d = ImageDraw.Draw(im)

    def box(x, y, w, h):
        return tuple(int(i * S) for i in (x - w, y - h, x + w, y + h))

    def dot(x, y, w, h, col):
        d.ellipse(box(x, y, w, h), fill=col)

    def arc(x, y, w, h, st, en, col, width=2):
        d.arc(box(x, y, w, h), st, en, fill=col, width=round(width * S))

    def star(x, y, sz):
        d.polygon(
            [
                (
                    int((x + cos(i * pi / 4) * sz * (0.36 if i % 2 else 1)) * S),
                    int((y + sin(i * pi / 4) * sz * (0.36 if i % 2 else 1)) * S),
                )
                for i in range(8)
            ],
            fill="#ffbb35",
        )
        dot(x, y, sz * 0.34, sz * 0.34, "#fffbd7")

    def cloud(x, y, k):
        for u, v, w, h in [
            (-13, 0, 10, 7),
            (13, 0, 10, 7),
            (0, -4, 13, 11),
            (0, 2, 18, 6),
        ]:
            stamp(x + u * k, y + v * k, w * k, h * k, white)

    # Short articulated legs and arms behind a pear-shaped body.
    for sign in [-1, 1]:
        stride = sign * a if run else 0
        stamp(
            96 + sign * 19 + stride * 11,
            181 - abs(stride) * 6,
            18,
            13,
            cream,
            18 * stride,
        )
        lift = 0
        if r == 6 and sign == -1:
            lift = 37 + a * 4
        elif jump or r == 14:
            lift = 36 + 8 * b
        elif run:
            lift = 15 + sign * 14 * b
        elif r == 16:
            lift = 22 + sign * 11 * a
        stamp(
            96 + sign * (52 + lift * 0.22),
            137 - lift,
            12,
            23,
            cream,
            sign * (24 + lift * 2.26),
        )
    chest = 121 + dy * 0.08 + 3 * asleep + 1.4 * a
    stamp(
        96, chest, 48 + int(full) * 3, 61 - (7 - s) * 1.3 - 5 * asleep, cream, pear=0.17
    )
    stamp(96 + side * 5, 151 + 1.3 * a, 34, 25, ("#e3f5ff", "#b4defd", "#74acde"))
    x = 96 + lean + 1.5 * a
    y = 108 + round(2 * b) + 5 * sad + 7 * asleep
    if r == 6:
        x -= 7 + 2 * a
        y += 2 * b
    if r == 8:
        x += 3
        y -= 3
    # Curled lobes make up the cloud crown. The little sun rises with age.
    hy = y - 49 + sin(t + 0.6) * 1.5
    for sign in (-1, 1):
        stamp(x + sign * 56, hy + 12, 27, 26, sky)
        stamp(x + sign * 60, hy + 24, 28, 16, sky, sign * 16)
        stamp(x + sign * 36, hy - 4, 26, 28, sky)
    stamp(x, hy - 10, 33, 33, sky)
    for sign in (-1, 1):
        stamp(x + sign * 34, hy + 11, 29, 12, sky, -sign * 13)
        if s >= 2:
            cloud(x + sign * 42, hy + 9, 0.59 + s * 0.05)
    sx = x + 27
    sy = hy - 18 + (7 - s) * 1.25
    for j in range(8):
        q = pi * j / 4 + t * 0.12
        dot(sx + 14 * cos(q), sy + 14 * sin(q), 1.35, 1.35, "#ffd340")
    stamp(sx, sy, 10, 10, gold)
    cloud(x + 14, hy - 5, 0.84 + s * 0.025)
    if s >= 4:
        star(x - 22, hy - 13, 4 + s * 0.4)
    if s >= 5:
        star(x - 31, hy - 5, 3)
    if s >= 6:
        for sign in (-1, 1):
            stamp(x + sign * 64, hy + 38, 3.2, 5, sky)
    if s == 7:
        for j, col in enumerate(["#ff91a4", "#ffd259", "#9ef2d1"]):
            arc(96, 166, 17 - j * 4, 15 - j * 4, 181, 359, col, 3)
    # Pupil motion and expressions.
    gaze = (c + 8 * (r == 10)) * pi / 8
    gx = 5 * sin(gaze) if r in (9, 10) else -5 if r == 6 else 5 if r == 8 else 0
    gy = -4 * cos(gaze) if r in (9, 10) else -5 if r == 8 else 3 if sad else 0
    shut = asleep or full or (r == 0 and c == 3) or (r == 14 and 1 <= c <= 5)
    for sign in (-1, 1):
        ex = x + sign * 18 + gx
        ey = y + gy
        stamp(x + sign * 29, y + 9, 10, 6, ("#ffdfdb", "#ffb2bc", "#ffdee1"))
        if shut:
            arc(ex, ey, 5, 3, 5 if asleep else 185, 175 if asleep else 355, "#432c38")
        elif low:
            for k in (-1, 1):
                d.line(
                    ((ex - 4) * S, (ey - 4 * k) * S, (ex + 4) * S, (ey + 4 * k) * S),
                    "#4d3b46",
                    2 * S,
                )
        else:
            dot(ex, ey, 5.2, 6.4, "#30232c")
            dot(ex - 1.6, ey - 2.6, 1.6, 1.55, "#fff")
            dot(ex + 2, ey + 3, 0.9, 0.85, "#a77764")
    if sad:
        arc(x, y + 8, 5, 3, 197, 343, "#624550")
    elif r == 3 and c != 3:
        w, h = [(10, 9), (7, 2), (5, 6)][c]
        dot(x, y + 9, w, h, "#572335")
        if c != 1:
            dot(x, y + 9 + h * 0.48, w * 0.63, h * 0.43, "#ff8a94")
    elif r == 8:
        dot(x, y + 7, 4, 1.4, "#432c38")
        stamp(x + 10, y + 19 + 1.3 * b, 9, 12, cream, 33)
    elif r in (15, 16) or (r == 11 and c < 6):
        h = 3 + 2.1 * b
        dot(x, y + 6, 4.5, h, "#632735")
        dot(x, y + 6 + h * 0.45, 2.6, h * 0.42, "#ff9192")
    else:
        arc(x, y + 2, 5, 4, 18, 162, "#392a35", 1.6)
    if r in (11, 12) or full or (r == 17 and c == 3):
        by = 155 - (20 * abs(a) if r == 11 else 0)
        d.pieslice(box(96, by, 21, 15), 0, 180, fill="#278db6")
        dot(96, by, 21, 4, "#68d0e5")
        if r == 11 or full:
            for j in range(8 - c):
                stamp(82 + j * 4, by - 3 - j % 3, 4, 4, gold)
        for sign in (-1, 1):
            stamp(96 + sign * 23, by + 4, 8, 9)
    if sad:
        stamp(x + 23, y + 8 + 8 * (c % 4) / 4, 3.5, 5, sky)
    if asleep:
        stamp(x + 14 + c, y - 1 - c, 5 + c * 0.55, 5 + c * 0.55, white)
    if r == 14:
        u = x + 48
        v = 52 - c * 3
        for sign in (-1, 1):
            dot(u + sign * 5, v, 6, 6, "#ff7196")
        d.polygon(
            [(S * (u - 11), S * v), (S * (u + 11), S * v), (S * u, S * (v + 12))],
            fill="#ff7196",
        )
    if r == 15 or (r == 17 and c == 1):
        for j in range(4):
            star(27 + 138 * (j % 2), 127 + j * 13 - 4 * c, 6 + 2 * sin(t + j))
    if r == 16:
        for j, col in enumerate(["#ff8daf", "#ffd967", "#91ecc1", "#61bcff"]):
            arc(
                96,
                160,
                42 - j * 5,
                29 - j * 4,
                180,
                186 + int(170 * sin(t / 2)),
                col,
                5,
            )
    k = [0, 0.64, 0.72, 0.78, 0.85, 0.90, 0.95, 0.99][s] * (
        0.91 if run or jump or r == 3 else 1
    )
    im = im.resize((round(192 * k), round(208 * k)), Image.Resampling.LANCZOS)
    out = Image.new("RGBA", (192, 208))
    out.alpha_composite(im, ((192 - im.width) // 2, 194 - round(194 * k) + dy))
    voice_cues(out, r, c)
    # Quantize before packing so the downloadable PNGs fit on the board.
    pixels = np.asarray(out).copy()
    pixels[:, :, :3] = (pixels[:, :, :3] // 12) * 12 + 3
    pixels[:, :, 3] = np.where(pixels[:, :, 3] < 12, 0, pixels[:, :, 3])
    return Image.fromarray(pixels)


def le(*v):
    return struct.pack("<" + "I" * len(v), *v)


def enc(im):
    a = np.asarray(im, dtype=np.uint32)
    v = (
        a[:, :, :3] * a[:, :, 3:]
        + np.array([5, 11, 24], dtype=np.uint32) * (255 - a[:, :, 3:])
        + 127
    ) // 255
    raw = (
        (((v[:, :, 0] >> 3) << 11) | ((v[:, :, 1] >> 2) << 5) | (v[:, :, 2] >> 3))
        .astype("<u2")
        .tobytes()
    )
    z = zlib.compressobj(9, zlib.DEFLATED, -15)
    q = z.compress(raw) + z.flush()
    assert zlib.decompress(q, -15) == raw
    return q


def pack(blobs):
    off = [414]
    for v in blobs:
        off.append(off[-1] + len(v))
    return (
        b"XPT2"
        + le(1, 88, off[-1])
        + le(*off)
        + b"uploaded".ljust(25, b"\0")
        + b"Qi Bao Bao".ljust(17, b"\0")
        + b"".join(blobs)
    )


if __name__ == "__main__":
    prev = Image.new("RGB", (192 * 7, 208 * 3), "#192c48")
    bonus = bytearray()
    table = []
    base = bytearray()
    idx = [36]
    bad = []
    unique = set()
    for s in range(1, 8):
        atlas = Image.new("RGBA", (1536, 2288))
        blobs = []
        table.append(len(bonus))
        for r, n in enumerate(N):
            for c in range(8 if r < 11 else n):
                im = draw(s, r, c) if c < n else Image.new("RGBA", (192, 208))
                if c < n:
                    x, y, u, v = im.getbbox()
                    if min(x, y, 192 - u, 208 - v) < 2:
                        bad.append((s, r, c))
                q = enc(im)
                if c < n:
                    assert q not in unique, (s, r, c)
                    unique.add(q)
                if r < 11:
                    atlas.paste(im, (192 * c, 208 * r))
                    blobs.append(q)
                else:
                    bonus.extend(q)
                    table.append(len(bonus))
                if (r, c) in [(0, 6), (1, 3), (16, 3)]:
                    prev.paste(im, (192 * (s - 1), 208 * ([0, 1, 16].index(r))), im)
        atlas.save(f"{s:03}.png")
        p = pack(blobs)
        base.extend(p)
        idx.append(len(base) + 36)

    data = b"XPG1" + le(*idx) + base
    Path("qibao.xpt2").write_bytes(data)
    total = len(data) + 8 + len(table) * 4 + len(bonus)
    print(len(table), total, len(data), len(bad), bad[:6])
    assert len(table) == 371 and total < 0xF20000 and len(data) < 5242880
    Path("pets.bin").write_bytes(data + b"FXD1" + le(total, *table) + bonus)
    prev.save("preview.png")
    with zipfile.ZipFile("QiBaoBao.zip", "w") as f:
        for i in range(1, 8):
            f.writestr(zipfile.ZipInfo(f"{i:03}.png"), Path(f"{i:03}.png").read_bytes())
    assert not bad and len(unique) == 882
    print(total, "unique", len(unique), "bounds", len(bad), bad[:16])
