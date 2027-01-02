#include "test_helpers.hpp"

#include <array>
#include <limits>
#include <string>
#include <utility>
#include <vector>

using namespace qoc_tests;

namespace {
	constexpr auto take_all = [](const fs::path&) { return false; };

	// A folder as data to pack, all in memory.
	qoc::buffer data_of(const qd::folder_data& folder) {
		qoc::buffer data(static_cast<std::size_t>(folder.size));
		value_of(folder.read(0, data));
		return data;
	}

	qoc::archive open(const qoc::data_view packed) {
		auto opened = qoc::archive::open(packed);
			if (!opened) { throw std::runtime_error(opened.error().message()); }
		return std::move(*opened);
	}

	// The list of files of a folder with one file.
	qoc::buffer list_with(const std::string_view path, const std::string_view content, const std::int64_t time = 0) {
		qoc::buffer list;
		qd::put(list, 12 + qd::entry_size + path.size(), 8);
		qd::put(list, 1, 4);
		qd::put(list, content.size(), 8);
		qd::put(list, static_cast<std::uint64_t>(time), 8);
		qd::put(list, 0, 1);
		qd::put(list, path.size(), 2);
		list.insert(list.end(), path.begin(), path.end());
		list.resize(static_cast<std::size_t>(qd::aligned(list.size())), 0);
		list.insert(list.end(), content.begin(), content.end());
		return list;
	}

	qoc::buffer pack_folder(const qoc::data_view data, qoc::encode_settings settings = {}) {
		return encode_layout(data, settings, { .folder = true });
	}
} // namespace

