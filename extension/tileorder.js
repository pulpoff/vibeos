// A phone's quick settings tiles: which are shown and in what order, as the owner sets them in the edit mode
// (tileedit.js). vibeos.Shell's qs-tiles lists the shown tiles' ids in order; the tiles it leaves out are available to
// add, in DEFAULT_ORDER's order. An id the setting has that no tile has (one from another version) is skipped, and a
// tile that comes in a later version is not in a list the owner set, so it is available, not shown; a list never set
// is the schema's default, which follows DEFAULT_ORDER. The first LARGE tiles shown are large, upright the first pull's
// two rows and sideways the row over the toggles; the others are small. A tile that is not there now (Ethernet without
// an adapter) keeps its place in the list without taking a slot. Reset is the schema's default again.
//
// The arithmetic needs no shell (tests/tile-order.sh); TileOrder reads and writes the setting.
import Gio from 'gi://Gio';

export const SCHEMA = 'vibeos.Shell';
export const KEY = 'qs-tiles';
export const LARGE = 4;

// the phone's tiles in their default order: Wi-Fi, Bluetooth, Mobile data (Ethernet while an adapter is in) and Do Not
// Disturb large, then the rest (NFC on a phone with a reader). vibeos.Shell.gschema.xml's qs-tiles default is this
// list.
export const DEFAULT_ORDER = ['wifi', 'bluetooth', 'mobile', 'ethernet', 'dnd', 'airplane', 'rotation', 'flashlight',
    'saver', 'location', 'dark', 'nightlight', 'nfc'];

// The tiles shown, in order, and the ones available, from @saved (the setting's ids) and @known (every tile's id, in
// the order the available ones are listed): unknown ids and repeats skipped.
export function resolve(saved, known = DEFAULT_ORDER) {
    const shown = [];
    for (const id of saved) {
        if (known.includes(id) && !shown.includes(id))
            shown.push(id);
    }
    return {shown, available: known.filter(id => !shown.includes(id))};
}

// @shown with @id at slot @index of the tiles there now (@present(id): whether a tile is there now; the ones that are
// not keep their places among the others): before the tile that has that slot now, or after the last one. @id may be
// in @shown already (a move) or not (an add).
export function placeAt(shown, id, index, present = () => true) {
    const rest = shown.filter(other => other !== id);
    const visible = rest.filter(present);
    if (index < visible.length) {
        const at = rest.indexOf(visible[Math.max(index, 0)]);
        return [...rest.slice(0, at), id, ...rest.slice(at)];
    }
    if (visible.length === 0)
        return [...rest, id];
    const at = rest.indexOf(visible[visible.length - 1]) + 1;
    return [...rest.slice(0, at), id, ...rest.slice(at)];
}

export function remove(shown, id) {
    return shown.filter(other => other !== id);
}

// each tile shown now with its size: [[id, 'large' | 'small'], ...]
export function sized(shown, present = () => true) {
    return shown.filter(present).map((id, i) => [id, i < LARGE ? 'large' : 'small']);
}

// The setting, read and written. @settings: a Gio.Settings of SCHEMA (tests give one of their own); without the schema
// the default order, kept in memory. 'changed' callbacks get the new order.
export class TileOrder {
    constructor(settings = undefined) {
        if (settings === undefined) {
            const schema = Gio.SettingsSchemaSource.get_default()?.lookup(SCHEMA, true);
            settings = schema?.has_key(KEY) ? new Gio.Settings({schema_id: SCHEMA}) : null;
        }
        this._settings = settings;
        this._memory = [...DEFAULT_ORDER];
        this._callbacks = [];
        this._changedId = settings?.connect(`changed::${KEY}`, () => this._emit()) ?? 0;
    }

    // {shown, available}
    get() {
        return resolve(this._settings ? this._settings.get_strv(KEY) : this._memory);
    }

    set(shown) {
        if (this._settings) {
            this._settings.set_strv(KEY, shown);
        } else {
            this._memory = [...shown];
            this._emit();
        }
    }

    reset() {
        if (this._settings) {
            this._settings.reset(KEY);
        } else {
            this._memory = [...DEFAULT_ORDER];
            this._emit();
        }
    }

    connectChanged(callback) {
        this._callbacks.push(callback);
    }

    _emit() {
        const order = this.get();
        for (const callback of this._callbacks)
            callback(order);
    }

    destroy() {
        if (this._changedId)
            this._settings.disconnect(this._changedId);
        this._changedId = 0;
        this._callbacks = [];
    }
}
