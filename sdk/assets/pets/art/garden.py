"""garden.py -- procedural chibi sticker pets for an Apache-2.0 ESP32 sample.

Pure drawing module: Python standard library only, no file IO, no network,
no external assets.  The caller owns the canvas, the timing and the sheet
layout.

    from PIL import Image, ImageDraw
    import garden

    img = Image.new("RGBA", (96, 104), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    garden.draw(d, 0, 48, 51, 0, 0, False, 0.0, 0.0, "idle")

Everything is painted straight onto the supplied ImageDraw at the supplied
coordinates -- nothing is transformed, sampled or re-used.

Public API
    draw(d, pet, x, y, dx, dy, blink, step, wave, mood)

    d      ImageDraw bound to a 96x104 RGBA canvas
    pet    0 Pom (red panda) | 1 Sprig (moss frog) | 2 Fenn (fennec fox)
           3 Nori (inky penguin) | 4 Fig (purple bat)
    x, y   character centre (normally 48, 51)
    dx, dy signed eye gaze offset, -3..3
    blink  True -> closed eyes
    step   -1..1, animates feet, tail, ears, scarf
    wave    0..1, raises one paw / flipper / wing
    mood   idle | run | jump | wave | wait | sad | review

Ink stays inside x +/- 42 and y +/- 40; the rest of the canvas is left
untouched so it stays transparent.
"""

import math

# ------------------------------------------------------------------ colour --

INK = (21, 23, 45, 255)
WHITE = (255, 255, 255, 255)
EYE = (17, 19, 38, 255)
MOUTH = (68, 36, 58, 255)
TONGUE = (255, 146, 158, 255)

POM = {
    "fur": (233, 124, 66, 255),
    "cream": (255, 241, 222, 255),
    "ear": (203, 88, 46, 255),
    "rim": (255, 214, 172, 255),
    "blush": (255, 166, 156, 255),
}
SPRIG = {
    "body": (139, 199, 96, 255),
    "belly": (228, 242, 202, 255),
    "leaf": (80, 166, 94, 255),
    "vein": (168, 220, 144, 255),
    "gold": (248, 196, 74, 255),
    "rim": (216, 246, 182, 255),
    "blush": (255, 176, 172, 255),
}
FENN = {
    "fur": (253, 238, 218, 255),
    "shade": (229, 205, 178, 255),
    "ear_in": (247, 186, 186, 255),
    "scarf": (96, 157, 220, 255),
    "scarf_d": (58, 106, 176, 255),
    "tip": (92, 82, 112, 255),
    "rim": (255, 230, 242, 255),
    "blush": (255, 180, 172, 255),
}
NORI = {
    "body": (48, 52, 86, 255),
    "belly": (246, 241, 233, 255),
    "tang": (245, 140, 58, 255),
    "band": (204, 100, 36, 255),
    "beak": (250, 172, 58, 255),
    "rim": (154, 186, 230, 255),
    "blush": (255, 172, 164, 255),
}
FIG = {
    "body": (152, 110, 202, 255),
    "wing": (180, 142, 224, 255),
    "ear_in": (216, 166, 230, 255),
    "rim": (216, 192, 255, 255),
    "blush": (255, 176, 190, 255),
}

PETS = ("Pom", "Sprig", "Fenn", "Nori", "Fig")
MOODS = ("idle", "run", "jump", "wave", "wait", "sad", "review")

# --------------------------------------------------------------- utilities --


def _mix(a, b, t):
    """Blend two RGBA colours; t=0 -> a, t=1 -> b."""
    return (int(round(a[0] + (b[0] - a[0]) * t)),
            int(round(a[1] + (b[1] - a[1]) * t)),
            int(round(a[2] + (b[2] - a[2]) * t)), 255)


def _dark(c, t=0.22):
    return _mix(c, INK, t)


def _light(c, t=0.30):
    return _mix(c, WHITE, t)


def _clamp(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)


def _oval(d, cx, cy, rx, ry, fill, ow=2):
    """Filled oval with a solid `ow` px ink border sitting outside the fill."""
    d.ellipse([cx - rx - ow, cy - ry - ow, cx + rx + ow, cy + ry + ow], fill=INK)
    d.ellipse([cx - rx, cy - ry, cx + rx, cy + ry], fill=fill)


def _patch(d, cx, cy, rx, ry, fill, rot=0.0):
    """Inkless colour patch used for markings that sit on top of a body."""
    d.polygon(_oval_pts(cx, cy, rx, ry, rot, 32), fill=fill)


def _oval_pts(cx, cy, rx, ry, rot=0.0, n=36):
    ca, sa = math.cos(rot), math.sin(rot)
    pts = []
    for i in range(n):
        a = 2.0 * math.pi * i / n
        px = rx * math.cos(a)
        py = ry * math.sin(a)
        pts.append((cx + px * ca - py * sa, cy + px * sa + py * ca))
    return pts


