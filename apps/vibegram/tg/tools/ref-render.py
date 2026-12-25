#!/usr/bin/env python3
"""Reference renders of Telegram Android 13.4.6's chat list, chat screen and bottom tab bar, drawn from the
layout values in the design spec (tg/README) with the assets in this folder (tg/palette, tg/icons, tg/lottie,
tg/wallpaper), at VibeOS's phone scale (1 dp = 3 px, so a 360 dp wide window is 1080 px, like Android xxhdpi).

It draws what VibeGram must look like when the 1:1 work is done (Telegram's names, logo
and features VibeGram lacks are already left out), so a VibeGram screenshot of the same
fixture data can be compared with it pixel for pixel.

Usage: python3 -I ref-render.py OUTDIR [--theme day|night|both] [--width 360] [--height 760]
                                [--scene chatlist,chat,tabs] [--fixture FILE.json]
Writes OUTDIR/ref-SCENE-THEME.png. Needs pycairo, PyGObject with Pango/PangoCairo and Rsvg, and the VibeOS Roboto
font (the tree's libvibeos/fonts). The Lotties' frames come from lottie2svg.py, not rlottie: a second drawing of
them, so the two can be compared.

Values marked GUESS in the code come from classes missing from the checkout; SPEC.md lists them.
"""
import json, math, os, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TG = os.path.dirname(HERE)
FONT_DIR = os.path.join(TG, '..', '..', '..', 'libvibeos', 'fonts')
SCALE = 3.0

def setup_fonts():
    conf = os.path.join(tempfile.gettempdir(), 'vg-ref-fonts.conf')
    with open(conf, 'w') as f:
        f.write('<?xml version="1.0"?><!DOCTYPE fontconfig SYSTEM "fonts.dtd"><fontconfig>'
                '<include ignore_missing="yes">/etc/fonts/fonts.conf</include><dir>%s</dir></fontconfig>' % FONT_DIR)
    os.environ['FONTCONFIG_FILE'] = conf

setup_fonts()
import cairo
import gi
gi.require_version('Pango', '1.0'); gi.require_version('PangoCairo', '1.0'); gi.require_version('Rsvg', '2.0')
from gi.repository import Pango, PangoCairo, Rsvg

FAMILY = 'VibeOS Roboto'

# ---------------------------------------------------------------- colours
class Palette:
    def __init__(self, theme):
        self.theme = theme
        self.p = json.load(open(os.path.join(TG, 'palette', 'tg-palette.json')))
    def __call__(self, key, mult=1.0):
        v = self.p[key][self.theme]
        if v is None:
            raise KeyError('palette key %s has no %s value (computed in Telegram)' % (key, self.theme))
        a, r, g, b = (int(v[i:i + 2], 16) / 255.0 for i in (1, 3, 5, 7))
        return (r, g, b, a * mult)

def rgba(hexstr, mult=1.0):
    h = hexstr.lstrip('#')
    if len(h) == 6:
        h = 'ff' + h
    a, r, g, b = (int(h[i:i + 2], 16) / 255.0 for i in (0, 2, 4, 6))
    return (r, g, b, a * mult)

# ---------------------------------------------------------------- icons
class Icons:
    """Telegram's icons as tg/tools/make-icons.py converted them: bitmap masks (tg/icons/mask, 3 px per dp),
    symbolic vectors (tg/icons/vector) and Lotties (tg/lottie, a frame through lottie2svg.py). All are drawn as
    masks in a colour, like Android's SRC_IN."""
    def __init__(self):
        self.cache = tempfile.mkdtemp(prefix='vg-ref-icons-')
        self.surf = {}
    def _find(self, name):
        for kind, path in (('png', os.path.join(TG, 'icons', 'mask', name + '.png')),
                           ('svg', os.path.join(TG, 'icons', 'vector', name + '.svg'))):
            if os.path.exists(path):
                return kind, path
        raise FileNotFoundError(name + ': not in tg/icons/manifest.tsv')
    def lottie(self, name, last):
        src = os.path.join(TG, 'lottie', name + '.json')
        out = os.path.join(self.cache, '%s-%s.svg' % (name, 'last' if last else '0'))
        if not os.path.exists(out):
            args = [sys.executable, '-I', os.path.join(HERE, 'lottie2svg.py'), src, out]
            subprocess.check_call(args + (['--last'] if last else []))
        return ('svg', out)
    def mask(self, name, size_dp, lottie=None):
        """The icon as an A8-like surface at 3 px per dp and its size in dp."""
        kind, path = self.lottie(name, lottie == 'last') if lottie else self._find(name)
        if kind == 'png':
            s = self.surf.get(path) or cairo.ImageSurface.create_from_png(path)
            self.surf[path] = s
            return s, s.get_width() / SCALE, s.get_height() / SCALE
        handle = Rsvg.Handle.new_from_file(path)
        px = int(round(size_dp * SCALE))
        s = cairo.ImageSurface(cairo.FORMAT_ARGB32, px, px)
        c2 = cairo.Context(s)
        vp = Rsvg.Rectangle(); vp.x = 0; vp.y = 0; vp.width = px; vp.height = px
        handle.render_document(c2, vp)
        return s, size_dp, size_dp
    def draw(self, cr, name, x, y, size_dp, colour, lottie=None):
        """Draw icon `name` centred in the size_dp square box at (x, y) dp, tinted."""
        s, w, h = self.mask(name, size_dp, lottie)
        cr.save()
        cr.translate(x + (size_dp - w) / 2, y + (size_dp - h) / 2)
        cr.scale(1 / SCALE, 1 / SCALE)
        cr.set_source_rgba(*colour)
        cr.mask_surface(s, 0, 0)
        cr.restore()

