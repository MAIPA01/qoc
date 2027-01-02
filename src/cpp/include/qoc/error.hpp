/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 */

#pragma once
#ifndef _QOC_ERROR_HPP_
#define _QOC_ERROR_HPP_

#include <qoc/config.hpp>

#include <mstd/expected.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace qoc {

	/**
	 * @defgroup qoc_error error
	 * @ingroup qoc
	 * @brief Errors: every function that can fail because of a file or an option returns qoc::expected (<qoc/error.hpp>).
	 * @{
	 */

	/// @brief What went wrong. The numbers never change, the library for C uses the same ones.
	/// @details The library for C also has 1 (not enough memory) and 2 (another exception of the standard library). In C++ these
	/// are exceptions of the standard library, which qoc lets through.
	enum class error_code : std::uint8_t {
		InvalidArgument = 3,  ///< an option outside its limits, or options that do not go together
		NotQoc			= 4,  ///< the data does not start like a QOC file
		UnknownVersion	= 5,  ///< a kind of file this version does not know
		Damaged			= 6,  ///< the content makes no sense, or its checksum does not match
		CutOff			= 7,  ///< the end of the file is missing
		MissingPackage	= 8,  ///< the file is cut off, or one of the packages it is split into is missing
		NeedsPassword	= 9,  ///< the file is encrypted and no password was given
		WrongPassword	= 10, ///< the password is wrong, or the encrypted file was changed: both look the same
		NoEncryption	= 11, ///< the program was built without encryption (link with qoc::crypt)
		NoRandom		= 12, ///< the system gave no random bytes, so it is not possible to encrypt safely
		CannotOpen		= 13, ///< a file or folder cannot be opened
		CannotRead		= 14, ///< a file or folder cannot be read
		CannotWrite		= 15, ///< a file or folder cannot be written
		FileChanged		= 16, ///< a file changed while it was being packed
		AlreadyExists	= 17, ///< a file of this name exists, or two files of the archive have the same name on this system
		PathTooLong		= 18, ///< a path in the packed folder has more than 65000 bytes
		UnsafePath		= 19, ///< a path in the archive leads outside the chosen folder
		NotFound		= 20, ///< there is no such file in the archive
		OutOfRange		= 21, ///< a place outside the data
		Cancelled		= 22, ///< the function that follows the progress asked to stop
		MinNum			= InvalidArgument,
		MaxNum			= Cancelled,
	};

	/// @brief Name of the code, "UNKNOWN" for a value that is not defined.
	[[nodiscard]] constexpr std::string_view to_string(const error_code code) noexcept {
			switch (code) {
			case error_code::InvalidArgument: return "InvalidArgument";
			case error_code::NotQoc:		  return "NotQoc";
			case error_code::UnknownVersion:  return "UnknownVersion";
			case error_code::Damaged:		  return "Damaged";
			case error_code::CutOff:		  return "CutOff";
			case error_code::MissingPackage:  return "MissingPackage";
			case error_code::NeedsPassword:	  return "NeedsPassword";
			case error_code::WrongPassword:	  return "WrongPassword";
			case error_code::NoEncryption:	  return "NoEncryption";
			case error_code::NoRandom:		  return "NoRandom";
			case error_code::CannotOpen:	  return "CannotOpen";
			case error_code::CannotRead:	  return "CannotRead";
			case error_code::CannotWrite:	  return "CannotWrite";
			case error_code::FileChanged:	  return "FileChanged";
			case error_code::AlreadyExists:	  return "AlreadyExists";
			case error_code::PathTooLong:	  return "PathTooLong";
			case error_code::UnsafePath:	  return "UnsafePath";
			case error_code::NotFound:		  return "NotFound";
			case error_code::OutOfRange:	  return "OutOfRange";
			case error_code::Cancelled:		  return "Cancelled";
			}
		return "UNKNOWN";
	}

	/// @brief One sentence for people that explains the code, without a full stop.
	[[nodiscard]] constexpr std::string_view get_error_message(const error_code code) noexcept {
			switch (code) {
			case error_code::InvalidArgument: return "wrong option";
			case error_code::NotQoc:		  return "this is not a QOC file";
			case error_code::UnknownVersion:  return "the file was made by another version of QOC or is damaged";
			case error_code::Damaged:		  return "the file is damaged";
			case error_code::CutOff:		  return "the file is cut off";
			case error_code::MissingPackage:  return "the file is cut off or a package is missing";
			case error_code::NeedsPassword:	  return "the file is encrypted and needs a password";
			case error_code::WrongPassword:	  return "wrong password, or the file was changed";
			case error_code::NoEncryption:	  return "QOC was built without encryption";
			case error_code::NoRandom:		  return "the system gave no random bytes, so it is not possible to encrypt safely";
			case error_code::CannotOpen:	  return "cannot open";
			case error_code::CannotRead:	  return "cannot read";
			case error_code::CannotWrite:	  return "cannot write";
			case error_code::FileChanged:	  return "the file changed while it was being packed";
			case error_code::AlreadyExists:	  return "the file already exists";
			case error_code::PathTooLong:	  return "the path is too long";
			case error_code::UnsafePath:	  return "unsafe path in the archive";
			case error_code::NotFound:		  return "not in the archive";
			case error_code::OutOfRange:	  return "a place outside the data";
			case error_code::Cancelled:		  return "stopped";
			}
		return "unknown error";
	}

	/// @brief An error: its code and what it is about.
	struct error {
		/// @brief What went wrong.
		error_code code = error_code::InvalidArgument;
		/// @brief Which file, option or part of the data it is about (UTF-8), may be empty.
		// NOLINTNEXTLINE(readability-redundant-member-init): without {} compilers warn about `error { code }`
		std::string about {};

		/// @brief The whole sentence for people, for example "cannot open: photos/a.png".
		[[nodiscard]] std::string message() const {
			std::string text(get_error_message(code));
				if (!about.empty()) { text.append(": ").append(about); }
			return text;
		}

		/// @brief Are the codes and the descriptions the same?
		[[nodiscard]] bool operator==(const error&) const = default;
	};

	/// @brief A result or an error, with the interface of std::expected.
	template<class T>
	using expected	 = mstd::expected<T, error>;
	/// @brief An error to return from a function that returns qoc::expected.
	using unexpected = mstd::unexpected<error>;

	/// @}

	namespace detail {

		[[nodiscard]] inline unexpected fail(const error_code code, std::string about = {}) {
			return unexpected(error { code, std::move(about) });
		}

		// Hands an error over to the caller: if (!result) { return pass(result); }
		template<class T>
		[[nodiscard]] unexpected pass(expected<T>& result) {
			return unexpected(std::move(result).error());
		}

	} // namespace detail
} // namespace qoc

#endif // _QOC_ERROR_HPP_
