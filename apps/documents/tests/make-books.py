#!/usr/bin/python3 -I
# make-books.py OUTDIR BOOKS: the books, office documents and text files the tests open, written here (zipfile, no
# library of the formats) from text written for the tests, so that what they hold is known exactly. All of it CC0-1.0
# (tests/books/SOURCES):
#   book-uk.epub   EPUB 3 in Ukrainian: three chapters (Полярна зоря, Велика Ведмедиця, Чумацький Шлях), a cover
#                  (a red PNG), a contents (nav and NCX), a link from chapter 1 to chapter 3, title and author
#   book-en.epub   EPUB 2 in English, the source of the Kindle books in BOOKS (calibre made them: SOURCES)
#   book-he.fb2    FictionBook in Hebrew (right to left), UTF-8: two sections, a cover (a blue PNG), the author's
#                  names in title-info
#   book-uk.fbz    FictionBook in Ukrainian, in windows-1251, zipped
#   text-uk.txt    plain text in Ukrainian, windows-1251, its lines wrapped at 60 characters, paragraphs by blank lines
#   text-en.txt    plain text in English, UTF-8
#   notes.docx     Word: a heading, two paragraphs
#   moons.xlsx     Excel: a sheet of three planets and their moons (the words in the shared strings)
#   slides.pptx    PowerPoint: two slides
#   log.odt        OpenDocument text: a title, a heading, styled words, a centred paragraph, a numbered list in a list,
#                  a table, a footnote, a link, a picture (a red PNG, half the text's width), a page break; a
#                  comment, a tracked deletion and hidden text that are not shown
#   moons.ods      OpenDocument spreadsheet: the planets' sheet (numbers, the rows and columns repeated to the
#                  sheet's end, as LibreOffice writes them), an empty sheet, a sheet of notes
#   slides.odp     OpenDocument presentation: two slides (a title, a list, a picture), speaker notes not shown
#   log.fodt       a flat OpenDocument text in Ukrainian, its picture in it (base64)
#   notes.doc, moons.xls   copied from BOOKS (LibreOffice made them of notes.docx and moons.xlsx: SOURCES)
#   pages.xps      XPS: two pages, 300x400 and 400x300 px (1/96 in), each a filled square
#   book.azw3, book.mobi, book-both.mobi   copied from BOOKS (KF8, MOBI 6, and both in one)
#   drm.mobi       book.mobi marked as encrypted (Mobipocket DRM): it is not opened
# The tests' expectations (tests/test-books.c) follow the text below.
import os
import shutil
import struct
import sys
import zipfile
import zlib


def png(width, height, rgb):
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    rows = b''.join(b'\0' + bytes(rgb) * width for _ in range(height))
    return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0))
            + chunk(b'IDAT', zlib.compress(rows)) + chunk(b'IEND', b''))


def xml_escape(text):
    return text.replace('&', '&amp;').replace('<', '&lt;').replace('>', '&gt;')


# ---- the texts ----------------------------------------------------------------------------------------------------

UK_CHAPTERS = [
    ('ch1', 'Полярна зоря', [
        'Полярна зоря стоїть над північним небосхилом майже нерухомо, і тому мандрівники віддавна знаходили за нею '
        'шлях додому. Її легко впізнати: вона найяскравіша в сузір\'ї Малої Ведмедиці.',
        'Якщо ви загубилися вночі в степу, знайдіть Ківш, проведіть уявну лінію через дві крайні зорі — і вона '
        'приведе вас до Полярної.',
        'Далі про світлу смугу через усе небо — у розділі <a href="ch3.xhtml#milky">Чумацький Шлях</a>.',
    ]),
    ('ch2', 'Велика Ведмедиця', [
        'Сім яскравих зір Великої Ведмедиці складаються у Ківш, який видно цілий рік. Восени він низько над '
        'обрієм, а навесні — високо над головою.',
        'Наші прабабусі називали ці зорі Возом і казали, що їх запрягають, коли настає ніч.',
    ]),
    ('ch3', 'Чумацький Шлях', [
        '<span id="milky">Галактика</span>, у якій ми живемо, видна з Землі як бліда смуга через усе небо. Чумаки, '
        'що возили сіль із Криму, орієнтувалися за нею, і звідти її назва.',
        'Ґанок старої хати, їжак у траві, євшан-зілля на узбіччі — так пахне серпнева ніч під Чумацьким Шляхом.',
    ]),
]

