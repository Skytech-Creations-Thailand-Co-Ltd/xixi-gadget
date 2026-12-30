# SPDX-License-Identifier: Apache-2.0
"""
lagoon.py - procedural chibi sticker pets (Pearl, Taro, Pip, Rumi, Miso).

Original artwork code for the ESP32 lagoon sample.  No external assets, no
fonts, no file IO, no network: every pixel is produced by Pillow's
``ImageDraw`` primitives, so the module stays importable on the tiny Python
builds the sample ships with.

Usage
-----
    from PIL import Image, ImageDraw
    import lagoon

    img = Image.new("RGBA", (96, 104), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    lagoon.draw(d, 5, 48, 51, 0, 0, False, 0.0, 0.0, "idle")

Parameters of ``draw``
----------------------
d       PIL.ImageDraw.ImageDraw bound to a 96x104 RGBA image
pet     5 = Pearl  (rose axolotl)
        6 = Taro   (tan capybara)
        7 = Pip    (lemon bumblebee)
        8 = Rumi   (cornflower-blue baby triceratops)
        9 = Miso   (calico kitten)
x, y    sprite centre, normally (48, 51); the caller nudges y on jumps
dx, dy  eye gaze offset, signed -3..3
blink   close the eyes
step    walk-cycle phase, -1..1 (feet, tail, ears)
wave    0..1, raises one paw (one wing for Pip)
mood    idle | run | jump | wave | wait | sad | review

The caller owns timing, scaling and sheet assembly.  All ink stays inside
x +- 42 / y +- 40 of the centre and everything outside the silhouette stays
fully transparent.
"""

from math import asin, atan2, cos, pi, radians, sin
from typing import TYPE_CHECKING

if TYPE_CHECKING:  # pragma: no cover - typing only, never imported at runtime
    from PIL import ImageDraw

__all__ = ["draw", "INK", "MOODS"]

# --------------------------------------------------------------------------
# palette
# --------------------------------------------------------------------------
INK = (21, 23, 45, 255)          # the single bold outline colour
WHITE = (255, 255, 255, 255)
BLUSH = (255, 168, 186, 255)
TONGUE = (238, 118, 142, 255)
MOODS = ("idle", "run", "jump", "wave", "wait", "sad", "review")

OUT_W = 2          # outline thickness of the main silhouette
RIM_W = 2          # thickness of the pastel rim light


# --------------------------------------------------------------------------
# tiny drawing helpers (all coordinates are absolute image coordinates)
# --------------------------------------------------------------------------
def _clamp(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)


def _epts(cx, cy, rx, ry, a0, a1, n=24):
    """Points on an ellipse between two angles.

    Angles follow the ImageDraw convention: 0 deg is 3 o'clock and they grow
    clockwise on screen (y points down), so 90 deg is the bottom.
    """
    return [
        (
            cx + rx * cos(radians(a0 + (a1 - a0) * i / n)),
            cy + ry * sin(radians(a0 + (a1 - a0) * i / n)),
        )
        for i in range(n + 1)
    ]


def _ell(d, cx, cy, rx, ry, fill=None, outline=INK, width=OUT_W):
    d.ellipse([cx - rx, cy - ry, cx + rx, cy + ry],
              fill=fill, outline=outline, width=width)


def _ell_outline(d, cx, cy, rx, ry, width=OUT_W):
    d.ellipse([cx - rx, cy - ry, cx + rx, cy + ry],
              fill=None, outline=INK, width=width)


def _poly(d, pts, fill=None, outline=INK, width=OUT_W):
    d.polygon(pts, fill=fill, outline=outline, width=width)


def _rrect(d, x0, y0, x1, y1, r, fill=None, outline=INK, width=OUT_W):
    d.rounded_rectangle([x0, y0, x1, y1], radius=r,
                        fill=fill, outline=outline, width=width)


def _shadow(d, cx, cy, rx, ry, a0, a1, color, n=28):
    """Hard cel shadow: the elliptical segment between two angles.

    The straight chord closes the shape, so the shadow always ends exactly on
    the silhouette edge - no clipping masks needed.
    """
    d.polygon(_epts(cx, cy, rx, ry, a0, a1, n), fill=color)


def _rim(d, cx, cy, rx, ry, a0, a1, color, width=RIM_W, inset=2.6):
    """Pastel edge light, drawn slightly inside the silhouette."""
    d.arc([cx - rx + inset, cy - ry + inset, cx + rx - inset, cy + ry - inset],
          a0, a1, fill=color, width=width)


def _band(cx, cy, rx, ry, ytop, ybot, n=20):
    """Horizontal band polygon clipped to an ellipse (used for bee stripes)."""
    at = asin(_clamp((ytop - cy) / ry, -0.999, 0.999))
    ab = asin(_clamp((ybot - cy) / ry, -0.999, 0.999))
    top = [(cx + rx * cos(at + (pi - 2 * at) * i / n),
            cy + ry * sin(at + (pi - 2 * at) * i / n)) for i in range(n + 1)]
    bot = [(cx + rx * cos(ab + (pi - 2 * ab) * i / n),
            cy + ry * sin(ab + (pi - 2 * ab) * i / n)) for i in range(n + 1)]
    return top + bot[::-1]


