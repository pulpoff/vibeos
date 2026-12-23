#!/usr/bin/python3 -I
# make-space-pack.py OUTDIR [--sheet SHEET.png] [--only a,b,c]: the "VibeOS Space" icon pack for the VibeOS launcher:
# sci-fi hardware in gunmetal, as the Space top shade draws its plates (extension/skinspace.js: the same sun, the same
# gunmetal, glyph metal and cyan lights), lit by make-business-pack.py's renderer (its heights, materials, studio and
# tone curve, imported from beside it) under Space's own sun and a cooler room.
#
# Each icon is a chunky plate of machined gunmetal filling the icon's square: its corners cut at 45 degrees, a deep
# bevel lit along its top, perforated set-backs at the middle of each side (on some, a lit cyan strip), a frame with a
# heavy screw in each corner round a raised inner panel, and the app's glyph on it, solid and embossed in brushed
# silver; some glyphs sit in a knurled steel ring, and a few icons have objects of their own (the camera's lens, the
# folded map, the clock's dial). The glyphs are Font Awesome Free's solid ones (tools/iconpack-business/fontawesome/,
# CC BY 4.0: its LICENSE.txt), as the Business pack's, and VibeOS's own Vibe mark
# (tools/iconpack-business/glyphs/vibe.svg). Byte-for-byte reproducible on the same numpy and Pillow.
#
# Apps the pack does not draw keep their own icon: the launcher puts it on the pack's backplate (iconback: the plate's
# face), cuts what lies outside the face away (iconmask) and lays the plate's frame over it (iconupon).
#
# --sheet: also a contact sheet of the icons drawn, for review.
# --ui DIR: instead, libvibeos's Space parts (libvibeos/space/*.png): the plates' brushed gunmetal (a tile), a list
# row's bezel, a screw, the switch's tracks and knob.
# --widgets DIR: instead, the launcher's Space widgets (vibeos-launcher/widgets/space/): the aviation clock's dial in
# its bezel, its hands and cap, and clock.json, where each goes.
import importlib.util
import json
import math
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont
from scipy import ndimage

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location("business_pack", os.path.join(HERE, "..", "iconpack-business",
                                                                             "make-business-pack.py"))
B = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(B)

# Space's sun (skinspace.js SPACE.light): higher, from the top left; a cool grey room, no warm bounce off the desk
B.LIGHT = np.array([-0.35, -0.70, 0.62]) / np.linalg.norm([-0.35, -0.70, 0.62])
B.STUDIO_BOUNCE = np.array([0.05, 0.07, 0.09])
LIGHT = B.LIGHT

srgb, srgb8, smoothstep, bead, rise, Scene = B.srgb, B.srgb8, B.smoothstep, B.bead, B.rise, B.Scene
vnoise, fbm = B.vnoise, B.fbm

# SPACE_MATERIALS (skinspace.js): the frame's gunmetal, the panel's, the dark rings, the glass, the glyphs' metal and
# the lights
FRAME = np.array([0.14, 0.15, 0.165])
FRAME_ROUGH = 0.32
PANEL = np.array([0.075, 0.083, 0.095])
PANEL_ROUGH = 0.42
BLACK = np.array([0.20, 0.21, 0.23])
GLASS = srgb8([40, 47, 56])
GLYPH = np.array([0.46, 0.55, 0.64])
GLYPH_ROUGH = 0.34
STEEL = np.array([0.56, 0.58, 0.61])            # machined bright steel: the bezels' ring, the knob
CYAN = srgb8([110, 215, 255])
PALE = srgb8([200, 228, 245])
UI_DP = 4


def X():
    return B.XX - B.C


def Y():
    return B.YY - B.C


def halo(img, colour, radius_px, strength):
    """img with a soft glow of `colour` (sRGB 0..1) laid under it: what is drawn, blurred"""
    a = np.asarray(img, dtype=np.float64) / 255
    g = ndimage.gaussian_filter(a[..., 3], radius_px) * strength
    out_a = a[..., 3] + g * (1 - a[..., 3])
    rgb = (a[..., :3] * a[..., 3:4] + np.asarray(colour) * (g * (1 - a[..., 3]))[..., None]) \
        / np.maximum(out_a, 1e-6)[..., None]
    return Image.fromarray(np.round(np.clip(np.dstack([rgb, out_a]), 0, 1) * 255).astype(np.uint8), "RGBA")


# ---- libvibeos's Space parts (libvibeos/space/) ---------------------------------------------------------------------


def panel_tile(px=384, seed=7.0):
    """a square of the plates' brushed gunmetal that tiles: fine streaks along it, a faint mottle, opaque; the card
    lays its light from the top over it (vibeos-space.c)"""
    B.set_canvas(px, ss=1, dp=UI_DP)
    streak = B.periodic(lambda x, y: vnoise(x * 0.02, y, seed), round(B.N / (0.35 * B.DP)))
    streak2 = B.periodic(lambda x, y: vnoise(x * 0.05, y, seed + 2), round(B.N / (0.9 * B.DP)))
    mottle = B.periodic(lambda x, y: fbm(x, y, 3, seed + 5), round(B.N / (24 * B.DP)))
    grain = B.periodic(lambda x, y: vnoise(x, y, seed + 9), round(B.N / (0.5 * B.DP)))
    k = 1 + 0.035 * (streak - 0.5) + 0.03 * (streak2 - 0.5) + 0.04 * (mottle - 0.5) + 0.02 * (grain - 0.5)
    base = np.array([35, 42, 48]) / 255.0
    rgb = base * k[..., None]
    return Image.fromarray(np.round(np.clip(rgb, 0, 1) * 255).astype(np.uint8), "RGB")


def ring_lugs(q, n, width):
    """1 on n lugs round a ring (angular width `width` radians, soft edges), else 0"""
    u = (q / (2 * math.pi) * n) % 1.0
    half = width * n / (4 * math.pi)            # half a lug, in turns of its cell
    return 1 - smoothstep(half - 0.02, half + 0.02, np.abs(u - 0.5))