# ---------------------------------------------------------------- text
def layout(cr, text, size, weight=400, width=None, lines=1, ellipsize='end', align='left'):
    ly = PangoCairo.create_layout(cr)
    fo = cairo.FontOptions(); fo.set_hint_style(cairo.HINT_STYLE_NONE); fo.set_hint_metrics(cairo.HINT_METRICS_OFF)
    fo.set_antialias(cairo.ANTIALIAS_GRAY)
    PangoCairo.context_set_font_options(ly.get_context(), fo)
    fd = Pango.FontDescription.from_string(FAMILY)
    fd.set_absolute_size(size * Pango.SCALE)
    fd.set_weight(Pango.Weight(weight))
    ly.set_font_description(fd)
    ly.set_text(text, -1)
    if width is not None:
        ly.set_width(int(width * Pango.SCALE))
        ly.set_wrap(Pango.WrapMode.WORD_CHAR)
        if lines:
            ly.set_height(-lines)
            ly.set_ellipsize({'end': Pango.EllipsizeMode.END, 'middle': Pango.EllipsizeMode.MIDDLE}[ellipsize])
    if align == 'center':
        ly.set_alignment(Pango.Alignment.CENTER)
    return ly

def text_size(ly):
    ink, log = ly.get_extents()
    return log.width / Pango.SCALE, log.height / Pango.SCALE

def last_line_width(ly):
    n = ly.get_line_count()
    ink, log = ly.get_line_readonly(n - 1).get_extents()
    return log.width / Pango.SCALE

def draw_text(cr, ly, x, y, colour):
    """(x, y) = top-left of the layout box, like an Android StaticLayout drawn at (x, y)."""
    cr.save(); cr.move_to(x, y); cr.set_source_rgba(*colour); PangoCairo.show_layout(cr, ly); cr.restore()

# ---------------------------------------------------------------- shapes
def rrect(cr, x, y, w, h, r):
    if isinstance(r, (int, float)):
        r = (r, r, r, r)          # tl, tr, br, bl
    tl, tr, br, bl = (min(v, w / 2, h / 2) for v in r)
    cr.new_sub_path()
    cr.arc(x + w - tr, y + tr, tr, -math.pi / 2, 0)
    cr.arc(x + w - br, y + h - br, br, 0, math.pi / 2)
    cr.arc(x + bl, y + h - bl, bl, math.pi / 2, math.pi)
    cr.arc(x + tl, y + tl, tl, math.pi, 1.5 * math.pi)
    cr.close_path()

def fill(cr, colour):
    cr.set_source_rgba(*colour); cr.fill()

def avatar(cr, x, y, size, idx, initials, P, saved=False):
    """AvatarDrawable: vertical gradient keys_avatar_background[i] -> background2[i]; initials
    bold 18 dp x size/50, upper case, key_avatar_text."""
    names = ['Red', 'Orange', 'Violet', 'Green', 'Cyan', 'Blue', 'Pink']
    k1, k2 = ('avatar_backgroundSaved', 'avatar_background2Saved') if saved else \
             ('avatar_background' + names[idx % 7], 'avatar_background2' + names[idx % 7])
    g = cairo.LinearGradient(0, y, 0, y + size)
    g.add_color_stop_rgba(0, *P(k1)); g.add_color_stop_rgba(1, *P(k2))
    cr.arc(x + size / 2, y + size / 2, size / 2, 0, 2 * math.pi)
    cr.set_source(g); cr.fill()
    if saved:
        ICONS.draw(cr, 'chats_saved', x + (size - 28) / 2, y + (size - 28) / 2, 28, P('avatar_text'))
        return
    ly = layout(cr, initials.upper(), 18 * size / 50.0, 500)
    w, h = text_size(ly)
    draw_text(cr, ly, x + (size - w) / 2, y + (size - h) / 2, P('avatar_text'))

def glass(cr, x, y, w, h, r, tint, P):
    """blur3 glass with the "static" source (no blur; Telegram's own LiteMode look): tint over
    the screen colour, light rims 1 dp top / 0.667 dp bottom, 12.5 % shadow r 1 dp dy .333 dp
    (light only). Dark: rims 16 % / 8 % white, no shadow."""
    dark = P.theme == 'night'
    if not dark:
        for i, a in ((1.0, 0.05), (0.6, 0.06)):           # soft 1 dp shadow, 0.333 dp down
            rrect(cr, x - i * 0.5, y + 0.333 - i * 0.5 + 0.5, w + i, h + i, r + i / 2); fill(cr, (0, 0, 0, a))
    rrect(cr, x, y, w, h, r); fill(cr, tint)
    top, bot = ((1, 1, 1, 1), (1, 1, 1, 1)) if not dark else ((1, 1, 1, 0.157), (1, 1, 1, 0.078))
    for dy, wd, col in ((0, 1.0, top), (h, -0.667, bot)):   # crescents: shape minus its shifted copy
        cr.save()
        rrect(cr, x, y, w, h, r); cr.clip()
        cr.set_fill_rule(cairo.FILL_RULE_EVEN_ODD)
        rrect(cr, x, y, w, h, r); rrect(cr, x, y + wd, w, h, r)
        cr.set_source_rgba(*col); cr.fill()
        cr.restore()

