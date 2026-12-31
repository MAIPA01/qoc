#include <qoc/config.hpp>
#include <qoc/qoc.hpp>

#include <mstd/enums.hpp>

#include <gtest/gtest.h>

#include <string_view>
#include <type_traits>

TEST(config, version_is_the_one_of_the_project) {
	EXPECT_STREQ(QOC_VERSION_STRING, QOC_PROJECT_VERSION);
	EXPECT_STREQ(QOC_VERSION, QOC_VERSION_STRING);
	EXPECT_EQ(QOC_VERSION_INT, (QOC_VERSION_MAJOR * 10'000) + (QOC_VERSION_MINOR * 100) + QOC_VERSION_PATCH);
	EXPECT_STRNE(QOC_LAST_UPDATE_DATE, "");
}

template<class Enum>
class enums : public testing::Test {};

using all_enums = testing::Types<qoc::error_code, qoc::filter_type, qoc::pack_mode>;
TYPED_TEST_SUITE(enums, all_enums);

// Every value between MinNum and MaxNum has a name of its own, and no other value has one.
TYPED_TEST(enums, have_names_from_the_first_value_to_the_last) {
	using value_type = std::underlying_type_t<TypeParam>;
		for (int i = 0; i < 256; ++i) {
			const auto value   = static_cast<TypeParam>(static_cast<value_type>(i));
			const bool defined = value >= TypeParam::MinNum && value <= TypeParam::MaxNum;
			EXPECT_EQ(to_string(value) != "UNKNOWN", defined) << i;
				for (int k = 0; defined && k < i; ++k) {
					EXPECT_NE(to_string(value), to_string(static_cast<TypeParam>(static_cast<value_type>(k))));
				}
		}
	EXPECT_EQ(mstd::enum_size<TypeParam>(),
	  static_cast<std::size_t>(TypeParam::MaxNum) - static_cast<std::size_t>(TypeParam::MinNum) + 1);
}

TEST(error, every_code_has_a_message) {
		for (const qoc::error_code code : mstd::enum_range<qoc::error_code>) {
			EXPECT_NE(qoc::get_error_message(code), "unknown error") << to_string(code);
		}
	EXPECT_EQ(qoc::get_error_message(static_cast<qoc::error_code>(0)), "unknown error");
}

TEST(error, message_tells_what_it_is_about) {
	const qoc::error with_file { qoc::error_code::CannotOpen, "a.txt" }, without { qoc::error_code::NotQoc };
	EXPECT_EQ(with_file.message(), "cannot open: a.txt");
	EXPECT_EQ(without.message(), "this is not a QOC file");
	EXPECT_EQ(without, without);
	EXPECT_FALSE(without == with_file);
}
