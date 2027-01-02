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
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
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
		/// @brief The password, std::nullopt = do not encrypt. An empty one is an error. The text has to stay where it is until
		/// qoc::pack returns.
		std::optional<std::string_view> password {}; // NOLINT(readability-redundant-member-init)
		/// @brief Follows the work and may stop it. Then no result appears, and an earlier one stays as it was.
		progress_function progress {}; // NOLINT(readability-redundant-member-init)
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

	/// @brief Is a password needed to open a packed file?
	enum class lock_state : std::uint8_t {
		Open   = 0, ///< anybody can open it
		Locked = 1, ///< it is encrypted
		MinNum = Open,
		MaxNum = Locked,
	};

	/// @brief Name of the state, "UNKNOWN" for a value that is not defined.
	[[nodiscard]] constexpr std::string_view to_string(const lock_state state) noexcept {
			switch (state) {
			case lock_state::Open:	 return "Open";
			case lock_state::Locked: return "Locked";
			}
		return "UNKNOWN";
	}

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

		inline expected<void> check_options(const pack_options& options) {
				if (options.password && options.password->empty()) {
					return fail(error_code::InvalidArgument, "the password must not be empty");
				}
#ifndef QOC_ENABLE_ENCRYPTION
				if (options.password) { return fail(error_code::NoEncryption); }
#endif
			return check_settings(options.settings);
		}

		// Packs through `to`, encrypting if there is a password. `get` is described at encode_blocks. The options have to be
		// checked before.
		template<class Get>
		expected<void> pack_to(data_sink& to, const std::uint64_t size, const Get& get, const pack_options& options,
		  const encode_settings& settings, const data_layout& layout) {
			data_sink* sink = &to;
#ifdef QOC_ENABLE_ENCRYPTION
			encrypted_sink locked(to, settings.threads);
				if (options.password) {
						if (expected<void> done = locked.start(secret(*options.password)); !done) { return done; }
					sink = &locked;
				}
#endif
			const auto write = [&](const data_view part) { return sink->write(part); };
				if (expected<void> done = encode_blocks(size, get, settings, layout, write, options.progress); !done) {
					return done;
				}
			return sink->finish();
		}

	} // namespace detail

	/// @brief Packs a file or a whole folder. The data may be larger than memory.
	/// @param input The file or folder.
	/// @param output The packed file. An existing one is replaced, but only when the new one is ready: until then the data goes to
	/// `output`.unfinished, which disappears if packing fails.
	/// @param options Options of packing.
	/// @return Sizes and other numbers, or an error.
	/// @ingroup qoc_archive
	[[nodiscard]] inline expected<pack_result> pack(const std::filesystem::path& input, const std::filesystem::path& output,
	  const pack_options& options = {}) {
		namespace fs = std::filesystem;
		using detail::fail, detail::fail_at, detail::pass;
		encode_settings settings = options.settings;
			if (expected<void> done = detail::check_options(options); !done) { return pass(done); }
			if (options.package_size != 0 && options.package_size < min_package) {
				return fail(error_code::InvalidArgument, fmt::format("a package should have at least {} bytes", min_package));
			}

		pack_result result;
		detail::data_layout layout;
		detail::folder_data folder;
		std::unique_ptr<detail::data_source> file;
		std::vector<fs::path> sources; // files that the packages must not replace
		std::error_code error;
		layout.folder = fs::is_directory(input, error);
			if (layout.folder) {
				// The result may lie in the folder being packed, but must not pack itself.
				const std::vector<fs::path> earlier = detail::earlier_results(output);
				expected<detail::folder_data> found = detail::scan_folder(input, [&](const fs::path& name) {
					std::error_code ignored;
					// the names first, because the exact place takes the system long to find
					const bool replaced = std::ranges::any_of(earlier, [&](const fs::path& old) {
						return old.filename() == name.filename() && fs::equivalent(old, name, ignored);
					});
						if (!replaced && detail::main_name(name).filename() == output.filename()) { sources.push_back(name); }
					return replaced;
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
				file = std::move(*source);
				sources.push_back(input);
				result.size = fs::file_size(input, error);
					if (error) { return fail_at(error_code::CannotRead, input); }
			}

		detail::disk_sink disk(output, options.package_size, std::move(sources));
		buffer data; // the current block
		const auto get = [&](const std::uint64_t place, const std::size_t size) -> expected<data_view> {
			data.resize(size);
			expected<void> done = file ? file->read(place, data) : folder.read(place, data, settings.threads);
				if (!done) { return pass(done); }
			return data_view(data);
		};
			if (expected<void> done = detail::pack_to(disk, result.size, get, options, settings, layout); !done) {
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
			if (expected<void> done = detail::check_options(options); !done) { return detail::pass(done); }
		detail::memory_sink sink;
		const auto get = [&](const std::uint64_t place, const std::size_t size) {
			return expected<data_view>(data.subspan(static_cast<std::size_t>(place), size));
		};
			if (expected<void> done = detail::pack_to(sink, data.size(), get, options, options.settings, {}); !done) {
				return detail::pass(done);
			}
		return std::move(sink.data);
	}

	namespace detail {

		// Everything an archive knows. It does not change after opening, so many threads and readers may share it.
		struct opened_archive {
			std::filesystem::path place;		   // on the disk, empty for data in memory
			std::unique_ptr<data_source> packed;   // the file as it is
			std::unique_ptr<data_source> unlocked; // after decryption, if it is encrypted
			std::optional<disk_file> file;
			std::vector<archive_entry> entries;
			std::map<std::string_view, std::size_t> places; // the number of the entry with this path
		};

	} // namespace detail

	/// @brief Reads one file of an archive from its beginning to its end, piece by piece. See qoc::archive::reader.
	/// @details A piece costs only as much as copying it, while archive::read with an offset unpacks each time everything that this
	/// piece depends on. The reader keeps in memory the part of the data it is in: usually 16 MB, and up to the size of a block
	/// (encode_settings::block) in the other modes than Fast. It may be used after the archive is gone. One reader is for one
	/// thread at a time, but many readers of one archive may work at once.
	/// @ingroup qoc_archive
	class archive_reader {
	public:
		/// @brief Size of the whole file.
		[[nodiscard]] std::uint64_t size() const noexcept { return _size; }

		/// @brief The place of the next byte to read.
		[[nodiscard]] std::uint64_t position() const noexcept { return _position; }

		/// @brief Moves to another place. Going far away unpacks another part of the data.
		/// @param position The place, at most size().
		[[nodiscard]] expected<void> seek(const std::uint64_t position) {
				if (position > _size) { return detail::fail(error_code::OutOfRange); }
			_position = position;
			return {};
		}

		/// @brief Reads the next bytes.
		/// @param out Where to put them. It is filled whole, unless the file ends earlier.
		/// @return The number of bytes, 0 at the end of the file.
		[[nodiscard]] expected<std::size_t> read(const std::span<byte_t> out) {
			std::size_t count = 0;
				while (count < out.size() && _position < _size) {
					const std::uint64_t place = _start + _position;
						if (place < _begin || place - _begin >= _data.size()) {
								if (expected<void> done = _unpack(place); !done) { return detail::pass(done); }
						}
					const data_view left = data_view(_data).subspan(static_cast<std::size_t>(place - _begin));
					const data_view part = left.first(std::min(left.size(), out.size() - count));
					std::ranges::copy(part, out.subspan(count).begin());
					count += part.size();
					_position += part.size();
				}
			return count;
		}

	private:
		friend class archive;

		archive_reader(std::shared_ptr<const detail::opened_archive> state, const archive_entry& entry, const unsigned threads)
			: _state(std::move(state)), _start(entry.start), _size(entry.size), _threads(threads) {
			constexpr std::uint64_t most = 16u << 20u; // at once, unless chunks are linked over more
			const std::array all {
				detail::data_window { _start, _start + _size }
			};
			_windows = detail::choose_windows(_state->file->file(), all, most);
		}

		expected<void> _unpack(const std::uint64_t place) {
			const auto window	  = std::ranges::upper_bound(_windows, place, {}, &detail::data_window::end);
			_data				  = {}; // first give the memory back
			expected<buffer> data = _state->file->unpack(window->begin, window->end - window->begin, _threads);
				if (!data) { return detail::pass(data); }
			_data  = std::move(*data);
			_begin = window->begin;
			return {};
		}

		std::shared_ptr<const detail::opened_archive> _state;
		std::vector<detail::data_window> _windows; // parts of the file unpacked at once
		std::uint64_t _start, _size, _position = 0;
		unsigned _threads;
		buffer _data;			  // the unpacked part
		std::uint64_t _begin = 0; // and where it lies
	};

	/// @brief A packed file opened for reading. The contents stay packed, and on the disk, until they are needed.
	/// @details Many threads may use one archive at once.
	/// @ingroup qoc_archive
	class archive {
	public:
		archive(const archive&)			   = delete;
		archive& operator=(const archive&) = delete;
		/// @brief The archive moved from may only be destroyed or assigned to.
		archive(archive&&)				   = default;
		/// @brief The archive moved from may only be destroyed or assigned to.
		archive& operator=(archive&&)	   = default;
		~archive()						   = default;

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

		/// @brief Opens a packed file in memory and keeps the data: open(std::move(packed)).
		/// @param packed The packed data.
		/// @param password The password, if it is encrypted.
		/// @param threads How many threads to use for opening, 0 = as many as the processor has.
		[[nodiscard]] static expected<archive> open(buffer&& packed, const std::string_view password = {},
		  const unsigned threads = 0) {
			return _open(std::make_unique<detail::memory_source>(std::move(packed)), {}, password, threads);
		}

		/// @brief Other data that disappears before the archive could read it: give it a name first, or use a qoc::buffer.
		template<class Temporary>
		requires (!std::is_lvalue_reference_v<Temporary> && !std::ranges::borrowed_range<Temporary> &&
				   std::is_convertible_v<Temporary, data_view>)
		static expected<archive> open(Temporary&& packed, std::string_view password = {}, unsigned threads = 0) = delete;

		/// @brief Is a password needed to open this file on the disk?
		/// @return The state, or an error, for example error_code::NotQoc.
		[[nodiscard]] static expected<lock_state> get_lock_state(const std::filesystem::path& name) {
			expected<std::filesystem::path> place = _find_main(name);
				if (!place) { return detail::pass(place); }
			expected<std::unique_ptr<detail::data_source>> source = detail::disk_source::open(*place);
				if (!source) { return detail::pass(source); }
			return _get_lock_state(**source);
		}

		/// @brief Is a password needed to open this data?
		/// @return The state, or error_code::NotQoc.
		[[nodiscard]] static expected<lock_state> get_lock_state(const data_view packed) {
			return _get_lock_state(detail::memory_source(packed));
		}

		/// @brief Is it a packed folder? Otherwise it holds one file.
		[[nodiscard]] bool is_folder() const noexcept { return _file().file().archive; }

		/// @brief Size of the data after unpacking, for a folder together with the list of files.
		[[nodiscard]] std::uint64_t size() const noexcept { return _file().file().size; }

		/// @brief Size of the packed file, without what encryption adds.
		[[nodiscard]] std::uint64_t packed_size() const noexcept { return _file().packed_size(); }

		/// @brief Files and folders. A packed file that is not a folder is one entry with an empty path.
		[[nodiscard]] const std::vector<archive_entry>& entries() const noexcept { return _state->entries; }

		/// @brief The entry with this path, nullptr if there is none.
		[[nodiscard]] const archive_entry* find(const std::string_view path) const {
			const auto found = _state->places.find(path);
			return found == _state->places.end() ? nullptr : &_state->entries[found->second];
		}

		/// @brief Unpacks a whole file.
		/// @param entry An entry of this archive.
		/// @param threads How many threads to use, 0 = as many as the processor has.
		[[nodiscard]] expected<buffer> read(const archive_entry& entry, const unsigned threads = 0) const {
			return _file().unpack(entry.start, entry.size, threads);
		}

		/// @brief Unpacks out.size() bytes of a file. To read a file piece by piece use reader(), which is much faster.
		/// @param entry An entry of this archive.
		/// @param offset The first byte of the file to unpack.
		/// @param out Where to put the bytes.
		/// @param threads How many threads to use, 0 = as many as the processor has.
		[[nodiscard]] expected<void> read(const archive_entry& entry, const std::uint64_t offset, const std::span<byte_t> out,
		  const unsigned threads = 0) const {
				if (offset > entry.size || out.size() > entry.size - offset) {
					return detail::fail(error_code::OutOfRange, entry.path);
				}
			expected<buffer> data = _file().unpack(entry.start + offset, out.size(), threads);
				if (!data) { return detail::pass(data); }
			std::ranges::copy(*data, out.begin());
			return {};
		}

		/// @brief Opens a file for reading piece by piece, for example one larger than memory or music to play.
		/// @param entry An entry of this archive.
		/// @param threads How many threads to use, 0 = as many as the processor has.
		[[nodiscard]] expected<archive_reader> reader(const archive_entry& entry, const unsigned threads = 0) const {
				if (entry.start > size() || entry.size > size() - entry.start) {
					return detail::fail(error_code::OutOfRange, entry.path);
				}
			return archive_reader(_state, entry, threads);
		}

		/// @brief Unpacks to the disk.
		/// @param target For a packed folder: the folder to unpack to. For one file: the name of the new file.
		/// @param options What to unpack, and what to do with files that already exist.
		/// @return Numbers of files, or an error. Existing files are an error unless the options say otherwise.
		[[nodiscard]] expected<extract_result> extract(const std::filesystem::path& target,
		  const extract_options& options = {}) const {
				if (options.existing > existing_file::MaxNum) {
					return detail::fail(error_code::InvalidArgument, "there is no such choice for existing files");
				}
				if (is_folder()) { return detail::extract(_file(), entries(), target, options); }
				if (!options.paths.empty()) {
					return detail::fail(error_code::InvalidArgument,
					  "this archive holds one file and not a folder, so there are no paths to choose from");
				}
			const std::filesystem::path& place = _state->place;
			std::error_code ignored;
				for (std::size_t part = 0; !place.empty() && std::filesystem::exists(detail::part_name(place, part), ignored);
				  ++part) {
						if (expected<void> done = detail::check_different(detail::part_name(place, part), target); !done) {
							return detail::pass(done);
						}
				}
			// writing to a device like /dev/stdout replaces nothing
			const std::filesystem::file_status old = std::filesystem::status(target, ignored);
				if (std::filesystem::is_regular_file(old) || std::filesystem::is_directory(old)) {
						if (options.existing == existing_file::Skip) { return extract_result { 0, 1 }; }
						if (options.existing == existing_file::Fail) {
							return detail::fail_at(error_code::AlreadyExists, target);
						}
				}
			detail::progress_counter progress(options.progress, size());
			detail::disk_sink sink(target);
			const std::array all {
				detail::data_window { 0, size() }
			};
				for (const detail::data_window& window : detail::choose_windows(_file().file(), all)) {
					progress.add();
						if (progress.stopped()) { return detail::fail(error_code::Cancelled); }
					expected<buffer> data = _file().unpack(window.begin, window.end - window.begin, options.threads);
						if (!data) { return detail::pass(data); }
						if (expected<void> done = sink.write(*data); !done) { return detail::pass(done); }
					progress.add(data->size());
				}
			progress.add(); // so that the last call says that everything is done
				if (progress.stopped()) { return detail::fail(error_code::Cancelled); }
				if (expected<void> done = sink.finish(); !done) { return detail::pass(done); }
			return extract_result { 1, 0 };
		}

	private:
		explicit archive(std::shared_ptr<const detail::opened_archive> state) : _state(std::move(state)) {}

		[[nodiscard]] const detail::disk_file& _file() const noexcept { return *_state->file; }

		static expected<lock_state> _get_lock_state(const detail::data_source& source) {
			expected<buffer> start = source.take(0, detail::header_size);
				if (!start) { // shorter than the header
					const error_code code = start.error().code;
						if (code == error_code::CutOff || code == error_code::MissingPackage) {
							return detail::fail(error_code::NotQoc);
						}
					return detail::pass(start);
				}
				if (!std::equal(detail::magic.begin(), detail::magic.end(), start->begin())) {
					return detail::fail(error_code::NotQoc);
				}
			return (*start)[detail::magic.size()] == detail::ContentEncrypted ? lock_state::Locked : lock_state::Open;
		}

		// Somebody may point at one of the later packages.
		static expected<std::filesystem::path> _find_main(const std::filesystem::path& name) {
			std::error_code error;
			std::filesystem::path first = detail::main_name(name);
				if (first == name || !std::filesystem::exists(name, error)) { return name; } // opening it will tell what is wrong
			const expected<bool> whole = detail::has_magic(name);
				if (!whole) { return unexpected(whole.error()); }
				if (*whole) { return name; }
				if (!std::filesystem::exists(first, error)) { return detail::fail_at(error_code::MissingPackage, first); }
			return first;
		}

		static expected<archive> _open(std::unique_ptr<detail::data_source> packed, std::filesystem::path place,
		  [[maybe_unused]] const std::string_view password, const unsigned threads) {
			const auto state				= std::make_shared<detail::opened_archive>();
			state->place					= std::move(place);
			state->packed					= std::move(packed);
			const expected<lock_state> lock = _get_lock_state(*state->packed);
				if (!lock) { return unexpected(lock.error()); }
				if (*lock == lock_state::Locked) {
#ifdef QOC_ENABLE_ENCRYPTION
						if (password.empty()) { return detail::fail(error_code::NeedsPassword); }
					expected<std::unique_ptr<detail::data_source>> opened =
					  detail::decrypted_source::open(*state->packed, secret(password), threads);
						if (!opened) { return detail::pass(opened); }
					state->unlocked = std::move(*opened);
#else
					return detail::fail(error_code::NoEncryption);
#endif
				}
			expected<detail::disk_file> file = detail::disk_file::open(state->unlocked ? *state->unlocked : *state->packed);
				if (!file) { return detail::pass(file); }
			state->file = std::move(*file);
				if (state->file->file().archive) {
					expected<std::vector<archive_entry>> list = detail::read_list(*state->file, threads);
						if (!list) { return detail::pass(list); }
					state->entries = std::move(*list);
				}
				else { state->entries.push_back({ {}, state->file->file().size }); }
				for (std::size_t i = 0; i < state->entries.size(); ++i) { state->places.emplace(state->entries[i].path, i); }
			return archive(state);
		}

		std::shared_ptr<const detail::opened_archive> _state;
	};

	/// @brief Unpacks a file or folder packed by qoc::pack: archive::open and archive::extract together.
	/// @param input The packed file.
	/// @param output For a packed folder: the folder to unpack to. For one file: the name of the new file.
	/// @param options What to unpack, and what to do with files that already exist.
	/// @param password The password, if it is encrypted.
	/// @return Numbers of files, or an error.
	/// @ingroup qoc_archive
	[[nodiscard]] inline expected<extract_result> unpack(const std::filesystem::path& input, const std::filesystem::path& output,
	  const extract_options& options = {}, const std::string_view password = {}) {
		const expected<archive> opened = archive::open(input, password, options.threads);
			if (!opened) { return unexpected(opened.error()); }
		return opened->extract(output, options);
	}

	/// @brief Unpacks data in memory, also encrypted. A packed folder is an error: open it with qoc::archive.
	/// @param packed The packed data.
	/// @param password The password, if it is encrypted.
	/// @param threads How many threads to use, 0 = as many as the processor has.
	/// @return The data, or an error.
	/// @ingroup qoc_archive
	[[nodiscard]] inline expected<buffer> unpack(const data_view packed, const std::string_view password = {},
	  const unsigned threads = 0) {
		const expected<archive> opened = archive::open(packed, password, threads);
			if (!opened) { return unexpected(opened.error()); }
			if (opened->is_folder()) {
				return detail::fail(error_code::InvalidArgument, "this is a packed folder, open it as an archive");
			}
		return opened->read(opened->entries().front(), threads);
	}

} // namespace qoc

#endif // _QOC_ARCHIVE_HPP_
