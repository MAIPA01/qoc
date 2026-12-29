// QOC - foldery.
//
// Folder zamieniamy na jeden ciąg bajtów i pakujemy go zwykłym qoc::encode:
//
//   lista:    rozmiar całej listy (8 bajtów), liczba wpisów (4 bajty), wpisy
//   wpis:     rozmiar pliku (8), data zmiany (8, sekundy od 1970 roku, UTC),
//             długość ścieżki (2), ścieżka w UTF-8 z ukośnikami "/"
//   treść:    wszystkie pliki po kolei, w tej samej kolejności co na liście
//
// Ścieżka zakończona "/" to folder. Dzięki temu puste foldery też wracają.
// Chunki są niezależne, więc jeden plik można wyjąć bez rozpakowania całości.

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
    if (!file || fs::is_directory(name)) fail("nie mogę otworzyć: " + toText(name));
    Bytes data(fs::file_size(name));
    file.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!file) fail("nie mogę odczytać: " + toText(name));
    return data;
}

inline void writeFile(const fs::path& name, View data) {
    std::ofstream file(name, std::ios::binary);
    file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    file.close();
    if (!file) fail("nie mogę zapisać: " + toText(name));
}

// Data zmiany pliku jako sekundy od 1970 roku i z powrotem.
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
    std::error_code ignored;  // zła data to nie powód, żeby przerywać rozpakowanie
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
    std::uint64_t start = 0;  // gdzie w danych zaczyna się treść
    bool isFolder() const { return path.ends_with('/'); }
};

// Treść każdego pliku zaczyna się od pozycji podzielnej przez 24, a luki wypełniają zera. Dzięki temu
// jednostki po 2, 3, 4 albo 8 bajtów leżą w każdym pliku tak samo i lepiej się pakują.
constexpr std::uint64_t fileAlign = 24;
constexpr std::uint64_t aligned(std::uint64_t position) { return (position + fileAlign - 1) / fileAlign * fileAlign; }

// Zamienia folder na dane do spakowania. `leaveOut` mówi, których plików nie brać.
// Dowiązań i plików specjalnych nie pakuje, tylko liczy je w `skipped`.
Bytes packFolder(const fs::path& folder, auto&& leaveOut, size_t& skipped) {
    fs::path root = fs::absolute(folder).lexically_normal();
    if (!root.has_filename()) root = root.parent_path();  // "zdjecia/" i "zdjecia" to to samo
    const std::string top = root.has_filename() ? toText(root.filename()) + "/" : "";

    std::vector<Entry> entries;
    if (!top.empty()) entries.push_back({top, 0, readTime(root)});
    for (const fs::directory_entry& item : fs::recursive_directory_iterator(root)) {
        const std::string path = top + toText(item.path().lexically_relative(root));
        if (path.size() > 65000) fail("za długa ścieżka: " + path);
        if (item.is_symlink()) ++skipped;
        else if (item.is_directory()) entries.push_back({path + "/", 0, readTime(item.path())});
        else if (!item.is_regular_file()) ++skipped;
        else if (!leaveOut(item.path())) entries.push_back({path, item.file_size(), readTime(item.path())});
    }
    // Najpierw foldery, potem pliki według rozszerzenia: podobne pliki leżą obok siebie i lepiej się pakują.
    std::ranges::sort(entries, {}, [](const Entry& entry) {
        return std::tuple(!entry.isFolder(), toPath(entry.path).extension(), entry.path);
    });

    std::uint64_t listSize = 12, contentSize = 0;
    for (const Entry& entry : entries) listSize += 18 + entry.path.size(), contentSize += entry.size + fileAlign;
    Bytes data;
    data.reserve(listSize + contentSize);
    put(data, listSize, 8);
    put(data, entries.size(), 4);
    for (const Entry& entry : entries) {
        put(data, entry.size, 8);
        put(data, static_cast<std::uint64_t>(entry.time), 8);
        put(data, entry.path.size(), 2);
        data.insert(data.end(), entry.path.begin(), entry.path.end());
    }
    for (const Entry& entry : entries) {
        if (entry.isFolder()) continue;
        data.resize(aligned(data.size()), 0);
        const Bytes content = readFile(root / toPath(std::string_view(entry.path).substr(top.size())));
        if (content.size() != entry.size) fail("plik zmienił się w trakcie pakowania: " + entry.path);
        append(data, content);
    }
    return data;
}

