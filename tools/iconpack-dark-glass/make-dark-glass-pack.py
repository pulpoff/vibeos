#!/usr/bin/python3
import json, math, os, sys, cairo, gi
gi.require_version("Rsvg", "2.0")
from gi.repository import Rsvg
from PIL import Image, ImageFilter

OUT, GLYPHS = sys.argv[1], sys.argv[2]
FA = ""
PX, SS, FA_EM = 256, 4, 40 / 48

def rgb(h):
    h = h.lstrip("#")
    return tuple(int(h[i:i + 2], 16) / 255 for i in (0, 2, 4))

def to_pil(s):
    s.flush()
    return Image.frombuffer("RGBA", (s.get_width(), s.get_height()), bytes(s.get_data()), "raw", "BGRa", 0, 1).copy()

def squircle_path(cr, size, pad=0.0, power=4.6):
    cx = cy = size / 2.0
    r = (size / 2.0) - pad
    for i in range(361):
        t = (2.0 * math.pi * i) / 360
        ct, st = math.cos(t), math.sin(t)
        x = cx + r * math.copysign(abs(ct) ** (2.0 / power), ct)
        y = cy + r * math.copysign(abs(st) ** (2.0 / power), st)
        cr.move_to(x, y) if i == 0 else cr.line_to(x, y)
    cr.close_path()

def dark_base(tint="#2A2A30", c1="#232328", c2="#101013"):
    n = PX * SS
    s = cairo.ImageSurface(cairo.FORMAT_ARGB32, n, n)
    cr = cairo.Context(s)
    squircle_path(cr, n, pad=n * 0.03)
    cr.clip()
    g = cairo.LinearGradient(0, 0, 0, n)
    g.add_color_stop_rgb(0, *rgb(c1)); g.add_color_stop_rgb(1, *rgb(c2))
    cr.set_source(g); cr.paint()
    rad = cairo.RadialGradient(n * 0.5, n * 0.45, n * 0.05, n * 0.5, n * 0.5, n * 0.55)
    rad.add_color_stop_rgba(0, *rgb(tint), 0.17); rad.add_color_stop_rgba(1, *rgb(tint), 0.0)
    cr.set_source(rad); cr.paint()
    return s, cr, n

def finish_dark(s, cr, n):
    sheen = cairo.LinearGradient(0, 0, 0, n * 0.42)
    sheen.add_color_stop_rgba(0, 1, 1, 1, 0.11); sheen.add_color_stop_rgba(1, 1, 1, 1, 0.0)
    cr.set_source(sheen); cr.paint()
    squircle_path(cr, n, pad=n * 0.03)
    cr.set_line_width(n * 0.011); cr.set_source_rgba(1, 1, 1, 0.16); cr.stroke()
    return to_pil(s).resize((PX, PX), Image.Resampling.LANCZOS)

# --- Approved icons kept as-is ---
def draw_camera():
    s, cr, n = dark_base("#64D2FF")
    cx = cy = n / 2
    g_ring = cairo.LinearGradient(0, cy - n*0.34, 0, cy + n*0.34)
    g_ring.add_color_stop_rgb(0, *rgb("#636366")); g_ring.add_color_stop_rgb(1, *rgb("#2C2C2E"))
    cr.set_source(g_ring); cr.arc(cx, cy, n * 0.34, 0, 2*math.pi); cr.fill()
    cr.set_source_rgb(*rgb("#0D0D10")); cr.arc(cx, cy, n * 0.28, 0, 2*math.pi); cr.fill()
    g_glass = cairo.RadialGradient(cx - n*0.05, cy - n*0.05, n*0.02, cx, cy, n*0.23)
    g_glass.add_color_stop_rgb(0, *rgb("#38BDF8")); g_glass.add_color_stop_rgb(0.55, *rgb("#1E3A8A")); g_glass.add_color_stop_rgb(1, *rgb("#070B14"))
    cr.set_source(g_glass); cr.arc(cx, cy, n * 0.22, 0, 2*math.pi); cr.fill()
    cr.set_source_rgba(1, 1, 1, 0.70); cr.arc(cx - n*0.07, cy - n*0.07, n * 0.045, 0, 2*math.pi); cr.fill()
    cr.set_source_rgba(0.4, 0.85, 1.0, 0.35); cr.arc(cx + n*0.06, cy + n*0.06, n * 0.025, 0, 2*math.pi); cr.fill()
    return finish_dark(s, cr, n)

