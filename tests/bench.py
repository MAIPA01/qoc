#!/usr/bin/env python3
"""Compares QOC with zstd and RAR on this computer and writes the tables to bench-results.md.

    python tests/bench.py testdata.qoc        test data from an archive (unpacked next to it)
    python tests/bench.py FOLDER              every file and folder inside becomes one row
    python tests/bench.py testdata.qoc matplotlib skimage      compare with zstd and RAR only on these

Build first: cmake --preset release && cmake --build --preset release
zstd and RAR are optional: install zstd, tar and WinRAR/rar to have their columns too.
Only the standard library of Python 3.8 or newer is needed. It takes about 5 to 15 minutes.
"""
import filecmp, glob, os, platform, shutil, subprocess, sys, tarfile, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = '.exe' if os.name == 'nt' else ''
QOC = os.path.join(ROOT, 'build', 'release', 'src', 'qoc' + EXE)
BENCH = os.path.join(ROOT, 'build', 'release', 'tests', 'qoc_bench' + EXE)
WORK = os.path.abspath('bench-tmp')
ORDER = ['kod.py', 'program.bin', 'rekordy.bin', 'wykres.rgba', 'zdjecia.rgb', 'mieszany.bin', 'muzyka.wav', 'film.yuv', 'matplotlib', 'skimage', 'python3.12']


def find(name, *places):
    """Looks for a program in PATH and then in `places`, which may contain * and **."""
    found = [os.path.join(folder.strip('"'), name + EXE) for folder in os.environ.get('PATH', '').split(os.pathsep) if folder]
    for place in places:
        found += sorted(glob.glob(place, recursive=True), reverse=True)  # the newest version first
    found = [path for path in found if os.path.isfile(path)]
    # Programs from usr\bin of MSYS2 and Git pretend to be on Linux, which makes files slow. Only as a last resort.
    slow = [path for path in found if os.name == 'nt' and '/usr/bin/' in path.replace('\\', '/').lower()]
    return next((path for path in found if path not in slow), slow[0] if slow else None)


ZSTD = find('zstd', r'C:\Program Files\zstd\**\zstd.exe', r'C:\Program Files (x86)\zstd\**\zstd.exe')
TAR = find('tar', r'C:\Windows\System32\tar.exe')
RAR = find('rar', r'C:\Program Files\WinRAR\Rar.exe', r'C:\Program Files (x86)\WinRAR\Rar.exe')


