// Packs measurements in memory with every mode. The modes differ in the time of packing and in the size.
// Output:
// 80000 bytes of measurements
// Fast: smaller than a half, comes back unchanged
// High: smaller than a half, comes back unchanged
// Max: smaller than a half, comes back unchanged
// Ultra: smaller than a half, comes back unchanged
#include <qoc/decode.hpp>
#include <qoc/encode.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

int main() {
	struct record {
		std::uint32_t time;
		std::uint16_t temperature, pressure;
	};

	std::vector<record> records(10'000);
		for (std::size_t i = 0; i < records.size(); ++i) {
			records[i] = { static_cast<std::uint32_t>(1000 * i), static_cast<std::uint16_t>(200 + i / 50 % 9),
				static_cast<std::uint16_t>(9800 + i % 7) };
		}
	// any data is only bytes for qoc
	const qoc::data_view data(reinterpret_cast<const qoc::byte_t*>(records.data()), records.size() * sizeof(record));
	std::cout << data.size() << " bytes of measurements\n";

		for (const qoc::pack_mode mode :
		  { qoc::pack_mode::Fast, qoc::pack_mode::High, qoc::pack_mode::Max, qoc::pack_mode::Ultra }) {
			qoc::encode_settings settings;
			settings.mode	  = mode;
			const auto packed = qoc::encode(data, settings);
				if (!packed) { return 1; }
			const auto back = qoc::decode(*packed);
				if (!back) { return 1; }
			std::cout << to_string(mode) << ": "
					  << (packed->size() < data.size() / 2 ? "smaller than a half" : "larger than a half") << ", "
					  << (back->size() == data.size() && std::memcmp(back->data(), data.data(), data.size()) == 0 ?
							 "comes back unchanged" :
							 "changed!")
					  << '\n';
		}
	return 0;
}