def _leaf_poly(bx, by, tx, ty, w, n=18):
    """Lens / petal shape between a base point and a tip point."""
    ang = atan2(ty - by, tx - bx)
    nx, ny = -sin(ang), cos(ang)
    a, b = [], []
    for i in range(n + 1):
        t = i / n
        off = w * sin(pi * t)
        px = bx + (tx - bx) * t
        py = by + (ty - by) * t
        a.append((px + nx * off, py + ny * off))
        b.append((px - nx * off, py - ny * off))
    return a + b[::-1]


def _blob(d, cx, cy, rx, ry, color, seed=0.0, rough=0.17, n=26):
    """Soft irregular patch (calico markings, cheeks)."""
    pts = []
    for i in range(n):
        a = 2 * pi * i / n
        w = 1.0 + rough * sin(3 * a + seed) + rough * 0.55 * sin(5 * a + seed * 1.7)
        pts.append((cx + rx * w * cos(a), cy + ry * w * sin(a)))
    d.polygon(pts, fill=color)


def _limb(d, p0, p1, r, fill, ink=INK):
    """Tapered limb: ink silhouette first, colour on top."""
    d.line([p0, p1], fill=ink, width=int(round(2 * r + 3)))
    d.line([p0, p1], fill=fill, width=int(round(2 * r)))
    for p in (p0, p1):
        d.ellipse([p[0] - r - 1.5, p[1] - r - 1.5, p[0] + r + 1.5, p[1] + r + 1.5],
                  fill=ink)
        d.ellipse([p[0] - r, p[1] - r, p[0] + r, p[1] + r], fill=fill)


def _round_path(d, pts, r, fill, ink=INK):
    """Thick rounded polyline (kitten tail, stems)."""
    w_in = int(round(2 * r + 3))
    w_col = int(round(2 * r))
    d.line(pts, fill=ink, width=w_in, joint="curve")
    d.line(pts, fill=fill, width=w_col, joint="curve")
    for p in (pts[0], pts[-1]):
        d.ellipse([p[0] - r - 1.5, p[1] - r - 1.5, p[0] + r + 1.5, p[1] + r + 1.5],
                  fill=ink)
        d.ellipse([p[0] - r, p[1] - r, p[0] + r, p[1] + r], fill=fill)


def _paw(d, cx, cy, r, fill, ink=INK, toes=3, toe_col=INK):
    d.ellipse([cx - r - 1.4, cy - r - 1.4, cx + r + 1.4, cy + r + 1.4], fill=ink)
    d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=fill)
    for i in range(toes):
        ox = cx + (i - (toes - 1) / 2.0) * (r * 0.72)
        d.line([(ox, cy + r * 0.15), (ox, cy + r * 0.95)], fill=toe_col, width=1)


# --------------------------------------------------------------------------
# face parts
# --------------------------------------------------------------------------
def _eye(d, cx, cy, gx, gy, blink, rx=3.4, ry=4.4, squint=False):
    """Glossy near-black bean eye with a sparkle highlight."""
    if blink:
        d.arc([cx - rx, cy - ry * 0.55, cx + rx, cy + ry * 0.55],
              200, 340, fill=INK, width=OUT_W)
        return
    if squint:
        ry *= 0.74
    ex = cx + gx * 0.9
    ey = cy + gy * 0.9
    d.ellipse([ex - rx, ey - ry, ex + rx, ey + ry], fill=INK)
    d.ellipse([ex - rx * 0.82, ey - ry * 0.94,
               ex - rx * 0.82 + 2.3, ey - ry * 0.94 + 2.3], fill=WHITE)
    d.ellipse([ex + rx * 0.16, ey + ry * 0.20,
               ex + rx * 0.16 + 1.15, ey + ry * 0.20 + 1.15], fill=WHITE)


def _blush(d, cx, cy, rx=4.0, ry=2.6, color=BLUSH):
    d.ellipse([cx - rx, cy - ry, cx + rx, cy + ry], fill=color)


def _mouth(d, cx, cy, mood, s=1.0):
    """Mood driven mouth."""
    if mood in ("run", "jump", "wave"):
        w, h = 3.3 * s, 3.0 * s
        d.ellipse([cx - w, cy - h, cx + w, cy + h], fill=INK)
        d.ellipse([cx - w * 0.52, cy + h * 0.10, cx + w * 0.52, cy + h * 1.05],
                  fill=TONGUE)
    elif mood == "sad":
        d.arc([cx - 4.2 * s, cy - 3.2 * s, cx + 4.2 * s, cy + 3.2 * s],
              180, 360, fill=INK, width=OUT_W)
    elif mood == "wait":
        d.ellipse([cx - 1.7 * s, cy - 1.5 * s, cx + 1.7 * s, cy + 1.9 * s], fill=INK)
    elif mood == "review":
        d.ellipse([cx - 2.3 * s, cy - 1.7 * s, cx + 2.3 * s, cy + 2.3 * s],
                  outline=INK, width=OUT_W)
    else:
        d.arc([cx - 3.7 * s, cy - 2.8 * s, cx + 3.7 * s, cy + 3.4 * s],
              0, 180, fill=INK, width=OUT_W)


