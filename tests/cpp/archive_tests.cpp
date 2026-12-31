#include "test_helpers.hpp"

#include <atomic>
#include <thread>
#include <type_traits>
#include <vector>

using namespace qoc_tests;

static_assert(!std::is_copy_constructible_v<qoc::archive>);
static_assert(std::is_move_constructible_v<qoc::archive>);

namespace {
#ifdef QOC_ENABLE_ENCRYPTION
	constexpr bool encryption = true;
#else
	constexpr bool encryption = false;
#endif
} // namespace

class archive : public disk_test {
protected:
	archive() : in(base / qoc::to_path("żółw")), text(smooth_data(200'000)) {
		fs::create_directories(in / "a");
		save_file(in / "a" / "one.bin", text);
		save_file(in / "two.bin", qoc::data_view(text).first(777));
	}

	fs::path in;
	qoc::buffer text;
};

TEST_F(archive, folder_with_every_option) {
		for (const std::string_view password : { "", "a password" }) {
				if (!encryption && !password.empty()) { continue; }
				for (const bool single : { false, true }) {
						for (const std::uint64_t package_size : { 0, 5000 }) {
								if (!password.empty() && single == (package_size == 0)) {
									continue;
								} // computing a key takes long on purpose
							qoc::pack_options options;
							options.single		  = single;
							options.package_size  = package_size;
							options.password	  = password;
							// The result lies in the packed folder, but does not pack itself, also when it is packed again.
							const fs::path packed = in / "result.qoc";
								for (int again = password.empty() ? 0 : 1; again < 2; ++again) {
									const qoc::pack_result result = value_of(qoc::pack(in, packed, options));
									EXPECT_EQ(result.packages > 1, package_size > 0);
									EXPECT_EQ(result.skipped, 0u);
									EXPECT_GT(result.size, result.packed_size);
								}
							EXPECT_EQ(value_of(qoc::archive::is_locked(packed)), !password.empty());
								if (!password.empty()) {
									EXPECT_ERROR(qoc::archive::open(packed), NeedsPassword);
									EXPECT_ERROR(qoc::archive::open(packed, "another"), WrongPassword);
								}
							{ // Windows does not remove an open file
								// Any package will do.
								const auto opened =
								  qoc::archive::open(package_size > 0 ? qd::part_name(packed, 1) : packed, password);
								ASSERT_TRUE(opened) << opened.error().message();
								EXPECT_TRUE(opened->is_folder());
								EXPECT_EQ(opened->entries().size(), 4u);
								const qoc::archive_entry* const one = opened->find("żółw/a/one.bin");
								ASSERT_NE(one, nullptr);
								EXPECT_EQ(opened->find("żółw/a"), nullptr);
								EXPECT_EQ(value_of(opened->read(*one)), text);
								qoc::buffer part(100);
								value_of(opened->read(*one, 5000, part));
								EXPECT_TRUE(std::ranges::equal(part, qoc::data_view(text).subspan(5000, 100)));
								EXPECT_ERROR(opened->read(*one, text.size() - 99, part), OutOfRange);
								EXPECT_ERROR(opened->read(*one, text.size() + 1, {}), OutOfRange);
								const fs::path target = base / "out";
								EXPECT_EQ(value_of(opened->extract(target)), 2u);
								EXPECT_EQ(read_file(target / qoc::to_path("żółw/two.bin")), read_file(in / "two.bin"));
								fs::remove_all(target);
							}

								for (std::size_t k = 0; fs::exists(qd::part_name(packed, k)); ++k) {
									fs::remove(qd::part_name(packed, k));
								}
						}
				}
		}
}

TEST_F(archive, one_file) {
	const fs::path name = in / "two.bin", packed = base / "file.qoc";
	EXPECT_EQ(value_of(qoc::pack(name, packed)).size, 777u);
	EXPECT_ERROR(qoc::pack(name, name), InvalidArgument); // would overwrite its source
	const auto opened = qoc::archive::open(packed);
	ASSERT_TRUE(opened);
	EXPECT_FALSE(opened->is_folder());
	EXPECT_EQ(opened->entries().size(), 1u);
	EXPECT_EQ(opened->size(), 777u);
	EXPECT_EQ(opened->packed_size(), fs::file_size(packed));
	EXPECT_ERROR(opened->extract(packed), InvalidArgument);
	EXPECT_ERROR(opened->extract(base / "file", { "a" }), InvalidArgument);
	EXPECT_EQ(value_of(opened->extract(base / "file")), 1u);
	EXPECT_EQ(read_file(base / "file"), read_file(name));

	save_file(base / "empty", {});
	value_of(qoc::pack(base / "empty", packed));
	const auto nothing = qoc::archive::open(packed);
	ASSERT_TRUE(nothing);
	EXPECT_EQ(value_of(nothing->extract(base / "empty 2")), 1u);
	EXPECT_EQ(fs::file_size(base / "empty 2"), 0u);
}

TEST_F(archive, data_in_memory) {
		for (const std::string_view password : { "", "a password" }) {
				if (!encryption && !password.empty()) { continue; }
			qoc::pack_options options;
			options.password		 = password;
			options.settings.mode	 = qoc::pack_mode::High;
			const qoc::buffer memory = value_of(qoc::pack(text, options));
			EXPECT_EQ(qoc::archive::is_locked(memory), !password.empty());
			const auto opened = qoc::archive::open(memory, password);
			ASSERT_TRUE(opened);
			EXPECT_EQ(value_of(opened->read(opened->entries()[0])), text);
		}
		if (!encryption) {
			qoc::pack_options options;
			options.password = "a password";
			EXPECT_ERROR(qoc::pack(text, options), NoEncryption);
		}
}

TEST_F(archive, wrong_options) {
	const auto refused = [&](const auto& change) {
		qoc::pack_options options;
		change(options);
		return qoc::pack(in / "two.bin", base / "a.qoc", options);
	};
	EXPECT_ERROR(refused([](auto& o) { o.settings.chunk = 5; }), InvalidArgument);
	EXPECT_ERROR(refused([](auto& o) { o.package_size = 5; }), InvalidArgument);
	EXPECT_ERROR(refused([](auto& o) { o.single = true; }), InvalidArgument);
	qoc::pack_options options;
	options.settings.unit = 0;
	EXPECT_ERROR(qoc::pack(text, options), InvalidArgument);
	EXPECT_ERROR(qoc::pack(base / "missing", base / "a.qoc"), CannotOpen);
	EXPECT_ERROR(qoc::pack(in, base / "missing" / "a.qoc"), CannotWrite);
	EXPECT_FALSE(fs::exists(base / "a.qoc"));
}

TEST_F(archive, files_that_are_not_archives) {
	EXPECT_ERROR(qoc::archive::open(base / "missing.qoc"), CannotOpen);
	EXPECT_ERROR(qoc::archive::is_locked(base / "missing.qoc"), CannotOpen);
	EXPECT_ERROR(qoc::archive::open(base / "missing.001.qoc"), CannotOpen);
	EXPECT_ERROR(qoc::archive::open(in / "two.bin"), NotQoc);
	EXPECT_ERROR(qoc::archive::open(qoc::data_view()), NotQoc);
	save_file(base / "short", bytes_of("abc"));
	EXPECT_ERROR(qoc::archive::open(base / "short"), NotQoc);
	EXPECT_ERROR(qoc::archive::is_locked(base / "short"), NotQoc);

	qoc::pack_options options;
	options.package_size  = 2000;
	const fs::path packed = base / "a.qoc";
	EXPECT_GT(value_of(qoc::pack(in, packed, options)).packages, 2u);
	fs::rename(qd::part_name(packed, 1), base / "elsewhere");
	EXPECT_ERROR(qoc::archive::open(packed), MissingPackage);
	fs::rename(packed, base / "elsewhere");
	EXPECT_ERROR(qoc::archive::open(qd::part_name(packed, 2)), MissingPackage);
}

// A packed folder too short for a list of files, or with a list longer than the data.
TEST(open, folder_without_a_list) {
	EXPECT_ERROR(qoc::archive::open(encode_layout(bytes_of("abc"), {}, { .folder = true })), Damaged);
	qoc::buffer list;
	qd::put(list, 1000, 8);
	qd::put(list, 0, 4);
	EXPECT_ERROR(qoc::archive::open(encode_layout(list, {}, { .folder = true })), Damaged);
}

TEST_F(archive, can_be_moved_and_used_from_many_threads) {
		for (const std::string_view password : { "", "a password" }) {
				if (!encryption && !password.empty()) { continue; }
			qoc::pack_options options;
			options.password	 = password;
			options.package_size = 3000;
			value_of(qoc::pack(in, base / "a.qoc", options));
			auto opened = qoc::archive::open(base / "a.qoc", password);
			ASSERT_TRUE(opened);
			const qoc::archive moved = std::move(*opened);
			std::vector<std::thread> threads;
			threads.reserve(4);
			std::atomic<int> good = 0;
				for (unsigned t = 0; t < 4; ++t) {
					threads.emplace_back([&, t] {
						std::mt19937 random(t);
						const qoc::archive_entry* const one = moved.find("żółw/a/one.bin");
							for (int k = 0; k < 20 && one != nullptr; ++k) {
								qoc::buffer part(500);
								const std::size_t place = random() % (text.size() - part.size());
								const auto done			= moved.read(*one, place, part, 1);
								good +=
								  done && std::ranges::equal(part, qoc::data_view(text).subspan(place, part.size())) ? 1 : 0;
							}
					});
				}
				for (std::thread& thread : threads) { thread.join(); }
			EXPECT_EQ(good, 80);
		}
}
