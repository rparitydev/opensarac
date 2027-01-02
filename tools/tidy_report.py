#!/usr/bin/env python3
"""Readability measures and style checks of OpenSARAC's C++ code (clang-tidy with .clang-tidy, clang-format).

Two modes:
  tidy_report.py [--build DIR] [--json FILE]
      Runs clang-tidy over every translation unit of src/ and tests/ and counts the readability measures: single-letter
      names per area (without the pairs and groups .clang-tidy cannot see, see allowed_short_name), functions over 150 lines, functions with a cognitive complexity over 60, magic numbers, the test
      hooks in game/world.h, and the findings of every other check.
  tidy_report.py --changed BASE [--build DIR] [--strict]
      Checks only the lines changed since BASE (a commit, e.g. origin/main): clang-format and clang-tidy. Findings are
      printed as warnings (as GitHub annotations inside GitHub Actions); with --strict they fail the run (exit 1),
      except the length and the complexity of a function: they concern the whole function, not the changed line, and
      stay warnings.

The build directory needs compile_commands.json (CMake writes it); by default build-rel, build or build-asan.
Standard library only; run with python3 -I.
"""
import argparse
import concurrent.futures
import glob
import json
import os
import re
import shutil
import subprocess
import sys
from collections import Counter, defaultdict

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..'))
SOURCE_DIRS = ('src', 'tests')
LLVM_DIRS = ['/opt/homebrew/opt/llvm/bin', '/usr/local/opt/llvm/bin']
FINDING = re.compile(r'^(?P<file>[^:\n]+):(?P<line>\d+):(?P<column>\d+): warning: (?P<message>.*) \[(?P<check>[^\]]+)\]$')
NOTE_LINES = re.compile(r'note: (\d+) lines including whitespace and comments')
COMPLEXITY = re.compile(r'has cognitive complexity of (\d+)')
HUNK = re.compile(r'^@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))? @@')
TEST_HOOK = re.compile(r'\bdebug[A-Z]\w*\s*\(')
# checks that measure a whole function: with --strict still only warnings (a changed line in a long function does not
# make it long)
WARN_ONLY = {'readability-function-size', 'readability-function-cognitive-complexity'}
# short names that are obvious in their context (CONTRIBUTING.md, "Style"); .clang-tidy only knows single names
SHORT_NAME = re.compile(r"name '(\w+)' is too short")
PARTNER = {'w': 'h', 'h': 'w'}
CHANNELS = ('r', 'g', 'b')
# a lambda with two parameters a and b of the same type
PAIR_LAMBDA = re.compile(r'\]\s*\(\s*((?:const\s+)?[\w:<>, ]*?)\s*[&*]?\s*a\s*,\s*((?:const\s+)?[\w:<>, ]*?)\s*[&*]?\s*b\s*\)')
RETURN = re.compile(r'\breturn\b([^;]*);')
COMPARISON = re.compile(r'(?<![<>=!-])(?:<=?|>=?|==|!=)(?![<>=])')


def find_tool(name):
    """The tool by its plain name, else the highest versioned name (clang-tidy-18), else in a Homebrew LLVM."""
    found = shutil.which(name)
    if found:
        return found
    versioned = []
    for directory in os.environ.get('PATH', '').split(os.pathsep) + LLVM_DIRS:
        for path in glob.glob(os.path.join(directory, name + '-[0-9]*')):
            version = path.rsplit('-', 1)[1]
            if version.isdigit() and os.access(path, os.X_OK):
                versioned.append((int(version), path))
    if versioned:
        return max(versioned)[1]
    for directory in LLVM_DIRS:
        path = os.path.join(directory, name)
        if os.access(path, os.X_OK):
            return path
    sys.exit(f'tidy_report: {name} not found (install LLVM / clang-tools)')


def build_dir(requested):
    candidates = [requested] if requested else ['build-rel', 'build', 'build-asan']
    for candidate in candidates:
        path = os.path.join(ROOT, candidate)
        if os.path.isfile(os.path.join(path, 'compile_commands.json')):
            return path
    sys.exit('tidy_report: no build directory with compile_commands.json (configure with CMake first)')


def relative(path):
    return os.path.relpath(os.path.abspath(path), ROOT).replace(os.sep, '/')


def is_own_source(rel_path):
    return rel_path.split('/', 1)[0] in SOURCE_DIRS


def translation_units(build):
    with open(os.path.join(build, 'compile_commands.json'), encoding='utf-8') as db_file:
        entries = json.load(db_file)
    units = []
    for entry in entries:
        path = os.path.normpath(os.path.join(entry.get('directory', ''), entry['file']))
        if is_own_source(relative(path)) and path not in units:
            units.append(path)
    return units


def whole_word(name):
    return re.compile(r'(?<![\w.>])' + name + r'(?!\w)')