def draw_clock():
    s, cr, n = dark_base("#FF9F0A")
    cx = cy = n / 2
    cr.set_source_rgb(*rgb("#242428")); cr.arc(cx, cy, n * 0.40, 0, 2*math.pi); cr.fill()
    for i in range(60):
        a = i * math.pi / 30; r1 = n * (0.34 if i % 5 == 0 else 0.365)
        cr.save(); cr.translate(cx, cy); cr.rotate(a); cr.set_source_rgba(1, 1, 1, 0.85 if i % 5 == 0 else 0.35)
        cr.set_line_width(n * (0.012 if i % 5 == 0 else 0.005)); cr.move_to(0, -r1); cr.line_to(0, -n * 0.385); cr.stroke(); cr.restore()
    cr.set_source_rgb(1, 1, 1); cr.select_font_face("Sans", cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_BOLD); cr.set_font_size(n * 0.085)
    for txt, dx, dy in [("12", 0, -0.24), ("3", 0.25, 0.03), ("6", 0, 0.29), ("9", -0.25, 0.03)]:
        ext = cr.text_extents(txt); cr.move_to(cx + n*dx - ext.width/2 - ext.x_bearing, cy + n*dy); cr.show_text(txt)
    cr.set_line_cap(cairo.LINE_CAP_ROUND); cr.set_source_rgb(1, 1, 1); cr.set_line_width(n * 0.024)
    cr.move_to(cx, cy); cr.line_to(cx - n * 0.14, cy - n * 0.09); cr.stroke()
    cr.set_line_width(n * 0.018); cr.move_to(cx, cy); cr.line_to(cx + n * 0.19, cy - n * 0.14); cr.stroke()
    cr.set_source_rgb(*rgb("#FF9F0A")); cr.set_line_width(n * 0.010); cr.move_to(cx - n * 0.04, cy + n * 0.06); cr.line_to(cx + n * 0.12, cy - n * 0.25); cr.stroke()
    cr.arc(cx, cy, n * 0.022, 0, 2*math.pi); cr.fill()
    return finish_dark(s, cr, n)

def draw_compass():
    s, cr, n = dark_base("#FF453A")
    cx = cy = n / 2; cr.set_source_rgba(1, 1, 1, 0.16); cr.set_line_width(n * 0.015); cr.arc(cx, cy, n * 0.38, 0, 2*math.pi); cr.stroke()
    for i in range(36):
        a = i * math.pi / 18; r1 = n * (0.31 if i % 3 == 0 else 0.34)
        cr.save(); cr.translate(cx, cy); cr.rotate(a); cr.set_source_rgb(*rgb("#FF453A") if i == 0 else (0.85, 0.85, 0.88))
        cr.set_line_width(n * (0.014 if i == 0 else 0.006)); cr.move_to(0, -r1); cr.line_to(0, -n * 0.365); cr.stroke(); cr.restore()
    cr.set_source_rgb(1, 1, 1); cr.select_font_face("Sans", cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_BOLD); cr.set_font_size(n * 0.08)
    for txt, dx, dy in [("N", 0, -0.17), ("E", 0.20, 0.03), ("S", 0, 0.23), ("W", -0.20, 0.03)]:
        ext = cr.text_extents(txt); cr.move_to(cx + n*dx - ext.width/2 - ext.x_bearing, cy + n*dy); cr.show_text(txt)
    cr.set_source_rgba(1, 1, 1, 0.45); cr.set_line_width(n * 0.008)
    cr.move_to(cx - n*0.09, cy); cr.line_to(cx + n*0.09, cy); cr.move_to(cx, cy - n*0.09); cr.line_to(cx, cy + n*0.09); cr.stroke()
    return finish_dark(s, cr, n)

def draw_terminal():
    s, cr, n = dark_base("#30D158", "#1E1E22", "#0C0C0E")
    cr.set_line_cap(cairo.LINE_CAP_ROUND); cr.set_line_join(cairo.LINE_JOIN_ROUND)
    cr.set_source_rgb(1, 1, 1); cr.set_line_width(n * 0.062)
    cr.move_to(n * 0.27, n * 0.32); cr.line_to(n * 0.44, n * 0.45); cr.line_to(n * 0.27, n * 0.58); cr.stroke()
    cr.set_source_rgb(*rgb("#30D158")); cr.move_to(n * 0.50, n * 0.60); cr.line_to(n * 0.72, n * 0.60); cr.stroke()
    return finish_dark(s, cr, n)

