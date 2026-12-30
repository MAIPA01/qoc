// Measures how fast QOC works in memory, without the disk, and how well unpacking uses many cores.
//   qoc_bench FILE_OR_FOLDER...
#include <qoc/qoc_archive.hpp>
#include <chrono>
#include <cstdio>
#include <expected>
#include <print>
#include <random>

// The shortest of several runs, in seconds. The others were disturbed by something.
double measure(int runs, auto&& work) {
    double best = 1e9;
    for (int i = 0; i < runs; ++i) {
        const auto start = std::chrono::steady_clock::now();
        work();
        best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    }
    return best;
}

// How long it takes to get one file out of a folder packed in memory, on one thread: 100 files chosen at random.
// Returns a row of the table.
std::string oneFile(const std::string& name, const qoc::Bytes& data, const qoc::Bytes& packed) {
    std::vector<qoc::Entry> entries;
    const double opening = measure(5, [&] { entries = qoc::readList(qoc::orFail(qoc::open(packed)), 1); });
    std::erase_if(entries, [](const qoc::Entry& entry) { return entry.size == 0; });
    std::ranges::shuffle(entries, std::mt19937(1));
    entries.resize(std::min<size_t>(entries.size(), 100));
    if (entries.empty()) return "";

    const qoc::File file = qoc::orFail(qoc::open(packed));
    std::vector<double> times;
    for (const qoc::Entry& entry : entries) {
        std::expected<qoc::Bytes, std::string_view> back;
        times.push_back(measure(2, [&] { back = qoc::decodeRange(file, entry.start, entry.size, 1); }));
        if (!back || !std::ranges::equal(*back, qoc::View(data).subspan(entry.start, entry.size))) throw std::runtime_error("the file came back changed");
    }
    std::ranges::sort(times);
    return std::format("| {} | {:.2f}% | {:.2f} ms | {:.3f} ms | {:.2f} ms |\n", name, 100.0 * static_cast<double>(packed.size()) / static_cast<double>(data.size()),
                       opening * 1e3, times[times.size() / 2] * 1e3, times.back() * 1e3);
}

int main(int argc, char** argv) try {
    const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
    std::vector<unsigned> threads;
    for (unsigned t = 1; t < cores; t *= 2) threads.push_back(t);
    threads.push_back(cores);

    std::print("| data | mode | size | pack, {} threads |", cores);
    for (const unsigned t : threads) std::print(" unpack, {} |", t);
    std::print("\n|---|---|---|---|");
    for (size_t i = 0; i < threads.size(); ++i) std::print("---|");
    std::println("");

    std::string single;  // the second table, only for folders
    for (int i = 1; i < argc; ++i) {
        const std::filesystem::path path = argv[i];
        qoc::Settings s;
        s.archive = std::filesystem::is_directory(path);
        qoc::FolderData folder;
        qoc::Bytes data;
        if (s.archive) {
            folder = qoc::scanFolder(path, [](const auto&) { return false; });
            data.resize(static_cast<size_t>(folder.size));
            folder.read(0, data);
        } else {
            data = qoc::readFile(path);
        }
        const double megabytes = static_cast<double>(data.size()) / 1e6;
        for (const auto& [level, name] : {std::pair(qoc::Level::Fast, "fast"), std::pair(qoc::Level::High, "high"), std::pair(qoc::Level::Max, "max"), std::pair(qoc::Level::Ultra, "ultra")}) {
            s.level = level;
            s.chunk = s.archive && level == qoc::Level::Fast ? 8u << 20 : 0;  // the same as the qoc program
            qoc::Bytes packed;
            const double packing = measure(level < qoc::Level::Max ? 3 : 1, [&] { packed = qoc::encode(data, s); });
            std::print("| {} | {} | {:.2f}% | {:.0f} |", qoc::toText(path.filename()), name, 100.0 * static_cast<double>(packed.size()) / static_cast<double>(data.size()), megabytes / packing);
            for (const unsigned t : threads) {
                std::expected<qoc::Bytes, std::string_view> back;
                std::print(" {:.0f} |", megabytes / measure(7, [&] { back = qoc::decode(packed, t); }));
                if (!back || *back != data) throw std::runtime_error("the data came back changed");
            }
            std::println("");
            std::fflush(stdout);
            if (s.archive) {
                const std::string row = qoc::toText(path.filename()) + " | " + name;
                single += oneFile(row, data, packed);
                qoc::Settings one = s;
                one.chunk = 0;
                one.files = folder.starts();
                single += oneFile(row + " --single", data, qoc::encode(data, one));
            }
        }
    }
    if (!single.empty()) {
        std::println("\nOne file from a packed folder, in memory, on one thread. Time to read the list of files, then to unpack a typical file and the slowest one of 100:\n");
        std::println("| data | mode | size | open | typical file | slowest file |\n|---|---|---|---|---|---|\n{}", single);
    }
} catch (const std::exception& e) {
    std::println(stderr, "Error: {}", e.what());
    return 1;
}
