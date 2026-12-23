// An icon (icons.js: Android's vector drawables, Font Awesome Free's glyphs) as a signed distance field, for the shade's
// sculpted looks (skin.js), which emboss or engrave it with a bevel lit as the rest of the element is. Computed here,
// in plain JS, once for each icon and size: the shell has no way to read back what cairo draws.
//
// The field is @size texels square, the icon fit and centred in it inside a border of @range texels, as icons.js
// paints it into a square box. Each texel holds the distance from its centre to the icon's outline, negative inside,
// as 0.5 - d / (2 range) clamped to 0..1 (0.5 on the outline, 1 at range texels in, 0 at range texels out): R for the
// parts drawn at full alpha, G for the faint ones (alpha under 0.6: a signal's empty bars), B the two together. A
// stroke is its centre line's distance less half its width, its ends round; a fill is its outline's, nonzero or
// even-odd as the icon has it; a clip path cuts what is drawn after it in its group.
import {FA_ICONS} from './faicondata.js';
import {ICONS} from './icondata.js';

const FLATTEN_PX = 3;                   // a curve as lines this long, about (texels)
const FAINT = 0.6;

// a path's points through the matrix m and the icon-to-texel scale; subpaths as arrays of [x, y, ...]
function flatten(path, m, k, ox, oy) {
    const [xx, yx, xy, yy, x0, y0] = m ?? [1, 0, 0, 1, 0, 0];
    const tx = (x, y) => (xx * x + xy * y + x0) * k + ox;
    const ty = (x, y) => (yx * x + yy * y + y0) * k + oy;
    const subs = [];
    let cur = null, sx = 0, sy = 0, lx = 0, ly = 0;
    for (let i = 0; i < path.length;) {
        switch (path[i]) {
        case 'M':
            cur = [];
            subs.push(cur);
            lx = sx = path[i + 1];
            ly = sy = path[i + 2];
            cur.push(tx(lx, ly), ty(lx, ly));
            cur.closed = false;
            i += 3;
            break;
        case 'L':
            lx = path[i + 1];
            ly = path[i + 2];
            cur?.push(tx(lx, ly), ty(lx, ly));
            i += 3;
            break;
        case 'C': {
            const [x1, y1, x2, y2, x3, y3] = path.slice(i + 1, i + 7);
            const hull = Math.hypot(x1 - lx, y1 - ly) + Math.hypot(x2 - x1, y2 - y1) + Math.hypot(x3 - x2, y3 - y2);
            const steps = Math.max(2, Math.min(24, Math.ceil(hull * k / FLATTEN_PX)));
            for (let s = 1; s <= steps; s++) {
                const t = s / steps, u = 1 - t;
                const x = u * u * u * lx + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x3;
                const y = u * u * u * ly + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y3;
                cur?.push(tx(x, y), ty(x, y));
            }
            lx = x3;
            ly = y3;
            i += 7;
            break;
        }
        case 'Z':
            if (cur) {
                cur.push(tx(sx, sy), ty(sx, sy));
                cur.closed = true;
            }
            lx = sx;
            ly = sy;
            i += 1;
            break;
        default:
            i += 1;
        }
    }
    return subs.filter(s => s.length >= 4);
}

// distance from (px, py) to the segment (ax, ay)-(bx, by)
function segDist(px, py, ax, ay, bx, by) {
    const vx = bx - ax, vy = by - ay, wx = px - ax, wy = py - ay;
    const l = vx * vx + vy * vy;
    const t = l > 0 ? Math.max(0, Math.min(1, (wx * vx + wy * vy) / l)) : 0;
    const dx = wx - t * vx, dy = wy - t * vy;
    return Math.sqrt(dx * dx + dy * dy);
}

// the least distance from each texel's centre to the segments in @segs ([ax, ay, bx, by, ...]), worked out only within
// @band texels of a segment: farther than that is band, all the field needs
function nearField(segs, n, band) {
    const out = new Float32Array(n * n).fill(band);
    for (let e = 0; e < segs.length; e += 4) {
        const ax = segs[e], ay = segs[e + 1], bx = segs[e + 2], by = segs[e + 3];
        const x0 = Math.max(0, Math.floor(Math.min(ax, bx) - band)), x1 = Math.min(n - 1, Math.ceil(Math.max(ax, bx) + band));
        const y0 = Math.max(0, Math.floor(Math.min(ay, by) - band)), y1 = Math.min(n - 1, Math.ceil(Math.max(ay, by) + band));
        for (let y = y0; y <= y1; y++) {
            for (let x = x0; x <= x1; x++) {
                const d = segDist(x + 0.5, y + 0.5, ax, ay, bx, by);
                if (d < out[y * n + x])
                    out[y * n + x] = d;
            }
        }
    }
    return out;
}

