#!/usr/bin/env python3
"""Render one frame of a shape-layer Lottie JSON (Telegram's res/raw/*.json) as a static SVG.

Supports what Telegram's icon Lotties use: shape layers (ty 4) and null layers (ty 3)
with parenting, layer and group transforms (a, p, s, r, o), paths (sh), ellipses (el),
rectangles (rc), fills (fl) and strokes (st). Keyframed values are read at the frame
asked for (hold/linear between keyframes; easing curves are ignored, so the end frames
are exact and in-between frames are approximate). Trim paths, mattes, masks, repeaters
and expressions are not supported: the script says so on stderr.

Usage: python3 -I lottie2svg.py in.json out.svg [--frame N|--last] [--size DP] [--symbolic]
  --last      the last frame (Telegram plays tab icons forward when a tab is selected)
  --size DP   the SVG's width/height attribute (default: the Lottie's w/h)
  --symbolic  recolour every fill/stroke to #2e3436 (GTK symbolic icon convention)
"""
import json, math, sys

def warn(msg):
    sys.stderr.write('lottie2svg: ' + msg + '\n')

def val(prop, t):
    """Value of an animatable property at frame t."""
    if prop is None:
        return None
    if not isinstance(prop, dict):
        return prop
    k = prop.get('k')
    if not prop.get('a'):
        return k
    kfs = k
    if not kfs:
        return None
    if t <= kfs[0]['t']:
        return kfs[0].get('s')
    for i, kf in enumerate(kfs):
        nxt = kfs[i + 1] if i + 1 < len(kfs) else None
        s = kf.get('s')
        if nxt is None:
            return s if s is not None else kfs[i - 1].get('e')
        if kf['t'] <= t < nxt['t']:
            e = kf.get('e', nxt.get('s'))
            if kf.get('h') or e is None or s is None:
                return s
            f = (t - kf['t']) / float(nxt['t'] - kf['t'])
            return lerp(s, e, f)
    return kfs[-1].get('s')

def lerp(a, b, f):
    if isinstance(a, list):
        if a and isinstance(a[0], dict):          # bezier shape
            out = []
            for x, y in zip(a, b):
                out.append({kk: [[p + (q - p) * f for p, q in zip(u, v)] for u, v in zip(x[kk], y[kk])]
                            if kk in ('v', 'i', 'o') else x[kk] for kk in x})
            return out
        return [p + (q - p) * f for p, q in zip(a, b)]
    return a + (b - a) * f

def first(v):
    return v[0] if isinstance(v, list) else v

def mat_mul(m, n):
    a, b, c, d, e, f = m
    A, B, C, D, E, F = n
    return (a * A + c * B, b * A + d * B, a * C + c * D, b * C + d * D, a * E + c * F + e, b * E + d * F + f)

def transform(ks, t):
    """Lottie transform -> (matrix, opacity)."""
    if not ks:
        return (1, 0, 0, 1, 0, 0), 1.0
    a = val(ks.get('a'), t) or [0, 0]
    if 'p' in ks and isinstance(ks['p'], dict) and ks['p'].get('s'):   # split position
        p = [first(val(ks['p'].get('x'), t)), first(val(ks['p'].get('y'), t))]
    else:
        p = val(ks.get('p'), t) or [0, 0]
    s = val(ks.get('s'), t) or [100, 100]
    r = first(val(ks.get('r'), t) or 0)
    o = first(val(ks.get('o'), t))
    o = 1.0 if o is None else o / 100.0
    rad = math.radians(r)
    cs, sn = math.cos(rad), math.sin(rad)
    sx, sy = s[0] / 100.0, s[1] / 100.0
    # translate(p) * rotate(r) * scale(s) * translate(-a)
    m = (1, 0, 0, 1, p[0], p[1])
    m = mat_mul(m, (cs, sn, -sn, cs, 0, 0))
    m = mat_mul(m, (sx, 0, 0, sy, 0, 0))
    m = mat_mul(m, (1, 0, 0, 1, -a[0], -a[1]))
    return m, o

def mstr(m):
    return 'matrix(%s)' % ' '.join('%.4f' % x for x in m)

def path_d(shape):
    v, i, o = shape['v'], shape['i'], shape['o']
    if not v:
        return ''
    d = ['M%.3f %.3f' % tuple(v[0][:2])]
    n = len(v)
    for k in range(1, n + (1 if shape.get('c') else 0)):
        p0, p1 = v[(k - 1) % n], v[k % n]
        c1 = (p0[0] + o[(k - 1) % n][0], p0[1] + o[(k - 1) % n][1])
        c2 = (p1[0] + i[k % n][0], p1[1] + i[k % n][1])
        d.append('C%.3f %.3f %.3f %.3f %.3f %.3f' % (c1[0], c1[1], c2[0], c2[1], p1[0], p1[1]))
    if shape.get('c'):
        d.append('Z')
    return ''.join(d)

def colour(c, symbolic):
    if symbolic:
        return '#2e3436'
    return '#%02x%02x%02x' % tuple(max(0, min(255, int(round(x * 255)))) for x in c[:3])