# ---------------------------------------------------------------- chat list
def chat_list(cr, W, H, P, fx):
    white = P('windowBackgroundWhite')
    cr.rectangle(0, 0, W, H); fill(cr, white)
    rows = fx['chats']
    # rows: 70 dp + 1 px each, list top padding 104 dp (+45 with folder tabs: +50 - 5)
    y = 104 + (45 if fx.get('folders') else 0)
    for i, row in enumerate(rows):
        dialog_row(cr, 0, y, W, row, P, i)
        y += 70 + 1 / SCALE
        if y > H:
            break
    # header 56 dp, same paint as the screen (key_windowBackgroundWhite); list scrolls under it
    cr.rectangle(0, 0, W, 104 + (50 if fx.get('folders') else 0) - 4); fill(cr, white)
    title = layout(cr, fx['app_title'], 20, 500)          # replaces the "Telegram" wordmark
    tw, th = text_size(title)
    draw_text(cr, title, 22, (56 - th) / 2, P('telegram_color_dialogsLogo'))
    ICONS.draw(cr, 'ic_ab_other', W - 5 - 48 + 12, (56 - 24) / 2, 24, P('actionBarDefaultIcon'))
    # search pill: container 48 dp at AB bottom - 2, 7 dp margins, 4 dp padding -> 40 dp pill r 20
    sx, sy, sw = 7 + 4, 56 - 2 + 4, W - 22
    rrect(cr, sx, sy, sw, 40, 20); fill(cr, P('windowBackgroundWhiteBlackText', 0.07 if P.theme == 'night' else 0.05))
    ICONS.draw(cr, 'outline_search_1_24', sx + 12, sy + 8, 24, P('windowBackgroundWhiteBlackText', 0.6))
    hint = layout(cr, fx['search_hint'], 15)
    hw, hh = text_size(hint)
    draw_text(cr, hint, sx + 48, sy + (40 - hh) / 2, P('windowBackgroundWhiteBlackText', 0.5))
    if fx.get('folders'):
        folder_tabs(cr, W, 100, fx['folders'], P)
    # FAB 48 dp, 20 dp from the right, bottom = 64 + 14 dp above the window bottom
    fx_, fy = W - 20 - 48, H - 78 - 48
    cr.arc(fx_ + 24, fy + 24, 24, 0, 2 * math.pi); fill(cr, P('featuredStickers_addButton'))
    ICONS.draw(cr, 'filled_fab_compose_32', fx_ + 8, fy + 8, 32, P('chats_actionIcon'))
    bottom_tabs(cr, W, H, fx['tabs'], P)

def dialog_row(cr, x0, y0, W, row, P, i):
    avatar(cr, 11, y0 + 9, 52, row.get('colour', i), row.get('initials', row['name'][:1]), P, row.get('saved'))
    if row.get('online'):
        cr.arc(57, y0 + 53, 7, 0, 2 * math.pi); fill(cr, P('windowBackgroundWhite'))
        cr.arc(57, y0 + 53, 5, 0, 2 * math.pi); fill(cr, P('chats_onlineCircle'))
    unread, muted = row.get('unread', 0), row.get('muted')
    # time 12 dp, right edge W-15, top 16; pinned pill adds 24 dp with the pin icon
    tcol = P('chats_date') if not unread else (P('chats_date') if muted else P('telegram_color_text'))
    tl = layout(cr, row['time'], 12, 500 if unread else 400)
    tw, th = text_size(tl)
    pinned = row.get('pinned')
    timeW = tw + (24 if pinned else 0)
    timeLeft = W - 15 - timeW
    if pinned:
        rrect(cr, timeLeft, y0 + 16 + (th - 17) / 2, W - 13 - timeLeft, 17, 8.5)
        fill(cr, (tcol[0], tcol[1], tcol[2], 27 / 255.0))
        ICONS.draw(cr, 'msg_pin_mini', timeLeft + 4, y0 + 16 + (th - 14) / 2, 14,
                   P('telegram_color_text') if unread and not muted else P('chats_pinnedIcon'))
        draw_text(cr, tl, timeLeft + 20, y0 + 16, tcol)
    else:
        draw_text(cr, tl, timeLeft, y0 + 16, tcol)
    ticks = 0
    if row.get('out'):
        key = 'chats_sentReadCheck' if row.get('read') else 'chats_sentCheck'
        ICONS.draw(cr, 'list_halfcheck' if row.get('read') else 'list_check', timeLeft - 19, y0 + 17, 14, P(key))
        if row.get('read'):
            ICONS.draw(cr, 'list_check', timeLeft - 24.5, y0 + 17, 14, P(key))
        ticks = 14 + 5 + (6 if row.get('read') else 0)
    # name 16 dp Medium at x 76, top 14; width W - 76 - 22 - timeW - ticks - mute slot
    nameW = W - 76 - 22 - timeW - ticks - (18 if muted else 0)
    nl = layout(cr, row['name'], 16, 500, width=nameW - 12)
    draw_text(cr, nl, 76, y0 + 14, P('chats_name'))
    if muted:
        ICONS.draw(cr, 'list_mute', 76 + min(text_size(nl)[0], nameW) + 6 - 1, y0 + 17.5, 12, P('chats_muteIcon'))
    # badges on the preview line (top 38): counter pill 20.666 tall, right edge W-15.666
    right = W - 15.666
    if unread:
        cl = layout(cr, str(unread), 13, 500)
        cw, ch = text_size(cl)
        bw = max(8, cw) + 12.666
        rrect(cr, right - bw, y0 + 38, bw, 20.666, 10.333)
        fill(cr, P('chats_unreadCounterMuted') if muted else P('chats_unreadCounter'))
        draw_text(cr, cl, right - bw + (bw - cw) / 2, y0 + 38 + (20.666 - ch) / 2, P('chats_unreadCounterText'))
        right -= bw + 17 - 12.666 + 4.333 - 4.333   # next badge: counter width + 4.333 dp gap
        right = W - 15.666 - bw - 4.333
    if row.get('mention'):
        ICONS.draw(cr, 'filled_chatlist_mention', right - 20.666 + 10.333 - 12, y0 + 38 + 10.333 - 12, 24, P('chats_unreadCounter'))
        right -= 25
    # preview 15 dp at x 76, top 39; "Sender: " prefix in key_chats_nameMessage
    msgW = right - 76 - 4
    pv = row['preview']
    ly = layout(cr, pv, 15, width=msgW)
    attrs = Pango.AttrList()
    plen = 0
    if row.get('sender'):
        pre = row['sender'] + ': '
        ly.set_text(pre + pv, -1)
        plen = len(pre.encode())
        a = Pango.attr_foreground_new(*(int(c * 65535) for c in P('chats_nameMessage')[:3])); a.start_index = 0; a.end_index = plen
        attrs.insert(a)
    if row.get('media_label'):
        a = Pango.attr_foreground_new(*(int(c * 65535) for c in P('chats_actionMessage')[:3])); a.start_index = plen; a.end_index = 10 ** 6
        attrs.insert(a)
    ly.set_attributes(attrs)
    draw_text(cr, ly, 76, y0 + 39, P('chats_message'))

