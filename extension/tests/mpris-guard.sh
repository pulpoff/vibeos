#!/bin/sh
# mpris-guard.sh SOURCE_DIR: mprisguard.js against a stand-in of GNOME Shell's ui/mpris.js MprisPlayer, its two proxies'
# ready callbacks and its close as the shell has them (tests/mpris-guard.js). No shell, no bus, no device.
set -eu
src=$1
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
trap 'rm -rf "${t:?}"' EXIT
cp "$here/mpris-guard.js" "$t/test.js"
sed -e "s#'resource:///org/gnome/shell/ui/mpris\.js'#'./mpris.js'#" "$src/mprisguard.js" > "$t/mprisguard.js"
grep -q "'./mpris.js'" "$t/mprisguard.js" || { echo "mpris-guard.sh: mprisguard.js's import was not replaced" >&2; exit 1; }
# the shell's MprisPlayer, as far as these callbacks go (GNOME Shell 49-51 js/ui/mpris.js)
cat > "$t/mpris.js" <<'JS'
export class MprisPlayer {
    constructor(mpris, player) {
        this._mprisProxy = mpris;
        this._playerProxy = player;
        this.updated = 0;
        this.ready = {mpris: this._onMprisProxyReady.bind(this), player: this._onPlayerProxyReady.bind(this)};
    }

    _close() {
        this._mprisProxy.disconnectObject(this);
        this._mprisProxy = null;
        this._playerProxy.disconnectObject(this);
        this._playerProxy = null;
    }

    _onMprisProxyReady() {
        this._mprisProxy.connectObject('notify::g-name-owner', () => {}, this);
        if (!this._mprisProxy.g_name_owner)
            this._close();
    }

    _onPlayerProxyReady() {
        this._playerProxy.connectObject('g-properties-changed', () => {}, this);
        this.updated++;
    }
}
JS
cd "$t"
gjs -m "$t/test.js"
