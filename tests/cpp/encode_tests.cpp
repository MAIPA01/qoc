#include "test_helpers.hpp"

#include <atomic>
#include <cstring>
#include <thread>
#include <vector>

using namespace qoc_tests;

namespace {
	qoc::encode_settings with_chunk(const std::size_t chunk, const qoc::pack_mode mode = qoc::pack_mode::Fast) {
		qoc::encode_settings settings;
		settings.chunk = chunk;
		settings.mode  = mode;
		return settings;
	}

	// Packs, unpacks and checks the size: a chunk that does not get smaller is stored unchanged.
	qoc::buffer check(const qoc::buffer& data, const qoc::encode_settings& settings, const unsigned threads = 1) {
		const qoc::buffer packed = encode_layout(data, settings, {});
		const auto back			 = qoc::decode(packed, threads);
		EXPECT_TRUE(back && *back == data) << "size " << data.size() << ", unit " << settings.unit << ", mode "
										   << to_string(settings.mode);
		const std::size_t chunk = settings.chunk == 0 ? qd::default_chunk(settings.mode) : settings.chunk;
		EXPECT_LE(packed.size(),
		  qd::header_size + data.size() + (qd::chunk_header_size * (data.size() / (chunk - qd::border) + 1)));
		return packed;
	}

	// Data with repeats, small differences, jumps of programs and rows, so that every kind of block is used.
	class data_maker {
	public:
		explicit data_maker(const unsigned seed) : _random(seed) {}

		std::size_t below(const std::size_t n) { return _random() % n; }

		bool one_in(const std::size_t n) { return below(n) == 0; }

		qoc::buffer make(const std::size_t size, const std::size_t unit) {
			const std::size_t letters = 1 + below(4);
			qoc::buffer data;
				while (data.size() < size) {
						if (data.size() > 9 && one_in(3)) {
							std::size_t from = below(data.size());
								for (std::size_t n = 1 + below(80); n > 0; --n) { data.push_back(data[from++]); }
						}
						else if (data.size() > unit && one_in(3)) {
							_similar(data, (1 + below(one_in(4) ? 400 : 8)) * unit, unit, 18);
						}
						else if (one_in(12)) {
								for (const std::size_t value :
								  { 0xE8 + below(2), below(256), below(256), below(3), one_in(2) ? 255u : std::size_t { 0 } }) {
									data.push_back(static_cast<qoc::byte_t>(value));
								}
						}
						else if (data.size() > 30 * unit && one_in(4)) { _similar(data, 200 + below(3000), 30 * unit, 15); }
						else {
							data.insert(data.end(), 1 + below(one_in(3) ? 90 : 3),
							  static_cast<qoc::byte_t>(below(letters) + (one_in(2) ? _random() : 0)));
						}
				}
			return data;
		}

	private:
		void _similar(qoc::buffer& data, std::size_t count, const std::size_t back, const std::size_t range) {
				for (; count > 0; --count) {
					data.push_back(static_cast<qoc::byte_t>(data[data.size() - back] + below(range) - range / 2));
				}
		}

		std::mt19937 _random;
	};
} // namespace

TEST(encode, short_data_comes_back) {
		for (const std::size_t unit : { 1, 2, 3, 4, 5, 7, 16, 255 }) {
				for (std::size_t n = 0; n < 300; n += unit < 4 ? 1 : 3) {
					qoc::encode_settings settings = with_chunk(n % 2 == 0 ? 1024 : 0, static_cast<qoc::pack_mode>(n % 4));
					settings.unit				  = unit;
					settings.force_unit			  = n % 3 == 0;
					check(qoc::buffer(n, 0), settings);
					check(qoc::buffer(n, 7), settings);
				}
		}
}