def shapes_svg(items, t, symbolic, ind):
    """A group's items: geometry is painted by the fills/strokes of the same group (and above)."""
    geoms, paths, paints, subs, tr = [], [], [], [], None
    for it in items:
        ty = it.get('ty')
        if it.get('hd'):
            continue
        if ty == 'sh':
            sh = val(it['ks'], t)
            if isinstance(sh, list):
                sh = sh[0]
            paths.append(path_d(sh))   # one <path>: holes come from the winding of its subpaths
        elif ty == 'el':
            p, s = val(it['p'], t), val(it['s'], t)
            geoms.append('<ellipse cx="%.3f" cy="%.3f" rx="%.3f" ry="%.3f"/>' % (p[0], p[1], s[0] / 2, s[1] / 2))
        elif ty == 'rc':
            p, s, r = val(it['p'], t), val(it['s'], t), first(val(it.get('r'), t) or 0)
            geoms.append('<rect x="%.3f" y="%.3f" width="%.3f" height="%.3f" rx="%.3f"/>' % (
                p[0] - s[0] / 2, p[1] - s[1] / 2, s[0], s[1], r))
        elif ty in ('fl', 'st'):
            paints.append(it)
        elif ty == 'gr':
            subs.append(it)
        elif ty == 'tr':
            tr = it
        elif ty in ('tm', 'rp', 'mm', 'rd', 'gf', 'gs'):
            warn('unsupported shape item %s (%s) ignored' % (ty, it.get('nm')))
    if paths:
        geoms.insert(0, '<path d="%s"/>' % ''.join(paths))
    out = []
    m, op = transform(tr, t) if tr else ((1, 0, 0, 1, 0, 0), 1.0)
    out.append('%s<g transform="%s" opacity="%.3f">' % (' ' * ind, mstr(m), op))
    for g in subs:
        out.extend(shapes_svg(g['it'], t, symbolic, ind + 1))
    if geoms:
        for p in reversed(paints):   # Lottie: later items paint below earlier ones
            o = first(val(p['o'], t)) / 100.0
            col = colour(val(p['c'], t), symbolic)
            if p['ty'] == 'fl':
                rule = 'evenodd' if p.get('r') == 2 else 'nonzero'
                attr = 'fill="%s" fill-opacity="%.3f" fill-rule="%s" stroke="none"' % (col, o, rule)
            else:
                w = first(val(p['w'], t))
                cap = {1: 'butt', 2: 'round', 3: 'square'}.get(p.get('lc'), 'round')
                join = {1: 'miter', 2: 'round', 3: 'bevel'}.get(p.get('lj'), 'round')
                attr = 'fill="none" stroke="%s" stroke-opacity="%.3f" stroke-width="%.3f" stroke-linecap="%s" stroke-linejoin="%s"' % (
                    col, o, w, cap, join)
            out.append('%s <g %s>%s</g>' % (' ' * ind, attr, ''.join(geoms)))
    out.append('%s</g>' % (' ' * ind))
    return out

def main():
    args = sys.argv[1:]
    if len(args) < 2:
        sys.exit(__doc__)
    src, dst = args[0], args[1]
    d = json.load(open(src))
    frame = d.get('ip', 0)
    if '--last' in args:
        frame = d.get('op', 1) - 1
    if '--frame' in args:
        frame = float(args[args.index('--frame') + 1])
    size = args[args.index('--size') + 1] if '--size' in args else None
    symbolic = '--symbolic' in args
    if d.get('assets'):
        warn('precomp assets present: only top-level layers are drawn')
    layers = {L.get('ind'): L for L in d['layers']}

    def world(L):
        m, o = transform(L.get('ks'), frame)
        par = L.get('parent')
        while par is not None and par in layers:
            P = layers[par]
            pm, _ = transform(P.get('ks'), frame)
            m = mat_mul(pm, m)
            par = P.get('parent')
        return m, o

    body = []
    for L in reversed(d['layers']):          # first layer is on top
        if L.get('ty') != 4 or L.get('hd'):
            continue
        if not (L.get('ip', -1e9) <= frame < L.get('op', 1e9)):
            continue
        if L.get('tt') or L.get('masksProperties') or L.get('td'):
            warn('layer %r uses a matte or mask: drawn without it' % L.get('nm'))
        m, o = world(L)
        body.append('<g transform="%s" opacity="%.3f">' % (mstr(m), o))
        body.extend(shapes_svg(L.get('shapes', []), frame, symbolic, 1))
        body.append('</g>')
    w, h = d.get('w', 512), d.get('h', 512)
    sz = ' width="%s" height="%s"' % (size, size) if size else ' width="%d" height="%d"' % (w, h)
    svg = ('<?xml version="1.0" encoding="UTF-8"?>\n'
           '<svg xmlns="http://www.w3.org/2000/svg"%s viewBox="0 0 %d %d">\n%s\n</svg>\n') % (sz, w, h, '\n'.join(body))
    open(dst, 'w').write(svg)

if __name__ == '__main__':
    main()
