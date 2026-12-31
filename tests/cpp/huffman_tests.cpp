#include "test_helpers.hpp"

#include <qoc/huffman.hpp>

#include <numeric>

using namespace qoc_tests;
namespace huffman = qoc::detail::huffman;

namespace {
	qoc::buffer packed(const qoc::data_view data) {
		qoc::buffer out;
		huffman::pack(data, out);
		return out;
	}

	bool comes_back(const qoc::data_view data) {
		const qoc::buffer out = packed(data);
		qd::byte_reader reader(out);
		qoc::buffer back;
			if (!huffman::unpack(reader, back, data.size()) || !reader.finished()) { return false; }
		return std::ranges::equal(qoc::data_view(back).first(data.size()), data);
	}
} // namespace

TEST(huffman, data_comes_back) {
		for (const std::size_t size : { 0, 1, 2, 1023, 1024, 1025, 65'535, 65'536, 65'537, 200'001 }) {
			EXPECT_TRUE(comes_back(smooth_data(size))) << size;
			EXPECT_TRUE(comes_back(noise(size))) << size;
			EXPECT_TRUE(comes_back(qoc::buffer(size, 7))) << size;
		}
}

TEST(huffman, uses_three_kinds_of_portions) {
	const qoc::buffer same(5000, 1);
	EXPECT_LT(packed(same).size(), 5u);
	EXPECT_EQ(packed(noise(5000)).size(), 2u + 1u + 5000u); // unchanged
	EXPECT_LT(packed(bytes_of(std::string(3000, 'a') + std::string(1000, 'b'))).size(), 600u);
}

// Counts like Fibonacci numbers would give the longest codes possible, far over 11 bits.
TEST(huffman, code_lengths_are_limited) {
	huffman::byte_counts counts {};
	std::uint32_t a = 1, b = 1;
		for (std::size_t i = 0; i < 40; ++i) {
			counts[i] = a;
			a		  = std::exchange(b, a + b);
		}
	const huffman::code_lengths lengths = huffman::choose_lengths(counts);
	EXPECT_EQ(std::ranges::max(lengths), huffman::longest);
	double used = 0;
		for (const qoc::byte_t length : lengths) { used += length > 0 ? 1.0 / static_cast<double>(1u << length) : 0; }
	EXPECT_EQ(used, 1.0);
}

TEST(huffman, damaged_streams_are_refused) {
	std::mt19937 random(4);
		for (const std::size_t size : { 700, 5000 }) {
			const qoc::buffer good = packed(smooth_data(size));
				for (std::size_t n = 0; n < good.size(); ++n) {
					qd::byte_reader reader(qoc::data_view(good).first(n));
					qoc::buffer back;
					EXPECT_FALSE(huffman::unpack(reader, back, size)) << n;
				}
				for (int k = 0; k < 3000; ++k) {
					qoc::buffer bad			   = good;
					bad[random() % bad.size()] = static_cast<qoc::byte_t>(random());
					qd::byte_reader reader(bad);
					qoc::buffer back;
					huffman::unpack(reader, back, size); // must not read or write outside the buffers
					EXPECT_LE(back.size(), size + huffman::spare);
				}
		}
	// a kind that does not exist
	const qoc::buffer unknown { 5, 9, 0, 0, 0, 0 };
	qd::byte_reader reader(unknown);
	qoc::buffer back;
	EXPECT_FALSE(huffman::unpack(reader, back, 100));
}
