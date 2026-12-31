#include <qoc/qoc.hpp>

int main() {
	const qoc::buffer data(5000, 1);
	qoc::pack_options options;
	options.password  = "a password";
	const auto packed = qoc::pack(data, options);
		if (!packed) { return 1; }
	const auto archive = qoc::archive::open(*packed, "a password");
		if (!archive) { return 2; }
	const auto back = archive->read(archive->entries().front());
	return back && *back == data ? 0 : 3;
}
