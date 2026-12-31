#include <vector> // operators of std::vector (qoc::buffer) do not come with the module

import qoc;

int main() {
	const qoc::buffer data(5000, 1);
	const auto packed = qoc::encode(data);
		if (!packed) { return 1; }
	const auto back = qoc::decode(*packed);
	return back && *back == data ? 0 : 2;
}