def _face(d, x, y, gx, gy, blink, mood,
          ex=7.2, ey=-12.0, erx=3.4, ery=4.4,
          bx=13.0, by=-7.0, mdy=6.0, blush=BLUSH, brx=4.0, bry=2.6):
    """Shared eye / blush / mouth block, nudged per species by the caller."""
    squint = mood == "review"
    ery2 = ery * (1.12 if mood == "jump" else 1.0)
    for sx in (-1, 1):
        _eye(d, x + sx * ex, y + ey, gx, gy, blink, erx, ery2, squint)
    if mood == "review":
        for sx in (-1, 1):
            d.line([(x + sx * ex - 3.4, y + ey - 6.6), (x + sx * ex + 2.6, y + ey - 8.0)],
                   fill=INK, width=2)
    for sx in (-1, 1):
        _blush(d, x + sx * bx, y + by, brx, bry, blush)
    _mouth(d, x, y + mdy, mood)


# --------------------------------------------------------------------------
# 5 - Pearl, the rose axolotl
# --------------------------------------------------------------------------
def _gill(d, bx, by, ang, ln, col, ink=INK):
    """One feathery external gill: a stalk with two-sided branchlets."""
    a = radians(ang)
    dx, dy = cos(a), sin(a)
    nx, ny = -dy, dx
    tipx, tipy = bx + dx * ln, by + dy * ln
    w0, w1 = 3.5, 1.7
    stalk = [(bx + nx * w0, by + ny * w0), (tipx + nx * w1, tipy + ny * w1),
             (tipx - nx * w1, tipy - ny * w1), (bx - nx * w0, by - ny * w0)]
    fils = []
    for t, fl in ((0.34, 6.4), (0.60, 5.2), (0.84, 3.8)):
        cx = bx + dx * ln * t
        cy = by + dy * ln * t
        for s in (1, -1):
            fa = ang + s * 46
            fx = cos(radians(fa))
            fy = sin(radians(fa))
            fw = 1.6
            fils.append([
                (cx + nx * fw, cy + ny * fw),
                (cx + fx * fl + nx * fw * 0.45, cy + fy * fl + ny * fw * 0.45),
                (cx + fx * fl - nx * fw * 0.45, cy + fy * fl - ny * fw * 0.45),
                (cx - nx * fw, cy - ny * fw),
            ])
    for q in [stalk] + fils:
        d.polygon(q, fill=ink, outline=ink, width=3)
    for q in [stalk] + fils:
        d.polygon(q, fill=col)
    for t, fl in ((0.34, 6.4), (0.60, 5.2), (0.84, 3.8)):
        cx = bx + dx * ln * t
        cy = by + dy * ln * t
        for s in (1, -1):
            fa = ang + s * 46
            d.line([(cx, cy), (cx + cos(radians(fa)) * fl * 0.75,
                               cy + sin(radians(fa)) * fl * 0.75)],
                   fill=ink, width=1)


def _bubble(d, cx, cy, r):
    """Translucent bubble - drawn behind the pet so it never punches a hole."""
    d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=(186, 226, 255, 120),
              outline=(126, 176, 224, 190), width=1)
    d.ellipse([cx - r * 0.52, cy - r * 0.56, cx - r * 0.52 + r * 0.42,
               cy - r * 0.56 + r * 0.42], fill=(255, 255, 255, 200))


