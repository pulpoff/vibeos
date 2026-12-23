#!/usr/bin/python3 -I
# make-business-pack.py OUTDIR [--sheet SHEET.png] [--only a,b,c]: the "VibeOS Business" icon pack for the VibeOS
# launcher: dark leather and polished rose gold, as the Business top shade draws its tiles (extension/skin.js,
# skinglsl.js on branch shade-3d-themes: the same sun, the same studio its metals reflect, the same bronze, leather
# and tone curve, here in numpy instead of GLSL).
#
# Each icon is drawn as heights and materials, then lit: a coin (a leather face in a polished rose-gold bezel), a
# plate (the same as a rounded square) or an object of its own (the camera, the folded map, the clock, the gallery's
# scene), with the app's glyph raised out of the leather in rose gold. The glyphs are Font Awesome Free's
# (fontawesome/ beside this script, CC BY 4.0: fontawesome/LICENSE.txt). The heights' normals are lit by the shade's
# sun (top left), its studio's reflections on the metals, a soft drop shadow and the occlusion of what stands above;
# everything is drawn at SS times the size and scaled down, so the polished edges stay clean. Byte-for-byte
# reproducible on the same numpy and Pillow.
#
# Apps the pack does not draw (Telegram, a browser of another maker, ...) keep their own icon: the launcher puts it on
# the pack's backplate (iconback: the leather face), cuts what lies outside the face away (iconmask) and lays the
# bezel over it (iconupon), so it sits in the same rose-gold coin as the pack's own.
#
# --sheet: also a contact sheet of the icons drawn, on the dark backdrop, for review.
# --ui DIR: instead, libvibeos's Business parts (libvibeos/business/*.png): the cards' leather and the sliders'
# walnut (tiles), a list row's coin, the switch's tracks and knobs, the sliders' knurled handle.
# --widgets DIR: instead, the launcher's Business widgets (vibeos-launcher/widgets/business/): the analog clock's dial,
# hands and cap, and clock.json, where each goes.
import json
import math
import os
import sys

import cairo
import gi
import numpy as np
gi.require_version("Rsvg", "2.0")
from gi.repository import Rsvg
from PIL import Image, ImageDraw, ImageFont
from scipy import ndimage

HERE = os.path.dirname(os.path.abspath(__file__))
FA = os.path.join(HERE, "fontawesome")
PX = 256                    # the pack's icons, as the other packs'
SS = 3                      # drawn at this many times the size
N = PX * SS
C = N / 2

# ---- the look's constants: the Business shade's (extension/skinbusiness.js BUSINESS_MATERIALS, branch
# shade-3d-themes), copied: metals as linear reflectance (F0), what is seen as a colour as sRGB 0..255 -------------
LIGHT = np.array([-0.45, -0.62, 0.64])             # BUSINESS.light: the sun, from the top left
LIGHT = LIGHT / np.linalg.norm(LIGHT)


def srgb(c):
    return np.power(np.asarray(c, dtype=np.float64), 2.2)


def srgb8(c):
    return srgb(np.asarray(c, dtype=np.float64) / 255)


BRONZE = np.array([0.95, 0.53, 0.28])              # roseGold.f0: every rim, ring and lip
ROSE_ROUGH = 0.15                                  # roseGold.rough
BRONZE_HI = np.array([0.97, 0.70, 0.50])           # bronze.on: a glyph, lit
BRONZE_ROUGH = 0.22                                # bronze.roughOn
LEATHER_DARK = srgb8([30, 22, 17])                 # leather.dark, .light (the shade's after review 2)
LEATHER_LIGHT = srgb8([58, 43, 33])
LEATHER_GRAIN_DP = 1.5                             # leather.grain: its pebbles across (the cards')
ICON_GRAIN_DP = 0.9                                # an icon's finer: it is seen small, as on the mock-ups
LEATHER_RELIEF_DP = 0.09                           # leather.relief
THREAD = srgb8([150, 128, 106])                    # thread.color
THREAD_PITCH_DP = 3.5                              # thread.pitch is 6 dp on the shade's larger tiles
STEEL = np.array([0.075, 0.071, 0.066])            # steel.f0: dark steel
STEEL_ROUGH = 0.44
WALNUT_DARK = srgb8([28, 15, 8])                   # walnut.dark, .light: the sliders' fill
WALNUT_LIGHT = srgb8([88, 54, 33])
WALNUT_PITCH_DP = 4.2                              # walnut.pitch, .wander
WALNUT_WANDER_DP = 14.0
SLIDER_KNURL_DP = 2.3                              # slider.knurl
# a glyph's rose gold: pinker than the bezel's bronze, and lit by a soft fill besides the studio (GLYPH_FILL, as its own
# light): the mock-ups' glyphs glow evenly, light rose gold on the leather (measured: 213,174,143 to 236,202,171)
GLYPH = np.array([0.96, 0.46, 0.27])   # the icons' glyphs: a deeper rose gold than the rims', as on the mock-ups
GLYPH_FILL = (0.0, 0.30)     # a fill's strength at the bottom right and the top left: the mock-ups' brushed metals
RIM_FILL = (0.02, 0.52)      # brighten towards the lamp, more than the studio alone gives (review 3: a flat crown at
                             # L 205-229)
RED = srgb([0.62, 0.06, 0.05])                 # the camera's lens ring, the clock's second hand
GLASS = srgb([0.03, 0.035, 0.04])

# ---- noise (deterministic: hashes of the lattice) ------------------------------------------------------------------


def hash2(ix, iy, seed=0.0):
    v = np.sin(ix * 127.1 + iy * 311.7 + seed * 74.7) * 43758.5453123
    return v - np.floor(v)


# PERIOD: when set (cells), every noise repeats after that many of its cells, for a texture that tiles
PERIOD = None


def wrap(i, k=1):
    return np.mod(i, PERIOD * k) if PERIOD else i


def vnoise(x, y, seed=0.0, k=1):
    ix, iy = np.floor(x), np.floor(y)
    fx, fy = x - ix, y - iy
    ux, uy = fx * fx * (3 - 2 * fx), fy * fy * (3 - 2 * fy)
    a, b = hash2(wrap(ix, k), wrap(iy, k), seed), hash2(wrap(ix + 1, k), wrap(iy, k), seed)
    c, d = hash2(wrap(ix, k), wrap(iy + 1, k), seed), hash2(wrap(ix + 1, k), wrap(iy + 1, k), seed)
    return (a + (b - a) * ux) * (1 - uy) + (c + (d - c) * ux) * uy


def fbm(x, y, octaves=4, seed=0.0):
    s, amp, tot = 0.0, 0.5, 0.0
    k = 1
    for o in range(octaves):
        s = s + amp * vnoise(x, y, seed + o * 13.0, k)
        tot += amp
        # each octave twice as fine; where the noise tiles, exactly twice, so it still does
        x, y = (x * 2, y * 2) if PERIOD else (x * 2.03 + 1.7, y * 2.03 - 0.9)
        k *= 2
        amp *= 0.5
    return s / tot


def worley(x, y, seed=0.0):
    """the distances to the nearest and the second nearest of points jittered one per cell"""
    ix, iy = np.floor(x), np.floor(y)
    f1 = np.full(x.shape, 9.0)
    f2 = np.full(x.shape, 9.0)
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            cx, cy = ix + dx, iy + dy
            hx, hy = wrap(cx), wrap(cy)
            px = cx + 0.15 + 0.7 * hash2(hx, hy, seed)
            py = cy + 0.15 + 0.7 * hash2(hx, hy, seed + 5.3)
            d = np.hypot(x - px, y - py)
            f2 = np.where(d < f1, f1, np.minimum(f2, d))
            f1 = np.minimum(f1, d)
    return f1, f2


def smoothstep(a, b, x):
    t = np.clip((x - a) / (b - a), 0.0, 1.0)
    return t * t * (3 - 2 * t)


# ---- the canvas ----------------------------------------------------------------------------------------------------
YY = XX = None
DP = 0.0


def set_canvas(px, ss=3, dp=None, radius=0.445):
    """what is drawn next: px square, drawn at ss times that; dp: canvas px per dp (an icon's 56 dp by default: the
    grain's and the stitches' scale); radius: a coin's, over the canvas"""
    global PX, SS, N, C, XX, YY, DP, R_COIN, BEZEL, PLATE, PLATE_R
    PX, SS = px, ss
    N = px * ss
    C = N / 2
    YY, XX = np.mgrid[0:N, 0:N].astype(np.float64) + 0.5
    DP = dp * ss if dp else N / 56.0
    R_COIN = radius * N               # a coin's radius (0.445: the vibeos pack's tile across, 0.891 of the canvas)
    BEZEL = 0.105 * R_COIN            # the polished rim's width
    PLATE = 0.425 * N                 # a plate's half side
    PLATE_R = 0.21 * N                # its corners


def leather_grain(seed=0.0):
    """skinglsl.js leatherGrain (): the creases between pebbles, 1.25 dp across, and a slow swell"""
    f1, f2 = worley(XX / (ICON_GRAIN_DP * DP), YY / (ICON_GRAIN_DP * DP), seed)
    crease = smoothstep(0.0, 0.35, f2 - f1)
    return crease - 0.15 * vnoise(XX / (9 * DP), YY / (9 * DP), seed + 3)


def leather_color(grain, seed=0.0, lift=1.0):
    mottle = fbm(XX / (18 * DP), YY / (18 * DP), 4, seed + 9)
    c = LEATHER_DARK + (LEATHER_LIGHT - LEATHER_DARK) * mottle[..., None]
    return c * (0.90 + 0.10 * grain)[..., None] * lift


