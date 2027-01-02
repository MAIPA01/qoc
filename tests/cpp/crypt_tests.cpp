#ifdef QOC_ENABLE_ENCRYPTION

#include "test_helpers.hpp"

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

using namespace qoc_tests;

class crypt : public disk_test {
protected:
	static constexpr qd::key_cost cheap { 64, 1 }; // a weak key, only to make the test quick

	qoc::buffer encrypt(const qoc::buffer& content, const std::size_t piece) const {
		{
			qd::disk_sink disk(name);
			qd::encrypted_sink sink(disk, 3);
			value_of(sink.start(password, cheap));
				for (std::size_t i = 0; i < content.size(); i += piece) {
					value_of(sink.write(qoc::data_view(content).subspan(i, std::min(piece, content.size() - i))));
				}
			value_of(sink.finish());
			EXPECT_ERROR(sink.change(0, {}), InvalidArgument);
			EXPECT_EQ(sink.written(), qd::encrypted_size(content.size()));
		}
		return read_file(name);
	}

	qoc::expected<qoc::buffer> decrypt(const qoc::data_view content, const qoc::secret& key, const std::size_t size) const {
		const qd::memory_source memory(content);
		const auto source = qd::decrypted_source::open(memory, key, 2);
			if (!source) { return qoc::unexpected(source.error()); }
		return (*source)->take(0, size);
	}

	const qoc::secret password { std::string_view("a long password, zażółć") },
	  other { std::string_view("a long password, zażółc") };
	const fs::path name = base / "locked.qoc";
};

TEST_F(crypt, only_the_password_and_the_unchanged_file_open_it) {
	const qoc::buffer file	 = value_of(qoc::encode(smooth_data(3000)));
	const std::size_t size	 = file.size();
	const qoc::buffer locked = encrypt(file, 100);
	EXPECT_EQ(value_of(decrypt(locked, password, size)), file);
	EXPECT_ERROR(decrypt(locked, other, size), WrongPassword);
	EXPECT_ERROR(qoc::decode(locked), NeedsPassword);
	EXPECT_NE(encrypt(file, 1000), locked) << "encrypting twice gave the same result";
		for (std::size_t i = 0; i < locked.size(); ++i) {
			EXPECT_FALSE(decrypt(qoc::data_view(locked).first(i), password, size)) << i;
				if (i >= 28 && i < 36) {
					continue;
				} // the cost of the key: checked separately below, because it can take a lot of memory
			qoc::buffer changed = locked;
			changed[i] ^= 1;
			EXPECT_FALSE(decrypt(changed, password, size)) << i;
		}
	qoc::buffer changed = locked;
	changed[28] ^= 1;
	EXPECT_ERROR(decrypt(changed, password, size), WrongPassword);
	changed[31] = 255;
	EXPECT_ERROR(decrypt(changed, password, size), Damaged); // it would take all the memory
	changed		= locked;
	changed[11] = 255;
	EXPECT_ERROR(decrypt(changed, password, size), Damaged); // size
	changed = locked;
	changed.push_back(0);
	EXPECT_ERROR(decrypt(changed, password, size), Damaged);
}

// Several parts of 1 MB: they must not be swapped, and a size on the border has to work.
TEST_F(crypt, large_files_have_many_parts) {
		for (const std::size_t all : { std::size_t { 1 }, qd::crypt_part, qd::crypt_part + 1, 3 * qd::crypt_part }) {
			const qoc::buffer big = smooth_data(all);
			qoc::buffer locked	  = encrypt(big, 300'000);
			EXPECT_EQ(value_of(decrypt(locked, password, all)), big);
				if (all < 2 * qd::crypt_part) { continue; }

			const qd::memory_source memory(locked);
			const auto source = value_of(qd::decrypted_source::open(memory, password));
				for (const std::size_t place :
				  { std::size_t { 0 }, qd::crypt_part - 5, qd::crypt_part, 2 * qd::crypt_part + 7 }) {
						for (const std::size_t n :
						  { std::size_t { 0 }, std::size_t { 1 }, std::size_t { 20 }, qd::crypt_part - 10 }) {
							EXPECT_TRUE(std::ranges::equal(value_of(source->take(place, n)),
							  qoc::data_view(big).subspan(place, n)));
						}
				}
			EXPECT_ERROR(source->take(all, 1), CutOff);

			// Small reads from many threads at once.
			std::vector<std::thread> threads;
			threads.reserve(4);
			std::atomic<int> good = 0;
				for (unsigned t = 0; t < 4; ++t) {
					threads.emplace_back([&, t] {
						std::mt19937 random(t);
							for (int k = 0; k < 30; ++k) {
								const std::size_t place = random() % (all - 100);
								const auto part			= source->take(place, 100);
								good += part && std::ranges::equal(*part, qoc::data_view(big).subspan(place, 100)) ? 1 : 0;
							}
					});
				}
				for (std::thread& thread : threads) { thread.join(); }
			EXPECT_EQ(good, 120);

			// The last part is cut off and the size in the header is corrected to match.
			qoc::buffer shorter(locked.begin(),
			  locked.end() - static_cast<std::ptrdiff_t>((all - 1) % qd::crypt_part + 1 + qd::seal_size));
			const std::size_t less = (all - 1) / qd::crypt_part * qd::crypt_part;
			qd::store(&shorter[4], std::uint64_t { less });
			EXPECT_ERROR(decrypt(shorter, password, less), WrongPassword);
			const auto first  = locked.begin() + qd::encrypted_header_size,
					   second = first + static_cast<std::ptrdiff_t>(qd::crypt_part + qd::seal_size);
			std::swap_ranges(first, second, second);
			EXPECT_ERROR(decrypt(locked, password, all), Damaged); // the last part has shown that the password is right
		}
}

TEST(read_crypt_header, refuses_what_is_not_encrypted) {
	EXPECT_ERROR(qd::read_crypt_header(qoc::buffer(100, 0)), NotQoc);
	EXPECT_ERROR(qd::read_crypt_header({}), NotQoc);
}

#endif // QOC_ENABLE_ENCRYPTION