// The names have letters outside ASCII on purpose.
class folder : public disk_test {
protected:
	folder()
		: source(qoc::to_path("źródło")), in(base / source), files {
			  { "a.txt", bytes_of("the quick brown fox") },
			  { "a/b/zażółć.txt", qoc::buffer(300'000, 7) },
			  { "a/empty.bin", {} },
			  { "ab.txt", bytes_of("ab") },
			  { "a/b.txt", qoc::buffer(5000, 'x') },
	} {
		fs::create_directories(in / "empty folder");
		fs::create_directories(in / "a" / "b");
			for (const auto& [name, content] : files) { save_file(in / qoc::to_path(name), content); }
		qd::write_time(in / "a.txt", 1'000'000'000);
		qd::make_program(in / "ab.txt");
	}

	static std::int64_t time_of(const fs::path& name) { return qd::to_seconds(fs::last_write_time(name)); }

	fs::path source, in;
	std::vector<std::pair<std::string, qoc::buffer>> files;
};

TEST_F(folder, everything_comes_back) {
	qoc::encode_settings settings;
	settings.chunk			   = 1024; // many chunks, so that files lie on their borders
	const qoc::buffer packed   = pack_folder(data_of(value_of(qd::scan_folder(in, take_all))), settings);
	const qoc::archive archive = open(packed);
	EXPECT_TRUE(archive.is_folder());
	EXPECT_EQ(value_of(archive.extract(base / "all")).files, files.size());
		for (const auto& [name, content] : files) { EXPECT_EQ(read_file(base / "all" / source / qoc::to_path(name)), content); }
	EXPECT_TRUE(fs::is_directory(base / "all" / source / "empty folder"));
	EXPECT_EQ(time_of(base / "all" / source / "a.txt"), 1'000'000'000);
	const bool marks = qd::is_program(in / "ab.txt"); // not on Windows
	EXPECT_EQ(qd::is_program(base / "all" / source / "ab.txt"), marks);
	EXPECT_FALSE(qd::is_program(base / "all" / source / "a.txt"));
	EXPECT_ERROR(archive.extract(base / "all"), AlreadyExists);

	EXPECT_EQ(value_of(archive.extract(base / "one", { .paths = { "źródło/a/b.txt" } })).files, 1u);
	EXPECT_EQ(read_file(base / "one" / source / "a" / "b.txt"), files[4].second);
	EXPECT_EQ(value_of(archive.extract(base / "subfolder", { .paths = { "źródło/a/" } })).files, 3u);
	EXPECT_ERROR(archive.extract(base / "none", { .paths = { "źródło/missing" } }), NotFound);
	EXPECT_ERROR(archive.extract(base / "none", { .paths = { "źródło/a.tx" } }), NotFound);
	EXPECT_FALSE(fs::exists(base / "none"));

	// Nothing is written when a file of this name already exists, not even the other files.
	fs::create_directories(base / "half" / source);
	save_file(base / "half" / source / "ab.txt", {});
	EXPECT_ERROR(archive.extract(base / "half"), AlreadyExists);
	EXPECT_FALSE(fs::exists(base / "half" / source / "a.txt"));
	// A file in place of a folder.
	save_file(base / "file", {});
	EXPECT_ERROR(archive.extract(base / "file"), CannotWrite);
}

// Every choice for files that already exist, with a file in several windows of data too.
TEST_F(folder, existing_files_stay_or_are_replaced) {
	const qoc::buffer packed   = pack_folder(data_of(value_of(qd::scan_folder(in, take_all))));
	const qoc::archive archive = open(packed);
	const fs::path target	   = base / "out" / source;
	const auto prepare		   = [&] {
		fs::remove_all(base / "out");
		fs::create_directories(target / "a");
		save_file(target / "ab.txt", bytes_of("mine"));
		save_file(target / "a" / "b.txt", qoc::buffer(9000, 'm'));
	};
	prepare();
	const qoc::extract_result kept = value_of(archive.extract(base / "out", { .existing = qoc::existing_file::Skip }));
	EXPECT_TRUE(kept.files == files.size() - 2 && kept.skipped == 2);
	EXPECT_EQ(read_file(target / "ab.txt"), bytes_of("mine"));
	EXPECT_EQ(read_file(target / "a" / "b.txt"), qoc::buffer(9000, 'm'));
	EXPECT_EQ(read_file(target / "a.txt"), files[0].second);

	prepare();
	const qoc::extract_result all = value_of(archive.extract(base / "out", { .existing = qoc::existing_file::Overwrite }));
	EXPECT_TRUE(all.files == files.size() && all.skipped == 0);
		for (const auto& [name, content] : files) { EXPECT_EQ(read_file(target / qoc::to_path(name)), content); }

	// A folder in place of a file is never removed.
	prepare();
	fs::create_directories(target / "a.txt" / "precious");
	EXPECT_ERROR(archive.extract(base / "out", { .existing = qoc::existing_file::Overwrite }), AlreadyExists);
	EXPECT_EQ(read_file(target / "ab.txt"), bytes_of("mine"));
	EXPECT_EQ(value_of(archive.extract(base / "out", { .existing = qoc::existing_file::Skip })).skipped, 3u);
}

// Replacing a link does not touch the file it leads to.
TEST_F(folder, links_are_replaced_and_not_followed) {
	const qoc::buffer packed = pack_folder(list_with("a.txt", "new"));
	fs::create_directories(base / "out");
	save_file(base / "outside", bytes_of("mine"));
	std::error_code refused; // Windows needs a permission for links
	fs::create_symlink(base / "outside", base / "out" / "a.txt", refused);
		if (refused || !fs::is_symlink(base / "out" / "a.txt")) { GTEST_SKIP(); }
	EXPECT_ERROR(open(packed).extract(base / "out"), AlreadyExists);
	value_of(open(packed).extract(base / "out", { .existing = qoc::existing_file::Overwrite }));
	EXPECT_EQ(read_file(base / "out" / "a.txt"), bytes_of("new"));
	EXPECT_FALSE(fs::is_symlink(base / "out" / "a.txt"));
	EXPECT_EQ(read_file(base / "outside"), bytes_of("mine"));
}

// Two files with one name (on Windows README and readme are such): one must not replace the other without a word.
TEST_F(folder, two_files_with_one_name) {
	qoc::buffer list;
	const std::string_view path = "a.txt";
	qd::put(list, 12 + 2 * (qd::entry_size + path.size()), 8);
	qd::put(list, 2, 4);
		for (int k = 0; k < 2; ++k) {
			qd::put(list, 3, 8);
			qd::put(list, 0, 8);
			qd::put(list, 0, 1);
			qd::put(list, path.size(), 2);
			list.insert(list.end(), path.begin(), path.end());
		}
		for (const char* const content : { "one", "two" }) {
			list.resize(static_cast<std::size_t>(qd::aligned(list.size())), 0);
			list.insert(list.end(), content, content + 3);
		}
	const qoc::buffer packed = pack_folder(list);
	EXPECT_ERROR(open(packed).extract(base / "out"), AlreadyExists);
	EXPECT_EQ(read_file(base / "out" / "a.txt").size(), 3u);
	save_file(base / "out" / "a.txt", bytes_of("mine"));
	EXPECT_ERROR(open(packed).extract(base / "out", { .existing = qoc::existing_file::Overwrite }), AlreadyExists);
	EXPECT_EQ(read_file(base / "out" / "a.txt"), bytes_of("mine"));
}

// A file that lies in several windows is either whole or not there.
TEST_F(folder, stopping_leaves_no_file_without_its_end) {
	qoc::encode_settings settings;
	settings.chunk = 4096;
	const std::string content(100'000, 'a');
	const qoc::buffer packed = pack_folder(list_with("large", content), settings);
	const qd::memory_source memory(packed);
	const qd::disk_file file					  = value_of(qd::disk_file::open(memory));
	const std::vector<qoc::archive_entry> entries = value_of(qd::read_list(file));
	const auto extract							  = [&](const qoc::extract_options& options) {
		return qd::extract(file, entries, base / "out", options, 10'000);
	};
	EXPECT_ERROR(extract({ .progress = [](const auto done, auto) { return done < 50'000; } }), Cancelled);
	EXPECT_TRUE(fs::is_empty(base / "out"));
	value_of(extract({}));
	EXPECT_EQ(read_file(base / "out" / "large"), bytes_of(content));
	save_file(base / "out" / "large", bytes_of("mine"));
	EXPECT_ERROR(extract({}), AlreadyExists);
	value_of(extract({ .existing = qoc::existing_file::Overwrite }));
	EXPECT_EQ(read_file(base / "out" / "large"), bytes_of(content));

	// The last window is damaged.
	qoc::buffer damaged = packed;
	damaged[damaged.size() - 3] ^= 1;
	const qd::memory_source broken(damaged);
	EXPECT_ERROR(qd::extract(value_of(qd::disk_file::open(broken)), entries, base / "bad", {}, 10'000), Damaged);
	EXPECT_TRUE(fs::is_empty(base / "bad"));
}

TEST_F(folder, only_empty_files_and_folders) {
	fs::create_directories(base / "empty" / "a");
	save_file(base / "empty" / "a" / "none", {});
	const qoc::buffer packed = pack_folder(data_of(value_of(qd::scan_folder(base / "empty", take_all))));
	EXPECT_EQ(value_of(open(packed).extract(base / "out")).files, 1u);
	EXPECT_TRUE(fs::is_empty(base / "out" / "empty" / "a" / "none"));
}

TEST_F(folder, links_and_chosen_files_are_left_out) {
	std::error_code refused; // Windows needs a permission for links
	fs::create_symlink(in / "a.txt", in / "link", refused);
	const qd::folder_data all = value_of(qd::scan_folder(in, [](const fs::path& name) { return name.filename() == "ab.txt"; }));
	EXPECT_EQ(all.skipped, fs::is_symlink(fs::symlink_status(in / "link", refused)) ? 1u : 0u);
	EXPECT_TRUE(std::ranges::none_of(all.entries,
	  [](const qoc::archive_entry& entry) { return entry.path.ends_with("ab.txt") || entry.path.ends_with("link"); }));
	EXPECT_EQ(value_of(qd::scan_folder(in / "", take_all)).entries.front().path, "źródło/"); // the same with a slash
	EXPECT_ERROR(qd::scan_folder(in / "missing", take_all), CannotOpen);
}

// Every file on its own: the same content, and no file needs chunks of another one.
TEST_F(folder, files_packed_on_their_own) {
	const qd::folder_data scanned = value_of(qd::scan_folder(in, take_all));
	const qoc::buffer data		  = data_of(scanned);
		for (const qoc::pack_mode mode : { qoc::pack_mode::Fast, qoc::pack_mode::High, qoc::pack_mode::Ultra }) {
			qoc::encode_settings settings;
			settings.mode			   = mode;
			const qoc::buffer single   = encode_layout(data, settings, { .folder = true, .files = scanned.starts() });
			const qd::packed_file file = value_of(qd::open(single));
			EXPECT_EQ(value_of(qoc::decode(single)), data);
			const qoc::archive archive = open(single);
				for (const qoc::archive_entry& entry : archive.entries()) {
						if (entry.size > 0) {
							EXPECT_EQ(file.chunks[file.chunks[qd::chunk_at(file, entry.start)].chain].start, entry.start)
							  << entry.path;
						}
				}
			const fs::path target = base / to_string(mode);
			EXPECT_EQ(value_of(archive.extract(target,
								 {
									 .paths = { "źródło/a/b.txt", "źródło/a.txt" }
			  }))
						.files,
			  2u); // two distant files
			EXPECT_EQ(read_file(target / source / "a" / "b.txt"), files[4].second);
		}
}

TEST_F(folder, file_changed_while_packing_is_an_error) {
	const qd::folder_data scanned = value_of(qd::scan_folder(in, take_all));
	save_file(in / "ab.txt", bytes_of("longer than before"));
	qoc::buffer data(static_cast<std::size_t>(scanned.size));
	EXPECT_ERROR(scanned.read(0, data), FileChanged);
}

// A malicious archive: the path leads out of the folder.
TEST_F(folder, unsafe_paths_are_refused) {
		for (const char* const path : { "../escape.txt", "/escape.txt", "a/../../escape.txt", ".." }) {
			const qoc::buffer packed = pack_folder(list_with(path, "ha"));
			EXPECT_ERROR(open(packed).extract(base / "target"), UnsafePath) << path;
		}
	EXPECT_FALSE(fs::exists(base / "escape.txt"));
	EXPECT_FALSE(qd::is_safe(""));
	EXPECT_FALSE(qd::is_safe(std::string_view("a\0b", 3)));
	EXPECT_TRUE(qd::is_safe("a..b/c"));
}

// A date that no file can have must not stop unpacking (nor overflow a number).
TEST_F(folder, impossible_dates_are_ignored) {
	int number = 0;
		for (const std::int64_t time : { std::numeric_limits<std::int64_t>::min(), std::numeric_limits<std::int64_t>::max(),
				 std::int64_t { -20'000'000'000 }, std::int64_t { 20'000'000'000 } }) {
			const fs::path target	 = base / std::to_string(number++);
			const qoc::buffer packed = pack_folder(list_with("a.txt", "ha", time));
			EXPECT_EQ(value_of(open(packed).extract(target)).files, 1u);
			EXPECT_EQ(read_file(target / "a.txt"), bytes_of("ha"));
		}
}

TEST(is_utf8, knows_correct_text) {
		for (const char* const good : { "", "abc", "żółw", "\xE2\x82\xAC", "\xF0\x9F\xA6\x86", "\xF4\x8F\xBF\xBF" }) {
			EXPECT_TRUE(qd::is_utf8(good)) << good;
		}
		for (const char* const bad : { "\x80", "\xC0\xAF", "\xC3", "\xC3(", "\xE0\x80\x80", "\xED\xA0\x80", "\xF0\x80\x80\x80",
				 "\xF4\x90\x80\x80", "\xFF" }) {
			EXPECT_FALSE(qd::is_utf8(bad));
		}
}

TEST(parse_list, damaged_lists_are_refused) {
	const qoc::buffer good = list_with("a.txt", "abc");
	const std::size_t size = 12 + qd::entry_size + 5;
	const auto parse = [&](const qoc::buffer& data) { return qd::parse_list(qoc::data_view(data).first(size), data.size()); };
	ASSERT_TRUE(parse(good));
	EXPECT_EQ((*parse(good))[0].path, "a.txt");
		for (const auto& [place, value] : { std::pair(12, 200), std::pair(28, 2), std::pair(29, 0), std::pair(29, 255),
				 std::pair(8, 2), std::pair(0, 200), std::pair(35, 47) }) {
			qoc::buffer bad						 = good;
			bad[static_cast<std::size_t>(place)] = static_cast<qoc::byte_t>(value);
			EXPECT_ERROR(parse(bad), Damaged) << place;
		}

	// Random damage must not cause a crash.
	std::mt19937 random(2);
	qoc::encode_settings settings;
	settings.force_unit = true;
	settings.filter		= qoc::filter_type::None;
		for (int k = 0; k < 3000; ++k) {
			qoc::buffer bad = list_with("some/longer/path/a.txt", "abc");
				for (int m = 0; m < 3; ++m) { bad[random() % bad.size()] = static_cast<qoc::byte_t>(random()); }
			const qoc::buffer packed =
			  pack_folder(qoc::data_view(bad).first(random() % 4 != 0 ? bad.size() : random() % bad.size()), settings);
			const auto opened = qoc::archive::open(packed);
				if (!opened) { EXPECT_ERROR(opened, Damaged); }
		}
}