def bead(t, w):
    """a rounded bead's height profile, 0..1, across a band of width w starting at t = 0"""
    u = np.clip(t / w, 0.0, 1.0)
    return np.sqrt(np.clip(1 - (2 * u - 1) ** 2, 0.0, 1.0)) * (t >= 0) * (t <= w)


def rise(t, w):
    """a quarter round from 0 at t = 0 to 1 at t = w"""
    u = np.clip(t / w, 0.0, 1.0)
    return np.sqrt(1 - (1 - u) ** 2)


def crown(t, w, outer=0.18, flat=0.78, drop=0.90, low=0.30):
    """a polished rim's profile, 0..1, across a band of width w from its outer edge (t = 0) in: a quarter-round outer
    bevel, a broad flat crown (convex by 3 %), a short steep drop to a low inner lip, and its foot (review 2: the mock's
    double bevel, its crown about 45 % wide, its dark line only 2-3 px)"""
    u = np.clip(t / w, 0.0, 1.0)
    h = np.sqrt(np.clip(1 - (1 - u / outer) ** 2, 0, 1))
    mid = 1 - 0.12 * ((u - outer) / (flat - outer) - 0.5) ** 2
    h = np.where(u >= outer, mid, h)
    h = np.where(u >= flat, 0.97 - (0.97 - low) * smoothstep(flat, drop, u), h)
    h = np.where(u >= drop, low * np.sqrt(np.clip(1 - ((u - drop) / (1 - drop)) ** 2, 0, 1)), h)
    return h * (t >= 0) * (t <= w)


def sd_round_box(x, y, hw, hh, r):
    qx, qy = np.abs(x) - hw + r, np.abs(y) - hh + r
    return np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) + np.minimum(np.maximum(qx, qy), 0) - r


# ---- the glyphs: Font Awesome's SVGs as signed distances -----------------------------------------------------------


def glyph_mask(name, box, cx=C, cy=C, extra=None):
    """the glyph rendered as coverage (0..1) into a box px wide, centred on (cx, cy)"""
    # (a name with a folder: a glyph of VibeOS's own beside this script, glyphs/)
    with open(os.path.join(HERE, name + ".svg") if "/" in name else os.path.join(FA, name + ".svg")) as f:
        svg = f.read().replace('fill="currentColor"', 'fill="#fff"')
    h = Rsvg.Handle.new_from_data(svg.encode())
    s = cairo.ImageSurface(cairo.FORMAT_A8, N, N)
    cr = cairo.Context(s)
    r = Rsvg.Rectangle()
    r.x, r.y, r.width, r.height = cx - box / 2, cy - box / 2, box, box
    h.render_document(cr, r)
    s.flush()
    a = np.frombuffer(bytes(s.get_data()), np.uint8).reshape(N, s.get_stride())[:, :N]
    return a.astype(np.float64) / 255


def sdf_of(mask):
    """signed distance in px from a coverage mask (negative inside), its outline at coverage 0.5"""
    inside = mask >= 0.5
    if not inside.any():
        return np.full(mask.shape, 1e3)
    d_out = ndimage.distance_transform_edt(~inside)
    d_in = ndimage.distance_transform_edt(inside)
    return np.where(inside, -d_in + 0.5, d_out - 0.5) + (0.5 - mask) * 0.8


# ---- lighting: skinglsl.js COMMON's lightSurf (), studio () and toDisplay () ---------------------------------------


# The studio's room and what review 2 asked of the shade (theme-critic review-2.md item 1), which the shade takes up
# too: a floor 30 % lit, not 6 %, a warm bounce off the desk, ambient 0.20 (no black moats or halos)
STUDIO_FLOOR = 0.70
STUDIO_BOUNCE = np.array([0.16, 0.12, 0.09])
AMBIENT = 0.20


def _unit(v):
    v = np.asarray(v, dtype=np.float64)
    return v / np.linalg.norm(v)


def softbox(rx, ry, rz, d, u, hs, soft):
    """skinglsl.js softbox (): 1 where r sees the rectangle in direction d (in its plane at distance 1, u along its
    width, hs its half size), its edges soft by soft"""
    d, u = np.asarray(d, dtype=np.float64), np.asarray(u, dtype=np.float64)
    c = rx * d[0] + ry * d[1] + rz * d[2]
    v = np.cross(d, u)
    cs = np.maximum(c, 0.05)
    qx = np.abs((rx * u[0] + ry * u[1] + rz * u[2]) / cs)
    qy = np.abs((rx * v[0] + ry * v[1] + rz * v[2]) / cs)
    return (c > 0.05) * (1 - smoothstep(hs[0] - soft, hs[0] + soft, qx)) * (1 - smoothstep(hs[1] - soft, hs[1] + soft,
                                                                                             qy))


def studio(rx, ry, rz, rough):
    """skinglsl.js studio (): a dark room, lighter overhead; the key softbox where the sun is, a long strip light high
    across, a broad soft fill above the viewer, a narrow kicker on the right; rough blurs it. RGB"""
    s = 0.02 + 0.55 * rough
    up = -ry
    c = 0.10 + (0.52 - 0.10) * smoothstep(0.05, 0.9, up)
    c = c * (1 - STUDIO_FLOOR * smoothstep(-0.05, 0.5, ry))
    L = LIGHT
    Lu = _unit([L[2], 0.0, -L[0]])
    c = c + 3.4 * softbox(rx, ry, rz, L, Lu, (0.42, 0.30), s) * (1 + (0.30 - 1) * rough)
    c = c + 2.4 * softbox(rx, ry, rz, (0.0, -0.934, 0.358), (1.0, 0.0, 0.0), (1.4, 0.06), s) * (1 - 0.6 * rough)
    c = c + 0.42 * softbox(rx, ry, rz, (-0.12, -0.26, 0.958), (0.992, 0.0, 0.124), (0.6, 0.4), 0.25 + s)
    # a soft wall of light to the left, under the key: what the rims' left sides catch
    c = c + 0.85 * softbox(rx, ry, rz, _unit([-0.92, -0.10, 0.38]), (0.0, 1.0, 0.0), (0.5, 0.7), 0.3 + s)
    rgb = np.repeat(c[..., None], 3, axis=-1)
    rgb = rgb + np.array([1.25, 1.18, 1.10]) * (softbox(rx, ry, rz, (0.894, -0.179, 0.410), (-0.417, 0.0, 0.909),
                                                        (0.09, 0.55), s) * (1 - 0.5 * rough))[..., None]
    rgb = rgb + STUDIO_BOUNCE * smoothstep(0.1, 0.8, ry)[..., None]
    return rgb


WRAP_NORMALS = False         # a texture that tiles: its slopes taken across its edges too


def light(H, base, metal, rough, ao, coat, emit, brushed=None, tdir=None, shadow=None):
    """skinglsl.js lightSurf (): GGX, anisotropic where brushed (along tdir, a unit 2-vector field), and the studio"""
    if WRAP_NORMALS:
        gx = (np.roll(H, -1, 1) - np.roll(H, 1, 1)) / 2
        gy = (np.roll(H, -1, 0) - np.roll(H, 1, 0)) / 2
    else:
        gy, gx = np.gradient(H)
    nx, ny, nz = -gx, -gy, np.ones_like(H)
    ln = np.sqrt(nx * nx + ny * ny + nz * nz)
    nx, ny, nz = nx / ln, ny / ln, nz / ln
    V = np.array([0.0, 0.0, 1.0])
    Hv = (LIGHT + V) / np.linalg.norm(LIGHT + V)
    ndl = np.maximum(nx * LIGHT[0] + ny * LIGHT[1] + nz * LIGHT[2], 0)
    ndv = np.maximum(nz, 0.05)
    ndh = np.maximum(nx * Hv[0] + ny * Hv[1] + nz * Hv[2], 0)
    vdh = max(float(Hv[2]), 0.0)
    m = metal[..., None]
    F0 = 0.04 * (1 - m) + base * m
    F = F0 + (1 - F0) * (1 - vdh) ** 5
    a = np.maximum(rough * rough, 0.004)
    a2 = a * a
    d = ndh * ndh * (a2 - 1) + 1
    D = a2 / (math.pi * d * d)
    if brushed is not None and np.any(brushed > 0):
        tx, ty = tdir
        # T: tdir made tangent to the surface, B across it
        dt = nx * tx + ny * ty
        Tx, Ty, Tz = tx - nx * dt + 1e-4, ty - ny * dt, -nz * dt
        tl = np.sqrt(Tx * Tx + Ty * Ty + Tz * Tz)
        Tx, Ty, Tz = Tx / tl, Ty / tl, Tz / tl
        Bx, By, Bz = ny * Tz - nz * Ty, nz * Tx - nx * Tz, nx * Ty - ny * Tx
        at = np.maximum(a * (1 - 0.8 * brushed), 0.003)
        ab = np.minimum(a * (1 + 4.0 * brushed), 1.0)
        ht = (Hv[0] * Tx + Hv[1] * Ty + Hv[2] * Tz) / at
        hb = (Hv[0] * Bx + Hv[1] * By + Hv[2] * Bz) / ab
        k2 = ht * ht + hb * hb + ndh * ndh
        Da = np.minimum(1.0 / (math.pi * at * ab * k2 * k2), 8.0)
        D = np.where(brushed > 0, Da, D)
    k = (rough + 1) ** 2 / 8
    G = (ndl / (ndl * (1 - k) + k)) * (ndv / (ndv * (1 - k) + k))
    spec = (D * G / (4 * ndv + 1e-3))[..., None] * F
    diff = base * (1 - m) * (ndl / math.pi)[..., None]
    sun = 3.0
    rx, ry, rz = 2 * nz * nx, 2 * nz * ny, 2 * nz * nz - 1
    Fe = F0 + (np.maximum((1 - rough)[..., None], F0) - F0) * ((1 - ndv) ** 5)[..., None]
    refl = studio(rx, ry, rz, rough) * Fe
    amb = base * (1 - m) * (AMBIENT + 0.10 * np.clip(0.5 - 0.5 * ny, 0, 1))[..., None]
    A = ao[..., None]
    S = A if shadow is None else A * shadow[..., None]
    # a crease darkens all of its light; a cast shadow only the sun's
    c = (diff + spec) * sun * S + (refl + amb) * (0.3 + 0.7 * A)
    if coat is not None:
        fc = (0.04 + 0.96 * (1 - ndv) ** 5)
        a2c = 0.0016
        dc = ndh * ndh * (a2c - 1) + 1
        Dc = a2c / (math.pi * dc * dc)
        cc = coat[..., None]
        c = c * (1 - fc[..., None] * cc) + cc * (fc[..., None] * studio(rx, ry, rz, np.full_like(H, 0.05)) * 0.8
                                                 + (Dc * 0.04 * sun * ndl)[..., None] * S)
    c = c + emit
    return c


