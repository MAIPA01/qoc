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
#include <unordered_map>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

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

// Fills `out` with the bytes from `place` on of a file that should have this size.
inline void readFrom(const fs::path& name, std::uint64_t size, std::uint64_t place, std::span<Byte> out) {
    std::ifstream file(name, std::ios::binary);
    file.seekg(0, std::ios::end);
    if (file && static_cast<std::uint64_t>(file.tellg()) != size) fail("the file changed while it was being packed: " + toText(name));
    file.seekg(static_cast<std::streamoff>(place));
    file.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
    if (!file) fail("cannot read: " + toText(name));
}

// `more`: add to the end of a file that already exists.
inline void writeFile(const fs::path& name, View data, bool more = false) {
    std::ofstream file(name, more ? std::ios::binary | std::ios::app : std::ios::binary);
    file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    file.close();
    if (!file) fail("cannot write: " + toText(name));
}

// The time a file was changed as seconds since 1970, and back.
inline std::int64_t toSeconds(fs::file_time_type time) {
#ifdef _MSC_VER
    const auto system = std::chrono::clock_cast<std::chrono::system_clock>(time);
#else
    const auto system = std::chrono::file_clock::to_sys(time);
#endif
    return std::chrono::floor<std::chrono::seconds>(system).time_since_epoch().count();
}
inline std::int64_t readTime(const fs::path& name) { return toSeconds(fs::last_write_time(name)); }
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

