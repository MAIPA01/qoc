// Measures how fast QOC works in memory, without the disk, and how well unpacking uses many cores.
//   qoc-data-benchmark FILE_OR_FOLDER...
#include <qoc/qoc.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace qd = qoc::detail; // the program measures parts of the library that users cannot call

namespace {
	// The value, or an exception that ends the program.
	template<class T>
	T need(qoc::expected<T> result) {
			if (!result) { throw std::runtime_error(result.error().message()); }
		return std::move(*result);
	}

	qoc::buffer encode(const qoc::data_view data, const qoc::encode_settings& settings, const qd::data_layout& layout) {
		qoc::buffer out;
		const auto get = [&](const std::uint64_t place, const std::size_t size) {
			return qoc::expected<qoc::data_view>(data.subspan(static_cast<std::size_t>(place), size));
		};
		const auto write = [&](const qoc::data_view part) {
			qd::append(out, part);
			return qoc::expected<void>();
		};
			if (const auto done = qd::encode_blocks(data.size(), get, settings, layout, write); !done) {
				throw std::runtime_error(done.error().message());
			}
		return out;
	}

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
	std::string one_file(const std::string& name, const qoc::buffer& data, const qoc::buffer& packed) {
		std::vector<qoc::archive_entry> entries;
		const double opening = measure(5, [&] { entries = need(qoc::archive::open(packed, {}, 1)).entries(); });
		std::erase_if(entries, [](const qoc::archive_entry& entry) { return entry.size == 0; });
		std::ranges::shuffle(entries, std::mt19937(1));
		entries.resize(std::min<size_t>(entries.size(), 100));
			if (entries.empty()) { return ""; }

		const qd::packed_file file = need(qd::open(packed));
		std::vector<double> times;
			for (const qoc::archive_entry& entry : entries) {
				qoc::expected<qoc::buffer> back;
				times.push_back(measure(2, [&] { back = qd::decode_range(file, entry.start, entry.size, 1); }));
					if (!back || !std::ranges::equal(*back, qoc::data_view(data).subspan(entry.start, entry.size))) {
						throw std::runtime_error("the file came back changed");
					}
			}
		std::ranges::sort(times);
		return fmt::format("| {} | {:.2f}% | {:.2f} ms | {:.3f} ms | {:.2f} ms |\n", name,
		  100.0 * static_cast<double>(packed.size()) / static_cast<double>(data.size()), opening * 1e3,
		  times[times.size() / 2] * 1e3, times.back() * 1e3);
	}

	// How fast a folder comes from memory to the disk on a growing number of threads. Returns a row of the table.
	std::string writing(const std::string& name, const qoc::buffer& packed, double megabytes, std::span<const unsigned> threads) {
		const qoc::archive archive		   = need(qoc::archive::open(packed));
		const std::filesystem::path target = "qoc-bench-out";
		std::string row					   = fmt::format("| {} | {} |", name, archive.entries().size());
			for (const unsigned t : threads) {
				double best = 1e9;
					for (int i = 0; i < 4; ++i) {
						std::error_code ignored;
						std::filesystem::remove_all(target, ignored);
						best = std::min(best, measure(1, [&] { need(archive.extract(target, { .threads = t })); }));
					}
				row += fmt::format(" {:.0f} |", megabytes / best);
			}
		std::error_code ignored;
		std::filesystem::remove_all(target, ignored);
		return row + "\n";
	}

} // namespace

	int main(int argc, char** argv) try {
		const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
		std::vector<unsigned> threads;
			for (unsigned t = 1; t < cores; t *= 2) { threads.push_back(t); }
		threads.push_back(cores);

		fmt::print("| data | mode | size | pack, {} threads |", cores);
			for (const unsigned t : threads) { fmt::print(" unpack, {} |", t); }
		fmt::print("\n|---|---|---|---|");
			for (size_t i = 0; i < threads.size(); ++i) { fmt::print("---|"); }
		fmt::print("\n");

		std::string single, written; // the other tables, only for folders
			for (int i = 1; i < argc; ++i) {
				const std::filesystem::path path = argv[i];
				qoc::encode_settings s;
				qd::data_layout layout;
				layout.folder = std::filesystem::is_directory(path);
				qd::folder_data folder;
				qoc::buffer data;
					if (layout.folder) {
						folder = need(qd::scan_folder(path, [](const auto&) { return false; }));
						data.resize(static_cast<size_t>(folder.size));
							if (const auto done = folder.read(0, data); !done) {
								throw std::runtime_error(done.error().message());
							}
					}
					else {
						data = need(
						  need(qd::disk_source::open(path))->take(0, static_cast<std::size_t>(std::filesystem::file_size(path)))
						);
					}
				const double megabytes = static_cast<double>(data.size()) / 1e6;
					for (const auto& [mode, name] :
					  { std::pair(qoc::pack_mode::Fast, "fast"), std::pair(qoc::pack_mode::High, "high"),
						  std::pair(qoc::pack_mode::Max, "max"), std::pair(qoc::pack_mode::Ultra, "ultra") }) {
						s.mode	= mode;
						s.chunk = layout.folder && mode == qoc::pack_mode::Fast ? 8u << 20u : 0; // the same as the qoc program
						qoc::buffer packed;
						const double packing =
						  measure(mode < qoc::pack_mode::Max ? 3 : 1, [&] { packed = encode(data, s, layout); });
						fmt::print("| {} | {} | {:.2f}% | {:.0f} |", qoc::to_text(path.filename()), name,
						  100.0 * static_cast<double>(packed.size()) / static_cast<double>(data.size()), megabytes / packing);
							for (const unsigned t : threads) {
								qoc::expected<qoc::buffer> back;
								fmt::print(" {:.0f} |", megabytes / measure(7, [&] { back = qoc::decode(packed, t); }));
									if (!back || *back != data) { throw std::runtime_error("the data came back changed"); }
							}
						fmt::print("\n");
						std::fflush(stdout);
							if (layout.folder) {
									if (mode == qoc::pack_mode::Fast) {
										written += writing(qoc::to_text(path.filename()), packed, megabytes, threads);
									}
								const std::string row = qoc::to_text(path.filename()) + " | " + name;
								single += one_file(row, data, packed);
								qoc::encode_settings one = s;
								qd::data_layout separate = layout;
								one.chunk				 = 0;
								separate.files			 = folder.starts();
								single += one_file(row + " --single", data, encode(data, one, separate));
							}
					}
			}
			if (!single.empty()) {
				fmt::print(
				  "\nUnpacking a folder packed with `fast` from memory to the disk, MB/s for a growing number of threads:\n\n| data | files and folders |"
				);
					for (const unsigned t : threads) { fmt::print(" {} |", t); }
				fmt::print("\n|---|---|");
					for (size_t i = 0; i < threads.size(); ++i) { fmt::print("---|"); }
				fmt::print("\n{}\n", written);
				fmt::print(
				  "\nOne file from a packed folder, in memory, on one thread. Time to read the list of files, then to unpack a typical file and the slowest one of 100:\n\n"
				);
				fmt::print("| data | mode | size | open | typical file | slowest file |\n|---|---|---|---|---|---|\n{}\n",
				  single);
			}
	}

	catch (const std::exception& e) {
		fmt::print(stderr, "Error: {}\n", e.what());
		return 1;
	}