def _pearl(d, x, y, gx, gy, blink, step, wave, mood):
    body = (248, 178, 196, 255)
    belly = (255, 228, 235, 255)
    sh = (226, 136, 158, 255)
    rimw = (255, 241, 246, 255)
    rinc = (203, 228, 255, 255)
    gill = (243, 158, 180, 255)
    fin = (255, 214, 227, 255)

    ph = step * pi
    y += 1.1 * sin(2 * ph)
    swing = 3.2 * sin(ph)
    lift_l = 1.9 * max(0.0, sin(ph))
    lift_r = 1.9 * max(0.0, -sin(ph))

    # bubbles drifting behind the pet
    _bubble(d, x + 30, y - 30, 6.0)
    _bubble(d, x + 36, y - 19, 3.2)

    # tail fin (behind the body)
    tail = [(-11, 12), (-18, 8), (-25, 3), (-31, 7), (-26, 13),
            (-31, 18), (-25, 21), (-17, 24), (-11, 21)]
    _poly(d, [(x + px, y + py) for px, py in tail], fill=fin)
    _shadow(d, x - 21, y + 14, 10, 8, 20, 170, (240, 186, 202, 255))
    _poly(d, [(x + px, y + py) for px, py in tail], outline=INK, width=OUT_W)

    # branch gills (behind the head)
    for side in (-1, 1):
        for base_a, stalk_a, ln in ((312, 300, 13.0), (325, 332, 12.0),
                                    (338, 356, 10.0)):
            ba = base_a if side > 0 else (180 - base_a) % 360
            sa = stalk_a if side > 0 else (180 - stalk_a) % 360
            bx = x + 20 * cos(radians(ba))
            by = y - 12 + 16 * sin(radians(ba))
            _gill(d, bx, by, sa, ln, gill)

    # body
    _ell(d, x, y + 10, 21, 16, fill=body, outline=None)
    _shadow(d, x, y + 10, 21, 16, -25, 115, sh)
    _ell(d, x, y + 15, 12, 8, fill=belly)
    _rim(d, x, y + 10, 21, 16, 188, 268, rimw)
    _rim(d, x, y + 10, 21, 16, 18, 76, rinc)
    _ell_outline(d, x, y + 10, 21, 16)

    # arms
    _limb(d, (x - 18, y + 2), (x - 23, y + 11), 4.0, body)
    paw_x = x + 20 + 7.0 * wave
    paw_y = y + 11 - 15.0 * wave
    _limb(d, (x + 17, y + 2), (paw_x, paw_y), 4.0, body)
    _paw(d, paw_x, paw_y, 4.4, body, toes=3)

    # feet
    _paw(d, x - 8 + swing, y + 26 - lift_l, 5.6, body, toes=2)
    _paw(d, x + 8 - swing, y + 26 - lift_r, 5.6, body, toes=2)

    # head
    _ell(d, x, y - 12, 20, 16, fill=body, outline=None)
    _shadow(d, x, y - 12, 20, 16, 14, 166, sh)
    _rim(d, x, y - 12, 20, 16, 190, 266, rimw)
    _rim(d, x, y - 12, 20, 16, 26, 84, rinc)
    _ell_outline(d, x, y - 12, 20, 16)

    _face(d, x, y, gx, gy, blink, mood, ex=7.6, ey=-13.0, bx=13.2, by=-8.0,
          mdy=6.0)


# --------------------------------------------------------------------------
# 6 - Taro, the tan capybara
# --------------------------------------------------------------------------
def _taro(d, x, y, gx, gy, blink, step, wave, mood):
    body = (219, 174, 122, 255)
    belly = (240, 210, 168, 255)
    snout = (206, 158, 106, 255)
    sh = (183, 136, 86, 255)
    rimw = (248, 227, 191, 255)
    rinc = (196, 226, 255, 255)
    orange = (255, 150, 58, 255)
    orange_sh = (226, 118, 40, 255)
    leaf = (126, 190, 108, 255)
    leaf_d = (92, 156, 82, 255)
    nose = (112, 78, 52, 255)

    ph = step * pi
    y += 1.0 * sin(2 * ph)
    swing = 2.6 * sin(ph)

    # body: a low barrel loaf
    _rrect(d, x - 22, y - 2, x + 22, y + 21, 12, fill=body, outline=None)
    _shadow(d, x, y + 9, 21, 11, -25, 115, sh)
    _rrect(d, x - 13, y + 6, x + 13, y + 20, 7, fill=belly)
    _rim(d, x, y + 9, 21, 11, 188, 266, rimw)
    _rrect(d, x - 22, y - 2, x + 22, y + 21, 12, outline=INK, width=OUT_W)

    # tail nub
    d.ellipse([x + 20, y + 4, x + 25, y + 10], fill=body, outline=INK, width=OUT_W)

    # back feet
    _rrect(d, x - 21, y + 14, x - 13, y + 24, 4, fill=body)
    _rrect(d, x + 13, y + 14, x + 21, y + 24, 4, fill=body)

    # front legs
    _rrect(d, x - 10 + swing, y + 13, x - 3 + swing, y + 25, 3.5, fill=body)
    _rrect(d, x + 3 - swing, y + 13, x + 10 - swing, y + 25, 3.5, fill=body)
    for lx in (-8, 8):
        d.line([(x + lx + swing * (1 if lx < 0 else -1), y + 21),
                (x + lx + swing * (1 if lx < 0 else -1), y + 25)],
               fill=INK, width=1)

    # waving front paw
    paw_x = x + 15 + 3.0 * wave
    paw_y = y + 8 - 13.0 * wave
    _limb(d, (x + 11, y + 6), (paw_x, paw_y), 4.2, body)
    _paw(d, paw_x, paw_y, 4.4, body, toes=3)

    # ears
    for sx in (-1, 1):
        d.ellipse([x + sx * 13 - 4.4, y - 32, x + sx * 13 + 4.4, y - 23],
                  fill=body, outline=INK, width=OUT_W)
        d.ellipse([x + sx * 13 - 2.2, y - 29.4, x + sx * 13 + 2.2, y - 25.6],
                  fill=(232, 168, 150, 255))

    # head
    _rrect(d, x - 15, y - 30, x + 15, y - 6, 11, fill=body, outline=None)
    _shadow(d, x, y - 17, 14, 11, -20, 120, sh)
    _rim(d, x, y - 18, 14, 11, 190, 266, rimw)
    _rrect(d, x - 15, y - 30, x + 15, y - 6, 11, outline=INK, width=OUT_W)

    # muzzle
    _rrect(d, x - 11, y - 18, x + 11, y - 1, 8, fill=snout)
    _shadow(d, x, y - 9, 10, 8, -10, 130, (188, 140, 92, 255))
    _rrect(d, x - 11, y - 18, x + 11, y - 1, 8, outline=INK, width=OUT_W)

    # nose
    d.ellipse([x - 5.4, y - 14.5, x + 5.4, y - 5.5], fill=nose, outline=INK,
              width=OUT_W)
    d.ellipse([x - 3.2, y - 12.4, x - 1.2, y - 9.4], fill=(56, 40, 30, 255))
    d.ellipse([x + 1.2, y - 12.4, x + 3.2, y - 9.4], fill=(56, 40, 30, 255))

    # eyes sit high and wide on a capybara head
    for sx in (-1, 1):
        _eye(d, x + sx * 10.2, y - 23.0, gx, gy, blink, 3.0, 3.8,
              squint=(mood == "review"))
    for sx in (-1, 1):
        _blush(d, x + sx * 12.4, y - 16.0, 3.4, 2.2)
    _mouth(d, x, y - 3.0, mood, s=0.85)

    # the tiny orange on his head
    ox, oy = x + 7.5, y - 32.5
    d.ellipse([ox - 5.4, oy - 5.4, ox + 5.4, oy + 5.4], fill=orange,
              outline=INK, width=OUT_W)
    _shadow(d, ox, oy, 5.0, 5.0, -20, 120, orange_sh)
    d.ellipse([ox - 5.4, oy - 5.4, ox + 5.4, oy + 5.4], outline=INK, width=OUT_W)
    d.ellipse([ox - 3.0, oy - 3.4, ox - 0.6, oy - 1.0], fill=(255, 216, 168, 255))
    _round_path(d, [(ox + 2.5, oy - 3.0), (ox + 5.5, oy - 6.0)], 0.9, leaf_d)
    d.polygon(_leaf_poly(ox + 5.0, oy - 5.6, ox + 11.5, oy - 8.6, 2.6),
              fill=leaf, outline=INK, width=1)
    d.line([(ox + 6.0, oy - 6.2), (ox + 10.0, oy - 7.8)], fill=leaf_d, width=1)