EN_CHAPTERS = [
    ('ch1', 'The Pole Star', [
        'Polaris stands almost still above the northern horizon, and so travellers have long found their way home '
        'by it. It is the brightest star of the Little Bear.',
        'Lost at night on the plain, find the Plough, draw a line through its two end stars, and it leads you to '
        'Polaris.',
    ]),
    ('ch2', 'The Great Bear', [
        'The seven bright stars of the Great Bear make the Plough, seen the whole year round. In autumn it is low '
        'over the horizon; in spring, high overhead.',
        'The lighthouse keeper counted them every evening before he lit the lamp.',
    ]),
    ('ch3', 'The Milky Way', [
        'The galaxy we live in is seen from Earth as a pale band across the whole sky.',
        'On an August night far from town it is bright enough to cast a shadow.',
    ]),
]

HE_SECTIONS = [
    ('כוכב הצפון', [
        'כוכב הצפון עומד כמעט ללא תנועה מעל האופק הצפוני, ולכן מטיילים מצאו לפיו את דרכם הביתה.',
        'הוא הכוכב הבהיר ביותר בקבוצת הדובה הקטנה.',
    ]),
    ('שביל החלב', [
        'הגלקסיה שבה אנו חיים נראית מן הארץ כפס חיוור על פני כל השמים.',
        'בלילה של אוגוסט, הרחק מן העיר, הוא בהיר מספיק כדי להטיל צל.',
    ]),
]

UK_FBZ = [
    ('Осіння ніч', [
        'Ґанок старої хати пахне яблуками. Їжак шурхотить у листі, а над садом сходить місяць.',
        'Євшан-зілля сохне під стріхою, і вся хата спить, крім кота, що стежить за зорями.',
    ]),
]

UK_TEXT = ('Їжак у тумані\n\n'
           'Ввечері їжак ішов до ведмежати рахувати зорі. Вони сідали на колоду й, попиваючи чай з малиновим '
           'варенням, дивилися на небо. Зорі висіли над дахом, і ведмежа казало, що вони ближчі, ніж здається.\n\n'
           'Того вечора над полем стояв густий туман, і в ньому їжак побачив білого коня. Він подумав: якщо кінь '
           'ляже спати, то чи захлинеться він туманом? І пішов униз, у туман, щоб подивитися.\n\n'
           'Ґанок, на якому чекало ведмежа, світився ліхтарем крізь туман, і їжак знайшов дорогу назад за цим '
           'світлом.\n')

EN_TEXT = ('A Night Walk\n\n'
           'The lighthouse keeper walked up the hill every evening to count the stars before he lit the lamp. '
           'There were always more of them than the night before, he said, though the almanac disagreed.\n\n'
           'One night the fog came in from the sea and hid them all. He counted the foghorns instead, and wrote '
           'the number in the log beside the stars he had not seen.\n')


def wrap(text, width=60):
    out = []
    for paragraph in text.split('\n\n'):
        line = ''
        for word in paragraph.split():
            if line and len(line) + 1 + len(word) > width:
                out.append(line)
                line = word
            else:
                line = word if not line else line + ' ' + word
        out.append(line)
        out.append('')
    return '\n'.join(out)


# ---- EPUB --------------------------------------------------------------------------------------------------------

