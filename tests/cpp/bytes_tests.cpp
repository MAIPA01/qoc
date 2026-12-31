#include "test_helpers.hpp"

#include <qoc/bytes.hpp>

#include <atomic>
#include <cstdint>
#include <limits>
#include <new>
#include <set>
#include <stdexcept>
#include <thread>

using namespace qoc_tests;

static_assert(std::is_same_v<qoc::data_view::value_type, qoc::byte_t>);
static_assert(sizeof(qoc::byte_t) == 1);

TEST(bytes, numbers_are_little_endian) {
	qoc::buffer data;
	qd::put(data, 0x1234, 2);
	qd::put(data, 0x0102'0304'0506'0708, 8);
	const qoc::buffer expected { 0x34, 0x12, 8, 7, 6, 5, 4, 3, 2, 1 };
	EXPECT_EQ(data, expected);
	EXPECT_EQ(qd::load<std::uint16_t>(data.data()), 0x1234);
	EXPECT_EQ(qd::load<std::uint64_t>(&data[2]), 0x0102'0304'0506'0708u);
	EXPECT_EQ(qd::load_big(&data[2]), 0x0807'0605'0403'0201u);
	qd::store(data.data(), std::uint32_t { 0xAABB'CCDD });
	EXPECT_EQ(data[0], 0xDD);
	EXPECT_EQ(data[3], 0xAA);
}

TEST(bytes, swap_bytes_reverses_the_order) {
	EXPECT_EQ(qd::swap_bytes(std::uint16_t { 0x1234 }), 0x3412);
	EXPECT_EQ(qd::swap_bytes(std::uint32_t { 0x1234'5678 }), 0x7856'3412u);
	EXPECT_EQ(qd::swap_bytes(std::uint64_t { 1 }), std::uint64_t { 1 } << 56);
}

TEST(bytes, short_numbers_come_back) {
	const std::uint64_t numbers[] = { 0, 1, 127, 128, 300, 16'383, 16'384, std::numeric_limits<std::uint64_t>::max() };
	qoc::buffer data;
		for (const std::uint64_t number : numbers) { qd::put_short(data, number); }
	qd::byte_reader reader(data);
		for (const std::uint64_t number : numbers) { EXPECT_EQ(reader.short_number(), number); }
	EXPECT_TRUE(reader.finished());
}

TEST(byte_reader, remembers_reading_past_the_end) {
	const qoc::buffer data { 1, 2, 3 };
	qd::byte_reader reader(data);
	EXPECT_EQ(reader.number(2), 0x0201u);
	EXPECT_EQ(reader.left(), 1u);
	EXPECT_TRUE(reader.take(2).empty());
	EXPECT_TRUE(reader.failed);

	qd::byte_reader empty;
	EXPECT_EQ(empty.byte(), 0u);
	EXPECT_TRUE(empty.failed);
	EXPECT_FALSE(empty.finished());

	const qoc::buffer endless(20, 0xFF); // a short number without an end
	qd::byte_reader wrong(endless);
	EXPECT_EQ(wrong.short_number(), 0u);
	EXPECT_TRUE(wrong.failed);
}

TEST(checksum, changes_with_every_bit_and_length) {
	const qoc::buffer data = smooth_data(100);
	std::set<std::uint32_t> sums;
		for (std::size_t n = 0; n <= data.size(); ++n) { sums.insert(qd::checksum(qoc::data_view(data).first(n))); }
	EXPECT_EQ(sums.size(), data.size() + 1);
		for (std::size_t bit = 0; bit < 8 * data.size(); ++bit) {
			qoc::buffer changed = data;
			changed[bit / 8] ^= static_cast<qoc::byte_t>(1 << bit % 8);
			EXPECT_NE(qd::checksum(changed), qd::checksum(data));
		}
}

TEST(checksum, may_be_counted_in_pieces) {
	const qoc::buffer data = smooth_data(1000);
	qd::checksum_state sum;
		for (const std::size_t n : { 0, 10, 31, 32, 100, 999 }) { sum.add(qoc::data_view(data).first(n)); }
	EXPECT_EQ(sum.finish(data), qd::checksum(data));
}

TEST(in_parallel, does_every_job_once) {
		for (const unsigned threads : { 0u, 1u, 3u, 100u }) {
			std::vector<std::atomic<int>> done(50);
			qd::in_parallel(done.size(), threads, [&](const std::size_t i) { ++done[i]; });
			EXPECT_TRUE(std::ranges::all_of(done, [](const std::atomic<int>& n) { return n == 1; }));
		}
	qd::in_parallel(0, 4, [](std::size_t) { FAIL(); });
}

// An exception in a helper thread used to end the whole program.
TEST(in_parallel, carries_an_exception_to_the_caller) {
		for (const unsigned threads : { 1u, 4u }) {
			EXPECT_THROW(qd::in_parallel(100, threads,
						   [](const std::size_t i) {
							   if (i % 2 == 1) { throw std::bad_alloc(); }
						   }),
			  std::bad_alloc);
		}
}

TEST(in_parallel, gives_the_first_error) {
	const auto job = [](const std::size_t i) -> qoc::expected<void> {
		if (i == 7) { return qd::fail(qoc::error_code::CutOff); }
	return {};
	};
	EXPECT_ERROR(qd::try_in_parallel(100, 1, job), CutOff);
	EXPECT_ERROR(qd::try_in_parallel(100, 4, job), CutOff);
	EXPECT_TRUE(qd::try_in_parallel(5, 4, job));
}