def allowed_short_name(source_lines, line, message):
    """True for the short names CONTRIBUTING.md allows beside loop counters and x/y/z: w and h of a width and a height
    together, r, g, b (and a) of colour channels together, and a, b of a lambda that compares two values of one type."""
    name = SHORT_NAME.search(message)
    if not name or line > len(source_lines):
        return False
    name, text = name.group(1), source_lines[line - 1]
    if name in PARTNER and whole_word(PARTNER[name]).search(text):
        return True
    nearby = '\n'.join(source_lines[max(0, line - 3):line + 2])
    if name in CHANNELS + ('a',) and all(whole_word(channel).search(nearby) for channel in CHANNELS):
        return True
    if name in ('a', 'b'):
        pair = PAIR_LAMBDA.search(text)
        if pair and pair.group(1).strip() == pair.group(2).strip():
            body = RETURN.search('\n'.join([text[pair.end():]] + source_lines[line:line + 3]))
            return bool(body and COMPARISON.search(body.group(1)))
    return False


def run_tidy(clang_tidy, build, units, extra_checks, jobs):
    """All findings of clang-tidy on these units; findings in headers are counted once."""
    header_filter = '^' + re.escape(ROOT + os.sep) + '(' + '|'.join(SOURCE_DIRS) + ')/'
    command = [clang_tidy, '-p', build, '--quiet', '--header-filter=' + header_filter]
    if extra_checks:
        command.append('--checks=' + extra_checks)

    def one(unit):
        result = subprocess.run(command + [unit], capture_output=True, text=True, errors='replace')
        return result.stdout

    findings = {}
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        for output in pool.map(one, units):
            last = None
            for text_line in output.splitlines():
                match = FINDING.match(text_line)
                if match:
                    rel_path = relative(match['file'])
                    if not is_own_source(rel_path):
                        last = None
                        continue
                    key = (rel_path, int(match['line']), int(match['column']), match['check'])
                    last = findings.setdefault(key, {'message': match['message'], 'lines': None})
                    continue
                note = NOTE_LINES.search(text_line)
                if note and last is not None:
                    last['lines'] = int(note.group(1))
    sources = {}

    def source_lines(rel_path):
        if rel_path not in sources:
            with open(os.path.join(ROOT, rel_path), encoding='utf-8', errors='replace') as source:
                sources[rel_path] = source.read().split('\n')
        return sources[rel_path]
    return {key: finding for key, finding in findings.items()
            if key[3] != 'readability-identifier-length'
            or not allowed_short_name(source_lines(key[0]), key[1], finding['message'])}


def area_of(rel_path):
    parts = rel_path.split('/')
    return parts[1] if parts[0] == 'src' and len(parts) > 2 else parts[0]


def report(args):
    build = build_dir(args.build)
    units = translation_units(build)
    findings = run_tidy(find_tool('clang-tidy'), build, units, 'readability-magic-numbers', args.jobs)

    names_by_area, names_by_file, magic_by_area, other_checks = Counter(), Counter(), Counter(), Counter()
    long_functions, complex_functions = [], []
    for (rel_path, line, _column, check), finding in findings.items():
        if check == 'readability-identifier-length':
            names_by_area[area_of(rel_path)] += 1
            names_by_file[rel_path] += 1
        elif check == 'readability-magic-numbers':
            magic_by_area[area_of(rel_path)] += 1
        elif check == 'readability-function-size':
            long_functions.append((finding['lines'] or 0, f'{rel_path}:{line}', finding['message']))
        elif check == 'readability-function-cognitive-complexity':
            complexity = COMPLEXITY.search(finding['message'])
            complex_functions.append((int(complexity.group(1)) if complexity else 0, f'{rel_path}:{line}'))
        else:
            other_checks[check] += 1
    with open(os.path.join(ROOT, 'src/game/world.h'), encoding='utf-8') as world_header:
        test_hooks = len(TEST_HOOK.findall(world_header.read()))

    long_functions.sort(reverse=True)
    complex_functions.sort(reverse=True)

    def by_dir(entries):
        return Counter(place.split('/', 1)[0] for _value, place, *_rest in entries)
    print(f'translation units: {len(units)}')
    print(f'single-letter names (not loop counters, x/y/z, w/h, colour channels, comparators): {sum(names_by_area.values())}  '
          + ', '.join(f'{area} {count}' for area, count in names_by_area.most_common()))
    print('  most: ' + ', '.join(f'{path} {count}' for path, count in names_by_file.most_common(args.top)))
    long_dirs, complex_dirs = by_dir(long_functions), by_dir(complex_functions)
    over_300 = by_dir([entry for entry in long_functions if entry[0] > 300])
    print(f'functions over 150 lines: src {long_dirs["src"]}, tests {long_dirs["tests"]} '
          f'(over 300: src {over_300["src"]}, tests {over_300["tests"]})')
    for directory in SOURCE_DIRS:
        for lines, place, _message in [entry for entry in long_functions if entry[1].startswith(directory)][:args.top]:
            print(f'  {lines:5} lines  {place}')
    print(f'functions with a cognitive complexity over 60: src {complex_dirs["src"]}, tests {complex_dirs["tests"]}')
    for directory in SOURCE_DIRS:
        for complexity, place in [entry for entry in complex_functions if entry[1].startswith(directory)][:args.top]:
            print(f'  {complexity:5}  {place}')
    print(f'magic numbers: {sum(magic_by_area.values())}  '
          + ', '.join(f'{area} {count}' for area, count in magic_by_area.most_common()))
    print(f'test hooks in game/world.h: {test_hooks}')
    print(f'other findings: {sum(other_checks.values())}')
    for check, count in other_checks.most_common():
        print(f'  {count:5}  {check}')

    if args.json:
        measures = {
            'translation_units': len(units),
            'single_letter_names': dict(names_by_area),
            'functions_over_150_lines': dict(long_dirs),
            'functions_over_300_lines': dict(over_300),
            'functions_over_complexity_60': dict(complex_dirs),
            'long_functions': [[lines, place] for lines, place, _message in long_functions],
            'complex_functions': [[complexity, place] for complexity, place in complex_functions],
            'magic_numbers': dict(magic_by_area),
            'world_test_hooks': test_hooks,
            'other_findings': dict(other_checks),
        }
        with open(args.json, 'w', encoding='utf-8') as json_file:
            json.dump(measures, json_file, indent=2, sort_keys=True)
    return 0


