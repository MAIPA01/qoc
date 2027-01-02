#include "test_helpers.hpp"

#include <fmt/format.h>

#include <array>
#include <memory>
#include <vector>

using namespace qoc_tests;

class disk : public disk_test {};

TEST(package_names, of_parts_and_of_the_main_file) {
	const fs::path name = fs::path("a") / "b.qoc";
	EXPECT_EQ(qd::part_name(name, 0), name);
	EXPECT_EQ(qd::part_name(name, 12), fs::path("a") / "b.012.qoc");
	EXPECT_EQ(qd::part_name(name, 1234), fs::path("a") / "b.1234.qoc");
	EXPECT_EQ(qd::main_name(fs::path("a") / "b.012.qoc"), name);
	EXPECT_EQ(qd::main_name(fs::path("a") / "b.1234.qoc"), name);
		for (const char* const other : { "b.qoc", "b.12.qoc", "b.01x.qoc", "b" }) {
			EXPECT_EQ(qd::main_name(other), fs::path(other));
		}
}

// Packed files that stay on the disk, whole and as packages, packed in small blocks and unpacked in small windows.
TEST_F(disk, packed_files_come_back_in_any_order) {
	std::mt19937 random(3);
		for (int k = 0; k < 20; ++k) {
			qoc::buffer data(random() % 200'000);
				for (std::size_t i = 0; i < data.size(); ++i) {
					data[i] = i > 5000 && random() % 20 != 0 ? data[i - 5000] : static_cast<qoc::byte_t>(random());
				}
			qoc::encode_settings settings;
			settings.mode		= static_cast<qoc::pack_mode>(k % 4);
			settings.chunk		= std::size_t { 1024 } << random() % 6;
			settings.block		= 40'000;
			const fs::path name = base / fmt::format("{}.qoc", k);
			qd::disk_sink sink(name, k % 3 != 0 ? 1000 + random() % 50'000 : 0);
			const auto get = [&](const std::uint64_t place, const std::size_t size) {
				return qoc::expected<qoc::data_view>(qoc::data_view(data).subspan(static_cast<std::size_t>(place), size));
			};
			const auto write = [&](const qoc::data_view part) { return sink.write(part); };
			value_of(qd::encode_blocks(data.size(), get, settings, {}, write));
			value_of(sink.finish());

			const auto source = value_of(qd::disk_source::open(name));
			const auto file	  = qd::disk_file::open(*source);
			ASSERT_TRUE(file) << file.error().message();
			EXPECT_EQ(file->packed_size(), sink.written());
			qoc::buffer back;
			const std::array all {
				qd::data_window { 0, data.size() }
			};
				for (const qd::data_window& window : qd::choose_windows(file->file(), all, 90'000)) {
					qd::append(back, value_of(file->unpack(window.begin, window.end - window.begin, 2)));
				}
			EXPECT_EQ(back, data);
				for (int m = 0; m < 5 && !data.empty(); ++m) {
					const std::size_t begin = random() % data.size(), size = random() % (data.size() - begin + 1);
					EXPECT_TRUE(std::ranges::equal(value_of(file->unpack(begin, size, 1)),
					  qoc::data_view(data).subspan(begin, size)));
				}
			EXPECT_ERROR(file->unpack(data.size() + 1, 0, 1), OutOfRange);
			EXPECT_ERROR(file->unpack(0, data.size() + 1, 1), OutOfRange);

			// Without its end or with something after it.
			const fs::path last = qd::part_name(name, sink.parts() - 1);
			qoc::buffer end		= read_file(last);
			end.push_back(0);
			save_file(last, end);
			EXPECT_ERROR(qd::disk_file::open(*value_of(qd::disk_source::open(name))), Damaged);
			fs::resize_file(last, end.size() - 2);
			const auto shorter = value_of(qd::disk_source::open(name));
			const auto opened  = qd::disk_file::open(*shorter);
			EXPECT_FALSE(opened && opened->unpack(0, data.size(), 1));
		}
}

TEST_F(disk, unfinished_file_leaves_nothing_behind) {
	{
		qd::disk_sink sink(base / "half.qoc", 10);
		value_of(sink.write(qoc::buffer(35)));
		EXPECT_TRUE(fs::exists(base / "half.003.qoc.unfinished"));
		EXPECT_FALSE(fs::exists(base / "half.qoc"));
	}
	EXPECT_TRUE(fs::is_empty(base));
}

TEST_F(disk, long_names_and_devices) {
	const fs::path name = base / (std::string(235, 'a') + ".qoc");
	qd::disk_sink sink(name);
	value_of(sink.write(bytes_of("abc")));
	value_of(sink.finish());
	EXPECT_EQ(read_file(name), bytes_of("abc"));
	EXPECT_EQ(std::distance(fs::directory_iterator(base), fs::directory_iterator()), 1);
	EXPECT_NE(qd::unfinished_name(name).filename(), qd::unfinished_name(base / (std::string(236, 'a') + ".qoc")).filename());
#ifndef _WIN32
	qd::disk_sink device("/dev/null");
	value_of(device.write(bytes_of("abc")));
	value_of(device.finish());
	EXPECT_TRUE(fs::is_character_file("/dev/null"));
#endif
}

TEST_F(disk, empty_file_is_created) {
	qd::disk_sink sink(base / "empty");
	value_of(sink.finish());
	EXPECT_EQ(fs::file_size(base / "empty"), 0u);
	EXPECT_EQ(sink.parts(), 1u);
}

TEST_F(disk, tells_which_file_cannot_be_used) {
	const fs::path missing = base / "missing" / "a.qoc";
	EXPECT_ERROR(qd::disk_source::open(missing), CannotOpen);
	EXPECT_ERROR(qd::disk_source::open(base), CannotOpen);
	EXPECT_ERROR(qd::disk_sink(missing).write(bytes_of("a")), CannotWrite);
	EXPECT_ERROR(qd::disk_sink(missing).finish(), CannotWrite);
	EXPECT_ERROR(qd::disk_sink(missing).change(0, bytes_of("a")), CannotWrite);
	EXPECT_ERROR(qd::write_file(missing, bytes_of("a")), CannotWrite);
	EXPECT_ERROR(qd::create_file(missing, bytes_of("a"), 0, false), CannotWrite);
	EXPECT_ERROR(qd::disk_sink(base).finish(), CannotWrite); // a folder
	const auto result = qd::disk_source::open(missing);
	EXPECT_NE(result.error().message().find("missing/a.qoc"), std::string::npos);

	save_file(base / "a", bytes_of("abc"));
	EXPECT_ERROR(qd::create_file(base / "a", bytes_of("x"), 0, false), AlreadyExists);
	EXPECT_EQ(read_file(base / "a"), bytes_of("abc"));
	qoc::buffer out(2);
	EXPECT_ERROR(qd::read_from(base / "a", 4, 0, out), FileChanged);
	EXPECT_ERROR(qd::read_from(base / "a", 3, 2, out), CannotRead);
	EXPECT_ERROR(qd::read_from(base / "b", 3, 0, out), CannotRead);
	value_of(qd::read_from(base / "a", 3, 1, out));
	EXPECT_EQ(out, bytes_of("bc"));
	const auto source = value_of(qd::disk_source::open(base / "a"));
	EXPECT_ERROR(source->take(0, 4), MissingPackage);
	EXPECT_ERROR(source->ends_at(4), MissingPackage);
}

// No program should see this file anymore when the source reads it again.
TEST_F(disk, file_that_got_shorter_is_an_error) {
	save_file(base / "a", qoc::buffer(100'000, 1));
	const auto source = value_of(qd::disk_source::open(base / "a"));
	std::error_code refused; // Windows does not allow it, because the file is open
	fs::resize_file(base / "a", 10, refused);
		if (refused) { GTEST_SKIP(); }
	EXPECT_ERROR(source->take(50'000, 10), CannotRead);
	EXPECT_EQ(value_of(source->take(0, 10)), qoc::buffer(10, 1));
}

TEST(memory, source_and_sink) {
	qd::memory_sink sink;
	value_of(sink.write(bytes_of("hello")));
	value_of(sink.change(1, bytes_of("a")));
	value_of(sink.finish());
	EXPECT_EQ(sink.written(), 5u);
	const qd::memory_source source(sink.data);
	EXPECT_EQ(value_of(source.take(0, 5)), bytes_of("hallo"));
	EXPECT_ERROR(source.take(3, 3), CutOff);
	EXPECT_ERROR(source.take(6, 0), CutOff);
	EXPECT_TRUE(value_of(source.ends_at(5)));
	EXPECT_FALSE(value_of(source.ends_at(4)));
	EXPECT_ERROR(source.ends_at(6), CutOff);
}
