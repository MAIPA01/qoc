#!/usr/bin/env python3
"""Summary of the coverage report of qoc (target coverage_report_qoc-tests) and the check of minimal values.

Usage: python3 tools/coverage/check_coverage.py <build dir> [min lines] [min functions] [min branches] [--badge <file>]
Prints a Markdown table (lines, functions, branches, regions in % of the code of both libraries, of the library for C++ and
of the library for C) and fails when a value of both libraries together is below its minimum. --badge writes the shields.io
endpoint JSON of the line coverage.
"""
import argparse, glob, json, os, pathlib, re, shutil, subprocess, sys

IGNORE = r'[\\/](projects|tests|examples|benchmarks|third_party|_deps)[\\/]'


def llvm_cov():
    for name in (os.environ.get('LLVM_COV', ''), 'llvm-cov-18', 'llvm-cov'):
        if name and shutil.which(name):
            return name
    sys.exit('llvm-cov not found (set LLVM_COV)')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('build')
    parser.add_argument('minimums', nargs='*', type=float, default=[])
    parser.add_argument('--badge')
    args = parser.parse_args()

    build = pathlib.Path(args.build)
    profdata = build / 'coverage_report' / 'coverage.profdata'
    if not profdata.exists():
        sys.exit(f'{profdata} not found: build the target coverage_report_qoc-tests first')
    # tests first: llvm-cov uses the first program with a function; the code of a shared library is not in the programs
    programs = [p for folder, name in (('tests', 'qoc-*test*'), ('examples', 'qoc-example-*'), ('projects/cli', 'qoc'),
                                 ('src/c', 'libqoc_c.so'))
                for p in sorted(glob.glob(str(build / folder / name)), key=lambda p: (len(p), p))
                if os.access(p, os.X_OK) and pathlib.Path(p).is_file()]
    objects = [programs[0]] + [arg for p in programs[1:] for arg in ('-object', p)]
    summary = json.loads(subprocess.run([llvm_cov(), 'export', '-summary-only', f'-instr-profile={profdata}',
                                         f'-ignore-filename-regex={IGNORE}', *objects],
                                        capture_output=True, text=True, check=True).stdout)
    kinds = ('lines', 'functions', 'branches', 'regions')
    parts = {'Libraries': '', 'Library for C++': r'[\\/]cpp[\\/]include[\\/]', 'Library for C': r'[\\/]src[\\/]c[\\/]'}
    values = {}
    for part, pattern in parts.items():
        files = [f for f in summary['data'][0]['files'] if re.search(pattern, f['filename'])]
        covered = {kind: sum(f['summary'][kind]['covered'] for f in files) for kind in kinds}
        count = {kind: sum(f['summary'][kind]['count'] for f in files) for kind in kinds}
        values[part] = {kind: 100.0 * covered[kind] / count[kind] if count[kind] else 100.0 for kind in kinds}

    print('### Coverage\n')
    print('| | Lines | Functions | Branches | Regions |')
    print('|---|---|---|---|---|')
    for part, part_values in values.items():
        print(f'| {part} | ' + ' | '.join(f'{part_values[k]:.1f}%' for k in kinds) + ' |')

    if args.badge:
        percent = values['Libraries']['lines']
        color = 'brightgreen' if percent >= 90 else 'green' if percent >= 75 else 'yellow' if percent >= 60 else 'red'
        pathlib.Path(args.badge).write_text(json.dumps(
            {'schemaVersion': 1, 'label': 'coverage', 'message': f'{percent:.1f}%', 'color': color}))

    failed = [f'{kind} {values["Libraries"][kind]:.1f}% < {minimum}%'
              for kind, minimum in zip(('lines', 'functions', 'branches'), args.minimums) if values['Libraries'][kind] < minimum]
    if failed:
        print('\n**Coverage below the minimum:** ' + ', '.join(failed))
        print('::error::Coverage below the minimum: ' + ', '.join(failed), file=sys.stderr)
        sys.exit(1)


if __name__ == '__main__':
    main()
