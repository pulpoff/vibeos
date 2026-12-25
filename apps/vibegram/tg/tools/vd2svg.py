#!/usr/bin/env python3
"""Convert an Android VectorDrawable XML (Telegram Android res/drawable/*.xml) to a plain SVG.

Usage: python3 -I vd2svg.py in.xml out.svg [--symbolic]
  --symbolic  every fill/stroke colour becomes #2e3436 (GTK's symbolic recolouring then tints it),
              keeping alpha; otherwise colours are kept (@color/ and ?attr references become #000000).
Handles <vector>, <group> (translate/scale/rotate with pivot), <path> (fill, stroke, fillType, alphas),
<clip-path>. Not handled: gradients (<aapt:attr>), trimPath*, animated-vector (reported on stderr).
"""
import sys
import xml.etree.ElementTree as ET

A = '{http://schemas.android.com/apk/res/android}'


def num(v, default=0.0):
    if v is None:
        return default
    v = v.strip()
    for unit in ('dp', 'dip', 'px', 'sp'):
        if v.endswith(unit):
            v = v[:-len(unit)]
    return float(v)


def colour(v, symbolic):
    """Android #RGB/#ARGB/#RRGGBB/#AARRGGBB -> (svg colour, opacity)."""
    if v is None:
        return None, 1.0
    if not v.startswith('#'):
        return ('#2e3436' if symbolic else '#000000'), 1.0
    h = v[1:]
    if len(h) in (3, 4):
        h = ''.join(c * 2 for c in h)
    a = 1.0
    if len(h) == 8:
        a, h = int(h[:2], 16) / 255.0, h[2:]
    if a == 0:
        return 'none', 1.0
    return ('#2e3436' if symbolic else '#' + h.lower()), a


def esc(s):
    return s.replace('&', '&amp;').replace('"', '&quot;').replace('<', '&lt;')


def convert(src, symbolic=False):
    root = ET.parse(src).getroot()
    if root.tag != 'vector':
        raise SystemExit(f'{src}: <{root.tag}> is not a <vector>')
    w, h = num(root.get(A + 'width')), num(root.get(A + 'height'))
    vw, vh = num(root.get(A + 'viewportWidth'), w), num(root.get(A + 'viewportHeight'), h)
    root_alpha = num(root.get(A + 'alpha'), 1.0)
    out, clip_id = [], [0]
    defs = []

    def walk(node, depth):
        pad = '  ' * depth
        for child in node:
            tag = child.tag.split('}')[-1]
            if tag == 'group':
                tx, ty = num(child.get(A + 'translateX')), num(child.get(A + 'translateY'))
                sx, sy = num(child.get(A + 'scaleX'), 1.0), num(child.get(A + 'scaleY'), 1.0)
                rot = num(child.get(A + 'rotation'))
                px, py = num(child.get(A + 'pivotX')), num(child.get(A + 'pivotY'))
                # Android: T(translate + pivot) * R * S * T(-pivot)
                t = f'translate({tx + px:g} {ty + py:g}) rotate({rot:g}) scale({sx:g} {sy:g}) translate({-px:g} {-py:g})'
                out.append(f'{pad}<g transform="{t}">')
                walk(child, depth + 1)
                out.append(f'{pad}</g>')
            elif tag == 'clip-path':
                clip_id[0] += 1
                cid = f'c{clip_id[0]}'
                defs.append(f'<clipPath id="{cid}"><path d="{esc(child.get(A + "pathData", ""))}"/></clipPath>')
                out.append(f'{pad}<g clip-path="url(#{cid})">')
                # Android clips the following siblings: wrap the rest of this node's children
                rest = list(node)[list(node).index(child) + 1:]
                fake = ET.Element('g')
                fake.extend(rest)
                walk(fake, depth + 1)
                out.append(f'{pad}</g>')
                return
            elif tag == 'path':
                d = child.get(A + 'pathData', '')
                fill, fa = colour(child.get(A + 'fillColor'), symbolic)
                stroke, sa = colour(child.get(A + 'strokeColor'), symbolic)
                fa *= num(child.get(A + 'fillAlpha'), 1.0)
                sa *= num(child.get(A + 'strokeAlpha'), 1.0)
                attrs = [f'd="{esc(d)}"', f'fill="{fill or "none"}"']
                if fill and fill != 'none' and fa < 1:
                    attrs.append(f'fill-opacity="{fa:.3g}"')
                if child.get(A + 'fillType') == 'evenOdd':
                    attrs.append('fill-rule="evenodd"')
                if stroke and stroke != 'none':
                    attrs.append(f'stroke="{stroke}"')
                    attrs.append(f'stroke-width="{num(child.get(A + "strokeWidth"), 0):g}"')
                    if sa < 1:
                        attrs.append(f'stroke-opacity="{sa:.3g}"')
                    cap = child.get(A + 'strokeLineCap')
                    join = child.get(A + 'strokeLineJoin')
                    if cap:
                        attrs.append(f'stroke-linecap="{cap}"')
                    if join:
                        attrs.append(f'stroke-linejoin="{join}"')
                for k in ('trimPathStart', 'trimPathEnd', 'trimPathOffset'):
                    if child.get(A + k) is not None:
                        print(f'{src}: {k} ignored', file=sys.stderr)
                out.append(f'{pad}<path {" ".join(attrs)}/>')
            else:
                print(f'{src}: <{tag}> ignored', file=sys.stderr)

    walk(root, 1)
    op = f' opacity="{root_alpha:g}"' if root_alpha < 1 else ''
    head = (f'<svg xmlns="http://www.w3.org/2000/svg" width="{w:g}" height="{h:g}" '
            f'viewBox="0 0 {vw:g} {vh:g}"{op}>')
    body = ([f'  <defs>{"".join(defs)}</defs>'] if defs else []) + out
    return '\n'.join([head] + body + ['</svg>', ''])


if __name__ == '__main__':
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    if len(args) != 2:
        raise SystemExit(__doc__)
    svg = convert(args[0], '--symbolic' in sys.argv)
    with open(args[1], 'w', encoding='utf-8') as f:
        f.write(svg)
