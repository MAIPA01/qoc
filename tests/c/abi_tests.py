"""Uses the shared library for C from Python (ctypes), like other languages do: python abi_tests.py LIBRARY VERSION.

Checks the layout of the structures, that only functions of qoc are exported (Linux) and that a few of them work."""
import ctypes
import shutil
import subprocess
import sys


Progress = ctypes.CFUNCTYPE(ctypes.c_uint8, ctypes.c_void_p, ctypes.c_uint64, ctypes.c_uint64)


class Options(ctypes.Structure):
    _fields_ = [('mode', ctypes.c_int32), ('threads', ctypes.c_uint32), ('password', ctypes.c_char_p),
                ('progress', Progress), ('user_data', ctypes.c_void_p),
                ('package_size', ctypes.c_uint64), ('block', ctypes.c_uint64), ('chunk', ctypes.c_uint64),
                ('unit', ctypes.c_uint32), ('filter', ctypes.c_int32), ('force_unit', ctypes.c_uint8),
                ('single', ctypes.c_uint8), ('reserved', ctypes.c_uint8 * 30)]


def main():
    path, version = sys.argv[1:3]
    qoc = ctypes.CDLL(path)
    major, minor, patch = map(int, version.split('.'))
    assert qoc.qoc_get_version() == major * 10000 + minor * 100 + patch

    for name in ('qoc_get_last_error_message', 'qoc_result_to_string', 'qoc_mode_to_string'):
        getattr(qoc, name).restype = ctypes.c_char_p
    assert qoc.qoc_mode_to_string(3) == b'QOC_MODE_ULTRA'

    data = b'the quick brown fox jumps over the lazy dog ' * 1000
    packed, back = ctypes.c_void_p(), ctypes.c_void_p()
    packed_size, size = ctypes.c_size_t(), ctypes.c_size_t()
    for mode in range(4):
        options = Options(mode=mode, unit=2, chunk=4096, block=1 << 20)
        result = qoc.qoc_pack_memory(data, ctypes.c_size_t(len(data)), ctypes.byref(options), ctypes.byref(packed), ctypes.byref(packed_size))
        assert result == 0, qoc.qoc_get_last_error_message()
        assert packed_size.value < len(data) // 10
        assert qoc.qoc_unpack_memory(packed, packed_size, None, 1, ctypes.byref(back), ctypes.byref(size)) == 0
        assert ctypes.string_at(back, size.value) == data
        qoc.qoc_free(back)
        qoc.qoc_free(packed)
    calls = []

    def follow(_, done, total):
        calls.append((done, total))
        return len(calls) < 2

    options = Options(progress=Progress(follow))
    result = qoc.qoc_pack_memory(data, ctypes.c_size_t(len(data)), ctypes.byref(options), ctypes.byref(packed), ctypes.byref(packed_size))
    assert qoc.qoc_result_to_string(result) == b'QOC_ERROR_CANCELLED' and len(calls) == 2 and calls[0] == (0, len(data))
    wrong = Options()
    wrong.reserved[29] = 1  # the last byte of the structure
    result = qoc.qoc_pack_memory(data, ctypes.c_size_t(len(data)), ctypes.byref(wrong), ctypes.byref(packed), ctypes.byref(packed_size))
    assert qoc.qoc_result_to_string(result) == b'QOC_ERROR_INVALID_ARGUMENT'
    assert b'reserved' in qoc.qoc_get_last_error_message()

    if sys.platform == 'linux' and shutil.which('nm'):
        symbols = subprocess.run(['nm', '-D', '--defined-only', path], capture_output=True, text=True, check=True).stdout
        names = [line.split()[-1] for line in symbols.splitlines()]
        assert names and all(name.startswith('qoc_') for name in names), [name for name in names if not name.startswith('qoc_')]
    print('OK')


main()
