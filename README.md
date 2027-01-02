# QOC - Quite OK Compression

<p align="center"><img src="docs/images/qoc-logo.svg" alt="QOC" width="320"></p>

[![CI](https://github.com/MAIPA01/qoc/actions/workflows/ci.yml/badge.svg)](https://github.com/MAIPA01/qoc/actions/workflows/ci.yml)
[![Documentation](https://github.com/MAIPA01/qoc/actions/workflows/docs.yml/badge.svg)](https://maipa01.github.io/qoc/)
[![Coverage](https://img.shields.io/endpoint?url=https://maipa01.github.io/qoc/coverage/badge.json)](https://maipa01.github.io/qoc/coverage/)
[![Version](https://img.shields.io/github/v/tag/MAIPA01/qoc?sort=semver&label=version)](https://github.com/MAIPA01/qoc/tags)
[![License](https://img.shields.io/badge/license-BSD--3--Clause%20%2B%20attribution-blue)](LICENSE)
![C++](https://img.shields.io/badge/C%2B%2B-20%20%7C%2023%20%7C%2026-00599C?logo=cplusplus)
![C](https://img.shields.io/badge/C-99%20%7C%2011%20%7C%2017%20%7C%2023-A8B9CC?logo=c)
![Modules](https://img.shields.io/badge/C%2B%2B20%20modules-import%20qoc-00599C)
![CMake](https://img.shields.io/badge/CMake-3.23%2B-064F8C?logo=cmake)
![Platforms](https://img.shields.io/badge/platforms-Windows%20%7C%20Linux%20%7C%20macOS-lightgrey)
![Compilers](https://img.shields.io/badge/compilers-GCC%20%7C%20Clang%20%7C%20Apple%20Clang%20%7C%20MSVC%20%7C%20clang--cl-lightgrey)

## About

**QOC** is a simple and fast format for lossless compression of any data, inspired by QOI: libraries for C++ and C, and a
program for the command line. [Documentation](https://maipa01.github.io/qoc/ "Documentation"),
[coverage report](https://maipa01.github.io/qoc/coverage/ "Coverage"), specification of the format in
[English](docs/qoc-specification-en.pdf) and [Polish](docs/qoc-specification-pl.pdf).

| Part | What it is | CMake target | Include |
|:--|:--|:--|:--|
| **library for C++** | headers only, C++20 or newer, also a module | `qoc::qoc`, with passwords `qoc::crypt` | `<qoc/qoc.hpp>`, `import qoc;` |
| **library for C** and other languages | a compiled library that covers the one for C++, C99 or newer | `qoc::qoc_c` | `<qoc/qoc.h>` |
| **the `qoc` program** | made of the library for C++ | `qoc_cli` | |

All three can do the same. The format is frozen as version 1: every file packed today will stay readable. A future format would
get a new name, `qoc2`.

### Who is it for?

QOC is at its best with raw, uncompressed data full of numbers: pixels, sound, video frames, tables, measurements and programs.
It is meant for data that is packed once and read many times.

It is a good choice for:

- **Games and programs** that keep a mix of raw assets in one package. If the game loads files one at a time, pack with
  `--single`: a file of 4 KB comes out in about 0.01 ms ([numbers](docs/pages/comparison.md)). On our test folder it made smaller
  files than `zstd -19`, thanks to WAV sound and, by a little, textures in BC formats.
- **Measurements and simulations**: records from sensors, scientific arrays, binary logs of any size. Our test records shrink to
  12%, while `zstd --ultra -22` stops at 31%.
- **Learning.** The whole format fits on three pages, and the code is commented.
- **Your own projects** in C++ or C that need a small library.

Choose something else for:

- **Files that are already compressed**: JPG, PNG, MP4, MP3, Ogg, ZIP. QOC cannot make them noticeably smaller.
- **Text, source code and ordinary folders.** zstd makes smaller files here, and its quicker modes also unpack faster.
- **Only photos or only music.** A format made for one kind of data wins, for example FLAC for music.
- **Many tiny files packed one by one.** Below 4 KB zstd makes smaller files. Pack them together as a folder instead.
- **Important backups.** The format is new, and only this project can read it.

## Requirements

- **C++ standard** (library for C++): **C++20** or newer. The newest available standard is detected automatically. The interface
  and the packed files are the same in every standard.
- **C standard** (library for C): the header works from **C99** to **C23** and in C++. The standard is detected automatically:
  C23 adds warnings about ignored results (`[[nodiscard]]`) and enums with a fixed type. The library itself is written in C++20, so
  building it needs a C++ compiler, but a program that uses the finished shared library does not.
- **Supported platforms**: **Windows, macOS and Linux** - tested with GCC, Clang, Apple Clang, MSVC and clang-cl.
- **Compilers**: the oldest versions tested in CI, older ones may work, but they are not supported:

  | Compiler | C++20 | C++23 | C++26 |
  |:-----------------------------------------------------|:-----:|:-----:|:-----:|
  | GCC | 11 | 12 | 14 |
  | Clang | 16 | 17 | 17 |
  | Apple Clang (Xcode) | 16 | 16 | 16 |
  | MSVC 19.44, toolset 14.44 (Visual Studio 2022 17.14) | ✓ | ✓ | ✓ |

  clang-cl: the version required by the standard library of the installed Visual Studio. Clang 16 and 17 cannot compile
  libstdc++ 14, use an older one. GCC 11 and 12 with `-Wall` warn about `#pragma region` in the headers of a subproject, add it
  as `SYSTEM` (CMake 3.25+) to hide the warnings.
- **Dependencies**, downloaded automatically with CPM: [mstd](https://github.com/MAIPA01/mstd) 3.3.1 with
  [{fmt}](https://github.com/fmtlib/fmt) for the library for C++, [Monocypher](https://monocypher.org) 4.0.3 for encryption. The
  library for C contains them, so its users need nothing else.
- **CMake**: 3.23+ (3.28+ for C++ modules).

## Options

### Library options

| Option | Default | Description |
|:--|:--:|:--|
| `QOC_ENABLE_ENCRYPTION` | `ON` | passwords: the target `qoc::crypt`, also in the library for C and the program |
| `QOC_BUILD_C` | top-level only | build the library for C (`qoc::qoc_c`) |
| `QOC_BUILD_SHARED` | `BUILD_SHARED_LIBS`, `ON` when it is not set | build the library for C as a shared library |
| `QOC_BUILD_PROJECTS` | top-level only | build the `qoc` program |

### External libraries options

| Option | Default | Description |
|:--|:--:|:--|
| `QOC_MSTD_EXTERNAL` | `OFF` | use an installed mstd (`find_package`, tested and compatible mstd version: 3.3.1) instead of CPM, it is not installed then |
| `QOC_MONOCYPHER_EXTERNAL` | `OFF` | use Monocypher from the folder `QOC_MONOCYPHER_DIR` (tested and compatible version: 4.0.3) |

### Project developing options

| Option | Default | Description |
|:--|:--:|:--|
| `QOC_BUILD_TESTS` | top-level only | build the tests |
| `QOC_BUILD_EXAMPLES` | top-level only | build the examples (tests with `QOC_BUILD_TESTS`) |
| `QOC_BUILD_MODULES` | `OFF` | build the C++20 module `import qoc;` (`qoc::modules`) |
| `QOC_BUILD_BENCHMARKS` | `OFF` | build `qoc-benchmarks` and `qoc-data-benchmark` ([details](#benchmarks)) |
| `QOC_BUILD_COVERAGE` | `OFF` | LLVM coverage and the `coverage_report_qoc-tests` target (Clang) |
| `QOC_BUILD_FUZZERS` | `OFF` | build the libFuzzer targets `fuzz_decode` and `fuzz_encode` (Clang) |
| `QOC_ENABLE_SANITIZERS` | `OFF` | AddressSanitizer and UndefinedBehaviorSanitizer (GCC, Clang) |
| `QOC_ENABLE_THREAD_SANITIZER` | `OFF` | ThreadSanitizer (GCC, Clang), not together with `QOC_ENABLE_SANITIZERS` |
| `QOC_BUILD_DOCUMENTATION` | `OFF` | the `qoc_docs` target (Doxygen) |
| `QOC_ENABLE_CLANG_TIDY` | `OFF` | run clang-tidy while building (`QOC_CLANG_TIDY_WARNINGS_AS_ERRORS`, `ON`) |
| `QOC_ENABLE_CLANG_FORMAT` | top-level only | the `qoc_format` and `qoc_format_check` targets |
| `QOC_INSTALL` | top-level only | generate install rules |
| `QOC_INSTALL_TEST` | `OFF` | build the tests and examples against an installed qoc (`CMAKE_PREFIX_PATH`) |

## Installation

### As subproject (CPM, FetchContent, add_subdirectory)

A project that adds qoc gets only the libraries it asks for: tests, examples and the program are built only when qoc is the
top-level project.

#### CPM.cmake (recommended)

```cmake
include(cmake/CPM.cmake) # https://github.com/cpm-cmake/CPM.cmake#adding-cpm
CPMAddPackage("gh:MAIPA01/qoc@2.0.0")

target_link_libraries(game PRIVATE qoc::crypt) # or qoc::qoc, without passwords
```

For the library for C turn it on, and choose between a shared and a static one:

```cmake
CPMAddPackage(NAME qoc GITHUB_REPOSITORY MAIPA01/qoc GIT_TAG v2.0.0 OPTIONS "QOC_BUILD_C ON" "QOC_BUILD_SHARED OFF")

target_link_libraries(tool PRIVATE qoc::qoc_c)
```

A program that links the static one has to be linked by a C++ compiler: CMake does it itself when the project has `CXX` in its
languages.

#### FetchContent

```cmake
include(FetchContent)
FetchContent_Declare(qoc GIT_REPOSITORY https://github.com/MAIPA01/qoc.git GIT_TAG v2.0.0)
FetchContent_MakeAvailable(qoc)
```

#### add_subdirectory

```cmake
add_subdirectory(qoc) # for example a git submodule
```

### Installed package (find_package)

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DQOC_BUILD_TESTS=OFF -DQOC_BUILD_EXAMPLES=OFF
cmake --build build
cmake --install build --prefix <folder>
```

Packages for Linux, Windows and macOS are also in [releases](https://github.com/MAIPA01/qoc/releases). They have the program and
both libraries; the library for C++ needs an installed mstd next to them. Point `CMAKE_PREFIX_PATH` at the folder:

```cmake
find_package(qoc 2.0 REQUIRED COMPONENTS crypt) # library for C++
target_link_libraries(game PRIVATE qoc::crypt)

find_package(qoc_c 2.0 REQUIRED)                # library for C
target_link_libraries(tool PRIVATE qoc::qoc_c)
```

| Component of `qoc` | Target | Description |
|:--|:--|:--|
| `crypt` | `qoc::crypt` | the library with passwords |
| `modules` | `qoc::modules` | `import qoc;` from the installed interface (CMake 3.28+, Ninja or Visual Studio) |

## C++ modules

With `QOC_BUILD_MODULES` (or the component `modules`) link `qoc::modules` and write `import qoc;` instead of `#include
<qoc/qoc.hpp>`. Macros are not exported: include `<qoc/config.hpp>` for `QOC_VERSION`. Operators of `std::vector`, which
`qoc::buffer` is, need `#include <vector>`. Tested with Clang 18 and 23, GCC 16 and MSVC.

## Features

- **Four modes**: `Fast`, `High`, `Max` and `Ultra`, from the quickest to the smallest result. Unpacking is quick after each.
- **Every chunk chooses its settings by itself**: the size of a unit and one of 8 filters, for pixels, sound, textures, tables and
  programs. qoc never looks at names or headers of files.
- **Folders** of any size, larger than memory too, with dates, and with marks of programs on Linux and macOS. The files are packed
  together, or with `single` each on its own, so that any of them can be read at once.
- **Reading a part**: only the needed chunks are read from the disk and unpacked. A file larger than memory can be read piece by
  piece (`archive::reader`).
- **Progress**: your function follows packing and unpacking and may stop them.
- **Packages**: a result cut into files of a chosen size.
- **Passwords**: everything is encrypted, file names too ([details](#encryption-with-a-password)).
- **Many threads**: packing and unpacking use all of them, and the result does not depend on their number. Many threads of your
  program may use one archive at once.
- **Safe with files from strangers**: a damaged file is refused and never crashes the program, and nothing is unpacked outside the
  chosen folder. Fuzzers and sanitizers check it.
- **Your files stay**: unpacking does not overwrite anything unless you ask for it, and an earlier archive is replaced only when the
  new one is ready (until then it is called `name.unfinished`, so both need room on the disk).
- **Errors are values**: `qoc::expected` in C++ and `qoc_result_t` in C, with a code for the program and a message for people. The
  library for C++ throws no exceptions of its own and works with `-fno-exceptions`.

Unpacking keeps some memory in every thread for the next call; `qoc::release_thread_memory()` gives it back.

How it works inside: [the encoder](docs/pages/encoder.md) and the [specification](docs/qoc-specification-en.pdf).
Speed and sizes next to zstd, brotli, xz and RAR: [comparison](docs/pages/comparison.md).

## Usage examples

### The program

    qoc compress   photos photos.qoc              # a folder or a file; short: c
    qoc compress   file file.qoc                  # quick
    qoc compress   file file.qoc -m ultra         # smallest result, slowest
    qoc list       photos.qoc                     # short: l
    qoc decompress photos.qoc where               # short: d
    qoc compress   assets assets.qoc -m high --single   # for quick access to single files
    qoc compress   huge huge.qoc -m high --block 32M    # for a computer with little memory
    qoc decompress photos.qoc where -f photos/cat.png
    qoc decompress photos.qoc where --keep        # only the files that are not there yet; --overwrite replaces them

All options: `qoc --help`. Data is packed in blocks of 256 MB, so files may be larger than your memory. Packing 1.9 GB took 0.9 GB
of memory in `high` on 2 threads, and unpacking took 0.45 GB or less. With `--block 32M` packing took 0.2 GB, and the result was
larger: 27.8% instead of 22.7%.

### C++

```cpp
#include <qoc/qoc.hpp>

qoc::pack_options options;                    // everything the program can do is here
options.settings.mode = qoc::pack_mode::High;
options.single = true;
options.password = "secret";                  // link qoc::crypt
if (const auto done = qoc::pack("assets", "assets.qoc", options); !done) {
	std::cerr << done.error().message() << '\n';
}

const auto archive = qoc::archive::open("assets.qoc", "secret");
if (archive) {
	if (const qoc::archive_entry* cat = archive->find("assets/cat.rgb")) {
		const auto data = archive->read(*cat);  // qoc::expected<qoc::buffer>
	}
	// without paths: everything; normally an existing file is an error
	const auto done = archive->extract("where", { .paths = { "assets/music" }, .existing = qoc::existing_file::Overwrite });
}

const auto packed = qoc::pack(data, options); // data in memory
const auto back = qoc::unpack(*packed, "secret");
```

`qoc::encode` and `qoc::decode` are the same for data in memory without a password. `options.progress` and
`extract_options::progress` follow the work and may stop it, and `archive->reader(entry)` reads a file piece by piece:
[examples/cpp/large_file](examples/cpp/large_file/main.cpp).

### C

```c
#include <qoc/qoc.h>

qoc_options_t options = { 0 }; /* zero always means the default */
options.mode = QOC_MODE_HIGH;
options.single = QOC_TRUE;
if (qoc_pack("assets", "assets.qoc", &options, NULL) != QOC_SUCCESS) { puts(qoc_get_last_error_message()); }

qoc_archive_t* archive = NULL;
if (qoc_archive_open("assets.qoc", NULL, 0, &archive) != QOC_SUCCESS) { puts(qoc_get_last_error_message()); }
size_t index = 0;
char start[100];
if (qoc_archive_find(archive, "assets/cat.rgb", &index) == QOC_SUCCESS
	&& qoc_archive_read(archive, index, 0, start, sizeof(start), 0) == QOC_SUCCESS) { use(start); }
qoc_archive_close(archive); /* NULL is fine */
```

`qoc_pack_memory` and `qoc_unpack_memory` work on data in memory, `qoc_reader_open` reads a file piece by piece, and `progress` in
the options follows the work. The shared library also suits Python, C#, Rust and others:
[tests/c/abi_tests.py](tests/c/abi_tests.py) calls it from Python.

More programs are in [examples](examples).

### Encryption with a password

    qoc compress photos photos.qoc -P

The program asks for the password, also with `decompress` and `list`. A script can supply it on the input:
`echo password | qoc ...`. All that can be seen without it is that it is a QOC file, and its size.

The key is derived from the password with Argon2id (256 MiB of memory, 3 passes), and the data is encrypted with
XChaCha20-Poly1305. Both come from the Monocypher library. A file that was changed or cut off is rejected.

- **A forgotten password cannot be recovered.**
- The security depends on the password. A few random words work best.
- The size of an archive reveals how well the data packed. Do not pack your secrets together with data that a stranger may have
  supplied.

## Benchmarks

```sh
cmake --preset linux-clang-benchmarks # on Windows: x64-benchmarks
cmake --build --preset linux-clang-benchmarks
build/linux-clang-benchmarks/benchmarks/qoc-benchmarks             # both libraries, made up data
build/linux-clang-benchmarks/benchmarks/qoc-data-benchmark FOLDER  # your own data in memory
python benchmarks/compare.py FOLDER                                # next to zstd and RAR, with the disk
```

Results with a description of the data are in [comparison](docs/pages/comparison.md).

## Development

```sh
git clone https://github.com/MAIPA01/qoc.git
cd qoc
cmake --preset linux-gcc-debug-cpp20        # or linux-clang-*, x64-*, msvc-x64-*, macos-clang-* (cmake --list-presets)
cmake --build --preset linux-gcc-debug-cpp20
ctest --preset linux-gcc-debug-cpp20
```

The presets cover every supported C++ standard, Debug and Release, on Linux (GCC, Clang), Windows (Clang x64/x86, MSVC x64) and
macOS, and the checks below. `python3 tools/verify/verify.py` (`quick`) or `python3 tools/verify/verify.py full` runs the checks
of CI locally on the same presets (logs in `build/verify/`).

| Folder | What it holds |
|:--|:--|
| `src/cpp` | the library for C++; start reading in [`decode.hpp`](src/cpp/include/qoc/decode.hpp) |
| `src/c` | the library for C |
| `projects/cli` | the `qoc` program |
| `tests` | `cpp`, `c`, `projects/cli`, `fuzz`, `modules`, `no_exceptions`, `install` and `data/format-1.qoc`, a file every future version has to read |
| `benchmarks`, `examples`, `docs`, `tools` | what their names say |

- **Tests.** `qoc-tests` (GoogleTest) covers the library for C++, also without encryption; `qoc-c-api-tests-c99` to `-c23` are a
  program in pure C in every standard; `qoc-c-abi-tests` uses the shared library from Python; `qoc-cli-tests` runs the program.
- **Format.** `cmake --build <build> --target qoc_format` (or `qoc_format_check`), clang-format 23.1.5.
- **clang-tidy.** `cmake --build --preset linux-clang-tidy --target all qoc_header_check`, clang-tidy 23.1.6.
- **Coverage.** `cmake --build --preset linux-clang-coverage --target coverage_report_qoc-tests` writes an HTML report to
  `build/linux-clang-coverage/coverage_report/index.html`; `python3 tools/coverage/check_coverage.py build/linux-clang-coverage
  95 95 90` checks the minimums of CI.
- **Install test.** `./install_test.sh` (or `install_test.bat`) installs qoc into `dist` and builds the tests against it.
- **Sanitizers.** `linux-gcc-sanitizers`, `linux-clang-sanitizers` and `linux-clang-thread-sanitizer` (with
  `TSAN_OPTIONS=halt_on_error=1`).
- **Fuzzing.** `linux-clang-fuzzers`; run longer with `./build/linux-clang-fuzzers/tests/fuzz_decode corpus -max_total_time=120`.
- **Module.** After a change of names in the API run `python3 tools/modules/generate_module.py`.
- **Documentation.** `cmake --build --preset linux-docs --target qoc_docs` writes `build/linux-docs/docs/html/index.html`. The
  documentation and the coverage report of `main` are published on GitHub Pages by [`docs.yml`](.github/workflows/docs.yml) (in the
  settings of the repository: *Pages → Source: GitHub Actions*).

### Versioning and releases

1. `python3 tools/update_version.py vx.y.z` sets the version of the library everywhere and adds a section to
   [`CHANGELOG.md`](CHANGELOG.md).
2. Fill in the section, it becomes the description of the release.
3. `git tag vx.y.z && git push origin vx.y.z`: [`release.yml`](.github/workflows/release.yml) builds, checks and publishes the
   packages. It fails when the tag, `CMakeLists.txt`, the headers or `CHANGELOG.md` do not match.

The version of the library has nothing to do with the version of the format (`qoc::format_version`), which stays 1.

## Changelog

The changes of every version are in [CHANGELOG.md](CHANGELOG.md).

## License

QOC is released under the [BSD 3-Clause License with Attribution Requirement](LICENSE): free to use, change and share, also in
commercial projects. In short:

- keep the copyright notice and the license text in the source code, and add them to the documentation of a program that uses QOC;
- say that the original was created by Patryk Antosik (MAIPA01) if you share a changed version or mention QOC in advertising;
- the unchanged code may not be sold on its own, only as a part of a larger project.

The license text decides, not this summary. Parts of other projects are listed in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

## Acknowledgments

- [QOI](https://qoiformat.org) and [QOA](https://qoaformat.org) by Dominic Szablewski: the idea that a format can be simple and
  still good
- [Monocypher](https://monocypher.org) by Loup Vaillant: encryption
- [mstd](https://github.com/MAIPA01/mstd) and [{fmt}](https://github.com/fmtlib/fmt)