def bezel(dp=40, margin=4, teeth=10):
    """a list row's bezel (dp across, margin dp round it for its shadow), as the mock-ups': a machined gunmetal gear
    ring, its flat teeth standing well out of it with gaps as wide between them, a dark gap, a thin polished ring,
    and a dark well brushed round its centre, lighter towards the top left; the row draws its glyph in the well"""
    B.set_canvas((dp + 2 * margin) * UI_DP, ss=3, dp=UI_DP, radius=dp / (2 * (dp + 2 * margin)))
    R = B.R_COIN
    sc = Scene()
    r = np.hypot(X(), Y())
    q = np.arctan2(Y(), X())
    tooth = ring_lugs(q + math.pi / teeth, teeth, 0.50 * 2 * math.pi / teeth)
    outer = R * (0.875 + 0.125 * tooth)
    t = outer - r
    sc.cov = np.clip(0.5 + t, 0, 1)
    gear_in, gap_in, ring_in = 0.77 * R, 0.73 * R, 0.66 * R
    gear = r >= gear_in
    gap = (r < gear_in) & (r >= gap_in)
    ring = (r < gap_in) & (r >= ring_in)
    face = r < ring_in
    # the gear a broad rounded band, its teeth a little lower than its crown; the ring a bead; the face a low dome
    hg = 0.05 * R + 0.045 * R * rise(t, 0.030 * R) * rise(r - gear_in, 0.035 * R)
    hr = 0.07 * R + 0.03 * R * bead(gap_in - r, gap_in - ring_in)
    rr = np.maximum(r, 1e-3)
    hf = 0.03 * R + 0.02 * R * np.sqrt(np.clip(1 - (r / ring_in) ** 2, 0, 1))
    sc.H = np.where(gear, hg, np.where(gap, 0.02 * R, np.where(ring, hr, hf)))
    grain = vnoise(q * 40.0, r / (0.4 * B.DP), 5.0)
    lathe = vnoise(r / (0.05 * B.DP), np.full_like(r, 4.0), 3.0)
    sc.put(gear, FRAME * (1.25 + 0.15 * grain)[..., None], 1.0, 0.42)
    sc.put(gap, np.array([0.015, 0.017, 0.02]), 0.0, 0.7)
    sc.put(ring, STEEL * 0.95, 1.0, 0.20)
    sc.put(face, FRAME * (0.62 + 0.05 * lathe)[..., None], 1.0, 0.46)
    sc.brushed = np.where(ring, 0.75, np.where(face, 0.35, 0.0))
    sc.tdir = (-Y() / rr, X() / rr)
    sc.ao = np.where(gap, 0.35, np.where(face, 0.55 + 0.45 * smoothstep(0, 0.10 * R, ring_in - r),
                                         np.where(gear, 0.75 + 0.25 * smoothstep(0, 0.04 * R, r - gear_in), 1.0)))
    # the face's brushing: a soft bright lobe at the top left and a fainter one at the bottom right, as a turned
    # face shows the room
    conic = (0.5 + 0.5 * np.cos(2 * (q + 3 * math.pi / 4))) ** 3
    above = np.clip(0.5 - (X() + Y()) / (2.2 * ring_in), 0, 1)
    # the gear lighter towards the top, its teeth's edges catching the sun at the top left
    sun = np.clip(-(X() * LIGHT[0] + Y() * LIGHT[1]) / R, 0, 1)
    edge = gear * (0.02 * np.clip(-Y() / R + 0.3, 0, 1) + 0.05 * (t < 0.03 * R) * sun)
    sc.emit = (face * (0.006 + 0.022 * conic * (0.4 + 0.6 * above)))[..., None] * np.array([0.70, 0.76, 0.82]) \
        + edge[..., None] * np.array([0.8, 0.85, 0.9])
    return sc.render(shadow=True, shadow_alpha=0.7)


def screw(dp=5.0, margin=1.5):
    """a screw's head: dark domed steel in a ring, a hex socket"""
    side = dp + 2 * margin
    B.set_canvas(round(side * UI_DP * 2), ss=3, dp=UI_DP * 2, radius=dp / (2 * side))
    R = B.R_COIN
    sc = Scene()
    r = np.hypot(X(), Y())
    t = R - r
    sc.cov = np.clip(0.5 + t, 0, 1)
    q = np.arctan2(Y(), X())
    hexr = 0.38 * R * np.cos(math.pi / 6) / np.cos(((q + math.pi / 6) % (math.pi / 3)) - math.pi / 6)
    socket = r < hexr
    sc.H = 0.25 * R * np.sqrt(np.clip(1 - (r / R) ** 2, 0, 1)) - np.where(socket, 0.18 * R, 0)
    sc.put(np.ones(r.shape), FRAME * 1.5, 1.0, 0.30)
    sc.put(socket, np.array([0.01, 0.01, 0.012]), 0.0, 0.8)
    sc.ao = np.where(socket, 0.3, 0.75 + 0.25 * smoothstep(0, 0.2 * R, t))
    return sc.render(shadow=True, shadow_alpha=0.8)


def pill_sd(w, h):
    return B.sd_round_box(X(), Y(), w / 2, h / 2, h / 2)


def switch_track(on, w=52, h=30, margin=6):
    """the switch's track: on, dark blue glass lit from within, a cyan rim of light round it, a pale lit bar where the
    knob is not, a soft blue glow outside; off, a dark groove in a dark rim, a grey dash where the knob is not"""
    side = w + 2 * margin
    B.set_canvas(side * UI_DP, ss=3, dp=UI_DP)
    sc = Scene()
    DP = B.DP
    d = pill_sd(w * DP, h * DP)
    t = -d
    sc.cov = np.clip(0.5 + t, 0, 1)
    rim = 2.0 * DP
    inner = t >= rim
    sc.H = 0.6 * rim * bead(t, rim)
    sc.put(np.ones(d.shape), BLACK * 0.75, 1.0, 0.34)
    yy = Y() / (h * DP / 2)
    if on:
        sc.H = np.where(inner, 0.3 * rim - 0.5 * DP * rise(t - rim, 2 * DP), sc.H)
        # the rim a blue-tinted steel, the glass inside a deep steel blue, lit from its rim
        sc.put(~inner, STEEL * 0.42 * np.array([0.78, 0.92, 1.0]), 1.0, 0.32)
        sc.put(inner, srgb8([40, 76, 106]), 0.0, 0.25, coat=0.4)
        glow = np.exp(-np.clip(t - rim, 0, None) / (1.8 * DP)) * inner
        bar = B.sd_round_box(X() + (w * DP / 2 - 13 * DP), Y(), 6 * DP, 1.8 * DP, 1.8 * DP)
        lit = np.clip(0.5 - bar, 0, 1)
        sc.H = sc.H + 0.4 * DP * lit
        sc.emit = (glow * 0.10 + 0.025 * inner)[..., None] * CYAN + (lit * 1.25)[..., None] * PALE \
            + (np.exp(-np.maximum(bar, 0) / (2.5 * DP)) * 0.14 * inner)[..., None] * CYAN
        sc.ao = np.where(inner, 0.7 + 0.3 * smoothstep(0, 3 * DP, t - rim), 1.0)
        img = sc.render(shadow=False)
        return halo(img, CYAN * 0.7, 2.2 * UI_DP, 0.28)
    sc.H = np.where(inner, 0.2 * rim - 0.8 * DP * rise(t - rim, 2.5 * DP), sc.H)
    sc.put(inner, srgb8([36, 41, 47]), 0.0, 0.5)
    dash = B.sd_round_box(X() - (w * DP / 2 - 13 * DP), Y(), 5.5 * DP, 1.4 * DP, 1.4 * DP)
    dcov = np.clip(0.5 - dash, 0, 1)
    sc.H = sc.H + 0.3 * DP * dcov
    sc.put(dcov, srgb8([84, 90, 97]), 0.0, 0.5)
    sc.ao = np.where(inner, 0.45 + 0.55 * smoothstep(0, 3 * DP, t - rim) * (0.75 + 0.25 * np.clip(yy, -1, 1)), 1.0)
    return sc.render(shadow=True, shadow_alpha=0.5)


def switch_knob(dp=26, margin=6):
    """the switch's knob: machined steel turned on a lathe, its fine rings round the axis, two bright lobes across it,
    a dark chamfer round its edge"""
    side = dp + 2 * margin
    B.set_canvas(side * UI_DP, ss=3, dp=UI_DP, radius=dp / (2 * side))
    R = B.R_COIN
    sc = Scene()
    r = np.hypot(X(), Y())
    t = R - r
    sc.cov = np.clip(0.5 + t, 0, 1)
    edge = 0.10 * R
    face = t >= edge
    q = np.arctan2(Y(), X())
    rings = vnoise(r / (0.05 * B.DP), np.full_like(r, 2.0), 9.0)
    conic = (0.5 + 0.5 * np.cos(2 * q + math.pi / 2)) ** 2
    dome = 0.10 * R * np.sqrt(np.clip(1 - (r / R) ** 2, 0, 1))
    sc.H = dome + np.where(face, 0.002 * R * rings, 0.05 * R * bead(t, edge))
    sc.ao = 1 - 0.5 * np.exp(-((t - edge) / (0.04 * R)) ** 2)
    sc.put(np.ones(r.shape), STEEL * 0.45, 1.0, 0.28)
    sc.put(face, STEEL * (0.52 + 0.08 * rings)[..., None], 1.0, 0.34)
    sc.emit = ((face * (0.01 + 0.16 * conic) * (0.85 + 0.3 * rings)) * sc.cov)[..., None] * np.array([0.80, 0.84,
                                                                                                        0.88])
    return sc.render(shadow=True, shadow_alpha=0.7)