def epub(path, chapters, lang, title, author, cover_rgb, version):
    # each chapter longer than a tablet's page: its paragraphs, then forty times a filler
    filler = {
        'uk': 'Ця сторінка лише заповнює книжку, щоб у ній було кілька сторінок.',
        'en': 'This paragraph only fills the book, so that it has a few pages.',
    }[lang]
    with zipfile.ZipFile(path, 'w') as z:
        z.writestr(zipfile.ZipInfo('mimetype'), 'application/epub+zip', compress_type=zipfile.ZIP_STORED)
        z.writestr('META-INF/container.xml', '<?xml version="1.0"?>\n'
                   '<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">'
                   '<rootfiles><rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/>'
                   '</rootfiles></container>')
        z.writestr('OEBPS/images/cover.png', png(60, 90, cover_rgb))
        z.writestr('OEBPS/style.css', 'p { text-indent: 1.5em; margin: 0; }\nh1 { font-size: 1.6em; }\n')
        manifest = ['<item id="cover-image" href="images/cover.png" media-type="image/png"%s/>'
                    % (' properties="cover-image"' if version == 3 else ''),
                    '<item id="css" href="style.css" media-type="text/css"/>',
                    '<item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>']
        spine = []
        points = []
        for i, (name, heading, paragraphs) in enumerate(chapters):
            body = ''.join('<p>%s</p>\n' % p for p in paragraphs) + ('<p>%s</p>\n' % filler) * 40
            z.writestr('OEBPS/%s.xhtml' % name,
                       '<?xml version="1.0" encoding="UTF-8"?>\n<html xmlns="http://www.w3.org/1999/xhtml" '
                       'xml:lang="%s" lang="%s"><head><title>%s</title><link rel="stylesheet" href="style.css" '
                       'type="text/css"/></head><body><h1 id="top">%s</h1>\n%s</body></html>'
                       % (lang, lang, heading, heading, body))
            manifest.append('<item id="%s" href="%s.xhtml" media-type="application/xhtml+xml"/>' % (name, name))
            spine.append('<itemref idref="%s"/>' % name)
            points.append('<navPoint id="p%d" playOrder="%d"><navLabel><text>%s</text></navLabel>'
                          '<content src="%s.xhtml"/></navPoint>' % (i + 1, i + 1, heading, name))
        if version == 3:
            manifest.append('<item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>')
            z.writestr('OEBPS/nav.xhtml',
                       '<?xml version="1.0" encoding="UTF-8"?>\n<html xmlns="http://www.w3.org/1999/xhtml" '
                       'xmlns:epub="http://www.idpf.org/2007/ops"><head><title>%s</title></head><body>'
                       '<nav epub:type="toc"><ol>%s</ol></nav></body></html>'
                       % (title, ''.join('<li><a href="%s.xhtml">%s</a></li>' % (n, h) for n, h, _ in chapters)))
        z.writestr('OEBPS/toc.ncx', '<?xml version="1.0" encoding="UTF-8"?>\n'
                   '<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1"><head>'
                   '<meta name="dtb:uid" content="vibeos-test-%s"/></head><docTitle><text>%s</text></docTitle>'
                   '<navMap>%s</navMap></ncx>' % (lang, title, ''.join(points)))
        z.writestr('OEBPS/content.opf', '<?xml version="1.0" encoding="UTF-8"?>\n'
                   '<package xmlns="http://www.idpf.org/2007/opf" version="%d.0" unique-identifier="id">'
                   '<metadata xmlns:dc="http://purl.org/dc/elements/1.1/">'
                   '<dc:identifier id="id">vibeos-test-%s</dc:identifier><dc:title>%s</dc:title>'
                   '<dc:creator>%s</dc:creator><dc:language>%s</dc:language>'
                   '<meta name="cover" content="cover-image"/>%s</metadata>'
                   '<manifest>%s</manifest><spine toc="ncx">%s</spine></package>'
                   % (version, lang, title, author, lang,
                      '<meta property="dcterms:modified">2026-12-22T00:00:00Z</meta>' if version == 3 else '',
                      ''.join(manifest), ''.join(spine)))


# ---- FictionBook -------------------------------------------------------------------------------------------------

def fb2(sections, lang, title, first, last, cover_rgb, encoding):
    import base64
    cover = ''
    binary = ''
    if cover_rgb:
        cover = '<coverpage><image l:href="#cover.png"/></coverpage>'
        binary = '<binary id="cover.png" content-type="image/png">%s</binary>' % base64.b64encode(
            png(60, 90, cover_rgb)).decode()
    body = ''.join('<section><title><p>%s</p></title>%s</section>'
                   % (heading, ''.join('<p>%s</p>' % xml_escape(p) for p in paragraphs))
                   for heading, paragraphs in sections)
    text = ('<?xml version="1.0" encoding="%s"?>\n'
            '<FictionBook xmlns="http://www.gribuser.ru/xml/fictionbook/2.0" xmlns:l="http://www.w3.org/1999/xlink">'
            '<description><title-info><genre>sf</genre><author><first-name>%s</first-name><last-name>%s</last-name>'
            '</author><book-title>%s</book-title>%s<lang>%s</lang></title-info></description>'
            '<body><title><p>%s</p></title>%s</body>%s</FictionBook>\n'
            % (encoding, first, last, title, cover, lang, title, body, binary))
    return text.encode(encoding)


# ---- Office ------------------------------------------------------------------------------------------------------

RELS = ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n'
        '<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">%s</Relationships>')
OFFICE_DOC = 'http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument'


def rel(rid, kind, target):
    return '<Relationship Id="%s" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/%s" ' \
           'Target="%s"/>' % (rid, kind, target)


def types(overrides):
    return ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n'
            '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
            '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
            '<Default Extension="xml" ContentType="application/xml"/>%s</Types>'
            % ''.join('<Override PartName="%s" ContentType="%s"/>' % o for o in overrides))