def draw_car():
    s, cr, n = dark_base("#30D158")
    cx = cy = n / 2; cr.set_source_rgb(*rgb("#30D158")); cr.set_line_width(n * 0.075); cr.set_line_cap(cairo.LINE_CAP_ROUND)
    cr.arc(cx + n*0.03, cy, n * 0.30, math.pi * 0.22, math.pi * 1.78); cr.stroke()
    cr.move_to(cx - n*0.05, cy - n*0.14); cr.line_to(cx + n*0.15, cy); cr.line_to(cx - n*0.05, cy + n*0.14); cr.close_path(); cr.fill()
    return finish_dark(s, cr, n)

def draw_files():
    s, cr, n = dark_base("#38BDF8")
    cr.set_source_rgb(*rgb("#0284C7"))
    cr.move_to(n*0.16, n*0.34); cr.line_to(n*0.16, n*0.26); cr.line_to(n*0.42, n*0.26); cr.line_to(n*0.48, n*0.32); cr.line_to(n*0.84, n*0.32); cr.line_to(n*0.84, n*0.40); cr.line_to(n*0.16, n*0.40); cr.fill()
    g = cairo.LinearGradient(0, n*0.34, 0, n*0.76); g.add_color_stop_rgb(0, *rgb("#38BDF8")); g.add_color_stop_rgb(1, *rgb("#0284C7"))
    cr.set_source(g); bx, by, bw, bh, br = n*0.16, n*0.34, n*0.68, n*0.42, n*0.045
    cr.new_sub_path(); cr.arc(bx+bw-br, by+br, br, -math.pi/2, 0); cr.arc(bx+bw-br, by+bh-br, br, 0, math.pi/2)
    cr.arc(bx+br, by+bh-br, br, math.pi/2, math.pi); cr.arc(bx+br, by+br, br, math.pi, 3*math.pi/2); cr.close_path(); cr.fill()
    return finish_dark(s, cr, n)

def draw_maps():
    s, cr, n = dark_base("#0A84FF", "#1E2229", "#12151A")
    cr.set_source_rgb(*rgb("#1B3B2B")); cr.rectangle(0, 0, n * 0.45, n * 0.48); cr.fill()
    cr.set_source_rgb(*rgb("#16324F")); cr.rectangle(n * 0.55, n * 0.52, n * 0.45, n * 0.48); cr.fill()
    cr.set_source_rgb(*rgb("#3A3F4B")); cr.set_line_width(n * 0.09); cr.move_to(0, n * 0.50); cr.line_to(n, n * 0.50); cr.stroke()
    cr.set_source_rgb(*rgb("#D97706")); cr.set_line_width(n * 0.08); cr.move_to(n * 0.50, 0); cr.line_to(n * 0.50, n); cr.stroke()
    cx, cy = n * 0.50, n * 0.52; cr.set_source_rgb(1, 1, 1); cr.arc(cx, cy, n * 0.20, 0, 2*math.pi); cr.fill()
    cr.set_source_rgb(*rgb("#0A84FF")); cr.arc(cx, cy, n * 0.17, 0, 2*math.pi); cr.fill()
    cr.set_source_rgb(1, 1, 1); cr.move_to(cx, cy - n*0.10); cr.line_to(cx + n*0.075, cy + n*0.07); cr.line_to(cx, cy + n*0.03); cr.line_to(cx - n*0.075, cy + n*0.07); cr.close_path(); cr.fill()
    return finish_dark(s, cr, n)

def draw_weather():
    s, cr, n = dark_base("#38BDF8", "#1A2B45", "#0F172A")
    cr.set_source_rgb(*rgb("#FFD60A")); cr.arc(n * 0.37, n * 0.39, n * 0.17, 0, 2*math.pi); cr.fill()
    cr.set_source_rgba(1, 1, 1, 0.94)
    for cx, cy, r in [(0.42, 0.58, 0.14), (0.56, 0.53, 0.17), (0.68, 0.60, 0.12)]: cr.arc(n * cx, n * cy, n * r, 0, 2*math.pi); cr.fill()
    cr.rectangle(n * 0.38, n * 0.56, n * 0.34, n * 0.16); cr.fill(); return finish_dark(s, cr, n)