def folder_tabs(cr, W, top, folders, P):
    """FilterTabsView in a glass pill: container 4 dp side margins, 50 dp tall (7 + 36 + 7);
    glass radius 18 dp, padding 6.666 dp; tabs 14 dp Medium; selected pill 28 dp r 14 dp at
    12 % of key_actionBarTabLine; counters 17.333 dp pills, 11 dp Medium."""
    gx, gy = 4 + 6.666, top + 6.666
    tint = P('glass_targetMainTopPanel', 0.76)          # GUESS: the topPanelTabs preset tint
    base = P('windowBackgroundWhite')
    mixed = tuple(base[i] * (1 - tint[3]) + tint[i] * tint[3] for i in range(3)) + (1.0,)
    glass(cr, gx, gy, W - 2 * gx, 50 - 2 * 6.666, 18, mixed, P)
    avail = W - 8 - 23
    def widths(fs):
        return sum(max(16, text_size(layout(cr, f['name'], 14, 500))[0] +
                       ((max(7.333, text_size(layout(cr, str(f['count']), 11, 500))[0]) + 13) if f.get('count') else 0)) + 24
                   for f in fs)
    if widths(folders) > avail and folders and folders[0]['name'] == 'All Chats':
        folders = [dict(folders[0], name='All')] + folders[1:]     # FilterAllChatsShort
    tabs = []
    for f in folders:
        tl = layout(cr, f['name'], 14, 500)
        tw, th = text_size(tl)
        cw = 0
        if f.get('count'):
            cl = layout(cr, str(f['count']), 11, 500)
            cw = max(7.333, text_size(cl)[0]) + 10 + 5 - 2
        tabs.append([tl, tw, th, cw, f])
    total = sum(max(16, t[1] + t[3]) + 24 for t in tabs)
    add = max(0, (avail - total) / len(tabs))
    x = 4 + 11.5
    ty = top + 7
    cr.save()
    rrect(cr, 4 + 9, top + 9 - 2.5, W - 26, 50 - 18 + 5, 16); cr.clip()
    for tl, tw, th, cw, f in tabs:
        content = max(16, tw + cw)
        w = content + 24 + add
        if f.get('selected'):
            rrect(cr, x + 12 + add / 2 - 12.5 - add / 2, ty + 18 - 14, content + 25 + add, 28, 14)
            fill(cr, P('actionBarTabLine', 31 / 255.0))
        col = P('actionBarTabActiveText') if f.get('selected') else P('actionBarTabUnactiveText')
        tx = x + (w - (tw + cw)) / 2
        draw_text(cr, tl, tx, ty + (36 - th) / 2 + 1 / SCALE, col)
        if f.get('count'):
            cl = layout(cr, str(f['count']), 11, 500)
            ccw, cch = text_size(cl)
            pw = max(7.333, ccw) + 10
            px = tx + tw + 5
            rrect(cr, px, ty + (36 - 17.333) / 2, pw, 17.333, 8.666)
            fill(cr, col)                                   # no tabUnread keys in Blue/Dark Blue
            draw_text(cr, cl, px + (pw - ccw) / 2, ty + (36 - 17.333) / 2 + (17.333 - cch) / 2, P('windowBackgroundWhite'))
        x += w
    cr.restore()

