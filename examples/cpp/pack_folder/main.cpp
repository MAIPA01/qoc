// Packs a folder, lists what is inside and unpacks a part of it.
// Output:
// 3 files and folders
// assets/ (folder)
// assets/cat.rgb, 30000 bytes
// assets/map.txt, 1000 bytes
// extracted 1 file
#include <qoc/qoc.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

int main() {
	const std::filesystem::path base = std::filesystem::temp_directory_path() / "qoc-example-folder";
	std::filesystem::remove_all(base);
	std::filesystem::create_directories(base / "assets");
	std::ofstream(base / "assets" / "cat.rgb", std::ios::binary) << std::string(30'000, 'c');
	std::ofstream(base / "assets" / "map.txt", std::ios::binary) << std::string(1000, '#');

	qoc::pack_options options;
	options.settings.mode = qoc::pack_mode::High; // smaller than the default Fast
	options.single		  = true;				  // every file on its own, so that one can be read in a moment
		if (const auto packed = qoc::pack(base / "assets", base / "assets.qoc", options); !packed) {
			std::cerr << packed.error().message() << '\n';
			return 1;
		}

	const auto archive = qoc::archive::open(base / "assets.qoc");
		if (!archive) {
			std::cerr << archive.error().message() << '\n';
			return 1;
		}
	std::cout << archive->entries().size() << " files and folders\n";
		for (const qoc::archive_entry& entry : archive->entries()) {
				if (entry.is_folder()) { std::cout << entry.path << " (folder)\n"; }
				else { std::cout << entry.path << ", " << entry.size << " bytes\n"; }
		}

	const auto files = archive->extract(base / "where", { .paths = { "assets/map.txt" } }); // without the list: everything
		if (!files) {
			std::cerr << files.error().message() << '\n';
			return 1;
		}
	std::cout << "extracted " << files->files << " file\n";
	return 0;
}
