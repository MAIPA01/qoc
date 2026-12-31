// libFuzzer target: any data with any settings comes back, whole and in parts.
#include <qoc/qoc.hpp>

#include <fuzzer/FuzzedDataProvider.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace {
	void require(const bool condition) {
			if (!condition) { std::abort(); }
	}
} // namespace

// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* const data, const std::size_t size) {
	FuzzedDataProvider input(data, size);
	qoc::pack_options options;
	qoc::encode_settings& settings = options.settings;
	settings.mode				   = static_cast<qoc::pack_mode>(input.ConsumeIntegralInRange<int>(0, 3));
	settings.unit				   = input.ConsumeIntegralInRange<std::size_t>(1, qoc::max_unit);
	settings.force_unit			   = input.ConsumeBool();
	settings.chunk				   = input.ConsumeBool() ? 0 : input.ConsumeIntegralInRange<std::size_t>(qoc::min_chunk, 5000);
	settings.threads			   = 1;
		switch (input.ConsumeIntegralInRange<int>(0, 4)) {
		case 0:	 settings.filter = qoc::filter_type::None; break;
		case 1:	 settings.filter = qoc::filter_type::X86; break;
		case 2:	 settings.filter = qoc::filter_type::Arm64; break;
		case 3:	 settings.filter = qoc::filter_type::Delta; break;
		default: break;
		}
	const auto repeats					= input.ConsumeIntegralInRange<std::size_t>(1, 20);
	const std::vector<std::uint8_t> one = input.ConsumeRemainingBytes<std::uint8_t>();
	qoc::buffer content;
		for (std::size_t i = 0; i < repeats; ++i) {
			content.insert(content.end(), one.begin() + static_cast<std::ptrdiff_t>(std::min(i, one.size())), one.end());
		}

	const auto packed = qoc::pack(content, options);
	require(packed.has_value());
	const auto back = qoc::decode(*packed, 1);
	require(back && *back == content);
	const auto archive = qoc::archive::open(*packed, {}, 1);
	require(archive.has_value());
	const std::size_t begin = content.size() / 3;
	qoc::buffer part(content.size() / 2);
	require(archive->read(archive->entries().front(), begin, part, 1).has_value());
	require(std::ranges::equal(part, qoc::data_view(content).subspan(begin, part.size())));
	return 0;
}