def tab_widths(cr, tabs, max_tabs):
    """MainTabsLayout.onMeasure: three passes (text 12/12/10, paddings 16/8/4), then the spare width up to
    min(320, max) spread by weight, widths rounded to the pixel."""
    for size, pad in ((12, 16), (12, 8), (10, 4)):
        texts = [text_size(layout(cr, t['label'], size, 800 if t.get('selected') else 500))[0] for t in tabs]
        if sum(tw + 2 * pad for tw in texts) <= max_tabs or size == 10:
            break
    eq = max_tabs / max(1, len(tabs)) - pad * 2
    widths = [tw + 2 * pad for tw in texts]
    weights = [0 if w > eq + pad * 2 else 1 for w in widths] or [1]
    if sum(weights) == 0:
        weights = [1] * len(tabs)
    total, least = sum(widths), min(320, max_tabs)
    if total > max_tabs:
        widths = [w * max_tabs / total for w in widths]
    elif total < least:
        widths = [w + (least - total) / sum(weights) * k for w, k in zip(widths, weights)]
    return [round(w * SCALE) / SCALE for w in widths], size

def bottom_tabs(cr, W, H, tabs, P):
    """MainTabsLayout: 72 dp tall, 12 dp padding, max 344 dp wide, glass r 28 padding 7.666;
    icon 24 dp at top 4, label 12 dp Medium (ExtraBold selected) at 28.33; selected pill 9 %;
    the screen's colour fading in under it over 60 dp (vg-tg-tabs.c)."""
    by = H - 72
    c = P('windowBackgroundWhite')
    g = cairo.LinearGradient(0, by, 0, by + 60)   # GUESS: BlurredBackgroundWithFadeDrawable is not in the checkout
    g.add_color_stop_rgba(0, c[0], c[1], c[2], 0); g.add_color_stop_rgba(1, c[0], c[1], c[2], 1)
    cr.rectangle(0, by, W, 60); cr.set_source(g); cr.fill()
    cr.rectangle(0, by + 60, W, 12); fill(cr, c)
    widths, size = tab_widths(cr, tabs, min(344, W) - 24)
    bw = sum(widths) + 24
    bx = round((W - bw) / 2 * SCALE) / SCALE
    tint = P('glass_targetMainTabs', 0.76)               # GUESS: the mainTabs preset tint
    base = P('windowBackgroundWhite')
    mixed = tuple(base[i] * (1 - tint[3]) + tint[i] * tint[3] for i in range(3)) + (1.0,)
    glass(cr, bx + 7.666, by + 7.666, bw - 15.333, 72 - 15.333, 28, mixed, P)
    tx = bx + 12
    for t, cw in zip(tabs, widths):
        sel = t.get('selected')
        if sel:
            rrect(cr, tx, by + 12, cw, 48, min(cw, 48) / 2); fill(cr, P('glass_tabSelected', 0.09))
        icol = P('glass_tabSelected') if sel else P('glass_tabUnselected')
        pcx, pcy = tx + cw / 2 + 11, by + 12 + 10
        if t.get('count'):
            cl = layout(cr, '{:,}'.format(t['count']), 10, 500)
            ccw, cch = text_size(cl)
            pw = max(16, ccw + 8)
        # the icon in a layer of its own, the counter's ring cleared from it (GlassTabView's PAINT_CLEAR)
        cr.push_group()
        ICONS.draw(cr, t['icon'], tx + (cw - 24) / 2, by + 12 + 4, 24, icol, lottie='last' if sel else '0')
        if t.get('count'):
            cr.set_operator(cairo.OPERATOR_CLEAR)
            rrect(cr, pcx - pw / 2 - 1.33, pcy - 8 - 1.33, pw + 2.66, 16 + 2.66, 9.333); cr.fill()
            cr.set_operator(cairo.OPERATOR_OVER)
        cr.pop_group_to_source(); cr.paint()
        ll = layout(cr, t['label'], size, 800 if sel else 500)
        lw, lh = text_size(ll)
        draw_text(cr, ll, tx + (cw - lw) / 2, by + 12 + 28.33, P('glass_tabSelectedText') if sel else P('glass_tabUnselected'))
        if t.get('count'):
            rrect(cr, pcx - pw / 2, pcy - 8, pw, 16, 8); fill(cr, P('telegram_color'))
            draw_text(cr, cl, pcx - ccw / 2, pcy - cch / 2, (1, 1, 1, 1))
        tx += cw

def tabs_only(cr, W, H, P, fx):
    """The bottom tab bar on the empty screen colour: what tg/tests/tg-demo draws."""
    cr.rectangle(0, 0, W, H); fill(cr, P('windowBackgroundWhite'))
    bottom_tabs(cr, W, H, fx['tabs'], P)

