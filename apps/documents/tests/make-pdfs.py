#!/usr/bin/python3 -I
# make-pdfs.py OUTDIR: the PDFs the tests open, written here byte by byte (no PDF library), so that what they hold is
# known exactly:
#   sample.pdf  five A4 pages of text in Helvetica, with an outline (a chapter with a section under it), page labels
#               (i, then 1, 2, ...), a link to page 4 and one to a web page, a coloured figure, and metadata
#   locked.pdf  one page, encrypted with the standard security handler (RC4, 128 bits, revision 3): the user password
#               is "secret", the owner password "owner"
#   sample.pdf.gz  sample.pdf, gzipped
#   comic.cbz   a comic book: three PNG pages in a folder, named so that only a natural order is right (page2 before
#               page10), beside a text file and macOS's leftovers, which are not pages
#   scan.tiff   a TIFF of two pages: 200x100 pixels at 100x50 dpi (so 144x144 points), red; 60x80 at 72 dpi, blue
#   fonts.pdf   text in fonts it does not embed, which the system's must stand in for (tests/test-fonts.c): the 14
#               standard ones and Arial (page 1); Russian in Times, Helvetica and Courier (2); Hebrew in DejaVu Sans
#               (3); Chinese, Japanese and Korean in Adobe's CJK fonts (4). Its viewer preferences say it is read
#               right to left.
# The tests' expectations (tests/test-engine.c) follow the text below: "Polaris" is on pages 1, 3 and 3 again (three
# times), "north star" is split over two lines on page 2, and "Café" is on page 2.
import gzip
import hashlib
import os
import struct
import sys
import zipfile
import zlib

PAD = bytes.fromhex('28BF4E5E4E758A4164004E56FFFA01082E2E00B6D0683E802F0CA9FE6453697A')
A4 = (595, 842)


def esc(text):
    data = text.encode('cp1252')
    return data.replace(b'\\', b'\\\\').replace(b'(', b'\\(').replace(b')', b'\\)')


def rc4(key, data):
    s = list(range(256))
    j = 0
    for i in range(256):
        j = (j + s[i] + key[i % len(key)]) % 256
        s[i], s[j] = s[j], s[i]
    out = bytearray()
    i = j = 0
    for byte in data:
        i = (i + 1) % 256
        j = (j + s[i]) % 256
        s[i], s[j] = s[j], s[i]
        out.append(byte ^ s[(s[i] + s[j]) % 256])
    return bytes(out)


class Writer:
    def __init__(self):
        self.objects = {}
        self.key = None

    def reserve(self):
        n = len(self.objects) + 1
        self.objects[n] = None
        return n

    def put(self, n, body):
        self.objects[n] = body

    def add(self, body):
        n = self.reserve()
        self.put(n, body)
        return n

    def object_key(self, n):
        return hashlib.md5(self.key + n.to_bytes(3, 'little') + b'\0\0').digest()[:min(len(self.key) + 5, 16)]

    def string(self, n, text):
        """a text string of object n: PDFDocEncoding (Latin-1 here), encrypted when the file is"""
        data = text.encode('latin-1')
        if self.key:
            return b'<' + rc4(self.object_key(n), data).hex().encode() + b'>'
        return b'(' + data.replace(b'\\', b'\\\\').replace(b'(', b'\\(').replace(b')', b'\\)') + b')'

    def stream(self, n, data):
        if self.key:
            data = rc4(self.object_key(n), data)
        return b'<< /Length %d >>\nstream\n' % len(data) + data + b'\nendstream'

    def write(self, path, root, info, file_id, encrypt=None):
        out = bytearray(b'%PDF-1.4\n%\xe2\xe3\xcf\xd3\n')
        offsets = {}
        for n in sorted(self.objects):
            offsets[n] = len(out)
            out += b'%d 0 obj\n' % n + self.objects[n] + b'\nendobj\n'
        xref = len(out)
        size = len(self.objects) + 1
        out += b'xref\n0 %d\n0000000000 65535 f \n' % size
        for n in range(1, size):
            out += b'%010d 00000 n \n' % offsets[n]
        out += b'trailer\n<< /Size %d /Root %d 0 R' % (size, root)
        if info:
            out += b' /Info %d 0 R' % info
        if encrypt:
            out += b' /Encrypt %d 0 R' % encrypt
        out += b' /ID [<%s> <%s>] >>\nstartxref\n%d\n%%%%EOF\n' % (file_id.hex().encode(), file_id.hex().encode(), xref)
        with open(path, 'wb') as f:
            f.write(out)


