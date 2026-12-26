// What an NFC tag is for, from its records as neard reads them (nfc.js): the first record VibeOS can use. Pure (GLib
// alone, no shell), for tests/nfc-records.sh.
//
//   link      a URI record, or a Smart Poster's URI, with one of LINK_SCHEMES: it opens in the default app for its
//             scheme (nfc.js), as on Android: a web page in the browser, a number in the Dialer's dial pad (to be
//             called with its button), a new message, a new mail, a place on the map. Nothing else ever starts from a
//             tag: a file: link, an app's own scheme, javascript:, intent:, a link too long, with spaces or with
//             direction marks in it, a web link without a host, or a number with * or # (a USSD or MMI code: call
//             forwarding, the IMEI) is shown as text instead
//   text      a Text record (or a text/plain one), or a link refused above: a notification with Copy
//   contact   a vCard (text/vcard, text/x-vcard, text/directory): Contacts, which asks before it imports it
//   empty     no records: a blank tag, or one neard reads no NDEF from (a bank card, a transit card): nothing shown,
//             so a wallet behind the phone says nothing
//   unsupported  records, none of them one of these (an Android app's record alone, a Wi-Fi or Bluetooth pairing)
import GLib from 'gi://GLib';

export const LINK_SCHEMES = ['http', 'https', 'tel', 'mailto', 'sms', 'geo'];
export const CONTACT_TYPES = ['text/vcard', 'text/x-vcard', 'text/directory'];
export const MAX_LINK = 2048;           // characters
export const MAX_TEXT = 16384;          // characters kept of a text (an NDEF message on a sticker is under 1 KiB)
export const MAX_CONTACT = 65536;       // bytes

// spaces and control characters of any kind (a link is one token), and the marks that turn text around (U+202E
// shows "moc.elpmaxe" as "example.com")
const NOT_IN_LINK = /[\s\u0000-\u001f\u007f-\u009f؜​-‏‪-‮⁠-⁩﻿]/u;
// a phone number as a tag gives it: digits, a leading +, and the separators people write; no * or #
const NUMBER = /^\+?[0-9().-]+$/;

// the scheme of @uri, lower case, if a tag may open it in an app; else null
export function linkScheme(uri) {
    if (typeof uri !== 'string' || !uri.length || uri.length > MAX_LINK || NOT_IN_LINK.test(uri))
        return null;
    const m = /^([A-Za-z][A-Za-z0-9+.-]*):(.+)$/.exec(uri);
    if (!m)
        return null;
    const scheme = m[1].toLowerCase();
    let rest = m[2];
    if (!LINK_SCHEMES.includes(scheme))
        return null;
    if (scheme === 'http' || scheme === 'https') {
        try {
            if (!GLib.Uri.parse(uri, GLib.UriFlags.NONE).get_host())
                return null;
        } catch {
            return null;
        }
        return scheme;
    }
    if (scheme === 'tel' || scheme === 'sms') {
        // percent-escapes undone first: %23 is a #
        try {
            rest = decodeURIComponent(rest);
        } catch {
            return null;
        }
        // tel:+1-555-0100, sms:+15550100?body=…, and GIO's tel:///+1… form
        const number = rest.replace(/^\/\/\//, '').split(scheme === 'sms' ? '?' : ';')[0];
        return NUMBER.test(number) ? scheme : null;
    }
    return scheme;
}

// @text without control characters other than new lines and tabs, without the spaces around it, and at most
// MAX_TEXT characters
export function cleanText(text) {
    if (typeof text !== 'string')
        return '';
    return text.replace(/\r\n?/g, '\n').replace(/[\u0000-\u0008\u000b-\u001f\u007f-\u009f]/g, '').trim()
        .slice(0, MAX_TEXT);
}

// What the tag is for. @records, in their order on the tag: {type, uri, text, mime, payload} (neard's Type, URI,
// Representation, MIME, MIMEPayload as a Uint8Array; the ones a record lacks undefined or null). One of
//   {kind: 'link', uri, scheme}   {kind: 'text', text}   {kind: 'contact', payload}   {kind: 'empty'}
//   {kind: 'unsupported'}
export function classify(records) {
    for (const r of records ?? []) {
        if ((r.type === 'URI' || r.type === 'SmartPoster') && typeof r.uri === 'string' && r.uri) {
            const scheme = linkScheme(r.uri);
            if (scheme)
                return {kind: 'link', uri: r.uri, scheme};
            const text = cleanText(r.uri);
            if (text)
                return {kind: 'text', text};
            continue;
        }
        if (r.type === 'Text') {
            const text = cleanText(r.text);
            if (text)
                return {kind: 'text', text};
            continue;
        }
        if (r.type === 'MIME' && r.payload?.length) {
            const mime = String(r.mime ?? '').split(';')[0].trim().toLowerCase();
            if (CONTACT_TYPES.includes(mime) && r.payload.length <= MAX_CONTACT)
                return {kind: 'contact', payload: r.payload};
            if (mime === 'text/plain') {
                const text = cleanText(new TextDecoder().decode(r.payload));
                if (text)
                    return {kind: 'text', text};
            }
        }
    }
    return {kind: records?.length ? 'unsupported' : 'empty'};
}
