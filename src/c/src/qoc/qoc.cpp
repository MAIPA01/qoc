/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 */

// The functions for C from <qoc/qoc.h>. Every one calls the library for C++ and turns its errors and the exceptions of the
// standard library into a result, because an exception must not reach a program written in C.
#include <qoc/qoc.h>
#include <qoc/qoc.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
	// The numbers in both libraries have to be the same, then no table is needed.
	consteval bool same(const qoc::error_code cpp, const qoc_result_t c) { return static_cast<int>(cpp) == static_cast<int>(c); }

	consteval bool same(const qoc::pack_mode cpp, const qoc_mode_t c) { return static_cast<int>(cpp) == static_cast<int>(c); }

	consteval bool same(const qoc::existing_file cpp, const qoc_existing_t c) {
		return static_cast<int>(cpp) == static_cast<int>(c);
	}

	static_assert(same(qoc::error_code::InvalidArgument, QOC_ERROR_INVALID_ARGUMENT));
	static_assert(same(qoc::error_code::NotQoc, QOC_ERROR_NOT_QOC));
	static_assert(same(qoc::error_code::UnknownVersion, QOC_ERROR_UNKNOWN_VERSION));
	static_assert(same(qoc::error_code::Damaged, QOC_ERROR_DAMAGED));
	static_assert(same(qoc::error_code::CutOff, QOC_ERROR_CUT_OFF));
	static_assert(same(qoc::error_code::MissingPackage, QOC_ERROR_MISSING_PACKAGE));
	static_assert(same(qoc::error_code::NeedsPassword, QOC_ERROR_NEEDS_PASSWORD));
	static_assert(same(qoc::error_code::WrongPassword, QOC_ERROR_WRONG_PASSWORD));
	static_assert(same(qoc::error_code::NoEncryption, QOC_ERROR_NO_ENCRYPTION));
	static_assert(same(qoc::error_code::NoRandom, QOC_ERROR_NO_RANDOM));
	static_assert(same(qoc::error_code::CannotOpen, QOC_ERROR_CANNOT_OPEN));
	static_assert(same(qoc::error_code::CannotRead, QOC_ERROR_CANNOT_READ));
	static_assert(same(qoc::error_code::CannotWrite, QOC_ERROR_CANNOT_WRITE));
	static_assert(same(qoc::error_code::FileChanged, QOC_ERROR_FILE_CHANGED));
	static_assert(same(qoc::error_code::AlreadyExists, QOC_ERROR_ALREADY_EXISTS));
	static_assert(same(qoc::error_code::PathTooLong, QOC_ERROR_PATH_TOO_LONG));
	static_assert(same(qoc::error_code::UnsafePath, QOC_ERROR_UNSAFE_PATH));
	static_assert(same(qoc::error_code::NotFound, QOC_ERROR_NOT_FOUND));
	static_assert(same(qoc::error_code::OutOfRange, QOC_ERROR_OUT_OF_RANGE));
	static_assert(same(qoc::error_code::Cancelled, QOC_ERROR_CANCELLED));
	static_assert(same(qoc::error_code::MaxNum, QOC_RESULT_MAX_NUM));
	static_assert(same(qoc::existing_file::Fail, QOC_EXISTING_FAIL));
	static_assert(same(qoc::existing_file::Skip, QOC_EXISTING_SKIP));
	static_assert(same(qoc::existing_file::Overwrite, QOC_EXISTING_OVERWRITE));
	static_assert(same(qoc::existing_file::MaxNum, QOC_EXISTING_MAX_NUM));
	static_assert(same(qoc::pack_mode::Fast, QOC_MODE_FAST));
	static_assert(same(qoc::pack_mode::High, QOC_MODE_HIGH));
	static_assert(same(qoc::pack_mode::Max, QOC_MODE_MAX));
	static_assert(same(qoc::pack_mode::Ultra, QOC_MODE_ULTRA));
	static_assert(same(qoc::pack_mode::MaxNum, QOC_MODE_MAX_NUM));

	// A fixed place for the message, so that reporting an error needs no memory and cannot fail.
	thread_local std::array<char, 1024> last_message {};

	qoc_result_t report(const qoc_result_t result, const std::string_view message) noexcept {
		std::size_t size = std::min(message.size(), last_message.size() - 1);
			if (size < message.size()) {
					// do not cut a letter in half: bytes 10xxxxxx continue one
					while (size > 0 && (static_cast<unsigned char>(message[size]) & 0xC0u) == 0x80u) { --size; }
			}
		std::memcpy(last_message.data(), message.data(), size);
		last_message[size] = '\0';
		return result;
	}

	qoc_result_t report(const qoc::error& error) { return report(static_cast<qoc_result_t>(error.code), error.message()); }

	qoc_result_t missing(const char* const parameter) {
		return report({ qoc::error_code::InvalidArgument, std::string(parameter) + " must not be NULL" });
	}

	// Calls job(), which returns a result, and catches everything it throws.
	template<class Job>
	qoc_result_t guarded(const Job& job) noexcept {
			try {
				return job();
			}
			catch (const std::bad_alloc&) {
				return report(QOC_ERROR_OUT_OF_MEMORY, qoc_get_result_message(QOC_ERROR_OUT_OF_MEMORY));
			}
			catch (const std::exception& exception) {
				return report(QOC_ERROR_OTHER, exception.what());
			}
			catch (...) {
				return report(QOC_ERROR_OTHER, qoc_get_result_message(QOC_ERROR_OTHER));
			}
	}

	std::string_view text_of(const char* const text) { return text == nullptr ? std::string_view() : std::string_view(text); }

	qoc::data_view view_of(const void* const data, const std::size_t size) {
		return { static_cast<const qoc::byte_t*>(data), size };
	}

	// The result for C lies in memory from malloc, so that qoc_free does not have to know its size.
	qoc_result_t copy_out(const qoc::buffer& data, void** const out_data, std::size_t* const out_size) {
		void* const memory = std::malloc(std::max<std::size_t>(data.size(), 1)); // NOLINT(cppcoreguidelines-no-malloc)
			if (memory == nullptr) { throw std::bad_alloc(); }
		std::ranges::copy(data, static_cast<qoc::byte_t*>(memory));
		*out_data = memory;
		*out_size = data.size();
		return QOC_SUCCESS;
	}

	qoc::unexpected wrong(const char* const about) {
		return qoc::unexpected(qoc::error { qoc::error_code::InvalidArgument, about });
	}

	bool all_zero(const std::span<const std::uint8_t> reserved) {
		return std::ranges::all_of(reserved, [](const std::uint8_t value) { return value == 0; });
	}

	qoc::progress_function progress_of(const qoc_progress_t function, void* const user_data) {
			if (function == nullptr) { return {}; }
		return [function, user_data](const std::uint64_t done, const std::uint64_t total) {
			return function(user_data, done, total) != QOC_FALSE;
		};
	}

	qoc::expected<qoc::extract_options> options_of(const qoc_extract_options_t* const given) {
		qoc::extract_options options;
			if (given == nullptr) { return options; }
			if (given->existing < QOC_EXISTING_MIN_NUM || given->existing > QOC_EXISTING_MAX_NUM) {
				return wrong("there is no such choice for existing files");
			}
			if (!all_zero(given->reserved)) { return wrong("the reserved options have to be 0"); }
			if (given->paths == nullptr && given->path_count > 0) { return wrong("paths must not be NULL"); }
		options.paths.reserve(given->path_count);
			for (std::size_t i = 0; i < given->path_count; ++i) {
					if (given->paths[i] == nullptr) { return wrong("a path must not be NULL"); }
				options.paths.emplace_back(given->paths[i]);
			}
		options.existing = static_cast<qoc::existing_file>(given->existing);
		options.threads	 = given->threads;
		options.progress = progress_of(given->progress, given->user_data);
		return options;
	}

	qoc::expected<qoc::pack_options> options_of(const qoc_options_t* const given) {
		qoc::pack_options options;
			if (given == nullptr) { return options; }
			if (given->mode < QOC_MODE_MIN_NUM || given->mode > QOC_MODE_MAX_NUM) { return wrong("there is no such mode"); }
			if (!all_zero(given->reserved)) { return wrong("the reserved options have to be 0"); }
			if (given->block > qoc::max_block) { return wrong("the block is too large"); }
			if (given->chunk > qoc::max_chunk) { return wrong("the chunk is too large"); }
		qoc::encode_settings& settings = options.settings;
		settings.mode				   = static_cast<qoc::pack_mode>(given->mode);
		settings.threads			   = given->threads;
			if (given->block != 0) { settings.block = static_cast<std::size_t>(given->block); }
		settings.chunk = static_cast<std::size_t>(given->chunk);
			if (given->unit != 0) { settings.unit = given->unit; }
		settings.force_unit = given->force_unit != QOC_FALSE;
			switch (given->filter) {
			case QOC_FILTER_AUTO:  break;
			case QOC_FILTER_NONE:  settings.filter = qoc::filter_type::None; break;
			case QOC_FILTER_X86:   settings.filter = qoc::filter_type::X86; break;
			case QOC_FILTER_ARM64: settings.filter = qoc::filter_type::Arm64; break;
			case QOC_FILTER_DELTA: settings.filter = qoc::filter_type::Delta; break;
			default:			   return wrong("there is no such filter");
			}
		options.single		 = given->single != QOC_FALSE;
		options.package_size = given->package_size;
			if (given->password != nullptr) { options.password = given->password; }
		options.progress = progress_of(given->progress, given->user_data);
		return options;
	}
} // namespace