def _poly(d, pts, fill, ow=2):
    """Filled polygon with a centred `ow` px ink outline."""
    d.polygon(pts, fill=fill)
    if ow:
        d.line([tuple(p) for p in list(pts) + [pts[0]]], fill=INK, width=ow,
               joint="curve")


def _path(d, pts, color, width, ow=2, caps=True):
    """Thick rounded stroke: ink border underneath, colour on top."""
    if ow:
        d.line(pts, fill=INK, width=width + 2 * ow, joint="curve")
    d.line(pts, fill=color, width=width, joint="curve")
    if caps:
        for (px, py) in (pts[0], pts[-1]):
            d.ellipse([px - width / 2.0 - ow, py - width / 2.0 - ow,
                       px + width / 2.0 + ow, py + width / 2.0 + ow], fill=INK)
            d.ellipse([px - width / 2.0, py - width / 2.0,
                       px + width / 2.0, py + width / 2.0], fill=color)


def _taper(d, x0, y0, x1, y1, w0, w1, fill, ow=2, bow=0.0, n=12):
    """Tapered, optionally bowed limb (flippers, arms, stems, tails)."""
    dx = x1 - x0
    dy = y1 - y0
    L = math.hypot(dx, dy) or 1.0
    ux, uy = dx / L, dy / L
    px, py = -uy, ux
    left = []
    right = []
    for i in range(n + 1):
        t = i / float(n)
        cx = x0 + dx * t
        cy = y0 + dy * t
        s = bow * math.sin(math.pi * t)
        cx += px * s
        cy += py * s
        hw = (w0 + (w1 - w0) * t) * 0.5
        left.append((cx + px * hw, cy + py * hw))
        right.append((cx - px * hw, cy - py * hw))
    _poly(d, left + list(reversed(right)), fill, ow)


def _shadow(d, cx, cy, rx, ry, color, a0=0.0, a1=115.0, rot=0.0, n=26):
    """Hard cel shadow: the region of the oval between two radii and a chord."""
    ca, sa = math.cos(rot), math.sin(rot)
    pts = []
    for i in range(n + 1):
        a = math.radians(a0 + (a1 - a0) * i / float(n))
        px = rx * math.cos(a)
        py = ry * math.sin(a)
        pts.append((cx + px * ca - py * sa, cy + px * sa + py * ca))
    d.polygon(pts, fill=color)


def _rim(d, cx, cy, rx, ry, a0, a1, color, width=3, frac=0.86, rot=0.0):
    """Pastel edge rim-light hugging the inside of the silhouette."""
    ca, sa = math.cos(rot), math.sin(rot)
    pts = []
    for i in range(15):
        a = math.radians(a0 + (a1 - a0) * i / 14.0)
        px = rx * frac * math.cos(a)
        py = ry * frac * math.sin(a)
        pts.append((cx + px * ca - py * sa, cy + px * sa + py * ca))
    d.line(pts, fill=color, width=width, joint="curve")


def _seg(d, x1, y1, x2, y2, color=INK, width=3):
    """Line with rounded ends (brows, veins, stems)."""
    d.line([(x1, y1), (x2, y2)], fill=color, width=width)
    r = width * 0.5
    d.ellipse([x1 - r, y1 - r, x1 + r, y1 + r], fill=color)
    d.ellipse([x2 - r, y2 - r, x2 + r, y2 + r], fill=color)


def _leaf_pts(base, tip, width, n=16):
    """Pointed leaf silhouette between two points."""
    bx, by = base
    tx, ty = tip
    ax, ay = tx - bx, ty - by
    L = math.hypot(ax, ay) or 1.0
    ux, uy = ax / L, ay / L
    px, py = -uy, ux
    left = []
    right = []
    for i in range(n + 1):
        t = i / float(n)
        off = width * (math.sin(math.pi * t) ** 0.75)
        cx = bx + ax * t
        cy = by + ay * t
        left.append((cx + px * off, cy + py * off))
        right.append((cx - px * off, cy - py * off))
    return left + list(reversed(right))


def _star(d, cx, cy, r, color, ratio=0.32):
    """Four point sparkle."""
    pts = []
    for i in range(8):
        a = math.pi * 0.5 * i / 2.0
        rr = r if i % 2 == 0 else r * ratio
        pts.append((cx + rr * math.cos(a), cy + rr * math.sin(a)))
    d.polygon(pts, fill=color)


def _rotate_pts(pts, cx, cy, ang):
    ca, sa = math.cos(ang), math.sin(ang)
    out = []
    for (px, py) in pts:
        dx = px - cx
        dy = py - cy
        out.append((cx + dx * ca - dy * sa, cy + dx * sa + dy * ca))
    return out


# -------------------------------------------------------------------- face --