TEST(encode, repeats_at_the_limits_of_distances_come_back) {
	const qoc::buffer original = noise(200'000);
		for (const std::size_t unit : { 1, 2, 3 }) {
				for (const std::size_t distance : { 255, 256, 257, 1023, 1024, 1025, 65'535, 65'536, 65'537 }) {
					qoc::buffer data(original.begin(), original.begin() + static_cast<std::ptrdiff_t>((distance + 1000) * unit));
					std::copy_n(data.begin(), 200 * unit, data.begin() + static_cast<std::ptrdiff_t>(distance * unit));
						for (const qoc::pack_mode mode : { qoc::pack_mode::Fast, qoc::pack_mode::High, qoc::pack_mode::Ultra }) {
								if (mode == qoc::pack_mode::Ultra && distance > 2000 && unit > 1) { continue; } // slow
							qoc::encode_settings settings = with_chunk(0, mode);
							settings.unit				  = unit;
							check(data, settings);
						}
				}
		}
}

class encode_random : public testing::TestWithParam<unsigned> {};

// Random data there and back, and then damaged: it must not crash, and almost always the checksum notices.
TEST_P(encode_random, comes_back_and_damage_is_noticed) {
	data_maker make(GetParam());
	std::mt19937 random(GetParam());
	constexpr std::size_t chunks[]		 = { 1024, 1500, 70'000, 0 };
	constexpr qoc::filter_type filters[] = { qoc::filter_type::None, qoc::filter_type::X86, qoc::filter_type::Arm64,
		qoc::filter_type::Delta };
		for (int k = 0; k < 150; ++k) {
			const std::size_t unit		  = 1 + make.below(make.one_in(4) ? 255 : 6);
			const qoc::buffer data		  = make.make(make.below(make.one_in(20) ? 150'000 : 900), unit);
			qoc::encode_settings settings = with_chunk(chunks[make.below(4)], static_cast<qoc::pack_mode>(make.below(4)));
			settings.unit				  = make.one_in(3) ? 1 : unit;
			settings.force_unit			  = make.one_in(2);
				if (make.one_in(2)) { settings.filter = filters[make.below(4)]; }
			settings.threads   = static_cast<unsigned>(1 + make.below(3));
			qoc::buffer packed = check(data, settings, static_cast<unsigned>(1 + make.below(3)));

				for (std::size_t m = 1 + make.below(4); m > 0; --m) {
					packed[make.below(packed.size())] = static_cast<qoc::byte_t>(random());
				}
				if (make.one_in(5)) { packed.resize(make.below(packed.size())); }
			const auto back = qoc::decode(packed, 1);
				if (back && *back != data) {
					EXPECT_NE(back->size(), data.size()) << "a changed file gave other data of the same size";
				}
		}
}

INSTANTIATE_TEST_SUITE_P(seeds, encode_random, testing::Range(1u, 11u));

// The end of the file follows from the sizes in the headers, so no end marker is needed.
TEST(decode, cut_off_and_longer_files_are_refused) {
	const qoc::buffer data	 = smooth_data(5000);
	const qoc::buffer packed = value_of(qoc::encode(data, with_chunk(1024)));
	EXPECT_EQ(value_of(qoc::decode(packed)), data);
		for (std::size_t n = 0; n < packed.size(); ++n) { EXPECT_FALSE(qoc::decode(qoc::data_view(packed).first(n))) << n; }
		for (std::size_t n = 1; n < 40; ++n) {
			qoc::buffer longer = packed;
			longer.resize(packed.size() + n, 0);
			EXPECT_ERROR(qoc::decode(longer), Damaged) << n;
		}
}

TEST(decode, tells_what_is_wrong) {
	const qoc::buffer packed = value_of(qoc::encode(smooth_data(5000), with_chunk(1024)));
	const auto changed		 = [&](const std::size_t place, const int value) {
		qoc::buffer other = packed;
		other[place]	  = static_cast<qoc::byte_t>(value);
		return other;
	};
	EXPECT_ERROR(qoc::decode({}), NotQoc);
	EXPECT_ERROR(qoc::decode(changed(0, 'x')), NotQoc);
	EXPECT_ERROR(qoc::decode(changed(3, 2)), NeedsPassword);
	EXPECT_ERROR(qoc::decode(changed(3, 9)), UnknownVersion);
	EXPECT_ERROR(qoc::decode(qoc::data_view(packed).first(packed.size() - 1)), CutOff);
	EXPECT_ERROR(qoc::decode(qoc::data_view(packed).first(20)), CutOff);
	EXPECT_ERROR(qoc::decode(changed(qd::header_size + 8, packed[qd::header_size + 8] ^ 1)), Damaged); // the checksum
	EXPECT_ERROR(qoc::decode(changed(qd::header_size + 12, 0)), Damaged);							   // unit 0
	EXPECT_ERROR(qoc::decode(changed(qd::header_size + 13, 8)), Damaged);							   // filter 8
	EXPECT_ERROR(qoc::decode(changed(qd::header_size + 15, 1)), Damaged);							   // linked to nothing
	EXPECT_ERROR(qoc::decode(changed(qd::header_size + 15, 4)), Damaged);							   // unknown flag
	EXPECT_ERROR(qoc::decode(changed(qd::header_size + 16, 0)), Damaged);							   // step 0
}

TEST(encode, refuses_settings_outside_their_limits) {
	const auto refused = [](const auto& change) {
		qoc::encode_settings settings;
		change(settings);
		return qoc::encode(bytes_of("data"), settings);
	};
	EXPECT_ERROR(refused([](auto& s) { s.unit = 0; }), InvalidArgument);
	EXPECT_ERROR(refused([](auto& s) { s.unit = 256; }), InvalidArgument);
	EXPECT_ERROR(refused([](auto& s) { s.chunk = qoc::min_chunk - 1; }), InvalidArgument);
	EXPECT_ERROR(refused([](auto& s) { s.chunk = qoc::max_chunk + 1; }), InvalidArgument);
	EXPECT_ERROR(refused([](auto& s) { s.block = qoc::min_block - 1; }), InvalidArgument);
	EXPECT_ERROR(refused([](auto& s) { s.block = qoc::max_block + 1; }), InvalidArgument);
	EXPECT_ERROR(refused([](auto& s) { s.mode = static_cast<qoc::pack_mode>(4); }), InvalidArgument);
	EXPECT_ERROR(refused([](auto& s) { s.filter = qoc::filter_type::Parts; }), InvalidArgument);
	EXPECT_TRUE(refused([](auto& s) { s.filter = qoc::filter_type::Arm64; }));
}

TEST(encode, result_does_not_depend_on_threads) {
	data_maker make(9);
	qoc::buffer data = make.make(1'500'000, 4);
		for (const qoc::pack_mode mode : { qoc::pack_mode::Fast, qoc::pack_mode::High, qoc::pack_mode::Max }) {
			qoc::encode_settings settings = with_chunk(0, mode);
			settings.threads			  = 1;
			const qoc::buffer one		  = value_of(qoc::encode(data, settings));
			settings.threads			  = 5;
			EXPECT_EQ(value_of(qoc::encode(data, settings)), one) << to_string(mode);
		}
}

// Chunks that copy from earlier ones: various sizes, filters and numbers of threads.
TEST(encode, linked_chunks_come_back) {
	std::mt19937 random(3);
	qoc::buffer once(50'000);
		for (std::size_t i = 0; i < once.size(); ++i) {
			once[i] = static_cast<qoc::byte_t>(random() % 9 == 0 ? 0xE8 : i / 7 % 5 == 0 ? 0 : random());
		}
	qoc::buffer data;
		for (std::size_t k = 0; k < 5; ++k) {
			qd::append(data, qoc::data_view(once).subspan(k * 97));
				for (int m = 0; m < 20; ++m) { data[random() % data.size()] ^= 1; }
		}
	std::size_t linked = 0;
		for (const std::size_t chunk : { 3000, 100'000 }) {
				for (const qoc::pack_mode mode : { qoc::pack_mode::High, qoc::pack_mode::Max }) {
						for (const std::size_t unit : { 1, 3, 200 }) {
								for (int filter = -1; filter < 7; ++filter) {
										if (unit == 200 && filter >= 0) { continue; } // the same code as for the unit 3
									qoc::encode_settings settings = with_chunk(chunk, mode);
									settings.unit				  = unit;
									settings.force_unit			  = true;
										if (filter >= 0) { settings.filter = static_cast<qoc::filter_type>(filter); }
									const qoc::buffer packed   = encode_layout(data, settings, {});
									const qd::packed_file file = value_of(qd::open(packed));
										for (const auto& info : file.chunks) { linked += info.settings.linked ? 1 : 0; }
										for (const unsigned threads : { 1u, 7u }) {
											EXPECT_EQ(value_of(qoc::decode(packed, threads)), data);
											const qoc::buffer part = value_of(qd::decode_range(file, 150'000, 1000, threads));
											EXPECT_TRUE(std::ranges::equal(part, qoc::data_view(data).subspan(150'000, 1000)));
										}
								}
						}
				}
		}
	EXPECT_GT(linked, 0u) << "no chunk uses earlier ones";
}

// A repeat farther than 16 MB needs a 4-byte distance.
TEST(encode, finds_a_repeat_farther_than_16_megabytes) {
	qoc::buffer data = noise((17u << 20) + 500);
	qd::append(data, qoc::buffer(data.begin(), data.begin() + 300'000));
	const qoc::buffer packed = value_of(qoc::encode(data, with_chunk(0, qoc::pack_mode::High)));
	EXPECT_LT(packed.size(), data.size() - 200'000);
	EXPECT_EQ(value_of(qoc::decode(packed)), data);
}

TEST(decode_range, refuses_places_outside_the_data) {
	const qoc::buffer packed   = value_of(qoc::encode(smooth_data(5000)));
	const qd::packed_file file = value_of(qd::open(packed));
	EXPECT_ERROR(qd::decode_range(file, 5001, 0), OutOfRange);
	EXPECT_ERROR(qd::decode_range(file, 10, 4991), OutOfRange);
	EXPECT_TRUE(value_of(qd::decode_range(file, 5000, 0)).empty());
}

// Every filter must be reversible, also on data full of bytes that look like processor instructions.
TEST(filters, are_reversible) {
	std::mt19937 random(5);
	constexpr qoc::byte_t codes[] = { 0xE8, 0xE9, 0x0F, 0x80, 0x8F, 0x48, 0x4F, 0x8B, 0x8D, 0x05, 0x3D, 0x00, 0xFF, 0x01, 0x94,
		0x97, 0x90, 0xB0, 0xF0 };
	const auto below			  = [&](const std::size_t n) { return static_cast<std::size_t>(random() % n); };
		for (int k = 0; k < 20'000; ++k) {
			qoc::buffer data(below(70));
				for (auto& b : data) { b = codes[below(std::size(codes))]; }
			const std::size_t unit		   = 3 + below(2);
			const qd::chunk_settings all[] = {
				{ .filter = qoc::filter_type::X86 },
				{ .filter = qoc::filter_type::Arm64 },
				{ .filter = qoc::filter_type::Delta, .step = 1 + below(9) },
				{ .unit = unit, .filter = qoc::filter_type::UnitByte, .phase = below(unit) },
				{ .unit = unit, .filter = qoc::filter_type::UnitByteStep, .step = 1 + below(9), .phase = below(unit) },
				{ .unit = 2, .filter = qoc::filter_type::Predict16, .step = 2 + 2 * below(3), .phase = below(2) },
				{ .filter = qoc::filter_type::Parts, .step = 1 + below(65'535), .phase = below(256) },
			};
				for (const auto& settings : all) {
					qoc::buffer room;
					const qoc::data_view changed = qd::filter_chunk(data, settings, room);
					qoc::buffer back(changed.begin(), changed.end());
					qd::undo_filter(back, settings);
					ASSERT_EQ(back, data) << to_string(settings.filter);
				}
		}
}

TEST(release_thread_memory, is_safe_at_any_moment) {
	const qoc::buffer data	 = smooth_data(100'000);
	const qoc::buffer packed = value_of(qoc::encode(data));
	qoc::release_thread_memory();
	EXPECT_EQ(value_of(qoc::decode(packed, 1)), data);
	EXPECT_FALSE(qd::thread_streams().distance2.empty());
	qoc::release_thread_memory();
	EXPECT_TRUE(qd::thread_streams().distance2.empty());
	EXPECT_EQ(value_of(qoc::decode(packed, 1)), data);
}

TEST(threads, pack_and_unpack_at_the_same_time) {
	std::vector<std::thread> threads;
	threads.reserve(4);
	std::atomic<int> good = 0;
		for (unsigned t = 0; t < 4; ++t) {
			threads.emplace_back([&, t] {
				const qoc::buffer data = noise(50'000 + t, t);
					for (int k = 0; k < 5; ++k) {
						const auto packed = qoc::encode(data, with_chunk(10'000, static_cast<qoc::pack_mode>(k % 4)));
						const auto back	  = packed ? qoc::decode(*packed, 2) : packed;
						good += back && *back == data ? 1 : 0;
					}
			});
		}
		for (std::thread& thread : threads) { thread.join(); }
	EXPECT_EQ(good, 20);
}
