#!/usr/bin/env python3
"""VibeGram against Telegram: tg-demo's picture beside ref-render.py's, pixel for pixel (SPEC §8).

Usage: python3 -I compare.py BUILD_DIR OUTDIR [--theme day|night|both] [--select N] [--region tabs|all]

BUILD_DIR is VibeGram's meson build (tg/tests/tg-demo and tests/run-ui.sh's weston). For each theme it writes
OUTDIR/ref-tabs-THEME.png (ref-render.py --scene tabs), OUTDIR/vg-tabs-THEME.png (tg-demo, VIBEOS_SHOT at scale 3,
360x760 dp), OUTDIR/diff-tabs-THEME.png (the difference, 4x brighter, over a grey copy of the reference) and prints
the mean and largest difference per channel and the share of pixels more than 10 % apart, in the region compared
(tabs: the bottom 72 dp). Needs what ref-render.py needs, and weston.
"""
import os, subprocess, sys

import cairo

HERE = os.path.dirname(os.path.abspath(__file__))
TG = os.path.dirname(HERE)


def load(path):
    s = cairo.ImageSurface.create_from_png(path)
    if s.get_format() != cairo.FORMAT_ARGB32:
        t = cairo.ImageSurface(cairo.FORMAT_ARGB32, s.get_width(), s.get_height())
        c = cairo.Context(t); c.set_source_surface(s); c.paint()
        s = t
    return s


def compare(ref_path, vg_path, diff_path, top_px):
    ref, vg = load(ref_path), load(vg_path)
    w, h = ref.get_width(), ref.get_height()
    if (vg.get_width(), vg.get_height()) != (w, h):
        return 'sizes differ: reference %dx%d, VibeGram %dx%d' % (w, h, vg.get_width(), vg.get_height())
    a, b = bytes(ref.get_data()), bytes(vg.get_data())
    stride = ref.get_stride()
    out = cairo.ImageSurface(cairo.FORMAT_ARGB32, w, h)
    o = out.get_data()
    ostride = out.get_stride()
    total = [0, 0, 0]; worst = [0, 0, 0]; far = 0; n = 0
    for y in range(top_px, h):
        for x in range(w):
            i = y * stride + x * 4
            j = y * ostride + x * 4
            d = [abs(a[i + k] - b[i + k]) for k in range(3)]   # B, G, R (premultiplied, opaque here)
            for k in range(3):
                total[k] += d[k]
                worst[k] = max(worst[k], d[k])
            if max(d) > 25:
                far += 1
            n += 1
            grey = (a[i] + a[i + 1] + a[i + 2]) // 12
            o[j:j + 4] = bytes((min(255, grey + d[0] * 4), min(255, grey + d[1] * 4), min(255, grey + d[2] * 4), 255))
    out.mark_dirty()
    out.write_to_png(diff_path)
    mean = [t / max(1, n) for t in total]
    return 'mean |d| R %.2f G %.2f B %.2f, max R %d G %d B %d, %.2f %% of pixels over 10 %%' % (
        mean[2], mean[1], mean[0], worst[2], worst[1], worst[0], 100.0 * far / max(1, n))


def main():
    a = sys.argv[1:]
    if len(a) < 2 or a[0].startswith('-'):
        sys.exit(__doc__)
    build, outdir = os.path.abspath(a[0]), os.path.abspath(a[1])
    opt = lambda k, d: a[a.index(k) + 1] if k in a else d
    themes = {'both': ['day', 'night']}.get(opt('--theme', 'both'), [opt('--theme', 'both')])
    region = opt('--region', 'tabs')
    os.makedirs(outdir, exist_ok=True)
    demo = os.path.join(build, 'tg', 'tests', 'tg-demo')
    run_ui = os.path.join(TG, '..', 'tests', 'run-ui.sh')
    for theme in themes:
        subprocess.check_call([sys.executable, '-I', os.path.join(HERE, 'ref-render.py'), outdir, '--theme', theme,
                               '--scene', 'tabs'], stdout=subprocess.DEVNULL)
        shot = os.path.join(outdir, 'vg-tabs-%s.png' % theme)
        if os.path.exists(shot):
            os.remove(shot)
        env = dict(os.environ, VG_TG_DEMO='shot', VIBEOS_SHOT=shot, VIBEOS_SHOT_SCALE='3', VIBEGRAM_TG_MODE=theme,
                   GSETTINGS_BACKEND='memory', GSETTINGS_SCHEMA_DIR=build)
        if '--select' in a:
            env['VG_TG_DEMO_SELECT'] = opt('--select', '0')
        subprocess.call(['sh', run_ui, demo, 'tg-compare', '720', '1520'], env=env)
        if not os.path.exists(shot):
            print('%s: tg-demo made no picture' % theme)
            continue
        top = 0 if region == 'all' else (760 - 72) * 3
        print('%s: %s' % (theme, compare(os.path.join(outdir, 'ref-tabs-%s.png' % theme), shot,
                                          os.path.join(outdir, 'diff-tabs-%s.png' % theme), top)))


if __name__ == '__main__':
    main()