// a subpath's points as segments
function segments(subs, close) {
    const segs = [];
    for (const s of subs) {
        const pts = s.slice();
        if (close && (pts[0] !== pts.at(-2) || pts[1] !== pts.at(-1)))
            pts.push(pts[0], pts[1]);
        for (let i = 0; i + 3 < pts.length; i += 2)
            segs.push(pts[i], pts[i + 1], pts[i + 2], pts[i + 3]);
    }
    return segs;
}

// a fill's signed distance at every texel: the outline's distance, negative inside by the fill rule
function fillField(subs, n, evenOdd, band) {
    const edges = segments(subs, true);
    const out = nearField(edges, n, band);
    const ne = edges.length / 4;
    for (let y = 0; y < n; y++) {
        const py = y + 0.5;
        // the crossings of this row's centre line, with their way, for the fill rule
        const xs = [];
        for (let e = 0; e < ne; e++) {
            const y0 = edges[4 * e + 1], y1 = edges[4 * e + 3];
            if ((y0 <= py && py < y1) || (y1 <= py && py < y0)) {
                const x0 = edges[4 * e], x1 = edges[4 * e + 2];
                xs.push([x0 + (py - y0) / (y1 - y0) * (x1 - x0), y1 > y0 ? 1 : -1]);
            }
        }
        if (!xs.length)
            continue;
        xs.sort((a, b) => a[0] - b[0]);
        // walking the row from its end: the winding and the count of the crossings to the right of each texel
        let w = 0, c = 0, k = xs.length - 1;
        for (let x = n - 1; x >= 0; x--) {
            const px = x + 0.5;
            while (k >= 0 && xs[k][0] > px) {
                w += xs[k][1];
                c++;
                k--;
            }
            if (evenOdd ? c % 2 === 1 : w !== 0)
                out[y * n + x] = -out[y * n + x];
        }
    }
    return out;
}

// a stroke's: its centre lines' distance less half its width
function strokeField(subs, n, width, band) {
    const half = width / 2;
    const out = nearField(segments(subs, false), n, band + half);
    for (let i = 0; i < out.length; i++)
        out[i] -= half;
    return out;
}

const cache = new Map();

export function hasGlyph(name) {
    return name in ICONS || name in FA_ICONS;
}

// The field of icon @name, @size texels square with @range texels of falloff each way: {size, range, data} with data
// RGBA bytes, row by row from the top, or null for an icon there is not
export function glyphField(name, size, range) {
    const key = `${name}@${size}/${range}`;
    if (cache.has(key))
        return cache.get(key);
    const icon = ICONS[name] ?? FA_ICONS[name];
    if (!icon)
        return null;
    const n = size;
    const box = n - 2 * range;
    const k = box / Math.max(icon.w, icon.h);
    const ox = range + (box - icon.w * k) / 2, oy = range + (box - icon.h * k) / 2;
    const band = range + 1;
    const solid = new Float32Array(n * n).fill(Infinity);
    const faint = new Float32Array(n * n).fill(Infinity);
    const clips = [[]];                 // the clip fields of each group, innermost last
    const draw = (field, alpha) => {
        const into = alpha >= FAINT ? solid : faint;
        const active = clips.flat();
        for (let i = 0; i < n * n; i++) {
            let d = field[i];
            for (const c of active)
                d = Math.max(d, c[i]);
            if (d < into[i])
                into[i] = d;
        }
    };
    for (const op of icon.ops) {
        switch (op[0]) {
        case 'push':
            clips.push([]);
            break;
        case 'pop':
            if (clips.length > 1)
                clips.pop();
            break;
        case 'clip':
            clips.at(-1).push(fillField(flatten(op[1], op[2], k, ox, oy), n, false, band));
            break;
        case 'fill': {
            const [, path, alpha, evenOdd, m] = op;
            if (alpha > 0)
                draw(fillField(flatten(path, m, k, ox, oy), n, !!evenOdd, band), alpha);
            break;
        }
        case 'stroke': {
            const [, path, alpha, width, , , , m] = op;
            const scale = m ? Math.sqrt(Math.abs(m[0] * m[3] - m[1] * m[2])) : 1;
            if (alpha > 0)
                draw(strokeField(flatten(path, m, k, ox, oy), n, width * scale * k, band), alpha);
            break;
        }
        }
    }
    const data = new Uint8Array(n * n * 4);
    const enc = d => Math.round(255 * Math.max(0, Math.min(1, 0.5 - d / (2 * range))));
    for (let i = 0; i < n * n; i++) {
        data[4 * i] = enc(solid[i]);
        data[4 * i + 1] = enc(faint[i]);
        data[4 * i + 2] = enc(Math.min(solid[i], faint[i]));
        data[4 * i + 3] = 255;
    }
    const field = {size: n, range, data};
    cache.set(key, field);
    return field;
}

// the fields kept, for a test
export function clearGlyphCache() {
    cache.clear();
}
