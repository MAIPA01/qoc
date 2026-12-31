/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 */

// QOC: everything the qoc program can do, for use in your own program.
//
//   pack      packs a file or folder on the disk: modes, packages, password
//   archive   opens a packed file on the disk or in memory: the list, single files, unpacking everything

#pragma once
#ifndef _QOC_ARCHIVE_HPP_
#define _QOC_ARCHIVE_HPP_

#include <qoc/bytes.hpp>
#include <qoc/decode.hpp>
#include <qoc/disk.hpp>
#include <qoc/encode.hpp>
#include <qoc/error.hpp>
#include <qoc/file_system.hpp>
#include <qoc/folder.hpp>
#ifdef QOC_ENABLE_ENCRYPTION
#include <qoc/crypt.hpp>
#endif

#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace qoc {

	/**
	 * @defgroup qoc_archive archive
	 * @ingroup qoc
	 * @brief Packing files and folders and opening packed ones (<qoc/archive.hpp>).
	 * @details For passwords link with qoc::crypt in CMake, otherwise only qoc::qoc is needed.
	 * @{
	 */

	/// @brief The smallest value of pack_options::package_size, in bytes.
	inline constexpr std::uint64_t min_package = 1024;

	/// @brief Options of qoc::pack. The default ones suit any data.
	struct pack_options {
		/// @brief The mode, the number of threads and more.
		encode_settings settings {};
		/// @brief For folders: every file on its own, so that one file can be unpacked in a moment. The result is larger.
		bool single				   = false;
		/// @brief Cut the result into packages of at most this size: result.qoc, result.001.qoc, ...; 0 = one file.
		std::uint64_t package_size = 0;
		/// @brief The password, empty = do not encrypt. The text has to stay where it is until qoc::pack returns.
		std::string_view password {}; // NOLINT(readability-redundant-member-init)
	};

	/// @brief What qoc::pack did.
	struct pack_result {
		/// @brief Size of the data.
		std::uint64_t size		  = 0;
		/// @brief Size of the packed file, all packages together.
		std::uint64_t packed_size = 0;
		/// @brief Number of packages, 1 for one file.
		std::size_t packages	  = 0;
		/// @brief Links and special files, which are not packed.
		std::size_t skipped		  = 0;
	};

	/// @}

	namespace detail {

		// The file being read must not be the one being written.
		inline expected<void> check_different(const fs::path& input, const fs::path& output) {
			std::error_code ignored;
				if (fs::equivalent(input, output, ignored)) {
					return fail(error_code::InvalidArgument, "the result would overwrite its own source: " + to_text(output));
				}
			return {};
		}

		// Packs through `to`, encrypting if there is a password. `get` is described at encode_blocks.
		template<class Get>
		expected<void> pack_to(data_sink& to, const std::uint64_t size, const Get& get, const encode_settings& settings,
		  const data_layout& layout, const std::string_view password) {
			data_sink* sink = &to;
#ifdef QOC_ENABLE_ENCRYPTION
			encrypted_sink locked(to, settings.threads);
				if (!password.empty()) {
						if (expected<void> done = locked.start(secret(password)); !done) { return done; }
					sink = &locked;
				}
#else
				if (!password.empty()) { return fail(error_code::NoEncryption); }
#endif
				if (expected<void> done =
					  encode_blocks(size, get, settings, layout, [&](const data_view part) { return sink->write(part); });
				  !done) {
					return done;
				}
			return sink->finish();
		}

	} // namespace detail

	/// @brief Packs a file or a whole folder. The data may be larger than memory.
	/// @param input The file or folder.
	/// @param output The packed file. An existing one is overwritten. If packing fails, no unfinished file is left behind.
	/// @param options Options of packing.
	/// @return Sizes and other numbers, or an error.
	/// @ingroup qoc_archive
	[[nodiscard]] inline expected<pack_result> pack(const std::filesystem::path& input, const std::filesystem::path& output,
	  const pack_options& options = {}) {
		namespace fs = std::filesystem;
		using detail::fail, detail::fail_at, detail::pass;
		encode_settings settings = options.settings;
			if (expected<void> done = detail::check_settings(settings); !done) { return pass(done); }
			if (options.package_size != 0 && options.package_size < min_package) {
				return fail(error_code::InvalidArgument, fmt::format("a package should have at least {} bytes", min_package));
			}

		pack_result result;
		detail::data_layout layout;
		detail::folder_data folder;
		std::unique_ptr<detail::data_source> file;
		std::error_code error;
		layout.folder = fs::is_directory(input, error);
			if (layout.folder) {
				// The result may lie in the folder being packed, but must not pack itself.
				const fs::path self					= fs::weakly_canonical(output, error);
				expected<detail::folder_data> found = detail::scan_folder(input,
				  [&](const fs::path& name) { // the names first, because the exact place takes the system long to find
					  std::error_code ignored;
					  return detail::main_name(name).filename() == self.filename() &&
							 detail::main_name(fs::weakly_canonical(name, ignored)) == self;
				  });
					if (!found) { return pass(found); }
				folder		   = std::move(*found);
				result.skipped = folder.skipped;
				result.size	   = folder.size;
					if (options.single) { layout.files = folder.starts(); }
					else if (settings.chunk == 0 && settings.mode == pack_mode::Fast) {
						settings.chunk = 8u << 20u;
					} // similar files in a folder lie far apart
			}
			else {
					if (options.single) {
						return fail(error_code::InvalidArgument, "packing every file on its own only makes sense for a folder");
					}
					if (expected<void> done = detail::check_different(input, output); !done) { return pass(done); }
				expected<std::unique_ptr<detail::data_source>> source = detail::disk_source::open(input);
					if (!source) { return pass(source); }
				file		= std::move(*source);
				result.size = fs::file_size(input, error);
					if (error) { return fail_at(error_code::CannotRead, input); }
			}

		detail::disk_sink disk(output, options.package_size);
		buffer data; // the current block
		const auto get = [&](const std::uint64_t place, const std::size_t size) -> expected<data_view> {
			data.resize(size);
			expected<void> done = file ? file->read(place, data) : folder.read(place, data, settings.threads);
				if (!done) { return pass(done); }
			return data_view(data);
		};
			if (expected<void> done = detail::pack_to(disk, result.size, get, settings, layout, options.password); !done) {
				return pass(done);
			}
		result.packed_size = disk.written();
		result.packages	   = disk.parts();
		return result;
	}

	/// @brief Packs data in memory.
	/// @param data The data to pack.
	/// @param options Options of packing; `single` and `package_size` do not matter here.
	/// @return The packed data, or an error.
	/// @ingroup qoc_archive
	[[nodiscard]] inline expected<buffer> pack(const data_view data, const pack_options& options = {}) {
			if (expected<void> done = detail::check_settings(options.settings); !done) { return detail::pass(done); }
		detail::memory_sink sink;
		const auto get = [&](const std::uint64_t place, const std::size_t size) {
			return expected<data_view>(data.subspan(static_cast<std::size_t>(place), size));
		};
			if (expected<void> done = detail::pack_to(sink, data.size(), get, options.settings, {}, options.password); !done) {
				return detail::pass(done);
			}
		return std::move(sink.data);
	}

	/// @brief A packed file opened for reading. The contents stay packed, and on the disk, until they are needed.
	/// @details Many threads may use one archive at once.
	/// @ingroup qoc_archive
	class archive {
	public:
		/// @brief Opens a packed file on the disk, also one split into packages (any of them may be given).
		/// @param name The packed file.
		/// @param password The password, if it is encrypted.
		/// @param threads How many threads to use for opening, 0 = as many as the processor has.
		[[nodiscard]] static expected<archive> open(const std::filesystem::path& name, const std::string_view password = {},
		  const unsigned threads = 0) {
			expected<std::filesystem::path> place = _find_main(name);
				if (!place) { return detail::pass(place); }
			expected<std::unique_ptr<detail::data_source>> source = detail::disk_source::open(*place);
				if (!source) { return detail::pass(source); }
			return _open(std::move(*source), std::move(*place), password, threads);
		}

		/// @brief Opens a packed file in memory.
		/// @param packed The packed data. It is not copied, so it has to stay where it is.
		/// @param password The password, if it is encrypted.
		/// @param threads How many threads to use for opening, 0 = as many as the processor has.
		[[nodiscard]] static expected<archive> open(const data_view packed, const std::string_view password = {},
		  const unsigned threads = 0) {
			return _open(std::make_unique<detail::memory_source>(packed), {}, password, threads);
		}

		/// @brief Is a password needed to open this file on the disk?
		[[nodiscard]] static expected<bool> is_locked(const std::filesystem::path& name) {
			expected<std::filesystem::path> place = _find_main(name);
				if (!place) { return detail::pass(place); }
			expected<std::unique_ptr<detail::data_source>> source = detail::disk_source::open(*place);
				if (!source) { return detail::pass(source); }
			return _is_locked(**source);
		}

		/// @brief Is a password needed to open this data?
		[[nodiscard]] static bool is_locked(const data_view packed) noexcept { return detail::is_encrypted(packed); }

		/// @brief Is it a packed folder? Otherwise it holds one file.
		[[nodiscard]] bool is_folder() const noexcept { return _file.file().archive; }

		/// @brief Size of the data after unpacking, for a folder together with the list of files.
		[[nodiscard]] std::uint64_t size() const noexcept { return _file.file().size; }

		/// @brief Size of the packed file, without what encryption adds.
		[[nodiscard]] std::uint64_t packed_size() const noexcept { return _file.packed_size(); }

		/// @brief Files and folders. A packed file that is not a folder is one entry with an empty path.
		[[nodiscard]] const std::vector<archive_entry>& entries() const noexcept { return _entries; }

		/// @brief The entry with this path, nullptr if there is none.
		[[nodiscard]] const archive_entry* find(const std::string_view path) const {
			const auto found = _places.find(path);
			return found == _places.end() ? nullptr : &_entries[found->second];
		}

		/// @brief Unpacks a whole file.
		/// @param entry An entry of this archive.
		/// @param threads How many threads to use, 0 = as many as the processor has.
		[[nodiscard]] expected<buffer> read(const archive_entry& entry, const unsigned threads = 0) const {
			return _file.unpack(entry.start, entry.size, threads);
		}

		/// @brief Unpacks out.size() bytes of a file.
		/// @param entry An entry of this archive.
		/// @param offset The first byte of the file to unpack.
		/// @param out Where to put the bytes.
		/// @param threads How many threads to use, 0 = as many as the processor has.
		[[nodiscard]] expected<void> read(const archive_entry& entry, const std::uint64_t offset, const std::span<byte_t> out,
		  const unsigned threads = 0) const {
				if (offset > entry.size || out.size() > entry.size - offset) {
					return detail::fail(error_code::OutOfRange, entry.path);
				}
			expected<buffer> data = _file.unpack(entry.start + offset, out.size(), threads);
				if (!data) { return detail::pass(data); }
			std::ranges::copy(*data, out.begin());
			return {};
		}

		/// @brief Unpacks to the disk.
		/// @param target For a packed folder: the folder to unpack to, where nothing is overwritten. For one file: the name of the
		/// new file, an existing one is overwritten.
		/// @param wanted Only for a folder: paths of files or subfolders to unpack, empty = everything.
		/// @param threads How many threads to use, 0 = as many as the processor has.
		/// @return The number of unpacked files.
		[[nodiscard]] expected<std::size_t> extract(const std::filesystem::path& target,
		  const std::vector<std::string>& wanted = {}, const unsigned threads = 0) const {
				if (is_folder()) { return detail::extract(_file, _entries, target, wanted, threads); }
				if (!wanted.empty()) {
					return detail::fail(error_code::InvalidArgument,
					  "this archive holds one file and not a folder, so there are no paths to choose from");
				}
			std::error_code ignored;
				for (std::size_t part = 0; !_place.empty() && std::filesystem::exists(detail::part_name(_place, part), ignored);
				  ++part) {
						if (expected<void> done = detail::check_different(detail::part_name(_place, part), target); !done) {
							return detail::pass(done);
						}
				}
			detail::disk_sink sink(target); // creates the file only when the first window has been unpacked without errors
			const std::array all {
				detail::data_window { 0, size() }
			};
				for (const detail::data_window& window : detail::choose_windows(_file.file(), all)) {
					expected<buffer> data = _file.unpack(window.begin, window.end - window.begin, threads);
						if (!data) { return detail::pass(data); }
						if (expected<void> done = sink.write(*data); !done) { return detail::pass(done); }
				}
				if (expected<void> done = sink.finish(); !done) { return detail::pass(done); }
			return 1;
		}

	private:
		archive(std::filesystem::path place, std::unique_ptr<detail::data_source> packed,
		  std::unique_ptr<detail::data_source> unlocked, detail::disk_file file, std::vector<archive_entry> entries)
			: _place(std::move(place)), _packed(std::move(packed)), _unlocked(std::move(unlocked)), _file(std::move(file)),
			  _entries(std::move(entries)) {
				for (std::size_t i = 0; i < _entries.size(); ++i) { _places.emplace(_entries[i].path, i); }
		}

		static expected<bool> _is_locked(const detail::data_source& source) {
			expected<buffer> start = source.take(0, detail::header_size);
				if (!start) { // shorter than the header
					const error_code code = start.error().code;
					return code == error_code::CutOff || code == error_code::MissingPackage ?
							 expected<bool>(detail::fail(error_code::NotQoc)) :
							 detail::pass(start);
				}
			return std::equal(detail::magic.begin(), detail::magic.end(), start->begin()) &&
				   (*start)[detail::magic.size()] == detail::ContentEncrypted;
		}

		// Somebody may point at one of the later packages.
		static expected<std::filesystem::path> _find_main(const std::filesystem::path& name) {
			std::error_code error;
			std::filesystem::path first = detail::main_name(name);
				if (first == name) { return name; }
			const std::uint64_t size = std::filesystem::file_size(name, error);
				if (error) { return name; } // opening it will tell what is wrong
			std::array<byte_t, detail::magic.size()> start {};
				if (size >= start.size()) {
						if (expected<void> done = detail::read_from(name, size, 0, start); !done) { return detail::pass(done); }
				}
				if (std::equal(detail::magic.begin(), detail::magic.end(), start.begin())) { return name; }
				if (!std::filesystem::exists(first, error)) { return detail::fail_at(error_code::MissingPackage, first); }
			return first;
		}

		static expected<archive> _open(std::unique_ptr<detail::data_source> packed, std::filesystem::path place,
		  [[maybe_unused]] const std::string_view password, const unsigned threads) {
			std::unique_ptr<detail::data_source> unlocked;
			expected<bool> locked = _is_locked(*packed);
				if (!locked) { return detail::pass(locked); }
				if (*locked) {
#ifdef QOC_ENABLE_ENCRYPTION
						if (password.empty()) { return detail::fail(error_code::NeedsPassword); }
					expected<std::unique_ptr<detail::data_source>> opened =
					  detail::decrypted_source::open(*packed, secret(password), threads);
						if (!opened) { return detail::pass(opened); }
					unlocked = std::move(*opened);
#else
					return detail::fail(error_code::NoEncryption);
#endif
				}
			expected<detail::disk_file> file = detail::disk_file::open(unlocked ? *unlocked : *packed);
				if (!file) { return detail::pass(file); }
			std::vector<archive_entry> entries;
				if (file->file().archive) {
					expected<std::vector<archive_entry>> list = detail::read_list(*file, threads);
						if (!list) { return detail::pass(list); }
					entries = std::move(*list);
				}
				else { entries.push_back({ {}, file->file().size }); }
			return archive(std::move(place), std::move(packed), std::move(unlocked), std::move(*file), std::move(entries));
		}

		std::filesystem::path _place;					// on the disk, empty for data in memory
		std::unique_ptr<detail::data_source> _packed;	// the file as it is
		std::unique_ptr<detail::data_source> _unlocked; // after decryption, if it is encrypted
		detail::disk_file _file;
		std::vector<archive_entry> _entries;
		std::map<std::string_view, std::size_t> _places; // the number of the entry with this path
	};

} // namespace qoc

#endif // _QOC_ARCHIVE_HPP_
