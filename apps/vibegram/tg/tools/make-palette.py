#!/usr/bin/env python3
"""Telegram Android's day ("Blue") and night ("Dark Blue") colours, every key: tg/palette/tg-palette.json.

Usage: python3 -I make-palette.py THEMECOLORS.java THEME.java DAY.attheme NIGHT.attheme OUT.json
  from a checkout of https://github.com/DrKLO/Telegram: TMessagesProj/src/main/java/org/telegram/ui/ActionBar/
  ThemeColors.java and Theme.java, and TMessagesProj/src/main/assets/bluebubbles.attheme and darkblue.attheme.
A key a theme lacks takes the theme's value of its fallback key (Theme.getColor, one level), else the default.
"""
import re, sys, json
themecolors, themejava, dayfile, nightfile, out = sys.argv[1:6]
src = open(themecolors, encoding='utf-8').read()
consts = {m.group(1): int(m.group(2), 16) for m in re.finditer(r'static final int (\w+) = 0x([0-9a-fA-F]{8});', src)}
defaults = {}
for m in re.finditer(r'defaultColors\[key_(\w+)\]\s*=\s*([^;]+);', src):
    k, v = m.group(1), m.group(2).strip()
    if re.fullmatch(r'0x[0-9a-fA-F]{1,8}', v): defaults[k] = int(v, 16)
    elif v == '0': defaults[k] = 0
    elif v in consts: defaults[k] = consts[v]
    elif v.startswith('defaultColors[key_') or v.startswith('key_'):
        ref = re.search(r'key_(\w+)', v).group(1)
        defaults[k] = ('ref', ref)
    else: defaults[k] = ('expr', v)
for k, v in list(defaults.items()):
    if isinstance(v, tuple) and v[0] == 'ref' and isinstance(defaults.get(v[1]), int): defaults[k] = defaults[v[1]]
jsrc = open(themejava, encoding='utf-8').read()
fallback = {m.group(1): m.group(2) for m in re.finditer(r'fallbackKeys\.put\((?:Theme\.)?key_(\w+),\s*(?:Theme\.)?key_(\w+)\)', jsrc)}
def load(path):
    d = {}
    for line in open(path, encoding='utf-8'):
        line = line.strip()
        if '=' in line and not line.startswith('WPS'):
            k, v = line.split('=', 1)
            try: d[k] = int(v) & 0xffffffff
            except ValueError:
                try: d[k] = int(v.lstrip('#'), 16)
                except ValueError: pass
    return d
day_over, night_over = load(dayfile), load(nightfile)
def resolve(k, over, depth=0):
    if k in over: return over[k], 'theme'
    if k in fallback and fallback[k] in over:   # Theme.getColor: one level, theme value only
        return over[fallback[k]], 'fallback:' + fallback[k]
    v = defaults.get(k)
    if isinstance(v, int): return v, 'default'
    return None, 'expr:' + (v[1] if isinstance(v, tuple) else '?')
res = {}
for k in sorted(set(defaults) | set(day_over) | set(night_over)):
    dv, ds = resolve(k, day_over); nv, ns = resolve(k, night_over)
    f = lambda x: None if x is None else '#%08X' % x
    res[k] = {'day': f(dv), 'day_src': ds, 'night': f(nv), 'night_src': ns}
json.dump(res, open(out, 'w'), indent=0)
print(len(res), 'keys;', sum(1 for v in res.values() if v['day'] is None), 'unresolved day')
