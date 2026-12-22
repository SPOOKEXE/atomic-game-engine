#include <engine/core/Locale.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.core.locale")

using namespace engine::core;

TEST_CASE("a locale tag is normalised or refused", "[core][locale]") {
	CHECK(NormalizeLocale("fr-ca") == "fr-CA");
	CHECK(NormalizeLocale("fr_CA.UTF-8@euro") == "fr-CA");
	CHECK(NormalizeLocale("ZH_hant_tw") == "zh-Hant-TW");
	CHECK(NormalizeLocale("es-419") == "es-419");
	CHECK(NormalizeLocale("de-1996") == "de-1996");
	CHECK(NormalizeLocale("iw") == "he");
	CHECK(NormalizeLocale("ar-u-nu-latn") == "ar");

	for (const std::string_view refused :
		 {"",
		  "C",
		  "POSIX",
		  "und",
		  "e",
		  "english",
		  "en-",
		  "en--US",
		  "-en",
		  "en-US-GB",
		  "en-US-Latn",
		  "en US",
		  "fr\n",
		  "fr-\xC3\xA9t",
		  "../en",
		  "en-123456789"}) {
		INFO(refused);
		CHECK(NormalizeLocale(refused).empty());
	}
	CHECK(NormalizeLocale("en-" + std::string(200, 'a')).empty());
	CHECK(NormalizeLocale("en-Latn-US-variant1-variant2-variant3").empty());
}

TEST_CASE("a locale falls back to readers of the same text", "[core][locale]") {
	const auto chain = [](std::string locale) {
		std::string out = locale;
		while (!(locale = LocaleParent(locale)).empty())
			out += " " + locale;
		return out;
	};
	CHECK(chain("fr-CA") == "fr-CA fr");
	CHECK(chain("es-MX") == "es-MX es-419 es");
	CHECK(chain("en-AU") == "en-AU en-001 en");
	CHECK(chain("pt-AO") == "pt-AO pt-PT pt");
	CHECK(chain("zh-CN") == "zh-CN zh-Hans zh");
	CHECK(chain("zh-TW") == "zh-TW zh-Hant");
	CHECK(chain("sr-Latn-RS") == "sr-Latn-RS sr-Latn");
	CHECK(chain("nb") == "nb no");

	CHECK(LocaleIsRightToLeft("ar-EG"));
	CHECK(LocaleIsRightToLeft("he"));
	CHECK(LocaleIsRightToLeft("az-Arab"));
	CHECK_FALSE(LocaleIsRightToLeft("ku-Latn"));
	CHECK_FALSE(LocaleIsRightToLeft("en"));
}

