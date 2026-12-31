/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 */

// Asking for a password.

#pragma once
#ifndef _QOC_CLI_PASSWORD_HPP_
#define _QOC_CLI_PASSWORD_HPP_

#ifdef QOC_ENABLE_ENCRYPTION

#include <qoc/crypt.hpp>
#include <qoc/qoc.hpp>

#include <qoc_cli/options.hpp>

#include <fmt/format.h>

#include <cstddef>
#include <cstdio>
#include <iostream>
#include <string>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <termios.h>
#include <unistd.h>
#endif

namespace qoc_cli {

	inline bool is_terminal() {
#ifdef _WIN32
		DWORD mode = 0;
		return GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), &mode) != 0;
#else
		return isatty(STDIN_FILENO) != 0;
#endif
	}

#ifdef _WIN32
	// Reads a line from the console, which gives UTF-16. The screen does not show it.
	inline bool read_hidden(std::string& text) {
		const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
		DWORD mode		   = 0;
		GetConsoleMode(input, &mode);
		std::wstring wide(512, L'\0');
		DWORD count = 0;
		SetConsoleMode(input, (mode & ~static_cast<DWORD>(ENABLE_ECHO_INPUT)) | ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT);
		const bool ok = ReadConsoleW(input, wide.data(), 511, &count, nullptr) != 0;
		SetConsoleMode(input, mode);
			while (count > 0 && (wide[count - 1] == L'\n' || wide[count - 1] == L'\r')) { --count; }
		text.resize(1023);
		const int size =
		  WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(count), text.data(), 1023, nullptr, nullptr);
		text.resize(static_cast<std::size_t>(size));
		SecureZeroMemory(wide.data(), wide.size() * sizeof(wchar_t));
		return ok;
	}
#else
	inline bool read_hidden(std::string& text) {
		termios old {};
		const bool known = tcgetattr(STDIN_FILENO, &old) == 0;
			if (known) {
				termios hidden = old;
				hidden.c_lflag &= ~static_cast<tcflag_t>(ECHO);
				tcsetattr(STDIN_FILENO, TCSAFLUSH, &hidden);
			}
		const bool ok = static_cast<bool>(std::getline(std::cin, text));
			if (known) { tcsetattr(STDIN_FILENO, TCSAFLUSH, &old); }
		return ok;
	}
#endif

	// Reads a password so that it does not show on the screen. If the input is not a terminal, it reads one line,
	// so a script can supply the password. An option is not allowed, because other programs could see it.
	inline qoc::expected<std::string> read_password(const char* const question) {
		std::string text;
		text.reserve(1024); // plenty of room right away, so that the password leaves no copies in memory
			if (is_terminal()) {
				fmt::print(stderr, "{}", question);
				const bool ok = read_hidden(text);
				fmt::print(stderr, "\n");
					if (!ok) { return fail("cannot read the password"); }
			}
			else { std::getline(std::cin, text); }
			if (text.ends_with('\r')) { text.pop_back(); }
		return text;
	}

	// Asks for a password for a new archive.
	inline qoc::expected<std::string> new_password() {
		qoc::expected<std::string> password = read_password("Password: ");
			if (!password) { return password; }
			if (password->empty()) { return fail("the password must not be empty"); }
			if (is_terminal()) {
					if (password->size() < 12) {
						fmt::print(stderr, "Warning: a short password is easy to guess. A few random words are better.\n");
					}
				qoc::expected<std::string> repeated = read_password("Repeat the password: ");
					if (!repeated) { return repeated; }
					if (qoc::secret(std::move(*repeated)).text() != *password) { return fail("the passwords differ"); }
			}
		return password;
	}

} // namespace qoc_cli

#endif // QOC_ENABLE_ENCRYPTION

#endif // _QOC_CLI_PASSWORD_HPP_
