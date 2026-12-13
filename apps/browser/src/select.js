/* Touch selection for a page, in its own world (the page neither sees it nor can post to it).
 *
 * WebKitGTK has no touch selection: a finger held on text does nothing. Here a finger held on text sets the pointer
 * there (in a field: the caret, with its Paste bar), and the finger then sliding over the text selects it, from where
 * it was held to where it is. A hold with no slide selects nothing. The browser draws the handles and the
 * Cut / Copy / Paste bar from what is posted here, follows the finger's slide through slide () / end () and drags the
 * handles through begin () / drag () / end ().
 *
 * What it posts: { t: 'sel', has, editable, vw, a: {x, y, h}, b: {x, y, h} }, `a` the selection's start and `b` its
 * end, in CSS px from the visible page's top left; vw is the page's width in CSS px, to turn those into the view's
 * px. { has: false } when there is none. */
(() => {
  const post = m => { try { window.webkit.messageHandlers.nbSel.postMessage(JSON.stringify(m)); } catch (_) {} };
  const vv = () => window.visualViewport;
  const WORD = /[\p{L}\p{N}_]/u;
  const TEXT_TYPES = /^(text|search|url|tel)?$/;   /* the inputs a range can be set in */
  let drag = null;                                  /* { field, fixed } while a handle is dragged */
  let caret = null;                                 /* { el, i }: a field held on, its caret set: its bar alone */

  /* ---- a field's text, laid out in a copy beside it: an input gives no boxes of its own ---- */
  const field = el => el && (el.tagName === 'TEXTAREA' || (el.tagName === 'INPUT' && TEXT_TYPES.test(el.type))) ? el : null;
  const mirror = el => {
    const cs = getComputedStyle(el), r = el.getBoundingClientRect(), d = document.createElement('div');
    for (const p of ['fontFamily', 'fontSize', 'fontWeight', 'fontStyle', 'fontVariant', 'letterSpacing', 'wordSpacing',
                     'textTransform', 'textIndent', 'textAlign', 'lineHeight', 'paddingTop', 'paddingRight',
                     'paddingBottom', 'paddingLeft', 'borderTopWidth', 'borderRightWidth', 'borderBottomWidth',
                     'borderLeftWidth', 'boxSizing', 'direction'])
      d.style[p] = cs[p];
    d.style.cssText += ';position:fixed;visibility:hidden;pointer-events:none;overflow:hidden;border-style:solid;' +
      'border-color:transparent;margin:0;left:' + r.left + 'px;top:' + r.top + 'px;width:' + r.width + 'px;height:' +
      r.height + 'px;white-space:' + (el.tagName === 'TEXTAREA' ? 'pre-wrap;overflow-wrap:anywhere' : 'pre');
    d.textContent = el.value;
    (document.documentElement || document.body).appendChild(d);
    d.scrollLeft = el.scrollLeft; d.scrollTop = el.scrollTop;
    const n = d.firstChild, boxes = [];
    if (n) {
      const rg = document.createRange();
      for (let i = 0; i < n.data.length && i < 20000; i++) {
        rg.setStart(n, i); rg.setEnd(n, i + 1);
        const b = rg.getClientRects()[0];
        boxes.push(b ? { l: b.left, r: b.right, t: b.top, b: b.bottom } : null);
      }
    }
    d.remove();
    return { boxes, rect: r, cs };
  };
  /* the character index nearest to a point */
  const indexAt = (m, x, y) => {
    let best = -1, bd = 1e9;
    m.boxes.forEach((b, i) => {
      if (!b) return;
      const dy = y < b.t ? b.t - y : y > b.b ? y - b.b : 0;
      const dx = x < b.l ? b.l - x : x > b.r ? x - b.r : 0;
      const d = dy * 1000 + dx;
      if (d < bd) { bd = d; best = i; }
    });
    if (best < 0) return 0;
    const b = m.boxes[best];
    return x > (b.l + b.r) / 2 ? best + 1 : best;
  };
  /* where the caret stands at an index: x, the line's top and bottom */
  const caretAt = (m, i) => {
    const prev = m.boxes[i - 1], next = m.boxes[i];
    if (next && !(prev && prev.t < next.t - 1)) return { x: next.l, t: next.t, b: next.b };
    if (prev) return { x: prev.r, t: prev.t, b: prev.b };
    if (next) return { x: next.l, t: next.t, b: next.b };
    const r = m.rect, h = parseFloat(m.cs.fontSize) * 1.3 || 20;
    const top = r.top + (parseFloat(m.cs.paddingTop) || 0) + (parseFloat(m.cs.borderTopWidth) || 0);
    return { x: r.left + (parseFloat(m.cs.paddingLeft) || 0) + (parseFloat(m.cs.borderLeftWidth) || 0), t: top, b: top + h };
  };
  const wordAround = (s, i) => {
    let a = i, b = i;
    if (!(i < s.length && WORD.test(s[i])) && i > 0 && WORD.test(s[i - 1])) { a = b = i - 1; }
    while (a > 0 && WORD.test(s[a - 1])) a--;
    while (b < s.length && WORD.test(s[b])) b++;
    return [a, b];
  };

  /* ---- the selection, as the browser draws it ---- */
  const view = p => {
    const v = vv();
    return v ? { x: (p.x - v.offsetLeft) * v.scale, y: (p.y - v.offsetTop) * v.scale, h: p.h * v.scale } : p;
  };
  const state = () => {
    const el = field(document.activeElement);
    if (el && caret && caret.el === el && el.selectionStart === caret.i && el.selectionEnd === caret.i) {
      const c = caretAt(mirror(el), caret.i), p = view({ x: c.x, y: c.t, h: c.b - c.t });
      return { has: true, caret: true, editable: true, a: p, b: p };
    }
    caret = null;
    if (el && el.selectionStart !== el.selectionEnd) {
      const m = mirror(el), a = caretAt(m, el.selectionStart), b = caretAt(m, el.selectionEnd);
      return { has: true, editable: !el.readOnly && !el.disabled,
               a: view({ x: a.x, y: a.t, h: a.b - a.t }), b: view({ x: b.x, y: b.t, h: b.b - b.t }) };
    }
    const s = getSelection();
    if (!s || s.rangeCount === 0 || s.isCollapsed || el) return { has: false };
    const rects = Array.from(s.getRangeAt(0).getClientRects()).filter(r => r.width > 0 && r.height > 0);
    if (!rects.length) return { has: false };
    const f = rects[0], l = rects[rects.length - 1];
    const ae = document.activeElement;
    return { has: true, editable: !!(ae && ae.isContentEditable),
             a: view({ x: f.left, y: f.top, h: f.height }), b: view({ x: l.right, y: l.top, h: l.height }) };
  };
  let last = '', pending = 0;
  const report = force => {
    pending = 0;
    /* one content manager serves every tab, and a message does not say whose it is: a tab behind the one shown is
     * silent (the browser takes a message for the tab in front's) */
    if (document.visibilityState === 'hidden') return;
    const st = state(), v = vv();
    st.t = 'sel';
    st.vw = v ? v.width : innerWidth;
    const j = JSON.stringify(st);
    if (j !== last || force) { last = j; post(st); }
  };
  const later = () => { if (!pending) pending = requestAnimationFrame(() => report(false)); };
  document.addEventListener('selectionchange', later);
  addEventListener('scroll', later, { capture: true, passive: true });
  addEventListener('resize', later, { passive: true });

  /* ---- the word under a point ---- */
  const userSelectable = el => {
    for (let n = el; n instanceof Element; n = n.parentElement) {
      const us = getComputedStyle(n).webkitUserSelect || getComputedStyle(n).userSelect;
      if (us === 'none') return false;
      if (us === 'text' || us === 'all') return true;
    }
    return true;
  };
  /* where a finger held at a point sets the pointer: the caret of a field, or the spot in the page's text. Nothing is
   * selected here: that is the slide's. False where there is no text to select (a link, an image, a button, a gap). */
  let press = null;                                 /* { x, y, el, i } in a field, { x, y, n, o } in the page's text */
  const pressAt = (x, y) => {
    const hit = document.elementFromPoint(x, y);
    if (!hit || hit.closest('a[href], img, video, audio, canvas, svg, select, button, [role=button]')) return false;
    const el = field(hit.closest('input, textarea'));
    if (hit.closest('input, textarea') && !el) return false;
    if (el) {
      if (el.disabled || (el.type === 'password')) return false;
      el.focus({ preventScroll: true });
      const i = indexAt(mirror(el), x, y);
      el.setSelectionRange(i, i);
      caret = { el, i };
      press = { x, y, el, i };
      return true;
    }
    if (!userSelectable(hit)) return false;
    const r = document.caretRangeFromPoint(x, y);
    if (!r || r.startContainer.nodeType !== Node.TEXT_NODE) return false;
    const n = r.startContainer, [a, b] = wordAround(n.data, r.startOffset);
    if (a === b) return false;
    const w = document.createRange();
    w.setStart(n, a); w.setEnd(n, b);
    const near = Array.from(w.getClientRects()).some(c => x >= c.left - 24 && x <= c.right + 24 && y >= c.top - 16 && y <= c.bottom + 16);
    if (!near) return false;
    getSelection().removeAllRanges();
    press = { x, y, n, o: r.startOffset };
    return true;
  };

  /* A finger held on the page is a "contextmenu" for WebKit (its long press claims the touch, so no touch events
   * tell it): on text, the pointer is set and the browser told, which then follows the finger's slide (a hold with no
   * slide selects nothing); on a link or an image the event goes on, to the browser's sheet. */
  addEventListener('contextmenu', e => {
    if (e.defaultPrevented || !pressAt(e.clientX, e.clientY)) return;
    e.preventDefault();
    const v = vv();
    post({ t: 'press', vw: v ? v.width : innerWidth });
    report(true);
  }, { capture: true });
  /* a new touch is a new press */
  addEventListener('touchstart', () => { press = null; }, { capture: true, passive: true });

  /* ---- the browser's side: a handle dragged, and the commands ---- */
  window.__nbsel = {
    /* a handle taken: `which` 'a' (start) or 'b' (end); the other end stays */
    begin(which) {
      const el = field(document.activeElement);
      if (el && el.selectionStart !== el.selectionEnd) {
        drag = { field: el, fixed: which === 'a' ? el.selectionEnd : el.selectionStart };
        return;
      }
      const s = getSelection();
      if (!s.rangeCount) return;
      const r = s.getRangeAt(0);
      drag = which === 'a' ? { n: r.endContainer, o: r.endOffset } : { n: r.startContainer, o: r.startOffset };
    },
    /* the handle at a point, in CSS px from the visible page's top left */
    drag(x, y) {
      if (!drag) return;
      const v = vv();
      if (v) { x = x / v.scale + v.offsetLeft; y = y / v.scale + v.offsetTop; }
      if (drag.field) {
        const i = indexAt(mirror(drag.field), x, y);
        drag.field.setSelectionRange(Math.min(i, drag.fixed), Math.max(i, drag.fixed));
      } else {
        const r = document.caretRangeFromPoint(x, y);
        if (r) getSelection().setBaseAndExtent(drag.n, drag.o, r.startContainer, r.startOffset);
      }
      report(true);
    },
    /* the finger slid, held first at `press`, to a point (CSS px from the visible page's top left): the text between is selected */
    slide(x, y) {
      if (!press) return;
      if (!drag) drag = press.el ? { field: press.el, fixed: press.i } : { n: press.n, o: press.o };
      this.drag(x, y);
    },
    end() { drag = null; press = null; report(true); },
    clear() {
      const el = field(document.activeElement);
      if (el) el.setSelectionRange(el.selectionEnd, el.selectionEnd);
      getSelection().removeAllRanges();
      report(true);
    },
  };
})();