def text_block(x, y, size, lines, font='F1', leading=None):
    leading = leading or size * 1.45
    ops = [b'BT /%s %g Tf %g TL %g %g Td' % (font.encode(), size, leading, x, y)]
    for i, line in enumerate(lines):
        ops.append((b'' if i == 0 else b'T* ') + b'(' + esc(line) + b') Tj')
    ops.append(b'ET')
    return b'\n'.join(ops) + b'\n'


PAGES = [
    {'heading': 'A guide to the night sky', 'size': 26, 'lines': [
        'Notes for a first night out with a pair of binoculars.',
        '',
        'This short guide walks through what can be seen on a clear night away from',
        'town lights: the brightest stars, how to find Polaris, and the planets that',
        'wander between the constellations. Each chapter ends with something to try.',
        '',
        'Chapter 3 is about the planets: go to Chapter 3.',
        'The pictures and the star charts are on vibeos.top.',
    ], 'links': [('page', 3, (72, 600, 300, 16)), ('uri', 'https://vibeos.top/', (72, 582, 300, 16))]},
    {'heading': 'Chapter 1: Finding your way', 'size': 20, 'lines': [
        'Start with the Big Dipper. Its two end stars point the way to the north',
        'star, five times the distance between them. Once you have it, you know',
        'where north is, wherever you are in the northern half of the world.',
        '',
        'Sit somewhere comfortable, a garden chair or the steps of the Café on the',
        'square after it has closed, and give your eyes twenty minutes to get used',
        'to the dark. Red light keeps them that way; white light undoes it at once.',
    ], 'figure': True},
    {'heading': 'Chapter 2: The bright stars', 'size': 20, 'lines': [
        'Polaris is not the brightest star in the sky, only the most useful one.',
        'Sirius, Canopus and Arcturus all outshine it. Polaris stays put while the',
        'others turn around it through the night.',
        '',
        'Section 2.1: Colours',
        'Look at Betelgeuse and then at Rigel: one is orange, the other blue-white.',
        'The colour tells how hot a star is: the blue ones are the hottest.',
    ]},
    {'heading': 'Chapter 3: The planets', 'size': 20, 'lines': [
        'Planets do not twinkle the way stars do. Venus is the brightest point of',
        'light after the Moon, low in the west after sunset or in the east before',
        'dawn. Jupiter shows its four largest moons in binoculars held steady.',
        '',
        'Saturn needs a small telescope for its rings, but it is easy to find: a',
        'steady, pale yellow light along the same band of sky as the others.',
    ]},
    {'heading': 'Notes', 'size': 20, 'lines': [
        'Write down what you saw, the date and the time. After a few nights the',
        'sky becomes a map you can read without the guide.',
    ]},
]