def _eyes(d, x, hy, dx, dy, blink, mood, rx=5.6, ry=6.8, gap=8.0, lid=0.0):
    """Glossy near-black bean eyes with gaze offset, blink and lids."""
    gx = _clamp(int(dx), -3, 3)
    gy = _clamp(int(dy), -3, 3)
    if blink:
        for sx in (-1, 1):
            cx = x + sx * gap
            d.arc([cx - rx, hy - ry * 0.9, cx + rx, hy + ry * 0.6], 180, 360,
                  fill=INK, width=3)
        return
    for sx in (-1, 1):
        cx = x + sx * gap + gx
        cy = hy + gy
        _oval(d, cx, cy, rx, ry, EYE)
        hx = cx - rx * 0.34
        hyy = cy - ry * 0.40
        d.ellipse([hx - rx * 0.32, hyy - ry * 0.26, hx + rx * 0.32, hyy + ry * 0.26],
                  fill=WHITE)
        hx2 = cx + rx * 0.30
        hyy2 = cy + ry * 0.30
        d.ellipse([hx2 - rx * 0.17, hyy2 - ry * 0.15, hx2 + rx * 0.17, hyy2 + ry * 0.15],
                  fill=(238, 246, 255, 255))
        if lid > 0.0:
            pts = []
            for i in range(13):
                a = math.radians(180.0 + 180.0 * i / 12.0)
                pts.append((cx + rx * math.cos(a), cy + ry * math.sin(a)))
            yline = cy - ry * (1.0 - 2.0 * lid)
            pts.append((cx + rx, yline))
            pts.append((cx - rx, yline))
            d.polygon(pts, fill=INK)


def _brows(d, x, hy, gap, rx, mood, y=0.0):
    """Mood eyebrows: sad droop, run determination, review one raised."""
    if mood == "sad":
        _seg(d, x - gap - rx, hy + y + 1.6, x - gap + rx, hy + y - 1.6)
        _seg(d, x + gap - rx, hy + y - 1.6, x + gap + rx, hy + y + 1.6)
    elif mood == "run":
        _seg(d, x - gap - rx, hy + y - 1.6, x - gap + rx, hy + y + 1.6)
        _seg(d, x + gap - rx, hy + y + 1.6, x + gap + rx, hy + y - 1.6)
    elif mood == "review":
        _seg(d, x - gap - rx, hy + y - 3.0, x - gap + rx, hy + y - 0.4)
        _seg(d, x + gap - rx, hy + y + 1.0, x + gap + rx, hy + y + 1.0)


def _mouth(d, cx, cy, mood, w=6.0, h=3.4, tongue=TONGUE):
    """Mood mouth: smile, open run/jump shout, wave grin, flat, frown, hmm."""
    if mood == "sad":
        d.arc([cx - w, cy - h, cx + w, cy + h], 180, 360, fill=INK, width=2)
    elif mood == "run":
        _oval(d, cx, cy + 0.6, w * 0.42, h * 0.70, MOUTH)
    elif mood == "jump":
        _oval(d, cx, cy + 1.0, w * 0.58, h * 0.95, MOUTH)
        d.ellipse([cx - w * 0.30, cy + 1.0 + h * 0.42, cx + w * 0.30,
                   cy + 1.0 + h * 1.05], fill=tongue)
    elif mood == "wave":
        d.arc([cx - w, cy - h * 1.2, cx + w, cy + h], 0, 180, fill=INK, width=2)
    elif mood == "wait":
        _seg(d, cx - w * 0.42, cy + 0.6, cx + w * 0.42, cy + 0.6, INK, 2)
    elif mood == "review":
        d.arc([cx - w * 0.55, cy - h * 0.3, cx + w * 0.55, cy + h * 1.1], 20, 160,
              fill=INK, width=2)
    else:
        d.arc([cx - w * 0.82, cy - h, cx + w * 0.82, cy + h * 0.65], 0, 180,
              fill=INK, width=2)


def _blush(d, cx, cy, rx, ry, color):
    d.ellipse([cx - rx, cy - ry, cx + rx, cy + ry], fill=color)


def _feet(step, mood):
    """Left/right foot lift for a step value."""
    if mood == "jump":
        return -6.0, -6.0
    if mood == "run":
        return -step * 4.0, step * 4.0
    return -step * 2.4, step * 2.4


# ------------------------------------------------------------------ 0 Pom --


def _pom_tail(d, x, yy, step):
    P = POM
    sw = step * 3.0
    pts = [(x - 10, yy + 15),
           (x - 19, yy + 14 + sw * 0.25),
           (x - 27, yy + 7 + sw * 0.50),
           (x - 30, yy - 3 + sw * 0.75),
           (x - 27, yy - 12 + sw),
           (x - 20, yy - 17 + sw),
           (x - 14, yy - 15 + sw * 0.60)]
    _path(d, pts, P["fur"], 13, ow=2)
    for i in (1, 3, 5):
        d.line([pts[i], pts[i + 1]], fill=P["cream"], width=11)