# --------------------------------------------------------------------------
# 7 - Pip, the lemon bumblebee
# --------------------------------------------------------------------------
def _pip(d, x, y, gx, gy, blink, step, wave, mood):
    body = (255, 222, 98, 255)
    dark = (56, 51, 78, 255)
    dark_sh = (38, 35, 58, 255)
    rimw = (255, 250, 208, 255)
    rinc = (196, 226, 255, 255)
    wing = (150, 208, 255, 150)
    wing_e = (110, 168, 232, 220)

    ph = step * pi
    y += 1.2 * sin(2 * ph)
    swing = 2.8 * sin(ph)

    # wings behind the body
    l_tip = (x - 30, y - 6 + 1.5 * sin(ph))
    r_tip = (x + 30, y - 6 - 4.0 * wave - 1.5 * sin(ph))
    for base, tip in (((x - 12, y - 3), l_tip), ((x + 12, y - 3), r_tip)):
        wp = _leaf_poly(base[0], base[1], tip[0], tip[1], 7.0)
        d.polygon(wp, fill=wing)
        d.polygon(wp, outline=wing_e, width=1)
        mx = (base[0] + tip[0]) * 0.5
        my = (base[1] + tip[1]) * 0.5
        d.line([(base[0], base[1]), (mx, my)], fill=wing_e, width=1)
        d.line([(mx, my), (tip[0], tip[1])], fill=wing_e, width=1)

    # legs / paws
    _paw(d, x - 8 + swing, y + 22 - 1.2 * max(0.0, sin(ph)), 4.2, dark, toes=2)
    _paw(d, x + 8 - swing, y + 22 - 1.2 * max(0.0, -sin(ph)), 4.2, dark, toes=2)

    # body with bold bands
    _ell(d, x, y + 11, 18, 15, fill=body, outline=None)
    d.polygon(_band(x, y + 11, 18, 15, y + 7, y + 12), fill=dark)
    d.polygon(_band(x, y + 11, 18, 15, y + 15, y + 20), fill=dark)
    _shadow(d, x, y + 11, 18, 15, -25, 110, (226, 190, 70, 255))
    _rim(d, x, y + 11, 18, 15, 190, 268, rimw)
    _rim(d, x, y + 11, 18, 15, 20, 80, rinc)
    _ell_outline(d, x, y + 11, 18, 15)

    # stinger
    d.polygon([(x - 3.4, y + 24), (x + 3.4, y + 24), (x, y + 30.5)],
              fill=dark, outline=INK, width=1)

    # antennae
    for sx in (-1, 1):
        sway = 1.6 * sin(ph + (0 if sx > 0 else pi))
        bx = x + sx * 6.0
        by = y - 25.0
        mid = (bx + sx * 3.0, by - 6.0 + sway)
        tip = (bx + sx * 4.4, by - 10.5 + sway)
        _limb(d, (bx, by), mid, 1.5, dark)
        _limb(d, mid, tip, 1.5, dark)
        d.ellipse([tip[0] - 2.5, tip[1] - 2.5, tip[0] + 2.5, tip[1] + 2.5],
                  fill=dark, outline=INK, width=1)

    # head
    _ell(d, x, y - 12, 15, 14, fill=body, outline=None)
    _shadow(d, x, y - 12, 15, 14, -20, 120, (226, 190, 70, 255))
    _rim(d, x, y - 12, 15, 14, 190, 266, rimw)
    _rim(d, x, y - 12, 15, 14, 22, 82, rinc)
    _ell_outline(d, x, y - 12, 15, 14)

    _face(d, x, y, gx, gy, blink, mood, ex=6.4, ey=-13.0, erx=3.6, ery=4.6,
          bx=11.6, by=-8.0, mdy=5.0)


