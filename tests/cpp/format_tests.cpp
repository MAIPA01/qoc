// The format is frozen: files packed by the first version have to be readable forever. data/format-1.qoc was packed once,
// on 30 December 2026, and must never be replaced. It holds the data below, with every filter and every mode.
#include "test_helpers.hpp"

#include <array>

using namespace qoc_tests;

namespace {
	qoc::buffer frozen_data() {
		std::mt19937 random(2026);
		qoc::buffer data;
			for (int kind = 0; kind < 8; ++kind) {
					for (std::size_t i = 0; i < std::size_t { 4 } * 4800; ++i) {
						const std::size_t n = data.size(), k = i % 4800;
							if (n > 6000 && k % 1600 > 1200) { data.push_back(data[n - 5003]); } // distant repeats
							else if (n > 90 && k % 800 > 500) {
								data.push_back(static_cast<qoc::byte_t>(data[n - 60] + random() % 5));
							} // small differences
							else if (k % 5 == 0 && kind == 1) { data.push_back(0xE8); } // jumps of x86
							else if (k % 4 == 3 && kind == 6) { data.push_back(0x94); } // jumps of ARM
							else { data.push_back(static_cast<qoc::byte_t>(k % 3 != 0 ? k / 7 : random() % 20)); }
					}
			}
		return data;
	}
} // namespace

TEST(format, file_of_the_first_version_is_readable) {
	const qoc::buffer packed = read_file(fs::path(QOC_TESTS_DIR) / "data" / "format-1.qoc");
	EXPECT_EQ(qoc::format_version, 1);
	EXPECT_EQ(value_of(qoc::decode(packed)), frozen_data());

	std::array<bool, 8> filters {};
	bool linked				   = false;
	const qd::packed_file file = value_of(qd::open(packed));
		for (const auto& chunk : file.chunks) {
			filters[static_cast<std::size_t>(chunk.settings.filter)] = true;
			linked													 = linked || chunk.settings.linked;
		}
	EXPECT_TRUE(std::ranges::all_of(filters, [](const bool used) { return used; })) << "a filter is missing in the file";
	EXPECT_TRUE(linked);
}

#if defined(__linux__) && defined(__x86_64__)
// On one system, because the costs of blocks are counted with logarithms, whose last bits may differ elsewhere.
// The encoder may get better, but the file it makes today must not change by accident. If this fails after a change of the
// encoder that was meant to change files, write the new sums here.
TEST(format, packed_files_do_not_change_by_accident) {
	const qoc::buffer data = frozen_data();
	const std::array<std::uint32_t, 4> sums { 4'009'710'430u, 4'186'064'138u, 2'521'462'937u, 3'324'967'510u };
		for (std::size_t mode = 0; mode < sums.size(); ++mode) {
			qoc::encode_settings settings;
			settings.mode = static_cast<qoc::pack_mode>(mode);
			EXPECT_EQ(qd::checksum(value_of(qoc::encode(data, settings))), sums[mode]) << to_string(settings.mode);
		}
}
#endif