def _pom(d, x, y, dx, dy, blink, step, wave, mood):
    P = POM
    fur = P["fur"]
    cream = P["cream"]
    fur_sh = _dark(fur, 0.22)
    cream_sh = _dark(cream, 0.14)
    step = _clamp(float(step), -1.0, 1.0)
    wave = _clamp(float(wave), 0.0, 1.0)
    wave_eff = max(wave, 0.55 if mood == "jump" else 0.0)
    yy = float(y)
    hy = yy - 18.0

    _pom_tail(d, x, yy, step)

    fl, fr = _feet(step, mood)
    _oval(d, x - 8, yy + 25 + fl, 6.0, 4.2, fur_sh)
    _oval(d, x + 8, yy + 25 + fr, 6.0, 4.2, fur_sh)

    _oval(d, x, yy + 10, 14.5, 13.5, fur)
    _shadow(d, x, yy + 10, 14.5, 13.5, fur_sh, 0, 112)
    _patch(d, x, yy + 13.5, 8.5, 8.0, cream)
    _rim(d, x, yy + 10, 14.5, 13.5, 152, 248, P["rim"], 3)

    ear_sw = step * 1.3
    _oval(d, x - 15 - ear_sw, hy - 12, 7.0, 7.0, fur)
    _patch(d, x - 15 - ear_sw, hy - 11, 3.6, 4.0, cream)
    _oval(d, x + 15 + ear_sw, hy - 12, 7.0, 7.0, fur)
    _patch(d, x + 15 + ear_sw, hy - 11, 3.6, 4.0, cream)

    _oval(d, x, hy, 19.5, 17.0, fur)
    _shadow(d, x, hy, 19.5, 17.0, fur_sh, 0, 108)
    _rim(d, x, hy, 19.5, 17.0, 156, 250, P["rim"], 3)

    _patch(d, x - 8.5, hy - 9.0, 6.0, 4.0, cream)
    _patch(d, x + 8.5, hy - 9.0, 6.0, 4.0, cream)
    _patch(d, x - 14.0, hy + 2.0, 4.0, 3.4, cream)
    _patch(d, x + 14.0, hy + 2.0, 4.0, 3.4, cream)
    _patch(d, x, hy + 6.0, 7.5, 4.6, cream_sh)

    _blush(d, x - 10.8, hy + 3.6, 3.3, 2.1, P["blush"])
    _blush(d, x + 10.8, hy + 3.6, 3.3, 2.1, P["blush"])

    lid = 0.30 if mood == "wait" else (0.16 if mood == "sad" else 0.0)
    _eyes(d, x, hy - 2, dx, dy, blink, mood, rx=5.6, ry=6.8, gap=8.0, lid=lid)
    _brows(d, x, hy - 9.5, 8.0, 4.2, mood)
    _oval(d, x, hy + 3.0, 2.5, 1.9, INK, ow=0)
    _mouth(d, x, hy + 6.0, mood, w=5.6, h=3.0)

    # arms and paws, waving paw in front of the head
    lx, ly = x - 13.0, yy + 8.0
    _taper(d, x - 10.0, yy + 4.0, lx, ly, 7.0, 6.0, fur, ow=2)
    _oval(d, lx, ly, 5.2, 4.6, fur)
    wx = x + 13.0 + wave_eff * 8.0
    wy = yy + 8.0 - wave_eff * 23.0
    _taper(d, x + 10.0, yy + 4.0, wx, wy, 7.0, 6.0, fur, ow=2)
    _oval(d, wx, wy, 5.4, 4.8, fur)
    _patch(d, wx, wy + 1.0, 2.6, 2.0, cream)

    if mood in ("jump", "wave"):
        _star(d, x - 24.0, hy - 12.0, 4.2, WHITE)
        _star(d, x + 25.0, hy - 4.0, 3.2, P["rim"])


# --------------------------------------------------------------- 1 Sprig --


