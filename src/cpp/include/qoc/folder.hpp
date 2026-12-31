/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 */

// QOC: folders.
//
// We turn a folder into one sequence of bytes and pack it with plain qoc::encode:
//
//   list:      size of the whole list (8 bytes), number of entries (4 bytes), entries
//   entry:     size of the file (8), time of change (8, seconds since 1970, UTC),
//              1 if it is a program to run, otherwise 0 (1),
//              length of the path (2), path in UTF-8 with slashes "/"
//   contents:  all files one after another, in the same order as in the list
//
// A path that ends with "/" is a folder. This way empty folders come back too.
// To extract one file, only the chunks that hold it and the ones they are linked to are unpacked.

#pragma once
#ifndef _QOC_FOLDER_HPP_
#define _QOC_FOLDER_HPP_

#include <qoc/bytes.hpp>
#include <qoc/decode.hpp>
#include <qoc/disk.hpp>
#include <qoc/error.hpp>
#include <qoc/file_system.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace qoc {

	/// @brief A file or folder in a packed folder.
	/// @ingroup qoc_archive
	struct archive_entry {
		/// @brief Path in UTF-8 with slashes "/". The path of a folder ends with one.
		std::string path {}; // NOLINT(readability-redundant-member-init)
		/// @brief Size in bytes, after unpacking.
		std::uint64_t size	= 0;
		/// @brief Time of the last change, seconds since 1970-01-01 UTC.
		std::int64_t time	= 0;
		/// @brief May it be run? For example a program or a script. Files packed on Windows are never marked.
		bool program		= false;
		/// @brief Where its content starts in the unpacked data of the whole folder.
		std::uint64_t start = 0;

		/// @brief Is it a folder?
		[[nodiscard]] bool is_folder() const noexcept { return path.ends_with('/'); }
	};

	namespace detail {

		// The content of each file starts at an offset divisible by 48; gaps are filled with zeros. This way units
		// of 2, 3, 4 or 8 bytes lie the same way in every file and pack better.
		inline constexpr std::uint64_t file_align	= 48;
		inline constexpr std::uint64_t entry_size	= 19; // bytes of an entry in the list, without its path
		inline constexpr std::uint64_t longest_path = 65000;

		constexpr std::uint64_t aligned(const std::uint64_t position) {
			return (position + file_align - 1) / file_align * file_align;
		}

		// A folder as data to pack. Only the list is in memory, the contents of files are read when needed.
		struct folder_data {
			buffer list;
			std::vector<archive_entry> entries;
			std::vector<fs::path> names; // where each entry lies on the disk
			std::uint64_t size = 0;
			size_t skipped	   = 0; // links and special files, which we do not pack

			// Fills `out` with the data from `place` on.
			expected<void> read(const std::uint64_t place, const std::span<byte_t> out, const unsigned threads = 0) const {
				const std::uint64_t end = place + out.size();
				std::ranges::fill(out, byte_t { 0 }); // gaps between files
					if (place < list.size()) {
						std::ranges::copy(data_view(list).subspan(static_cast<size_t>(place),
											std::min<size_t>(list.size() - static_cast<size_t>(place), out.size())),
						  out.begin());
					}
				const auto first = std::ranges::partition_point(entries,
				  [&](const archive_entry& entry) { return entry.start + entry.size <= place; });
				const auto last =
				  std::ranges::partition_point(entries, [&](const archive_entry& entry) { return entry.start < end; });
					if (first >= last) { return {}; }
				return try_in_parallel(static_cast<size_t>(last - first), threads, [&](const size_t i) -> expected<void> {
					const archive_entry& entry = first[static_cast<std::ptrdiff_t>(i)];
						if (entry.size == 0) { return {}; }
					const fs::path& name	 = names[static_cast<size_t>(&entry - entries.data())];
					const std::uint64_t from = std::max(place, entry.start), to = std::min(end, entry.start + entry.size);
					return read_from(name, entry.size, from - entry.start,
					  out.subspan(static_cast<size_t>(from - place), static_cast<size_t>(to - from)));
				});
			}

			// For data_layout::files: where the list and each file start.
			std::vector<std::uint64_t> starts() const {
				std::vector<std::uint64_t> result { 0 };
					for (const archive_entry& entry : entries) {
							if (entry.size > 0) { result.push_back(entry.start); }
					}
				return result;
			}
		};

		// Finds all files of a folder. `leave_out` tells which ones not to take.
		template<class LeaveOut>
		expected<folder_data> scan_folder(const fs::path& folder, const LeaveOut& leave_out) {
			std::error_code error;
			fs::path root = fs::absolute(folder, error).lexically_normal();
				if (error) { return fail_at(error_code::CannotRead, folder); }
				if (!root.has_filename()) { root = root.parent_path(); } // "photos/" and "photos" are the same
			const std::string top = root.has_filename() ? to_text(root.filename()) + "/" : "";

			folder_data data;
			std::vector<archive_entry>& entries = data.entries;
			fs::recursive_directory_iterator items(root, error);
				if (error) { return fail_at(error_code::CannotOpen, root); }
				if (!top.empty()) {
					const fs::file_time_type time = fs::last_write_time(root, error);
						if (error) { return fail_at(error_code::CannotRead, root); }
					entries.push_back({ top, 0, to_seconds(time) });
				}
				for (; items != fs::recursive_directory_iterator(); items.increment(error)) {
						if (error) { return fail_at(error_code::CannotRead, root); }
					const fs::directory_entry& item = *items;
					std::string path				= top + to_text(item.path().lexically_relative(root));
						if (path.size() > longest_path) { return fail(error_code::PathTooLong, std::move(path)); }
						if (item.is_symlink(error)) {
							++data.skipped;
							continue;
						}
					const bool is_folder = item.is_directory(error);
						if (!is_folder && !item.is_regular_file(error)) {
							++data.skipped;
							continue;
						}
						if (!is_folder && leave_out(item.path())) { continue; }
					const std::uint64_t size = is_folder ? 0 : item.file_size(error);
						if (error) { return fail_at(error_code::CannotRead, item.path()); }
					const fs::file_time_type time = item.last_write_time(error);
						if (error) { return fail_at(error_code::CannotRead, item.path()); }
						if (is_folder) { path += '/'; }
					entries.push_back({ std::move(path), size, to_seconds(time), !is_folder && is_program(item.path()) });
				}
				if (error) { return fail_at(error_code::CannotRead, root); }
			// First the folders, then files by extension: similar files lie side by side and pack better.
			std::ranges::sort(entries, {}, [](const archive_entry& entry) {
				return std::tuple(!entry.is_folder(), to_path(entry.path).extension(), entry.path);
			});

			data.size = 12;
				for (const archive_entry& entry : entries) { data.size += entry_size + entry.path.size(); }
			put(data.list, data.size, 8);
			put(data.list, entries.size(), 4);
				for (archive_entry& entry : entries) {
					put(data.list, entry.size, 8);
					put(data.list, static_cast<std::uint64_t>(entry.time), 8);
					put(data.list, entry.program ? 1 : 0, 1);
					put(data.list, entry.path.size(), 2);
					data.list.insert(data.list.end(), entry.path.begin(), entry.path.end());
						if (!entry.is_folder()) { data.size = aligned(data.size); }
					entry.start = data.size;
					data.size += entry.size;
					data.names.push_back(root / to_path(std::string_view(entry.path).substr(top.size())));
				}
			return data;
		}

		// Understands the list of files. `size` is the size of the whole data, of which `list` is the beginning.
		inline expected<std::vector<archive_entry>> parse_list(const data_view list, const std::uint64_t size) {
			byte_reader reader(list);
			std::uint64_t start = reader.number(8);
			const auto count	= static_cast<size_t>(reader.number(4));
			std::vector<archive_entry> entries;
				for (size_t i = 0; i < count; ++i) {
					archive_entry entry;
					entry.size			 = reader.number(8);
					entry.time			 = static_cast<std::int64_t>(reader.number(8));
					const size_t program = reader.byte();
					entry.program		 = program == 1;
					const data_view path = reader.take(static_cast<size_t>(reader.number(2)));
					entry.path.assign(path.begin(), path.end());
						if (!entry.is_folder()) { start = aligned(start); }
					entry.start		= start;
					const bool fits = start <= size && entry.size <= size - start;
						if (reader.failed || program > 1 || entry.path.empty() || !fits ||
							(entry.is_folder() && entry.size > 0)) {
							return fail(error_code::Damaged, "list of files");
						}
					start += entry.size;
					entries.push_back(std::move(entry));
				}
				if (!reader.finished() || start != size) { return fail(error_code::Damaged, "list of files"); }
			return entries;
		}

		// Reads only the list of files, that is unpacks just the beginning of the archive.
		inline expected<std::vector<archive_entry>> read_list(const disk_file& archive, const unsigned threads = 0) {
			const packed_file& file = archive.file();
				if (file.size < 12) { return fail(error_code::Damaged, "list of files"); }
			expected<buffer> data =
			  archive.unpack(0, std::max<std::uint64_t>(12, std::min<std::uint64_t>(file.size, file.chunks[0].size)), threads);
				if (!data) { return pass(data); }
			const std::uint64_t list_size = byte_reader(*data).number(8);
				if (list_size < 12 || list_size > file.size) { return fail(error_code::Damaged, "list of files"); }
				if (list_size > data->size()) { data = archive.unpack(0, list_size, threads); }
				if (!data) { return pass(data); }
			return parse_list(data_view(*data).first(static_cast<size_t>(list_size)), file.size);
		}

		// Is it correct UTF-8? Windows cannot make a path of anything else.
		inline bool is_utf8(const std::string_view text) {
				for (size_t i = 0; i < text.size();) {
					const auto first	= static_cast<byte_t>(text[i]);
					const size_t length = first < 0x80					? 1 :
										  first >= 0xC2 && first < 0xE0 ? 2 :
										  (first & 0xF0u) == 0xE0		? 3 :
										  first >= 0xF0 && first < 0xF5 ? 4 :
																		  0;
						if (length == 0 || length > text.size() - i) { return false; }
					std::uint32_t code = length == 1 ? first : first & (0x7Fu >> length);
						for (size_t k = 1; k < length; ++k) {
							const auto next = static_cast<byte_t>(text[i + k]);
								if ((next & 0xC0u) != 0x80) { return false; }
							code = code << 6u | (next & 0x3Fu);
						}
						if ((length == 3 && (code < 0x800 || (code >= 0xD800 && code < 0xE000))) ||
							(length == 4 && (code < 0x10000 || code > 0x10FFFF))) {
							return false;
						}
					i += length;
				}
			return true;
		}

		// An archive from a stranger must not write outside the chosen folder, for example to "../../password.txt".
		inline bool is_safe(const std::string_view text) {
				if (text.empty() || text.find('\0') != std::string_view::npos) { return false; }
#ifdef _WIN32
				if (text.find(':') != std::string_view::npos || !is_utf8(text)) { return false; }
#endif
			const fs::path path = to_path(text);
			return !path.has_root_path() && std::ranges::none_of(path, [](const fs::path& part) { return part == ".."; });
		}

		// Parts of the data to unpack one after another, so that only one of them is in memory.
		struct data_window {
			std::uint64_t begin, end;
		};

		// Divides the `needed` parts of the data (in order) into windows. A chain of chunks is never divided, because its
		// end cannot be unpacked without its beginning. Chains with nothing needed are skipped. A window has at most `most`
		// bytes or one longer chain.
		inline std::vector<data_window> choose_windows(const packed_file& file, std::span<const data_window> needed,
		  std::uint64_t most = 128u << 20u) {
			std::vector<data_window> windows;
			std::uint64_t start	  = 0;					  // where the first chain of the last window starts
			std::uint64_t reached = ~std::uint64_t { 0 }; // and where its last chain ends
				for (size_t i = 0, next; i < file.chunks.size() && !needed.empty(); i = next) {
						for (next = i + 1; next < file.chunks.size() && file.chunks[next].chain == i;) { ++next; }
					const std::uint64_t begin = file.chunks[i].start,
										end	  = file.chunks[next - 1].start + file.chunks[next - 1].size;
						while (!needed.empty() && needed.front().end <= begin) { needed = needed.subspan(1); }
						if (needed.empty() || needed.front().begin >= end) { continue; }
					const std::uint64_t from = std::max(begin, needed.front().begin);
					std::uint64_t to		 = from;
						for (const data_window& part : needed) {
								if (part.begin >= end) { break; }
							to = std::min(end, part.end);
						}
						if (reached == begin && end - start <= most) { windows.back().end = to; }
						else { windows.push_back({ from, to }), start = begin; }
					reached = end;
				}
			return windows;
		}

		// Leaves only the entries chosen by `wanted`, paths of files or folders.
		inline expected<void> choose_entries(std::vector<archive_entry>& entries, const std::vector<std::string>& wanted) {
			std::vector<bool> chosen(entries.size());
				for (std::string name : wanted) {
#ifdef _WIN32
					std::ranges::replace(name, '\\', '/');
#endif
						while (name.ends_with('/')) { name.pop_back(); }
					bool found = false;
						for (size_t i = 0; i < entries.size(); ++i) {
							const std::string_view path = entries[i].path;
								if (path.starts_with(name) && (path.size() == name.size() || path[name.size()] == '/')) {
									chosen[i] = found = true;
								}
						}
						if (!found) { return fail(error_code::NotFound, std::move(name)); }
				}
			std::vector<archive_entry> left;
				for (size_t i = 0; i < entries.size(); ++i) {
						if (chosen[i]) { left.push_back(std::move(entries[i])); }
				}
			entries = std::move(left);
			return {};
		}

		// Checks that nothing would be written outside the folder or over an existing file.
		inline expected<void> check_places(const std::vector<archive_entry>& entries, const fs::path& target) {
			std::unordered_map<std::string_view, bool> known; // does this folder exist? In a new one there is nothing to check
			std::error_code ignored;
				for (const archive_entry& entry : entries) {
						if (!is_safe(entry.path)) { return fail(error_code::UnsafePath, entry.path); }
						if (entry.is_folder()) { continue; }
					const std::string_view folder = std::string_view(entry.path).substr(0, entry.path.rfind('/') + 1);
					const auto [found, is_new]	  = known.try_emplace(folder, false);
						if (is_new) { found->second = fs::exists(target / to_path(folder), ignored); }
						if (!found->second) { continue; }
					const fs::path path = target / to_path(entry.path);
						if (fs::exists(fs::symlink_status(path, ignored))) { return fail_at(error_code::AlreadyExists, path); }
				}
			return {};
		}

		// Creates all folders and empty files.
		inline expected<void> create_empty(const std::vector<archive_entry>& entries, const fs::path& target) {
			std::set<fs::path> folders;
				for (const archive_entry& entry : entries) {
					const fs::path path = target / to_path(entry.path);
					folders.insert(entry.is_folder() ? path : path.parent_path());
				}
				for (const fs::path& folder : folders) {
					std::error_code error;
					fs::create_directories(folder, error);
						if (error) { return fail_at(error_code::CannotWrite, folder); }
				}
				for (const archive_entry& entry : entries) {
						if (entry.is_folder() || entry.size > 0) { continue; }
						if (expected<void> done = create_file(target / to_path(entry.path), {}, entry.time, entry.program);
						  !done) {
							return done;
						}
				}
			return {};
		}

		// Writes the part of a file that lies in the window. `data` is the content of the window.
		inline expected<void> write_part(const archive_entry& entry, const fs::path& path, const data_window& window,
		  const data_view data) {
			const std::uint64_t from = std::max(window.begin, entry.start), to = std::min(window.end, entry.start + entry.size);
			const data_view part = data.subspan(static_cast<size_t>(from - window.begin), static_cast<size_t>(to - from));
				if (part.size() == entry.size) { return create_file(path, part, entry.time, entry.program); }
			expected<void> done = write_file(path, part, from > entry.start); // a part of a large file
				if (done && to == entry.start + entry.size) {
						if (entry.program) { make_program(path); }
					write_time(path, entry.time);
				}
			return done;
		}

		// Extracts files to the folder `target` and returns their number. `wanted` holds paths of files or
		// subfolders; empty means everything. Existing files are not overwritten.
		inline expected<size_t> extract(const disk_file& archive, std::vector<archive_entry> entries, const fs::path& target,
		  const std::vector<std::string>& wanted, const unsigned threads = 0) {
				if (!wanted.empty()) {
						if (expected<void> done = choose_entries(entries, wanted); !done) { return pass(done); }
				}
				// First we check everything, and only then write anything.
				if (expected<void> done = check_places(entries, target); !done) { return pass(done); }

			const auto files =
			  static_cast<size_t>(std::ranges::count_if(entries, [](const archive_entry& entry) { return !entry.is_folder(); }));
			std::vector<archive_entry> full;
			std::ranges::copy_if(entries, std::back_inserter(full), [](const archive_entry& entry) { return entry.size > 0; });
			std::vector<data_window> needed;
			needed.reserve(full.size());
				for (const archive_entry& entry : full) { needed.push_back({ entry.start, entry.start + entry.size }); }

			// First all folders and empty files, but only if the first window has been unpacked. Then the rest window by window.
			bool created = false;
				for (const data_window& window : choose_windows(archive.file(), needed)) {
					const auto first = std::ranges::partition_point(full,
					  [&](const archive_entry& entry) { return entry.start + entry.size <= window.begin; });
					const auto last =
					  std::ranges::partition_point(full, [&](const archive_entry& entry) { return entry.start < window.end; });
					bool ok = false;
					const at_exit clean_up([&] { // a file without its end is worse than none
						std::error_code ignored;
							if (!ok && first != last && first->start < window.begin) {
								fs::remove(target / to_path(first->path), ignored);
							}
					});
					expected<buffer> data = archive.unpack(window.begin, window.end - window.begin, threads);
						if (!data) { return pass(data); }
						if (!std::exchange(created, true)) {
								if (expected<void> done = create_empty(entries, target); !done) { return pass(done); }
						}
					// On many threads, because creating each new file takes the system a while.
					expected<void> done = try_in_parallel(static_cast<size_t>(last - first), threads, [&](const size_t i) {
						const archive_entry& entry = first[static_cast<std::ptrdiff_t>(i)];
						return write_part(entry, target / to_path(entry.path), window, *data);
					});
						if (!done) { return pass(done); }
					ok = true;
				}
				if (!created) {
						if (expected<void> done = create_empty(entries, target); !done) { return pass(done); }
				}
			return files;
		}

	} // namespace detail
} // namespace qoc

#endif // _QOC_FOLDER_HPP_
