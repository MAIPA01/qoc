/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 */

#pragma once
#ifndef _QOC_FILE_SYSTEM_HPP_
#define _QOC_FILE_SYSTEM_HPP_

#include <qoc/bytes.hpp>
#include <qoc/config.hpp>
#include <qoc/error.hpp>
#include <qoc/windows.hpp>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <ios>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace qoc {

	/**
	 * @defgroup qoc_file_system file_system
	 * @ingroup qoc
	 * @brief Paths as UTF-8 text, the same on every system (<qoc/file_system.hpp>).
	 * @{
	 */

	/// @brief A path from UTF-8 text.
	/// @param utf8 The text. Windows accepts both kinds of slashes. There, text that is not UTF-8 makes the standard library throw
	/// an exception.
	[[nodiscard]] inline std::filesystem::path to_path(const std::string_view utf8) {
		return { std::u8string(utf8.begin(), utf8.end()) };
	}

	/// @brief A path as UTF-8 text with slashes "/".
	[[nodiscard]] inline std::string to_text(const std::filesystem::path& path) {
		const std::u8string text = path.generic_u8string();
		return { text.begin(), text.end() };
	}

	/// @}

	namespace detail {

		namespace fs = std::filesystem;

		[[nodiscard]] inline unexpected fail_at(const error_code code, const fs::path& path) { return fail(code, to_text(path)); }

		// Fills `out` with the bytes from `place` on of a file that should have this size.
		inline expected<void> read_from(const fs::path& name, const std::uint64_t size, const std::uint64_t place,
		  const std::span<byte_t> out) {
			std::ifstream file(name, std::ios::binary);
			file.seekg(0, std::ios::end);
				if (file && std::cmp_not_equal(static_cast<std::streamoff>(file.tellg()), size)) {
					return fail_at(error_code::FileChanged, name);
				}
			file.seekg(static_cast<std::streamoff>(place));
			file.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
				if (!file) { return fail_at(error_code::CannotRead, name); }
			return {};
		}

		// `more`: add to the end of a file that already exists.
		inline expected<void> write_file(const fs::path& name, const data_view data, const bool more = false) {
			std::ofstream file(name, more ? std::ios::binary | std::ios::app : std::ios::binary);
			file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
			file.close();
				if (!file) { return fail_at(error_code::CannotWrite, name); }
			return {};
		}

		// The time a file was changed as seconds since 1970, and back. The library of Microsoft counts time from the year 1601. Its
		// std::chrono::clock_cast would do the same, but for that it loads the time zones of the system, which older Windows do not have.
		inline constexpr std::int64_t from_1601 = 11'644'473'600;

		inline std::int64_t to_seconds(const fs::file_time_type time) {
#ifdef _MSC_VER
			return std::chrono::floor<std::chrono::seconds>(time.time_since_epoch()).count() - from_1601;
#else
			return std::chrono::floor<std::chrono::seconds>(fs::file_time_type::clock::to_sys(time)).time_since_epoch().count();
#endif
		}

		inline void write_time(const fs::path& name, const std::int64_t seconds) {
				// Linux counts nanoseconds, which fit in 64 bits only from about the year 1884 to 2445. A date outside them is ignored.
				if (seconds < -2'700'000'000 || seconds > 15'000'000'000) { return; }
#ifdef _MSC_VER
			const std::chrono::time_point<fs::file_time_type::clock, std::chrono::seconds> time {
				std::chrono::seconds(seconds + from_1601)
			};
#else
			const auto time = fs::file_time_type::clock::from_sys(std::chrono::sys_seconds { std::chrono::seconds(seconds) });
#endif
			std::error_code ignored; // a wrong date is no reason to stop unpacking
			fs::last_write_time(name, std::chrono::time_point_cast<fs::file_time_type::duration>(time), ignored);
		}

		// May this file be run? Linux and macOS remember that for every file. Windows does not: there the
		// extension decides, so files packed on Windows are not marked, and the mark is ignored when unpacking.
		inline bool is_program([[maybe_unused]] const fs::path& name) {
#ifdef _WIN32
			return false;
#else
			std::error_code error;
			const fs::perms allowed = fs::status(name, error).permissions();
			return !error && (allowed & fs::perms::owner_exec) != fs::perms::none;
#endif
		}

		inline void make_program([[maybe_unused]] const fs::path& name) {
#ifndef _WIN32
			// Whoever may read the file may also run it. A disk that cannot remember it is no reason to stop unpacking.
			std::error_code ignored;
			const fs::perms now = fs::status(name, ignored).permissions();
				if (ignored) { return; }
			fs::perms more = fs::perms::owner_exec;
				if ((now & fs::perms::group_read) != fs::perms::none) { more |= fs::perms::group_exec; }
				if ((now & fs::perms::others_read) != fs::perms::none) { more |= fs::perms::others_exec; }
			fs::permissions(name, more, fs::perm_options::add, ignored);
#endif
		}

		// Creates a new file with this content and sets its time and the mark of a program. If the file exists, it is an error and
		// the file does not change, also when another thread has just made it. `whole`: false for the beginning of a larger file,
		// whose rest write_file adds.
		inline expected<void> create_file(const fs::path& name, data_view data, const std::int64_t time,
		  [[maybe_unused]] const bool program, const bool whole = true) {
#ifdef _WIN32
			// Opening and closing a file takes Windows much longer than writing a small one, also because an antivirus looks
			// at it each time. So we do everything while the file is open.
			constexpr unsigned long write_access = 0x4000'0000, create_new = 1, normal_file = 0x80, file_exists = 80;
			void* const file = CreateFileW(name.c_str(), write_access, 0, nullptr, create_new, normal_file, nullptr);
				if (reinterpret_cast<std::intptr_t>(file) == -1) {
					return fail_at(GetLastError() == file_exists ? error_code::AlreadyExists : error_code::CannotWrite, name);
				}
			bool ok = true;
				while (ok && !data.empty()) {
					unsigned long written = 0;
					const auto size		  = static_cast<unsigned long>(std::min<std::size_t>(data.size(), 1u << 30));
					ok					  = WriteFile(file, data.data(), size, &written, nullptr) != 0 && written > 0;
					data				  = data.subspan(written);
				}
			// Windows counts time from the year 1601 in units of 100 ns. A time it cannot store is no reason to stop.
			constexpr std::int64_t in_second = 10'000'000;
				if (whole && time > -from_1601 && time < 900'000'000'000) {
					const auto ticks			= static_cast<std::uint64_t>((time + from_1601) * in_second);
					const unsigned long stamp[] = { static_cast<unsigned long>(ticks & 0xFFFF'FFFFu),
						static_cast<unsigned long>(ticks >> 32) };
					SetFileTime(file, nullptr, nullptr, reinterpret_cast<const ::_FILETIME*>(stamp));
				}
			ok = CloseHandle(file) != 0 && ok;
#else
			// std::ofstream cannot refuse an existing file before C++23
			std::FILE* const file = std::fopen(name.c_str(), "wbx"); // NOLINT(cppcoreguidelines-owning-memory)
				if (file == nullptr) {
					return fail_at(errno == EEXIST ? error_code::AlreadyExists : error_code::CannotWrite, name);
				}
			bool ok = data.empty() || std::fwrite(data.data(), 1, data.size(), file) == data.size();
			ok		= std::fclose(file) == 0 && ok; // NOLINT(cppcoreguidelines-owning-memory)
#endif
				if (!ok) { // a file without its end is worse than none
					std::error_code ignored;
					fs::remove(name, ignored);
					return fail_at(error_code::CannotWrite, name);
				}
#ifndef _WIN32
				if (whole) {
						if (program) { make_program(name); }
					write_time(name, time);
				}
#endif
			return {};
		}

	} // namespace detail
} // namespace qoc

#endif // _QOC_FILE_SYSTEM_HPP_