def _sprig(d, x, y, dx, dy, blink, step, wave, mood):
    P = SPRIG
    body = P["body"]
    body_sh = _dark(body, 0.24)
    step = _clamp(float(step), -1.0, 1.0)
    wave = _clamp(float(wave), 0.0, 1.0)
    wave_eff = max(wave, 0.55 if mood == "jump" else 0.0)
    yy = float(y)
    hy = yy - 13.0

    fl, fr = _feet(step, mood)
    _oval(d, x - 9, yy + 24 + fl, 7.6, 4.6, body_sh)
    _oval(d, x - 12.4, yy + 24 + fl, 2.6, 2.4, body_sh)
    _oval(d, x - 6.0, yy + 24 + fl, 2.6, 2.4, body_sh)
    _oval(d, x + 9, yy + 24 + fr, 7.6, 4.6, body_sh)
    _oval(d, x + 12.4, yy + 24 + fr, 2.6, 2.4, body_sh)
    _oval(d, x + 6.0, yy + 24 + fr, 2.6, 2.4, body_sh)

    _oval(d, x - 15.0, yy + 15.0, 6.4, 5.2, body_sh)
    _oval(d, x + 15.0, yy + 15.0, 6.4, 5.2, body_sh)

    _oval(d, x, yy + 13.0, 16.5, 11.5, body)
    _shadow(d, x, yy + 13.0, 16.5, 11.5, body_sh, 0, 110)
    _patch(d, x, yy + 15.0, 10.5, 7.5, P["belly"])
    _rim(d, x, yy + 13.0, 16.5, 11.5, 150, 246, P["rim"], 3)

    _oval(d, x, hy, 17.5, 12.5, body)
    _shadow(d, x, hy, 17.5, 12.5, body_sh, 0, 108)
    _rim(d, x, hy, 17.5, 12.5, 155, 248, P["rim"], 3)

    for sx in (-1, 1):
        bx = x + sx * 10.5
        _oval(d, bx, hy - 9.0, 7.6, 7.6, body)
        _shadow(d, bx, hy - 9.0, 7.6, 7.6, body_sh, 0, 110)
        d.ellipse([bx - 5.8, hy - 13.4, bx - 3.0, hy - 10.6], fill=P["rim"])

    leaf_base = (x + 6.0, yy - 25.0)
    leaf_tip = (x - 21.0, yy - 29.0)
    leaf_pts = _leaf_pts(leaf_base, leaf_tip, 7.0)
    _poly(d, leaf_pts, P["leaf"], 2)
    _seg(d, leaf_base[0] - 1.0, leaf_base[1] + 1.0, leaf_tip[0] + 2.0,
         leaf_tip[1] + 1.0, P["vein"], 2)

    bud = (x - 23.0, yy - 31.0)
    for i in range(5):
        a = math.pi * 2.0 * i / 5.0 - math.pi * 0.5
        px = bud[0] + 3.4 * math.cos(a)
        py = bud[1] + 3.4 * math.sin(a)
        _oval(d, px, py, 2.8, 2.8, P["gold"], ow=1)
    _oval(d, bud[0], bud[1], 2.4, 2.4, _dark(P["gold"], 0.18), ow=1)
    _seg(d, leaf_tip[0] + 1.0, leaf_tip[1] + 1.0, bud[0] + 2.0, bud[1] + 2.5,
         P["leaf"], 2)

    _blush(d, x - 13.0, hy - 4.0, 3.4, 2.2, P["blush"])
    _blush(d, x + 13.0, hy - 4.0, 3.4, 2.2, P["blush"])

    lid = 0.30 if mood == "wait" else (0.16 if mood == "sad" else 0.0)
    for sx in (-1, 1):
        _eyes(d, x, hy - 9.0, dx, dy, blink, mood, rx=5.0, ry=5.8, gap=10.5,
              lid=lid)
    _brows(d, x, hy - 16.0, 10.5, 3.8, mood)
    _mouth(d, x, hy - 4.0, mood, w=9.0, h=3.6)

    lx, ly = x - 17.0, yy + 8.0
    _taper(d, x - 14.0, yy + 8.0, lx, ly, 6.0, 5.0, body, ow=2)
    _oval(d, lx, ly, 4.4, 4.0, body)
    wx = x + 17.0 + wave_eff * 4.0
    wy = yy + 8.0 - wave_eff * 22.0
    _taper(d, x + 14.0, yy + 8.0, wx, wy, 6.0, 5.0, body, ow=2)
    _oval(d, wx, wy, 4.6, 4.2, body)
    for i in range(3):
        d.ellipse([wx - 3.0 + i * 2.4, wy + 1.6, wx - 1.4 + i * 2.4, wy + 3.2],
                  fill=P["belly"])

    if mood in ("jump", "wave"):
        _star(d, x - 24.0, hy - 16.0, 4.2, WHITE)
        _star(d, x + 25.0, hy - 8.0, 3.2, P["rim"])


# ---------------------------------------------------------------- 2 Fenn --


