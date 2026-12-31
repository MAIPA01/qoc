# Comparison with other programs

Nine test inputs together: code, a program, records, photos, music, raw video and three folders. One thread, folders packed with `tar` for the programs that need it.

| Program | Packed size | Packing | Unpacking |
|---|---|---|---|
| lz4 -9 | 47.7% | 29 MB/s | 905 MB/s |
| zstd -3 | 38.9% | 189 MB/s | 770 MB/s |
| zstd -9 | 34.7% | 55 MB/s | 749 MB/s |
| zstd -19 --long=27 | 30.1% | 2.2 MB/s | 514 MB/s |
| brotli -9 | 31.6% | 3.8 MB/s | 283 MB/s |
| xz -6 | 28.0% | 2.1 MB/s | 68 MB/s |
| RAR solid | 26.5% | 7.2 MB/s | 181 MB/s |
| **qoc fast** | 32.4% | 50 MB/s | 308 MB/s |
| **qoc high** | 26.4% | 20 MB/s | 357 MB/s |
| **qoc max** | 24.9% | 7.9 MB/s | 329 MB/s |
| **qoc ultra** | 24.3% | 3.8 MB/s | 326 MB/s |

The advantage comes from raw pixels, sound, video and records. For code `zstd -19` makes smaller files (17.0% against 20.2% for `qoc high` and 17.7% for `qoc ultra`) and unpacks faster. On the three folders `zstd -19 --long=27` and `qoc ultra` are close: 27.3%, 31.9% and 15.9% against 27.8%, 32.2% and 16.6%. A format made for one kind of data also wins: FLAC packs the test music to 33%, `qoc high` to 45%.

## One file from a folder

Normally files of a folder are packed together, because similar files help each other. The price: to get one file, everything before it in its chain has to be unpacked. With `--single` every file is packed on its own, so any of them comes out at once, but the whole is larger. The format is the same.

Measured on a folder like the ones in games: 1918 files, 183 MB, from the [Godot demo projects](https://github.com/godotengine/godot-demo-projects), with images turned into BC1 and BC3 textures. In memory, one thread, one file of 100–300 chosen at random:

| way of packing | size | typical file (4 KB) | slowest file |
|---|---|---|---|
| `high` | 33.4% | 217 ms | 404 ms |
| `fast` | 42.6% | 14 ms | 36 ms |
| `high --single` | 42.7% | 0.011 ms | 1.3 ms |
| `ultra --single` | 41.2% | 0.012 ms | 2.1 ms |
| every file with `zstd -19` | 43.0% | 0.007 ms | 8 ms |
| every file with zip | 48.5% | 0.016 ms | 11 ms |

By kind of file, each one packed on its own:

| kind | `high` | `ultra` | `zstd -19` | zip |
|---|---|---|---|---|
| WAV sound | 46.4% | 44.7% | 63.7% | 72.7% |
| BC1 and BC3 textures | 35.4% | 34.1% | 36.5% | 40.2% |
| GLB models | 26.2% | 22.8% | 23.5% | 32.4% |
| scenes (text) | 18.9% | 18.0% | 16.9% | 18.6% |
| Ogg sound | 93.3% | 92.6% | 92.3% | 99.6% |

`qoc-data-benchmark FOLDER` measures this on your own files. `python benchmarks/compare.py FOLDER --one-file` compares whole
programs with the disk: qoc, RAR, tar and tar with zstd.

## Measure it yourself

    cmake --preset linux-clang-benchmarks        # on Windows: x64-benchmarks
    cmake --build --preset linux-clang-benchmarks
    python benchmarks/compare.py FOLDER          # every file and folder inside becomes one row

The script writes `bench-results.md` with qoc and, if they are installed, zstd and RAR.
