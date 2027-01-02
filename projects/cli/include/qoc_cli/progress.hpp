/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 */

// The line with the percent of finished work, and stopping with Ctrl+C.

#pragma once
#ifndef _QOC_CLI_PROGRESS_HPP_
#define _QOC_CLI_PROGRESS_HPP_

#include <qoc/qoc.hpp>

#include <fmt/format.h>

#include <csignal>
#include <cstdint>
#include <cstdio>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace qoc_cli {

	// Set by Ctrl+C. The work ends as soon as it can and removes its unfinished files.
	inline volatile std::sig_atomic_t interrupted = 0;

	class progress_line {
	public:
		progress_line() {
#ifdef _WIN32
			_visible = _isatty(_fileno(stderr)) != 0;
#else
			_visible = isatty(STDERR_FILENO) != 0;
#endif
			std::signal(SIGINT, [](int) {
				interrupted = 1;
				std::signal(SIGINT, SIG_DFL); // the second time the program ends at once
			});
		}

		progress_line(const progress_line&)			   = delete;
		progress_line& operator=(const progress_line&) = delete;
		progress_line(progress_line&&)				   = delete;
		progress_line& operator=(progress_line&&)	   = delete;

		~progress_line() { std::signal(SIGINT, SIG_DFL); }

		// The function uses this object, so it has to stay where it is.
		[[nodiscard]] qoc::progress_function function() {
			return [this](const std::uint64_t done, const std::uint64_t total) {
				const auto percent =
				  static_cast<int>(100.0 * static_cast<double>(done) / static_cast<double>(total > 0 ? total : 1));
					if (_visible && percent != _percent) {
						_percent = percent;
						fmt::print(stderr, "\r{:3}%", percent);
						std::fflush(stderr);
					}
				return interrupted == 0;
			};
		}

		void clear() const {
				if (_percent >= 0) { fmt::print(stderr, "\r    \r"); }
		}

	private:
		bool _visible = false;
		int _percent  = -1; // shown now
	};

} // namespace qoc_cli

#endif // _QOC_CLI_PROGRESS_HPP_
