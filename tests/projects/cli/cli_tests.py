"""Runs the qoc program like a user does: python cli_tests.py PROGRAM VERSION [--no-encryption].

Every test checks the exit code, the output and the messages of errors."""
import filecmp
import os
import pathlib
import subprocess
import sys
import tempfile
import unittest

PROGRAM = os.path.abspath(sys.argv[1])
VERSION = sys.argv[2]
ENCRYPTION = '--no-encryption' not in sys.argv
RUNNER = os.environ.get('QOC_CLI_RUNNER', '').split()  # for example wine


def equal(a, b):
    """Are two folders the same, with everything inside?"""
    result = filecmp.dircmp(a, b)
    return not (result.left_only or result.right_only or result.diff_files or result.funny_files) and all(
        equal(os.path.join(a, name), os.path.join(b, name)) for name in result.common_dirs)


class Cli(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.base = pathlib.Path(folder.name)
        self.source = self.base / 'żółw'
        (self.source / 'a' / 'empty').mkdir(parents=True)
        (self.source / 'text.txt').write_bytes(b'the quick brown fox ' * 2000)
        (self.source / 'a' / 'gęś.bin').write_bytes(bytes(i * i // 300 % 256 for i in range(50000)))

    def run_qoc(self, *args, code=0, text=None):
        done = subprocess.run([*RUNNER, PROGRAM, *map(str, args)], cwd=self.base, capture_output=True, check=False,
                              input=(text or '').encode())
        output = (done.stdout + done.stderr).decode('utf-8', 'replace').replace('\r\n', '\n')
        self.assertEqual(done.returncode, code, output)
        return output

    def fails(self, message, *args, text=None):
        output = self.run_qoc(*args, code=1, text=text)
        self.assertTrue(output.startswith('Error: '), output)
        self.assertIn(message, output)

    def test_help_and_version(self):
        for args in ([], ['-h'], ['--help'], ['compress', '--help']):
            self.assertIn('qoc compress', self.run_qoc(*args))
        self.assertIn(f'qoc {VERSION}, format version 1', self.run_qoc('--version'))

    def test_folder_comes_back_with_every_option(self):
        for number, options in enumerate(([], ['-m', 'high'], ['--mode=2'], ['-m', 'ultra', '-t', '2'], ['-s', '-m', '1'], ['-c', '1K', '-b', '1M'],
                                          ['-p', '2K'], ['-u', '4'], ['-U', '3'], ['-x'], ['-a'], ['-d'], ['-F'])):
            with self.subTest(options=options):
                output = self.run_qoc('compress', self.source, f'{number}.qoc', *options)
                self.assertIn(' bytes (', output)
                self.assertEqual('packages: ' in output, '-p' in options)
                self.assertEqual(self.run_qoc('d', f'{number}.qoc', f'out{number}'), 'files extracted: 2\n')
                self.assertTrue(equal(self.source, self.base / f'out{number}' / 'żółw'))

    def test_one_file(self):
        self.run_qoc('c', self.source / 'text.txt', 'text.qoc')
        self.assertEqual(self.run_qoc('l', 'text.qoc'), 'one file, 40000 bytes after unpacking\n')
        self.assertEqual(self.run_qoc('d', 'text.qoc', 'back.txt'), '')
        self.assertTrue(filecmp.cmp(self.source / 'text.txt', self.base / 'back.txt', shallow=False))
        self.fails('already exists', 'd', 'text.qoc', 'back.txt')
        self.run_qoc('d', 'text.qoc', 'back.txt', '--overwrite')
        self.fails('overwrite its own source', 'c', 'back.txt', 'back.txt')
        self.fails('overwrite its own source', 'd', 'text.qoc', 'text.qoc')
        self.fails('no paths to choose from', 'd', 'text.qoc', 'other', '-f', 'a')
        self.fails('only makes sense for a folder', 'c', 'back.txt', 'a.qoc', '--single')

    def test_list_and_chosen_files(self):
        os.utime(self.source / 'text.txt', (1000000000, 1000000000))
        self.run_qoc('c', self.source, 'a.qoc')
        output = self.run_qoc('list', 'a.qoc')
        self.assertIn('         40000  2001-09-09 01:46  żółw/text.txt\n', output)
        self.assertIn('files: 2, ', output)
        self.assertEqual(self.run_qoc('d', 'a.qoc', 'out', '-f', 'żółw/a/gęś.bin'), 'files extracted: 1\n')
        self.assertFalse((self.base / 'out' / 'żółw' / 'text.txt').exists())
        self.fails('not in the archive: other', 'd', 'a.qoc', 'out', '--file=other')
        self.fails('already exists', 'd', 'a.qoc', 'out')
        goose = self.base / 'out' / 'żółw' / 'a' / 'gęś.bin'
        goose.write_bytes(b'mine')
        self.assertEqual(self.run_qoc('d', 'a.qoc', 'out', '--keep'), 'files that already existed: 1\nfiles extracted: 1\n')
        self.assertEqual(goose.read_bytes(), b'mine')
        self.assertEqual(self.run_qoc('d', 'a.qoc', 'out', '-o'), 'files extracted: 2\n')
        self.assertTrue(equal(self.source, self.base / 'out' / 'żółw'))
        self.fails('only one of these', 'd', 'a.qoc', 'out', '-o', '-k')

    @unittest.skipUnless(ENCRYPTION, 'built without encryption')
    def test_password(self):
        self.run_qoc('c', self.source, 'a.qoc', '-P', text='zażółć gęślą\n')
        self.assertIn('files: 2', self.run_qoc('l', 'a.qoc', text='zażółć gęślą\r\n'))
        self.run_qoc('d', 'a.qoc', 'out', text='zażółć gęślą')
        self.assertTrue(equal(self.source, self.base / 'out' / 'żółw'))
        self.fails('wrong password', 'l', 'a.qoc', text='zażółć\n')
        self.fails('needs a password', 'l', 'a.qoc', text='\n')
        self.fails('must not be empty', 'c', self.source, 'b.qoc', '--password', text='\n')

    @unittest.skipIf(ENCRYPTION, 'built with encryption')
    def test_without_encryption(self):
        self.fails('without encryption', 'c', self.source, 'a.qoc', '-P', text='a\n')

    def test_errors(self):
        self.run_qoc('c', self.source, 'a.qoc')
        packed = (self.base / 'a.qoc').read_bytes()
        (self.base / 'short.qoc').write_bytes(packed[:-1])
        (self.base / 'bad.qoc').write_bytes(packed[:40] + b'xxxx' + packed[44:])
        self.fails('missing', 'l', 'short.qoc')
        self.fails('damaged', 'd', 'bad.qoc', 'out')
        self.assertFalse((self.base / 'out').exists())
        self.fails('not a QOC file', 'l', self.source / 'text.txt')
        self.fails('cannot open: missing', 'c', 'missing', 'b.qoc')
        self.fails('unknown command: x', 'x', 'a')
        self.fails('unknown option: -z', 'c', 'a', 'b', '-z')
        self.fails('unknown mode', 'c', 'a', 'b', '-m', '7')
        self.fails("'5X' should be a number from", 'c', 'a', 'b', '-c', '5X')
        self.fails("'1G' should be a number from", 'c', 'a', 'b', '-c', '1G')
        self.fails('missing value after -m', 'c', 'a', 'b', '-m')
        self.fails('takes no value: -s', 'c', 'a', 'b', '-s=1')
        self.fails('only one of these', 'c', 'a', 'b', '-x', '-d')
        self.fails('two names', 'c', 'a')
        self.fails('one archive', 'l', 'a', 'b')
        self.fails('only be set when packing', 'd', 'a.qoc', 'b', '-m', '1')
        self.fails('only work when unpacking', 'l', 'a.qoc', '-f', 'a')
        self.fails('only work when unpacking', 'c', 'a', 'b', '-o')


if __name__ == '__main__':
    unittest.main(argv=sys.argv[:1], verbosity=2)