def run(*command, cwd=None):
    start = time.perf_counter()
    subprocess.run(command, cwd=cwd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    return time.perf_counter() - start


def pipe(first, second, cwd):  # first | second
    start = time.perf_counter()
    a = subprocess.Popen(first, stdout=subprocess.PIPE)
    b = subprocess.Popen(second, stdin=a.stdout, cwd=cwd)
    a.stdout.close()
    if b.wait() or a.wait():
        raise RuntimeError('unpacking with zstd and tar failed')
    return time.perf_counter() - start


def remove(path):
    for _ in range(20):  # on Windows an antivirus may still hold a new file for a moment
        if not os.path.lexists(path):
            return
        try:
            shutil.rmtree(path) if os.path.isdir(path) else os.remove(path)
        except OSError:
            time.sleep(0.1)


def size_of(path):
    if os.path.isfile(path):
        return os.path.getsize(path)
    return sum(os.path.getsize(os.path.join(d, f)) for d, _, files in os.walk(path) for f in files)


def same(a, b):
    if os.path.isfile(a):
        return filecmp.cmp(a, b, shallow=False)
    names = [os.path.relpath(os.path.join(d, f), a) for d, _, files in os.walk(a) for f in files]
    return all(filecmp.cmp(os.path.join(a, n), os.path.join(b, n), shallow=False) for n in names)


def measure(source, pack, unpack, packs, unpacks=5):
    """Returns one cell of the table: size, packing / unpacking speed. The best of several runs counts."""
    total, packed, out = size_of(source), os.path.join(WORK, 'packed.rar'), os.path.join(WORK, 'out')
    packing, unpacking = [], []
    for _ in range(packs):
        remove(packed)
        packing.append(pack(packed))
    for _ in range(unpacks):
        remove(out)
        os.makedirs(out)
        unpacking.append(unpack(packed, out))
    if not same(source, os.path.join(out, os.path.basename(source))):
        raise RuntimeError('the data came back changed: ' + source)
    pack_speed, unpack_speed = total / 1e6 / min(packing), total / 1e6 / min(unpacking)
    return f'{100 * size_of(packed) / total:.1f}%, {pack_speed:.0f}/{unpack_speed:.0f}' if pack_speed >= 9.5 else f'{100 * size_of(packed) / total:.1f}%, {pack_speed:.1f}/{unpack_speed:.0f}'


def columns(source):
    folder, name = os.path.isdir(source), os.path.basename(source)
    for number, mode in enumerate(('fast', 'high', 'max', 'ultra')):
        yield mode, lambda m=mode, n=number: measure(source, lambda p: run(QOC, 'c', source, p, '-m', m),
                                                     lambda p, o: run(QOC, 'd', p, o if folder else os.path.join(o, name)), 3 if n < 2 else 1)
    if ZSTD and TAR:
        tar = os.path.join(WORK, name + '.tar')
        for title, options in (('zstd -9', ['-9']), ('zstd -22', ['--ultra', '-22', '--long=27'])):
            def pack(p, options=options):
                if folder and not os.path.exists(tar):  # its time does not count
                    with tarfile.open(tar, 'w') as archive:
                        archive.add(source, name)
                return run(ZSTD, *options, '-T0', '-q', '-f', tar if folder else source, '-o', p)

            def unpack(p, o):
                if folder:
                    # No paths for tar: some versions take "C:" for the name of another computer.
                    return pipe([ZSTD, '-d', '--long=27', '-q', '-c', p], [TAR, 'xf', '-'], o)
                return run(ZSTD, '-d', '--long=27', '-q', '-f', p, '-o', os.path.join(o, name))
            yield title, lambda pack=pack, unpack=unpack: measure(source, pack, unpack, 1)
    if RAR:
        for title, options in (('RAR', []), ('RAR solid', ['-s'])):
            yield title, lambda options=options: measure(source, lambda p: run(RAR, 'a', '-idq', '-r', *options, p, name, cwd=os.path.dirname(source)),
                                                         lambda p, o: run(RAR, 'x', '-idq', '-o+', p, o + os.sep), 1)


def processor():
    try:
        if os.name == 'nt':
            import winreg
            with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r'HARDWARE\DESCRIPTION\System\CentralProcessor\0') as key:
                return winreg.QueryValueEx(key, 'ProcessorNameString')[0].strip()
        if sys.platform == 'darwin':
            return subprocess.check_output(['sysctl', '-n', 'machdep.cpu.brand_string'], text=True).strip()
        with open('/proc/cpuinfo') as info:
            return next(line.split(':', 1)[1].strip() for line in info if line.startswith('model name'))
    except Exception:
        return platform.processor() or platform.machine()


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    for program in (QOC, BENCH):
        if not os.path.exists(program):
            sys.exit(f'missing {program}\nBuild first: cmake --preset release && cmake --build --preset release')
    remove(WORK)
    os.makedirs(WORK)
    data = os.path.abspath(sys.argv[1])
    if data.endswith('.qoc'):
        folder = os.path.join(os.path.dirname(data), 'testdata')
        if not os.path.isdir(folder):
            print('unpacking the test data...')
            run(QOC, 'd', data, os.path.dirname(data))
        data = folder
    names = sorted(os.listdir(data), key=lambda n: (ORDER.index(n) if n in ORDER else len(ORDER), n))
    compared = sys.argv[2:] or names
    for name in compared:
        if name not in names:
            sys.exit(f'there is no {name} in {data}')

    lines = [f'Processor: {processor()}, {os.cpu_count()} threads', f'System: {platform.system()} {platform.release()} {platform.machine()}']
    lines += [f'{title}: {path or "not found"}' for title, path in (('zstd', ZSTD), ('tar', TAR), ('RAR', RAR))] + ['']
    print('\n'.join(lines))

    def save():  # after every step, so that nothing is lost if something goes wrong later
        with open('bench-results.md', 'w', encoding='utf-8') as file:
            file.write('\n'.join(lines) + '\n')

    print('in memory, with 1, 2, 4... threads:', flush=True)
    lines += ['In memory, without the disk. Speeds in MB/s for a growing number of threads:', '']
    with subprocess.Popen([BENCH, *(os.path.join(data, n) for n in names)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as bench:
        for line in bench.stdout:
            lines.append(line.decode('utf-8', 'replace').rstrip())
            print(lines[-1], flush=True)
            save()

    lines += ['', 'Every cell: size after packing, speed of packing / unpacking in MB/s (whole program, with the disk).', '']
    for number, name in enumerate(compared):
        source, row = os.path.join(data, name), {}
        for title, cell in columns(source):
            print(f'{name}: {title}', end='', flush=True)
            try:
                row[title] = cell()
            except Exception as error:  # one failure must not waste the rest
                row[title] = 'failed'
                print(f'  {error} {(getattr(error, "stderr", None) or b"").decode("utf-8", "replace").strip()}')
            else:
                print('  ' + row[title])
        if number == 0:
            lines += ['| data | ' + ' | '.join(row) + ' |', '|---' * (len(row) + 1) + '|']
        lines.append(f'| {name} ({size_of(source) / 1e6:.1f} MB) | ' + ' | '.join(row.values()) + ' |')
        save()
    remove(WORK)
    print('Done. The tables are in ' + os.path.abspath('bench-results.md'))


if __name__ == '__main__':
    main()