def to_display(c):
    c = np.maximum(c, 0)
    c = (c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14)
    return np.power(np.clip(c, 0, 1), 1 / 2.2)


# ---- a scene: heights and materials, built up shape by shape -------------------------------------------------------


class Scene:
    def __init__(self):
        self.H = np.zeros((N, N))
        self.base = np.zeros((N, N, 3))
        self.metal = np.zeros((N, N))
        self.rough = np.ones((N, N))
        self.ao = np.ones((N, N))
        self.coat = np.zeros((N, N))
        self.emit = np.zeros((N, N, 3))
        self.cov = np.zeros((N, N))        # what is drawn, 0..1 (its outline antialiased)
        self.shadow = np.ones((N, N))      # the sun's light reaching it (what casts a shadow on it), 0..1
        self.brushed = np.zeros((N, N))    # how anisotropic, 0..1, and along what (a unit 2-vector field)
        self.tdir = (np.ones((N, N)), np.zeros((N, N)))
        self.smooth = np.zeros((N, N))     # the heights without the leather's grain, for what is raised out of it

    def put(self, where, base, metal, rough, coat=0.0):
        """the material where `where` (bool or 0..1) holds"""
        w = np.asarray(where, dtype=np.float64)
        wb = w[..., None]
        self.base = self.base * (1 - wb) + np.broadcast_to(base, self.base.shape) * wb
        self.metal = self.metal * (1 - w) + metal * w
        self.rough = self.rough * (1 - w) + rough * w
        self.coat = self.coat * (1 - w) + coat * w

    def render(self, shadow=True, shadow_alpha=0.6):
        c = to_display(light(self.H, self.base, self.metal, self.rough, self.ao, self.coat, self.emit, self.brushed,
                             self.tdir, self.shadow))
        a = np.clip(self.cov, 0, 1)
        rgb = c * a[..., None]
        if shadow:
            # the drop shadow: down and right of the sun, soft, under what is drawn
            off = (-LIGHT[0] / LIGHT[2] * 0.020 * N, -LIGHT[1] / LIGHT[2] * 0.020 * N)
            sh = ndimage.shift(a, (off[1], off[0]), order=1)
            sh = ndimage.gaussian_filter(sh, 0.018 * N) * shadow_alpha
            contact = ndimage.gaussian_filter(ndimage.shift(a, (0.004 * N, 0.002 * N), order=1), 0.004 * N) * 0.45
            sh = np.clip(np.maximum(sh, contact), 0, 1)
            out_a = a + sh * (1 - a)
        else:
            out_a = a
        rgba = np.dstack([rgb, out_a])                  # premultiplied
        return downsample(rgba)


def downsample(rgba):
    """premultiplied N x N to PX x PX, by area (SS x SS boxes), then straight alpha"""
    r = rgba.reshape(PX, SS, PX, SS, 4).mean(axis=(1, 3))
    a = r[..., 3:4]
    rgb = np.where(a > 1e-6, r[..., :3] / np.maximum(a, 1e-6), 0)
    out = np.dstack([rgb, a])
    return Image.fromarray(np.round(np.clip(out, 0, 1) * 255).astype(np.uint8), "RGBA")


# ---- the parts ----------------------------------------------------------------------------------------------------

set_canvas(PX)


def bezel_and_face(sc, d, bezel=BEZEL, seed=0.0, face_lift=1.0, dome=0.018, groove=True, stitches=False,
                   rim_rough=ROSE_ROUGH, face=None):
    """a shape of signed distance d (px, negative inside): the polished rose-gold bezel round it, the leather face
    inside, a little domed; returns the face's mask and its inward distance from the bezel"""
    t = -d
    sc.cov = np.maximum(sc.cov, np.clip(0.5 + t, 0, 1))
    hb = 0.40 * bezel          # the crown's height over the outer edge
    rim = (t > -1) & (t < bezel)
    # the bezel: a double bevel round a flat crown, on a small chamfer outside
    h_rim = hb * crown(t, bezel) + 0.012 * R_COIN * rise(t, 0.012 * R_COIN)
    tin = t - bezel
    inside = tin >= 0
    grain = leather_grain(seed)
    reach = max(float(tin.max()), 1.0)
    h_face = 0.020 * R_COIN + dome * R_COIN * np.clip(tin / reach, 0, 1) ** 0.6
    if groove:
        h_face = h_face - 0.010 * R_COIN * np.exp(-((tin - 0.020 * R_COIN) / (0.010 * R_COIN)) ** 2)
    th = 0
    if stitches:
        s = 0.07 * R_COIN
        th = stitch_line(tin, s, d)
        h_face = h_face + 0.012 * R_COIN * th
    sc.smooth = np.where(inside, h_face, h_rim)
    sc.H = sc.smooth + np.where(inside, 0.0016 * R_COIN * grain, 0)
    sc.put(rim | ~inside, BRONZE, 1.0, rim_rough)
    # (from above: the crown brightest along the top, the sides darker and deeper in colour, as the mock-ups')
    above = np.clip(0.5 - 1.2 * (YY - C) / N, 0, 1)
    sc.emit = sc.emit + ((rim | ~inside) * (RIM_FILL[0] + (RIM_FILL[1] - RIM_FILL[0]) * above ** 1.5))[..., None] \
        * GLYPH
    lc = leather_color(grain, seed, face_lift) if face is None else face
    sc.put(inside, lc, 0.0, 0.55)
    if stitches:
        sc.put(inside & (th > 0.05), THREAD * 0.40 * (0.8 + 0.2 * th)[..., None], 0.0, 0.7)
    # the bezel's shadow on the face, the seam at its foot
    sc.ao = sc.ao * np.where(inside, 0.45 + 0.55 * smoothstep(0.0, 0.07 * R_COIN, tin), 0.65 + 0.35 * smoothstep(
        0, 0.02 * R_COIN, t))
    return inside, tin


def stitch_line(tin, s, d):
    """dashes of thread along the line at inward distance s: their height, 0..1"""
    ang = np.arctan2(YY - C, XX - C)
    around = 2 * math.pi * (R_COIN - BEZEL - s)
    u = (ang / (2 * math.pi) + 0.5) * max(round(around / (THREAD_PITCH_DP * DP)), 8)
    u = u - np.floor(u)
    dash = smoothstep(0.0, 0.1, u) * (1 - smoothstep(0.55, 0.65, u))
    return bead(tin - s + 0.012 * R_COIN, 0.024 * R_COIN) * dash


def sheen(fill):
    """the soft fill light across the icon: stronger at the top left, as on the mock-ups' metals"""
    diag = np.clip(0.5 - ((XX - C) + (YY - C)) / (1.0 * N), 0, 1)
    return fill[0] + (fill[1] - fill[0]) * diag