def sample(path):
    w = Writer()
    catalog = w.reserve()
    pages_obj = w.reserve()
    f1 = w.add(b'<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>')
    f2 = w.add(b'<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold /Encoding /WinAnsiEncoding >>')
    page_ids = [w.reserve() for _ in PAGES]
    kids = []
    for i, spec in enumerate(PAGES):
        body = b'0.9 0.93 0.97 rg 0 812 595 30 re f\n'
        body += b'0.35 0.38 0.45 rg\n' + text_block(72, 822, 9, ['A guide to the night sky  -  page %d' % (i + 1)])
        body += b'0.08 0.1 0.18 rg\n' + text_block(72, 760, spec['size'], [spec['heading']], font='F2')
        body += b'0.12 0.12 0.14 rg\n' + text_block(72, 712, 12, spec['lines'], leading=18)
        if spec.get('figure'):
            body += (b'0.05 0.12 0.35 rg 72 300 451 260 re f\n'
                     b'1 0.85 0.2 rg 420 500 m 438 500 450 488 450 470 c 450 452 438 440 420 440 c '
                     b'402 440 390 452 390 470 c 390 488 402 500 420 500 c f\n'
                     b'0.95 0.95 1 rg 140 420 4 4 re f 200 470 3 3 re f 260 380 5 5 re f 330 450 3 3 re f '
                     b'170 340 3 3 re f 300 330 4 4 re f\n'
                     b'0.85 0.3 0.25 rg 72 300 451 30 re f\n'
                     b'1 1 1 rg\n' + text_block(84, 310, 11, ['Figure 1: the evening sky in the west'], font='F2'))
        content = w.reserve()
        w.put(content, w.stream(content, body))
        annots = []
        for kind, target, (x, y, width, height) in spec.get('links', []):
            if kind == 'page':
                dest = b'/Dest [%d 0 R /XYZ 0 %d 0]' % (page_ids[target], A4[1])
            else:
                dest = b'/A << /S /URI /URI (%s) >>' % target.encode()
            annots.append(w.add(b'<< /Type /Annot /Subtype /Link /Rect [%g %g %g %g] /Border [0 0 0] %s >>'
                                % (x, y, x + width, y + height, dest)))
        annot_refs = b' '.join(b'%d 0 R' % a for a in annots)
        w.put(page_ids[i], b'<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                           b'/Resources << /Font << /F1 %d 0 R /F2 %d 0 R >> >> /Contents %d 0 R%s >>'
              % (pages_obj, A4[0], A4[1], f1, f2, content, (b' /Annots [' + annot_refs + b']') if annots else b''))
        kids.append(page_ids[i])
    w.put(pages_obj, b'<< /Type /Pages /Kids [%s] /Count %d >>'
          % (b' '.join(b'%d 0 R' % k for k in kids), len(kids)))

    # the outline: Introduction, Chapter 1, Chapter 2 (with Section 2.1, lower on its page), Chapter 3, Notes
    outline = w.reserve()
    items = [('Introduction', 0, None), ('Chapter 1: Finding your way', 1, None), ('Chapter 2: The bright stars', 2, None),
             ('Chapter 3: The planets', 3, None), ('Notes', 4, None)]
    ids = [w.reserve() for _ in items]
    section = w.reserve()
    for k, (title, page, _) in enumerate(items):
        parts = [b'/Title ' + w.string(ids[k], title), b'/Parent %d 0 R' % outline,
                 b'/Dest [%d 0 R /XYZ 0 %d 0]' % (page_ids[page], A4[1])]
        if k > 0:
            parts.append(b'/Prev %d 0 R' % ids[k - 1])
        if k < len(items) - 1:
            parts.append(b'/Next %d 0 R' % ids[k + 1])
        if k == 2:
            parts.append(b'/First %d 0 R /Last %d 0 R /Count 1' % (section, section))
        w.put(ids[k], b'<< ' + b' '.join(parts) + b' >>')
    w.put(section, b'<< /Title ' + w.string(section, 'Section 2.1: Colours')
          + b' /Parent %d 0 R /Dest [%d 0 R /XYZ 0 640 0] >>' % (ids[2], page_ids[2]))
    w.put(outline, b'<< /Type /Outlines /First %d 0 R /Last %d 0 R /Count %d >>' % (ids[0], ids[-1], len(items) + 1))
    w.put(catalog, b'<< /Type /Catalog /Pages %d 0 R /Outlines %d 0 R /PageMode /UseOutlines '
                   b'/PageLabels << /Nums [0 << /S /r >> 1 << /S /D >>] >> >>' % (pages_obj, outline))
    info = w.reserve()
    w.put(info, b'<< /Title ' + w.string(info, 'A guide to the night sky') + b' /Author ' + w.string(info, 'VibeOS tests')
          + b' /Subject ' + w.string(info, 'Stars and planets') + b' /Creator ' + w.string(info, 'make-pdfs.py')
          + b' /Producer ' + w.string(info, 'make-pdfs.py') + b' /CreationDate ' + w.string(info, 'D:20261217120000Z')
          + b' >>')
    w.write(path, catalog, info, hashlib.md5(b'sample').digest())


