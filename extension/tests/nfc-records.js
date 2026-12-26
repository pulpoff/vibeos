// What an NFC tag is for (nfc-records.sh):
//
//   allowed     web, phone number, message, mail and map links: a link, with its scheme in lower case
//   refused     any other scheme (file:, javascript:, intent:, an app's own, data:, content:), a web link without a
//               host, spaces, control characters or direction marks in a link, one too long, a number with * or #
//               (also escaped: %23), an empty one
//   records     the first usable record: a refused link is a text (with Copy) not a link; a Text record; a vCard
//               (any of its types, a parameter after it, too big refused); a text/plain one; records of no use
//               skipped; none: empty; only unusable ones: unsupported; control characters out of a text
import System from 'system';

import {classify, cleanText, linkScheme, MAX_CONTACT, MAX_LINK, MAX_TEXT} from './nfcrecords.js';

let failures = 0;
function check(name, got, want) {
    const ok = JSON.stringify(got) === JSON.stringify(want);
    print(ok ? 'PASS' : 'FAIL', name, ok ? '' : `got ${JSON.stringify(got)}, want ${JSON.stringify(want)}`);
    if (!ok)
        failures++;
}

const allowed = [
    ['https://example.org/menu', 'https'],
    ['HTTPS://EXAMPLE.ORG', 'https'],
    ['http://example.org:8080/a?b=c#d', 'http'],
    ['tel:+1-555-0100', 'tel'],
    ['tel:(030)1234567', 'tel'],
    ['tel:+15550100;ext=12', 'tel'],
    ['tel:///+4930123', 'tel'],
    ['sms:+15550100', 'sms'],
    ['sms:+15550100?body=Hello%20there', 'sms'],
    ['mailto:someone@example.org?subject=Hi', 'mailto'],
    ['geo:52.52,13.405', 'geo'],
];
for (const [uri, scheme] of allowed)
    check(`allowed: ${uri}`, linkScheme(uri), scheme);

const refused = [
    'file:///home/user/.ssh/id_ed25519',
    'FILE:///etc/passwd',
    'javascript:alert(1)',
    'intent://scan/#Intent;scheme=zxing;end',
    'data:text/html,<script>alert(1)</script>',
    'content://contacts/people',
    'smb://server/share',
    'ftp://example.org/file',
    'vibeos-settings:wifi',
    'x-scheme-handler:foo',
    'https://',
    'https:///path',
    'http:example.org',
    'https://example.org/a b',
    'https://example.org/\ttab',
    'https://example.org/\u0000',
    'https://evil.example/‮gro.elpmaxe',
    'https://example.org/​',
    `https://example.org/${'a'.repeat(MAX_LINK)}`,
    'tel:*#06#',
    'tel:**21*5550100#',
    'tel:%2A%2321%23',
    'tel:+1555%230',
    'tel:',
    'tel:abc',
    'sms:*100#',
    'sms:%2A100%23?body=x',
    'mailto:',
    'geo:',
    'https:',
    '',
    'example.org',
    '://example.org',
];
for (const uri of refused)
    check(`refused: ${JSON.stringify(uri).slice(0, 60)}`, linkScheme(uri), null);
check('refused: not a string', linkScheme(null), null);

// records
const link = uri => ({type: 'URI', uri});
const bytes = text => new TextEncoder().encode(text);
check('records: a link', classify([link('https://example.org')]),
    {kind: 'link', uri: 'https://example.org', scheme: 'https'});
check('records: a Smart Poster\'s link', classify([{type: 'SmartPoster', uri: 'tel:+15550100', text: 'Call us'}]),
    {kind: 'link', uri: 'tel:+15550100', scheme: 'tel'});
check('records: a refused link is a text', classify([link('file:///etc/passwd')]),
    {kind: 'text', text: 'file:///etc/passwd'});
check('records: a USSD number is a text', classify([link('tel:*#06#')]), {kind: 'text', text: 'tel:*#06#'});
check('records: a text', classify([{type: 'Text', text: '  Wi-Fi: Guest\r\npassword 1234 '}]),
    {kind: 'text', text: 'Wi-Fi: Guest\npassword 1234'});
check('records: a text without its control characters', cleanText('a\u0007b\u001bc\u0085d\te'), 'ab' + 'cd\te');
check('records: a text no longer than MAX_TEXT', cleanText('x'.repeat(MAX_TEXT + 10)).length, MAX_TEXT);
check('records: the first usable one', classify([{type: 'AAR'}, {type: 'Text', text: ''}, link('mailto:a@b.c'),
    {type: 'Text', text: 'later'}]), {kind: 'link', uri: 'mailto:a@b.c', scheme: 'mailto'});
const card = bytes('BEGIN:VCARD\r\nVERSION:3.0\r\nFN:Test Person\r\nEND:VCARD\r\n');
for (const mime of ['text/vcard', 'text/x-vcard', 'text/directory', 'TEXT/VCARD; charset=utf-8']) {
    const got = classify([{type: 'MIME', mime, payload: card}]);
    check(`records: a contact (${mime})`, [got.kind, got.payload?.length], ['contact', card.length]);
}
check('records: a contact too big', classify([{type: 'MIME', mime: 'text/vcard',
    payload: new Uint8Array(MAX_CONTACT + 1)}]).kind, 'unsupported');
check('records: a contact with no payload', classify([{type: 'MIME', mime: 'text/vcard', payload: null}]).kind,
    'unsupported');
check('records: text/plain', classify([{type: 'MIME', mime: 'text/plain', payload: bytes('hello')}]),
    {kind: 'text', text: 'hello'});
check('records: a Wi-Fi pairing', classify([{type: 'MIME', mime: 'application/vnd.wfa.wsc',
    payload: bytes('\u0010\u000e')}]).kind, 'unsupported');
check('records: an Android app\'s record alone', classify([{type: 'AAR'}]).kind, 'unsupported');
check('records: an empty tag', classify([]).kind, 'empty');
check('records: none at all', classify(null).kind, 'empty');

print(failures ? `${failures} FAILED` : 'all passed');
System.exit(failures ? 1 : 0);