# --------------------------------------------------------------------------
# 8 - Rumi, the cornflower-blue baby triceratops
# --------------------------------------------------------------------------
def _frill_band(cx, cy, r_out, r_in, a0, a1, bumps=7, bulge=2.4, n=132):
    outer = []
    for i in range(n + 1):
        t = i / n
        a = radians(a0 + (a1 - a0) * t)
        rr = r_out + bulge * abs(sin(pi * bumps * t)) ** 0.72
        outer.append((cx + rr * cos(a), cy + rr * sin(a)))
    inner = []
    for i in range(n + 1):
        t = i / n
        a = radians(a1 + (a0 - a1) * t)
        inner.append((cx + r_in * cos(a), cy + r_in * sin(a)))
    return outer + inner


def _horn(d, bx, by, tx, ty, w0, w1, col, sh_col):
    """Cream horn: a tapered spike with a cel shaded flank."""
    ang = atan2(ty - by, tx - bx)
    nx, ny = -sin(ang), cos(ang)
    horn = [(bx + nx * w0, by + ny * w0), (tx + nx * w1, ty + ny * w1),
            (tx - nx * w1, ty - ny * w1), (bx - nx * w0, by - ny * w0)]
    d.polygon(horn, fill=col)
    d.polygon([(bx + nx * w0 * 0.25, by + ny * w0 * 0.25),
               (tx + nx * w1 * 0.25, ty + ny * w1 * 0.25),
               (tx - nx * w1, ty - ny * w1),
               (bx - nx * w0, by - ny * w0)], fill=sh_col)
    d.polygon(horn, outline=INK, width=OUT_W)


def _rumi(d, x, y, gx, gy, blink, step, wave, mood):
    body = (124, 160, 226, 255)
    belly = (208, 225, 247, 255)
    sh = (88, 126, 196, 255)
    rimw = (224, 238, 255, 255)
    rinc = (255, 226, 196, 255)
    frill = (150, 184, 238, 255)
    frill_sh = (112, 148, 212, 255)
    spot = (246, 238, 216, 255)
    horn = (255, 246, 224, 255)
    horn_sh = (226, 208, 176, 255)

    ph = step * pi
    y += 1.0 * sin(2 * ph)
    swing = 2.8 * sin(ph)

    # tail
    d.polygon([(x + 16, y + 10), (x + 24, y + 5), (x + 25, y + 11),
               (x + 16, y + 15)], fill=body, outline=INK, width=OUT_W)

    # legs
    _rrect(d, x - 20, y + 16, x - 12, y + 26, 4, fill=body)
    _rrect(d, x + 12, y + 16, x + 20, y + 26, 4, fill=body)
    _rrect(d, x - 10 + swing, y + 18, x - 3 + swing, y + 27, 4, fill=body)
    _rrect(d, x + 3 - swing, y + 18, x + 10 - swing, y + 27, 4, fill=body)

    # waving front leg
    if wave > 0:
        paw_x = x + 16 + 2.0 * wave
        paw_y = y + 20 - 22.0 * wave
        _limb(d, (x + 9, y + 16), (paw_x, paw_y), 4.6, body)
        _paw(d, paw_x, paw_y, 4.8, body, toes=3)

    # body
    _ell(d, x, y + 12, 20, 14, fill=body, outline=None)
    _shadow(d, x, y + 12, 20, 14, -25, 115, sh)
    _ell(d, x, y + 16, 12, 8, fill=belly)
    _rim(d, x, y + 12, 20, 14, 188, 266, rimw)
    _rim(d, x, y + 12, 20, 14, 20, 78, rinc)
    _ell_outline(d, x, y + 12, 20, 14)

    # scalloped frill
    band = _frill_band(x, y - 10, 25.0, 16.0, 196, 344)
    d.polygon(band, fill=frill)
    d.polygon([(px + (3.0 if px > x else 0), py) for px, py in band],
              fill=frill_sh)
    d.polygon(band, outline=INK, width=OUT_W)
    for ang, rad in ((216, 20.0), (243, 21.5), (270, 20.5), (297, 21.5),
                     (324, 20.0)):
        sx = x + rad * cos(radians(ang))
        sy = y - 10 + rad * sin(radians(ang))
        d.ellipse([sx - 2.6, sy - 2.6, sx + 2.6, sy + 2.6], fill=spot)

    # horns
    _horn(d, x - 12, y - 19, x - 19, y - 33, 3.4, 1.0, horn, horn_sh)
    _horn(d, x + 12, y - 19, x + 19, y - 33, 3.4, 1.0, horn, horn_sh)

    # head
    _ell(d, x, y - 10, 19, 14, fill=body, outline=None)
    _shadow(d, x, y - 10, 19, 14, 12, 168, sh)
    _rim(d, x, y - 10, 19, 14, 190, 264, rimw)
    _rim(d, x, y - 10, 19, 14, 24, 80, rinc)
    _ell_outline(d, x, y - 10, 19, 14)

    # muzzle
    _ell(d, x, y - 1, 12, 7.5, fill=belly)
    _shadow(d, x, y - 1, 12, 7.5, -20, 130, (180, 202, 236, 255))
    _ell_outline(d, x, y - 1, 12, 7.5)

    # nose horn between the eyes
    _horn(d, x, y - 8, x, y - 19, 2.6, 0.9, horn, horn_sh)

    _face(d, x, y, gx, gy, blink, mood, ex=8.0, ey=-12.0, erx=3.4, ery=4.2,
          bx=13.4, by=-6.0, mdy=2.0)


