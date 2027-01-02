#include "test_helpers.hpp"

#include <atomic>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

using namespace qoc_tests;

static_assert(!std::is_copy_constructible_v<qoc::archive>);
static_assert(std::is_move_constructible_v<qoc::archive>);

// Data that would disappear before the archive reads it does not compile, only a qoc::buffer is taken over.
template<class T> concept opens = requires (T&& data) { qoc::archive::open(std::forward<T>(data)); };
static_assert(opens<qoc::buffer> && opens<qoc::buffer&> && opens<const qoc::buffer&> && opens<qoc::data_view>);
static_assert(opens<std::vector<qoc::byte_t>&> && !opens<std::vector<qoc::byte_t>> && !opens<const qoc::buffer>);
static_assert(opens<const char*> && opens<std::string> && opens<std::filesystem::path>);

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
							options.single		 = single;
							options.package_size = package_size;
								if (!password.empty()) { options.password = password; }
							// The result lies in the packed folder, but does not pack itself, also when it is packed again.
							const fs::path packed = in / "result.qoc";
								for (int again = password.empty() ? 0 : 1; again < 2; ++again) {
									const qoc::pack_result result = value_of(qoc::pack(in, packed, options));
									EXPECT_EQ(result.packages > 1, package_size > 0);
									EXPECT_EQ(result.skipped, 0u);
									EXPECT_GT(result.size, result.packed_size);
								}
							EXPECT_EQ(value_of(qoc::archive::get_lock_state(packed)),
							  password.empty() ? qoc::lock_state::Open : qoc::lock_state::Locked);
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
								EXPECT_EQ(value_of(opened->extract(target)).files, 2u);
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
	EXPECT_ERROR(opened->extract(base / "file", { .paths = { "a" } }), InvalidArgument);
	EXPECT_EQ(value_of(opened->extract(base / "file")).files, 1u);
	EXPECT_EQ(read_file(base / "file"), read_file(name));

	save_file(base / "empty", {});
	value_of(qoc::pack(base / "empty", packed));
	const auto nothing = qoc::archive::open(packed);
	ASSERT_TRUE(nothing);
	EXPECT_EQ(value_of(nothing->extract(base / "empty 2")).files, 1u);
	EXPECT_EQ(fs::file_size(base / "empty 2"), 0u);
}

