/*
 * qoc - Quite OK Compression
 *
 * Licensed under the BSD 3-Clause License with Attribution Requirement.
 * See the LICENSE file for details: https://github.com/MAIPA01/qoc/blob/main/LICENSE
 *
 * Copyright (c) 2026, Patryk Antosik (MAIPA01)
 */

// QOC: packed files that stay on the disk, so that they can be larger than memory.
//
// data_source gives any part of a packed file, and data_sink takes it piece by piece from start to end. Both work with
// packages, that is with a file cut into pieces: archive.qoc, archive.001.qoc, archive.002.qoc, ...
// Joined in order they give the whole file. In crypt.hpp there are encrypted versions of both.

#pragma once
#ifndef _QOC_DISK_HPP_
#define _QOC_DISK_HPP_

#include <qoc/bytes.hpp>
#include <qoc/decode.hpp>
#include <qoc/error.hpp>
#include <qoc/file_system.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <ios>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace qoc::detail {

	// Many threads may read one source at once.
	class data_source {
	public:
		data_source()																  = default;
		data_source(const data_source&)												  = delete;
		data_source& operator=(const data_source&)									  = delete;
		data_source(data_source&&)													  = delete;
		data_source& operator=(data_source&&)										  = delete;
		virtual ~data_source()														  = default;

		// Fills `out` with the bytes from `place` on. It is an error if the file is shorter.
		virtual expected<void> read(std::uint64_t place, std::span<byte_t> out) const = 0;
		// Does the file end exactly here? It is an error if the file is shorter.
		virtual expected<bool> ends_at(std::uint64_t place) const					  = 0;

		expected<buffer> take(const std::uint64_t place, const size_t size) const {
			buffer data(size);
				if (expected<void> done = read(place, data); !done) { return pass(done); }
			return data;
		}
	};

	class data_sink {
	public:
		data_sink()														   = default;
		data_sink(const data_sink&)										   = delete;
		data_sink& operator=(const data_sink&)							   = delete;
		data_sink(data_sink&&)											   = delete;
		data_sink& operator=(data_sink&&)								   = delete;
		virtual ~data_sink()											   = default;

		virtual expected<void> write(data_view data)					   = 0;
		// Changes bytes written before; they have to lie in the first package. Call after the last write.
		virtual expected<void> change(std::uint64_t place, data_view data) = 0;
		// Call in the end. Without it the result does not appear.
		virtual expected<void> finish()									   = 0;
		virtual std::uint64_t written() const							   = 0;
	};

	// Packed data in memory.
	class memory_source final : public data_source {
	public:
		// It is not copied, so it has to stay where it is.
		explicit memory_source(const data_view data) : _data(data) {}

		explicit memory_source(buffer&& data) : _own(std::move(data)), _data(_own) {}

		expected<void> read(const std::uint64_t place, const std::span<byte_t> out) const override {
				if (place > _data.size() || out.size() > _data.size() - place) { return fail(error_code::CutOff); }
			std::ranges::copy(_data.subspan(static_cast<size_t>(place), out.size()), out.begin());
			return {};
		}

		expected<bool> ends_at(const std::uint64_t place) const override {
				if (place > _data.size()) { return fail(error_code::CutOff); }
			return place == _data.size();
		}

	private:
		buffer _own; // empty if the data belongs to somebody else
		data_view _data;
	};

	class memory_sink final : public data_sink {
	public:
		buffer data;

		expected<void> write(const data_view part) override {
			append(data, part);
			return {};
		}

		expected<void> finish() override { return {}; }

		expected<void> change(const std::uint64_t place, const data_view part) override {
			std::ranges::copy(part, data.begin() + static_cast<std::ptrdiff_t>(place));
			return {};
		}

		std::uint64_t written() const override { return data.size(); }
	};

	inline fs::path part_name(const fs::path& name, const size_t number) {
			if (number == 0) { return name; }
		return name.parent_path() / to_path(fmt::format("{}.{:03}{}", to_text(name.stem()), number, to_text(name.extension())));
	}

	// For archive.012.qoc returns archive.qoc, for other names the same name.
	inline fs::path main_name(const fs::path& name) {
		const fs::path stem		 = name.stem();
		const std::string number = to_text(stem.extension()); // for example ".012"
			if (number.size() < 4 ||
				!std::all_of(number.begin() + 1, number.end(), [](const char c) { return c >= '0' && c <= '9'; })) {
				return name;
			}
		return name.parent_path() / to_path(to_text(stem.stem()) + to_text(name.extension()));
	}

	// Where a file is written until it is complete, for example a.qoc.unfinished.
	inline fs::path unfinished_name(const fs::path& name) {
		constexpr size_t longest = 240; // systems allow about 255
		fs::path result			 = name;
			if (std::string text = to_text(name.filename()); text.size() > longest) {
				result.replace_filename(fmt::format("{:016x}", std::hash<std::string> {}(text)));
			}
		result += ".unfinished";
		return result;
	}

	// Does the file start like a QOC file? All packages except the first one do not.
	inline expected<bool> has_magic(const fs::path& name) {
		std::error_code error;
		const std::uint64_t size = fs::file_size(name, error);
			if (error) { return fail_at(error_code::CannotRead, name); }
			if (size < magic.size()) { return false; }
		std::array<byte_t, magic.size()> start {};
			if (expected<void> done = read_from(name, size, 0, start); !done) { return pass(done); }
		return std::equal(magic.begin(), magic.end(), start.begin());
	}

	// The files that packing to `output` replaces, and what an interrupted one left behind: the main file and its packages.
	inline std::vector<fs::path> earlier_results(const fs::path& output) {
		std::vector<fs::path> found;
			for (size_t part = 0;; ++part) {
				const size_t before = found.size();
				const fs::path name = part_name(output, part);
				std::error_code error;
					if (fs::is_regular_file(name, error)) {
						// a file like a.001.qoc that is a whole archive has nothing to do with a.qoc
						const expected<bool> separate = part == 0 ? expected<bool>(false) : has_magic(name);
							if (separate && !*separate) { found.push_back(fs::canonical(name, error)); }
					}
					if (const fs::path rest = unfinished_name(name); fs::is_regular_file(rest, error)) {
						found.push_back(fs::canonical(rest, error));
					}
					if (part > 0 && found.size() == before) { return found; }
			}
	}

	class disk_source final : public data_source {
	public:
		static expected<std::unique_ptr<data_source>> open(const fs::path& name) {
			auto source = std::unique_ptr<disk_source>(new disk_source(name));
				if (expected<void> done = source->_open(0); !done) { return pass(done); }
				if (expected<void> done = source->_add_package(name); !done) { return pass(done); }
			return source;
		}

		expected<void> read(std::uint64_t place, std::span<byte_t> out) const override {
				if (out.empty()) { return {}; }
			const std::scoped_lock guard(_lock);
				if (expected<void> done = _find_packages(place + out.size()); !done) { return done; }
				for (size_t part = 0; !out.empty(); ++part) {
						if (place >= _ends[part]) { continue; }
						if (expected<void> done = _open(part); !done) { return done; }
					const std::uint64_t start = part == 0 ? 0 : _ends[part - 1];
					const auto now = out.first(static_cast<size_t>(std::min<std::uint64_t>(out.size(), _ends[part] - place)));
					_file.seekg(static_cast<std::streamoff>(place - start));
					_file.read(reinterpret_cast<char*>(now.data()), static_cast<std::streamsize>(now.size()));
						if (!_file) {
							_file.close(); // the next read opens it again
							return fail_at(error_code::CannotRead, part_name(_name, part));
						}
					place += now.size();
					out = out.subspan(now.size());
				}
			return {};
		}

		expected<bool> ends_at(const std::uint64_t place) const override {
			const std::scoped_lock guard(_lock);
				if (expected<void> done = _find_packages(place); !done) { return pass(done); }
			return place == _ends.back();
		}

	private:
		explicit disk_source(fs::path name) : _name(std::move(name)) {}

		expected<void> _add_package(const fs::path& name) const {
			std::error_code error;
			const std::uint64_t size = fs::file_size(name, error);
				if (error) { return fail_at(error_code::CannotOpen, name); }
			_ends.push_back((_ends.empty() ? 0 : _ends.back()) + size);
			return {};
		}

		// We do not know the number of packages in advance, so we look for the next ones only when they are needed.
		expected<void> _find_packages(const std::uint64_t place) const {
				while (_ends.back() < place) {
					const fs::path next = part_name(_name, _ends.size());
					std::error_code ignored;
						if (!fs::exists(next, ignored)) { return fail_at(error_code::MissingPackage, next); }
						if (expected<void> done = _add_package(next); !done) { return done; }
				}
			return {};
		}

		expected<void> _open(const size_t part) const {
				if (_file.is_open() && _opened == part) { return {}; }
			const fs::path name = part_name(_name, part);
			_file				= std::ifstream(name, std::ios::binary);
			std::error_code ignored;
				if (!_file || fs::is_directory(name, ignored)) { return fail_at(error_code::CannotOpen, name); }
			_opened = part;
			return {};
		}

		fs::path _name;
		mutable std::mutex _lock;				  // of everything below
		mutable std::vector<std::uint64_t> _ends; // where the known packages end
		mutable std::ifstream _file;
		mutable size_t _opened = 0;
	};

	// Writes files under temporary names. finish() gives them the right ones, and only then the earlier files disappear.
	class disk_sink final : public data_sink {
	public:
		// `package_size`: the size of a package, 0 = one file. The first write creates the file.
		// `sources`: files that no package may replace, because the data comes from them.
		explicit disk_sink(fs::path name, const std::uint64_t package_size = 0, std::vector<fs::path> sources = {})
			: _name(std::move(name)), _package_size(package_size == 0 ? ~std::uint64_t { 0 } : package_size),
			  _sources(std::move(sources)) {}

		disk_sink(const disk_sink&)			   = delete;
		disk_sink& operator=(const disk_sink&) = delete;
		disk_sink(disk_sink&&)				   = delete;
		disk_sink& operator=(disk_sink&&)	   = delete;

		~disk_sink() override { // without finish() something went wrong, and half a file is worse than none
				if (_finished || _direct) { return; }
			_QOC_TRY {
				_file.close();
				std::error_code ignored;
					for (size_t part = 0; part < _parts; ++part) { fs::remove(_place(part), ignored); }
			}
			_QOC_CATCH_ALL {} // no memory for a name: the file stays
		}

		expected<void> write(data_view data) override {
				while (!data.empty()) {
						if (_room == 0) {
								if (expected<void> done = _open(); !done) { return done; }
						}
					const data_view now = data.first(static_cast<size_t>(std::min<std::uint64_t>(data.size(), _room)));
					_file.write(reinterpret_cast<const char*>(now.data()), static_cast<std::streamsize>(now.size()));
						if (!_file) { return fail_at(error_code::CannotWrite, part_name(_name, _parts - 1)); }
					_room -= now.size();
					_written += now.size();
					data = data.subspan(now.size());
				}
			return {};
		}

		expected<void> change(const std::uint64_t place, const data_view data) override {
				if (_parts > 0) {
						if (expected<void> done = _close(); !done) { return done; }
				}
			std::fstream file(_place(0), std::ios::binary | std::ios::in | std::ios::out);
			file.seekp(static_cast<std::streamoff>(place));
			file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
			file.close();
				if (!file) { return fail_at(error_code::CannotWrite, _name); }
			return {};
		}

		expected<void> finish() override {
				if (_parts == 0) {
						if (expected<void> done = _open(); !done) { return done; }
				}
				if (expected<void> done = _close(); !done) { return done; }
				// The main file last: as long as it is the earlier one, so are most of its packages.
				for (size_t part = _direct ? 0 : _parts; part-- > 0;) {
						if (expected<void> done = _rename(part); !done) { return done; }
				}
			_finished = true;
			return {};
		}

		std::uint64_t written() const override { return _written; }

		size_t parts() const { return _parts; }

	private:
		fs::path _place(const size_t part) const {
			fs::path name = part_name(_name, part);
			return _direct ? name : unfinished_name(name);
		}

		expected<void> _open() {
				if (_parts > 0) {
						if (expected<void> done = _close(); !done) { return done; }
				}
			const fs::path name = part_name(_name, _parts);
			std::error_code ignored;
				for (const fs::path& source : _sources) {
						if (fs::equivalent(source, name, ignored)) {
							return fail(error_code::InvalidArgument,
							  "the result would overwrite its own source: " + to_text(name));
						}
				}
			const fs::file_status old = fs::status(name, ignored);
			// a file that nobody may write must not be replaced either
			const bool read_only =
			  fs::is_regular_file(old) && (old.permissions() & (fs::perms::owner_write | fs::perms::group_write |
																 fs::perms::others_write)) == fs::perms::none;
				if (fs::is_directory(old) || read_only) { return fail_at(error_code::CannotWrite, name); }
				// a device like /dev/null or a pipe: there is nothing to keep, and it must not be replaced with a file
				if (_parts == 0) { _direct = fs::exists(old) && !fs::is_regular_file(old); }
			_file = std::ofstream(_place(_parts), std::ios::binary);
				if (!_file) { return fail_at(error_code::CannotWrite, name); }
			++_parts;
			_room = _package_size;
			return {};
		}

		expected<void> _close() {
				if (!_file.is_open()) { return {}; }
			_file.close();
				if (!_file) { return fail_at(error_code::CannotWrite, part_name(_name, _parts - 1)); }
			_room = 0;
			return {};
		}

		expected<void> _rename(const size_t part) const {
			const fs::path from = _place(part);
			fs::path to			= part_name(_name, part);
			std::error_code error;
				if (fs::is_symlink(to, error)) { to = fs::weakly_canonical(to, error); } // the link stays a link
				if (const fs::file_status old = fs::status(to, error); fs::exists(old)) {
					fs::permissions(from, old.permissions(), error);
				}
			fs::rename(from, to, error);
				if (!error) { return {}; }
			// For example somebody is reading the earlier file on Windows. std::filesystem::copy_file needs Windows 8.
			const std::uint64_t size = fs::file_size(from, error);
				if (error) { return fail_at(error_code::CannotRead, from); }
			std::uint64_t place = 0;
				do {
					buffer piece(static_cast<size_t>(std::min<std::uint64_t>(size - place, 16u << 20u)));
						if (expected<void> done = read_from(from, size, place, piece); !done) { return done; }
						if (expected<void> done = write_file(to, piece, place > 0); !done) { return done; }
					place += piece.size();
			} while (place < size);
			fs::remove(from, error);
			return {};
		}

		fs::path _name;
		std::uint64_t _package_size, _room = 0, _written = 0;
		std::vector<fs::path> _sources;
		std::ofstream _file;
		size_t _parts  = 0;
		bool _direct   = false; // no temporary names
		bool _finished = false;
	};

	// A packed file. In memory there are only the headers of its chunks. The source has to stay where it is.
	class disk_file {
	public:
		static expected<disk_file> open(const data_source& source) {
			expected<buffer> start = source.take(0, header_size);
				if (!start) { return pass(start); }
			expected<packed_file> file = open_header(*start);
				if (!file) { return pass(file); }

			disk_file result(source, std::move(*file));
			std::uint64_t place = header_size;
				while (result._file.known() < result._file.size) {
					expected<buffer> header = source.take(place, chunk_header_size);
						if (!header) { return pass(header); }
					byte_reader reader(*header);
					const size_t bytes = read_chunk_header(reader, result._file);
						if (bytes == 0) { return fail(error_code::Damaged, "chunk header"); }
					result._places.push_back(place + chunk_header_size);
					result._sizes.push_back(bytes);
					place += chunk_header_size + bytes;
				}
			expected<bool> ends = source.ends_at(place);
				if (!ends) { return pass(ends); }
				if (!*ends) { return fail(error_code::Damaged, "size of the data"); }
			return result;
		}

		const packed_file& file() const { return _file; }

		std::uint64_t packed_size() const { return _places.empty() ? header_size : _places.back() + _sizes.back(); }

		// Unpacks a part of the data. Reads from the source only the chunks it needs.
		expected<buffer> unpack(const std::uint64_t begin, const std::uint64_t length, const unsigned threads) const {
				if (begin > _file.size || length > _file.size - begin) { return fail(error_code::OutOfRange); }
				if (length == 0) { return buffer {}; }
			const size_t first = _file.chunks[chunk_at(_file, begin)].chain, last = chunk_at(_file, begin + length - 1);
			expected<buffer> packed =
			  _source->take(_places[first], static_cast<size_t>(_places[last] + _sizes[last] - _places[first]));
				if (!packed) { return packed; }
			packed_file part;
			part.chunks.assign(_file.chunks.begin() + static_cast<std::ptrdiff_t>(first),
			  _file.chunks.begin() + static_cast<std::ptrdiff_t>(last) + 1);
				for (size_t i = 0; i < part.chunks.size(); ++i) {
					packed_file::chunk_info& chunk = part.chunks[i];
					chunk.content =
					  data_view(*packed).subspan(static_cast<size_t>(_places[first + i] - _places[first]), _sizes[first + i]);
					chunk.start -= _file.chunks[first].start;
					chunk.chain -= first;
				}
			part.size = part.known();
			return decode_range(part, begin - _file.chunks[first].start, length, threads);
		}

	private:
		disk_file(const data_source& source, packed_file file) : _source(&source), _file(std::move(file)) {}

		const data_source* _source;
		packed_file _file;
		std::vector<std::uint64_t> _places; // where the content of each chunk lies
		std::vector<size_t> _sizes;			// and how long it is
	};

} // namespace qoc::detail

#endif // _QOC_DISK_HPP_