// Czyta samą listę plików, czyli rozpakowuje tylko początek archiwum.
inline std::vector<Entry> readList(const File& file, unsigned threads = 0) {
    Bytes data = orFail(decodeRange(file, 0, file.chunks.empty() ? 0 : file.chunks[0].size, threads));
    Reader reader(data);
    const std::uint64_t listSize = reader.number(8);
    if (reader.failed || listSize < 12 || listSize > file.size) fail("archiwum jest uszkodzone (lista plików)");
    if (listSize > data.size()) data = orFail(decodeRange(file, 0, listSize, threads));

    reader = Reader(View(data).first(listSize));
    reader.take(8);
    const size_t count = reader.number(4);
    std::vector<Entry> entries;
    std::uint64_t start = listSize;
    for (size_t i = 0; i < count; ++i) {
        Entry entry;
        entry.size = reader.number(8);
        entry.time = static_cast<std::int64_t>(reader.number(8));
        const View path = reader.take(reader.number(2));
        entry.path.assign(path.begin(), path.end());
        if (!entry.isFolder()) start = aligned(start);
        entry.start = start;
        if (reader.failed || entry.path.empty() || start > file.size || entry.size > file.size - start || (entry.isFolder() && entry.size > 0))
            fail("archiwum jest uszkodzone (lista plików)");
        start += entry.size;
        entries.push_back(std::move(entry));
    }
    if (!reader.finished() || start != file.size) fail("archiwum jest uszkodzone (lista plików)");
    return entries;
}

// Archiwum od kogoś obcego nie może pisać poza wybrany folder, np. do "../../haslo.txt".
inline bool isSafe(std::string_view text) {
    if (text.empty() || text.find('\0') != text.npos) return false;
#ifdef _WIN32
    if (text.find(':') != text.npos) return false;
#endif
    const fs::path path = toPath(text);
    return !path.has_root_path() && std::ranges::none_of(path, [](const fs::path& part) { return part == ".."; });
}

// Wypakowuje pliki do folderu `target` i zwraca ich liczbę. `wanted` to ścieżki plików lub
// podfolderów, a puste znaczy wszystko. Istniejących plików nie nadpisuje.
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
            if (!found) fail("nie ma tego w archiwum: " + name + " (listę pokaże: qoc list)");
        }
        std::erase_if(entries, [&, i = size_t{0}](const Entry&) mutable { return !chosen[i++]; });
    }

    // Najpierw sprawdzamy wszystko, a dopiero potem cokolwiek zapisujemy.
    for (const Entry& entry : entries) {
        if (!isSafe(entry.path)) fail("niebezpieczna ścieżka w archiwum: " + entry.path);
        if (!entry.isFolder() && fs::exists(fs::symlink_status(target / toPath(entry.path)))) fail("plik już istnieje, nie nadpisuję: " + toText(target / toPath(entry.path)));
    }
    if (entries.empty()) return 0;
    const std::uint64_t begin = entries.front().start, end = entries.back().start + entries.back().size;
    const Bytes data = orFail(decodeRange(file, begin, end - begin, threads));

    // Najpierw wszystkie foldery, potem pliki na wielu wątkach, bo system długo zakłada każdy nowy plik.
    std::set<fs::path> folders;
    for (const Entry& entry : entries) {
        const fs::path path = target / toPath(entry.path);
        folders.insert(entry.isFolder() ? path : path.parent_path());
    }
    for (const fs::path& folder : folders) fs::create_directories(folder);

    std::atomic<size_t> files = 0;
    std::mutex lock;
    std::exception_ptr error;  // wyjątek nie może wyjść z wątku, więc przenosimy go tutaj
    inParallel(entries.size(), threads, [&](size_t i) {
        const Entry& entry = entries[i];
        if (entry.isFolder()) return;
        try {
            const fs::path path = target / toPath(entry.path);
            writeFile(path, View(data).subspan(entry.start - begin, entry.size));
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