TEST_F(archive, data_in_memory) {
		for (const std::string_view password : { "", "a password" }) {
				if (!encryption && !password.empty()) { continue; }
			qoc::pack_options options;
				if (!password.empty()) { options.password = password; }
			options.settings.mode	 = qoc::pack_mode::High;
			const qoc::buffer memory = value_of(qoc::pack(text, options));
			EXPECT_EQ(value_of(qoc::archive::get_lock_state(memory)),
			  password.empty() ? qoc::lock_state::Open : qoc::lock_state::Locked);
			EXPECT_EQ(value_of(qoc::unpack(memory, password)), text);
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
	EXPECT_ERROR(refused([](auto& o) { o.password = ""; }), InvalidArgument); // a mistake must not give a file without a password
	qoc::pack_options options;
	options.settings.unit = 0;
	EXPECT_ERROR(qoc::pack(text, options), InvalidArgument);
	EXPECT_ERROR(qoc::pack(base / "missing", base / "a.qoc"), CannotOpen);
	EXPECT_ERROR(qoc::pack(in, base / "missing" / "a.qoc"), CannotWrite);
	EXPECT_FALSE(fs::exists(base / "a.qoc"));
}

TEST_F(archive, files_that_are_not_archives) {
	EXPECT_ERROR(qoc::archive::open(base / "missing.qoc"), CannotOpen);
	EXPECT_ERROR(qoc::archive::get_lock_state(base / "missing.qoc"), CannotOpen);
	EXPECT_ERROR(qoc::archive::open(base / "missing.001.qoc"), CannotOpen);
	EXPECT_ERROR(qoc::archive::open(in / "two.bin"), NotQoc);
	EXPECT_ERROR(qoc::archive::open(qoc::data_view()), NotQoc);
	save_file(base / "short", bytes_of("abc"));
	EXPECT_ERROR(qoc::archive::open(base / "short"), NotQoc);
	EXPECT_ERROR(qoc::archive::get_lock_state(base / "short"), NotQoc);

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
				if (!password.empty()) { options.password = password; }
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

// An earlier result disappears only when the new one is ready.
TEST_F(archive, failed_packing_leaves_the_earlier_result) {
	const fs::path packed = base / "a.qoc";
		for (const std::uint64_t package_size : { 0, 2000 }) {
			qoc::pack_options options;
			options.package_size = package_size;
			value_of(qoc::pack(in, packed, options));
			const qoc::buffer earlier = read_file(packed);
			options.progress		  = [&](const std::uint64_t done, std::uint64_t) {
				if (done == 0) { return true; }
			EXPECT_TRUE(fs::exists(base / "a.qoc.unfinished"));
			EXPECT_EQ(read_file(packed), earlier);
			return false;
			};
			EXPECT_ERROR(qoc::pack(in, packed, options), Cancelled);
			EXPECT_EQ(read_file(packed), earlier);
			EXPECT_FALSE(fs::exists(base / "a.qoc.unfinished"));
			EXPECT_TRUE(qoc::archive::open(packed));
		}
}

// Only files that packing really replaces are left out of the packed folder.
TEST_F(archive, files_with_names_like_packages) {
	const fs::path packed = in / "report.qoc";
	save_file(in / "report.2024.qoc", bytes_of("not a package"));
	value_of(qoc::pack(in / "two.bin", in / "report.001.qoc")); // an archive of its own
	save_file(in / "report.qoc.unfinished", bytes_of("left by a program that was killed"));
	const auto names = [&] {
		std::vector<std::string> found;
		const auto opened = qoc::archive::open(packed);
			if (!opened) { return found; }
			for (const qoc::archive_entry& entry : opened->entries()) {
					if (entry.path.find("report") != std::string::npos) { found.push_back(entry.path); }
			}
		std::ranges::sort(found);
		return found;
	};
	const std::vector<std::string> both { "żółw/report.001.qoc", "żółw/report.2024.qoc" };
	value_of(qoc::pack(in, packed));
	EXPECT_EQ(names(), both);
	value_of(qoc::pack(in, packed)); // the second time the earlier result is there
	EXPECT_EQ(names(), both);

	// Packages would replace a file that is being packed.
	qoc::pack_options options;
	options.package_size	 = 2000;
	const qoc::buffer before = read_file(in / "report.001.qoc");
	EXPECT_ERROR(qoc::pack(in, packed, options), InvalidArgument);
	EXPECT_EQ(read_file(in / "report.001.qoc"), before);
	EXPECT_EQ(names(), both);
	save_file(base / "a.001.bin", noise(5000));
	EXPECT_ERROR(qoc::pack(base / "a.001.bin", base / "a.bin", options), InvalidArgument);
	EXPECT_EQ(read_file(base / "a.001.bin"), noise(5000));
	EXPECT_FALSE(fs::exists(base / "a.bin"));

	// Without them packing in the same place replaces the earlier packages.
	fs::remove(in / "report.001.qoc");
	const std::size_t packages = value_of(qoc::pack(in, packed, options)).packages;
	EXPECT_GT(packages, 1u);
	EXPECT_EQ(value_of(qoc::pack(in, packed, options)).packages, packages);
	EXPECT_EQ(names(), std::vector<std::string> { "żółw/report.2024.qoc" });
}

TEST_F(archive, link_and_permissions_of_the_result_stay) {
	const fs::path packed = base / "real.qoc", link = base / "link.qoc";
	value_of(qoc::pack(in / "two.bin", packed));
	std::error_code refused; // Windows needs a permission for links
	fs::create_symlink(packed, link, refused);
		if (refused || !fs::is_symlink(link)) { GTEST_SKIP(); }
	fs::permissions(packed, fs::perms::owner_read | fs::perms::owner_write);
	const fs::perms before = fs::status(packed).permissions();
	value_of(qoc::pack(in / "a" / "one.bin", link));
	EXPECT_TRUE(fs::is_symlink(link));
	EXPECT_EQ(fs::status(packed).permissions(), before);
	EXPECT_EQ(value_of(qoc::archive::open(packed)).size(), text.size());
}

TEST_F(archive, read_only_result_stays) {
	const fs::path packed = base / "a.qoc";
	value_of(qoc::pack(in / "two.bin", packed));
	const qoc::buffer before = read_file(packed);
	fs::permissions(packed, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::remove);
	EXPECT_ERROR(qoc::pack(in, packed), CannotWrite);
	EXPECT_EQ(read_file(packed), before);
	EXPECT_FALSE(fs::exists(base / "a.qoc.unfinished"));
	fs::permissions(packed, fs::perms::owner_write, fs::perm_options::add); // Windows does not remove such a file
}

TEST_F(archive, one_file_that_already_exists) {
	const fs::path packed = base / "a.qoc", target = base / "file";
	value_of(qoc::pack(in / "two.bin", packed));
	save_file(target, bytes_of("mine"));
	EXPECT_ERROR(qoc::unpack(packed, target), AlreadyExists);
	const qoc::extract_result skipped = value_of(qoc::unpack(packed, target, { .existing = qoc::existing_file::Skip }));
	EXPECT_TRUE(skipped.files == 0 && skipped.skipped == 1);
	EXPECT_EQ(read_file(target), bytes_of("mine"));
	EXPECT_ERROR(qoc::unpack(packed, target, { .progress = [](auto, auto) { return false; } }), AlreadyExists);
	EXPECT_ERROR(qoc::unpack(packed, target,
				   { .existing = qoc::existing_file::Overwrite, .progress = [](auto, auto) { return false; } }),
	  Cancelled);
	EXPECT_EQ(read_file(target), bytes_of("mine"));
	EXPECT_EQ(value_of(qoc::unpack(packed, target, { .existing = qoc::existing_file::Overwrite })).files, 1u);
	EXPECT_EQ(read_file(target), read_file(in / "two.bin"));
	EXPECT_ERROR(qoc::unpack(packed, in, { .existing = qoc::existing_file::Overwrite }), CannotWrite); // a folder
	EXPECT_ERROR(qoc::unpack(packed, target, { .existing = static_cast<qoc::existing_file>(9) }), InvalidArgument);
	EXPECT_ERROR(qoc::unpack(base / "missing.qoc", target), CannotOpen);
}

TEST_F(archive, unpack_in_memory) {
	const qoc::buffer packed = value_of(qoc::pack(text));
	EXPECT_EQ(value_of(qoc::unpack(packed)), text);
	EXPECT_ERROR(qoc::unpack(qoc::data_view(packed).first(50)), CutOff);
	value_of(qoc::pack(in, base / "a.qoc"));
	EXPECT_ERROR(qoc::unpack(read_file(base / "a.qoc")), InvalidArgument); // a folder
}

TEST_F(archive, keeps_its_own_data) {
	qoc::buffer packed			= value_of(qoc::pack(text));
	const qoc::archive kept		= value_of(qoc::archive::open(std::move(packed)));
	const qoc::archive straight = value_of(qoc::archive::open(value_of(qoc::pack(text))));
	EXPECT_EQ(value_of(kept.read(kept.entries().front())), text);
	EXPECT_EQ(value_of(straight.read(straight.entries().front())), text);
}

// The numbers grow up to the size, always in the thread of the caller, and stopping ends the work.
TEST_F(archive, progress_and_stopping) {
	const qoc::buffer pattern = noise(5003);
	qoc::buffer three(1'100'000); // more than one block
		for (std::size_t i = 0; i < three.size(); ++i) { three[i] = pattern[i % pattern.size()]; }
	save_file(in / "three.bin", three);
	save_file(in / "a" / "one.bin", qoc::data_view(text).first(20'000)); // slower to pack
	const auto owner = std::this_thread::get_id();

	struct test_case {
		qoc::pack_mode mode;
		bool single;
		unsigned threads;
	};

		for (const auto& [mode, single, threads] : {
				 test_case { qoc::pack_mode::Fast, false, 1 },
					test_case { qoc::pack_mode::Fast, true,	 3 },
				 test_case { qoc::pack_mode::High, false, 3 },
					test_case { qoc::pack_mode::High, true,	 1 }
		   }) {
			std::uint64_t last = 0, all = 0;
			int calls		  = 0;
			double stop		  = 2; // the part of the work after which the function stops it, more than 1 = never
			bool asked		  = false;
			const auto follow = [&](const std::uint64_t done, const std::uint64_t total) {
				EXPECT_EQ(std::this_thread::get_id(), owner);
				EXPECT_TRUE(done >= last && done <= total);
				EXPECT_FALSE(asked); // not called again after it has stopped the work
				last = done, all = total, ++calls;
				asked = static_cast<double>(done) >= stop * static_cast<double>(total);
				return !asked;
			};
			qoc::pack_options options;
			options.settings.mode		 = mode;
			options.settings.threads	 = threads;
			options.settings.chunk		 = 100'000;
			options.settings.block		 = qoc::min_block;
			options.single				 = single;
			const qoc::pack_result plain = value_of(qoc::pack(in, base / "a.qoc", options));
			const qoc::buffer packed	 = read_file(base / "a.qoc");
			options.progress			 = follow;
			value_of(qoc::pack(in, base / "a.qoc", options));
			EXPECT_EQ(read_file(base / "a.qoc"), packed);
			EXPECT_TRUE(last == all && all == plain.size);
			EXPECT_GT(calls, 3);
				for (const double part : { 0., 0.5, 1. }) {
					last = 0, stop = part, asked = false;
					EXPECT_ERROR(qoc::pack(in, base / "b.qoc", options), Cancelled);
					EXPECT_FALSE(fs::exists(base / "b.qoc") || fs::exists(base / "b.qoc.unfinished"));
				}

			const qoc::archive opened = value_of(qoc::archive::open(base / "a.qoc"));
			last = 0, stop = 2, asked = false;
			value_of(opened.extract(base / "out", { .threads = threads, .progress = follow }));
			EXPECT_TRUE(last == all && all == 1'100'000 + 20'000 + 777);
			last = 0, stop = 0, asked = false;
			EXPECT_ERROR(opened.extract(base / "none", { .progress = follow }), Cancelled);
			EXPECT_FALSE(fs::exists(base / "none"));
			fs::remove_all(base / "out");
		}
}

// The function of the user may throw: the exception reaches the caller, and no file is left.
TEST_F(archive, progress_may_throw) {
	qoc::pack_options options;
	options.progress = [](const std::uint64_t done, std::uint64_t) -> bool {
		if (done > 0) { throw std::runtime_error("enough"); }
	return true;
	};
	EXPECT_THROW(static_cast<void>(qoc::pack(in, base / "a.qoc", options)), std::runtime_error);
	EXPECT_FALSE(fs::exists(base / "a.qoc") || fs::exists(base / "a.qoc.unfinished"));
}

// The same bytes as archive::read in pieces of any size, from any place, also when the archive is gone.
TEST_F(archive, reader) {
	const qoc::buffer pattern = noise(5003);
	qoc::buffer large(18u << 20u); // more than one window
		for (std::size_t i = 0; i < large.size(); ++i) { large[i] = pattern[i % pattern.size()]; }
	save_file(in / "large.bin", large);
		for (const qoc::pack_mode mode : { qoc::pack_mode::Fast, qoc::pack_mode::High }) {
				if (mode != qoc::pack_mode::Fast) { // slower, and here one window is the whole chain of chunks
					large.resize(2'000'000);
					save_file(in / "large.bin", large);
				}
			qoc::pack_options options;
			options.settings.mode = mode;
			value_of(qoc::pack(in, base / "a.qoc", options));
			auto opened = std::make_unique<qoc::archive>(value_of(qoc::archive::open(base / "a.qoc")));
				for (const auto& [name, content] : { std::pair<std::string, const qoc::buffer&>("żółw/large.bin", large),
						 std::pair<std::string, const qoc::buffer&>("żółw/a/one.bin", text) }) {
					qoc::archive_reader reader = value_of(opened->reader(*opened->find(name)));
					EXPECT_EQ(reader.size(), content.size());
					qoc::buffer back, piece(700'001);
						while (true) {
							const std::size_t count = value_of(reader.read(piece));
								if (count == 0) { break; }
							qd::append(back, qoc::data_view(piece).first(count));
							ASSERT_EQ(reader.position(), back.size());
						}
					EXPECT_TRUE(back == content);
				}
			qoc::archive_reader reader = value_of(opened->reader(*opened->find("żółw/large.bin")));
			opened.reset();
			std::mt19937 random(1);
				for (int k = 0; k < 6; ++k) {
					const std::size_t place = random() % large.size();
					value_of(reader.seek(place));
					qoc::buffer piece(random() % 100'000);
					const std::size_t count = value_of(reader.read(piece));
					EXPECT_EQ(count, std::min(piece.size(), large.size() - place));
					EXPECT_TRUE(std::ranges::equal(qoc::data_view(piece).first(count),
					  qoc::data_view(large).subspan(place, count)));
				}
			EXPECT_ERROR(reader.seek(large.size() + 1), OutOfRange);
			value_of(reader.seek(large.size()));
			EXPECT_EQ(value_of(reader.read(large)), 0u);
			large = read_file(in / "large.bin");
		}
	const qoc::buffer packed  = value_of(qoc::pack(text));
	const qoc::archive opened = value_of(qoc::archive::open(packed));
	EXPECT_ERROR(opened.reader({ .size = text.size() + 1 }), OutOfRange);
	EXPECT_ERROR(opened.reader({ .size = 1, .start = text.size() }), OutOfRange);

	qoc::buffer damaged = packed;
	damaged[damaged.size() / 2] ^= 1;
	const qoc::archive broken  = value_of(qoc::archive::open(damaged));
	qoc::archive_reader reader = value_of(broken.reader(broken.entries().front()));
	qoc::buffer out(10);
	EXPECT_ERROR(reader.read(out), Damaged);
	EXPECT_ERROR(reader.read(out), Damaged);
}