def docx(path):
    w = 'xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"'

    def para(text, style=None):
        props = '<w:pPr><w:pStyle w:val="%s"/></w:pPr>' % style if style else ''
        return '<w:p>%s<w:r><w:t xml:space="preserve">%s</w:t></w:r></w:p>' % (props, text)
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('[Content_Types].xml', types([(
            '/word/document.xml',
            'application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml')]))
        z.writestr('_rels/.rels', RELS % ('<Relationship Id="rId1" Type="%s" Target="word/document.xml"/>'
                                           % OFFICE_DOC))
        z.writestr('word/_rels/document.xml.rels', RELS % '')
        z.writestr('word/document.xml', '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n'
                   '<w:document %s><w:body>%s%s%s</w:body></w:document>'
                   % (w, para('Lighthouse notes', 'Heading1'),
                      para('The lamp was lit at dusk and the keeper counted the stars before he climbed the stairs.'),
                      para('In the fog he counted the foghorns instead.')))


def xlsx(path):
    rows = [('Planet', 'Moons'), ('Earth', 1), ('Mars', 2), ('Jupiter', 95)]
    # the words in the shared strings, as Excel writes them
    strings = [v for row in rows for v in row if isinstance(v, str)]

    def cell(ref, value):
        if isinstance(value, int):
            return '<c r="%s"><v>%d</v></c>' % (ref, value)
        return '<c r="%s" t="s"><v>%d</v></c>' % (ref, strings.index(value))
    sheet = ''.join('<row r="%d">%s</row>' % (i + 1, ''.join(cell('%s%d' % ('AB'[j], i + 1), v)
                                                               for j, v in enumerate(row)))
                    for i, row in enumerate(rows))
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('[Content_Types].xml', types([
            ('/xl/workbook.xml', 'application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml'),
            ('/xl/worksheets/sheet1.xml', 'application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml'),
            ('/xl/sharedStrings.xml', 'application/vnd.openxmlformats-officedocument.spreadsheetml.sharedStrings+xml')]))
        z.writestr('_rels/.rels', RELS % ('<Relationship Id="rId1" Type="%s" Target="xl/workbook.xml"/>'
                                           % OFFICE_DOC))
        z.writestr('xl/_rels/workbook.xml.rels', RELS % (rel('rId1', 'worksheet', 'worksheets/sheet1.xml')
                                                          + rel('rId2', 'sharedStrings', 'sharedStrings.xml')))
        z.writestr('xl/sharedStrings.xml', '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n'
                   '<sst xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" count="%d" '
                   'uniqueCount="%d">%s</sst>' % (len(strings), len(strings),
                                                  ''.join('<si><t>%s</t></si>' % t for t in strings)))
        z.writestr('xl/workbook.xml', '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n'
                   '<workbook xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" '
                   'xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships">'
                   '<sheets><sheet name="Moons" sheetId="1" r:id="rId1"/></sheets></workbook>')
        z.writestr('xl/worksheets/sheet1.xml', '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n'
                   '<worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main">'
                   '<sheetData>%s</sheetData></worksheet>' % sheet)


def pptx(path):
    ns = ('xmlns:a="http://schemas.openxmlformats.org/drawingml/2006/main" '
          'xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships" '
          'xmlns:p="http://schemas.openxmlformats.org/presentationml/2006/main"')

    def slide(title, text):
        def shape(i, words, y):
            return ('<p:sp><p:nvSpPr><p:cNvPr id="%d" name="Text %d"/><p:cNvSpPr txBox="1"/><p:nvPr/></p:nvSpPr>'
                    '<p:spPr><a:xfrm><a:off x="457200" y="%d"/><a:ext cx="8229600" cy="1143000"/></a:xfrm>'
                    '<a:prstGeom prst="rect"><a:avLst/></a:prstGeom></p:spPr><p:txBody><a:bodyPr/><a:lstStyle/>'
                    '<a:p><a:r><a:rPr lang="en-GB" sz="%d"/><a:t>%s</a:t></a:r></a:p></p:txBody></p:sp>'
                    % (i, i, y, 4000 if i == 2 else 2400, words))
        return ('<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n<p:sld %s><p:cSld><p:spTree>'
                '<p:nvGrpSpPr><p:cNvPr id="1" name=""/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr/>'
                '%s%s</p:spTree></p:cSld></p:sld>' % (ns, shape(2, title, 457200), shape(3, text, 2286000)))
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('[Content_Types].xml', types([
            ('/ppt/presentation.xml',
             'application/vnd.openxmlformats-officedocument.presentationml.presentation.main+xml'),
            ('/ppt/slides/slide1.xml', 'application/vnd.openxmlformats-officedocument.presentationml.slide+xml'),
            ('/ppt/slides/slide2.xml', 'application/vnd.openxmlformats-officedocument.presentationml.slide+xml')]))
        z.writestr('_rels/.rels', RELS % ('<Relationship Id="rId1" Type="%s" Target="ppt/presentation.xml"/>'
                                           % OFFICE_DOC))
        z.writestr('ppt/_rels/presentation.xml.rels', RELS % (rel('rId2', 'slide', 'slides/slide1.xml')
                                                               + rel('rId3', 'slide', 'slides/slide2.xml')))
        z.writestr('ppt/presentation.xml', '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n'
                   '<p:presentation %s><p:sldIdLst><p:sldId id="256" r:id="rId2"/><p:sldId id="257" r:id="rId3"/>'
                   '</p:sldIdLst><p:sldSz cx="9144000" cy="6858000"/><p:notesSz cx="6858000" cy="9144000"/>'
                   '</p:presentation>' % ns)
        z.writestr('ppt/slides/slide1.xml', slide('Night sky', 'What we see from the lighthouse'))
        z.writestr('ppt/slides/slide2.xml', slide('Polaris', 'The star that does not move'))


