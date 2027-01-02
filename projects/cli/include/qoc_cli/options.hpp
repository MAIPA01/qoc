/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 */

// What the user wants, read from the command line.

#pragma once
#ifndef _QOC_CLI_OPTIONS_HPP_
#define _QOC_CLI_OPTIONS_HPP_

#include <qoc/qoc.hpp>

#include <fmt/format.h>

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace qoc_cli {

	inline constexpr std::string_view help =
	  "qoc compress   FILE_OR_FOLDER RESULT.qoc [options]  pack     (short: c)\n"
	  "qoc decompress ARCHIVE.qoc RESULT [-t N]            unpack   (short: d)\n"
	  "qoc decompress ARCHIVE.qoc FOLDER -f PATH           extract one file from a folder\n"
	  "qoc list       ARCHIVE.qoc                          show what is inside (short: l)\n"
	  "\n"
	  "Packing:\n"
	  "  -m, --mode MODE        0 or fast    quick (default)\n"
	  "                         1 or high    smaller file, slower\n"
	  "                         2 or max     even smaller, even slower\n"
	  "                         3 or ultra   smallest file, slowest\n"
	  "  -c, --chunk 4M         largest chunk, 1K-64M (default 4M, for ultra 8M)\n"
	  "  -s, --single           pack every file of a folder on its own: the result is larger,\n"
	  "                         but one file can be extracted in a moment\n"
	  "  -b, --block 256M       how much data to pack together, 1M-256M; a smaller block needs less memory,\n"
	  "                         also for unpacking, but the result is larger\n"
	  "  -p, --package 100M     split into packages of at most this size: result.qoc, result.001.qoc, ...\n"
	  "  -P, --password         encrypt with a password, the program asks for it; a forgotten one cannot be recovered\n"
	  "\n"
	  "Every chunk chooses its unit and filter by itself. You can help or force it:\n"
	  "  -u, --unit 4           default unit in bytes, 1-255 (normally 1);\n"
	  "                         a chunk uses another one only if it clearly helps\n"
	  "  -U, --force-unit 4     exactly this unit in every chunk\n"
	  "  -x, --x86              always the filter for x86 programs\n"
	  "  -a, --arm              always the filter for 64-bit ARM programs\n"
	  "  -d, --delta            always the delta filter, helps with tables for example\n"
	  "  -F, --no-filter        never use a filter\n"
	  "\n"
	  "Unpacking:\n"
	  "  -f, --file PATH        extract only this file or subfolder (may be given several times)\n"
	  "  -o, --overwrite        replace files that already exist (normally they are an error)\n"
	  "  -k, --keep             leave files that already exist as they are and unpack only the others\n"
	  "\n"
	  "Always:\n"
	  "  -t, --tasks 4          number of threads (default: all)\n"
	  "  -h, --help             this help\n"
	  "  -V, --version          version of the program\n";

	enum class command_type : std::uint8_t { Help, Version, Compress, Decompress, List };

	struct options {
		command_type command = command_type::Help;
		std::string input, output;
		qoc::pack_options pack;
		bool encrypt = false;
		qoc::extract_options extract;
	};

	[[nodiscard]] inline qoc::unexpected fail(std::string about) {
		return qoc::unexpected(qoc::error { qoc::error_code::InvalidArgument, std::move(about) });
	}

	// Reads the command line. The first problem is remembered, and reading goes on, so that the code below needs no checks.
	class options_parser {
	public:
		[[nodiscard]] qoc::expected<options> parse(const std::vector<std::string>& args) {
			std::vector<std::string> names;
			std::optional<command_type> asked;
				for (_next = 0; _next < args.size();) {
					const std::string& arg = args[_next++];
						if (!arg.starts_with('-') || arg == "-") {
							names.push_back(arg);
							continue;
						}
					// The value may follow after a space or an equals sign: --mode max, --mode=max.
					const std::size_t equals = arg.find('=');
					_option					 = arg.substr(0, equals);
					_attached				 = equals == std::string::npos ? std::nullopt : std::optional(arg.substr(equals + 1));
						if (_is("-h", "--help")) { asked = command_type::Help; }
						else if (_is("-V", "--version")) { asked = command_type::Version; }
						else if (!_general(args) && !_packing(args)) { return fail("unknown option: " + _option); }
						if (_attached) { return fail("this option takes no value: " + _option); }
						if (_error) { return fail(std::move(*_error)); }
				}
				if (asked) { _result.command = *asked; }
				if (asked || names.empty()) { return std::move(_result); }
			return _understand(names);
		}

	private:
		[[nodiscard]] bool _is(const std::string_view short_name, const std::string_view long_name) const {
			return _option == short_name || _option == long_name;
		}

		std::string _value(const std::vector<std::string>& args) {
				if (_attached) { return *std::exchange(_attached, std::nullopt); }
				if (_next < args.size()) { return args[_next++]; }
			_fail("missing value after " + _option);
			return {};
		}

		void _fail(std::string text) {
				if (!_error) { _error = std::move(text); }
		}

		// A number with an optional ending: 4M.
		std::size_t _number(const std::vector<std::string>& args, const std::size_t min, const std::size_t max) {
			const std::string text	= _value(args);
			std::string_view digits = text;
			std::size_t scale		= 1;
				if (digits.ends_with('K')) { scale = std::size_t { 1 } << 10; }
				if (digits.ends_with('M')) { scale = std::size_t { 1 } << 20; }
				if (digits.ends_with('G')) { scale = std::size_t { 1 } << 30; }
				if (scale > 1) { digits.remove_suffix(1); }
			std::size_t value		= 0;
			const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), value);
				if (error != std::errc {} || end != digits.data() + digits.size() || value > max / scale || value * scale < min) {
					_fail(fmt::format("'{}' should be a number from {} to {}", text, min, max));
					return min;
				}
			return value * scale;
		}

		qoc::pack_mode _mode(const std::vector<std::string>& args) {
			const std::string text = _value(args);
				if (text == "0" || text == "fast") { return qoc::pack_mode::Fast; }
				if (text == "1" || text == "high") { return qoc::pack_mode::High; }
				if (text == "2" || text == "max") { return qoc::pack_mode::Max; }
				if (text == "3" || text == "ultra") { return qoc::pack_mode::Ultra; }
			_fail(fmt::format("unknown mode '{}', possible: 0/fast, 1/high, 2/max, 3/ultra", text));
			return qoc::pack_mode::Fast;
		}

		void _filter(const qoc::filter_type filter) {
			std::optional<qoc::filter_type>& chosen = _result.pack.settings.filter;
				if (chosen && *chosen != filter) { _fail("only one of these can be chosen: --x86, --arm, --delta, --no-filter"); }
			chosen = filter;
		}

		void _existing(const qoc::existing_file existing) {
			qoc::existing_file& chosen = _result.extract.existing;
				if (chosen != qoc::existing_file::Fail && chosen != existing) {
					_fail("only one of these can be chosen: --overwrite, --keep");
				}
			chosen = existing;
		}

		// Options that work with every command, or only when unpacking.
		bool _general(const std::vector<std::string>& args) {
				if (_is("-t", "--tasks")) { _result.pack.settings.threads = static_cast<unsigned>(_number(args, 1, 1024)); }
				else if (_is("-f", "--file")) { _result.extract.paths.push_back(_value(args)); }
				else if (_is("-o", "--overwrite")) { _existing(qoc::existing_file::Overwrite); }
				else if (_is("-k", "--keep")) { _existing(qoc::existing_file::Skip); }
				else { return false; }
			return true;
		}

		bool _packing(const std::vector<std::string>& args) {
			qoc::encode_settings& settings = _result.pack.settings;
				if (_is("-m", "--mode")) { settings.mode = _mode(args); }
				else if (_is("-s", "--single")) { _result.pack.single = true; }
				else if (_is("-c", "--chunk")) { settings.chunk = _number(args, qoc::min_chunk, qoc::max_chunk); }
				else if (_is("-b", "--block")) { settings.block = _number(args, qoc::min_block, qoc::max_block); }
				else if (_is("-p", "--package")) {
					_result.pack.package_size = _number(args, qoc::min_package, ~std::size_t { 0 } >> 1);
				}
				else if (_is("-P", "--password")) { _result.encrypt = true; }
				else if (_is("-u", "--unit")) { settings.unit = _number(args, 1, qoc::max_unit); }
				else if (_is("-U", "--force-unit")) {
					settings.unit		= _number(args, 1, qoc::max_unit);
					settings.force_unit = true;
				}
				else if (_is("-x", "--x86")) { _filter(qoc::filter_type::X86); }
				else if (_is("-a", "--arm")) { _filter(qoc::filter_type::Arm64); }
				else if (_is("-d", "--delta")) { _filter(qoc::filter_type::Delta); }
				else if (_is("-F", "--no-filter")) { _filter(qoc::filter_type::None); }
				else { return false; }
			_only_packing = true;
			return true;
		}

		// The command and its names.
		qoc::expected<options> _understand(std::vector<std::string>& names) {
			const std::string& command = names[0];
				if (command == "c" || command == "compress") { _result.command = command_type::Compress; }
				else if (command == "d" || command == "decompress") { _result.command = command_type::Decompress; }
				else if (command == "l" || command == "list") { _result.command = command_type::List; }
				else { return fail("unknown command: " + command + " (help: qoc --help)"); }

			const bool list = _result.command == command_type::List;
				if (names.size() != (list ? 2 : 3)) {
					return fail(list ? "give one archive: qoc list ARCHIVE.qoc" :
									   "give two names: what and where to (help: qoc --help)");
				}
				if (_only_packing && _result.command != command_type::Compress) {
					return fail("mode, chunk, block, unit, filter, --single, packages and password can only be set when packing");
				}
				if (_result.command != command_type::Decompress &&
					(!_result.extract.paths.empty() || _result.extract.existing != qoc::existing_file::Fail)) {
					return fail("--file, --overwrite and --keep only work when unpacking");
				}
			_result.extract.threads = _result.pack.settings.threads;
			_result.input			= std::move(names[1]);
				if (!list) { _result.output = std::move(names[2]); }
			return std::move(_result);
		}

		options _result;
		std::size_t _next = 0;				  // the next argument
		std::string _option;				  // the option we are reading
		std::optional<std::string> _attached; // its value after "=", empty once it is used
		std::optional<std::string> _error;
		bool _only_packing = false; // was an option given that only makes sense for packing?
	};

} // namespace qoc_cli

#endif // _QOC_CLI_OPTIONS_HPP_
