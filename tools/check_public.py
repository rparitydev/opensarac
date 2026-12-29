#!/usr/bin/env python3
"""Checks files meant for the public repository for content that must not be published.

Built-in checks (always):
  - original game files: 'All in one!' containers, Windows executables (MZ/PE), MIDI files
  - non-English documentation is reported with --lang (umlauts / common German words in *.md)
  - broken comment sentences in C/C++ (a word cut out after an opening bracket: "( = 3)", "( ring)", "its - heavy")

Private patterns (only on the developer's machine; the files are never exported):
  - every line of the pattern file (default: re/public_check_patterns.txt) is a regular expression
  - class and function names of a symbol table (--symbols, CSV "addr,name,comment"; class names from "CLASS::")

Usage: check_public.py [--patterns FILE] [--symbols CSV ...] [--lang] PATH...
Exit status 1 when anything was found.
"""
import argparse
import os
import re
import sys

TEXT_EXT = {'.h', '.hpp', '.c', '.cc', '.cpp', '.inc', '.txt', '.md', '.cfg', '.py', '.sh', '.cmake', '.json', '.yml',
            '.yaml', '.toml', '.in', ''}
CODE_EXT = {'.h', '.hpp', '.c', '.cc', '.cpp', '.inc'}
COMMENT_RESIDUE = re.compile(r'\( [=a-z0-9+]|\bits - [a-z]')
GERMAN = re.compile(r'[äöüÄÖÜß]|\b(und|der|die|das|nicht|mit|für|wird|eine?n?|auch|oder|wenn|bei)\b')


def files(paths):
    for p in paths:
        if os.path.isfile(p):
            yield p
        for root, dirs, names in os.walk(p):
            dirs[:] = [d for d in dirs if not d.startswith('.') and d not in ('build', 'out', '__pycache__')]
            for n in names:
                yield os.path.join(root, n)


def private_patterns(pattern_file, symbol_files):
    pats = []
    if pattern_file and os.path.exists(pattern_file):
        for line in open(pattern_file, encoding='utf-8'):
            line = line.rstrip('\n')
            if line and not line.startswith('#'):
                pats.append((re.compile(line), 'pattern'))
    for csv in symbol_files:
        if not os.path.exists(csv):
            continue
        body = open(csv, encoding='utf-8').read()
        classes = set(re.findall(r'"([A-Z][A-Z0-9_]{2,})::', body))
        methods = {m for m in re.findall(r'::([A-Za-z][A-Za-z0-9_]{9,})\(', body) if not m.startswith('operator')}
        # the table's own names (CLASS_Method) of the classes above
        methods |= {n for n in re.findall(r'^0x[0-9a-fA-F]+,([A-Za-z0-9_]+),', body, re.M)
                    if len(n) >= 10 and any(n.startswith(c + '_') for c in classes)}
        if classes:
            alt = '|'.join(sorted(classes, key=len, reverse=True))
            pats.append((re.compile(r'\b(' + alt + r')::'), 'symbol class'))
            # alone only the long compound names (short ones like CITY are also words of the game data)
            long_ = [c for c in classes if '_' in c and len(c) >= 13]
            if long_:
                pats.append((re.compile(r'\b(' + '|'.join(sorted(long_, key=len, reverse=True)) + r')\b'), 'symbol class'))
        if methods:
            pats.append((re.compile(r'\b(' + '|'.join(sorted(methods, key=len, reverse=True)) + r')\b'), 'symbol method'))
    return pats


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--patterns', default='re/public_check_patterns.txt')
    ap.add_argument('--symbols', action='append', default=[])
    ap.add_argument('--lang', action='store_true', help='report German text in *.md files')
    ap.add_argument('--max', type=int, default=20, help='findings shown per check')
    ap.add_argument('paths', nargs='+')
    a = ap.parse_args()
    pats = private_patterns(a.patterns, a.symbols)
    found = {}

    def hit(kind, where):
        found.setdefault(kind, []).append(where)

    for f in files(a.paths):
        try:
            head = open(f, 'rb').read(16)
        except OSError:
            continue
        if head.startswith(b'All in one!'):
            hit('game container', f)
        if head.startswith(b'MZ'):
            hit('windows executable', f)
        if head.startswith(b'MThd'):
            hit('midi file', f)
        if os.path.splitext(f)[1].lower() not in TEXT_EXT:
            continue
        try:
            text = open(f, encoding='utf-8').read()
        except (UnicodeDecodeError, OSError):
            continue
        for n, line in enumerate(text.split('\n'), 1):
            for rx, kind in pats:
                m = rx.search(line)
                if m:
                    hit(kind, f'{f}:{n}: {m.group(0)}')
            comment = line.find('//')
            if comment >= 0 and os.path.splitext(f)[1].lower() in CODE_EXT:
                m = COMMENT_RESIDUE.search(line, comment)
                if m:
                    hit('broken comment', f'{f}:{n}: {m.group(0)}')
            if a.lang and f.endswith('.md') and GERMAN.search(line):
                hit('german text', f'{f}:{n}')
    for kind, where in sorted(found.items()):
        print(f'{kind}: {len(where)}')
        for w in where[:a.max]:
            print('  ' + w)
    return 1 if found else 0


if __name__ == '__main__':
    sys.exit(main())
