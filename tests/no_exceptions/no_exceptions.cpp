// The library without exceptions (-fno-exceptions): GoogleTest needs them, so it is a program without it. Errors are values,
// and the macros _QOC_TRY and _QOC_CATCH_ALL only carry exceptions of the standard library between threads.
#include <qoc/qoc.hpp>

#include <cstdlib>
#include <filesystem>
#include <system_error>

namespace {
	void require(const bool condition) {
			if (!condition) { std::abort(); }
	}
} // namespace

int main() {
	const qoc::buffer data(100'000, 7);
	const auto packed = qoc::encode(data);
	require(packed.has_value());
	const auto back = qoc::decode(*packed, 4);
	require(back.has_value() && *back == data);
	const auto wrong = qoc::decode(data);
	require(!wrong && wrong.error().code == qoc::error_code::NotQoc);

	const std::filesystem::path name = std::filesystem::temp_directory_path() / "qoc_no_exceptions.qoc";
	require(qoc::pack(std::filesystem::path(QOC_TESTS_DIR), name).has_value());
	{
		const auto archive = qoc::archive::open(name);
		require(archive.has_value() && archive->find("tests/data/format-1.qoc") != nullptr);
	}
	require(!qoc::archive::open("missing.qoc"));
	qoc::pack_options stopped;
	stopped.progress = [](auto, auto) { return false; };
	require(!qoc::pack(std::filesystem::path(QOC_TESTS_DIR), name, stopped));
	require(qoc::archive::open(name).has_value()); // the earlier result
	require(!qoc::pack(std::filesystem::path("missing"), name));
	std::error_code ignored;
	std::filesystem::remove(name, ignored);
	return 0;
}