# ---------------------------------------------------------------- chat screen
def wallpaper(cr, W, H, P):
    if P.theme == 'night':
        cr.rectangle(0, 0, W, H); fill(cr, P('chat_wallpaper'))   # GUESS: Dark Blue's wallpaper kept plain
        return
    # MotionBackgroundDrawable 0xdbddbb, 0x6ba587, 0xd5d88d, 0x88b884 at its first position
    # (GUESS: the gradient points are in native code, not in the checkout), + default_pattern.svg
    cols = [rgba('dbddbb'), rgba('6ba587'), rgba('d5d88d'), rgba('88b884')]
    pts = [(0.80, 0.10), (0.35, 0.25), (0.20, 0.90), (0.65, 0.75)]
    gw, gh = 60, int(60 * H / W)
    s = cairo.ImageSurface(cairo.FORMAT_RGB24, gw, gh)
    data = s.get_data(); stride = s.get_stride()
    for yy in range(gh):
        for xx in range(gw):
            u, v = xx / (gw - 1.0), yy / (gh - 1.0)
            ws = [1.0 / max(1e-4, (u - px) ** 2 + (v - py) ** 2) ** 1.5 for px, py in pts]
            t = sum(ws)
            r, g, b = (sum(cols[k][c] * ws[k] for k in range(4)) / t for c in range(3))
            o = yy * stride + xx * 4
            data[o:o + 4] = bytes((int(b * 255), int(g * 255), int(r * 255), 255))
    s.mark_dirty()
    cr.save(); cr.scale(W / gw, H / gh); cr.set_source_surface(s, 0, 0)
    cr.get_source().set_filter(cairo.FILTER_BILINEAR); cr.paint(); cr.restore()
    pat = os.path.join(TG, 'wallpaper', 'default_pattern.svg')
    h = Rsvg.Handle.new_from_file(pat)
    cr.save()
    cr.push_group()
    sc = max(W / 1440.0, H / 2960.0)                       # centre-crop like the wallpaper
    vp = Rsvg.Rectangle(); vp.x = (W - 1440 * sc) / 2; vp.y = (H - 2960 * sc) / 2; vp.width = 1440 * sc; vp.height = 2960 * sc
    h.render_document(cr, vp)
    cr.pop_group_to_source()
    cr.set_operator(cairo.OPERATOR_SOFT_LIGHT)
    cr.paint_with_alpha(0.34)
    cr.restore()

def bubble_path(cr, l, t, r, b, out, tail, top_near, bottom_near, rad=17):
    """MessageDrawable: rad = bubbleRadius (17), near corners 6 dp on the tail side; the tail
    is an 8 dp strip, tip 5.4 dp outside the body at its bottom, concave curve (oval 13 x 20)."""
    near = 6
    rad = min(rad, (b - t) / 2)
    if not out:                                            # mirror for incoming
        cr.save(); cr.translate(l + r, 0); cr.scale(-1, 1)
    tl, bl = rad, rad
    tr = near if top_near else rad
    br = near if bottom_near else rad
    cr.new_path()
    cr.move_to(l + tl, t)
    cr.arc(r - tr, t + tr, tr, -math.pi / 2, 0)
    if tail:
        cr.line_to(r, b - 11)
        cr.save(); cr.translate(r + 6.5, b - 11); cr.scale(6.5, 10)
        cr.arc_negative(0, 0, 1, math.pi, math.radians(97))
        cr.restore()
        cr.line_to(r + 5.4, b)
    else:
        cr.arc(r - br, b - br, br, 0, math.pi / 2)
    cr.arc(l + bl, b - bl, bl, math.pi / 2, math.pi)
    cr.arc(l + tl, t + tl, tl, math.pi, 1.5 * math.pi)
    cr.close_path()
    if not out:
        cr.restore()

