// A large file: packing that shows its progress and can be stopped, and reading piece by piece, like a player of music does.
// Output:
// packing: started
// packing: done
// 100 pieces, 6400000 bytes, all correct
// stopped: the earlier result is still there
// unpacked over the old file
#include <qoc/qoc.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

int main() {
	const std::filesystem::path base = std::filesystem::temp_directory_path() / "qoc-example-large-file";
	std::filesystem::remove_all(base);
	std::filesystem::create_directories(base);
	std::string sound(6'400'000, ' ');
		for (std::size_t i = 0; i < sound.size(); ++i) { sound[i] = static_cast<char>(i * i / 5000); }
	std::ofstream(base / "sound.pcm", std::ios::binary) << sound;

	// Called only by the thread that called qoc::pack, so it may move a progress bar of a window.
	qoc::pack_options options;
	std::uint64_t shown = 1; // percent; the function is called often, so it does something only when the number changes
	options.progress	= [&](const std::uint64_t done, const std::uint64_t total) {
		const std::uint64_t percent = 100 * done / total;
			if (percent != shown && percent == 0) { std::cout << "packing: started\n"; }
			if (percent != shown && percent == 100) { std::cout << "packing: done\n"; }
		shown = percent;
		return true; // go on
	};
		if (!qoc::pack(base / "sound.pcm", base / "sound.qoc", options)) { return 1; }

	// Reading piece by piece: only the part of the data around the piece is in memory.
	const auto archive = qoc::archive::open(base / "sound.qoc");
		if (!archive) { return 1; }
	auto reader = archive->reader(archive->entries().front());
		if (!reader) { return 1; }
	qoc::buffer piece(64'000);
	std::size_t pieces = 0, bytes = 0;
	bool correct = true;
		while (true) {
			const auto count = reader->read(piece);
				if (!count) { return 1; } // damaged data
				if (*count == 0) { break; }
				for (std::size_t i = 0; i < *count; ++i) {
					correct = correct && piece[i] == static_cast<qoc::byte_t>(sound[bytes + i]);
				}
			bytes += *count;
			++pieces;
		}
	std::cout << pieces << " pieces, " << bytes << " bytes, " << (correct ? "all correct" : "changed!") << '\n';

	// The function returns false: the user has pressed "Cancel".
	options.progress   = [](std::uint64_t, std::uint64_t) { return false; };
	const auto stopped = qoc::pack(base / "sound.pcm", base / "sound.qoc", options);
		if (!stopped && stopped.error().code == qoc::error_code::Cancelled && std::filesystem::exists(base / "sound.qoc")) {
			std::cout << "stopped: the earlier result is still there\n";
		}

		// Without this option an existing file is an error.
		if (qoc::unpack(base / "sound.qoc", base / "sound.pcm", { .existing = qoc::existing_file::Overwrite })) {
			std::cout << "unpacked over the old file\n";
		}
	return 0;
}
