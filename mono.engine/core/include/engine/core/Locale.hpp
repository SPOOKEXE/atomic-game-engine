#pragma once

// Locale tags, and how a number, a count and a date are written in one.
//
// Everything here reads a table in `src/LocaleData.hpp` and nothing else: never
// the C locale, the C++ global locale or the operating system. Two machines
// formatting one value for one tag write the same bytes.
//
// A tag is the shape BCP 47 gives it, `language[-Script][-REGION][-variant]`,
// and it is untrusted wherever it comes from. `NormalizeLocale` is the one door:
// the other functions take what it returned and answer English for anything
// they do not know.
//
// @tier L0 · shared
// @since v0.27

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace engine::core {

	// The longest tag accepted or returned, in bytes. BCP 47 asks for at least
	// 35, which holds a language, a script, a region and two variants.
	inline constexpr size_t MAXIMUM_LOCALE_BYTES = 35;

	// Which form of a message a count takes. CLDR's six, in CLDR's order.
	enum class PluralCategory : uint8_t { Zero, One, Two, Few, Many, Other };

	// The category as a message spells it: `zero`, `one`, `two`, `few`, `many`
	// or `other`.
	std::string_view Describe(PluralCategory category);

	// How `FormatNumber` writes a value.
	enum class NumberStyle : uint8_t {
		// At most three decimals, trailing zeros dropped.
		Decimal,
		// Rounded to a whole number.
		Integer,
		// Multiplied by a hundred, whole, with the locale's percent sign.
		Percent,
	};

	// The canonical spelling of a tag, or an empty string for anything that is
	// not one.
	//
	// Accepts `fr-ca`, `fr_CA` and a POSIX `fr_CA.UTF-8@euro`, and answers
	// `fr-CA`. Retired language codes become their replacements (`iw` is `he`).
	// Extensions (`-u-nu-latn`) are dropped. `C`, `POSIX` and `und` name no
	// language and are refused.
	std::string NormalizeLocale(std::string_view tag);

	// The next tag to try when a translation is missing, or an empty string
	// after the last.
	//
	// Usually one subtag shorter. CLDR's own parents are kept where they differ:
	// `es-MX` goes to `es-419`, `pt-AO` to `pt-PT`, `en-AU` to `en-001`, and
	// Traditional Chinese never falls back to Simplified.
	//
	// @param locale A tag from `NormalizeLocale`.
	std::string LocaleParent(std::string_view locale);

	// Whether the locale's script runs right to left.
	bool LocaleIsRightToLeft(std::string_view locale);

	// The plural form `value` takes, judged on the digits `FormatNumber` writes
	// with `NumberStyle::Decimal`, so a message and its number cannot disagree.
	PluralCategory PluralCategoryOf(std::string_view locale, double value);

	// A number in the locale's digits, with its grouping and decimal marks.
	// Answers an empty string for an infinity or a NaN.
	std::string FormatNumber(std::string_view locale, double value, NumberStyle style = NumberStyle::Decimal);

	// The UTC day of a Unix time, all in numbers, in the order the locale writes
	// them: `4/5/2031`, `05/04/2031`, `2031/4/5`.
	std::string FormatDate(std::string_view locale, int64_t unixSeconds);
}