def draw_vibe():
    s, cr, n = dark_base("#A855F7", "#221F2B", "#0E0D14")
    cx, cy = n * 0.48, n * 0.52
    g = cairo.RadialGradient(cx, cy, n * 0.02, cx, cy, n * 0.40)
    g.add_color_stop_rgba(0, *rgb("#38BDF8"), 0.55); g.add_color_stop_rgba(0.5, *rgb("#C084FC"), 0.30); g.add_color_stop_rgba(1, 0, 0, 0, 0.0)
    cr.set_source(g); cr.arc(cx, cy, n * 0.40, 0, 2 * math.pi); cr.fill()
    def star(sx, sy, r_out, r_in, col1, col2):
        gs = cairo.LinearGradient(sx - r_out, sy - r_out, sx + r_out, sy + r_out)
        gs.add_color_stop_rgb(0, *rgb(col1)); gs.add_color_stop_rgb(1, *rgb(col2))
        cr.set_source(gs)
        pts = [(sx, sy - r_out), (sx + r_in, sy - r_in), (sx + r_out, sy), (sx + r_in, sy + r_in),
               (sx, sy + r_out), (sx - r_in, sy + r_in), (sx - r_out, sy), (sx - r_in, sy - r_in)]
        cr.move_to(*pts[0])
        for x, y in pts[1:]: cr.line_to(x, y)
        cr.close_path(); cr.fill()
    star(cx, cy, n * 0.28, n * 0.068, "#67E8F9", "#C084FC")
    star(cx + n * 0.23, cy - n * 0.22, n * 0.10, n * 0.026, "#F0ABFC", "#38BDF8")
    return finish_dark(s, cr, n)

def draw_browser():
    s, cr, n = dark_base("#38BDF8")
    cx = cy = n / 2; r = n * 0.33
    cr.set_source_rgb(*rgb("#38BDF8")); cr.set_line_width(n * 0.024)
    cr.arc(cx, cy, r, 0, 2 * math.pi); cr.stroke()
    cr.save(); cr.translate(cx, cy); cr.scale(0.52, 1.0); cr.arc(0, 0, r, 0, 2 * math.pi); cr.stroke(); cr.restore()
    cr.move_to(cx - r, cy); cr.line_to(cx + r, cy); cr.stroke()
    cr.save(); cr.translate(cx, cy); cr.rotate(-0.45); cr.scale(1.18, 0.42)
    cr.set_source_rgb(*rgb("#67E8F9")); cr.set_line_width(n * 0.022); cr.arc(0, 0, r, 0, 2 * math.pi); cr.stroke(); cr.restore()
    return finish_dark(s, cr, n)

def draw_gallery():
    s, cr, n = dark_base("#F43F5E")
    bx, by, bw, bh, br = n*0.20, n*0.24, n*0.60, n*0.52, n*0.07
    cr.new_sub_path(); cr.arc(bx+bw-br, by+br, br, -math.pi/2, 0); cr.arc(bx+bw-br, by+bh-br, br, 0, math.pi/2)
    cr.arc(bx+br, by+bh-br, br, math.pi/2, math.pi); cr.arc(bx+br, by+br, br, math.pi, 3*math.pi/2); cr.close_path()
    cr.set_line_width(n * 0.028); cr.set_source_rgb(*rgb("#FB7185")); cr.stroke()
    cr.set_source_rgb(*rgb("#FBBF24")); cr.arc(n * 0.63, n * 0.38, n * 0.055, 0, 2 * math.pi); cr.fill()
    g = cairo.LinearGradient(0, n*0.45, 0, n*0.72)
    g.add_color_stop_rgb(0, *rgb("#F43F5E")); g.add_color_stop_rgb(1, *rgb("#FB923C"))
    cr.set_source(g)
    cr.move_to(n*0.24, n*0.71); cr.line_to(n*0.43, n*0.47); cr.line_to(n*0.57, n*0.62); cr.line_to(n*0.67, n*0.52); cr.line_to(n*0.76, n*0.71); cr.close_path(); cr.fill()
    return finish_dark(s, cr, n)

def draw_calendar():
    s, cr, n = dark_base("#2DD4BF")
    bx, by, bw, bh, br = n*0.20, n*0.22, n*0.60, n*0.56, n*0.07
    cr.new_sub_path(); cr.arc(bx+bw-br, by+br, br, -math.pi/2, 0); cr.arc(bx+bw-br, by+bh-br, br, 0, math.pi/2)
    cr.arc(bx+br, by+bh-br, br, math.pi/2, math.pi); cr.arc(bx+br, by+br, br, math.pi, 3*math.pi/2); cr.close_path()
    cr.set_line_width(n * 0.026); cr.set_source_rgb(*rgb("#2DD4BF")); cr.stroke()
    cr.move_to(bx, by + n*0.15); cr.line_to(bx + bw, by + n*0.15); cr.stroke()
    for r_i in range(3):
        for c_i in range(4):
            cr.set_source_rgb(*rgb("#5EEAD4") if (r_i == 1 and c_i == 2) else (0.7, 0.85, 0.85))
            cr.arc(n * (0.31 + c_i * 0.125), n * (0.47 + r_i * 0.115), n * 0.024, 0, 2*math.pi); cr.fill()
    return finish_dark(s, cr, n)