def _fenn(d, x, y, dx, dy, blink, step, wave, mood):
    P = FENN
    fur = P["fur"]
    shade = P["shade"]
    step = _clamp(float(step), -1.0, 1.0)
    wave = _clamp(float(wave), 0.0, 1.0)
    wave_eff = max(wave, 0.55 if mood == "jump" else 0.0)
    yy = float(y)
    hy = yy - 16.0
    sway = step * 1.2

    tail = [(x + 9, yy + 14), (x + 18, yy + 12), (x + 24, yy + 6), (x + 26, yy - 3)]
    _path(d, tail, fur, 15, ow=2)
    d.line([tail[2], tail[3]], fill=P["tip"], width=13)

    fl, fr = _feet(step, mood)
    _oval(d, x - 7, yy + 24 + fl, 5.2, 3.8, shade)
    _oval(d, x + 7, yy + 24 + fr, 5.2, 3.8, shade)

    _oval(d, x, yy + 11.0, 12.5, 12.0, fur)
    _shadow(d, x, yy + 11.0, 12.5, 12.0, shade, 0, 112)
    _rim(d, x, yy + 11.0, 12.5, 12.0, 152, 246, P["rim"], 3)

    scarf_px = x + 5.0 + step * 2.4
    _poly(d, [(x - 11.0, yy + 1.0), (x + 11.0, yy + 1.0), (x + 10.0, yy + 6.0),
              (x - 10.0, yy + 6.0)], P["scarf"], 2)
    _poly(d, [(scarf_px - 2.0, yy + 5.0), (scarf_px + 3.0, yy + 5.0),
              (scarf_px + 5.0 + step * 2.0, yy + 12.0),
              (scarf_px - 1.0 + step * 2.0, yy + 12.0)], P["scarf_d"], 2)
    _oval(d, x + 6.0, yy + 4.0, 3.4, 3.0, P["scarf_d"])

    ear_l = [(x-18, yy-13), (x-23, yy-40), (x-4, yy-26)]
    ear_r = [(2 * x - p[0], p[1]) for p in ear_l]
    ear_l = [(p[0] - sway, p[1]) for p in ear_l]
    ear_r = [(p[0] + sway, p[1]) for p in ear_r]
    _poly(d, ear_l, fur, 2)
    _poly(d, ear_r, fur, 2)
    _poly(d, [(x - 8.0 - sway, yy - 26.0), (x - 18.0 - sway, yy - 20),
              (x - 19.0 - sway, yy - 33.0)], P["ear_in"], 0)
    _poly(d, [(x + 8.0 + sway, yy - 26.0), (x + 18.0 + sway, yy - 20),
              (x + 19.0 + sway, yy - 33.0)], P["ear_in"], 0)

    _oval(d, x, hy, 18.0, 15.0, fur)
    _shadow(d, x, hy, 18.0, 15.0, shade, 0, 108)
    _rim(d, x, hy, 18.0, 15.0, 156, 248, P["rim"], 3)

    _poly(d, [(x - 6.2, yy - 10.0), (x + 6.2, yy - 10.0), (x + 3.6, yy - 3.4),
              (x, yy - 1.6), (x - 3.6, yy - 3.4)], _light(fur, 0.35), 0)
    _oval(d, x, yy - 9.0, 2.3, 1.8, P["tip"], ow=0)

    _blush(d, x - 12.0, hy + 3.5, 3.2, 2.1, P["blush"])
    _blush(d, x + 12.0, hy + 3.5, 3.2, 2.1, P["blush"])

    lid = 0.30 if mood == "wait" else (0.16 if mood == "sad" else 0.0)
    _eyes(d, x, hy - 1.5, dx, dy, blink, mood, rx=5.2, ry=6.4, gap=7.6, lid=lid)
    _brows(d, x, hy - 8.0, 7.6, 3.8, mood)
    _mouth(d, x, yy - 4.0, mood, w=5.2, h=3.0)

    lx, ly = x - 12.5, yy + 7.0
    _taper(d, x - 9.5, yy + 5.0, lx, ly, 6.4, 5.4, fur, ow=2)
    _oval(d, lx, ly, 4.6, 4.2, fur)
    wx = x + 13.0 + wave_eff * 5.0
    wy = yy + 7.0 - wave_eff * 24.0
    _taper(d, x + 9.5, yy + 5.0, wx, wy, 6.4, 5.4, fur, ow=2)
    _oval(d, wx, wy, 4.8, 4.4, fur)
    _patch(d, wx, wy + 0.8, 2.2, 1.6, _light(fur, 0.3))

    if mood in ("jump", "wave"):
        _star(d, x - 25.0, hy - 12.0, 4.2, WHITE)
        _star(d, x + 26.0, hy - 2.0, 3.2, P["rim"])


# ---------------------------------------------------------------- 3 Nori --