# ---- OpenDocument -------------------------------------------------------------------------------------------------

ODF_NS = ('xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0" '
          'xmlns:style="urn:oasis:names:tc:opendocument:xmlns:style:1.0" '
          'xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0" '
          'xmlns:table="urn:oasis:names:tc:opendocument:xmlns:table:1.0" '
          'xmlns:draw="urn:oasis:names:tc:opendocument:xmlns:drawing:1.0" '
          'xmlns:fo="urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0" '
          'xmlns:xlink="http://www.w3.org/1999/xlink" xmlns:dc="http://purl.org/dc/elements/1.1/" '
          'xmlns:meta="urn:oasis:names:tc:opendocument:xmlns:meta:1.0" '
          'xmlns:svg="urn:oasis:names:tc:opendocument:xmlns:svg-compatible:1.0" '
          'xmlns:presentation="urn:oasis:names:tc:opendocument:xmlns:presentation:1.0" office:version="1.3"')
XML = '<?xml version="1.0" encoding="UTF-8"?>\n'

ODF_STYLES = ('<office:styles>'
              '<style:default-style style:family="paragraph"><style:text-properties fo:font-size="12pt" '
              'fo:language="%s" fo:country="%s"/></style:default-style>'
              '<style:style style:name="Standard" style:family="paragraph"/>'
              '<style:style style:name="Heading" style:family="paragraph" style:parent-style-name="Standard">'
              '<style:text-properties fo:font-size="14pt"/></style:style>'
              '<style:style style:name="Title" style:family="paragraph" style:parent-style-name="Heading">'
              '<style:paragraph-properties fo:text-align="center"/>'
              '<style:text-properties fo:font-size="200%%" fo:font-weight="bold"/></style:style>'
              '<style:style style:name="Heading_20_1" style:display-name="Heading 1" style:family="paragraph" '
              'style:parent-style-name="Heading"><style:text-properties fo:font-size="130%%" '
              'fo:font-weight="bold"/></style:style>'
              '<text:list-style style:name="Numbering_20_123"><text:list-level-style-number text:level="1" '
              'style:num-format="1"/><text:list-level-style-bullet text:level="2" text:bullet-char="•"/>'
              '</text:list-style>'
              '</office:styles>'
              '<office:automatic-styles><style:page-layout style:name="pm1"><style:page-layout-properties '
              'fo:page-width="21.001cm" fo:page-height="29.7cm" fo:margin-left="2cm" fo:margin-right="2cm"/>'
              '</style:page-layout></office:automatic-styles>')


def odf_zip(path, mimetype, content, styles, meta, files=()):
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr(zipfile.ZipInfo('mimetype'), mimetype, compress_type=zipfile.ZIP_STORED)
        z.writestr('META-INF/manifest.xml', XML + '<manifest:manifest xmlns:manifest="urn:oasis:names:tc:'
                   'opendocument:xmlns:manifest:1.0" manifest:version="1.3"><manifest:file-entry '
                   'manifest:full-path="/" manifest:media-type="%s"/></manifest:manifest>' % mimetype)
        z.writestr('content.xml', content)
        z.writestr('styles.xml', XML + '<office:document-styles %s>%s</office:document-styles>' % (ODF_NS, styles))
        z.writestr('meta.xml', XML + '<office:document-meta %s><office:meta>%s</office:meta></office:document-meta>'
                   % (ODF_NS, meta))
        z.writestr('Thumbnails/thumbnail.png', png(4, 4, (0, 0, 0)))
        for name, data in files:
            z.writestr(name, data)