def locked(path, user=b'secret', owner=b'owner'):
    file_id = hashlib.md5(b'locked').digest()
    p = -4
    # Algorithm 3: the O entry
    digest = hashlib.md5((owner + PAD)[:32]).digest()
    for _ in range(50):
        digest = hashlib.md5(digest).digest()
    o = rc4(digest[:16], (user + PAD)[:32])
    for i in range(1, 20):
        o = rc4(bytes(b ^ i for b in digest[:16]), o)
    # Algorithm 2: the file's key
    digest = hashlib.md5((user + PAD)[:32] + o + p.to_bytes(4, 'little', signed=True) + file_id).digest()
    for _ in range(50):
        digest = hashlib.md5(digest[:16]).digest()
    key = digest[:16]
    # Algorithm 5: the U entry
    u = rc4(key, hashlib.md5(PAD + file_id).digest())
    for i in range(1, 20):
        u = rc4(bytes(b ^ i for b in key), u)
    u += bytes(16)

    w = Writer()
    w.key = key
    catalog = w.reserve()
    pages_obj = w.reserve()
    f1 = w.add(b'<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>')
    page = w.reserve()
    content = w.reserve()
    w.put(content, w.stream(content, b'0 0 0 rg\n' + text_block(72, 760, 18, ['Locked text: the secret page.'])))
    w.put(page, b'<< /Type /Page /Parent %d 0 R /MediaBox [0 0 595 842] /Resources << /Font << /F1 %d 0 R >> >> '
                b'/Contents %d 0 R >>' % (pages_obj, f1, content))
    w.put(pages_obj, b'<< /Type /Pages /Kids [%d 0 R] /Count 1 >>' % page)
    w.put(catalog, b'<< /Type /Catalog /Pages %d 0 R >>' % pages_obj)
    info = w.reserve()
    w.put(info, b'<< /Title ' + w.string(info, 'Locked sample') + b' >>')
    encrypt = w.add(b'<< /Filter /Standard /V 2 /R 3 /Length 128 /P %d /O <%s> /U <%s> >>'
                    % (p, o.hex().encode(), u.hex().encode()))
    w.write(path, catalog, info, file_id, encrypt)


def png(width, height, rgb):
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    rows = b''.join(b'\0' + bytes(rgb) * width for _ in range(height))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))


def comic(path):
    with zipfile.ZipFile(path, 'w') as z:
        # written out of order: the pages are page1, page2, page10
        z.writestr('book/page10.png', png(40, 60, (0, 0, 255)))
        z.writestr('ComicInfo.xml', '<ComicInfo><Title>A test</Title></ComicInfo>')
        z.writestr('book/page1.png', png(30, 50, (255, 0, 0)))
        z.writestr('__MACOSX/book/._page1.png', b'not a picture')
        z.writestr('book/page2.png', png(20, 40, (0, 255, 0)))


def tiff(path):
    # two pages, each one uncompressed RGB strip; the IFDs after the pixel data
    pages = [(200, 100, (255, 0, 0), (100, 50)), (60, 80, (0, 0, 255), (72, 72))]
    out = bytearray(b'II*\0' + struct.pack('<I', 0))
    ifd_at = []
    for w, h, rgb, (xr, yr) in pages:
        data_at = len(out)
        out += bytes(rgb) * (w * h)
        res_at = len(out)
        out += struct.pack('<IIII', xr, 1, yr, 1)
        bps_at = len(out)
        out += struct.pack('<HHH', 8, 8, 8)
        ifd_at.append((len(out), w, h, data_at, res_at, bps_at))
        entries = [(256, 4, 1, w), (257, 4, 1, h), (258, 3, 3, bps_at), (259, 3, 1, 1), (262, 3, 1, 2),
                   (273, 4, 1, data_at), (277, 3, 1, 3), (278, 4, 1, h), (279, 4, 1, w * h * 3),
                   (282, 5, 1, res_at), (283, 5, 1, res_at + 8), (296, 3, 1, 2)]
        out += struct.pack('<H', len(entries))
        for tag, kind, count, value in entries:
            out += struct.pack('<HHI', tag, kind, count) + struct.pack('<I', value)
        out += struct.pack('<I', 0)
    # the header points at the first IFD, each IFD at the next
    struct.pack_into('<I', out, 4, ifd_at[0][0])
    first_next = ifd_at[0][0] + 2 + 12 * 12
    struct.pack_into('<I', out, first_next, ifd_at[1][0])
    with open(path, 'wb') as f:
        f.write(out)


