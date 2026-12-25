#!/usr/bin/python3 -I
"""dpkg-slim.py: dpkg's path filters (path-exclude, path-include) as a root's configuration has them, applied the way
dpkg applies them to what it unpacks. The configuration is ROOT/etc/dpkg/dpkg.cfg.d/* (the names dpkg reads: letters,
digits, "_" and "-", in name order), then ROOT/etc/dpkg/dpkg.cfg; the last rule that matches a path decides, "*"
matches "/" too (fnmatch without FNM_PATHNAME, as dpkg calls it), and a path no rule matches is kept. A directory
or a symbolic link the rules leave out is kept all the same when an include rule's text before its first wildcard
(without a trailing "/") begins its path: dpkg's own reinclusion (src/main/filters.c, filter_should_skip), which keeps
every directory an included file might need, and some more.

  dpkg-slim.py prune ROOT [LOG]   removes from ROOT the files of its packages (ROOT/var/lib/dpkg/info/*.list) that the
                                  rules leave out, and then the directories of its packages the rules leave out that
                                  are empty: what dpkg would not have unpacked had the rules been there first (an image
                                  whose base predates them). A diverted path (either end of a dpkg-divert) is never
                                  touched. LOG gets the paths removed; the last line printed says how many and how much.
  dpkg-slim.py verify ROOT        reads dpkg --verify output on stdin and prints it without the "missing" lines of the
                                  paths the rules leave out: dpkg reports every file a filter left out as missing.
  dpkg-slim.py excluded ROOT      reads paths on stdin, prints those the rules leave out.
"""
import fnmatch
import os
import re
import stat
import sys

NAME = re.compile(r'^[A-Za-z0-9_-]+$')


def rules(root):
    files = []
    d = os.path.join(root, 'etc/dpkg/dpkg.cfg.d')
    if os.path.isdir(d):
        files += [os.path.join(d, n) for n in sorted(os.listdir(d)) if NAME.match(n)]
    files.append(os.path.join(root, 'etc/dpkg/dpkg.cfg'))
    out = []
    for f in files:
        try:
            lines = open(f, encoding='utf-8').read().splitlines()
        except FileNotFoundError:
            continue
        for line in lines:
            line = line.strip()
            if not line or line.startswith('#'):
                continue
            m = re.match(r'^(?:--)?(path-exclude|path-include)(?:=|\s+)(\S.*)$', line)
            if m:
                out.append((m.group(1) == 'path-include', m.group(2).strip()))
    return out


def left_out(path, rs, dir_or_link=False):
    keep = True
    for include, glob in rs:
        if fnmatch.fnmatchcase(path, glob):
            keep = include
    if not keep and dir_or_link:
        for include, glob in rs:
            if include and path.startswith(re.split(r'[*?\[\\]', glob, maxsplit=1)[0].rstrip('/')):
                return False
    return not keep


def diverted(root):
    paths = set()
    try:
        lines = open(os.path.join(root, 'var/lib/dpkg/diversions'), encoding='utf-8', errors='replace').read().splitlines()
    except FileNotFoundError:
        return paths
    for i in range(0, len(lines) - 2, 3):
        paths.add(lines[i])
        paths.add(lines[i + 1])
    return paths


def prune(root, log):
    rs = rules(root)
    if not rs:
        print('dpkg-slim: no path filters in %s/etc/dpkg' % root)
        return 0
    info = os.path.join(root, 'var/lib/dpkg/info')
    paths = set()
    for n in os.listdir(info):
        if n.endswith('.list'):
            for p in open(os.path.join(info, n), encoding='utf-8', errors='surrogateescape').read().splitlines():
                if p.startswith('/') and p != '/.':
                    paths.add(p)
    skip = diverted(root)
    gone, size, dirs = [], 0, []
    for p in sorted(paths):
        if p in skip:
            continue
        full = root.rstrip('/') + p
        try:
            st = os.lstat(full)
        except FileNotFoundError:
            continue
        if not left_out(p, rs, stat.S_ISDIR(st.st_mode) or stat.S_ISLNK(st.st_mode)):
            continue
        if stat.S_ISDIR(st.st_mode):
            dirs.append(p)
            continue
        os.unlink(full)
        gone.append(p)
        size += st.st_blocks * 512
    nd = 0
    for p in sorted(dirs, key=lambda x: -x.count('/')):
        try:
            os.rmdir(root.rstrip('/') + p)
            gone.append(p + '/')
            nd += 1
        except OSError:
            pass	# not empty: a file the rules keep, or one no package has
    if log:
        with open(log, 'w', encoding='utf-8', errors='surrogateescape') as f:
            f.write(''.join(p + '\n' for p in gone))
    print('dpkg-slim: %d files and %d directories removed, %.1f MiB' % (len(gone) - nd, nd, size / 1048576))
    return 0


MISSING = re.compile(r'^missing\s+(?:c\s+)?(/.*)$')


def verify(root):
    rs = rules(root)
    for line in sys.stdin:
        m = MISSING.match(line.rstrip('\n'))
        if m and left_out(m.group(1), rs):
            continue
        sys.stdout.write(line)
    return 0


def excluded(root):
    rs = rules(root)
    for line in sys.stdin:
        p = line.rstrip('\n')
        if p and left_out(p, rs):
            print(p)
    return 0


def main(argv):
    if len(argv) >= 3 and argv[1] == 'prune':
        return prune(argv[2], argv[3] if len(argv) > 3 else None)
    if len(argv) == 3 and argv[1] == 'verify':
        return verify(argv[2])
    if len(argv) == 3 and argv[1] == 'excluded':
        return excluded(argv[2])
    sys.stderr.write(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv))