LOG_AUTOMATIC = ('<office:automatic-styles>'
                 '<style:style style:name="P1" style:family="paragraph" style:parent-style-name="Standard">'
                 '<style:paragraph-properties fo:text-align="center"/></style:style>'
                 '<style:style style:name="P2" style:family="paragraph" style:parent-style-name="Standard">'
                 '<style:paragraph-properties fo:break-before="page"/></style:style>'
                 '<style:style style:name="T1" style:family="text"><style:text-properties fo:font-weight="bold"/>'
                 '</style:style>'
                 '<style:style style:name="T2" style:family="text"><style:text-properties fo:font-style="italic"/>'
                 '</style:style>'
                 '<style:style style:name="T3" style:family="text"><style:text-properties text:display="none"/>'
                 '</style:style>'
                 '</office:automatic-styles>')


def log_odt(path):
    body = ('<text:tracked-changes><text:changed-region text:id="c1"><text:deletion><text:p>DELETED WORDS</text:p>'
            '</text:deletion></text:changed-region></text:tracked-changes>'
            '<text:p text:style-name="Title">Lighthouse log</text:p>'
            '<text:h text:style-name="Heading_20_1" text:outline-level="1">The first night</text:h>'
            '<text:p text:style-name="Standard">The <text:span text:style-name="T1">lamp</text:span> was lit at '
            '<text:span text:style-name="T2">dusk</text:span><text:change text:change-id="c1"/>, and the keeper'
            '<text:s text:c="2"/>wrote it down<text:note text:id="n1" text:note-class="footnote">'
            '<text:note-citation>1</text:note-citation><text:note-body><text:p>Every night, in ink.</text:p>'
            '</text:note-body></text:note>.<office:annotation><dc:creator>A</dc:creator><text:p>A COMMENT'
            '</text:p></office:annotation><text:span text:style-name="T3">HIDDEN WORDS</text:span></text:p>'
            '<text:p text:style-name="P1">Night one</text:p>'
            '<text:list text:style-name="Numbering_20_123"><text:list-item><text:p>Wind</text:p></text:list-item>'
            '<text:list-item><text:p>Fog</text:p><text:list><text:list-item><text:p>Thick fog</text:p>'
            '</text:list-item></text:list></text:list-item><text:list-item><text:p>Stars</text:p></text:list-item>'
            '</text:list>'
            '<table:table table:name="Ships"><table:table-column table:number-columns-repeated="2"/>'
            '<table:table-row><table:table-cell office:value-type="string"><text:p>Hour</text:p></table:table-cell>'
            '<table:table-cell office:value-type="string"><text:p>Ships</text:p></table:table-cell></table:table-row>'
            '<table:table-row><table:table-cell office:value-type="string"><text:p>21:00</text:p></table:table-cell>'
            '<table:table-cell office:value-type="float" office:value="2"><text:p>2</text:p></table:table-cell>'
            '</table:table-row>'
            '<table:table-row><table:table-cell office:value-type="string"><text:p>23:00</text:p></table:table-cell>'
            '<table:table-cell office:value-type="float" office:value="5"><text:p>5</text:p></table:table-cell>'
            '</table:table-row></table:table>'
            '<text:p text:style-name="Standard">The lamp from the shore:<draw:frame draw:name="Image1" '
            'text:anchor-type="as-char" svg:width="8.5cm" svg:height="4.25cm"><draw:image xlink:href="Pictures/'
            'red.png" xlink:type="simple"/><svg:title>red.png</svg:title></draw:frame></text:p>'
            '<text:p text:style-name="Standard">More at <text:a xlink:type="simple" xlink:href="https://vibeos.top/">'
            'the VibeOS site</text:a>.</text:p>'
            '<text:p text:style-name="P2">Second page starts here.</text:p>')
    content = (XML + '<office:document-content %s>%s<office:body><office:text>%s</office:text></office:body>'
               '</office:document-content>' % (ODF_NS, LOG_AUTOMATIC, body))
    odf_zip(path, 'application/vnd.oasis.opendocument.text', content, ODF_STYLES % ('en', 'GB'),
            '<dc:title>Lighthouse log</dc:title><meta:initial-creator>VibeOS tests</meta:initial-creator>'
            '<dc:language>en-GB</dc:language>', [('Pictures/red.png', png(200, 100, (230, 20, 20)))])