# --------------------------------------------------------------------------
# 9 - Miso, the calico kitten
# --------------------------------------------------------------------------
def _miso(d, x, y, gx, gy, blink, step, wave, mood):
    white = (255, 250, 244, 255)
    orange = (243, 165, 94, 255)
    orange_sh = (214, 132, 66, 255)
    charcoal = (86, 84, 108, 255)
    charcoal_sh = (62, 61, 82, 255)
    sh = (214, 202, 196, 255)
    rimw = (255, 255, 255, 255)
    rinc = (198, 226, 255, 255)
    pink = (243, 126, 168, 255)
    pink_sh = (208, 92, 134, 255)
    gold = (255, 206, 96, 255)
    gold_sh = (222, 170, 60, 255)

    ph = step * pi
    y += 1.0 * sin(2 * ph)
    swing = 2.6 * sin(ph)

    # curled tail
    tail_pts = [(x + 11, y + 19), (x + 20, y + 18), (x + 25, y + 10),
                (x + 24, y + 3)]
    _round_path(d, tail_pts, 3.2, orange)
    d.ellipse([x + 20.5, y - 1.5, x + 27.5, y + 5.5], fill=orange, outline=INK,
              width=OUT_W)

    # back paws
    _paw(d, x - 12, y + 22, 5.0, orange, toes=2, toe_col=orange_sh)
    _paw(d, x + 12, y + 22, 5.0, white, toes=2, toe_col=sh)

    # body
    _ell(d, x, y + 11, 15, 13, fill=white, outline=None)
    _blob(d, x - 9, y + 13, 7.5, 8.0, orange, seed=1.1)
    _blob(d, x + 10, y + 16, 6.0, 5.0, charcoal, seed=2.4)
    _shadow(d, x, y + 11, 15, 13, -25, 115, sh)
    _rim(d, x, y + 11, 15, 13, 190, 266, rimw)
    _rim(d, x, y + 11, 15, 13, 20, 78, rinc)
    _ell_outline(d, x, y + 11, 15, 13)

    # front paws
    _paw(d, x - 7 + swing, y + 21, 5.0, white, toes=2, toe_col=sh)
    if wave <= 0:
        _paw(d, x + 7 - swing, y + 21, 5.0, white, toes=2, toe_col=sh)
    else:
        paw_x = x + 15 + 2.0 * wave
        paw_y = y + 18 - 20.0 * wave
        _limb(d, (x + 9, y + 12), (paw_x, paw_y), 4.4, white)
        _paw(d, paw_x, paw_y, 4.8, white, toes=3, toe_col=sh)

    # ears (deliberately mismatched)
    d.polygon([(x - 18, y - 19), (x - 15.5, y - 33), (x - 4.5, y - 24)],
              fill=orange)
    d.polygon([(x + 18, y - 19), (x + 15.5, y - 33), (x + 4.5, y - 24)],
              fill=charcoal)
    d.polygon([(x - 16.2, y - 21.5), (x - 15.0, y - 29.6), (x - 8.4, y - 24.2)],
              fill=pink)
    d.polygon([(x + 16.2, y - 21.5), (x + 15.0, y - 29.6), (x + 8.4, y - 24.2)],
              fill=pink)
    d.polygon([(x - 18, y - 19), (x - 15.5, y - 33), (x - 4.5, y - 24)],
              outline=INK, width=OUT_W)
    d.polygon([(x + 18, y - 19), (x + 15.5, y - 33), (x + 4.5, y - 24)],
              outline=INK, width=OUT_W)

    # head
    _ell(d, x, y - 11, 18, 15, fill=white, outline=None)
    _blob(d, x - 9, y - 13, 7.0, 6.4, orange, seed=0.4)
    _blob(d, x + 11, y - 7, 6.0, 5.4, charcoal, seed=1.9)
    _shadow(d, x, y - 11, 18, 15, -25, 110, sh)
    _rim(d, x, y - 11, 18, 15, 190, 266, rimw)
    _rim(d, x, y - 11, 18, 15, 22, 80, rinc)
    _ell_outline(d, x, y - 11, 18, 15)

    # collar + bell
    d.ellipse([x - 12.5, y - 1.5, x + 12.5, y + 6.0], fill=pink)
    d.ellipse([x - 12.5, y + 2.0, x + 12.5, y + 6.0], fill=pink_sh)
    d.ellipse([x - 12.5, y - 1.5, x + 12.5, y + 6.0], outline=INK, width=OUT_W)
    d.ellipse([x - 3.6, y + 3.0, x + 3.6, y + 10.2], fill=gold, outline=INK,
              width=OUT_W)
    d.ellipse([x - 2.2, y + 4.4, x - 0.4, y + 6.2], fill=(255, 244, 214, 255))
    d.line([(x, y + 6.2), (x, y + 9.4)], fill=gold_sh, width=1)

    # face
    for sx in (-1, 1):
        _eye(d, x + sx * 7.0, y - 13.0, gx, gy, blink, 3.3, 4.3,
              squint=(mood == "review"))
    for sx in (-1, 1):
        _blush(d, x + sx * 12.4, y - 7.0, 3.8, 2.5)
    # nose + mouth
    d.polygon([(x - 2.2, y - 6.4), (x + 2.2, y - 6.4), (x, y - 3.6)], fill=pink)
    if mood in ("run", "jump", "wave"):
        d.ellipse([x - 3.4, y - 3.4, x + 3.4, y + 2.6], fill=INK)
        d.ellipse([x - 1.8, y - 0.8, x + 1.8, y + 2.6], fill=TONGUE)
    elif mood == "sad":
        d.arc([x - 4.0, y - 6.2, x + 4.0, y + 0.2], 180, 360, fill=INK, width=OUT_W)
    elif mood == "wait":
        d.ellipse([x - 1.7, y - 4.6, x + 1.7, y - 1.2], fill=INK)
    elif mood == "review":
        d.ellipse([x - 2.3, y - 4.8, x + 2.3, y - 0.8], outline=INK, width=OUT_W)
    else:
        d.arc([x - 3.6, y - 6.4, x + 0.2, y - 1.4], 0, 180, fill=INK, width=OUT_W)
        d.arc([x - 0.2, y - 6.4, x + 3.6, y - 1.4], 0, 180, fill=INK, width=OUT_W)
    # whiskers
    for sx in (-1, 1):
        for k, dy_ in ((0, -1.6), (1, 0.4), (2, 2.2)):
            d.line([(x + sx * 13.0, y - 8.0 + dy_),
                    (x + sx * 19.5, y - 9.6 + dy_ * 1.5)],
                   fill=(120, 118, 140, 255), width=1)


