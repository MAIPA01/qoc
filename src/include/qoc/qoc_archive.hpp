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
#include <atomic>
#include <chrono>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>

#include <qoc/qoc_encode.hpp>

namespace qoc {

namespace fs = std::filesystem;

[[noreturn]] inline void fail(const std::string& message) { throw std::runtime_error(message); }

template <class T>
T orFail(std::expected<T, std::string_view> result) {
    if (!result) fail(std::string(result.error()));
    return std::move(*result);
}

inline fs::path toPath(std::string_view utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }
inline std::string toText(const fs::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

inline Bytes readFile(const fs::path& name) {
    std::ifstream file(name, std::ios::binary);
    if (!file || fs::is_directory(name)) fail("cannot open: " + toText(name));
    Bytes data(fs::file_size(name));
    file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!file) fail("cannot read: " + toText(name));
    return data;
}

inline void writeFile(const fs::path& name, View data) {
    std::ofstream file(name, std::ios::binary);
    file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    file.close();
    if (!file) fail("cannot write: " + toText(name));
}

// The time a file was changed as seconds since 1970, and back.
inline std::int64_t readTime(const fs::path& name) {
    const auto time = fs::last_write_time(name);
#ifdef _MSC_VER
    const auto system = std::chrono::clock_cast<std::chrono::system_clock>(time);
#else
    const auto system = std::chrono::file_clock::to_sys(time);
#endif
    return std::chrono::floor<std::chrono::seconds>(system).time_since_epoch().count();
}
inline void writeTime(const fs::path& name, std::int64_t seconds) {
    const std::chrono::sys_seconds system{std::chrono::seconds(seconds)};
    std::error_code ignored;  // a wrong date is no reason to stop unpacking
#ifdef _MSC_VER
    fs::last_write_time(name, std::chrono::time_point_cast<fs::file_time_type::duration>(std::chrono::clock_cast<std::chrono::file_clock>(system)), ignored);
#else
    fs::last_write_time(name, std::chrono::time_point_cast<fs::file_time_type::duration>(std::chrono::file_clock::from_sys(system)), ignored);
#endif
}

struct Entry {
    std::string path;
    std::uint64_t size = 0;
    std::int64_t time = 0;
    bool program = false;     // may it be run? For example a program or a script
    std::uint64_t start = 0;  // where its content starts in the data
    bool isFolder() const { return path.ends_with('/'); }
};

// May this file be run? Linux and macOS remember that for every file. Windows does not: there the
// extension decides, so files packed on Windows are not marked, and the mark is ignored when unpacking.
inline bool isProgram([[maybe_unused]] const fs::path& name) {
#ifdef _WIN32
    return false;
#else
    return (fs::status(name).permissions() & fs::perms::owner_exec) != fs::perms::none;
#endif
}
inline void makeProgram([[maybe_unused]] const fs::path& name) {
#ifndef _WIN32
    // Whoever may read the file may also run it.
    const fs::perms now = fs::status(name).permissions();
    fs::perms more = fs::perms::owner_exec;
    if ((now & fs::perms::group_read) != fs::perms::none) more |= fs::perms::group_exec;
    if ((now & fs::perms::others_read) != fs::perms::none) more |= fs::perms::others_exec;
    fs::permissions(name, more, fs::perm_options::add);
#endif
}

// The content of each file starts at an offset divisible by 48; gaps are filled with zeros. This way units
// of 2, 3, 4 or 8 bytes lie the same way in every file and pack better.
constexpr std::uint64_t fileAlign = 48;
constexpr std::uint64_t entrySize = 19;  // bytes of an entry in the list, without its path
constexpr std::uint64_t aligned(std::uint64_t position) { return (position + fileAlign - 1) / fileAlign * fileAlign; }

// Turns a folder into data to pack. `leaveOut` tells which files not to take.
// Links and special files are not packed, only counted in `skipped`.
Bytes packFolder(const fs::path& folder, auto&& leaveOut, size_t& skipped) {
    fs::path root = fs::absolute(folder).lexically_normal();
    if (!root.has_filename()) root = root.parent_path();  // "photos/" and "photos" are the same
    const std::string top = root.has_filename() ? toText(root.filename()) + "/" : "";

    std::vector<Entry> entries;
    if (!top.empty()) entries.push_back({top, 0, readTime(root), false});
    for (const fs::directory_entry& item : fs::recursive_directory_iterator(root)) {
        const std::string path = top + toText(item.path().lexically_relative(root));
        if (path.size() > 65000) fail("path too long: " + path);
        if (item.is_symlink()) ++skipped;
        else if (item.is_directory()) entries.push_back({path + "/", 0, readTime(item.path()), false});
        else if (!item.is_regular_file()) ++skipped;
        else if (!leaveOut(item.path())) entries.push_back({path, item.file_size(), readTime(item.path()), isProgram(item.path())});
    }
    // First the folders, then files by extension: similar files lie side by side and pack better.
    std::ranges::sort(entries, {}, [](const Entry& entry) {
        return std::tuple(!entry.isFolder(), toPath(entry.path).extension(), entry.path);
    });

    std::uint64_t listSize = 12, contentSize = 0;
    for (const Entry& entry : entries) listSize += entrySize + entry.path.size(), contentSize += entry.size + fileAlign;
    Bytes data;
    data.reserve(listSize + contentSize);
    put(data, listSize, 8);
    put(data, entries.size(), 4);
    for (const Entry& entry : entries) {
        put(data, entry.size, 8);
        put(data, static_cast<std::uint64_t>(entry.time), 8);
        put(data, entry.program, 1);
        put(data, entry.path.size(), 2);
        data.insert(data.end(), entry.path.begin(), entry.path.end());
    }
    for (const Entry& entry : entries) {
        if (entry.isFolder()) continue;
        data.resize(aligned(data.size()), 0);
        const Bytes content = readFile(root / toPath(std::string_view(entry.path).substr(top.size())));
        if (content.size() != entry.size) fail("the file changed while it was being packed: " + entry.path);
        append(data, content);
    }
    return data;
}

// Understands the list of files. `size` is the size of the whole data, of which `list` is the beginning.
inline std::vector<Entry> parseList(View list, std::uint64_t size) {
    Reader reader(list);
    const std::uint64_t listSize = reader.number(8);
    const size_t count = reader.number(4);
    std::vector<Entry> entries;
    std::uint64_t start = listSize;
    for (size_t i = 0; i < count; ++i) {
        Entry entry;
        entry.size = reader.number(8);
        entry.time = static_cast<std::int64_t>(reader.number(8));
        const size_t program = reader.byte();
        entry.program = program == 1;
        const View path = reader.take(reader.number(2));
        entry.path.assign(path.begin(), path.end());
        if (!entry.isFolder()) start = aligned(start);
        entry.start = start;
        if (reader.failed || program > 1 || entry.path.empty() || start > size || entry.size > size - start || (entry.isFolder() && entry.size > 0))
            fail("the archive is damaged (list of files)");
        start += entry.size;
        entries.push_back(std::move(entry));
    }
    if (!reader.finished() || start != size) fail("the archive is damaged (list of files)");
    return entries;
}

// Reads only the list of files, that is unpacks just the beginning of the archive.
inline std::vector<Entry> readList(const File& file, unsigned threads = 0) {
    Bytes data = orFail(decodeRange(file, 0, file.chunks.empty() ? 0 : file.chunks[0].size, threads));
    const std::uint64_t listSize = Reader(data).number(8);
    if (data.size() < 8 || listSize < 12 || listSize > file.size) fail("the archive is damaged (list of files)");
    if (listSize > data.size()) data = orFail(decodeRange(file, 0, listSize, threads));
    return parseList(View(data).first(listSize), file.size);
}

// For Settings::files: where the list and each file start in the data made by packFolder.
inline std::vector<size_t> fileStarts(View data) {
    std::vector<size_t> starts{0};
    for (const Entry& entry : parseList(data.first(Reader(data).number(8)), data.size()))
        if (entry.size > 0) starts.push_back(static_cast<size_t>(entry.start));
    return starts;
}

// An archive from a stranger must not write outside the chosen folder, for example to "../../password.txt".
inline bool isSafe(std::string_view text) {
    if (text.empty() || text.find('\0') != text.npos) return false;
#ifdef _WIN32
    if (text.find(':') != text.npos) return false;
#endif
    const fs::path path = toPath(text);
    return !path.has_root_path() && std::ranges::none_of(path, [](const fs::path& part) { return part == ".."; });
}

// Extracts files to the folder `target` and returns their number. `wanted` holds paths of files or
// subfolders; empty means everything. Existing files are not overwritten.
inline size_t extract(const File& file, const fs::path& target, const std::vector<std::string>& wanted, unsigned threads = 0) {
    std::vector<Entry> entries = readList(file, threads);
    if (!wanted.empty()) {
        std::vector<bool> chosen(entries.size());
        for (std::string name : wanted) {
#ifdef _WIN32
            std::ranges::replace(name, '\\', '/');
#endif
            while (name.ends_with('/')) name.pop_back();
            bool found = false;
            for (size_t i = 0; i < entries.size(); ++i)
                if (entries[i].path == name || entries[i].path.starts_with(name + "/")) chosen[i] = found = true;
            if (!found) fail("not in the archive: " + name + " (to see the list: qoc list)");
        }
        std::erase_if(entries, [&, i = size_t{0}](const Entry&) mutable { return !chosen[i++]; });
    }

    // First we check everything, and only then write anything.
    for (const Entry& entry : entries) {
        if (!isSafe(entry.path)) fail("unsafe path in the archive: " + entry.path);
        if (!entry.isFolder() && fs::exists(fs::symlink_status(target / toPath(entry.path)))) fail("the file already exists and will not be overwritten: " + toText(target / toPath(entry.path)));
    }
    if (entries.empty()) return 0;

    // Files that lie side by side or in the same chain of chunks are unpacked together, and what is between
    // distant ones is skipped.
    struct Part {
        std::uint64_t begin, end;
        Bytes data;
    };
    std::vector<Part> parts;
    std::vector<size_t> partOf(entries.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        const Entry& entry = entries[i];
        if (entry.isFolder()) continue;
        if (parts.empty() || file.chunks[chainStart(file, chunkAt(file, entry.start))].start > aligned(parts.back().end)) parts.push_back({entry.start, entry.start, {}});
        parts.back().end = entry.start + entry.size;
        partOf[i] = parts.size() - 1;
    }
    for (Part& part : parts) part.data = orFail(decodeRange(file, part.begin, part.end - part.begin, threads));

    // First all folders, then files on many threads, because creating each new file takes the system a while.
    std::set<fs::path> folders;
    for (const Entry& entry : entries) {
        const fs::path path = target / toPath(entry.path);
        folders.insert(entry.isFolder() ? path : path.parent_path());
    }
    for (const fs::path& folder : folders) fs::create_directories(folder);

    std::atomic<size_t> files = 0;
    std::mutex lock;
    std::exception_ptr error;  // an exception must not leave a thread, so we carry it over here
    inParallel(entries.size(), threads, [&](size_t i) {
        const Entry& entry = entries[i];
        if (entry.isFolder()) return;
        try {
            const fs::path path = target / toPath(entry.path);
            const Part& part = parts[partOf[i]];
            writeFile(path, View(part.data).subspan(entry.start - part.begin, entry.size));
            if (entry.program) makeProgram(path);
            writeTime(path, entry.time);
            ++files;
        } catch (...) {
            const std::lock_guard guard(lock);
            if (!error) error = std::current_exception();
        }
    });
    if (error) std::rethrow_exception(error);
    return files;
}

}  // namespace qoc