def git(*arguments):
    return subprocess.run(['git', '-C', ROOT, *arguments], capture_output=True, text=True, check=True).stdout


def changed_lines(base, files):
    """For each file the line numbers that differ from BASE (in the current working tree)."""
    lines = defaultdict(set)
    current = None
    for text_line in git('diff', '-U0', '--no-color', base, '--', *files).splitlines():
        if text_line.startswith('+++ '):
            current = text_line[6:] if text_line.startswith('+++ b/') else None
            continue
        hunk = HUNK.match(text_line)
        if hunk and current:
            start, count = int(hunk.group(1)), int(hunk.group(2) or 1)
            lines[current].update(range(start, start + count))
    return lines


def format_findings(base, files):
    """Hunks of `git clang-format --diff` (already limited to the changed lines) as findings."""
    command = [find_tool('git-clang-format'), '--binary', find_tool('clang-format'), '--diff', base, '--', *files]
    output = subprocess.run(command, cwd=ROOT, capture_output=True, text=True).stdout
    findings, current = [], None
    for text_line in output.splitlines():
        if text_line.startswith('+++ '):
            current = text_line[6:] if text_line.startswith('+++ b/') else None
            continue
        hunk = re.match(r'^@@ -(\d+)', text_line)
        if hunk and current:
            findings.append((current, int(hunk.group(1)), 'not formatted like .clang-format (git clang-format)',
                             'clang-format'))
    return findings


def annotate(findings, strict):
    in_actions = os.environ.get('GITHUB_ACTIONS') == 'true'
    for rel_path, line, message, check in sorted(findings):
        kind = 'error' if strict and check not in WARN_ONLY else 'warning'
        if in_actions:
            print(f'::{kind} file={rel_path},line={line},title={check}::{message}')
        else:
            print(f'{rel_path}:{line}: {kind}: {message} [{check}]')


def changed(args):
    files = [path for path in git('diff', '--name-only', '--diff-filter=ACMR', args.changed, '--').split()
             if is_own_source(path) and path.endswith(('.cpp', '.h', '.inc'))]
    if not files:
        print('tidy_report: no changed C++ files')
        return 0
    lines = changed_lines(args.changed, files)
    findings = format_findings(args.changed, [path for path in files if not path.endswith('.inc')])

    build = build_dir(args.build)
    units = translation_units(build)
    stems = {os.path.splitext(path)[0] for path in files}
    selected = [unit for unit in units if os.path.splitext(relative(unit))[0] in stems]
    for (rel_path, line, _column, check), finding in run_tidy(find_tool('clang-tidy'), build, selected, None,
                                                               args.jobs).items():
        if line in lines.get(rel_path, ()):
            findings.append((rel_path, line, finding['message'], check))

    annotate(findings, args.strict)
    failing = [finding for finding in findings if finding[3] not in WARN_ONLY] if args.strict else []
    print(f'tidy_report: {len(findings)} findings on the changed lines of {len(files)} files'
          + (f', {len(failing)} of them fail the run' if args.strict else ' (warnings only)' if findings else ''))
    return 1 if failing else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--build', help='build directory with compile_commands.json')
    parser.add_argument('--changed', metavar='BASE', help='check only the lines changed since this commit')
    parser.add_argument('--strict', action='store_true', help='with --changed: findings fail the run')
    parser.add_argument('--json', metavar='FILE', help='report mode: also write the measures to this file')
    parser.add_argument('--top', type=int, default=8, help='report mode: list this many of each kind')
    parser.add_argument('--jobs', type=int, default=os.cpu_count() or 4)
    args = parser.parse_args()
    return changed(args) if args.changed else report(args)


if __name__ == '__main__':
    sys.exit(main())
