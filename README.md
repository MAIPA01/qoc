# QOC – Quite OK Compression

A simple and fast format for lossless compression of any data, inspired by QOI. Written in C++23. The only external library is Monocypher, and only encryption needs it.

The format is frozen as version 1: every file packed by this program will stay readable. A future format would get a new name, `qoc2`.

## Who is it for?

QOC is at its best with raw, uncompressed data full of numbers: pixels, sound, video frames, tables, measurements and programs. It is meant for data that is packed once and read many times.

It is a good choice for:

- **Games and programs** that keep a mix of raw assets in one package. If the game loads files one at a time, pack with `--single`: see [one file from a folder](#one-file-from-a-folder). On our test folder it made smaller files than `zstd -19`, thanks to WAV sound and, by a little, textures in BC formats.
- **Measurements and simulations**: records from sensors, scientific arrays, binary logs of any size. Our test records shrink to 12%, while `zstd --ultra -22` stops at 31%.
- **Learning.** The whole format fits on three pages, and the code is short and commented.
- **Your own projects** in C++ that need a small library made of headers only.

Choose something else for:

- **Files that are already compressed**: JPG, PNG, MP4, MP3, ZIP. QOC cannot make them noticeably smaller. The same goes for Ogg sound.
- **Text, source code and ordinary folders.** zstd makes smaller files here, and its quicker modes also unpack faster.
- **Only photos or only music.** A format made for one kind of data wins, for example FLAC for music.
- **Many tiny files packed one by one.** Below 4 KB zstd makes smaller files. Pack them together as a folder instead.
- **Important backups.** The format is new, and only this program can read it.

See [how it compares with other programs](#how-it-compares-with-other-programs) for the numbers.

## Building

You need CMake 3.21, Ninja and Clang 19 or newer.

    cmake --preset release
    cmake --build --preset release
    ctest --preset release

The program is built as `build/release/src/qoc`. The preset `debug` gives a version for debugging in `build/debug`.

If the `clang++` in your system is older than 19, give the name of a newer one: `cmake --preset release -DCMAKE_CXX_COMPILER=clang++-19`.

The first configuration downloads the Monocypher library for encryption. Without internet access, add `-DQOC_ENCRYPTION=OFF`.

GCC 14 works too: `cmake -B build/gcc -DCMAKE_CXX_COMPILER=g++-14`. Tested on Linux; on Windows it builds with Clang and passes the benchmark.

## Usage

    qoc compress   photos photos.qoc              # a folder or a file; short: c
    qoc compress   file file.qoc                  # quick
    qoc compress   file file.qoc -m ultra         # smallest result, slowest
    qoc list       photos.qoc                     # short: l
    qoc decompress photos.qoc where               # short: d
    qoc compress   assets assets.qoc -m high --single   # for quick access to single files
    qoc compress   huge huge.qoc -m high --block 32M    # for a computer with little memory
    qoc decompress photos.qoc where -f photos/cat.png

Modes from the fastest: `fast`, `high`, `max`, `ultra`. All options: `qoc --help`.

## Memory

The program reads, packs and writes the data in blocks of 256 MB, so files and folders may be larger than your memory. Packing 1.9 GB took 0.9 GB of memory in `high` on 2 threads, and unpacking took 0.45 GB or less. `ultra` needs about 50 MB more for every thread. With `--block 32M` packing took 0.2 GB, and the result was larger: 27.8% instead of 22.7%.

## Files

| File | What it holds |
|---|---|
| `src/include/qoc/qoc_files.hpp` | everything together: packing and opening files and folders |
| `src/include/qoc/qoc.hpp` | the format and unpacking, start reading here |
| `src/include/qoc/qoc_encode.hpp` | packing |
| `src/include/qoc/qoc_archive.hpp` | folders |
| `src/include/qoc/qoc_disk.hpp` | packed files that stay on the disk, packages |
| `src/include/qoc/qoc_crypt.hpp` | encryption with a password |
| `src/include/qoc/huffman.hpp` | making bytes shorter with Huffman codes, with a detailed description |
| `src/include/qoc/bytes.hpp` | reading and writing numbers, checksum |
| `src/include/qoc/qoc.h`, `src/src/qoc_c.cpp` | functions for C and other languages |
| `src/src/main.cpp` | the `qoc` program |
| `tests/test.cpp` | tests; `qoc_test 30000` makes more random attempts |
| `tests/format-1.qoc` | a file that every future version has to read |
| `tests/bench.py` | comparison with zstd, tar and RAR on your computer |
| `docs/` | the specification in [English](docs/qoc-specification-en.pdf) and [Polish](docs/qoc-specification-pl.pdf), the logo |

## Encryption with a password

    qoc compress photos photos.qoc -P

The program asks for the password, also with `decompress` and `list`. A script can supply it on the input: `echo password | qoc ...`. Everything is encrypted, file names too. All that can be seen is that it is a QOC file, and its size.

The key is derived from the password with Argon2id (256 MiB of memory, 3 passes), and the data is encrypted with XChaCha20-Poly1305. Both come from the Monocypher library. A file that was changed or cut off is rejected.

- **A forgotten password cannot be recovered.**
- The security depends on the password. A few random words work best.
- The size of an archive reveals how well the data packed. Do not pack your secrets together with data that a stranger may have supplied.

## In your own program

There are three parts, and all of them can do the same:

| Part | What it is | How to use it |
|---|---|---|
| library for C++ | headers only | `#include <qoc/qoc_files.hpp>`, link with `qoc::qoc`, or with `qoc::crypt` to have passwords |
| library for C and other languages | a shared library that calls the C++ one | `#include <qoc/qoc.h>`, link with `qoc::c` |
| the `qoc` program | for the command line | see [Usage](#usage) |

To add QOC to a CMake project, put it in a folder of your project, for example as a git submodule:

```cmake
add_subdirectory(qoc)
target_link_libraries(game PRIVATE qoc::crypt)
```

### In C++

```cpp
#include <qoc/qoc_files.hpp>

qoc::PackOptions options;                     // everything the program can do is here
options.settings.level = qoc::Level::High;
options.single = true;
options.password = "secret";
qoc::pack("assets", "assets.qoc", options);   // a folder or a file

const qoc::Archive archive("assets.qoc", "secret");
for (const qoc::Entry& entry : archive.entries()) std::println("{} {}", entry.path, entry.size);
if (const qoc::Entry* cat = archive.find("assets/cat.png")) qoc::Bytes data = archive.read(*cat);
archive.extract("where");                     // or only some: archive.extract("where", {"assets/music"})
```

Errors are exceptions, `std::runtime_error`. For data in memory use `qoc::pack(data, options)` and `qoc::Archive(packed)`. To add nothing but unpacking in memory, `qoc/qoc.hpp` is enough: `qoc::decode(packed)`.

### In C

```c
#include <qoc/qoc.h>

qoc_options options = {0};                    /* zero always means the default */
options.mode = QOC_HIGH;
options.single = 1;
options.password = "secret";
if (!qoc_pack("assets", "assets.qoc", &options, NULL)) puts(qoc_error());

qoc_archive* archive = qoc_open("assets.qoc", "secret");  /* NULL if there is no password */
if (!archive) { puts(qoc_error()); return 1; }
qoc_entry cat;
size_t index = qoc_find(archive, "assets/cat.png");
if (qoc_get(archive, index, &cat)) {
    void* data = malloc(cat.size);
    if (qoc_read(archive, index, 0, data, cat.size, 0)) use(data, cat.size);
    free(data);
}
qoc_extract(archive, "where", NULL, 0, 0, NULL);
qoc_close(archive);
```

For data in memory there are `qoc_encode`, `qoc_decode` and `qoc_open_memory`. A program that uses this library needs only C99 and the file `qoc_c.dll`, `libqoc_c.so` or `libqoc_c.dylib`, so it also suits Python, C#, Rust and older compilers.

## How our encoder works

The file format is described in the [specification](docs/qoc-specification-en.pdf). It tells you how to read a file, but not how to make a small one. This section explains the choices our encoder makes. None of them are part of the format: any encoder that writes valid blocks is fine, and every file is decoded the same way. The code is in `src/include/qoc/qoc_encode.hpp`.

### 1. Choose the settings

The data is cut into pieces of 1 MB (2 MB in `fast` and `high`). For each piece the encoder looks for the best unit, filter and step:

1. Take a small sample: 4 slices of 8 KB, spread evenly over the piece.
2. Pack the sample in `fast` mode with units of 1, 2, 3, 4 and 8 bytes.
3. Look for a step: test distances of up to 8192 units and count how often a unit differs only slightly from the one that far back. In an image this finds the pixel above.
4. Try the step, the filters for x86 and 64-bit ARM programs, and the delta filter. Try separating the parts of blocks, as in textures and arrays of numbers, if the bytes of each part look much more alike than all bytes together. The delta stride is the distance of 1 to 64 bytes with the smallest average difference; the step found above is tried as well.
5. If the best unit is 3 or 4 bytes, try the unit byte filter: subtract one byte of each unit from the two next to it, and then also the unit one step back. If delta with an even stride wins, try 16-bit prediction, which guesses each number from the two before it.
6. If the best results are close, compare up to 3 of them again on a larger sample: 8 slices of 32 KB (16 KB in `fast`).

The encoder never looks at the type, name or header of a file. Every filter is only an operation on bytes, and the one that makes the sample smallest wins. The unit byte filter often wins for pixels and 16-bit prediction for sound, but the encoder does not know that. File extensions only decide the order of files in a folder.

A piece of which more than a quarter repeats from far away takes the settings of the place it repeats, because with different ones the bytes would no longer match. The sample cannot show that either. If many repeats still join pieces with different settings, both go back to the default ones.

Anything other than the default unit without a filter must win by at least 3%, because samples can mislead. The x86 filter needs 11%: it breaks long repeats between similar programs, and a sample cannot show that.

### 2. Split into chunks

A new chunk starts with an empty memory for short repeats, so splitting has a price. A piece joins the previous area if that area's settings are at most about 6% worse for it than its own. Areas larger than the chunk limit are then split into equal parts, so that all threads get the same amount of work. The limit is 4 MB, or 8 MB for `ultra` and for folders in `fast`.

Except in `fast`, chunks are linked: a chunk may copy from the chunks before it in the same block of 256 MB. This keeps many threads busy without losing distant repeats. Distances take 1, 2 or 4 bytes.

### 3. Find repeats

| Mode | How it searches |
|---|---|
| `fast` | one hash table that remembers the last place with the same first bytes; takes growing steps when nothing matches |
| `high` | tables for the first 3, 4 and 8 bytes, plus links to up to 16 older places; also takes growing steps, but later than `fast` |
| `max` | the same kind of tables, but larger; what makes it better is mostly how it chooses the blocks (step 4) |
| `ultra` | a binary tree sorted by content, up to 24 steps deep |

Several threads work on one chunk: each takes a segment of 1 MB. Before that it reads the 512 KB before the segment, so that short repeats at its start are not lost. In `ultra` a segment has 1 to 2 MB, more when there is more data, and it reads the same amount before it, but remembers only every second place there. `fast` does not divide chunks. The result does not depend on the number of threads.

These searches do not look further. Long repeats from far away are found by a separate, very fast pass over all linked chunks. It remembers about every fourth place (every eighth in `high`), chosen by content instead of position, so two copies of the same data always share remembered places. In a folder, files are sorted by extension, which puts similar data close together.

Walking down the tree compares the current data with places that are more and more similar, so long matches are found in a few steps. Most of that time is spent waiting for memory. The encoder therefore runs 32 searches at once and advances them in turn. Two searches in the same tree must not overlap, so the later one waits, while the others go on.

### 4. Choose the blocks

`fast` and `high` are greedy: at each position they take the block that saves the most bytes. A block that interrupts DATA must save one more byte, because DATA has to start again afterwards. `high` also looks one unit ahead: if a better block starts there, one more unit goes to DATA and the better block is taken. This is skipped for units of 3 bytes or more and for copies with a remembered distance.

`max` and `ultra` look for the cheapest sequence of blocks, like the shortest route on a map. Positions are cities, blocks are roads, and the length of a road is its cost in bits:

1. Pack the segment in `fast` mode and count the bytes in each stream. A frequent byte is cheap, a rare one is expensive. Then practice on the first quarter, at most 256 KB, to learn costs that suit the better blocks.
2. Go through the data in windows of 16384 units. At each position try DATA, DIFF, COPY with one of the two remembered distances and every COPY the search finds, also shortened ones. Keep only the cheapest way to reach each position.
3. Read the best route backwards and write its blocks.
4. Count the bytes just written and update the costs, so they follow the data. Older counts slowly fade.

A copy of 64 units or more is taken at once without trying shorter ones. Positions that are not cheaper to reach than the next one are skipped; `max` also skips those that are up to 2 bits cheaper.

### 5. Shorten the bytes

The parts of the blocks go to separate streams, and each stream is packed with Huffman codes in portions of 65536 bytes. The exact layout is in the specification, and `huffman.hpp` explains how the codes work. If a chunk does not get smaller, it is stored unchanged. An earlier version used rANS here. It made files up to 2% smaller, but unpacked the streams three times slower.

New units go to one stream or to 16, chosen by the same byte of the previous unit. Neighbouring pixels and sound samples are similar, so each of the 16 streams holds bytes close to each other. The encoder estimates both sizes. Reading from 16 streams is slower, so `fast` and `high` use them only when the whole chunk gets at least 2% smaller.

### Unpacking on many cores

Each chunk is unpacked by one thread. `fast` does not link chunks, so all of them can be unpacked at once. In linked chunks a copy from the end of an earlier chunk would make a thread wait until that chunk is almost finished. `high` and `max` therefore leave out copies that would mean waiting for more than a quarter of a chunk, unless they cover more than 5% of the chunk. Files grow by about 1%, but according to our simulation unpacking on 4 or more cores becomes 2 to 3 times faster than on one, instead of 1.3 times. `ultra` takes every copy it finds, so it gains little from more cores.

### How it compares with other programs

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

### One file from a folder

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

In your own program:

```cpp
#include <qoc/qoc_files.hpp>

const qoc::Archive archive("assets.qoc");                 // once; only the list and the headers of chunks go to memory
const qoc::Entry* cat = archive.find("assets/cat.png");
const qoc::Bytes data = archive.read(*cat, 1);            // reads only what it needs from the disk
```

An archive opened from the disk may be used by one thread at a time, one opened from memory by many at once.

`qoc_bench FOLDER` measures this on your own files. `python tests/bench.py FOLDER --one-file` compares whole programs with the disk: qoc, RAR, tar and tar with zstd.

### Where the time goes

Share of the packing time, measured on a folder with Python code, libraries and fonts (matplotlib, 24 MB) on one thread:

| Step | `fast` | `high` | `max` | `ultra` |
|---|---|---|---|---|
| Choose the settings | 24% | 16% | 18% | 10% |
| Find repeats and choose the blocks | 58% | 66% | 70% | 84% |
| of which: walking down the tree | – | – | – | 57% |
| Find distant repeats | – | 11% | 5% | 2% |
| Huffman codes | 13% | 4% | 2% | 1% |
| Everything else | 5% | 3% | 5% | 3% |

### What makes the file small

How many percentage points the packed size grows in `high` when one element is switched off:

| Element | Code | Program | Photos | Music (WAV) | Raw video | Folder |
|---|---|---|---|---|---|---|
| Size with everything | 20.1% | 35.1% | 51.0% | 45.4% | 21.0% | 30.5% |
| Huffman codes | +4.3 | +7.8 | +14.0 | +13.0 | +4.8 | +5.7 |
| Filters | 0 | +5.8 | +4.6 | +32.0 | 0 | 0 |
| Linked chunks | +0.3 | +0.3 | 0 | 0 | +8.4 | +1.4 |
| 16 streams for new units | 0 | +0.9 | +3.3 | +2.7 | +0.8 | +0.1 |
| DIFF | 0 | 0 | +3.4 | +0.8 | +1.2 | 0 |
| COPY2 | +0.1 | +0.5 | 0 | 0 | +0.1 | +0.4 |

### What the packed file consists of

| Part | Code | Program | Photos | Music (WAV) | Raw video | Folder |
|---|---|---|---|---|---|---|
| First bytes of blocks, lengths | 31% | 22% | 5% | 5% | 19% | 22% |
| Distances | 57% | 27% | 0% | 33% | 7% | 28% |
| Differences (DIFF) | 0% | 0% | 61% | 16% | 58% | 1% |
| New bytes (DATA) | 12% | 50% | 34% | 46% | 16% | 49% |

## License

QOC is free to use, change and share, also in commercial projects, under the [BSD 3-Clause License with Attribution Requirement](LICENSE). In short:

- keep the copyright notice and the license text in the source code, and add them to the documentation of a program that uses QOC;
- say that the original was created by Patryk Antosik (MAIPA01) if you share a changed version or mention QOC in advertising;
- the unchanged code may not be sold on its own, only as a part of a larger project.

The license text decides, not this summary. Encryption uses [Monocypher](https://monocypher.org), which has its own license (BSD 2-Clause or CC0).
