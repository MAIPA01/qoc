// libFuzzer target: any bytes as a packed file. They are either refused, or give the same data in every way of unpacking.
#include <qoc/qoc.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>

namespace {
	void require(const bool condition) {
			if (!condition) { std::abort(); }
	}
} // namespace

// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* const data, const std::size_t size) {
	qoc::buffer file { 'q', 'o', 'c', 0 };
	const std::span<const std::uint8_t> input(data, size);
		if (size < 12) { return 0; }
	file[3]						 = input[0] & 1; // data or a folder
	// a reasonable size: a header that promises terabytes only takes time
	const std::uint64_t promised = (input[1] | (input[2] << 8) | (input[3] << 16)) & 0xFFFFF;
	qoc::detail::put(file, promised, 8);
	qoc::detail::append(file, input.subspan(4));

	const auto unpacked = qoc::decode(file, 1);
	require(!unpacked || unpacked->size() == promised);
	const auto alone = qoc::unpack(file, {}, 1);
	require(!alone || (unpacked && *alone == *unpacked));
	const auto archive = qoc::archive::open(file, {}, 1);
		if (!archive) { return 0; }
		for (const qoc::archive_entry& entry : archive->entries()) {
			const auto content = archive->read(entry, 2);
			auto reader		   = archive->reader(entry, 1);
			require(reader.has_value());
			qoc::buffer pieces(static_cast<std::size_t>(entry.size));
			const auto count = reader->read(pieces);
			require(count.has_value() == content.has_value());
				if (!unpacked || !content) { continue; }
			require(*count == content->size() && pieces == *content);
			require(std::ranges::equal(*content,
			  qoc::data_view(*unpacked).subspan(static_cast<std::size_t>(entry.start), content->size())));
		}
	return 0;
}