def moons_ods(path):
    def cell(value):
        if isinstance(value, int):
            return ('<table:table-cell office:value-type="float" office:value="%d"><text:p>%d</text:p>'
                    '</table:table-cell>' % (value, value))
        return '<table:table-cell office:value-type="string"><text:p>%s</text:p></table:table-cell>' % value
    rows = [('Planet', 'Moons'), ('Earth', 1), ('Mars', 2), ('Jupiter', 95)]
    # as LibreOffice ends a sheet: the rest of each row and the rest of the rows, repeated
    planets = ''.join('<table:table-row>%s%s<table:table-cell table:number-columns-repeated="16382"/>'
                      '</table:table-row>' % (cell(a), cell(b)) for a, b in rows)
    planets += ('<table:table-row table:number-rows-repeated="1048572"><table:table-cell '
                'table:number-columns-repeated="16384"/></table:table-row>')
    body = ('<table:table table:name="Moons"><table:table-column table:number-columns-repeated="16384"/>%s'
            '</table:table>'
            '<table:table table:name="Empty"><table:table-row table:number-rows-repeated="1048576"><table:table-cell '
            'table:number-columns-repeated="16384"/></table:table-row></table:table>'
            '<table:table table:name="Notes"><table:table-row>%s</table:table-row></table:table>'
            % (planets, cell('Counted by hand')))
    content = (XML + '<office:document-content %s><office:body><office:spreadsheet>%s</office:spreadsheet>'
               '</office:body></office:document-content>' % (ODF_NS, body))
    odf_zip(path, 'application/vnd.oasis.opendocument.spreadsheet', content, ODF_STYLES % ('en', 'GB'),
            '<dc:title>Moons</dc:title>')


def slides_odp(path):
    def page(name, title, items, picture=False, notes=''):
        frames = ('<draw:frame presentation:class="title" svg:width="25cm" svg:height="3cm"><draw:text-box>'
                  '<text:p>%s</text:p></draw:text-box></draw:frame>' % title)
        frames += ('<draw:frame presentation:class="outline" svg:width="25cm" svg:height="10cm"><draw:text-box>'
                   '<text:list>%s</text:list></draw:text-box></draw:frame>'
                   % ''.join('<text:list-item><text:p>%s</text:p></text:list-item>' % i for i in items))
        if picture:
            frames += ('<draw:frame svg:width="7cm" svg:height="7cm"><draw:image xlink:href="Pictures/blue.png"/>'
                       '</draw:frame>')
        return ('<draw:page draw:name="%s">%s<presentation:notes><draw:frame><draw:text-box><text:p>%s</text:p>'
                '</draw:text-box></draw:frame></presentation:notes></draw:page>' % (name, frames, notes))
    body = (page('page1', 'Night sky', ['What we see from the lighthouse', 'Stars and ships'], True,
                 'SPEAKER NOTE') + page('page2', 'Polaris', ['The star that does not move']))
    content = (XML + '<office:document-content %s><office:body><office:presentation>%s</office:presentation>'
               '</office:body></office:document-content>' % (ODF_NS, body))
    styles = ODF_STYLES.replace('fo:page-width="21.001cm"', 'fo:page-width="28cm"') % ('en', 'GB')
    odf_zip(path, 'application/vnd.oasis.opendocument.presentation', content, styles, '<dc:title>Night sky</dc:title>',
            [('Pictures/blue.png', png(100, 100, (20, 20, 230)))])


def log_fodt():
    import base64
    picture = base64.b64encode(png(40, 40, (20, 160, 20))).decode('ascii')
    # pretty-printed, as LibreOffice writes a flat file: the spaces between the elements are no text
    return (XML + '<office:document %s office:mimetype="application/vnd.oasis.opendocument.text">\n'
            ' <office:meta>\n  <dc:title>Журнал маяка</dc:title>\n </office:meta>\n %s\n %s\n'
            ' <office:body>\n  <office:text>\n'
            '   <text:h text:outline-level="1">Перша ніч</text:h>\n'
            '   <text:p text:style-name="P1">Ліхтар засвітили <text:span text:style-name="T1">ввечері</text:span>.'
            '</text:p>\n'
            '   <text:p><draw:frame svg:width="4cm" svg:height="4cm"><draw:image>\n    <office:binary-data>%s'
            '</office:binary-data>\n   </draw:image></draw:frame></text:p>\n'
            '  </office:text>\n </office:body>\n</office:document>\n'
            % (ODF_NS, ODF_STYLES % ('uk', 'UA'), LOG_AUTOMATIC, picture)).encode('utf-8')