TEST_CASE("every plural rule picks the form CLDR does", "[core][locale]") {
	// One column per count. `z 1 2 f m -` are zero, one, two, few, many, other,
	// as ICU 78 answers them.
	constexpr std::array COUNTS{0.0,   1.0,	  2.0,	   3.0,			4.0,  5.0,	6.0,  11.0,
								12.0,  14.0,  20.0,	   21.0,		22.0, 25.0, 71.0, 100.0,
								101.0, 103.0, 1'000.0, 1'000'000.0, 0.1,  0.6,	1.5,  2.4};
	struct Expected {
		std::string_view Locale;
		std::string_view Forms;
	};
	constexpr auto EXPECTED = std::to_array<Expected>({
		{"en", "-1----------------------"},	 {"ja", "------------------------"},
		{"ak", "11----------------------"},	 {"hi", "11------------------11--"},
		{"hy", "11------------------111-"},	 {"fr", "11-----------------m111-"},
		{"es", "-1-----------------m----"},	 {"da", "-1------------------111-"},
		{"is", "-1---------1--1-1---1---"},	 {"fil", "1111-1-11-11111111111-1-"},
		{"si", "11------------------1---"},	 {"ar", "z12ffffmmmmmmmm--f------"},
		{"he", "-12-----------------11--"},	 {"se", "-12---------------------"},
		{"ru", "m1fffmmmmmm1fm1m1fmm----"},	 {"sr", "-1fff------1f-1-1f--1--f"},
		{"pl", "m1fffmmmmmmmfmmmmfmm----"},	 {"cs", "-1fff---------------mmmm"},
		{"sl", "-12ff-----------1f--ffff"},	 {"hsb", "-12ff-----------1f--1--f"},
		{"lt", "-1fffff----1ff1-1f--mmmm"},	 {"lv", "z1-----zzzz1--1z1-zz1---"},
		{"ro", "f1ffffffff------ff--ffff"},	 {"ga", "-12ffff-----------------"},
		{"gd", "-12ffff12f--------------"},	 {"gv", "f12----12-f12-1f1-ffmmmm"},
		{"br", "-12ff------12---1f-m----"},	 {"cy", "z12f--m-----------------"},
		{"kw", "z12f-------m2---mf2-----"},	 {"mt", "f12ffffmmm-------f------"},
		{"shi", "11fffff-------------11--"}, {"tzm", "11-----11111111---------"},
		{"lag", "z1------------------111-"}, {"ksh", "z1----------------------"},
	});
	for (const Expected &row : EXPECTED) {
		REQUIRE(row.Forms.size() == COUNTS.size());
		std::string forms;
		for (const double count : COUNTS)
			forms += std::string_view("z12fm-")[static_cast<size_t>(PluralCategoryOf(row.Locale, count))];
		INFO(row.Locale);
		CHECK(forms == row.Forms);
	}

	// A region inherits its language and an unknown language reads as English.
	CHECK(PluralCategoryOf("ru-UA", 3.0) == PluralCategory::Few);
	CHECK(PluralCategoryOf("xx", 1.0) == PluralCategory::One);
	// The category follows the written digits: 1.0001 is written `1`.
	CHECK(PluralCategoryOf("en", 1.0001) == PluralCategory::One);
	CHECK(PluralCategoryOf("en", std::numeric_limits<double>::infinity()) == PluralCategory::Other);
	CHECK(Describe(PluralCategory::Few) == "few");
}

TEST_CASE("numbers and dates are written the locale's way", "[core][locale]") {
	CHECK(FormatNumber("en", 1234567.891) == "1,234,567.891");
	CHECK(FormatNumber("de", 1234567.891) == "1.234.567,891");
	CHECK(FormatNumber("de-CH", 1234.5) == "1'234.5");
	CHECK(
		FormatNumber("fr", 1234.5) == "1\xE2\x80\xAF"
									  "234,5"
	);
	CHECK(FormatNumber("hi", 12345678.0) == "1,23,45,678");
	// Spanish and Polish leave four digits ungrouped.
	CHECK(FormatNumber("es", 1234.0) == "1234");
	CHECK(FormatNumber("es", 12345.0) == "12.345");
	CHECK(FormatNumber("es-MX", 1234.0) == "1,234");
	CHECK(FormatNumber("ar-EG", -12.5) == "\xD8\x9C-\xD9\xA1\xD9\xA2\xD9\xAB\xD9\xA5");
	CHECK(
		FormatNumber("sv", -5.0) == "\xE2\x88\x92"
									"5"
	);
	CHECK(FormatNumber("en", 0.1256) == "0.126");
	CHECK(FormatNumber("en", -0.0001) == "0");
	CHECK(FormatNumber("en", 1e15) == "1,000,000,000,000,000");
	CHECK(FormatNumber("en", 2.5, NumberStyle::Integer) == "2");
	CHECK(FormatNumber("en", 0.5, NumberStyle::Percent) == "50%");
	CHECK(FormatNumber("de", 0.5, NumberStyle::Percent) == "50\xC2\xA0%");
	CHECK(FormatNumber("tr", 0.5, NumberStyle::Percent) == "%50");
	CHECK(FormatNumber("en", std::numeric_limits<double>::quiet_NaN()).empty());
	CHECK_FALSE(FormatNumber("en", std::numeric_limits<double>::max()).empty());

	// 2031-04-05T00:00:00Z.
	constexpr int64_t DAY = 1'933'113'600;
	CHECK(FormatDate("en", DAY) == "4/5/2031");
	CHECK(FormatDate("en-GB", DAY) == "05/04/2031");
	CHECK(FormatDate("de", DAY + 86'399) == "5.4.2031");
	CHECK(FormatDate("ja", DAY) == "2031/4/5");
	CHECK(FormatDate("sv", DAY) == "2031-04-05");
	CHECK(FormatDate("en", 0) == "1/1/1970");
	CHECK(FormatDate("en", -1) == "12/31/1969");
	// A leap day, and the widest input there is.
	CHECK(FormatDate("en", 951'782'400) == "2/29/2000");
	CHECK_FALSE(FormatDate("en", std::numeric_limits<int64_t>::min()).empty());
}
