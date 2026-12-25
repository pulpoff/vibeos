"""The emoji panel's list (data/emoji.txt) from Unicode's emoji-test.txt (Debian's unicode-data:
/usr/share/unicode/emoji/emoji-test.txt): its fully-qualified emoji without the skin-tone variants, in Telegram's 8
categories.

Usage: python3 -I gen-emoji.py EMOJI_TEST_TXT OUT
"""
import sys
groups = {'Smileys & Emotion': 0, 'People & Body': 0, 'Animals & Nature': 1, 'Food & Drink': 2, 'Activities': 3,
          'Travel & Places': 4, 'Objects': 5, 'Symbols': 6, 'Flags': 7}
cats = [[] for _ in range(8)]
g = None
version = '?'
for line in open(sys.argv[1], encoding='utf-8'):
    line = line.rstrip('\n')
    if line.startswith('# Version:'):
        version = line.split(':', 1)[1].strip()
    if line.startswith('# group:'):
        g = groups.get(line.split(':', 1)[1].strip())
        continue
    if g is None or not line or line.startswith('#') or '; fully-qualified' not in line:
        continue
    name = line.split('#', 1)[1]
    if 'skin tone' in name:
        continue
    cps = line.split(';')[0].split()
    cats[g].append(''.join(chr(int(c, 16)) for c in cps))
with open(sys.argv[2], 'w', encoding='utf-8') as out:
    out.write('# The emoji panel\'s emoji, from Unicode\'s emoji-test.txt %s. Copyright (c) 1991-2023 Unicode, Inc.;\n'
              '# its permission notice: debian/copyright (Unicode-data). Modified: only its fully-qualified emoji,\n'
              '# without the skin-tone variants, regrouped into Telegram\'s 8 categories (one line each, as\n'
              '# EmojiView\'s emojiTitles: Smileys and people, Animals and nature, Food and drink, Activity, Travel and\n'
              '# places, Objects, Symbols, Flags). Made by tg/tools/gen-emoji.py.\n' % version)
    for c in cats:
        out.write(' '.join(c) + '\n')
print([len(c) for c in cats], sum(len(c) for c in cats))