def make_ui(out):
    os.makedirs(out, exist_ok=True)
    parts = {
        "panel.png": panel_tile,
        "bezel.png": bezel,
        "screw.png": screw,
        "switch-track-on.png": lambda: switch_track(True),
        "switch-track-off.png": lambda: switch_track(False),
        "switch-knob.png": switch_knob,
    }
    for name, make in parts.items():
        make().save(os.path.join(out, name), optimize=True)
        print(name, flush=True)


# ---- the pack's icons -----------------------------------------------------------------------------------------------
# A chunky plate of machined gunmetal filling the icon's square (PLATE of the canvas either side of the middle): its
# corners cut at 45 degrees (CHAMFER along each side), a deep bevel round it lit along its top, stepping down at the
# middle of each side to a perforated lower level (NOTCH either side of the middle, DEPTH deep, its ends at 45
# degrees), where some plates have a lit cyan strip; a frame (FRAME_W wide) with a heavy screw in each corner, round a
# raised inner panel with its own corners cut (PANEL_CUT) and a groove round it; the glyph on the panel, solid and
# embossed in brushed silver: lit along its top left, dark along its lower edge, sunk in a dark channel. Some glyphs sit
# in a knurled steel ring, as the mock-ups' round marks. Sizes are of the canvas (N).

PLATE = 0.474
CHAMFER = 0.115
CORNER_K = 0.022            # the cut corners' rounding (a smooth maximum's width)
NOTCH = 0.215
DEPTH = 0.044
FRAME_W = 0.100
PANEL_CUT = 0.13
GLYPH_METAL = np.array([0.44, 0.47, 0.51])


SCALE = 0.60                # an app's own icon on the backplate, as a share of the canvas (inside the panel)


def cv():
    return B.XX, B.YY, B.N, B.C


def coverage(draw):
    """a cairo drawing (draw(cr)) as coverage 0..1 on the canvas"""
    N = B.N
    s_ = B.cairo.ImageSurface(B.cairo.FORMAT_A8, N, N)
    cr = B.cairo.Context(s_)
    draw(cr)
    s_.flush()
    a = np.frombuffer(bytes(s_.get_data()), np.uint8).reshape(N, s_.get_stride())[:, :N]
    return a.astype(np.float64) / 255


def smax(a, b, k):
    """a smooth maximum: max (a, b), its corner rounded over about k"""
    return 0.5 * (a + b + np.sqrt((a - b) ** 2 + k * k))


def chamfer_sd(x, y, half, cut, k):
    """a square half wide, its corners cut at 45 degrees by `cut` along each side, the cuts' corners rounded over k"""
    box = B.sd_round_box(x, y, half, half, 0.5 * cut)
    diag = (np.abs(x) + np.abs(y) - (2 * half - cut)) / math.sqrt(2)
    return smax(box, diag, k)


def plate_sd():
    XX, YY, N, C = cv()
    return chamfer_sd(XX - C, YY - C, PLATE * N, CHAMFER * N, CORNER_K * N)


def panel_sd():
    """the raised inner panel's outline"""
    XX, YY, N, C = cv()
    return chamfer_sd(XX - C, YY - C, (PLATE - FRAME_W) * N, PANEL_CUT * N, 0.016 * N)


def facing(f):
    """how much a slope of the field f (rising outwards: an outline's signed distance) faces the sun, -1..1"""
    gy, gx = np.gradient(f)
    m = np.maximum(np.hypot(gx, gy), 1e-6)
    lx, ly = LIGHT[0], LIGHT[1]
    return (gx * lx + gy * ly) / (m * math.hypot(lx, ly))


def notch_in():
    """positive inside the sides' set-back middles"""
    XX, YY, N, C = cv()
    P, half, depth = PLATE * N, NOTCH * N, DEPTH * N
    x, y = XX - C, YY - C
    s = np.full(x.shape, -1e3)
    for along, across in ((x, y), (y, x)):
        out = np.abs(across) - (P - depth)
        ends = (half + out - np.abs(along)) / math.sqrt(2)
        s = np.maximum(s, np.minimum(out, ends))
    return s


def screw_at(sc, cx, cy, rs, base_h):
    XX, YY, N, C = cv()
    r = np.hypot(XX - cx, YY - cy)
    head = r < rs
    q = np.arctan2(YY - cy, XX - cx)
    hexr = 0.42 * rs * math.cos(math.pi / 6) / np.cos(((q + math.pi / 6) % (math.pi / 3)) - math.pi / 6)
    socket = r < hexr
    h = base_h + 0.30 * rs * np.sqrt(np.clip(1 - (r / rs) ** 2, 0, 1)) - np.where(socket, 0.22 * rs, 0)
    sc.H = np.where(head, h, sc.H)
    sc.smooth = np.where(head, h, sc.smooth)
    sc.put(head, FRAME * 2.1, 1.0, 0.26)
    sc.put(socket, np.array([0.01, 0.011, 0.013]), 0.0, 0.8)
    sc.brushed = np.where(head, 0, sc.brushed)
    # the countersink round it: a dark ring
    sink = np.exp(-((r - rs * 1.08) / (0.22 * rs)) ** 2)
    sc.ao = sc.ao * (1 - 0.75 * sink) * np.where(socket, 0.35, 1.0)
    # its dome catches the sun at the top left
    lit = np.clip(-((XX - cx) * LIGHT[0] + (YY - cy) * LIGHT[1]) / rs, 0, 1) * head * ~socket
    sc.emit = sc.emit + (0.10 * lit ** 2)[..., None] * np.array([0.85, 0.9, 0.95])