def draw_calculator():
    s, cr, n = dark_base("#818CF8")
    cx = cy = n / 2; w = n * 0.036; L = n * 0.11
    cr.set_line_cap(cairo.LINE_CAP_ROUND); cr.set_line_width(w)
    # +
    cr.set_source_rgb(*rgb("#38BDF8"))
    cr.move_to(cx - n*0.17 - L/2, cy - n*0.17); cr.line_to(cx - n*0.17 + L/2, cy - n*0.17); cr.stroke()
    cr.move_to(cx - n*0.17, cy - n*0.17 - L/2); cr.line_to(cx - n*0.17, cy - n*0.17 + L/2); cr.stroke()
    # -
    cr.set_source_rgb(*rgb("#A78BFA"))
    cr.move_to(cx + n*0.17 - L/2, cy - n*0.17); cr.line_to(cx + n*0.17 + L/2, cy - n*0.17); cr.stroke()
    # x
    cr.set_source_rgb(*rgb("#F472B6"))
    d = L * 0.38
    cr.move_to(cx - n*0.17 - d, cy + n*0.17 - d); cr.line_to(cx - n*0.17 + d, cy + n*0.17 + d); cr.stroke()
    cr.move_to(cx - n*0.17 + d, cy + n*0.17 - d); cr.line_to(cx - n*0.17 - d, cy + n*0.17 + d); cr.stroke()
    # =
    cr.set_source_rgb(*rgb("#34D399"))
    cr.move_to(cx + n*0.17 - L/2, cy + n*0.13); cr.line_to(cx + n*0.17 + L/2, cy + n*0.13); cr.stroke()
    cr.move_to(cx + n*0.17 - L/2, cy + n*0.21); cr.line_to(cx + n*0.17 + L/2, cy + n*0.21); cr.stroke()
    return finish_dark(s, cr, n)

def draw_podcasts():
    s, cr, n = dark_base("#C084FC")
    cx, cy = n / 2, n * 0.44
    cr.set_line_cap(cairo.LINE_CAP_ROUND); cr.set_line_width(n * 0.030)
    for r, a in [(0.32, 0.45), (0.21, 0.75)]:
        cr.set_source_rgba(*rgb("#D8B4FE"), a)
        cr.arc(cx, cy, n * r, math.pi * 0.78, math.pi * 1.22); cr.stroke()
        cr.arc(cx, cy, n * r, -math.pi * 0.22, math.pi * 0.22); cr.stroke()
    cr.set_source_rgb(*rgb("#E9D5FF")); cr.arc(cx, cy, n * 0.065, 0, 2*math.pi); cr.fill()
    cr.set_line_width(n * 0.042); cr.move_to(cx, cy + n*0.07); cr.line_to(cx, cy + n*0.33); cr.stroke()
    return finish_dark(s, cr, n)

def draw_contacts():
    s, cr, n = dark_base("#60A5FA")
    cx, cy = n / 2, n * 0.50
    cr.set_source_rgb(*rgb("#93C5FD")); cr.set_line_width(n * 0.026)
    cr.arc(cx, cy, n * 0.34, 0, 2*math.pi); cr.stroke()
    cr.arc(cx, cy - n*0.08, n * 0.10, 0, 2*math.pi); cr.fill()
    cr.arc(cx, cy + n*0.23, n * 0.18, math.pi * 1.12, math.pi * 1.88); cr.fill()
    return finish_dark(s, cr, n)

def draw_music():
    s, cr, n = dark_base("#F43F5E")
    cx = cy = n / 2
    bars = [(-0.22, 0.22), (-0.11, 0.44), (0.0, 0.58), (0.11, 0.36), (0.22, 0.26)]
    g = cairo.LinearGradient(0, cy - n*0.30, 0, cy + n*0.30)
    g.add_color_stop_rgb(0, *rgb("#FDA4AF")); g.add_color_stop_rgb(1, *rgb("#F43F5E"))
    cr.set_source(g); cr.set_line_cap(cairo.LINE_CAP_ROUND); cr.set_line_width(n * 0.048)
    for dx, h in bars:
        cr.move_to(cx + n*dx, cy - n*(h/2)); cr.line_to(cx + n*dx, cy + n*(h/2)); cr.stroke()
    return finish_dark(s, cr, n)

