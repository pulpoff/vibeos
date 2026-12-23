// The Material look of the top shade (Settings > Home screen > Themes > Top shade: Material): Android's own shade on a
// phone, as LineageOS 24 (Android 17) draws it, measured frame by frame on a POCO X3 NFC and taken from AOSP's
// SystemUI: NotificationPanelViewController, NotificationStackScrollLayout and StackScrollAlgorithm,
// QuickSettingsControllerImpl, and the Compose quick settings' SquishTile.kt and SquishinessViewModel (Copyright The
// Android Open Source Project, Apache License 2.0). Plain maths over the shade's expansion, screen px; shade.js,
// qs.js and notifications.js draw it.
//
// What it does that the VibeOS look does not:
//   - the pull's way is the notifications': the QQS's bottom and the stack's height, so with few of them the shade is
//     open after a short pull, and the stack's end stays under the finger (NPVC.getMaxPanelHeight)
//   - the stack comes down from the screen's top, not the status bar's bottom (NSSL.updateStackPosition)
//   - the QQS tiles are not only cut by the panel: they are squished to as little as a tenth of their height and grow
//     with the stack, their icons and labels centred and cut, so their rows come up together (SquishTile)
//   - on the second pull the notifications and their panel slide down off the screen without fading
//   - all the quick settings' header and grid sit as high as on the phone (shadelayout.js: material)

export const STACK_START_FRACTION = 0.5;    // NSSL: the stack starts the pull at half its height (START_FRACTION)
export const SQUISH_MIN = 0.1;              // SquishinessViewModel: what a squished tile keeps at the least

function clamp(v, lo = 0, hi = 1) {
    return Math.min(Math.max(v, lo), hi);
}

function lerp(a, b, t) {
    return a + (b - a) * t;
}

// The pull's way (NPVC.getMaxPanelHeight, calculatePanelHeightShade): the QQS's bottom, where the stack starts (@top),
// and the stack's height at the end of the pull, its inset (@pad) and its rows (@rows); no shorter than the QQS and
// no longer than @cap, the stack's own height (the screen less its margin at the bottom)
export function travel(top, pad, rows, cap) {
    return Math.max(Math.min(top + pad + rows, cap), Math.min(top, cap), 1);
}

// The stack's height at the end of the pull (StackScrollAlgorithm: stackEndHeight): its inset and its rows, at most
// what the screen has under the QQS
export function stackEndHeight(top, pad, rows, cap) {
    return Math.max(Math.min(pad + rows, cap - top), 0);
}

// Where the stack (and its panel) starts at expansion @f: down from the screen's top with the pull, to the QQS's
// bottom (@top) and the release's overshoot (@over) (NSSL.updateStackPosition: lerp(0, endTop, f))
export function stackTop(f, top, over = 0) {
    return f * (top + over);
}

// ... and on the second pull (@q), down with the quick settings' height, from the QQS's bottom to the screen's end
// (QuickSettingsControllerImpl.calculateNotificationsTopPadding: the expansion height)
export function stackTopQs(q, top, screenH) {
    return top + q * (screenH - top);
}

// How much of their height the stack's rows and gaps have at expansion @f (StackScrollAlgorithm
// .getExpansionFractionWithoutShelf): the stack's height goes from half its end height @E to all of it, and its inset
// @pad is never squeezed
export function stackFraction(f, E, pad) {
    const rows = E - pad;
    if (rows <= 0)
        return 1;
    return clamp((lerp(STACK_START_FRACTION, 1, f) * E - pad) / rows);
}

// A QQS tile's height, of its own, at squishiness @s (the stack's fraction on the first pull, 1 on the second)
// (SquishinessViewModel: constrainSquishiness)
export function tileSquish(s) {
    return clamp(SQUISH_MIN + (1 - SQUISH_MIN) * s);
}

// A box @h tall squished to @k of it (SquishTile.verticalSquish): its height, and where its content, which keeps its
// size, is drawn from: centred, so as far up as the box lost half of
export function squished(h, k) {
    const height = h * k;
    return {height, offset: (height - h) / 2};
}

// The QQS's row @row at squishiness @k: its rows the squished tiles' height apart, and the gap between them
export function qqsRowY(top, row, tileH, gap, k) {
    return top + row * (tileH * k + gap);
}