def space_plate(seed=0.0, lights=False, details=True):
    """the plate without its glyph: the Scene, the face (the panel, where a glyph may stand) and the top level's inward
    distance"""
    XX, YY, N, C = cv()
    sc = Scene()
    d = plate_sd()
    t = -d
    sc.cov = np.clip(0.5 + t, 0, 1)
    tt = -smax(d, notch_in(), 0.006 * N)
    top = tt > 0
    P = PLATE * N
    # the set-backs low, on a small bevel; the frame high over a deep one
    base_h = 0.014 * N * rise(t, 0.010 * N)
    frame_h = 0.014 * N + 0.028 * N * rise(tt, 0.026 * N)
    H = np.where(top, np.maximum(base_h, frame_h), base_h)
    # the lower level perforated: a grid of small round holes
    pitch = 0.017 * N
    mx = (XX / pitch) % 1 - 0.5
    my = (YY / pitch) % 1 - 0.5
    hole = np.clip(1 - np.hypot(mx, my) / 0.30, 0, 1)
    lower = (~top) & (t > 0.008 * N)
    H = H - np.where(lower, 0.004 * N * np.sqrt(hole), 0)
    # the inner panel: raised a little on its own bevel, a dark groove round it
    pin = -panel_sd()
    panel = pin > 0
    groove = np.exp(-((pin + 0.007 * N) / (0.0045 * N)) ** 2) * top
    H = H + np.where(panel, 0.007 * N * rise(pin, 0.008 * N), 0) - 0.006 * N * groove
    sc.H = H
    sc.smooth = H + 0.006 * N * groove
    streak = vnoise(XX / (40 * B.DP), YY / (0.22 * B.DP), seed) * 0.6 + 0.4 * vnoise(XX / (12 * B.DP),
                                                                                    YY / (0.6 * B.DP), seed + 3)
    above = np.clip(0.5 - (YY - C) / N, 0, 1)
    tint = np.array([1.02, 1.0, 0.92])      # the gunmetal's blue taken down to the mock-ups' grey
    sc.put(np.ones((N, N)), FRAME * (0.86 + 0.30 * above + 0.05 * streak)[..., None] * tint, 1.0, 0.38)
    sc.put(panel, FRAME * (0.80 + 0.26 * above + 0.04 * streak)[..., None] * tint, 1.0, 0.42)
    sc.brushed = np.where(top, 0.55, 0.0)
    sc.tdir = (np.ones((N, N)), np.zeros((N, N)))
    sc.put(lower, FRAME * (0.30 + 0.16 * (1 - hole))[..., None], 1.0, 0.50)
    sc.put(lower & (hole > 0.35), np.array([0.012, 0.013, 0.015]), 0.0, 0.8)
    sc.ao = np.where(lower, 0.45 + 0.55 * smoothstep(0, 0.02 * N, -tt), 1.0) * (1 - 0.65 * groove)
    # the bevels catch the sun along their top left, and fall dark along their bottom right
    bevel = top & (tt < 0.026 * N)
    f_out = facing(-tt)
    sc.emit = (bevel * 0.13 * np.clip(f_out, 0, 1) ** 1.5)[..., None] * np.array([0.82, 0.88, 0.95])
    sc.ao = sc.ao * (1 - 0.35 * bevel * np.clip(-f_out, 0, 1))
    pbevel = panel & (pin < 0.008 * N)
    f_in = facing(-pin)
    sc.emit = sc.emit + (pbevel * 0.09 * np.clip(f_in, 0, 1))[..., None] * np.array([0.82, 0.88, 0.95])
    sc.ao = sc.ao * (1 - 0.30 * pbevel * np.clip(-f_in, 0, 1))
    if lights:
        # the lit strips in the left and the right set-back middles
        for sx in (-1, 1):
            cx = C + sx * (P - DEPTH * N / 2 - 0.001 * N)
            sd = B.sd_round_box(XX - cx, YY - C, 0.0055 * N, 0.125 * N, 0.0055 * N)
            slot = np.clip(0.5 - sd, 0, 1)
            sc.H = sc.H - 0.004 * N * slot
            sc.put(slot, np.array([0.02, 0.03, 0.04]), 0.0, 0.2)
            glow = np.exp(-np.maximum(sd, 0) / (0.010 * N))
            sc.emit = sc.emit + (slot * 1.1)[..., None] * PALE + (glow * 0.35 * (1 - slot))[..., None] * CYAN
    if details:
        # a short slot in the frame's top, two small marks on the panel's bottom right, engraved
        for (cx, cy, hw, hh) in ((C, C - P + 0.066 * N, 0.050 * N, 0.0055 * N),
                                 (C + 0.17 * N, C + P - 0.135 * N, 0.030 * N, 0.0050 * N),
                                 (C + 0.235 * N, C + P - 0.135 * N, 0.020 * N, 0.0050 * N)):
            m = np.clip(0.5 - B.sd_round_box(XX - cx, YY - cy, hw, hh, 0.002 * N), 0, 1)
            sc.H = sc.H - 0.004 * N * m
            sc.ao = sc.ao * (1 - 0.6 * m)
    for sx in (-1, 1):
        for sy in (-1, 1):
            screw_at(sc, C + sx * (P - 0.088 * N), C + sy * (P - 0.088 * N), 0.030 * N, float(frame_h.max()))
    face = panel & (pin > 0.012 * N)
    return sc, face, tt


def raise_glyph(sc, face, g, height=0.036, bevel=0.017, colour=GLYPH_METAL, rough=0.22, shadow=True, channel=True):
    """the glyph of signed distance g embossed out of the face in brushed silver: brighter towards the top left, its
    bevel lit along its top left and dark along its lower edge; sunk in a narrow dark channel (channel)"""
    XX, YY, N, C = cv()
    if channel:
        ch = np.exp(-((g - 0.008 * N) / (0.0045 * N)) ** 2) * (g > 0) * face
        sc.H = sc.H - 0.007 * N * ch
        sc.smooth = sc.smooth - 0.007 * N * ch
        sc.ao = sc.ao * (1 - 0.70 * ch)
    gh = rise(-g, bevel * N) * (g < 0.5)
    cov = np.clip(0.5 - g, 0, 1) * face
    pillow = 0.005 * N * np.sqrt(np.clip(-g / (0.05 * N), 0, 1))
    raised = sc.smooth + height * N * gh + pillow * (g < 0)
    sc.H = np.where(face, sc.H * (1 - cov) + raised * cov, sc.H)
    sc.smooth = np.where(face, sc.smooth * (1 - cov) + raised * cov, sc.smooth)
    diag = np.clip(0.5 - ((XX - C) + (YY - C)) / N, 0, 1)
    band = (g < 0) & (g > -bevel * N)
    f = facing(g)
    lit = band * np.clip(f, 0, 1)
    dark = band * np.clip(-f, 0, 1)
    sc.put(cov, np.asarray(colour) * (0.42 + 0.95 * diag)[..., None] * (1 - 0.70 * dark)[..., None], 1.0, rough)
    sc.brushed = sc.brushed * (1 - cov) + 0.45 * cov
    tx, ty = sc.tdir
    sc.tdir = (tx * (1 - cov) + 0.7071 * cov, ty * (1 - cov) - 0.7071 * cov)
    sc.emit = sc.emit * (1 - cov[..., None]) + (cov * (0.015 + 0.10 * diag ** 2 + 0.24 * lit))[..., None] \
        * np.array([0.76, 0.84, 0.92])
    sc.ao = np.where(cov > 0.5, 1.0 - 0.25 * dark, sc.ao)
    if shadow:
        k = height * N * 1.1
        sh = ndimage.shift(np.clip(0.5 - g, 0, 1), (-LIGHT[1] / LIGHT[2] * k, -LIGHT[0] / LIGHT[2] * k), order=1)
        sh = ndimage.gaussian_filter(sh, 0.010 * N)
        sc.shadow = sc.shadow * (1 - 0.85 * sh * (1 - cov) * face)


def ring(sc, face, radius=0.315, width=0.040):
    """a raised steel ring round the middle of the face, its inside a little lower and darker: that inside"""
    XX, YY, N, C = cv()
    r = np.hypot(XX - C, YY - C)
    R, w = radius * N, width * N
    band = np.abs(r - R) < w / 2
    u = (r - (R - w / 2)) / w
    inner = r < R - w / 2
    base = sc.smooth.copy()
    h = base + 0.024 * N * np.sqrt(np.clip(1 - (2 * u - 1) ** 2, 0, 1))
    # knurled round its outer half, as the mock-ups' round bezels
    q = np.arctan2(YY - C, XX - C)
    h = h - np.where(u > 0.55, 0.004 * N * (0.5 + 0.5 * np.cos(q * 64)), 0)
    sc.H = np.where(band & face, h, np.where(inner, sc.H - 0.004 * N, sc.H))
    sc.smooth = np.where(band & face, h, np.where(inner, sc.smooth - 0.004 * N, sc.smooth))
    sc.put(band & face, STEEL * 0.66, 1.0, 0.20)
    sc.emit = sc.emit + ((band & face) * 0.10 * np.clip(facing(-(R - r)) * np.sign(u - 0.5), 0, 1))[..., None] \
        * np.array([0.82, 0.88, 0.95])
    rr = np.maximum(r, 1e-3)
    sc.brushed = np.where(band, 0.7, np.where(inner, 0.3, sc.brushed))
    tx, ty = sc.tdir
    sc.tdir = (np.where(band | inner, -(YY - C) / rr, tx), np.where(band | inner, (XX - C) / rr, ty))
    sc.base = np.where(inner[..., None], sc.base * 0.72, sc.base)
    sc.ao = sc.ao * np.where(inner, 0.55 + 0.45 * smoothstep(0, 0.03 * N, R - w / 2 - r), 1.0)
    sh = ndimage.gaussian_filter(ndimage.shift((band & face).astype(float), (0.012 * N, 0.008 * N), order=1),
                                 0.008 * N)
    sc.shadow = sc.shadow * (1 - 0.5 * sh * ~band)
    return inner & face