def draw_dictate():
    s, cr, n = dark_base("#22D3EE")
    cx = cy = n / 2
    bars = [(-0.24, 0.16), (-0.16, 0.32), (-0.08, 0.50), (0.0, 0.36), (0.08, 0.54), (0.16, 0.28), (0.24, 0.16)]
    g = cairo.LinearGradient(0, cy - n*0.28, 0, cy + n*0.28)
    g.add_color_stop_rgb(0, *rgb("#67E8F9")); g.add_color_stop_rgb(1, *rgb("#10B981"))
    cr.set_source(g); cr.set_line_cap(cairo.LINE_CAP_ROUND); cr.set_line_width(n * 0.042)
    for dx, h in bars:
        cr.move_to(cx + n*dx, cy - n*(h/2)); cr.line_to(cx + n*dx, cy + n*(h/2)); cr.stroke()
    return finish_dark(s, cr, n)

def draw_racer():
    s, cr, n = dark_base("#F59E0B")
    cx, cy = n * 0.50, n * 0.56; r = n * 0.32
    cr.set_line_cap(cairo.LINE_CAP_ROUND); cr.set_line_width(n * 0.055)
    cr.set_source_rgba(1, 1, 1, 0.15); cr.arc(cx, cy, r, math.pi*0.85, math.pi*2.15); cr.stroke()
    g = cairo.LinearGradient(cx - r, cy, cx + r, cy)
    g.add_color_stop_rgb(0, *rgb("#34D399")); g.add_color_stop_rgb(0.6, *rgb("#FBBF24")); g.add_color_stop_rgb(1, *rgb("#EF4444"))
    cr.set_source(g); cr.arc(cx, cy, r, math.pi*0.85, math.pi*1.95); cr.stroke()
    cr.set_source_rgb(*rgb("#EF4444")); cr.set_line_width(n * 0.032)
    cr.move_to(cx, cy); cr.line_to(cx + r*0.72, cy - r*0.48); cr.stroke()
    cr.set_source_rgb(1, 1, 1); cr.arc(cx, cy, n * 0.045, 0, 2*math.pi); cr.fill()
    return finish_dark(s, cr, n)

def draw_vibegram():
    s, cr, n = dark_base("#38BDF8")
    g = cairo.LinearGradient(n*0.22, n*0.25, n*0.78, n*0.75)
    g.add_color_stop_rgb(0, *rgb("#7DD3FC")); g.add_color_stop_rgb(1, *rgb("#0284C7"))
    cr.set_source(g)
    cr.move_to(n*0.78, n*0.24); cr.line_to(n*0.20, n*0.48); cr.line_to(n*0.42, n*0.56); cr.line_to(n*0.66, n*0.35); cr.line_to(n*0.48, n*0.60); cr.line_to(n*0.66, n*0.76); cr.close_path(); cr.fill()
    cr.set_source_rgb(*rgb("#0369A1"))
    cr.move_to(n*0.42, n*0.56); cr.line_to(n*0.44, n*0.74); cr.line_to(n*0.52, n*0.63); cr.close_path(); cr.fill()
    return finish_dark(s, cr, n)

def draw_memo():
    s, cr, n = dark_base("#FB923C")
    bx, by, bw, bh, br, fold = n*0.24, n*0.20, n*0.52, n*0.60, n*0.06, n*0.14
    cr.set_line_width(n * 0.026); cr.set_source_rgb(*rgb("#FDBA74"))
    cr.move_to(bx, by + br); cr.arc(bx + br, by + br, br, math.pi, 1.5*math.pi)
    cr.line_to(bx + bw - fold, by); cr.line_to(bx + bw, by + fold)
    cr.line_to(bx + bw, by + bh - br); cr.arc(bx + bw - br, by + bh - br, br, 0, 0.5*math.pi)
    cr.line_to(bx + br, by + bh); cr.arc(bx + br, by + bh - br, br, 0.5*math.pi, math.pi)
    cr.close_path(); cr.stroke()
    cr.move_to(bx + bw - fold, by); cr.line_to(bx + bw - fold, by + fold); cr.line_to(bx + bw, by + fold); cr.stroke()
    cr.set_line_cap(cairo.LINE_CAP_ROUND)
    for y in (0.45, 0.56, 0.67):
        cr.move_to(n*0.33, n*y); cr.line_to(n*0.67, n*y); cr.stroke()
    return finish_dark(s, cr, n)

def draw_info():
    s, cr, n = dark_base("#F43F5E")
    cx = cy = n / 2
    cr.set_source_rgb(*rgb("#FB7185")); cr.set_line_width(n * 0.028)
    cr.arc(cx, cy, n * 0.34, 0, 2*math.pi); cr.stroke()
    cr.arc(cx, cy - n*0.16, n * 0.032, 0, 2*math.pi); cr.fill()
    cr.set_line_cap(cairo.LINE_CAP_ROUND); cr.set_line_width(n * 0.048)
    cr.move_to(cx, cy - n*0.03); cr.line_to(cx, cy + n*0.20); cr.stroke()
    return finish_dark(s, cr, n)

