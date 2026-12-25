# The Telegram design layer: its pieces without a display (test-tg), and its tab bar on tests/run-ui.sh's headless
# weston (tg-demo with VG_TG_DEMO=test). tg-demo on its own is the comparison's program (tg/tools/compare.py).
test_tg = executable('test-tg', 'test-tg.c', tg_resources, include_directories: src, link_with: [ui, core],
                     dependencies: ui_deps)
test('tg', test_tg, env: test_env)
tg_demo = executable('tg-demo', 'tg-demo.c', tg_resources, include_directories: src, link_with: [ui, core],
                     dependencies: ui_deps)
test('tg-ui', find_program('../../tests/run-ui.sh'), args: [tg_demo, 'tg', '720', '1520'],
     env: test_env + ['VG_TG_DEMO=test'], depends: [schemas], timeout: 120, is_parallel: false)