def icon(glyph, box=0.56, style="plate", dy=0.0, seed=0.0, dx=0.0, lights=False):
    """an app's plate: its solid glyph (box: its box across, of the canvas) embossed on the panel, plain or in a
    knurled steel ring; lights: the plate's lit side strips, as some of the mock-ups' plates have"""
    XX, YY, N, C = cv()
    sc, face, tt = space_plate(seed, lights=lights)
    where = face
    if style == "ring":
        where = ring(sc, face)
        box = min(box, 0.44)
    m = B.glyph_mask(glyph, box * N, C + dx * N, C + dy * N)
    raise_glyph(sc, where, B.sdf_of(m))
    return sc


def lens_icon():
    """the camera: a big lens on the plate, its steel bezel ringed, dark glass with the room's reflection; a
    viewfinder window at the top left, a sensor dot at the top right"""
    XX, YY, N, C = cv()
    sc, face, tt = space_plate(6.0, lights=True, details=False)
    cy = C + 0.02 * N
    r = np.hypot(XX - C, YY - cy)
    R1 = 0.33 * N
    lens = r < R1
    tl = R1 - r
    w_bez, w_dark = 0.075 * N, 0.035 * N
    bez = lens & (tl < w_bez)
    dark = lens & (tl >= w_bez) & (tl < w_bez + w_dark)
    glass = lens & (tl >= w_bez + w_dark)
    rg = R1 - w_bez - w_dark
    base = sc.smooth
    h_bez = base + 0.045 * N * bead(tl, w_bez) + 0.01 * N
    h = np.where(bez, h_bez, np.where(dark, base + 0.03 * N,
                                      base + 0.025 * N + 0.03 * N * np.sqrt(np.clip(1 - (r / rg) ** 2, 0, 1))))
    sc.H = np.where(lens, h, sc.H)
    sc.smooth = np.where(lens, h, sc.smooth)
    # the bezel's knurled ring: fine grooves round it
    q = np.arctan2(YY - cy, XX - C)
    knurl = 0.5 + 0.5 * np.cos(q * 90)
    sc.H = sc.H - np.where(bez & (tl > 0.015 * N) & (tl < 0.05 * N), 0.002 * N * knurl, 0)
    sc.put(bez, STEEL * 0.60, 1.0, 0.24)
    sc.put(dark, np.array([0.02, 0.022, 0.026]), 0.0, 0.5)
    sc.put(glass, srgb8([14, 22, 34]), 0.0, 0.05, coat=1.0)
    rr = np.maximum(r, 1e-3)
    sc.brushed = np.where(bez, 0.7, np.where(lens, 0, sc.brushed))
    tx, ty = sc.tdir
    sc.tdir = (np.where(bez, -(YY - cy) / rr, tx), np.where(bez, (XX - C) / rr, ty))
    rings = sum(np.exp(-((r - k * rg) / (0.03 * rg)) ** 2) for k in (0.45, 0.75))
    blue = np.exp(-(((XX - C) + 0.30 * rg) ** 2 + ((YY - cy) + 0.35 * rg) ** 2) / (0.30 * rg) ** 2)
    sc.emit = np.where(lens[..., None], 0, sc.emit) + (glass * (0.06 * rings + 0.30 * blue))[..., None] \
        * np.array([0.45, 0.65, 0.95])
    sh = ndimage.gaussian_filter(ndimage.shift(lens.astype(float), (0.02 * N, 0.014 * N), order=1), 0.012 * N)
    sc.shadow = sc.shadow * np.where(lens, 1.0, 1 - 0.6 * sh)
    # the viewfinder and the sensor
    P = PLATE * N
    vd = B.sd_round_box(XX - (C - 0.20 * N), YY - (C - P + 0.10 * N), 0.055 * N, 0.025 * N, 0.012 * N)
    vf = np.clip(0.5 - vd, 0, 1) * face
    sc.H = sc.H - 0.006 * N * vf
    sc.put(vf, srgb8([16, 24, 34]), 0.0, 0.08, coat=1.0)
    sd = np.hypot(XX - (C + 0.22 * N), YY - (C - P + 0.10 * N)) - 0.02 * N
    sdot = np.clip(0.5 - sd, 0, 1) * face
    sc.H = sc.H - 0.004 * N * sdot
    sc.put(sdot, srgb8([20, 30, 44]), 0.0, 0.1, coat=1.0)
    return sc


def map_icon():
    """a folded map, as the mock-ups': three panels in a zigzag, solid and embossed in silver, its folds and a
    terrain's contour lines engraved in it"""
    XX, YY, N, C = cv()
    sc, face, tt = space_plate(7.0)
    x0, x1, top, dip = C - 0.30 * N, C + 0.30 * N, C - 0.255 * N, 0.048 * N
    bot = top + 0.465 * N
    pw = (x1 - x0) / 3
    xs = [x0, x0 + pw, x0 + 2 * pw, x1]
    dd = [0, dip, 0, dip]

    def body(cr):
        cr.move_to(xs[0], top + dd[0])
        for x, d_ in zip(xs[1:], dd[1:]):
            cr.line_to(x, top + d_)
        for x, d_ in zip(reversed(xs), reversed(dd)):
            cr.line_to(x, bot + d_)
        cr.close_path()
        cr.fill()

    def folds(cr):
        cr.set_line_width(0.010 * N)
        for x, d_ in zip(xs[1:3], dd[1:3]):
            cr.move_to(x, top + d_)
            cr.line_to(x, bot + d_)
            cr.stroke()

    def contours(cr):
        cr.set_line_width(0.009 * N)
        cr.set_line_cap(B.cairo.LINE_CAP_ROUND)
        for k, (cx, cy, rx, ry) in enumerate(((C - 0.06 * N, C + 0.03 * N, 0.17, 0.11),
                                              (C - 0.05 * N, C + 0.03 * N, 0.115, 0.07),
                                              (C - 0.04 * N, C + 0.035 * N, 0.06, 0.035),
                                              (C + 0.16 * N, C - 0.10 * N, 0.075, 0.055),
                                              (C + 0.16 * N, C - 0.10 * N, 0.035, 0.025))):
            cr.save()
            cr.translate(cx, cy)
            cr.scale(rx * N, ry * N)
            cr.new_path()
            for i in range(73):
                t = i / 72 * 2 * math.pi
                wob = 1 + 0.12 * math.sin(3 * t + k) + 0.06 * math.cos(5 * t + 2 * k)
                (cr.move_to if i == 0 else cr.line_to)(wob * math.cos(t), wob * math.sin(t))
            cr.close_path()
            cr.restore()
            cr.stroke()
    inside = coverage(body)
    raise_glyph(sc, face, B.sdf_of(inside))
    inner = ndimage.binary_erosion(inside > 0.5, iterations=int(0.022 * N))
    lines = np.maximum(coverage(contours) * inner, coverage(folds) * (inside > 0.5))
    sc.H = sc.H - 0.006 * N * lines
    sc.smooth = sc.smooth - 0.006 * N * lines
    sc.base = sc.base * (1 - 0.55 * lines)[..., None]
    sc.emit = sc.emit * (1 - lines)[..., None]
    sc.ao = sc.ao * (1 - 0.5 * lines)
    return sc