def raise_glyph(sc, inside, g, height=0.07, bevel=0.035, colour=None, rough=0.14, engrave=False, shadow=True,
                fill=GLYPH_FILL, brushed=0.55):
    """the glyph of signed distance g raised out of the face (or pressed into it), in rose gold"""
    gh = rise(-g, bevel * R_COIN) * (g < 0.5)
    cov = np.clip(0.5 - g, 0, 1) * inside
    if engrave:
        sc.H = sc.H - height * R_COIN * gh * inside
        sc.ao = sc.ao * (1 - 0.35 * cov)
    else:
        # out of the leather without its grain: the smooth face under it, the glyph's own height on that
        # pillowed: its strokes a little rounded across, so the studio runs over them
        pillow = 0.008 * R_COIN * np.sqrt(np.clip(-g / (0.08 * R_COIN), 0, 1))
        raised = sc.smooth + height * R_COIN * gh + pillow * (g < 0)
        sc.H = np.where(inside, sc.H * (1 - cov) + raised * cov, sc.H)
        sc.smooth = np.where(inside, sc.smooth * (1 - cov) + raised * cov, sc.smooth)
    base = colour if colour is not None else GLYPH
    # brushed: lighter towards the top left, darker to the bottom right, as the mock-ups' glyphs
    diag = sheen((0.0, 1.0))
    sc.put(cov, np.asarray(base) * (0.66 + 0.50 * diag)[..., None], 1.0, rough)
    # brushed along the diagonal, as the mock-ups' glyphs
    if brushed:
        sc.brushed = sc.brushed * (1 - cov) + brushed * cov
        tx, ty = sc.tdir
        sc.tdir = (tx * (1 - cov) + 0.7071 * cov, ty * (1 - cov) - 0.7071 * cov)
    # and a brushed metal's sheen: a soft band of light down the glyph, left of its middle (a brushing across it
    # spreads the lamp's highlight into a band)
    ys, xs = np.nonzero(cov > 0.5)
    if len(xs):
        x0, x1 = xs.min(), xs.max()
        u = ((XX - x0) + 0.25 * (YY - ys.min())) / max(x1 - x0, 1)
        band = np.exp(-((u - 0.40) / 0.22) ** 2)
    else:
        band = 0
    sc.emit = sc.emit * (1 - cov[..., None]) + (cov * (sheen(fill) ** 2 + 0.22 * band))[..., None] \
        * np.array([0.9, 0.62, 0.45])
    if shadow and not engrave:
        # its shadow on the leather: the glyph moved away from the sun, softened
        k = height * R_COIN * 1.2
        sh = ndimage.shift(np.clip(0.5 - g, 0, 1), (-LIGHT[1] / LIGHT[2] * k, -LIGHT[0] / LIGHT[2] * k), order=1)
        sh = ndimage.gaussian_filter(sh, 0.012 * R_COIN)
        sc.shadow = sc.shadow * (1 - 0.75 * sh * (1 - cov) * inside)


def coin(glyph, box=0.58, seed=0.0, dy=0.0, **kw):
    sc = Scene()
    d = np.hypot(XX - C, YY - C) - R_COIN
    inside, tin = bezel_and_face(sc, d, seed=seed, stitches=True)
    g = sdf_of(glyph_mask(glyph, box * 2 * R_COIN, C, C + dy * N))
    raise_glyph(sc, inside, g, **kw)
    return sc


def plate(glyph, box=0.58, seed=0.0, dy=0.0, **kw):
    sc = Scene()
    d = sd_round_box(XX - C, YY - C, PLATE, PLATE, PLATE_R)
    inside, tin = bezel_and_face(sc, d, bezel=0.078 * R_COIN, seed=seed, stitches=True)
    g = sdf_of(glyph_mask(glyph, box * 2 * PLATE, C, C + dy * N))
    raise_glyph(sc, inside, g, **kw)
    return sc


# ---- the objects of their own --------------------------------------------------------------------------------------


def camera():
    """a camera, as the mock-ups': a squircle of brushed rose gold, a band of leather across its middle (40 % of its
    height), a lens in a rose-gold bezel 55 % of its width (a dark ring, a thin deep-red one, the glass with its
    rings of reflection), a viewfinder window at the top left and a sensor dot at the top right"""
    sc = Scene()
    bx, by = C, C
    hw, hh = 0.425 * N, 0.395 * N
    d = sd_round_box(XX - bx, YY - by, hw, hh, 0.17 * N)
    t = -d
    sc.cov = np.clip(0.5 + t, 0, 1)
    bez = 0.06 * R_COIN
    # the body: a slab with a crowned edge, brushed across
    sc.H = 0.06 * R_COIN * crown(t, bez) + np.where(t >= bez * 0.9, 0.04 * R_COIN, 0)
    sc.smooth = sc.H.copy()
    sc.put(np.ones((N, N)), GLYPH * (0.62 + 0.45 * sheen((0.0, 1.0)))[..., None], 1.0, 0.22)
    sc.brushed = np.full((N, N), 0.5)
    sc.tdir = (np.ones((N, N)), np.zeros((N, N)))
    sc.emit = (sheen((0.0, 0.30)) ** 2 * sc.cov)[..., None] * np.array([0.9, 0.62, 0.45])
    # the leather band: sunk into the body, stitched along its edges
    band_h = 0.40 * 2 * hh / 2
    bd = np.maximum(np.abs(YY - (by + 0.03 * N)) - band_h, np.abs(XX - bx) - (hw - 0.02 * N))
    band = (bd < 0) & (t > bez)
    grain = leather_grain(4.0)
    sc.H = np.where(band, 0.025 * R_COIN + 0.0016 * R_COIN * grain, sc.H)
    sc.put(band, leather_color(grain, 4.0), 0.0, 0.55)
    edge = np.exp(-(bd / (0.006 * N)) ** 2) * (t > bez)
    sc.ao = sc.ao * (1 - 0.55 * edge * (bd > -0.004 * N))
    sc.emit = sc.emit * (1 - band[..., None])
    sc.brushed = np.where(band, 0, sc.brushed)
    # the viewfinder: a dark rounded window in a rose-gold frame, top left
    vd = sd_round_box(XX - (bx - 0.245 * N), YY - (by - 0.285 * N), 0.07 * N, 0.04 * N, 0.025 * N)
    vf = vd < 0
    sc.H = np.where(vf, sc.H - 0.012 * R_COIN * rise(-vd, 0.012 * N), sc.H)
    sc.put(np.clip(0.5 - vd + 0.012 * N, 0, 1) * (vd < 0), GLASS * 3, 0.0, 0.08, coat=1.0)
    # the sensor: a small dark dot, top right
    sd = np.hypot(XX - (bx + 0.29 * N), YY - (by - 0.285 * N)) - 0.035 * N
    sc.H = np.where(sd < 0, sc.H - 0.01 * R_COIN, sc.H)
    sc.put(np.clip(0.5 - sd, 0, 1), GLASS * 2, 0.0, 0.1, coat=1.0)
    # the lens: a rose-gold bezel 55 % of the body's width, a dark ring, a thin deep red, the glass
    ly = by + 0.03 * N
    r = np.hypot(XX - bx, YY - ly)
    R1 = 0.55 * hw
    lens = r < R1
    tl = R1 - r
    w_gold, w_dark, w_red = 0.30 * R1, 0.14 * R1, 0.06 * R1
    gold = lens & (tl < w_gold)
    dark = lens & (tl >= w_gold) & (tl < w_gold + w_dark)
    red = lens & (tl >= w_gold + w_dark) & (tl < w_gold + w_dark + w_red)
    glass = lens & (tl >= w_gold + w_dark + w_red)
    rg = R1 - (w_gold + w_dark + w_red)
    h = 0.05 * R_COIN + 0.07 * R_COIN * crown(tl, w_gold)
    h = np.where(dark | red, 0.07 * R_COIN, h)
    h = np.where(glass, 0.06 * R_COIN + 0.05 * R_COIN * np.sqrt(np.clip(1 - (r / rg) ** 2, 0, 1)), h)
    sc.H = np.where(lens, h, sc.H)
    sc.put(gold, GLYPH, 1.0, 0.14)
    sc.brushed = np.where(lens, 0, sc.brushed)
    sc.put(dark, srgb([0.05, 0.04, 0.035]), 0.0, 0.45)
    sc.put(red, srgb([0.50, 0.06, 0.06]), 0.3, 0.30)
    sc.put(glass, GLASS, 0.0, 0.04, coat=1.0)
    # the glass's rings of reflection: two faint circles, and the pupil's dark centre
    rings = sum(np.exp(-((r - k * rg) / (0.025 * rg)) ** 2) for k in (0.42, 0.72))
    sc.emit = np.where(lens[..., None], 0, sc.emit) + (glass * (0.10 * rings))[..., None] * np.array([0.6, 0.5, 0.45])
    lens_sh = ndimage.gaussian_filter(ndimage.shift(lens.astype(float), (0.02 * N, 0.015 * N), order=1), 0.012 * N)
    sc.ao = sc.ao * np.where(lens, 1.0, 1 - 0.5 * lens_sh)
    sc.ao = sc.ao * np.where(dark, 0.7, 1.0)
    return sc


def gallery():
    """the gallery, as the mock-ups': a plate whose leather is a scene, mountains of charcoal and walnut leather in
    rose-gold beads and a rose-gold sun, filling the plate"""
    sc = Scene()
    d = sd_round_box(XX - C, YY - C, PLATE, PLATE, PLATE_R)
    inside, tin = bezel_and_face(sc, d, bezel=0.078 * R_COIN, seed=5.0)
    W = 2 * PLATE
    bead_w = 0.03 * W

    def mountain(apex, left, right):
        s_ = cairo.ImageSurface(cairo.FORMAT_A8, N, N)
        cr = cairo.Context(s_)
        bottom = C + PLATE + 0.05 * N
        cr.move_to(C + left * PLATE, bottom)
        cr.line_to(C + apex[0] * PLATE, C + apex[1] * PLATE)
        cr.line_to(C + right * PLATE, bottom)
        cr.close_path()
        cr.fill()
        s_.flush()
        a = np.frombuffer(bytes(s_.get_data()), np.uint8).reshape(N, s_.get_stride())[:, :N]
        return sdf_of(a.astype(np.float64) / 255)
    back = mountain((0.44, 0.10), -0.25, 1.70)            # walnut, right, behind
    front = mountain((-0.40, -0.14), -1.75, 0.78)        # charcoal, left, in front
    back = np.maximum(back, -front)                      # what of it the front one leaves
    grain = leather_grain(5.0)
    for g_, col, lift in ((back, srgb8([90, 58, 42]), 0.035), (front, srgb8([62, 61, 59]), 0.05)):
        m_ = (g_ < 0) & inside
        hm = sc.smooth + lift * R_COIN
        sc.H = np.where(m_, hm + 0.0016 * R_COIN * grain, sc.H)
        sc.smooth = np.where(m_, hm, sc.smooth)
        sc.put(m_, col * (0.9 + 0.1 * grain)[..., None], 0.0, 0.55)
        sc.emit = np.where(m_[..., None], 0, sc.emit)
        # its bead outline in rose gold, along the slopes inside the plate
        ring = np.abs(g_ + bead_w / 2) < bead_w / 2
        rb = ring & inside
        hb = hm + 0.025 * R_COIN * bead(g_ + bead_w, bead_w)
        sc.H = np.where(rb, np.maximum(sc.H, hb), sc.H)
        sc.smooth = np.where(rb, np.maximum(sc.smooth, hb), sc.smooth)
        sc.put(rb, GLYPH, 1.0, 0.14)
        sc.emit = np.where(rb[..., None], (sheen((0.0, 0.30)) ** 2)[..., None] * np.array([0.9, 0.62, 0.45]), sc.emit)
        sh = ndimage.gaussian_filter(ndimage.shift((g_ < 0).astype(float), (0.012 * N, 0.008 * N), order=1),
                                     0.008 * N)
        sc.ao = sc.ao * np.where(m_, 1.0, 1 - 0.45 * sh * inside)
    # the sun: a rose-gold disc 18 % of the plate wide, top right
    sun = np.hypot(XX - (C + 0.50 * PLATE), YY - (C - 0.52 * PLATE)) - 0.09 * W
    raise_glyph(sc, inside, sun, height=0.06, bevel=0.03)
    return sc


