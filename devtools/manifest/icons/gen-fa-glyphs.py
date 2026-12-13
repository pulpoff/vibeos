#!/usr/bin/env python3
"""Writes ../vd-icon-glyphs.c: the Font Awesome 4.7 glyphs an app's icon may use, as SVG paths.

Font Awesome 4.7's font is by Dave Gandy, under the SIL Open Font License 1.1 (https://fontawesome.com/v4/license/);
its glyph outlines are kept here in that licence (see icons/LICENSE-FontAwesome.txt). Run on a machine with
fonts-font-awesome (Debian) and python3-fonttools:

    gen-fa-glyphs.py /usr/share/fonts-font-awesome > ../vd-icon-glyphs.c

Each glyph is normalised: y down, its bounding box at 0,0, whole font units. The icon (vd-icon.c) scales and centres it.
"""
import re, sys
from fontTools.ttLib import TTFont
from fontTools.pens.svgPathPen import SVGPathPen
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.boundsPen import BoundsPen

# name, then the words of an app's name that make it the default (vd-icon.c looks at them in this order)
GLYPHS = """
calculator calculator calc tip tax math
calendar calendar agenda planner schedule
camera camera photo photos
clock-o clock time timer alarm stopwatch watch
cloud cloud weather
sun-o sun
moon-o moon night sleep
music music song songs player
headphones headphones podcast audio
microphone microphone voice record recorder
play-circle play video
film film movie movies cinema
picture-o picture image images gallery
book book books reader library
bookmark bookmark bookmarks
pencil pencil draw sketch paint
edit edit write writer notes note memo notepad
file-text file document documents text
folder folder files
envelope envelope mail email
comment comment chat message messenger
comments comments forum
phone phone dial dialer call
map-marker marker place places location gps
map map maps navigation navi
compass compass
globe globe web browser world
search search find finder
star star favorite favorites rating
heart heart love like health
home home house
gamepad game games play
trophy trophy score scores quiz
puzzle-piece puzzle
magic magic wizard
flask flask science lab chemistry
lightbulb-o idea ideas light lamp
bell bell reminder reminders notification
lock lock secure password vault
key key keys
shield shield security privacy
cog settings setting config
wrench tools tool utility
bolt bolt energy power battery flash
fire fire burn calories
leaf leaf plant plants garden nature eco
tree tree forest
paw pet pets dog cat animal
coffee coffee cafe tea
cutlery recipe recipes food meal kitchen restaurant
shopping-cart shop shopping cart store groceries
credit-card card cards payment bank
money money budget expense expenses cash finance wallet
line-chart chart stats statistics analytics
bar-chart bars report
pie-chart pie
database database data
cloud-download download downloads
rocket rocket launch space
plane plane flight flights travel trip
car car drive driving taxi
bicycle bike bicycle cycling
bus bus transit
train train metro
ship ship boat
heartbeat heartbeat pulse fitness workout
medkit medkit medical medicine pills
user user profile account
users users people team contacts friends
graduation-cap school learn learning study education course
language language translate translator dictionary
quote-left quote quotes
list list todo todos tasks checklist
check-square check done
tag tag tags label
gift gift gifts
flag flag
bug bug debug
code code coder developer
terminal terminal shell console
mobile mobile phone
laptop laptop computer
tint water drink
umbrella umbrella rain
thermometer-half temperature thermometer
lemon-o lemon
paint-brush brush color colors
scissors scissors cut
eye eye view viewer
television tv
wifi wifi network
bluetooth bluetooth
signal signal
battery-full battery
sliders sliders equalizer mixer
random random shuffle dice
refresh refresh sync
repeat repeat loop
exchange exchange convert converter unit units
percent percent
hourglass-half hourglass
anchor anchor
diamond diamond gem
smile-o smile emoji mood
hand-peace-o peace
life-ring help support
info-circle info about
question-circle question
exclamation-triangle warning alert
trash trash bin
paper-plane send
rss feed news rss
newspaper-o newspaper press
barcode barcode scanner
qrcode qr
ticket ticket tickets
suitcase suitcase luggage
building building office
university university
bed bed
motorcycle motorcycle
truck truck delivery
futbol-o soccer football
beer beer
birthday-cake birthday cake
fighter-jet jet
paint-brush paint
""".strip().splitlines()

root = sys.argv[1] if len(sys.argv) > 1 else '/usr/share/fonts-font-awesome'
css = open(root + '/css/font-awesome.css').read()
codes = {}
for sel, code in re.findall(r'((?:\.fa-[a-z0-9-]+:before,?\s*)+)\{\s*content:\s*"\\([0-9a-f]+)"', css):
    for n in re.findall(r'\.fa-([a-z0-9-]+):before', sel):
        codes[n] = int(code, 16)
font = TTFont(root + '/fonts/fontawesome-webfont.ttf')
cmap = font.getBestCmap()
gs = font.getGlyphSet()

out = []
seen = set()
for line in GLYPHS:
    parts = line.split()
    name, words = parts[0], parts[1:]
    if name in seen:
        continue
    if name not in codes:
        sys.exit('no such glyph: ' + name)
    seen.add(name)
    g = gs[cmap[codes[name]]]
    bp = BoundsPen(gs)
    g.draw(bp)
    x0, y0, x1, y1 = bp.bounds
    sp = SVGPathPen(gs, ntos=lambda v: ('%d' % round(v)))
    # y flipped, the box's corner at 0,0
    g.draw(TransformPen(sp, (1, 0, 0, -1, -x0, y1)))
    d = sp.getCommands()
    out.append((name, words, round(x1 - x0), round(y1 - y0), d))

print('/* vd-icon-glyphs.c: made by icons/gen-fa-glyphs.py from Font Awesome 4.7 (SIL OFL 1.1, Dave Gandy). Do not edit. */')
print('#include "vd-icon.h"\n')
print('const VdIconGlyph vd_icon_glyphs[] = {')
for name, words, w, h, d in out:
    ws = ' '.join(words)
    print('  { "%s", "%s", %d, %d,\n    "%s" },' % (name, ws, w, h, d))
print('  { NULL, NULL, 0, 0, NULL }\n};')
