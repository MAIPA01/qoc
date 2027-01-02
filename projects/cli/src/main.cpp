/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 */

// The qoc program. All file names inside are UTF-8 text, also on Windows.
#include <qoc/qoc.hpp>

#include <qoc_cli/options.hpp>
#include <qoc_cli/password.hpp>
#include <qoc_cli/progress.hpp>

#include <fmt/chrono.h>
#include <fmt/format.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
	using qoc_cli::command_type, qoc_cli::options;

	qoc::expected<void> compress(options chosen) {
#ifdef QOC_ENABLE_ENCRYPTION
		qoc::expected<std::string> text = chosen.encrypt ? qoc_cli::new_password() : std::string();
			if (!text) { return qoc::unexpected(text.error()); }
		const qoc::secret password(std::move(*text));
			if (chosen.encrypt) { chosen.pack.password = password.text(); }
#else
			if (chosen.encrypt) { return qoc::unexpected(qoc::error { qoc::error_code::NoEncryption }); }
#endif
		qoc_cli::progress_line line;
		chosen.pack.progress = line.function();
		const qoc::expected<qoc::pack_result> result =
		  qoc::pack(qoc::to_path(chosen.input), qoc::to_path(chosen.output), chosen.pack);
		line.clear();
			if (!result) { return qoc::unexpected(result.error()); }
			if (result->skipped > 0) { fmt::print("skipped links and special files: {}\n", result->skipped); }
		const double percent =
		  100.0 * static_cast<double>(result->packed_size) / static_cast<double>(std::max<std::uint64_t>(result->size, 1));
		fmt::print("{} -> {} bytes ({:.2f}%)", result->size, result->packed_size, percent);
			if (chosen.pack.package_size > 0) { fmt::print(", packages: {}", result->packages); }
		fmt::print("\n");
		return {};
	}

	// Opens an archive, and if it is encrypted, asks for the password.
	qoc::expected<qoc::archive> open(const options& chosen) {
		const std::filesystem::path name = qoc::to_path(chosen.input);
		const unsigned threads			 = chosen.pack.settings.threads;
#ifdef QOC_ENABLE_ENCRYPTION
		const qoc::expected<qoc::lock_state> state = qoc::archive::get_lock_state(name);
			if (!state) { return qoc::unexpected(state.error()); }
			if (*state == qoc::lock_state::Locked) {
				qoc::expected<std::string> text = qoc_cli::read_password("Password: ");
					if (!text) { return qoc::unexpected(text.error()); }
				const qoc::secret password(std::move(*text));
				return qoc::archive::open(name, password.text(), threads);
			}
#endif
		return qoc::archive::open(name, {}, threads);
	}

	qoc::expected<void> decompress(options chosen) {
		const qoc::expected<qoc::archive> archive = open(chosen);
			if (!archive) { return qoc::unexpected(archive.error()); }
		qoc_cli::progress_line line;
		chosen.extract.progress						  = line.function();
		const qoc::expected<qoc::extract_result> done = archive->extract(qoc::to_path(chosen.output), chosen.extract);
		line.clear();
			if (!done) { return qoc::unexpected(done.error()); }
			if (done->skipped > 0) { fmt::print("files that already existed: {}\n", done->skipped); }
			if (archive->is_folder()) { fmt::print("files extracted: {}\n", done->files); }
		return {};
	}

	// The time of a file for people. A damaged archive may have a time that is no date.
	std::string date_of(const std::int64_t seconds) {
		constexpr std::int64_t year_1 = -62'135'596'800, year_10000 = 253'402'300'800;
			if (seconds < year_1 || seconds >= year_10000) { return fmt::format("{:16}", "?"); }
		return fmt::format("{:%Y-%m-%d %H:%M}", std::chrono::sys_seconds(std::chrono::seconds(seconds)));
	}

	qoc::expected<void> list(const options& chosen) {
		const qoc::expected<qoc::archive> archive = open(chosen);
			if (!archive) { return qoc::unexpected(archive.error()); }
			if (!archive->is_folder()) {
				fmt::print("one file, {} bytes after unpacking\n", archive->size());
				return {};
			}
		std::size_t files	= 0;
		std::uint64_t bytes = 0;
			for (const qoc::archive_entry& entry : archive->entries()) {
					if (entry.is_folder()) { continue; }
				fmt::print("{:>14}  {}  {}\n", entry.size, date_of(entry.time), entry.path);
				++files;
				bytes += entry.size;
			}
		fmt::print("{:>14}  files: {}, {} bytes in the archive, dates in UTC\n", bytes, files, archive->packed_size());
		return {};
	}

	qoc::expected<void> execute(options chosen) {
			switch (chosen.command) {
			case command_type::Help:	   fmt::print("{}", qoc_cli::help); return {};
			case command_type::Version:	   fmt::print("qoc {}, format version {}\n", QOC_VERSION, qoc::format_version); return {};
			case command_type::Compress:   return compress(std::move(chosen));
			case command_type::Decompress: return decompress(std::move(chosen));
			case command_type::List:	   return list(chosen);
			}
		return {};
	}

	int run(const std::vector<std::string>& args) {
			try {
				qoc::expected<options> chosen = qoc_cli::options_parser().parse(args);
					if (!chosen) {
						fmt::print(stderr, "Error: {}\n", chosen.error().about);
						return 1;
					}
					if (const qoc::expected<void> done = execute(std::move(*chosen)); !done) {
						const qoc::error& error = done.error();
						// "wrong option: " says nothing new here
						fmt::print(stderr, "Error: {}\n",
						  error.code == qoc::error_code::InvalidArgument ? error.about : error.message());
						return 1;
					}
				return 0;
			}
			catch (const std::exception& exception) { // no memory, no disk space for the output and the like
				std::fprintf(stderr, "Error: %s\n", exception.what());
				return 1;
			}
	}
} // namespace

#ifdef _WIN32
int wmain(const int argc, wchar_t** argv) {
	std::vector<std::string> args;
		for (int i = 1; i < argc; ++i) {
			const std::u8string text = std::filesystem::path(argv[i]).u8string(); // from UTF-16 to UTF-8
			args.emplace_back(text.begin(), text.end());
		}
	return run(args);
}
#else
int main(const int argc, char** argv) { return run({ argv + std::min(argc, 1), argv + argc }); }
#endif