def _nori(d, x, y, dx, dy, blink, step, wave, mood):
    P = NORI
    body = P["body"]
    body_sh = _dark(body, 0.30)
    step = _clamp(float(step), -1.0, 1.0)
    wave = _clamp(float(wave), 0.0, 1.0)
    wave_eff = max(wave, 0.55 if mood == "jump" else 0.0)
    yy = float(y)
    hy = yy - 16.0

    fl, fr = _feet(step, mood)
    for sx, off in ((-1, fl), (1, fr)):
        fx = x + sx * 8.0
        fy = yy + 25.0 + off
        _oval(d, fx, fy, 6.4, 4.0, P["tang"])
        d.ellipse([fx - 6.6, fy - 3.0, fx - 3.8, fy + 0.6], fill=P["band"])
        d.ellipse([fx - 1.0, fy - 3.4, fx + 1.8, fy + 0.2], fill=P["band"])
        d.ellipse([fx + 3.6, fy - 3.0, fx + 6.4, fy + 0.6], fill=P["band"])

    lf_a = 0.45 + step * 0.18
    rf_a = 0.45 + wave_eff * 1.15
    _taper(d, x - 11.0, yy + 3.0, x - 11.0 - 9.0 * math.sin(lf_a),
           yy + 3.0 + 11.0 * math.cos(lf_a), 8.0, 3.0, body_sh, ow=2)
    _taper(d, x + 11.0, yy + 3.0, x + 11.0 + 9.0 * math.sin(rf_a),
           yy + 3.0 + 11.0 * math.cos(rf_a), 8.0, 3.0, body_sh, ow=2)

    _oval(d, x, yy + 9.0, 13.5, 15.0, body)
    _shadow(d, x, yy + 9.0, 13.5, 15.0, body_sh, 0, 110)
    _patch(d, x, yy + 12.0, 9.0, 11.0, P["belly"])
    _rim(d, x, yy + 9.0, 13.5, 15.0, 152, 244, P["rim"], 3)

    _oval(d, x, hy, 16.5, 14.5, body)
    _shadow(d, x, hy, 16.5, 14.5, body_sh, 0, 108)
    _rim(d, x, hy, 16.5, 14.5, 156, 246, P["rim"], 3)

    d.arc([x - 14.5, hy - 13.5, x + 14.5, hy + 9.5], 200, 340, fill=INK, width=7)
    d.arc([x - 14.5, hy - 13.5, x + 14.5, hy + 9.5], 200, 340, fill=P["tang"],
          width=5)
    for sx in (-1, 1):
        px = x + sx * 12.5
        _oval(d, px, hy - 9.5, 6.2, 6.2, P["tang"])
        _oval(d, px, hy - 9.5, 3.2, 3.2, P["band"], ow=0)

    _poly(d, [(x - 3.6, hy + 4.0), (x + 3.6, hy + 4.0), (x, hy + 10.0)],
          P["beak"], 2)

    _blush(d, x - 10.0, hy + 3.0, 2.9, 1.9, P["blush"])
    _blush(d, x + 10.0, hy + 3.0, 2.9, 1.9, P["blush"])

    lid = 0.30 if mood == "wait" else (0.16 if mood == "sad" else 0.0)
    _eyes(d, x, hy - 2.0, dx, dy, blink, mood, rx=4.9, ry=6.0, gap=6.8, lid=lid)
    _brows(d, x, hy - 8.5, 6.8, 3.6, mood)
    _mouth(d, x, hy + 8.0, mood, w=4.6, h=2.8)

    if mood in ("jump", "wave"):
        _star(d, x - 23.0, hy - 11.0, 4.2, WHITE)
        _star(d, x + 24.0, hy - 1.0, 3.2, P["rim"])


# ----------------------------------------------------------------- 4 Fig --


def _fig_wing(d, x, yy, side, wave, fill, vein):
    """Scalloped bat wing; wave lifts it around the shoulder."""
    sx = x + side * 9.0
    sy = yy - 5.0
    pts = [(sx, sy - 2.0),
           (x + side * 20.0, yy - 12.0),
           (x + side * 30.0, yy - 16.0),
           (x + side * 37.0, yy - 17.0),
           (x + side * 33.0, yy - 8.0),
           (x + side * 28.0, yy - 1.0),
           (x + side * 23.0, yy - 7.0),
           (x + side * 18.0, yy - 2.0),
           (x + side * 13.0, yy - 6.0),
           (x + side * 9.5, yy + 1.0)]
    ang = -side * wave * 0.55
    pts = _rotate_pts(pts, sx, sy, ang)
    _poly(d, pts, fill, 2)
    for frac in (0.30, 0.58):
        tx = x + side * 37.0 * frac
        ty = yy - 17.0 * frac - 1.0
        p0 = _rotate_pts([(sx, sy)], sx, sy, ang)[0]
        p1 = _rotate_pts([(tx, ty)], sx, sy, ang)[0]
        _seg(d, p0[0], p0[1], p1[0], p1[1], vein, 2)