def draw_obd2():
    s, cr, n = dark_base("#F59E0B")
    cr.set_source_rgb(*rgb("#FBBF24")); cr.set_line_width(n * 0.026); cr.set_line_join(cairo.LINE_JOIN_ROUND)
    cr.move_to(n*0.26, n*0.48); cr.line_to(n*0.33, n*0.31); cr.line_to(n*0.67, n*0.31); cr.line_to(n*0.74, n*0.48)
    cr.line_to(n*0.77, n*0.48); cr.line_to(n*0.77, n*0.66); cr.line_to(n*0.23, n*0.66); cr.line_to(n*0.23, n*0.48); cr.close_path(); cr.stroke()
    cr.arc(n*0.34, n*0.57, n*0.036, 0, 2*math.pi); cr.fill()
    cr.arc(n*0.66, n*0.57, n*0.036, 0, 2*math.pi); cr.fill()
    cr.rectangle(n*0.27, n*0.66, n*0.08, n*0.07); cr.fill()
    cr.rectangle(n*0.65, n*0.66, n*0.08, n*0.07); cr.fill()
    return finish_dark(s, cr, n)

def draw_getit():
    s, cr, n = dark_base("#A855F7")
    cx, cy = n / 2, n * 0.48; r = n * 0.22
    cr.set_line_width(n * 0.085); cr.set_line_cap(cairo.LINE_CAP_BUTT)
    cr.set_source_rgb(*rgb("#C084FC"))
    cr.arc(cx, cy, r, 0, math.pi); cr.stroke()
    cr.move_to(cx - r, cy); cr.line_to(cx - r, cy - n*0.18); cr.stroke()
    cr.move_to(cx + r, cy); cr.line_to(cx + r, cy - n*0.18); cr.stroke()
    cr.set_source_rgb(*rgb("#38BDF8"))
    cr.rectangle(cx - r - n*0.0425, cy - n*0.23, n*0.085, n*0.06); cr.fill()
    cr.rectangle(cx + r - n*0.0425, cy - n*0.23, n*0.085, n*0.06); cr.fill()
    return finish_dark(s, cr, n)

CUSTOM = {
    "info": draw_info, "obd2": draw_obd2, "getit": draw_getit,
    "memo": draw_memo,
    "browser": draw_browser, "gallery": draw_gallery, "camera": draw_camera,
    "clock": draw_clock, "compass": draw_compass, "terminal": draw_terminal, "car": draw_car,
    "podcasts": draw_podcasts, "dictate": draw_dictate, "contacts": draw_contacts,
    "calendar": draw_calendar, "calculator": draw_calculator, "maps": draw_maps,
    "weather": draw_weather, "music": draw_music, "files": draw_files, "vibe": draw_vibe,
    "racer": draw_racer, "vibegram": draw_vibegram,
}

ICONS = {
    "phone":      ("call",           "#30D158", "#30D158"),
    "messaging":  ("chat",           "#30D158", "#30D158"),
    "settings":   ("settings",       "#98989D", "#D1D1D6"),
    "notes":      ("edit_note",      "#FBBF24", "#FDE047"),
    "store":      ("shopping_bag",   "#38BDF8", "#7DD3FC"),
    "installer":  ("package_2",      "#34D399", "#6EE7B7"),
    "documents":  ("description",    "#FF9F0A", "#FBBF24"),
    "video":      ("play_circle",    "#0A84FF", "#38BDF8"),
    "android":    ("android",        "#30D158", "#30D158"),
    "recorder":   ("mic",            "#FF453A", "#FF453A"),
    "email":      ("mail",           "#0A84FF", "#38BDF8"),
    "download":   ("download",       "#32ADE6", "#64D2FF"),
}

