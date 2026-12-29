// Measures how fast QOC works in memory, without the disk, and how well unpacking uses many cores.
//   qoc_bench FILE_OR_FOLDER...
#include <qoc/qoc_archive.hpp>
#include <chrono>
#include <cstdio>
#include <expected>
#include <print>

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

    for (int i = 1; i < argc; ++i) {
        const std::filesystem::path path = argv[i];
        qoc::Settings s;
        s.archive = std::filesystem::is_directory(path);
        size_t skipped = 0;
        const qoc::Bytes data = s.archive ? qoc::packFolder(path, [](const auto&) { return false; }, skipped) : qoc::readFile(path);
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
        }
    }
} catch (const std::exception& e) {
    std::println(stderr, "Error: {}", e.what());
    return 1;
}