struct qoc_archive_t {
	qoc::archive archive;
};

struct qoc_reader_t {
	qoc::archive_reader reader;
};

namespace {
	qoc_result_t give_archive(qoc::expected<qoc::archive> archive, qoc_archive_t** const out_archive) {
			if (!archive) { return report(archive.error()); }
		*out_archive = new qoc_archive_t { std::move(*archive) }; // NOLINT(cppcoreguidelines-owning-memory)
		return QOC_SUCCESS;
	}

	qoc_result_t give_stats(const qoc::expected<qoc::extract_result>& done, qoc_extract_stats_t* const out_stats) {
			if (!done) { return report(done.error()); }
			if (out_stats != nullptr) { *out_stats = { done->files, done->skipped }; }
		return QOC_SUCCESS;
	}

	// The entry with this number, nullptr if there is none.
	const qoc::archive_entry* entry_at(const qoc_archive_t& archive, const std::size_t index) {
		const std::vector<qoc::archive_entry>& entries = archive.archive.entries();
		return index < entries.size() ? &entries[index] : nullptr;
	}
} // namespace

extern "C" {
	const char* qoc_result_to_string(const qoc_result_t result) {
			switch (result) {
			case QOC_SUCCESS:				 return "QOC_SUCCESS";
			case QOC_ERROR_OUT_OF_MEMORY:	 return "QOC_ERROR_OUT_OF_MEMORY";
			case QOC_ERROR_OTHER:			 return "QOC_ERROR_OTHER";
			case QOC_ERROR_INVALID_ARGUMENT: return "QOC_ERROR_INVALID_ARGUMENT";
			case QOC_ERROR_NOT_QOC:			 return "QOC_ERROR_NOT_QOC";
			case QOC_ERROR_UNKNOWN_VERSION:	 return "QOC_ERROR_UNKNOWN_VERSION";
			case QOC_ERROR_DAMAGED:			 return "QOC_ERROR_DAMAGED";
			case QOC_ERROR_CUT_OFF:			 return "QOC_ERROR_CUT_OFF";
			case QOC_ERROR_MISSING_PACKAGE:	 return "QOC_ERROR_MISSING_PACKAGE";
			case QOC_ERROR_NEEDS_PASSWORD:	 return "QOC_ERROR_NEEDS_PASSWORD";
			case QOC_ERROR_WRONG_PASSWORD:	 return "QOC_ERROR_WRONG_PASSWORD";
			case QOC_ERROR_NO_ENCRYPTION:	 return "QOC_ERROR_NO_ENCRYPTION";
			case QOC_ERROR_NO_RANDOM:		 return "QOC_ERROR_NO_RANDOM";
			case QOC_ERROR_CANNOT_OPEN:		 return "QOC_ERROR_CANNOT_OPEN";
			case QOC_ERROR_CANNOT_READ:		 return "QOC_ERROR_CANNOT_READ";
			case QOC_ERROR_CANNOT_WRITE:	 return "QOC_ERROR_CANNOT_WRITE";
			case QOC_ERROR_FILE_CHANGED:	 return "QOC_ERROR_FILE_CHANGED";
			case QOC_ERROR_ALREADY_EXISTS:	 return "QOC_ERROR_ALREADY_EXISTS";
			case QOC_ERROR_PATH_TOO_LONG:	 return "QOC_ERROR_PATH_TOO_LONG";
			case QOC_ERROR_UNSAFE_PATH:		 return "QOC_ERROR_UNSAFE_PATH";
			case QOC_ERROR_NOT_FOUND:		 return "QOC_ERROR_NOT_FOUND";
			case QOC_ERROR_OUT_OF_RANGE:	 return "QOC_ERROR_OUT_OF_RANGE";
			case QOC_ERROR_CANCELLED:		 return "QOC_ERROR_CANCELLED";
			}
		return "UNKNOWN";
	}

	const char* qoc_get_result_message(const qoc_result_t result) {
			if (result == QOC_SUCCESS) { return "success"; }
			if (result == QOC_ERROR_OUT_OF_MEMORY) { return "not enough memory"; }
			if (result < QOC_ERROR_INVALID_ARGUMENT || result > QOC_RESULT_MAX_NUM) { return "unknown error"; }
		return qoc::get_error_message(static_cast<qoc::error_code>(result)).data(); // made of literals, so it ends with a zero
	}

	const char* qoc_get_last_error_message(void) { return last_message.data(); }

	int32_t qoc_get_version(void) { return QOC_VERSION_INT; }

	const char* qoc_mode_to_string(const qoc_mode_t mode) {
			switch (mode) {
			case QOC_MODE_FAST:	 return "QOC_MODE_FAST";
			case QOC_MODE_HIGH:	 return "QOC_MODE_HIGH";
			case QOC_MODE_MAX:	 return "QOC_MODE_MAX";
			case QOC_MODE_ULTRA: return "QOC_MODE_ULTRA";
			}
		return "UNKNOWN";
	}

	const char* qoc_filter_to_string(const qoc_filter_t filter) {
			switch (filter) {
			case QOC_FILTER_AUTO:  return "QOC_FILTER_AUTO";
			case QOC_FILTER_NONE:  return "QOC_FILTER_NONE";
			case QOC_FILTER_X86:   return "QOC_FILTER_X86";
			case QOC_FILTER_ARM64: return "QOC_FILTER_ARM64";
			case QOC_FILTER_DELTA: return "QOC_FILTER_DELTA";
			}
		return "UNKNOWN";
	}

	const char* qoc_existing_to_string(const qoc_existing_t existing) {
			switch (existing) {
			case QOC_EXISTING_FAIL:		 return "QOC_EXISTING_FAIL";
			case QOC_EXISTING_SKIP:		 return "QOC_EXISTING_SKIP";
			case QOC_EXISTING_OVERWRITE: return "QOC_EXISTING_OVERWRITE";
			}
		return "UNKNOWN";
	}

	qoc_result_t qoc_pack(const char* const input, const char* const output, const qoc_options_t* const options,
	  qoc_pack_stats_t* const out_stats) {
		return guarded([&] {
			if (input == nullptr) { return missing("input"); }
			if (output == nullptr) { return missing("output"); }
		const qoc::expected<qoc::pack_options> given = options_of(options);
			if (!given) { return report(given.error()); }
		const qoc::expected<qoc::pack_result> done = qoc::pack(qoc::to_path(input), qoc::to_path(output), *given);
			if (!done) { return report(done.error()); }
			if (out_stats != nullptr) { *out_stats = { done->size, done->packed_size, done->packages, done->skipped }; }
		return QOC_SUCCESS;
		});
	}

	qoc_result_t qoc_pack_memory(const void* const data, const size_t size, const qoc_options_t* const options,
	  void** const out_packed, size_t* const out_packed_size) {
		return guarded([&] {
			if (data == nullptr && size > 0) { return missing("data"); }
			if (out_packed == nullptr) { return missing("out_packed"); }
			if (out_packed_size == nullptr) { return missing("out_packed_size"); }
		const qoc::expected<qoc::pack_options> given = options_of(options);
			if (!given) { return report(given.error()); }
		const qoc::expected<qoc::buffer> packed = qoc::pack(view_of(data, size), *given);
			if (!packed) { return report(packed.error()); }
		return copy_out(*packed, out_packed, out_packed_size);
		});
	}

	qoc_result_t qoc_unpack_memory(const void* const packed, const size_t packed_size, const char* const password,
	  const uint32_t threads, void** const out_data, size_t* const out_size) {
		return guarded([&] {
			if (packed == nullptr) { return missing("packed"); }
			if (out_data == nullptr) { return missing("out_data"); }
			if (out_size == nullptr) { return missing("out_size"); }
		const qoc::expected<qoc::buffer> data = qoc::unpack(view_of(packed, packed_size), text_of(password), threads);
			if (!data) { return report(data.error()); }
		return copy_out(*data, out_data, out_size);
		});
	}

	void qoc_free(void* const data) { std::free(data); } // NOLINT(cppcoreguidelines-no-malloc)

	void qoc_release_thread_memory(void) { qoc::release_thread_memory(); }

	qoc_result_t qoc_is_locked(const char* const path, qoc_bool_t* const out_locked) {
		return guarded([&] {
			if (path == nullptr) { return missing("path"); }
			if (out_locked == nullptr) { return missing("out_locked"); }
		const qoc::expected<qoc::lock_state> state = qoc::archive::get_lock_state(qoc::to_path(path));
			if (!state) { return report(state.error()); }
		*out_locked = *state == qoc::lock_state::Locked ? QOC_TRUE : QOC_FALSE;
		return QOC_SUCCESS;
		});
	}

	qoc_result_t qoc_is_locked_memory(const void* const packed, const size_t packed_size, qoc_bool_t* const out_locked) {
		return guarded([&] {
			if (packed == nullptr) { return missing("packed"); }
			if (out_locked == nullptr) { return missing("out_locked"); }
		const qoc::expected<qoc::lock_state> state = qoc::archive::get_lock_state(view_of(packed, packed_size));
			if (!state) { return report(state.error()); }
		*out_locked = *state == qoc::lock_state::Locked ? QOC_TRUE : QOC_FALSE;
		return QOC_SUCCESS;
		});
	}

	qoc_result_t qoc_archive_open(const char* const path, const char* const password, const uint32_t threads,
	  qoc_archive_t** const out_archive) {
		return guarded([&] {
			if (path == nullptr) { return missing("path"); }
			if (out_archive == nullptr) { return missing("out_archive"); }
		return give_archive(qoc::archive::open(qoc::to_path(path), text_of(password), threads), out_archive);
		});
	}

	qoc_result_t qoc_archive_open_memory(const void* const packed, const size_t packed_size, const char* const password,
	  const uint32_t threads, qoc_archive_t** const out_archive) {
		return guarded([&] {
			if (packed == nullptr) { return missing("packed"); }
			if (out_archive == nullptr) { return missing("out_archive"); }
		return give_archive(qoc::archive::open(view_of(packed, packed_size), text_of(password), threads), out_archive);
		});
	}

	void qoc_archive_close(qoc_archive_t* const archive) { delete archive; } // NOLINT(cppcoreguidelines-owning-memory)

	qoc_bool_t qoc_archive_is_folder(const qoc_archive_t* const archive) {
		return archive != nullptr && archive->archive.is_folder() ? QOC_TRUE : QOC_FALSE;
	}

	uint64_t qoc_archive_size(const qoc_archive_t* const archive) { return archive == nullptr ? 0 : archive->archive.size(); }

	uint64_t qoc_archive_packed_size(const qoc_archive_t* const archive) {
		return archive == nullptr ? 0 : archive->archive.packed_size();
	}

	size_t qoc_archive_count(const qoc_archive_t* const archive) {
		return archive == nullptr ? 0 : archive->archive.entries().size();
	}

	qoc_result_t qoc_archive_get(const qoc_archive_t* const archive, const size_t index, qoc_entry_t* const out_entry) {
		return guarded([&] {
			if (archive == nullptr) { return missing("archive"); }
			if (out_entry == nullptr) { return missing("out_entry"); }
		const qoc::archive_entry* const entry = entry_at(*archive, index);
			if (entry == nullptr) { return report({ qoc::error_code::OutOfRange, "there is no entry with this number" }); }
		*out_entry = { entry->path.c_str(), entry->size, entry->time, static_cast<qoc_bool_t>(entry->is_folder()),
			static_cast<qoc_bool_t>(entry->program) };
		return QOC_SUCCESS;
		});
	}

	qoc_result_t qoc_archive_find(const qoc_archive_t* const archive, const char* const path, size_t* const out_index) {
		return guarded([&] {
			if (archive == nullptr) { return missing("archive"); }
			if (path == nullptr) { return missing("path"); }
			if (out_index == nullptr) { return missing("out_index"); }
		const qoc::archive_entry* const entry = archive->archive.find(path);
			if (entry == nullptr) { return report({ qoc::error_code::NotFound, path }); }
		*out_index = static_cast<std::size_t>(entry - archive->archive.entries().data());
		return QOC_SUCCESS;
		});
	}

	qoc_result_t qoc_archive_read(const qoc_archive_t* const archive, const size_t index, const uint64_t offset,
	  void* const out_data, const size_t size, const uint32_t threads) {
		return guarded([&] {
			if (archive == nullptr) { return missing("archive"); }
			if (out_data == nullptr && size > 0) { return missing("out_data"); }
		const qoc::archive_entry* const entry = entry_at(*archive, index);
			if (entry == nullptr) { return report({ qoc::error_code::OutOfRange, "there is no entry with this number" }); }
		const qoc::expected<void> done =
		  archive->archive.read(*entry, offset, { static_cast<qoc::byte_t*>(out_data), size }, threads);
		return done ? QOC_SUCCESS : report(done.error());
		});
	}

	qoc_result_t qoc_archive_extract(const qoc_archive_t* const archive, const char* const target,
	  const qoc_extract_options_t* const options, qoc_extract_stats_t* const out_stats) {
		return guarded([&] {
			if (archive == nullptr) { return missing("archive"); }
			if (target == nullptr) { return missing("target"); }
		const qoc::expected<qoc::extract_options> given = options_of(options);
			if (!given) { return report(given.error()); }
		return give_stats(archive->archive.extract(qoc::to_path(target), *given), out_stats);
		});
	}

	qoc_result_t qoc_unpack(const char* const input, const char* const output, const char* const password,
	  const qoc_extract_options_t* const options, qoc_extract_stats_t* const out_stats) {
		return guarded([&] {
			if (input == nullptr) { return missing("input"); }
			if (output == nullptr) { return missing("output"); }
		const qoc::expected<qoc::extract_options> given = options_of(options);
			if (!given) { return report(given.error()); }
		return give_stats(qoc::unpack(qoc::to_path(input), qoc::to_path(output), *given, text_of(password)), out_stats);
		});
	}

	qoc_result_t qoc_reader_open(const qoc_archive_t* const archive, const size_t index, const uint32_t threads,
	  qoc_reader_t** const out_reader) {
		return guarded([&] {
			if (archive == nullptr) { return missing("archive"); }
			if (out_reader == nullptr) { return missing("out_reader"); }
		const qoc::archive_entry* const entry = entry_at(*archive, index);
			if (entry == nullptr) { return report({ qoc::error_code::OutOfRange, "there is no entry with this number" }); }
		qoc::expected<qoc::archive_reader> reader = archive->archive.reader(*entry, threads);
			if (!reader) { return report(reader.error()); }
		*out_reader = new qoc_reader_t { std::move(*reader) }; // NOLINT(cppcoreguidelines-owning-memory)
		return QOC_SUCCESS;
		});
	}

	qoc_result_t qoc_reader_read(qoc_reader_t* const reader, void* const out_data, const size_t size, size_t* const out_size) {
		return guarded([&] {
			if (reader == nullptr) { return missing("reader"); }
			if (out_data == nullptr && size > 0) { return missing("out_data"); }
			if (out_size == nullptr) { return missing("out_size"); }
		const qoc::expected<std::size_t> count = reader->reader.read({ static_cast<qoc::byte_t*>(out_data), size });
			if (!count) { return report(count.error()); }
		*out_size = *count;
		return QOC_SUCCESS;
		});
	}

	qoc_result_t qoc_reader_seek(qoc_reader_t* const reader, const uint64_t position) {
		return guarded([&] {
			if (reader == nullptr) { return missing("reader"); }
		const qoc::expected<void> done = reader->reader.seek(position);
		return done ? QOC_SUCCESS : report(done.error());
		});
	}

	uint64_t qoc_reader_position(const qoc_reader_t* const reader) { return reader == nullptr ? 0 : reader->reader.position(); }

	uint64_t qoc_reader_size(const qoc_reader_t* const reader) { return reader == nullptr ? 0 : reader->reader.size(); }

	void qoc_reader_close(qoc_reader_t* const reader) { delete reader; } // NOLINT(cppcoreguidelines-owning-memory)
} // extern "C"