// Creates a new file with this content and sets its time and the mark of a program.
inline void createFile(const fs::path& name, View data, std::int64_t time, [[maybe_unused]] bool program) {
#ifdef _WIN32
    // Opening and closing a file takes Windows much longer than writing a small one, also because an antivirus looks
    // at it each time. So we do everything while the file is open.
    const HANDLE file = CreateFileW(name.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) fail("cannot write: " + toText(name));
    bool ok = true;
    while (ok && !data.empty()) {
        DWORD written = 0;
        ok = WriteFile(file, data.data(), static_cast<DWORD>(std::min<size_t>(data.size(), 1u << 30)), &written, nullptr) != 0 && written > 0;
        data = data.subspan(written);
    }
    // Windows counts time from the year 1601 in units of 100 ns. A time it cannot store is no reason to stop.
    constexpr std::int64_t from1601 = 11644473600, inSecond = 10'000'000;
    if (time > -from1601 && time < 900'000'000'000) {
        const auto ticks = static_cast<std::uint64_t>((time + from1601) * inSecond);
        const FILETIME stamp{static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
        SetFileTime(file, nullptr, nullptr, &stamp);
    }
    ok = CloseHandle(file) != 0 && ok;
    if (!ok) fail("cannot write: " + toText(name));
#else
    writeFile(name, data);
    if (program) makeProgram(name);
    writeTime(name, time);
#endif
}

// Calls job(i) on many threads. An exception must not leave a thread, so we carry it over here.
void inParallelOrFail(size_t count, unsigned threads, auto&& job) {
    std::mutex lock;
    std::exception_ptr error;
    inParallel(count, threads, [&](size_t i) {
        try {
            job(i);
        } catch (...) {
            const std::lock_guard guard(lock);
            if (!error) error = std::current_exception();
        }
    });
    if (error) std::rethrow_exception(error);
}

// A folder as data to pack. Only the list is in memory, the contents of files are read when needed.
struct FolderData {
    Bytes list;
    std::vector<Entry> entries;
    std::vector<fs::path> names;  // where each entry lies on the disk
    std::uint64_t size = 0;
    size_t skipped = 0;  // links and special files, which we do not pack

    // Fills `out` with the data from `place` on.
    void read(std::uint64_t place, std::span<Byte> out, unsigned threads = 0) const {
        const std::uint64_t end = place + out.size();
        std::ranges::fill(out, Byte{0});  // gaps between files
        if (place < list.size()) std::ranges::copy(View(list).subspan(place, std::min<std::uint64_t>(list.size() - place, out.size())), out.begin());
        const auto first = std::ranges::partition_point(entries, [&](const Entry& entry) { return entry.start + entry.size <= place; });
        const auto last = std::ranges::partition_point(entries, [&](const Entry& entry) { return entry.start < end; });
        if (first >= last) return;
        inParallelOrFail(static_cast<size_t>(last - first), threads, [&](size_t i) {
            const Entry& entry = first[static_cast<std::ptrdiff_t>(i)];
            if (entry.size == 0) return;
            const fs::path& name = names[static_cast<size_t>(&entry - entries.data())];
            const std::uint64_t from = std::max(place, entry.start), to = std::min(end, entry.start + entry.size);
            readFrom(name, entry.size, from - entry.start, out.subspan(from - place, to - from));
        });
    }

    // For Settings::files: where the list and each file start.
    std::vector<std::uint64_t> starts() const {
        std::vector<std::uint64_t> result{0};
        for (const Entry& entry : entries) if (entry.size > 0) result.push_back(entry.start);
        return result;
    }
};

// Finds all files of a folder. `leaveOut` tells which ones not to take.
FolderData scanFolder(const fs::path& folder, auto&& leaveOut) {
    fs::path root = fs::absolute(folder).lexically_normal();
    if (!root.has_filename()) root = root.parent_path();  // "photos/" and "photos" are the same
    const std::string top = root.has_filename() ? toText(root.filename()) + "/" : "";

    FolderData data;
    std::vector<Entry>& entries = data.entries;
    if (!top.empty()) entries.push_back({top, 0, readTime(root), false});
    for (const fs::directory_entry& item : fs::recursive_directory_iterator(root)) {
        const std::string path = top + toText(item.path().lexically_relative(root));
        if (path.size() > 65000) fail("path too long: " + path);
        if (item.is_symlink()) ++data.skipped;
        else if (item.is_directory()) entries.push_back({path + "/", 0, toSeconds(item.last_write_time()), false});
        else if (!item.is_regular_file()) ++data.skipped;
        else if (!leaveOut(item.path())) entries.push_back({path, item.file_size(), toSeconds(item.last_write_time()), isProgram(item.path())});
    }
    // First the folders, then files by extension: similar files lie side by side and pack better.
    std::ranges::sort(entries, {}, [](const Entry& entry) {
        return std::tuple(!entry.isFolder(), toPath(entry.path).extension(), entry.path);
    });

    data.size = 12;
    for (const Entry& entry : entries) data.size += entrySize + entry.path.size();
    put(data.list, data.size, 8);
    put(data.list, entries.size(), 4);
    for (Entry& entry : entries) {
        put(data.list, entry.size, 8);
        put(data.list, static_cast<std::uint64_t>(entry.time), 8);
        put(data.list, entry.program, 1);
        put(data.list, entry.path.size(), 2);
        data.list.insert(data.list.end(), entry.path.begin(), entry.path.end());
        if (!entry.isFolder()) data.size = aligned(data.size);
        entry.start = data.size;
        data.size += entry.size;
        data.names.push_back(root / toPath(std::string_view(entry.path).substr(top.size())));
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

// Packed data ready to be unpacked in any order: File in memory, or DiskFile from qoc_disk.hpp, which has these too:
inline const File& chunksOf(const File& file) { return file; }
inline Bytes unpack(const File& file, std::uint64_t begin, std::uint64_t length, unsigned threads) { return orFail(decodeRange(file, begin, length, threads)); }

// Reads only the list of files, that is unpacks just the beginning of the archive.
std::vector<Entry> readList(const auto& archive, unsigned threads = 0) {
    const File& file = chunksOf(archive);
    if (file.size < 12) fail("the archive is damaged (list of files)");
    Bytes data = unpack(archive, 0, std::max<std::uint64_t>(12, std::min<std::uint64_t>(file.size, file.chunks[0].size)), threads);
    const std::uint64_t listSize = Reader(data).number(8);
    if (listSize < 12 || listSize > file.size) fail("the archive is damaged (list of files)");
    if (listSize > data.size()) data = unpack(archive, 0, listSize, threads);
    return parseList(View(data).first(listSize), file.size);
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

// Parts of the data to unpack one after another, so that only one of them is in memory.
struct Window {
    std::uint64_t begin, end;
};

// Divides the `needed` parts of the data (in order) into windows. A chain of chunks is never divided, because its
// end cannot be unpacked without its beginning. Chains with nothing needed are skipped. A window has at most `most`
// bytes or one longer chain.
inline std::vector<Window> chooseWindows(const File& file, std::span<const Window> needed, std::uint64_t most = 128u << 20) {
    std::vector<Window> windows;
    std::uint64_t start = 0;     // where the first chain of the last window starts
    std::uint64_t reached = ~std::uint64_t{0};  // and where its last chain ends
    for (size_t i = 0, next; i < file.chunks.size() && !needed.empty(); i = next) {
        for (next = i + 1; next < file.chunks.size() && file.chunks[next].chain == i;) ++next;
        const std::uint64_t begin = file.chunks[i].start, end = file.chunks[next - 1].start + file.chunks[next - 1].size;
        while (!needed.empty() && needed.front().end <= begin) needed = needed.subspan(1);
        if (needed.empty() || needed.front().begin >= end) continue;
        const std::uint64_t from = std::max(begin, needed.front().begin);
        std::uint64_t to = from;
        for (const Window& part : needed) {
            if (part.begin >= end) break;
            to = std::min(end, part.end);
        }
        if (reached == begin && end - start <= most) windows.back().end = to;
        else windows.push_back({from, to}), start = begin;
        reached = end;
    }
    return windows;
}

// Extracts files to the folder `target` and returns their number. `wanted` holds paths of files or
// subfolders; empty means everything. Existing files are not overwritten.
size_t extract(const auto& archive, const fs::path& target, const std::vector<std::string>& wanted, unsigned threads = 0) {
    std::vector<Entry> entries = readList(archive, threads);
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

    // First we check everything, and only then write anything. In a folder that does not exist there is nothing to check.
    std::unordered_map<std::string_view, bool> known;
    for (const Entry& entry : entries) {
        if (!isSafe(entry.path)) fail("unsafe path in the archive: " + entry.path);
        if (entry.isFolder()) continue;
        const std::string_view folder = std::string_view(entry.path).substr(0, entry.path.rfind('/') + 1);
        const auto [found, isNew] = known.try_emplace(folder, false);
        if (isNew) found->second = fs::exists(target / toPath(folder));
        if (found->second && fs::exists(fs::symlink_status(target / toPath(entry.path)))) fail("the file already exists and will not be overwritten: " + toText(target / toPath(entry.path)));
    }

    // First all folders and empty files. Then we unpack the rest window by window.
    std::set<fs::path> folders;
    for (const Entry& entry : entries) {
        const fs::path path = target / toPath(entry.path);
        folders.insert(entry.isFolder() ? path : path.parent_path());
    }
    auto createAll = [&] {
        for (const fs::path& folder : folders) fs::create_directories(folder);
        for (const Entry& entry : entries) if (!entry.isFolder() && entry.size == 0) createFile(target / toPath(entry.path), {}, entry.time, entry.program);
    };
    const size_t files = static_cast<size_t>(std::ranges::count_if(entries, [](const Entry& entry) { return !entry.isFolder(); }));
    std::vector<Entry> full;
    std::ranges::copy_if(entries, std::back_inserter(full), [](const Entry& entry) { return entry.size > 0; });
    std::vector<Window> needed;
    for (const Entry& entry : full) needed.push_back({entry.start, entry.start + entry.size});

    bool created = false;
    for (const Window& window : chooseWindows(chunksOf(archive), needed)) {
        const auto first = std::ranges::partition_point(full, [&](const Entry& entry) { return entry.start + entry.size <= window.begin; });
        const auto last = std::ranges::partition_point(full, [&](const Entry& entry) { return entry.start < window.end; });
        try {
            const Bytes data = unpack(archive, window.begin, window.end - window.begin, threads);
            if (!std::exchange(created, true)) createAll();
            // On many threads, because creating each new file takes the system a while.
            inParallelOrFail(static_cast<size_t>(last - first), threads, [&](size_t i) {
                const Entry& entry = first[static_cast<std::ptrdiff_t>(i)];
                const std::uint64_t from = std::max(window.begin, entry.start), to = std::min(window.end, entry.start + entry.size);
                const fs::path path = target / toPath(entry.path);
                const View part = View(data).subspan(from - window.begin, to - from);
                if (part.size() == entry.size) return createFile(path, part, entry.time, entry.program);
                writeFile(path, part, from > entry.start);  // a part of a large file
                if (to < entry.start + entry.size) return;
                if (entry.program) makeProgram(path);
                writeTime(path, entry.time);
            });
        } catch (...) {  // a file without its end is worse than none
            std::error_code ignored;
            if (first != last && first->start < window.begin) fs::remove(target / toPath(first->path), ignored);
            throw;
        }
    }
    if (!created) createAll();
    return files;
}

}  // namespace qoc
