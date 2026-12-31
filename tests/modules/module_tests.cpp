// The library through import qoc; - every name of the API is exported.
#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <utility>

import qoc;

TEST(module, packs_and_unpacks) {
	qoc::pack_options options;
	options.settings.mode		= qoc::pack_mode::High;
	const std::string_view text = "the quick brown fox";
	const qoc::buffer data(text.begin(), text.end());
	const qoc::expected<qoc::buffer> packed = qoc::pack(data, options);
	ASSERT_TRUE(packed.has_value());
	const auto back = qoc::decode(*packed);
	ASSERT_TRUE(back.has_value());
	EXPECT_TRUE(*back == data);

	const qoc::expected<qoc::archive> archive = qoc::archive::open(*packed);
	ASSERT_TRUE(archive.has_value());
	const qoc::archive_entry& entry = archive->entries().front();
	EXPECT_EQ(entry.size, data.size());
	EXPECT_TRUE(archive->read(entry).value() == data);
}

TEST(module, gives_errors) {
	const auto result = qoc::decode({});
	ASSERT_FALSE(result.has_value());
	const qoc::error& error = result.error();
	EXPECT_EQ(error.code, qoc::error_code::NotQoc);
	EXPECT_EQ(error.message(), qoc::get_error_message(error.code));
	EXPECT_EQ(to_string(error.code), "NotQoc");
	EXPECT_EQ(to_string(qoc::filter_type::Parts), "Parts");
	qoc::release_thread_memory();
}
