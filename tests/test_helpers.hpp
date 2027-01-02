// Shared by the tests of the library for C++.
#pragma once
#ifndef _QOC_TEST_HELPERS_HPP_
#define _QOC_TEST_HELPERS_HPP_

#include <qoc/qoc.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>

namespace qoc_tests {
	namespace fs = std::filesystem;
	namespace qd = qoc::detail;

	/// @brief The value of a result; the test fails with the message of the error when there is none.
	template<class T>
	T value_of(qoc::expected<T> result) {
			if (result) {
					if constexpr (std::is_void_v<T>) { return; }
					else { return std::move(*result); }
			}
		ADD_FAILURE() << result.error().message();
			if constexpr (std::is_default_constructible_v<T>) { return T {}; }
			else if constexpr (!std::is_void_v<T>) { throw std::runtime_error(result.error().message()); }
	}

	/// @brief The code of an error, MinNum of nothing when the function succeeded.
	template<class T>
	std::string_view code_of(const qoc::expected<T>& result) {
		return result ? std::string_view("no error") : to_string(result.error().code);
	}

/// @brief The function has to fail with this code.
#define EXPECT_ERROR(expression, code_name) EXPECT_EQ(qoc_tests::code_of(expression), #code_name)

	inline qoc::buffer bytes_of(const std::string_view text) { return { text.begin(), text.end() }; }

	inline qoc::buffer read_file(const fs::path& name) {
		std::ifstream file(name, std::ios::binary);
		EXPECT_TRUE(file.is_open()) << name;
		return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
	}

	inline void save_file(const fs::path& name, const qoc::data_view data) { value_of(qd::write_file(name, data)); }

	/// @brief Data that packs neither perfectly nor badly.
	inline qoc::buffer smooth_data(const std::size_t size) {
		qoc::buffer data(size);
			for (std::size_t i = 0; i < size; ++i) { data[i] = static_cast<qoc::byte_t>(i * i / 900); }
		return data;
	}

	inline qoc::buffer noise(const std::size_t size, const unsigned seed = 1) {
		std::mt19937 random(seed);
		qoc::buffer data(size);
		std::ranges::generate(data, [&] { return static_cast<qoc::byte_t>(random()); });
		return data;
	}

	/// @brief Packs data from memory with the settings that a user cannot give: where the files of a folder start.
	inline qoc::buffer encode_layout(const qoc::data_view data, const qoc::encode_settings& settings,
	  const qd::data_layout& layout) {
		qoc::buffer out;
		const auto get = [&](const std::uint64_t place, const std::size_t size) {
			return qoc::expected<qoc::data_view>(data.subspan(static_cast<std::size_t>(place), size));
		};
		const auto write = [&](const qoc::data_view part) {
			qd::append(out, part);
			return qoc::expected<void>();
		};
		value_of(qd::encode_blocks(data.size(), get, settings, layout, write));
		return out;
	}

	/// @brief A test with an empty folder on the disk, removed in the end. Its name has letters outside ASCII on purpose.
	class disk_test : public testing::Test {
	protected:
		disk_test() {
			const testing::TestInfo* const test = testing::UnitTest::GetInstance()->current_test_info();
			std::string name					= std::string("qoc_") + test->test_suite_name() + "_" + test->name() + "_źdźbło";
			std::ranges::replace(name, '/', '_');
			name += std::to_string(std::random_device {}());
			base = fs::temp_directory_path() / qoc::to_path(name);
			fs::create_directories(base);
		}

		~disk_test() override {
			std::error_code ignored;
			fs::remove_all(base, ignored);
		}

		fs::path base; // NOLINT(*-non-private-member-variables-in-classes)
	};
} // namespace qoc_tests

#endif // _QOC_TEST_HELPERS_HPP_
