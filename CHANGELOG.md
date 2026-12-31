# Changelog

Every release has a `## X.Y.Z` section here: pushing the tag `vX.Y.Z` publishes a GitHub release with that section as
its description (`.github/workflows/release.yml`).

## 2.0.0

The libraries, the program and the repository follow the standard of the libraries of MAIPA01 (like mstd). The format did not
change: files packed by 1.0.0 are read, and packing gives the same files, byte for byte.

### Breaking changes

- C++20 is enough (C++23 before). The library needs [mstd](https://github.com/MAIPA01/mstd) 3.3.1, downloaded automatically.
- Errors are values: functions return `qoc::expected` instead of throwing `std::runtime_error`. `qoc::error` has a code
  (`qoc::error_code`) and a message.
- New names, without aliases for the old ones:

  | Before | Now |
  |:--|:--|
  | `<qoc/qoc_files.hpp>` | `<qoc/qoc.hpp>` (everything) or `<qoc/archive.hpp>` |
  | `<qoc/qoc.hpp>`, `<qoc/qoc_encode.hpp>` | `<qoc/decode.hpp>`, `<qoc/encode.hpp>` |
  | `qoc::Byte`, `qoc::Bytes`, `qoc::View` | `qoc::byte_t`, `qoc::buffer`, `qoc::data_view` |
  | `qoc::Level`, `Settings::level` | `qoc::pack_mode`, `encode_settings::mode` |
  | `qoc::Settings`, `qoc::Filter` | `qoc::encode_settings`, `qoc::filter_type` |
  | `qoc::PackOptions`, `qoc::PackResult` | `qoc::pack_options`, `qoc::pack_result` |
  | `PackOptions::partSize`, `qoc::minPart` | `pack_options::package_size`, `qoc::min_package` |
  | `qoc::Archive(name, password)` | `qoc::archive::open(name, password)` |
  | `Archive::isLocked`, `isFolder`, `packedSize` | `archive::is_locked`, `is_folder`, `packed_size` |
  | `qoc::Entry`, `qoc::Secret` | `qoc::archive_entry`, `qoc::secret` |
  | `qoc::toPath`, `qoc::toText` | `qoc::to_path`, `qoc::to_text` |

  Everything else is internal and moved to `qoc::detail`.
- The library for C: functions return `qoc_result_t` (`QOC_SUCCESS` is 0) and give results through `out_` parameters.

  | Before | Now |
  |:--|:--|
  | `qoc_options`, `qoc_result`, `qoc_archive`, `qoc_entry` | `qoc_options_t`, `qoc_pack_stats_t`, `qoc_archive_t`, `qoc_entry_t` |
  | `QOC_FAST` ... `QOC_ULTRA`, `QOC_FILTER_ARM` | `QOC_MODE_FAST` ... `QOC_MODE_ULTRA`, `QOC_FILTER_ARM64` |
  | `qoc_error` | `qoc_get_last_error_message` |
  | `qoc_encode`, `qoc_decode` | `qoc_pack_memory`, `qoc_unpack_memory` |
  | `qoc_open`, `qoc_open_memory`, `qoc_close` | `qoc_archive_open`, `qoc_archive_open_memory`, `qoc_archive_close` |
  | `qoc_is_folder`, `qoc_packed_size`, `qoc_count` | `qoc_archive_is_folder`, `qoc_archive_packed_size`, `qoc_archive_count` |
  | `qoc_get`, `qoc_find`, `qoc_read`, `qoc_extract` | `qoc_archive_get`, `qoc_archive_find`, `qoc_archive_read`, `qoc_archive_extract` |
  | `QOC_NOT_FOUND` | the result `QOC_ERROR_NOT_FOUND` |

- CMake: the library for C is `qoc::qoc_c` (was `qoc::c`), `qoc::qoc` and `qoc::crypt` stay; the program is the target `qoc_cli` (was
  `qoc`); the option `QOC_ENCRYPTION` is `QOC_ENABLE_ENCRYPTION`; the presets `release` and `debug` are replaced by one for every
  compiler and standard, for example `x64-release-cpp23`; the program is built in `projects/cli`.

### Added

- Many threads may use one archive at once, also when it is on the disk or encrypted.
- `qoc::release_thread_memory()` and `qoc_release_thread_memory()`.
- The version of the library: `QOC_VERSION`, `qoc_get_version()`, `qoc --version`.
- The library for C as a static library (`QOC_BUILD_SHARED=OFF`), its header knows C99, C11, C17 and C23.
- The C++20 module `import qoc;`, installation with `find_package`, packages for Linux, Windows and macOS.
- Tests with GoogleTest, fuzzers, sanitizers, coverage, documentation and workflows of GitHub Actions.

### Changed

- `<windows.h>` is not included by the headers anymore, so its macros do not reach programs that use qoc.

### Fixed

- Running out of memory in a helper thread ended the whole program, now the exception reaches the caller.
- Reading one encrypted archive opened from memory on many threads could give wrong data.
- A folder with a file that cannot be read gives an error with its name.
- An entry with an impossible date is listed with `?`.

## 1.0.0

The first version: the format (version 1), the program and the library for C++23.
