#!/usr/bin/env python3
"""import-obdex.py: OBD2's table of trouble codes from OBDex, the open database of generic OBD-II codes.

    apps/obd2/tools/import-obdex.py OBDEX_CHECKOUT

OBDEX_CHECKOUT is a git checkout of https://github.com/foerbsnavi/OBDex. Its data (data/generic/*.yaml: each code's
title and description in English and German, and more) is dedicated to the public domain under CC0 1.0 (its
LICENSE-DATA); its tools are MIT (LICENSE-CODE) and none of them is used here. This script (the app's own) reads the
data and writes apps/obd2/data/codes/:

  - PFX.tsv for each code's first three characters (P03.tsv holds P0300-P03FF): a line a code, sorted, its fields
    tab-separated: the code, its title in English, in German, its description in English, in German. The app loads
    a file when it first needs one of its codes (obd-dtc.c), so a lookup reads a few hundred codes, not 9,500.
  - codes.gresource.xml, the files compressed into the app (/vibeos/Obd2/codes/PFX.tsv).
  - README: where the table came from (the commit) and its licence.

Only each code's title and description are taken. The English titles are put in sentence case, as the app writes
everything ("Fuel Volume Regulator A Control Circuit/Open" becomes "Fuel volume regulator A control circuit/open":
words of capitals, such as EGR, A/C or the letter A, stay); the German ones and the descriptions are unchanged.
"""
import re
import subprocess
import sys
from pathlib import Path

import yaml

HERE = Path(__file__).resolve().parent
OUT = HERE.parent / 'data' / 'codes'
CODE = re.compile(r'^[PCBU][0-3][0-9A-F]{3}$')
KEEP = {'Bluetooth'}  # names, not words: their capital stays


def sentence_case(title):
    """The title with each word after the first in lower case when it is a capitalised word ("Circuit"), not a
    word of capitals ("EGR", "A", "O2", "NOx"); a word's parts between / and - each on their own."""
    words = []
    for i, word in enumerate(title.split(' ')):
        parts = re.split(r'([/-])', word)
        for j, part in enumerate(parts):
            m = re.match(r'^([("\']*)(.*?)([)"\',.:;]*)$', part)
            lead, core, tail = m.groups()
            first = i == 0 and j == 0 and not lead
            if not first and len(core) > 1 and core[0].isupper() and core[1:].islower() and core not in KEEP:
                parts[j] = lead + core.lower() + tail
        words.append(''.join(parts))
    return ' '.join(words)


def field(entry, key, language):
    text = (entry.get(key) or {}).get(language) or ''
    text = ' '.join(str(text).split())
    if '\t' in text:
        raise SystemExit(f'{entry["code"]}: a tab in its {key}')
    return text


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    src = Path(sys.argv[1])
    commit = subprocess.run(['git', '-C', str(src), 'rev-parse', 'HEAD'], capture_output=True, text=True,
                            check=True).stdout.strip()
    licence = (src / 'LICENSE-DATA').read_text(encoding='utf-8')
    if 'CC0 1.0 Universal' not in licence or 'data files' not in licence:
        raise SystemExit('LICENSE-DATA does not dedicate the data files under CC0 1.0: check it before importing')

    rows = {}
    for path in sorted((src / 'data' / 'generic').glob('*.yaml')):
        for entry in yaml.load(path.read_text(encoding='utf-8'), Loader=getattr(yaml, 'CSafeLoader', yaml.SafeLoader)):
            code = str(entry.get('code', '')).upper()
            if not CODE.match(code):
                raise SystemExit(f'{path.name}: "{code}" is not a code')
            title_en = field(entry, 'title', 'en')
            if not title_en:
                continue
            rows[code] = (code, sentence_case(title_en), field(entry, 'title', 'de'),
                          field(entry, 'description', 'en'), field(entry, 'description', 'de'))

    OUT.mkdir(parents=True, exist_ok=True)
    for old in OUT.glob('*.tsv'):
        old.unlink()
    chunks = {}
    for code in sorted(rows):
        chunks.setdefault(code[:3], []).append('\t'.join(rows[code]))
    for prefix, lines in chunks.items():
        (OUT / f'{prefix}.tsv').write_text('\n'.join(lines) + '\n', encoding='utf-8')

    files = '\n'.join(f'    <file compressed="true">{p}.tsv</file>' for p in sorted(chunks))
    (OUT / 'codes.gresource.xml').write_text(
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<!-- made by apps/obd2/tools/import-obdex.py: the trouble codes\' titles and descriptions from OBDex -->\n'
        '<gresources>\n  <gresource prefix="/vibeos/Obd2/codes">\n' + files + '\n  </gresource>\n</gresources>\n',
        encoding='utf-8')
    (OUT / 'README').write_text(f'''\
OBD2's trouble codes: each generic code's title and description, in English and German

Made by apps/obd2/tools/import-obdex.py from OBDex, "the open database of generic OBD-II codes",
https://github.com/foerbsnavi/OBDex at commit {commit}
(its files data/generic/*.yaml; {len(rows)} codes). Run it again on a newer checkout to bring the table up to date.

OBDex's data is dedicated to the public domain under CC0 1.0 Universal
(https://creativecommons.org/publicdomain/zero/1.0/legalcode), as its LICENSE-DATA says; the dedication is
copied below. CC0 asks for no credit; OBDex asks for one if it can be given ("OBD-II code data: obdex (CC0-1.0)"),
and the app's About, the README and debian/copyright give it. The English titles here are put in sentence case;
nothing else is changed.

OBDex's LICENSE-DATA at that commit:

{licence.rstrip()}
''', encoding='utf-8')
    print(f'{len(rows)} codes in {len(chunks)} files, OBDex {commit[:12]}')


if __name__ == '__main__':
    main()