STANDARD = ['Times-Roman', 'Times-Bold', 'Times-Italic', 'Times-BoldItalic', 'Helvetica', 'Helvetica-Bold',
            'Helvetica-Oblique', 'Helvetica-BoldOblique', 'Courier', 'Courier-Bold', 'Courier-Oblique',
            'Courier-BoldOblique', 'Arial,Bold']
CYRILLIC = 'Съешь же этих мягких французских булок, да выпей чаю'
HEBREW = 'שלום עולם'
CJK = [('STSong-Light', 'GB1', 'UniGB-UCS2-H', 6, '中文简体字'), ('MSung-Light', 'CNS1', 'UniCNS-UCS2-H', 6, '繁體中文字'),
       ('HeiseiKakuGo-W5', 'Japan1', 'UniJIS-UCS2-H', 4, '日本語のテキスト'),
       ('HYSMyeongJo-Medium', 'Korea1', 'UniKS-UCS2-H', 6, '한국어 텍스트')]


def fonts(path):
    w = Writer()
    catalog = w.reserve()
    pages_obj = w.reserve()
    pages = []

    def page(resources, body):
        content = w.reserve()
        w.put(content, w.stream(content, body))
        pages.append(w.add(b'<< /Type /Page /Parent %d 0 R /MediaBox [0 0 595 842] /Resources << /Font << %s >> >> '
                           b'/Contents %d 0 R >>' % (pages_obj, resources, content)))

    # 1: the standard fonts by their names, and Arial (Helvetica's metrics); Symbol's Greek, ZapfDingbats' ticks
    res, body = b'', b''
    for i, name in enumerate(STANDARD):
        subtype = b'TrueType' if ',' in name else b'Type1'
        f = w.add(b'<< /Type /Font /Subtype /%s /BaseFont /%s /Encoding /WinAnsiEncoding >>' % (subtype, name.encode()))
        res += b'/S%d %d 0 R ' % (i, f)
        body += text_block(60, 780 - 40 * i, 18, ['%s: Hamburgefonstiv 0123' % name], font='S%d' % i)
    for i, (name, text) in enumerate([('Symbol', 'abgdpS'), ('ZapfDingbats', '3456H')]):
        f = w.add(b'<< /Type /Font /Subtype /Type1 /BaseFont /%s >>' % name.encode())
        res += b'/Y%d %d 0 R ' % (i, f)
        body += text_block(60, 780 - 40 * (len(STANDARD) + i), 18, [text], font='Y%d' % i)
    page(res, body)
    # 2: Russian, its letters by their glyph names (as Windows-1251 has them)
    differences = b' '.join(b'/uni%04X' % (0x0410 + i) for i in range(64))
    encoding = w.add(b'<< /Type /Encoding /BaseEncoding /WinAnsiEncoding /Differences [192 %s] >>' % differences)
    res, body = b'', b''
    for i, name in enumerate(['Times-Roman', 'Helvetica', 'Courier']):
        f = w.add(b'<< /Type /Font /Subtype /Type1 /BaseFont /%s /Encoding %d 0 R >>' % (name.encode(), encoding))
        res += b'/R%d %d 0 R ' % (i, f)
        line = CYRILLIC.encode('cp1251').replace(b'\\', b'\\\\').replace(b'(', b'\\(').replace(b')', b'\\)')
        body += b'BT /R%d 16 Tf 60 %d Td (%s) Tj ET\n' % (i, 760 - 60 * i, line)
    page(res, body)
    # 3: Hebrew in DejaVu Sans, by glyph names (as Windows-1255), drawn in visual order (right to left); its widths
    # (MuPDF stretches a font it was not given to a PDF's widths: a vav 640 wide would be a block)
    differences = b' '.join(b'/uni%04X' % (0x05D0 + i) for i in range(27))
    widths = [668, 578, 412, 546, 653, 272, 346, 653, 648, 224, 537, 529, 568, 664, 679, 272, 400, 649, 626, 640, 625,
              540, 593, 709, 564, 708, 657]
    descriptor = w.add(b'<< /Type /FontDescriptor /FontName /DejaVuSans /Flags 32 /FontBBox [-1021 -463 1793 1232] '
                       b'/ItalicAngle 0 /Ascent 928 /Descent -236 /CapHeight 729 /StemV 80 >>')
    f = w.add(b'<< /Type /Font /Subtype /TrueType /BaseFont /DejaVuSans /FirstChar 32 /LastChar 250 /Widths [%s] '
              b'/Encoding << /Type /Encoding /BaseEncoding /WinAnsiEncoding /Differences [224 %s] >> '
              b'/FontDescriptor %d 0 R >>' % (b' '.join(b'318' if c == 32 else b'%d' % widths[c - 224] if c >= 224
                                                        else b'600' for c in range(32, 251)), differences, descriptor))
    line = HEBREW[::-1].encode('cp1255')
    page(b'/H0 %d 0 R' % f, b'BT /H0 28 Tf 60 700 Td (%s) Tj ET\n' % line)
    # 4: Chinese (simplified, traditional), Japanese and Korean in Adobe's fonts every reader has a stand-in for
    res, body = b'', b''
    for i, (name, ordering, cmap, flags, text) in enumerate(CJK):
        descriptor = w.add(b'<< /Type /FontDescriptor /FontName /%s /Flags %d /FontBBox [-25 -254 1000 880] '
                           b'/ItalicAngle 0 /Ascent 880 /Descent -120 /CapHeight 880 /StemV 93 >>'
                           % (name.encode(), flags))
        cid = w.add(b'<< /Type /Font /Subtype /CIDFontType0 /BaseFont /%s /CIDSystemInfo << /Registry (Adobe) '
                    b'/Ordering (%s) /Supplement 2 >> /FontDescriptor %d 0 R /DW 1000 >>'
                    % (name.encode(), ordering.encode(), descriptor))
        f = w.add(b'<< /Type /Font /Subtype /Type0 /BaseFont /%s /Encoding /%s /DescendantFonts [%d 0 R] >>'
                  % (name.encode(), cmap.encode(), cid))
        res += b'/C%d %d 0 R ' % (i, f)
        body += b'BT /C%d 28 Tf 60 %d Td <%s> Tj ET\n' % (i, 740 - 70 * i, text.encode('utf-16-be').hex().encode())
    page(res, body)
    w.put(pages_obj, b'<< /Type /Pages /Kids [%s] /Count %d >>' % (b' '.join(b'%d 0 R' % p for p in pages), len(pages)))
    w.put(catalog, b'<< /Type /Catalog /Pages %d 0 R /ViewerPreferences << /Direction /R2L >> >>' % pages_obj)
    w.write(path, catalog, None, hashlib.md5(b'fonts').digest())


def main():
    out = sys.argv[1]
    os.makedirs(out, exist_ok=True)
    sample(os.path.join(out, 'sample.pdf'))
    locked(os.path.join(out, 'locked.pdf'))
    with open(os.path.join(out, 'broken.pdf'), 'wb') as f:
        f.write(b'%PDF-1.4\nthis is not a PDF after all\n')
    with open(os.path.join(out, 'sample.pdf'), 'rb') as f, gzip.open(os.path.join(out, 'sample.pdf.gz'), 'wb') as g:
        g.write(f.read())
    comic(os.path.join(out, 'comic.cbz'))
    tiff(os.path.join(out, 'scan.tiff'))
    fonts(os.path.join(out, 'fonts.pdf'))


main()