# --------------------------------------------------------------------------
# entry point
# --------------------------------------------------------------------------
def draw(d, pet, x, y, dx=0, dy=0, blink=False, step=0.0, wave=0.0,
         mood="idle"):
    """Draw one chibi sticker pet onto ``d`` at the given centre.

    ``d`` is a PIL.ImageDraw.ImageDraw for a 96x104 RGBA image, ``pet`` is
    5..9, ``x``/``y`` the sprite centre (48, 51), ``dx``/``dy`` the eye gaze
    offset, ``blink`` a bool, ``step`` the walk phase in -1..1, ``wave`` the
    paw/wiggle amount in 0..1 and ``mood`` one of idle, run, jump, wave, wait,
    sad or review.
    """
    if mood not in MOODS:
        mood = "idle"
    gx = _clamp(int(dx), -3, 3)
    gy = _clamp(int(dy), -3, 3)
    step = max(-1.0, min(1.0, float(step)))
    wave = max(0.0, min(1.0, float(wave)))

    if pet == 5:
        _pearl(d, x, y, gx, gy, bool(blink), step, wave, mood)
    elif pet == 6:
        _taro(d, x, y, gx, gy, bool(blink), step, wave, mood)
    elif pet == 7:
        _pip(d, x, y, gx, gy, bool(blink), step, wave, mood)
    elif pet == 8:
        _rumi(d, x, y, gx, gy, bool(blink), step, wave, mood)
    elif pet == 9:
        _miso(d, x, y, gx, gy, bool(blink), step, wave, mood)
    else:
        raise ValueError("unknown pet id: %r (expected 5..9)" % (pet,))
