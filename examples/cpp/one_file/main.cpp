// A package of a game: reads single files, or only parts of them, straight from a packed folder to memory.
// Output:
// ship.obj: 6 bytes, v 0 0
// 4 bytes of music.pcm from place 1000: 232 233 234 235
// there is no monster.obj
#include <qoc/qoc.hpp>

#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

int main() {
	const std::filesystem::path base = std::filesystem::temp_directory_path() / "qoc-example-one-file";
	std::filesystem::remove_all(base);
	std::filesystem::create_directories(base / "game");
	std::ofstream(base / "game" / "ship.obj", std::ios::binary) << "v 0 0\n";
	std::string music(5000, ' ');
		for (std::size_t i = 0; i < music.size(); ++i) { music[i] = static_cast<char>(i % 256); }
	std::ofstream(base / "game" / "music.pcm", std::ios::binary) << music;

	qoc::pack_options options;
	options.single = true;
		if (!qoc::pack(base / "game", base / "game.qoc", options)) { return 1; }

	// Open it once. Only the list and the headers of chunks are in memory. Many threads may use one archive.
	const auto archive = qoc::archive::open(base / "game.qoc");
		if (!archive) { return 1; }

		if (const qoc::archive_entry* const ship = archive->find("game/ship.obj")) {
			const auto data = archive->read(*ship, 1); // one thread is the fastest for a small file
				if (!data) { return 1; }
			std::cout << "ship.obj: " << data->size() << " bytes, " << std::string(data->begin(), data->end() - 1) << '\n';
		}
		if (const qoc::archive_entry* const entry = archive->find("game/music.pcm")) {
			std::array<qoc::byte_t, 4> samples {};
				if (!archive->read(*entry, 1000, samples, 1)) { return 1; }
			std::cout << "4 bytes of music.pcm from place 1000:";
				for (const qoc::byte_t sample : samples) { std::cout << ' ' << static_cast<int>(sample); }
			std::cout << '\n';
		}
		if (archive->find("game/monster.obj") == nullptr) { std::cout << "there is no monster.obj\n"; }
	return 0;
}