def _fig(d, x, y, dx, dy, blink, step, wave, mood):
    P = FIG
    body = P["body"]
    body_sh = _dark(body, 0.24)
    step = _clamp(float(step), -1.0, 1.0)
    wave = _clamp(float(wave), 0.0, 1.0)
    wave_eff = max(wave, 0.55 if mood == "jump" else 0.0)
    yy = float(y)
    hy = yy - 11.0

    _fig_wing(d, x, yy, -1, wave * 0.25, P["wing"], body_sh)
    _fig_wing(d, x, yy, 1, wave_eff, P["wing"], body_sh)

    for sx, off in ((-1, 1), (1, -1)):
        fx = x + sx * 6.0
        fy = yy + 16.0 + off * step * 2.0
        _oval(d, fx, fy, 4.2, 3.0, body)
        d.polygon([(fx - 2.4, fy + 1.6), (fx - 0.6, fy + 1.6), (fx - 1.5, fy + 4.0)],
                  fill=WHITE)
        d.polygon([(fx + 0.6, fy + 1.6), (fx + 2.4, fy + 1.6), (fx + 1.5, fy + 4.0)],
                  fill=WHITE)

    _oval(d, x, yy + 5.0, 11.0, 11.5, body)
    _shadow(d, x, yy + 5.0, 11.0, 11.5, body_sh, 0, 112)
    _rim(d, x, yy + 5.0, 11.0, 11.5, 152, 246, P["rim"], 3)

    ear_sw = step * 1.1
    ear_l = [(x - 4.5, yy - 18.0), (x - 12.5, yy - 20.0), (x - 15.0, yy - 30.0)]
    ear_r = [(2 * x - p[0], p[1]) for p in ear_l]
    ear_l = [(p[0] - ear_sw, p[1]) for p in ear_l]
    ear_r = [(p[0] + ear_sw, p[1]) for p in ear_r]
    _poly(d, ear_l, body, 2)
    _poly(d, ear_r, body, 2)
    _poly(d, [(x - 6.6 - ear_sw, yy - 20.0), (x - 11.0 - ear_sw, yy - 21.0),
              (x - 13.0 - ear_sw, yy - 27.0)], P["ear_in"], 0)
    _poly(d, [(x + 6.6 + ear_sw, yy - 20.0), (x + 11.0 + ear_sw, yy - 21.0),
              (x + 13.0 + ear_sw, yy - 27.0)], P["ear_in"], 0)

    _oval(d, x, hy, 14.5, 12.5, body)
    _shadow(d, x, hy, 14.5, 12.5, body_sh, 0, 108)
    _rim(d, x, hy, 14.5, 12.5, 156, 248, P["rim"], 3)

    _blush(d, x - 9.5, hy + 5.0, 3.0, 2.0, P["blush"])
    _blush(d, x + 9.5, hy + 5.0, 3.0, 2.0, P["blush"])

    lid = 0.30 if mood == "wait" else (0.16 if mood == "sad" else 0.0)
    _eyes(d, x, hy - 1.0, dx, dy, blink, mood, rx=5.4, ry=6.6, gap=6.2, lid=lid)
    _brows(d, x, hy - 8.0, 6.2, 3.4, mood)
    _mouth(d, x, hy + 6.0, mood, w=4.4, h=2.8)
    d.polygon([(x - 4.0, hy + 5.0), (x - 1.8, hy + 5.0), (x - 2.9, hy + 9.0)],
              fill=WHITE)
    d.polygon([(x + 1.8, hy + 5.0), (x + 4.0, hy + 5.0), (x + 2.9, hy + 9.0)],
              fill=WHITE)

    if mood in ("jump", "wave"):
        _star(d, x - 22.0, hy - 14.0, 4.2, WHITE)
        _star(d, x + 23.0, hy - 6.0, 3.2, P["rim"])


# ------------------------------------------------------------------- API ----


def draw(d, pet, x=48, y=51, dx=0, dy=0, blink=False, step=0.0, wave=0.0,
         mood="idle"):
    """Draw one chibi sticker pet straight onto `d` at (x, y).

    d     PIL.ImageDraw for a 96x104 RGBA canvas.
    pet   0 Pom | 1 Sprig | 2 Fenn | 3 Nori | 4 Fig
    x, y  character centre (48, 51 by default).
    dx, dy signed gaze offset in -3..3.
    blink closed eyes.
    step  -1..1 secondary motion (feet, tail, ears, scarf).
    wave  0..1 raises one paw, flipper or wing.
    mood  idle | run | jump | wave | wait | sad | review
    """
    pet = int(pet)
    if pet == 0:
        _pom(d, x, y, dx, dy, blink, step, wave, mood)
    elif pet == 1:
        _sprig(d, x, y, dx, dy, blink, step, wave, mood)
    elif pet == 2:
        _fenn(d, x, y, dx, dy, blink, step, wave, mood)
    elif pet == 3:
        _nori(d, x, y, dx, dy, blink, step, wave, mood)
    elif pet == 4:
        _fig(d, x, y, dx, dy, blink, step, wave, mood)
    else:
        raise ValueError("pet must be 0..4 (Pom, Sprig, Fenn, Nori, Fig)")
