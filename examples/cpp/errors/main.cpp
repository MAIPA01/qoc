// Errors are values: the code tells a program what to do, and the message tells a person what happened.
// Output:
// NotQoc: this is not a QOC file
// CannotOpen: cannot open: missing.qoc
// Damaged: the file is damaged: the checksum does not match
// a longer way: 5 bytes
#include <qoc/qoc.hpp>

#include <cstddef>
#include <iostream>
#include <string_view>

namespace {
	void show(const qoc::error& error) { std::cout << to_string(error.code) << ": " << error.message() << '\n'; }
} // namespace

int main() {
	constexpr std::string_view text = "hello";
	const qoc::buffer data(text.begin(), text.end());

		if (const auto back = qoc::decode(data); !back) { show(back.error()); }
		if (const auto archive = qoc::archive::open("missing.qoc"); !archive) { show(archive.error()); }

	auto packed = qoc::encode(data);
		if (!packed) { return 1; }
	packed->back() ^= 1u; // one changed bit is always noticed
		if (const auto back = qoc::decode(*packed); !back) { show(back.error()); }

	// the interface of std::expected: steps one after another, the first error ends them
	const auto size = qoc::encode(data).and_then(
										 [](const qoc::buffer& file) { return qoc::decode(file); }
	).transform([](const qoc::buffer& back) { return back.size(); });
	std::cout << "a longer way: " << size.value_or(0) << " bytes\n";
	return 0;
}