def folded_map():
    """a folded map: three panels in a zigzag, leather and rose gold, a route across, a pin standing on it"""
    sc = Scene()
    x0, x1 = C - 0.40 * N, C + 0.40 * N
    pw = (x1 - x0) / 3
    top, bot = C - 0.30 * N, C + 0.34 * N
    dip = 0.045 * N
    panel = np.clip(((XX - x0) // pw), 0, 2)
    u = (XX - x0 - panel * pw) / pw          # 0..1 across a panel
    # the folds: the panels' top and bottom edges zigzag (the middle panel lower), their heights slope
    zig = np.where(panel == 1, u, 1 - u)
    t_edge = top + dip * zig
    b_edge = bot + dip * zig
    inside = (XX > x0) & (XX < x1) & (YY > t_edge) & (YY < b_edge)
    dx = np.minimum(XX - x0, x1 - XX)
    dy = np.minimum(YY - t_edge, b_edge - YY)
    dist = np.minimum(dx, dy)
    sc.cov = np.clip(0.5 + dist, 0, 1) * ((XX > x0 - 1) & (XX < x1 + 1))
    slope = 0.12 * R_COIN * np.where(panel == 1, 1 - u, u)
    rim = dist < 0.025 * N
    sc.H = 0.03 * R_COIN + slope + 0.02 * R_COIN * bead(dist, 0.025 * N) * rim
    grain = leather_grain(7.0)
    lc = leather_color(grain, 7.0)
    tan = srgb([0.55, 0.36, 0.24]) * (0.85 + 0.15 * grain)[..., None]
    mid = panel == 1
    sc.H = sc.H + 0.004 * R_COIN * grain
    sc.put(inside & ~mid, lc, 0.0, 0.55)
    sc.put(inside & mid, tan, 0.0, 0.5)
    sc.put(rim & inside, BRONZE, 1.0, 0.16)
    # the creases' shade
    fold = np.minimum(np.abs(XX - (x0 + pw)), np.abs(XX - (x0 + 2 * pw)))
    sc.ao = sc.ao * (1 - 0.5 * np.exp(-(fold / (0.012 * N)) ** 2))
    # the route: a raised rose-gold line across the panels
    pts = [(x0 + 0.10 * N, bot - 0.10 * N), (x0 + 0.30 * N, C + 0.05 * N), (x0 + 0.45 * N, C + 0.12 * N),
           (x1 - 0.12 * N, C - 0.10 * N)]
    rd = np.full((N, N), 1e3)
    for (ax, ay), (bx2, by2) in zip(pts, pts[1:]):
        vx, vy = bx2 - ax, by2 - ay
        hh = np.clip(((XX - ax) * vx + (YY - ay) * vy) / (vx * vx + vy * vy), 0, 1)
        rd = np.minimum(rd, np.hypot(XX - ax - vx * hh, YY - ay - vy * hh))
    route = rd < 0.016 * N
    sc.H = sc.H + np.where(route, 0.012 * R_COIN * np.sqrt(np.clip(1 - (rd / (0.016 * N)) ** 2, 0, 1)), 0)
    sc.put(route & inside, GLYPH, 1.0, 0.2)
    # the pin, standing above the map's corner
    g = sdf_of(glyph_mask("location-dot", 0.36 * N, x1 - 0.14 * N, C - 0.18 * N))
    pin = g < 0.5
    sc.cov = np.maximum(sc.cov, np.clip(0.5 - g, 0, 1))
    hp = 0.16 * R_COIN + 0.05 * R_COIN * rise(-g, 0.035 * N)
    pin_sh = ndimage.gaussian_filter(ndimage.shift(pin.astype(float), (0.03 * N, 0.022 * N), order=1), 0.015 * N)
    sc.ao = sc.ao * np.where(pin, 1.0, 1 - 0.6 * pin_sh)
    sc.H = np.where(pin, np.maximum(sc.H, hp), sc.H)
    sc.put(np.clip(0.5 - g, 0, 1), BRONZE, 1.0, 0.18)
    return sc


COPPER_RED = srgb8([181, 96, 78])            # the clock's second hand (the mock-ups' copper red)


def numerals_mask(cx, cy, radius, size):
    """the hours 1-12, bold, centred on the circle of `radius` round (cx, cy): coverage 0..1"""
    s_ = cairo.ImageSurface(cairo.FORMAT_A8, N, N)
    cr = cairo.Context(s_)
    cr.select_font_face("Roboto", cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_BOLD)
    cr.set_font_size(size)
    for i in range(1, 13):
        a = i * math.pi / 6
        text = str(i)
        e = cr.text_extents(text)
        x = cx + radius * math.sin(a) - (e.x_bearing + e.width / 2)
        y = cy - radius * math.cos(a) - (e.y_bearing + e.height / 2)
        cr.move_to(x, y)
        cr.show_text(text)
    s_.flush()
    a = np.frombuffer(bytes(s_.get_data()), np.uint8).reshape(N, s_.get_stride())[:, :N]
    return a.astype(np.float64) / 255


def hand_sd(cx, cy, a, length, width, tail):
    """a clock hand's signed distance: from (cx, cy) turned a clockwise from 12, length long, tapering from width to
    35 % of it at its tip, and tail long behind the centre"""
    ux, uy = math.sin(a), -math.cos(a)
    along = (XX - cx) * ux + (YY - cy) * uy
    across = -(XX - cx) * uy + (YY - cy) * ux
    taper = width * (1 - 0.65 * np.clip(along / length, 0, 1))
    return np.maximum(np.abs(across) - taper / 2, np.maximum(along - length, -tail - along))


def clock_face(sc, inside, cx, cy, rf, hour=10, minute=9, second=36, numerals=True, hands=True, scale=1.0):
    """a clock's dial on the leather face of radius rf, as the mock-ups' clock: a minute track, the hours in bold
    numerals at 0.69 R, a darker leather disc at 0.55 R, tapered rose-gold hands (0.5 R, 0.78 R) and a copper-red
    second hand"""
    r = np.hypot(XX - cx, YY - cy)
    # the inner disc: a darker leather, a fine groove round it
    disc = r < 0.55 * rf
    sc.base = np.where((disc & inside)[..., None], sc.base * 0.78, sc.base)
    groove = np.exp(-((r - 0.55 * rf) / (0.008 * rf)) ** 2) * inside
    sc.H = sc.H - 0.006 * R_COIN * groove
    sc.ao = sc.ao * (1 - 0.45 * groove)
    # the minute track: 60 fine ticks, every fifth longer
    marks = np.zeros((N, N), bool)
    for i in range(60):
        a = i * math.pi / 30
        ux, uy = math.sin(a), -math.cos(a)
        along = (XX - cx) * ux + (YY - cy) * uy
        across = np.abs(-(XX - cx) * uy + (YY - cy) * ux)
        long_ = i % 5 == 0
        r0 = rf * (0.84 if long_ else 0.88)
        w = rf * (0.022 if long_ else 0.012)
        marks |= (along > r0) & (along < rf * 0.94) & (across < w / 2)
    g = sdf_of(marks.astype(float))
    raise_glyph(sc, inside, g, height=0.008 * scale, bevel=0.006 * scale, shadow=False, brushed=0)
    if numerals:
        g = sdf_of(numerals_mask(cx, cy, 0.69 * rf, 0.215 * rf))
        raise_glyph(sc, inside, g, height=0.016 * scale, bevel=0.008 * scale, colour=BRONZE_HI * 1.05, brushed=0)
    if not hands:
        return
    for a, ln, w, h in (((hour % 12 + minute / 60) * math.pi / 6, rf * 0.50, rf * 0.085, 0.045),
                        ((minute + second / 60) * math.pi / 30, rf * 0.78, rf * 0.065, 0.055)):
        raise_glyph(sc, inside, hand_sd(cx, cy, a, ln, w, rf * 0.10), height=h * scale, bevel=0.014 * scale,
                    brushed=0)
    hd = hand_sd(cx, cy, second * math.pi / 30, rf * 0.86, rf * 0.022, rf * 0.22)
    cov = np.clip(0.5 - hd, 0, 1) * inside
    sc.H = sc.H + 0.065 * scale * R_COIN * cov
    sc.put(cov, COPPER_RED, 0.8, 0.25)
    sc.emit = sc.emit * (1 - cov[..., None])
    sh = ndimage.gaussian_filter(ndimage.shift(cov, (0.010 * N * scale, 0.007 * N * scale), order=1), 0.005 * N)
    sc.ao = sc.ao * (1 - 0.5 * sh * (1 - cov))
    cap = r - rf * 0.06
    raise_glyph(sc, inside, cap, height=0.075 * scale, bevel=0.03 * scale, brushed=0)


def clock():
    sc = Scene()
    d = np.hypot(XX - C, YY - C) - R_COIN
    inside, tin = bezel_and_face(sc, d, bezel=0.107 * R_COIN, seed=2.0)
    clock_face(sc, inside, C, C, R_COIN - 0.107 * R_COIN)
    return sc


# ---- the table -----------------------------------------------------------------------------------------------------
# drawable: a function of no arguments giving its Scene. Font Awesome's names (fontawesome/*.svg)

ICONS = {
    "phone":      lambda: coin("phone", 0.55, seed=1),
    "messaging":  lambda: coin("comment-dots", 0.56, seed=2),
    "contacts":   lambda: coin("address-book", 0.52, seed=3),
    "browser":    lambda: coin("globe", 0.54, seed=4),
    "camera":     camera,
    "gallery":    gallery,
    "files":      lambda: plate("folder-open", 0.58, seed=6),
    "settings":   lambda: coin("gear", 0.56, seed=7),
    "store":      lambda: coin("bag-shopping", 0.55, seed=8, dy=-0.01),
    "clock":      clock,
    "calendar":   lambda: plate("calendar-days", 0.58, seed=9),
    "maps":       folded_map,
    "music":      lambda: coin("music", 0.55, seed=10),
    "podcasts":   lambda: coin("podcast", 0.58, seed=11),
    "notes":      lambda: plate("pen-to-square", 0.58, seed=12),
    "memo":       lambda: plate("note-sticky", 0.58, seed=13),
    "documents":  lambda: plate("file-lines", 0.58, seed=14),
    "terminal":   lambda: plate("terminal", 0.54, seed=15),
    "weather":    lambda: coin("cloud-sun", 0.60, seed=16),
    "compass":    lambda: coin("compass", 0.54, seed=17),
    "calculator": lambda: plate("calculator", 0.55, seed=18),
    "recorder":   lambda: coin("microphone", 0.53, seed=19),
    "video":      lambda: coin("film", 0.55, seed=20),
    "email":      lambda: coin("envelope", 0.58, seed=21),
    "dictate":    lambda: coin("microphone-lines", 0.55, seed=22),
    "car":        lambda: coin("car", 0.56, seed=23),
    "obd2":       lambda: coin("gauge-high", 0.54, seed=24),
    "info":       lambda: coin("microchip", 0.55, seed=25),
    "getit":      lambda: coin("magnet", 0.55, seed=26),
    "installer":  lambda: coin("box-open", 0.56, seed=27),
    "android":    lambda: coin("android", 0.56, seed=28),
    "download":   lambda: coin("download", 0.55, seed=29),
    # the apps with a mark of their own, kept: Vibe's head (glyphs/vibe.svg), Navi's turn sign, VibeGram's two
    # bubbles, Racer's flag, Yesman's thumb, MeinBlox's cubes
    "vibe":       lambda: coin("glyphs/vibe", 0.56, seed=30),
    "navi":       lambda: coin("diamond-turn-right", 0.58, seed=31),
    "vibegram":   lambda: coin("comments", 0.58, seed=32),
    "racer":      lambda: coin("flag-checkered", 0.54, seed=33),
    "yesman":     lambda: coin("thumbs-up", 0.54, seed=34),
    "meinblox":   lambda: coin("cubes", 0.56, seed=35),
}

# desktop id -> drawable: the vibeos pack's map (tools/iconpack-vibeos/make-vibeos-pack.py MAP), the same apps
sys.path.insert(0, os.path.join(HERE, "..", "iconpack-vibeos"))


# the apps the VibeOS pack does not draw and this one does, and others' ids for the same drawables
MAP_MORE = {
    "vibeos.Agent.desktop": "vibe",
    "vibeos.Navi.desktop": "navi",
    "vibeos.VibeGram.desktop": "vibegram",
    "vibeos.Racer.desktop": "racer",
    "vibeos.Video.desktop": "video",
    "vibeos.AndroidApps.desktop": "android",
    "vibeos.app.Waydroid.desktop": "android",
    "de.yesman.app.desktop": "yesman",
    "top.vibeos.games.MeinBlox.desktop": "meinblox",
}


def vibeos_map():
    """the VibeOS pack's desktop ids (vibeos-launcher/iconpacks/vibeos/gnome-map.json) and MAP_MORE"""
    path = os.path.join(HERE, "..", "..", "vibeos-launcher", "iconpacks", "vibeos", "gnome-map.json")
    with open(path) as f:
        m = json.load(f)
    m.update(MAP_MORE)
    return m


# ---- the backplate for the apps the pack does not draw -------------------------------------------------------------


def backplate():
    """iconback: the coin's leather face alone, as the plate an app's own icon is laid on"""
    sc = Scene()
    d = np.hypot(XX - C, YY - C) - (R_COIN - BEZEL)
    t = -d
    sc.cov = np.clip(0.5 + t, 0, 1)
    grain = leather_grain(31.0)
    sc.H = 0.0045 * R_COIN * grain
    sc.put(t > -1, leather_color(grain, 31.0), 0.0, 0.55)
    return sc.render(shadow=False)


def upon():
    """iconupon: the bezel and the coin's drop shadow, and the bezel's shade on the icon inside it"""
    sc = Scene()
    d = np.hypot(XX - C, YY - C) - R_COIN
    t = -d
    inside_face = t >= BEZEL
    hb = 0.060 * R_COIN
    sc.H = hb * bead(t, BEZEL) + 0.012 * R_COIN * rise(t, 0.012 * R_COIN)
    sc.put(t > -1, BRONZE, 1.0, 0.13)
    sc.cov = np.clip(0.5 + t, 0, 1) * np.clip(0.5 + (BEZEL - t), 0, 1)
    sc.ao = 0.65 + 0.35 * smoothstep(0, 0.02 * R_COIN, t)
    img = sc.render(shadow=False)
    # the drop shadow of the whole coin, under the bezel
    a = np.clip(0.5 + t, 0, 1)
    off = (-LIGHT[0] / LIGHT[2] * 0.020 * N, -LIGHT[1] / LIGHT[2] * 0.020 * N)
    sh = ndimage.gaussian_filter(ndimage.shift(a, (off[1], off[0]), order=1), 0.018 * N) * 0.6
    sh = sh * (1 - a)
    # the bezel's shade on what lies inside it: dark at its foot, gone by 7 % of the radius
    tin = t - BEZEL
    vign = np.where(inside_face, 0.55 * (1 - smoothstep(0, 0.07 * R_COIN, tin)), 0)
    shade = np.clip(sh + vign, 0, 1)
    sh_img = np.zeros((N, N, 4))
    sh_img[..., 3] = shade
    under = downsample(sh_img)
    under.alpha_composite(img)
    return under


def mask():
    """iconmask: opaque outside the face, where an app's own icon is cut away"""
    t = (R_COIN - BEZEL) - np.hypot(XX - C, YY - C)
    a = 1 - np.clip(0.5 + t, 0, 1)
    rgba = np.zeros((N, N, 4))
    rgba[..., 3] = a
    return downsample(rgba)



# ---- the apps' Business look (libvibeos/business/): textures the widgets draw ------------------------------------
# At UI_DP texture px per dp: drawn smaller on a phone (3, 2.75 or 2.5 screen px per dp), never larger.
UI_DP = 4


def periodic(fn, cells, *args):
    """fn over the canvas at `cells` of its cells across, repeating exactly at the canvas's edges"""
    global PERIOD
    PERIOD = cells
    try:
        return fn(XX * cells / N, YY * cells / N, *args)
    finally:
        PERIOD = None


def leather_tile(px=384, seed=41.0):
    """a square of the cards' leather that tiles: the grain and the mottle of leather_grain () and leather_color (),
    lit from above, opaque"""
    global WRAP_NORMALS
    set_canvas(px, ss=2, dp=UI_DP)
    f1, f2 = periodic(worley, round(N / (LEATHER_GRAIN_DP * DP)), seed)
    crease = smoothstep(0.0, 0.35, f2 - f1)
    swell = periodic(vnoise, round(N / (9 * DP)), seed + 3)
    grain = crease - 0.15 * swell
    mottle = periodic(lambda x, y: fbm(x, y, 4, seed + 9), round(N / (18 * DP)))
    sc = Scene()
    # a card is large and seen whole: its mottle gentler than an icon's, so the tile's repeat does not show
    # and darker and smoother than the shade's tiles, as the mock-ups' cards
    c = LEATHER_DARK + (LEATHER_LIGHT - LEATHER_DARK) * (0.42 + 0.30 * mottle)[..., None]
    # (review 3: the cards' leather 0.72 of what it was, as seen: half its albedo)
    sc.put(np.ones((N, N)), 0.50 * c * (0.96 + 0.04 * grain)[..., None], 0.0, 0.62)
    sc.H = 0.6 * LEATHER_RELIEF_DP * DP * grain
    sc.cov[:] = 1
    WRAP_NORMALS = True
    try:
        img = sc.render(shadow=False).convert("RGB")
    finally:
        WRAP_NORMALS = False
    # this dark, the studio's grey reflection off the leather outweighs its colour: graded back to the mock-ups' warm
    # brown (#2B221F to #332A25), as seen
    a = np.asarray(img, dtype=np.float64) * np.array([0.87, 0.80, 0.76])
    return Image.fromarray(np.round(np.clip(a, 0, 255)).astype(np.uint8), "RGB")


def row_coin(dp=40, margin=4):
    """a list row's coin (dp across, margin dp round it for its shadow): polished rose gold, brushed round its
    centre, its rim a bead; the row draws its glyph into it"""
    set_canvas((dp + 2 * margin) * UI_DP, ss=3, dp=UI_DP, radius=dp / (2 * (dp + 2 * margin)))
    sc = Scene()
    r = np.hypot(XX - C, YY - C)
    t = R_COIN - r
    sc.cov = np.clip(0.5 + t, 0, 1)
    rim = 0.13 * R_COIN
    face = t >= rim
    q = np.arctan2(YY - C, XX - C)
    lines = vnoise(r / (0.08 * DP), q * 2.0, 5.0) * 0.6 + 0.4 * vnoise(r / (0.03 * DP), np.full_like(r, 3.0), 6.0)
    sc.H = np.where(face, 0.05 * R_COIN - 0.03 * R_COIN * np.clip((R_COIN - rim - t) / (R_COIN - rim), 0, 1) * 0
                    + 0.025 * R_COIN * (1 - (r / (R_COIN - rim)) ** 2), 0.5 * rim * bead(t, rim))
    sc.H = sc.H + np.where(face, 0.002 * R_COIN * lines, 0)
    sc.put(np.ones((N, N)), BRONZE, 1.0, 0.12)
    sc.put(face, BRONZE * 0.78 * (0.88 + 0.12 * lines)[..., None], 1.0, 0.36)
    sc.emit = (sheen(RIM_FILL) * (1 - face) + sheen((0.02, 0.16)) * face)[..., None] * BRONZE
    sc.ao = np.where(face, 0.7 + 0.3 * smoothstep(0, 0.12 * R_COIN, t - rim),
                     0.8 + 0.2 * smoothstep(0, 0.03 * R_COIN, t))
    return sc.render(shadow=True, shadow_alpha=0.7)


def pill_sd(w, h):
    """a pill w x h px, centred: its signed distance"""
    r = h / 2
    return sd_round_box(XX - C, YY - C, w / 2, h / 2, r)


def switch_track(on, w=52, h=30, margin=6):
    """the switch's track, margin dp round it for its shadow: on, a pill of satin rose gold (no glow round it, as the
    shade's); off, a warm brown groove (#44362E, review 2) in a thin rim"""
    side = w + 2 * margin
    set_canvas(side * UI_DP, ss=3, dp=UI_DP)
    sc = Scene()
    d = pill_sd(w * DP, h * DP)
    t = -d
    sc.cov = np.clip(0.5 + t, 0, 1)
    rim = 1.6 * DP
    inner = t >= rim
    sc.H = 0.5 * rim * bead(t, rim)
    if on:
        # a glowing rose-gold body: a low dome across, brushed along
        across = np.clip((t - rim) / (h * DP / 2 - rim), 0, 1)
        sc.H = np.where(inner, 0.5 * rim + 1.2 * DP * np.sin(across * math.pi / 2), sc.H)
        sc.put(np.ones((N, N)), BRONZE, 1.0, 0.12)
        sc.put(inner, BRONZE * 0.62 * np.array([1.0, 0.94, 0.78]), 1.0, 0.40)
        sc.emit = (sheen((0.04, 0.18)) * inner + sheen(RIM_FILL) * ~inner)[..., None] * BRONZE
        return sc.render(shadow=True, shadow_alpha=0.45)
    # off: a groove of warm dark brown, pressed in, in a thin dull-bronze rim; the rim's shade along its top inside
    sc.H = np.where(inner, -0.6 * DP * rise(t - rim, 2.0 * DP), sc.H)
    sc.put(np.ones((N, N)), BRONZE * 0.42, 1.0, 0.30)
    sc.put(inner, srgb8([68, 54, 46]) * 0.82, 0.0, 0.6)
    sc.emit = (sheen((0.0, 0.06)) * ~inner)[..., None] * BRONZE
    yy = (YY - C) / (h * DP / 2)
    sc.ao = np.where(inner, 0.55 + 0.45 * smoothstep(0, 3 * DP, t - rim) * (0.75 + 0.25 * np.clip(yy, -1, 1)), 1.0)
    return sc.render(shadow=True, shadow_alpha=0.45)


def switch_knob(on, dp=26, margin=6):
    """the switch's knob: on, spun rose gold; off, a dull bronze (#7B6050, its highlight #AE917A: review 2)"""
    side = dp + 2 * margin
    set_canvas(side * UI_DP, ss=3, dp=UI_DP, radius=dp / (2 * side))
    sc = Scene()
    r = np.hypot(XX - C, YY - C)
    t = R_COIN - r
    sc.cov = np.clip(0.5 + t, 0, 1)
    bez = 0.16 * R_COIN
    face = t >= bez
    q = np.arctan2(YY - C, XX - C)
    lines = vnoise(r / (0.06 * DP), q * 2.0, 8.0) * 0.6 + 0.4 * vnoise(r / (0.025 * DP), np.full_like(r, 2.0), 9.0)
    dome = 0.10 * R_COIN * np.sqrt(np.clip(1 - (r / R_COIN) ** 2, 0, 1))
    # brushed round its axis (a lathe's fine rings): two bright lobes across the face, top left and bottom right,
    # as an anisotropic metal shows them (this renderer's is isotropic: they are its fill light)
    conic = (0.5 + 0.5 * np.cos(2 * q - math.pi / 2)) ** 1.5
    streak = vnoise(q * 60.0, r / (0.5 * DP), 13.0)
    rings = 0.5 + 0.5 * np.sin(r / (0.14 * DP)) * (0.6 + 0.4 * streak)
    sc.H = dome + np.where(face, 0.002 * R_COIN * (rings if on else lines), 0.04 * R_COIN * bead(t, bez))
    # the groove between the bezel and the face
    sc.ao = 1 - 0.6 * np.exp(-((t - bez) / (0.04 * R_COIN)) ** 2)
    if on:
        sc.put(np.ones((N, N)), BRONZE, 1.0, 0.14)
        sc.put(face, GLYPH * 0.70 * (0.9 + 0.1 * streak)[..., None], 1.0, 0.34)
        sc.emit = ((sheen((0.04, 0.16)) + face * (0.04 + 0.42 * conic) * (0.85 + 0.3 * streak)) * sc.cov)[..., None] \
            * BRONZE
    else:
        dull = BRONZE * 0.25
        sc.put(np.ones((N, N)), BRONZE * 0.45, 1.0, 0.22)
        sc.put(face, dull * (0.9 + 0.1 * streak)[..., None], 1.0, 0.36)
        sc.emit = ((sheen((0.0, 0.06)) + face * (0.01 + 0.12 * conic) * (0.85 + 0.3 * streak)) * sc.cov)[..., None] \
            * BRONZE
    return sc.render(shadow=True, shadow_alpha=0.6)


def walnut_tile(px=384, seed=23.0):
    """a square of the sliders' walnut under lacquer that tiles (skinbusiness.js walnut ()): long grain lines along
    it, wandering slowly, in bands of lighter and darker wood, dark pores along them"""
    global WRAP_NORMALS
    set_canvas(px, ss=2, dp=UI_DP)
    side = N / DP                                    # dp
    pitch = side / round(side / WALNUT_PITCH_DP)     # whole lines down the tile, so it repeats
    lo = periodic(vnoise, 2, seed)
    mid = periodic(vnoise, 5, seed + 1)
    fine = periodic(vnoise, 48, seed + 2)
    pores = periodic(vnoise, 96, seed + 3)
    v = YY / DP + WALNUT_WANDER_DP / side * pitch * 2 * (lo - 0.5) + 2.5 * (mid - 0.5)
    f = v / pitch - np.floor(v / pitch)
    line = 1 - smoothstep(0.0, 0.18, np.abs(f - 0.5) * 2 - 0.72)
    band = smoothstep(0.25, 0.75, 0.5 + 0.5 * np.sin(2 * math.pi * v / (side / 6) + 6.0 * lo))
    pore = (pores > 0.88) * (fine > 0.5)
    lines = np.clip(0.55 * line + 0.6 * pore, 0, 1)
    k = np.clip(0.42 + 0.28 * band + 0.16 * (fine - 0.5) + 0.25 * (mid - 0.5) - 0.24 * line - 0.2 * pore, 0, 1)
    sc = Scene()
    sc.put(np.ones((N, N)), WALNUT_DARK + (WALNUT_LIGHT - WALNUT_DARK) * k[..., None], 0.0, 0.42, coat=0.5)
    sc.rough = 0.42 + 0.2 * lines
    sc.H = -0.08 * DP * lines
    sc.cov[:] = 1
    WRAP_NORMALS = True
    try:
        return sc.render(shadow=False).convert("RGB")
    finally:
        WRAP_NORMALS = False


def slider_handle(w=10, h=30, margin=3):
    """the sliders' handle (skinbusiness.js knob): a tall knurled cylinder of rose gold standing across the slab,
    polished bands at its ends rounded over; w x h dp, margin dp round it for its shadow"""
    side = h + 2 * margin
    set_canvas(side * UI_DP, ss=3, dp=UI_DP)
    sc = Scene()
    hw, hh = w * DP / 2, h * DP / 2
    d = sd_round_box(XX - C, YY - C, hw, hh, 0.35 * w * DP)
    sc.cov = np.clip(0.5 - d, 0, 1)
    x = np.clip((XX - C) / hw, -1, 1)
    py = YY - (C - hh)
    yt = np.minimum(py, 2 * hh - py)
    band = 0.075 * 2 * hh
    base = 1.2 * DP
    hcyl = base + 0.45 * w * DP * np.sqrt(np.clip(1 - x * x, 0, 1))
    H = base * 0.6 + (hcyl - base * 0.6) * rise(-d, 0.32 * w * DP)
    H = H - 0.6 * DP * np.exp(-((yt - band) / (0.45 * DP)) ** 2)
    sarc = np.arcsin(x) * hw
    kk = math.pi / (SLIDER_KNURL_DP * DP)
    g = np.minimum(np.abs(np.sin((sarc + py) * kk)), np.abs(np.sin((sarc - py) * kk)))
    knurled = yt > band + 0.6 * DP
    sc.H = np.where(knurled, H - 0.2 * DP * (1 - g), H) * (d < 0.5)
    sc.put(np.ones((N, N)), BRONZE * 1.04, 1.0, 0.12)
    sc.rough = np.where(knurled, 0.24 + 0.1 * (1 - g), 0.12)
    sc.ao = np.where(knurled, 0.45 + 0.55 * smoothstep(0.05, 0.55, g), 1.0)
    sc.ao = sc.ao * (1 - 0.45 * np.exp(-((yt - band) / (0.5 * DP)) ** 2))
    img = sc.render(shadow=True, shadow_alpha=0.6)
    k = img.width / side
    return img.crop((round((side - w - 2 * margin) / 2 * k), 0, round((side + w + 2 * margin) / 2 * k), img.height))


def make_ui(out):
    os.makedirs(out, exist_ok=True)
    parts = {
        "leather.png": leather_tile,
        "coin.png": row_coin,
        "walnut.png": walnut_tile,
        "slider-handle.png": slider_handle,
        "switch-track-on.png": lambda: switch_track(True),
        "switch-track-off.png": lambda: switch_track(False),
        "switch-knob-on.png": lambda: switch_knob(True),
        "switch-knob-off.png": lambda: switch_knob(False),
    }
    for name, make in parts.items():
        make().save(os.path.join(out, name), optimize=True)
        print(name, flush=True)
    set_canvas(256)

# ---- the launcher's Business widgets (vibeos-launcher/widgets/business/) ------------------------------------------
# The Business clock: the clock icon's dial, hands and cap, without its second hand (the widget is drawn once a
# minute). The dial (the bezel, the leather face, the minute track and the numerals, with its drop shadow), the two
# hands pointing at 12 and their shadows, and the cap, on a canvas the widget's side across: the launcher scales each
# to the widget, turns the hands about the centre and moves their shadows away from the sun (clock.json: each part's
# box on the canvas and a hand's shadow's offset, in fractions of the side).
WIDGET_PX = 768
WIDGET_RADIUS = 0.46          # the dial's, of the side: room round it for its shadow
WIDGET_BEZEL = 0.107          # of the dial's radius: the clock icon's
WIDGET_HANDS = {              # length, width at the centre, tail (of the face's radius) and height (of the dial's)
    "hour": (0.50, 0.085, 0.10, 0.045),
    "minute": (0.78, 0.065, 0.10, 0.055),
}


def crop_box(img, margin=2):
    """the part of img something is drawn in (margin px round it): the cropped image and its box, in fractions"""
    a = np.asarray(img)[..., 3]
    ys, xs = np.nonzero(a > 0)
    x0, y0 = max(int(xs.min()) - margin, 0), max(int(ys.min()) - margin, 0)
    x1, y1 = min(int(xs.max()) + 1 + margin, img.width), min(int(ys.max()) + 1 + margin, img.height)
    box = [round(v / img.width, 5) for v in (x0, y0, x1, y1)]
    return img.crop((x0, y0, x1, y1)), box


def widget_clock():
    """the clock's parts: {file name: image}, and clock.json's boxes"""
    set_canvas(WIDGET_PX, ss=2, dp=UI_DP, radius=WIDGET_RADIUS)
    bezel = WIDGET_BEZEL * R_COIN
    rf = R_COIN - bezel
    parts, meta = {}, {"side": WIDGET_PX}
    sc = Scene()
    d = np.hypot(XX - C, YY - C) - R_COIN
    inside, tin = bezel_and_face(sc, d, bezel=bezel, seed=2.0)
    clock_face(sc, inside, C, C, rf, hands=False)
    parts["clock-dial.png"] = sc.render(shadow=True, shadow_alpha=0.55)
    meta["dial"] = [0, 0, 1, 1]
    every = np.ones((N, N), bool)
    for name, (ln, w, tail, h) in WIDGET_HANDS.items():
        sc = Scene()
        g = hand_sd(C, C, 0.0, ln * rf, w * rf, tail * rf)
        sc.cov = np.clip(0.5 - g, 0, 1)
        raise_glyph(sc, every, g, height=h, bevel=0.014, brushed=0, shadow=False)
        img, box = crop_box(sc.render(shadow=False))
        parts["clock-%s.png" % name] = img
        meta[name] = box
        # its shadow on the face: soft, away from the sun by its height over the face
        sh = ndimage.gaussian_filter(sc.cov, 0.006 * N) * 0.5
        rgba = np.dstack([np.zeros((N, N, 3)), sh])
        img, box = crop_box(downsample(rgba), margin=0)
        parts["clock-%s-shadow.png" % name] = img
        k = h * R_COIN * 0.6
        meta[name + "-shadow"] = box
        meta[name + "-shadow-offset"] = [round(-LIGHT[0] / LIGHT[2] * k / N, 5), round(-LIGHT[1] / LIGHT[2] * k / N, 5)]
    sc = Scene()
    g = np.hypot(XX - C, YY - C) - rf * 0.06
    sc.cov = np.clip(0.5 - g, 0, 1)
    raise_glyph(sc, every, g, height=0.075, bevel=0.03, brushed=0, shadow=False)
    img, box = crop_box(sc.render(shadow=True, shadow_alpha=0.6))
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
    set_canvas(256)


SCALE = 0.60                # an app's own icon on the backplate, as a share of the canvas (inside the 0.81 face)


def sheet(images, path, cols=6):
    cell = 300
    names = list(images)
    rows = (len(names) + cols - 1) // cols
    W, Hh = cols * cell, rows * cell + 40
    bg = np.zeros((Hh, W, 3))
    yy, xx = np.mgrid[0:Hh, 0:W]
    v = 1 - 0.5 * np.hypot((xx - W / 2) / W, (yy - Hh / 2) / Hh)
    bg = np.dstack([0.075 * v, 0.068 * v, 0.066 * v])
    im = Image.fromarray(np.round(bg * 255).astype(np.uint8), "RGB").convert("RGBA")
    dr = ImageDraw.Draw(im)
    try:
        font = ImageFont.truetype("/usr/share/fonts/truetype/roboto/unhinted/RobotoTTF/Roboto-Medium.ttf", 20)
    except OSError:
        font = ImageFont.load_default()
    for i, n in enumerate(names):
        x, y = (i % cols) * cell + (cell - PX) // 2, (i // cols) * cell + 6
        im.alpha_composite(images[n], (x, y))
        w = dr.textlength(n, font=font)
        dr.text((x + PX / 2 - w / 2, y + PX + 4), n, fill=(236, 214, 184, 255), font=font)
    im.convert("RGB").save(path)


def main(argv):
    if len(argv) == 3 and argv[1] == "--ui":
        make_ui(argv[2])
        return
    if len(argv) == 3 and argv[1] == "--widgets":
        make_widgets(argv[2])
        return
    out = argv[1]
    only = None
    sheet_path = None
    i = 2
    while i < len(argv):
        if argv[i] == "--sheet":
            sheet_path = argv[i + 1]
            i += 2
        elif argv[i] == "--only":
            only = argv[i + 1].split(",")
            i += 2
        else:
            sys.exit("make-business-pack.py OUTDIR [--sheet SHEET.png] [--only a,b]")
    os.makedirs(os.path.join(out, "icons"), exist_ok=True)
    done = {}
    for name, make in ICONS.items():
        if only and name not in only:
            continue
        img = make().render()
        img.save(os.path.join(out, "icons", name + ".png"), optimize=True)
        done[name] = img
        print(name, flush=True)
    if not only:
        backplate().save(os.path.join(out, "icons", "iconback.png"), optimize=True)
        upon().save(os.path.join(out, "icons", "iconupon.png"), optimize=True)
        mask().save(os.path.join(out, "icons", "iconmask.png"), optimize=True)
        with open(os.path.join(out, "pack.json"), "w") as f:
            json.dump({"id": "business", "title": "VibeOS Business", "scale": SCALE, "shape": "circle",
                       "iconback": ["iconback"], "iconmask": ["iconmask"], "iconupon": ["iconupon"]}, f, indent=1)
        with open(os.path.join(out, "gnome-map.json"), "w") as f:
            json.dump(vibeos_map(), f, indent=1, sort_keys=True)
        with open(os.path.join(out, "appfilter.json"), "w") as f:
            json.dump({}, f)
    if sheet_path:
        sheet(done, sheet_path)
    print(len(done), "icons in", out)


if __name__ == "__main__":
    main(sys.argv)