def chat_screen(cr, W, H, P, fx):
    wallpaper(cr, W, H, P)
    island_h, island_bottom = 44, 9                        # GUESS: INPUT_BUBBLE_BOTTOM = 9
    y = H - island_bottom - island_h - 16 + 4              # list bottom padding 16 dp (9 + 7)
    msgs = fx['messages']
    maxw = W - 80
    items = []
    for i, m in enumerate(msgs):
        prev = msgs[i - 1] if i else None
        nxt = msgs[i + 1] if i + 1 < len(msgs) else None
        same = lambda a, b: a and b and 'date' not in a and 'date' not in b and a['out'] == b['out']
        m = dict(m); m['top_near'] = same(prev, m); m['bottom_near'] = same(m, nxt)
        items.append(m)
    # lay out bottom-up
    for m in reversed(items):
        if 'date' in m:
            ly = layout(cr, m['date'], 14, 500)
            w, h = text_size(ly)
            cellh = h + 14
            y -= cellh
            pw, ph = w + 16, h + 6
            rrect(cr, (W - pw) / 2, y + 4, pw, ph, 11)
            fill(cr, P('chat_serviceBackground') if P.theme == 'night' else (0.33, 0.43, 0.30, 0.45))  # GUESS day: computed from the wallpaper
            draw_text(cr, ly, (W - w) / 2, y + 7, P('chat_serviceText'))
            continue
        out = m['out']
        ly = layout(cr, m['text'], 16, width=maxw, lines=0)
        tw, th = text_size(ly)
        tl = layout(cr, m['time'], 12)
        timeW, timeH = text_size(tl)
        last = last_line_width(ly)
        timeMore = timeW + 6 + (20.5 if out else 4)
        if maxw - last >= timeMore and ly.get_line_count() >= 1:
            bgw = max(tw + 4, last + timeMore + 4 - 4) + 31
            newline = 0
        else:
            bgw = max(tw + 4, timeW + (17 if out else 0)) + 31
            newline = 14
        cellh = th + 19.5 - 2 - (1 if m['top_near'] else 0) - (1 if m['bottom_near'] else 0) + newline
        y -= cellh
        top = y + (1 if m['top_near'] else 3)
        bot = y + cellh - (1 if m['bottom_near'] else 4)
        if out:
            r_ = W - 11; l_ = W - bgw + 2
        else:
            l_ = 11; r_ = bgw - 2
        tail = not m['bottom_near']
        shadow = P('chat_outBubbleShadow' if out else 'chat_inBubbleShadow')
        cr.save(); cr.translate(0, 1 / SCALE)
        bubble_path(cr, l_, top, r_, bot, out, tail, m['top_near'], m['bottom_near'])
        cr.set_source_rgba(shadow[0], shadow[1], shadow[2], 0.16 if P.theme == 'day' else shadow[3]); cr.fill()
        cr.restore()
        bubble_path(cr, l_, top, r_, bot, out, tail, m['top_near'], m['bottom_near'])
        if out and P.theme == 'night':
            # Dark Blue: out bubbles are the 4-stop motion gradient over the screen (GUESS: vertical)
            g = cairo.LinearGradient(0, 0, 0, H)
            for k, c in enumerate(('258DE5', '4272DF', '8146D7', '9F3EAA')):
                g.add_color_stop_rgba(k / 3.0, *rgba(c))
            cr.set_source(g); cr.fill()
        else:
            fill(cr, P('chat_outBubble' if out else 'chat_inBubble'))
        draw_text(cr, ly, l_ + 11, y + 8, P('chat_messageTextOut' if out else 'chat_messageTextIn'))
        ty = y + cellh - (7.5 if (m['top_near'] or m['bottom_near']) else 6.5) - timeH
        if out:
            tx = W - timeW - 38.5
            draw_text(cr, tl, tx, ty, P('chat_outTimeText'))
            ck = P('chat_outSentCheckRead' if m.get('read') else 'chat_outSentCheck')
            cb = y + cellh - (9 if (m['top_near'] or m['bottom_near']) else 8)
            if m.get('read'):
                ICONS.draw(cr, 'msg_check_s', W - 22.5 - 12, cb - 12, 12, ck)
                ICONS.draw(cr, 'msg_halfcheck', W - 18 - 12, cb - 12, 12, ck)
            else:
                ICONS.draw(cr, 'msg_check_s', W - 18.5 - 12, cb - 12, 12, ck)
        else:
            tx = r_ - 11 - timeW
            draw_text(cr, tl, tx, ty, P('chat_inTimeText'))
    header(cr, W, P, fx['peer'])
    input_island(cr, W, H, P, fx)

def header(cr, W, P, peer):
    """Three 46 dp glass pills (padding 6 dp): back 0..58, ⋮ W-58..W, title between."""
    col = P('chat_messagePanelBackground')               # static source, alpha 255 (no blur)
    glass(cr, 6, 5, 46, 46, 23, col, P)
    glass(cr, W - 52, 5, 46, 46, 23, col, P)
    glass(cr, 58 + 6 - 6, 5, W - 58 - 58 + 0, 46, 23, col, P)   # GUESS: title pill spans back..menu
    ic = P('actionBarDefaultIcon')
    # BackDrawable: 24 dp, 2 dp round strokes, shaft -6.75..+8 dp, arms ~7 dp
    cx, cy = 29 + 2 / 3.0, 28
    cr.set_line_width(2); cr.set_line_cap(cairo.LINE_CAP_ROUND); cr.set_line_join(cairo.LINE_JOIN_ROUND)
    cr.set_source_rgba(*ic)
    cr.move_to(cx + 8 - 0.66, cy); cr.line_to(cx - 6.75 - 0.66, cy); cr.stroke()
    cr.move_to(cx - 6.75 - 0.66 + 7, cy - 7); cr.line_to(cx - 6.75 - 0.66, cy); cr.line_to(cx - 6.75 - 0.66 + 7, cy + 7); cr.stroke()
    ICONS.draw(cr, 'ic_ab_other', W - 29 - 12, 28 - 12, 24, ic)
    ax = 52 + 1 + 8
    avatar(cr, ax, 6 + 1, 42, peer.get('colour', 5), peer['initials'], P)
    nl = layout(cr, peer['name'], 17.5, 500, width=W - 70 - ax)
    draw_text(cr, nl, 52 + 8 + 49.66, 6 + 1.66 + 4, P('actionBarDefaultTitle'))
    sl = layout(cr, peer['status'], 13.5)
    draw_text(cr, sl, 52 + 8 + 49.66, 6 + 23.66 + 4, P('chat_status') if peer.get('online') else P('actionBarDefaultSubtitle'))