def gallery_icon():
    return icon("image", 0.60, seed=5.0)


def clock_icon():
    """the clock: an aviation dial in a steel ring: a dark face, the minute track, twelve bold marks, silver hands"""
    XX, YY, N, C = cv()
    sc, face, tt = space_plate(2.0, lights=True, details=False)
    inner = ring(sc, face, radius=0.32, width=0.040)
    r = np.hypot(XX - C, YY - C)
    rf = 0.32 * N - 0.020 * N
    sc.base = np.where(inner[..., None], np.broadcast_to(FRAME * 0.22, sc.base.shape), sc.base)
    sc.rough = np.where(inner, 0.5, sc.rough)
    marks = np.zeros((N, N), bool)
    for i in range(60):
        a = i * math.pi / 30
        ux, uy = math.sin(a), -math.cos(a)
        along = (XX - C) * ux + (YY - C) * uy
        across = np.abs(-(XX - C) * uy + (YY - C) * ux)
        long_ = i % 5 == 0
        r0 = rf * (0.70 if long_ else 0.84)
        w = rf * (0.075 if long_ else 0.02)
        marks |= (along > r0) & (along < rf * 0.93) & (across < w / 2)
    raise_glyph(sc, inner, B.sdf_of(marks.astype(float)), height=0.006, bevel=0.004, colour=STEEL * 0.85,
                shadow=False)
    for a, ln, w in (((10 + 9 / 60) * math.pi / 6, rf * 0.52, rf * 0.11), (9 * math.pi / 30, rf * 0.80, rf * 0.08)):
        raise_glyph(sc, inner, B.hand_sd(C, C, a, ln, w, rf * 0.12), height=0.022, bevel=0.008)
    raise_glyph(sc, inner, r - rf * 0.08, height=0.03, bevel=0.012)
    return sc


ICONS = {
    "phone":      lambda: icon("phone", 0.56, seed=1),
    "messaging":  lambda: icon("comment-dots", 0.58, seed=2),
    "contacts":   lambda: icon("address-book", 0.58, seed=3),
    "browser":    lambda: icon("globe", 0.42, "ring", seed=4, lights=True),
    "camera":     lens_icon,
    "gallery":    gallery_icon,
    "files":      lambda: icon("folder-open", 0.60, seed=6),
    "settings":   lambda: icon("gear", 0.42, "ring", seed=7, lights=True),
    "store":      lambda: icon("bag-shopping", 0.54, seed=8, dy=-0.01),
    "clock":      clock_icon,
    "calendar":   lambda: icon("calendar-days", 0.56, seed=9),
    "maps":       map_icon,
    "music":      lambda: icon("music", 0.38, "ring", seed=10),
    "podcasts":   lambda: icon("podcast", 0.40, "ring", seed=11),
    "notes":      lambda: icon("pen-to-square", 0.56, seed=12),
    "memo":       lambda: icon("note-sticky", 0.54, seed=13),
    "documents":  lambda: icon("file-lines", 0.58, seed=14),
    "terminal":   lambda: icon("terminal", 0.56, seed=15, lights=True),
    "weather":    lambda: icon("cloud-sun", 0.60, seed=16, lights=True),
    "compass":    lambda: icon("compass", 0.42, "ring", seed=17),
    "calculator": lambda: icon("calculator", 0.56, seed=18),
    "recorder":   lambda: icon("microphone", 0.36, "ring", seed=19, lights=True),
    "video":      lambda: icon("film", 0.56, seed=20),
    "email":      lambda: icon("envelope", 0.58, seed=21),
    "dictate":    lambda: icon("microphone-lines", 0.38, "ring", seed=22, lights=True),
    "car":        lambda: icon("car", 0.58, seed=23, lights=True),
    "obd2":       lambda: icon("gauge-high", 0.42, "ring", seed=24, lights=True),
    "info":       lambda: icon("microchip", 0.54, seed=25, lights=True),
    "getit":      lambda: icon("magnet", 0.38, "ring", seed=26),
    "installer":  lambda: icon("box-open", 0.60, seed=27),
    "android":    lambda: icon("android", 0.58, seed=28, lights=True),
    "download":   lambda: icon("download", 0.54, seed=29, lights=True),
    # the apps with a mark of their own, kept, as in the Business pack: Vibe's head (glyphs/vibe.svg), Navi's turn
    # sign, VibeGram's two bubbles, Racer's flag, Yesman's thumb, MeinBlox's cubes
    "vibe":       lambda: icon("glyphs/vibe", 0.56, seed=30, lights=True),
    "navi":       lambda: icon("diamond-turn-right", 0.42, "ring", seed=31, lights=True),
    "vibegram":   lambda: icon("comments", 0.42, "ring", seed=32, lights=True),
    "racer":      lambda: icon("flag-checkered", 0.54, seed=33),
    "yesman":     lambda: icon("thumbs-up", 0.40, "ring", seed=34),
    "meinblox":   lambda: icon("cubes", 0.58, seed=35),
}


def backplate():
    """iconback: the plate without a glyph, which an app's own icon is laid on"""
    sc, face, tt = space_plate(31.0, lights=True)
    return sc.render(shadow=True, shadow_alpha=0.6)


def face_cut():
    """where an app's own icon shows: the panel inside its bevel, its edge soft over a px"""
    XX, YY, N, C = cv()
    return np.clip(0.5 - (panel_sd() + 0.008 * N), 0, 1)


def upon():
    """iconupon: the plate's frame, its screws, notches and lights, laid over an app's own icon: the plate with its
    face cut out, and the face's edge shaded"""
    img = backplate()
    a = np.asarray(img, dtype=np.float64) / 255
    face = B.downsample(np.dstack([np.zeros((B.N, B.N, 3)), face_cut()]))
    f = np.asarray(face, dtype=np.float64)[..., 3] / 255
    rgba = a.copy()
    rgba[..., 3] = a[..., 3] * (1 - f)
    # the frame's shade on the icon inside it
    XX, YY, N, C = cv()
    d = panel_sd() + 0.008 * N
    vign = B.downsample(np.dstack([np.zeros((N, N, 3)), 0.5 * (1 - smoothstep(0, 0.03 * N, -d)) * (d < 0)]))
    v = np.asarray(vign, dtype=np.float64)[..., 3] / 255
    out_a = rgba[..., 3] + v * (1 - rgba[..., 3])
    rgb = rgba[..., :3] * (rgba[..., 3] / np.maximum(out_a, 1e-6))[..., None]
    return Image.fromarray(np.round(np.clip(np.dstack([rgb, out_a]), 0, 1) * 255).astype(np.uint8), "RGBA")


def mask():
    """iconmask: opaque outside the face, where an app's own icon is cut away"""
    rgba = np.zeros((B.N, B.N, 4))
    rgba[..., 3] = 1 - face_cut()
    return B.downsample(rgba)


def sheet(images, path, cols=6):
    cell = 300
    names = list(images)
    rows = (len(names) + cols - 1) // cols
    W, Hh = cols * cell, rows * cell + 40
    yy, xx = np.mgrid[0:Hh, 0:W]
    v = 1 - 0.5 * np.hypot((xx - W / 2) / W, (yy - Hh / 2) / Hh)
    bg = np.dstack([0.075 * v, 0.085 * v, 0.10 * v])
    im = Image.fromarray(np.round(bg * 255).astype(np.uint8), "RGB").convert("RGBA")
    dr = ImageDraw.Draw(im)
    try:
        font = ImageFont.truetype("/usr/share/fonts/truetype/roboto/unhinted/RobotoTTF/Roboto-Medium.ttf", 20)
    except OSError:
        font = ImageFont.load_default()
    for i, n in enumerate(names):
        img = images[n]
        x, y = (i % cols) * cell + (cell - img.width) // 2, (i // cols) * cell + 6
        im.alpha_composite(img, (x, y))
        w = dr.textlength(n, font=font)
        dr.text((x + img.width / 2 - w / 2, y + img.height + 4), n, fill=(220, 230, 240, 255), font=font)
    im.convert("RGB").save(path)