MAP = {
"Waydroid.desktop": "android",
"com.github.neithern.g4music.desktop": "music",
"firefox-esr.desktop": "browser",
"mpv.desktop": "video",
"org.gnome.Calculator.desktop": "calculator",
"org.gnome.Calendar.desktop": "calendar",
"org.gnome.Calls.desktop": "phone",
"org.gnome.Console.desktop": "terminal",
"org.gnome.Contacts.desktop": "contacts",
"org.gnome.Epiphany.desktop": "browser",
"org.gnome.Evince.desktop": "documents",
"org.gnome.Evolution.desktop": "email",
"org.gnome.Geary.desktop": "email",
"org.gnome.Loupe.desktop": "gallery",
"org.gnome.Maps.desktop": "maps",
"org.gnome.Music.desktop": "music",
"org.gnome.Nautilus.desktop": "files",
"org.gnome.Papers.desktop": "documents",
"org.gnome.Podcasts.desktop": "podcasts",
"org.gnome.Ptyxis.desktop": "terminal",
"org.gnome.Settings.desktop": "settings",
"org.gnome.Showtime.desktop": "video",
"org.gnome.Snapshot.desktop": "camera",
"org.gnome.Software.desktop": "store",
"org.gnome.SoundRecorder.desktop": "recorder",
"org.gnome.TextEditor.desktop": "notes",
"org.gnome.Totem.desktop": "video",
"org.gnome.Weather.desktop": "weather",
"org.gnome.clocks.desktop": "clock",
"sm.puri.Chatty.desktop": "messaging",
"vibeos.Agent.desktop": "vibe",
"vibeos.BootAndroid.desktop": "android",
"vibeos.Browser.desktop": "browser",
"vibeos.Calculator.desktop": "calculator",
"vibeos.Calendar.desktop": "calendar",
"vibeos.Camera.desktop": "camera",
"vibeos.Car.desktop": "car",
"vibeos.Clock.desktop": "clock",
"vibeos.Compass.desktop": "compass",
"vibeos.Contacts.desktop": "contacts",
"vibeos.Dialer.desktop": "phone",
"vibeos.Dictate.desktop": "dictate",
"vibeos.Documents.desktop": "documents",
"vibeos.Files.desktop": "files",
"vibeos.Gallery.desktop": "gallery",
"vibeos.Getit.desktop": "getit",
"vibeos.Info.desktop": "info",
"vibeos.Installer.desktop": "installer",
"vibeos.Messaging.desktop": "messaging",
"vibeos.Navi.desktop": "maps",
"vibeos.Notes.desktop": "memo",
"vibeos.Obd2.desktop": "obd2",
"vibeos.Podcasts.desktop": "podcasts",
"vibeos.Racer.desktop": "racer",
"vibeos.Settings.desktop": "settings",
"vibeos.Software.desktop": "store",
"vibeos.Terminal.desktop": "terminal",
"vibeos.Vibe.desktop": "vibe",
"vibeos.VibeGram.desktop": "vibegram",
"vibeos.Weather.desktop": "weather",
}
def _rect(x, y, w, h):
    r = Rsvg.Rectangle(); r.x, r.y, r.width, r.height = x, y, w, h; return r

def glyph(name, size, colour):
    svg = open(os.path.join(GLYPHS, name + "_fill1_48px.svg")).read().replace('<svg ', '<svg fill="%s" ' % colour, 1)
    h = Rsvg.Handle.new_from_data(svg.encode()); s = cairo.ImageSurface(cairo.FORMAT_ARGB32, PX, PX)
    h.render_document(cairo.Context(s), _rect((PX - size) / 2.0, (PX - size) / 2.0, size, size)); return to_pil(s)

def make_dark_glyph(g_name, tint, glow_col):
    s, cr, n = dark_base(tint); im = finish_dark(s, cr, n); sz = int(PX * 0.54)
    glow = glyph(g_name, sz, glow_col)
    glow.putalpha(glow.getchannel("A").point(lambda a: int(a * 0.45)))
    glow = glow.filter(ImageFilter.GaussianBlur(PX / 18))
    layer = Image.new("RGBA", (PX, PX)); layer.alpha_composite(glow, (0, 0)); layer.alpha_composite(glyph(g_name, sz, glow_col))
    im.alpha_composite(layer); return im

os.makedirs(os.path.join(OUT, "icons"), exist_ok=True)
for name, fn in CUSTOM.items(): fn().save(os.path.join(OUT, "icons", name + ".png"), optimize=True)
for name, args in ICONS.items(): make_dark_glyph(*args).save(os.path.join(OUT, "icons", name + ".png"), optimize=True)
s, cr, n = dark_base("#8E8E93"); finish_dark(s, cr, n).save(os.path.join(OUT, "icons", "iconback.png"), optimize=True)

json.dump({"id": "dark-glass", "title": "Dark Glass", "scale": 0.64, "shape": "squircle", "iconback": ["iconback"], "iconmask": [], "iconupon": []}, open(os.path.join(OUT, "pack.json"), "w"), indent=1)
json.dump(MAP, open(os.path.join(OUT, "gnome-map.json"), "w"), indent=1, sort_keys=True)
json.dump({}, open(os.path.join(OUT, "appfilter.json"), "w"))
print("Generated:", len(CUSTOM) + len(ICONS), "Dark Glass icons")