def input_island(cr, W, H, P, fx):
    """Input island: 7 dp margins, 44 dp tall (GUESS: one pill, radius 22, 9 dp from the bottom;
    ChatInputViewsContainer is not in the checkout). Emoji 44 dp at left 2, text 18 dp at 52,
    attach 44 dp, mic/send 44 dp at the right."""
    x, y, w, h = 7, H - 9 - 44, W - 14, 44
    glass(cr, x, y, w, h, 22, P('chat_messagePanelBackground'), P)
    ic = P('glass_defaultIcon')
    ICONS.draw(cr, 'input_smile', x + 2 + 10, y + 10, 24, ic)
    hint = layout(cr, fx['input_hint'], 18)
    hw, hh = text_size(hint)
    draw_text(cr, hint, x + 52, y + 9 + (44 - 19 - hh) / 2 + 0.5, P('chat_messagePanelHint'))
    ICONS.draw(cr, 'msg_input_attach2', x + w - 44 - 44 + 10, y + 10, 24, ic)
    ICONS.draw(cr, 'input_mic', x + w - 44 + 10, y + 10, 24, ic)

# ---------------------------------------------------------------- main
DEFAULT_FIXTURE = {
    'app_title': 'VibeGram', 'search_hint': 'Search Chats', 'input_hint': 'Message',
    'folders': [{'name': 'All Chats', 'count': 17, 'selected': True}, {'name': 'Personal'},
                {'name': 'Groups', 'count': 14}, {'name': 'News', 'count': 1}],
    'tabs': [{'label': 'Chats', 'icon': 'tab_chats', 'selected': True, 'count': 17},
             {'label': 'Contacts', 'icon': 'tab_contacts'},
             {'label': 'Settings', 'icon': 'tab_settings'},
             {'label': 'Profile', 'icon': 'tab_contacts'}],
    'chats': [
        {'name': 'Anna Weber', 'initials': 'AW', 'colour': 1, 'preview': 'See you at 7 then!', 'time': '18:42', 'unread': 2, 'online': True, 'pinned': True},
        {'name': 'Saved Messages', 'saved': True, 'preview': 'notes.pdf', 'time': '18:20', 'pinned': True, 'media_label': True},
        {'name': 'Family', 'initials': 'F', 'colour': 3, 'sender': 'Mum', 'preview': 'Who is bringing the cake?', 'time': '18:10', 'unread': 14, 'muted': True},
        {'name': 'VibeOS News', 'initials': 'VN', 'colour': 5, 'preview': 'New release: Racer, Podcasts and more', 'time': '17:55', 'unread': 1},
        {'name': 'Max Müller', 'initials': 'MM', 'colour': 0, 'preview': 'You: Sounds good, thanks!', 'time': '16:20', 'out': True, 'read': True},
        {'name': 'Book Club', 'initials': 'BC', 'colour': 6, 'sender': 'Tom', 'preview': 'Chapter five tonight?', 'time': 'Sun', 'unread': 3, 'mention': True},
        {'name': 'Lena Fischer', 'initials': 'LF', 'colour': 2, 'preview': 'Photo', 'media_label': True, 'time': 'Sat', 'out': True},
        {'name': 'Paul Schmidt', 'initials': 'PS', 'colour': 4, 'preview': 'Voice message', 'media_label': True, 'time': 'Fri'},
        {'name': 'Running Team', 'initials': 'RT', 'colour': 1, 'sender': 'Jonas', 'preview': 'Sunday 9:00 at the park', 'time': '12/19', 'muted': True},
        {'name': 'Clara', 'initials': 'C', 'colour': 5, 'preview': 'Happy birthday!', 'time': '12/18'},
    ],
    'peer': {'name': 'Anna Weber', 'initials': 'AW', 'colour': 1, 'status': 'online', 'online': True},
    'messages': [
        {'date': 'December 22'},
        {'out': False, 'text': 'Hi! Are we still on for dinner tomorrow?', 'time': '18:30'},
        {'out': True, 'text': 'Yes, of course', 'time': '18:31', 'read': True},
        {'out': True, 'text': 'I booked a table at the new Italian place near the river.', 'time': '18:31', 'read': True},
        {'date': 'December 23'},
        {'out': False, 'text': 'Great, thank you!', 'time': '18:41'},
        {'out': False, 'text': 'See you at 7 then!', 'time': '18:42'},
        {'out': True, 'text': 'See you!', 'time': '18:43'},
    ],
}

def main():
    a = sys.argv[1:]
    if not a or a[0].startswith('-'):
        sys.exit(__doc__)
    outdir = a[0]
    opt = lambda k, d: a[a.index(k) + 1] if k in a else d
    W, H = float(opt('--width', 360)), float(opt('--height', 760))
    themes = {'both': ['day', 'night']}.get(opt('--theme', 'both'), [opt('--theme', 'both')])
    fx = json.load(open(opt('--fixture', ''))) if '--fixture' in a else DEFAULT_FIXTURE
    global ICONS
    ICONS = Icons()
    os.makedirs(outdir, exist_ok=True)
    for theme in themes:
        P = Palette(theme)
        scenes = {'chatlist': chat_list, 'chat': chat_screen, 'tabs': tabs_only}
        for name in opt('--scene', 'chatlist,chat,tabs').split(','):
            fn = scenes[name]
            s = cairo.ImageSurface(cairo.FORMAT_ARGB32, int(W * SCALE), int(H * SCALE))
            cr = cairo.Context(s); cr.scale(SCALE, SCALE)
            fn(cr, W, H, P, fx)
            path = os.path.join(outdir, 'ref-%s-%s.png' % (name, theme))
            s.write_to_png(path)
            print(path)

if __name__ == '__main__':
    main()