def make_pack(out, only=None, sheet_path=None):
    os.makedirs(os.path.join(out, "icons"), exist_ok=True)
    B.set_canvas(B.PX if B.PX == 256 else 256)
    done = {}
    for name, make in ICONS.items():
        if only and name not in only:
            continue
        img = make().render(shadow=True, shadow_alpha=0.6)
        img.save(os.path.join(out, "icons", name + ".png"), optimize=True)
        done[name] = img
        print(name, flush=True)
    if not only:
        backplate().save(os.path.join(out, "icons", "iconback.png"), optimize=True)
        upon().save(os.path.join(out, "icons", "iconupon.png"), optimize=True)
        mask().save(os.path.join(out, "icons", "iconmask.png"), optimize=True)
        with open(os.path.join(out, "pack.json"), "w") as f:
            json.dump({"id": "space", "title": "VibeOS Space", "scale": SCALE, "shape": "rounded",
                       "iconback": ["iconback"], "iconmask": ["iconmask"], "iconupon": ["iconupon"]}, f, indent=1)
        with open(os.path.join(out, "gnome-map.json"), "w") as f:
            json.dump(B.vibeos_map(), f, indent=1, sort_keys=True)
        with open(os.path.join(out, "appfilter.json"), "w") as f:
            json.dump({}, f)
    if sheet_path:
        sheet(done, sheet_path)
    print(len(done), "icons in", out)


# ---- the launcher's Space clock (vibeos-launcher/widgets/space/) ---------------------------------------------------
# As the mock-ups' home screen clock: an aviation dial in a wide steel bezel with small screws round it and a crown at
# three, on a gunmetal housing with a big screw in each corner; a dark brushed face, its minute track, lume bars at
# the hours, light numerals, an inner ring with a cross; hands of steel with lume down their middles, a steel cap. No
# second hand. Sizes are of the side.

WIDGET_PX = 768
W_BEZEL_R = 0.43            # the bezel's outer radius
W_BEZEL_W = 0.072           # its width
W_HOUSING = 0.405           # the housing's half width, its corners' chamfer
W_CHAMFER = 0.075
W_HANDS = {                 # length, width at the centre, tail (of the face's radius), height (of the side)
    "hour": (0.52, 0.10, 0.12, 0.016),
    "minute": (0.80, 0.075, 0.12, 0.020),
}
LUME = srgb8([214, 232, 244])
LUME_BLUE = srgb8([150, 205, 240])          # the hours' bars


def text_mask(texts, size, weight=B.cairo.FONT_WEIGHT_NORMAL, family="Roboto Medium"):
    """texts [(text, cx, cy)] centred at their points, size px: coverage"""
    def draw(cr):
        cr.select_font_face(family, B.cairo.FONT_SLANT_NORMAL, weight)
        cr.set_font_size(size)
        for text, x, y in texts:
            e = cr.text_extents(text)
            cr.move_to(x - (e.x_bearing + e.width / 2), y - (e.y_bearing + e.height / 2))
            cr.show_text(text)
    return coverage(draw)


def widget_dial():
    XX, YY, N, C = cv()
    sc = Scene()
    x, y = XX - C, YY - C
    r = np.hypot(x, y)
    q = np.arctan2(y, x)
    # the housing: a square with chamfered corners, brushed across
    hw, ch = W_HOUSING * N, W_CHAMFER * N
    hd = np.maximum(B.sd_round_box(x, y, hw, hw, 0.02 * N), (np.abs(x) + np.abs(y) - (2 * hw - ch)) / math.sqrt(2))
    # the crown at three: a knurled drum out of the bezel's side
    Rb = W_BEZEL_R * N
    cd = B.sd_round_box(x - (Rb + 0.018 * N), y, 0.024 * N, 0.050 * N, 0.010 * N)
    stem = B.sd_round_box(x - (Rb - 0.005 * N), y, 0.02 * N, 0.022 * N, 0.004 * N)
    bez = r - Rb
    whole = np.minimum(np.minimum(hd, bez), np.minimum(cd, stem))
    sc.cov = np.clip(0.5 - whole, 0, 1)
    house = hd < 0.5
    sc.H = 0.02 * N * rise(-hd, 0.008 * N) * house
    sc.smooth = sc.H.copy()
    streak = vnoise(XX / (40 * B.DP), YY / (0.22 * B.DP), 3.0)
    above = np.clip(0.5 - y / N, 0, 1)
    sc.put(house, FRAME * (0.78 + 0.22 * above + 0.05 * streak)[..., None], 1.0, 0.40)
    sc.brushed = np.where(house, 0.55, 0.0)
    sc.tdir = (np.ones((N, N)), np.zeros((N, N)))
    # a groove round the housing's top, inside its edge
    gro = np.exp(-((-hd - 0.018 * N) / (0.003 * N)) ** 2) * house
    sc.H = sc.H - 0.003 * N * gro
    sc.ao = sc.ao * (1 - 0.5 * gro)
    # the corners' big screws
    for sx in (-1, 1):
        for sy in (-1, 1):
            screw_at(sc, C + sx * (hw - 0.062 * N), C + sy * (hw - 0.062 * N), 0.028 * N, 0.02 * N)
    # the crown and its stem
    for dd, kn in ((stem, False), (cd, True)):
        m = dd < 0.5
        u = np.clip((y + 0.052 * N) / (0.104 * N), 0, 1)
        h = 0.03 * N + 0.02 * N * np.sqrt(np.clip(1 - (2 * u - 1) ** 2, 0, 1))
        if kn:
            h = h - 0.003 * N * (0.5 + 0.5 * np.cos(y / (0.0085 * N) * 2 * math.pi))
        sc.H = np.where(m, h, sc.H)
        sc.smooth = np.where(m, h, sc.smooth)
        sc.put(m, STEEL * 0.62, 1.0, 0.26)
        sc.brushed = np.where(m, 0.6, sc.brushed)
        sc.tdir = (np.where(m, 1.0, sc.tdir[0]), np.where(m, 0.0, sc.tdir[1]))
    sh = ndimage.gaussian_filter(ndimage.shift((r < Rb).astype(float), (0.016 * N, 0.010 * N), order=1), 0.014 * N)
    sc.ao = sc.ao * np.where(r < Rb, 1.0, 1 - 0.65 * sh)
    # the bezel: a wide ring of steel, crowned, brushed round, its screws
    bw = W_BEZEL_W * N
    ring_m = (r < Rb) & (r >= Rb - bw)
    u = (Rb - r) / bw
    # flat on top, its edges bevelled: matte machined gunmetal, as the mock-ups' bezel, not a polished tube
    flat = smoothstep(0.0, 0.22, u) * smoothstep(0.0, 0.18, 1 - u)
    h = 0.04 * N + 0.024 * N * flat
    sc.H = np.where(ring_m, h, sc.H)
    sc.smooth = np.where(ring_m, h, sc.smooth)
    sc.put(ring_m, STEEL * (0.30 + 0.10 * above)[..., None], 1.0, 0.44)
    rr = np.maximum(r, 1e-3)
    sc.brushed = np.where(ring_m, 0.65, sc.brushed)
    sc.tdir = (np.where(ring_m, -y / rr, sc.tdir[0]), np.where(ring_m, x / rr, sc.tdir[1]))
    for k in range(12):
        if k == 3:
            continue
        a = k * math.pi / 6
        screw_at(sc, C + (Rb - bw / 2) * math.sin(a), C - (Rb - bw / 2) * math.cos(a), 0.0105 * N,
                 0.062 * N)
    # a dark step down, then the face
    rf = Rb - bw - 0.012 * N
    step = (r < Rb - bw) & (r >= rf)
    sc.H = np.where(step, 0.03 * N, sc.H)
    sc.smooth = np.where(step, 0.03 * N, sc.smooth)
    sc.put(step, FRAME * 0.25, 1.0, 0.5)
    sc.brushed = np.where(step, 0, sc.brushed)
    face = r < rf
    sc.H = np.where(face, 0.026 * N, sc.H)
    sc.smooth = np.where(face, 0.026 * N, sc.smooth)
    sc.put(face, FRAME * (0.36 + 0.06 * above)[..., None] * np.array([0.94, 1.0, 1.10]), 1.0, 0.50)
    sc.brushed = np.where(face, 0.3, sc.brushed)
    sc.tdir = (np.where(face, -y / rr, sc.tdir[0]), np.where(face, x / rr, sc.tdir[1]))
    edge = 1 - smoothstep(0, 0.03 * N, rf - r)
    sc.ao = sc.ao * np.where(face, 1 - 0.55 * edge, 1.0)
    # the minute track, the hours' lume bars, the numerals, the inner ring and its cross
    ticks = np.zeros((N, N), bool)
    bars = np.zeros((N, N), bool)
    for i in range(60):
        a = i * math.pi / 30
        ux, uy = math.sin(a), -math.cos(a)
        along = x * ux + y * uy
        across = np.abs(-x * uy + y * ux)
        if i % 5 == 0:
            bars |= (along > rf * 0.86) & (along < rf * 0.965) & (across < rf * 0.018)
        else:
            ticks |= (along > rf * 0.90) & (along < rf * 0.965) & (across < rf * 0.006)
    raise_glyph(sc, face, B.sdf_of(ticks.astype(float)), height=0.002, bevel=0.002, colour=STEEL * 0.9,
                shadow=False, channel=False)
    bm = np.clip(ndimage.gaussian_filter(bars.astype(float), 0.6), 0, 1)
    sc.H = sc.H + 0.002 * N * bm
    sc.put(bm, LUME_BLUE * 0.6, 0.0, 0.5)
    sc.emit = sc.emit + (bm * 0.36)[..., None] * LUME_BLUE
    nums = [(str(i), C + 0.72 * rf * math.sin(i * math.pi / 6), C - 0.72 * rf * math.cos(i * math.pi / 6))
            for i in range(1, 13)]
    nm = text_mask(nums, 0.20 * rf)
    sc.put(nm * face, LUME * 0.55, 0.0, 0.5)
    sc.emit = sc.emit + (nm * face * 0.30)[..., None] * LUME
    inner = np.exp(-((r - 0.44 * rf) / (0.0035 * rf)) ** 2)
    cross = np.zeros((N, N))
    for i in range(12):
        a = i * math.pi / 6
        ux, uy = math.sin(a), -math.cos(a)
        along = x * ux + y * uy
        across = np.abs(-x * uy + y * ux)
        long_ = i % 3 == 0
        r0, r1 = (0.20, 0.52) if long_ else (0.40, 0.48)
        cross = np.maximum(cross, ((along > rf * r0) & (along < rf * r1) & (across < rf * 0.004)).astype(float))
    lines = np.clip(np.maximum(inner, cross), 0, 1) * face
    sc.put(lines, STEEL * 0.5, 1.0, 0.4)
    sc.emit = sc.emit + (lines * 0.05)[..., None] * LUME
    return sc