# ---- XPS ---------------------------------------------------------------------------------------------------------

def xps(path):
    pages = [(300, 400, '#FF0000'), (400, 300, '#0000FF')]
    with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('[Content_Types].xml', '<?xml version="1.0" encoding="UTF-8"?>\n'
                   '<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">'
                   '<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>'
                   '<Default Extension="fdseq" ContentType="application/vnd.ms-package.xps-fixeddocumentsequence+xml"/>'
                   '<Default Extension="fdoc" ContentType="application/vnd.ms-package.xps-fixeddocument+xml"/>'
                   '<Default Extension="fpage" ContentType="application/vnd.ms-package.xps-fixedpage+xml"/></Types>')
        z.writestr('_rels/.rels', RELS % ('<Relationship Id="R1" Type="http://schemas.microsoft.com/xps/2005/06/'
                                           'fixedrepresentation" Target="/FixedDocSeq.fdseq"/>'))
        z.writestr('FixedDocSeq.fdseq', '<FixedDocumentSequence xmlns="http://schemas.microsoft.com/xps/2005/06">'
                   '<DocumentReference Source="/Documents/1/FixedDoc.fdoc"/></FixedDocumentSequence>')
        z.writestr('Documents/1/FixedDoc.fdoc', '<FixedDocument xmlns="http://schemas.microsoft.com/xps/2005/06">%s'
                   '</FixedDocument>' % ''.join('<PageContent Source="/Documents/1/Pages/%d.fpage"/>' % (i + 1)
                                                for i in range(len(pages))))
        for i, (w, h, colour) in enumerate(pages):
            # a square of the colour in the middle, half the shorter side
            s = min(w, h) // 2
            x, y = (w - s) // 2, (h - s) // 2
            z.writestr('Documents/1/Pages/%d.fpage' % (i + 1),
                       '<FixedPage xmlns="http://schemas.microsoft.com/xps/2005/06" Width="%d" Height="%d" '
                       'xml:lang="en-GB"><Path Fill="%s" Data="M %d,%d L %d,%d %d,%d %d,%d Z"/></FixedPage>'
                       % (w, h, colour, x, y, x + s, y, x + s, y + s, x, y + s))


# ---- Kindle ------------------------------------------------------------------------------------------------------

def drm(source, path):
    data = bytearray(open(source, 'rb').read())
    # record 0's offset in the record list (after the PDB header of 78 bytes); its PalmDOC header's encryption at 12
    record0 = struct.unpack('>I', data[78:82])[0]
    data[record0 + 12:record0 + 14] = struct.pack('>H', 2)
    open(path, 'wb').write(data)


def main():
    out, books = sys.argv[1], sys.argv[2]
    epub(os.path.join(out, 'book-uk.epub'), UK_CHAPTERS, 'uk', 'Зоряне небо', 'Тести VibeOS', (220, 20, 20), 3)
    epub(os.path.join(out, 'book-en.epub'), EN_CHAPTERS, 'en', 'The night sky', 'VibeOS tests', (20, 160, 20), 2)
    open(os.path.join(out, 'book-he.fb2'), 'wb').write(
        fb2(HE_SECTIONS, 'he', 'שמי הלילה', 'צוות', 'VibeOS', (20, 20, 220), 'UTF-8'))
    with zipfile.ZipFile(os.path.join(out, 'book-uk.fbz'), 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('book-uk.fb2', fb2(UK_FBZ, 'uk', 'Осіння ніч', 'Тести', 'VibeOS', None, 'windows-1251'))
    open(os.path.join(out, 'text-uk.txt'), 'wb').write(wrap(UK_TEXT).encode('windows-1251'))
    open(os.path.join(out, 'text-en.txt'), 'wb').write(EN_TEXT.encode('utf-8'))
    docx(os.path.join(out, 'notes.docx'))
    xlsx(os.path.join(out, 'moons.xlsx'))
    pptx(os.path.join(out, 'slides.pptx'))
    xps(os.path.join(out, 'pages.xps'))
    log_odt(os.path.join(out, 'log.odt'))
    moons_ods(os.path.join(out, 'moons.ods'))
    slides_odp(os.path.join(out, 'slides.odp'))
    open(os.path.join(out, 'log.fodt'), 'wb').write(log_fodt())
    for name in ('book.azw3', 'book.mobi', 'book-both.mobi', 'notes.doc', 'moons.xls'):
        shutil.copyfile(os.path.join(books, name), os.path.join(out, name))
    drm(os.path.join(books, 'book.mobi'), os.path.join(out, 'drm.mobi'))


main()