def widget_hand(length, width, tail, height, rf):
    XX, YY, N, C = cv()
    sc = Scene()
    g = B.hand_sd(C, C, 0.0, length * rf, width * rf, tail * rf)
    sc.cov = np.clip(0.5 - g, 0, 1)
    every = np.ones((N, N), bool)
    raise_glyph(sc, every, g, height=height, bevel=0.006, colour=STEEL * 0.75, shadow=False, channel=False)
    # the lume down its middle, from a quarter of its length to near its tip
    along = C - YY
    lume = (np.abs(XX - C) < width * rf * 0.18) & (along > length * rf * 0.28) & (along < length * rf * 0.86)
    lm = ndimage.gaussian_filter(lume.astype(float), 0.8) * (g < -1)
    sc.put(lm, LUME * 0.6, 0.0, 0.5)
    sc.emit = sc.emit * (1 - lm[..., None]) + (lm * 0.40)[..., None] * LUME
    return sc, g


def widget_clock():
    """the clock's parts: {file name: image}, and clock.json's boxes"""
    B.set_canvas(WIDGET_PX, ss=2, dp=UI_DP, radius=0.46)
    XX, YY, N, C = cv()
    rf = (W_BEZEL_R - W_BEZEL_W) * N - 0.012 * N
    parts, meta = {}, {"side": WIDGET_PX}
    parts["clock-dial.png"] = widget_dial().render(shadow=True, shadow_alpha=0.55)
    meta["dial"] = [0, 0, 1, 1]
    for name, (ln, w, tail, h) in W_HANDS.items():
        sc, g = widget_hand(ln, w, tail, h, rf)
        img, box = B.crop_box(sc.render(shadow=False))
        parts["clock-%s.png" % name] = img
        meta[name] = box
        sh = ndimage.gaussian_filter(sc.cov, 0.006 * N) * 0.55
        img, box = B.crop_box(B.downsample(np.dstack([np.zeros((N, N, 3)), sh])), margin=0)
        parts["clock-%s-shadow.png" % name] = img
        k = h * N * 0.9
        meta[name + "-shadow"] = box
        meta[name + "-shadow-offset"] = [round(-LIGHT[0] / LIGHT[2] * k / N, 5), round(-LIGHT[1] / LIGHT[2] * k / N, 5)]
    sc = Scene()
    g = np.hypot(XX - C, YY - C) - rf * 0.06
    sc.cov = np.clip(0.5 - g, 0, 1)
    raise_glyph(sc, np.ones((N, N), bool), g, height=0.02, bevel=0.012, colour=STEEL * 0.8, shadow=False,
                channel=False)
    img, box = B.crop_box(sc.render(shadow=True, shadow_alpha=0.6))
    parts["clock-cap.png"] = img
    meta["cap"] = box
    return parts, meta


def make_widgets(out):
    os.makedirs(out, exist_ok=True)
    parts, meta = widget_clock()
    for name, img in parts.items():
        img.save(os.path.join(out, name), optimize=True)
        print(name, flush=True)
    with open(os.path.join(out, "clock.json"), "w") as f:
        json.dump(meta, f, indent=1)
    B.set_canvas(256)


def main(argv):
    if len(argv) == 3 and argv[1] == "--ui":
        make_ui(argv[2])
        return
    if len(argv) == 3 and argv[1] == "--widgets":
        make_widgets(argv[2])
        return
    if len(argv) < 2:
        sys.exit("make-space-pack.py OUTDIR [--sheet SHEET.png] [--only a,b] | --ui DIR | --widgets DIR")
    out, only, sheet_path = argv[1], None, None
    i = 2
    while i < len(argv):
        if argv[i] == "--sheet" and i + 1 < len(argv):
            sheet_path = argv[i + 1]
            i += 2
        elif argv[i] == "--only" and i + 1 < len(argv):
            only = argv[i + 1].split(",")
            i += 2
        else:
            sys.exit("make-space-pack.py OUTDIR [--sheet SHEET.png] [--only a,b] | --ui DIR | --widgets DIR")
    make_pack(out, only, sheet_path)


if __name__ == "__main__":
    main(sys.argv)
