#include "LocaleData.hpp"

#include <engine/core/Locale.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <utility>
#include <vector>

namespace engine::core {
	namespace {
		using namespace localedata;

		bool Alpha(char character) {
			return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
		}

		bool Digit(char character) {
			return character >= '0' && character <= '9';
		}

		char Lower(char character) {
			return character >= 'A' && character <= 'Z' ? static_cast<char>(character + 32) : character;
		}

		char Upper(char character) {
			return character >= 'a' && character <= 'z' ? static_cast<char>(character - 32) : character;
		}

		template <class Test> bool All(std::string_view text, Test test) {
			return std::all_of(text.begin(), text.end(), test);
		}

		// Whether a space separated list holds one word.
		bool Holds(std::string_view list, std::string_view word) {
			if (word.empty()) return false;
			for (size_t at = list.find(word); at != std::string_view::npos; at = list.find(word, at + 1)) {
				const size_t end = at + word.size();
				if ((at == 0 || list[at - 1] == ' ') && (end == list.size() || list[end] == ' ')) return true;
			}
			return false;
		}

		// Words of a table's lists against the row each is in, sorted once.
		template <class Row> using Index = std::vector<std::pair<std::string_view, const Row *>>;

		template <class Row, size_t Size>
		Index<Row> BuildIndex(const std::array<Row, Size> &rows, std::string_view Row::*list) {
			Index<Row> index;
			for (const Row &row : rows) {
				std::string_view words = row.*list;
				while (!words.empty()) {
					const size_t space = words.find(' ');
					index.emplace_back(words.substr(0, space), &row);
					words = space == std::string_view::npos ? std::string_view{} : words.substr(space + 1);
				}
			}
			std::sort(index.begin(), index.end(), [](const auto &left, const auto &right) {
				return left.first < right.first;
			});
			return index;
		}

		template <class Row> const Row *Find(const Index<Row> &index, std::string_view word) {
			const auto found = std::lower_bound(
				index.begin(), index.end(), word, [](const auto &entry, std::string_view key) {
					return entry.first < key;
				}
			);
			return found != index.end() && found->first == word ? found->second : nullptr;
		}

		struct TagParts {
			std::string_view Language;
			std::string_view Script;
			std::string_view Region;
		};

		// The subtags of a canonical tag.
		TagParts Split(std::string_view locale) {
			TagParts parts;
			size_t dash = locale.find('-');
			parts.Language = locale.substr(0, dash);
			while (dash != std::string_view::npos) {
				const size_t begin = dash + 1;
				dash = locale.find('-', begin);
				const std::string_view part = locale.substr(begin, dash - begin);
				if (part.size() == 4 && Alpha(part[0])) parts.Script = part;
				if (part.size() == 2 || (part.size() == 3 && Digit(part[0]))) parts.Region = part;
			}
			return parts;
		}

		const FormatRow &FormatOf(std::string_view locale) {
			static const Index<FormatRow> index = BuildIndex(FORMATS, &FormatRow::Locales);
			const TagParts parts = Split(locale);
			if (!parts.Region.empty() && parts.Language.size() + parts.Region.size() < 12) {
				std::array<char, 12> key{};
				char *end = std::copy(parts.Language.begin(), parts.Language.end(), key.begin());
				*end++ = '-';
				end = std::copy(parts.Region.begin(), parts.Region.end(), end);
				if (const FormatRow *row =
						Find(index, std::string_view(key.data(), static_cast<size_t>(end - key.data()))))
					return *row;
			}
			if (const FormatRow *row = Find(index, parts.Language)) return *row;
			static const FormatRow &english = *Find(index, "en");
			return english;
		}

		PluralRule RuleOf(std::string_view locale) {
			static const Index<PluralRow> index = BuildIndex(PLURALS, &PluralRow::Languages);
			const PluralRow *row = Find(index, Split(locale).Language);
			return row == nullptr ? PluralRule::One : row->Rule;
		}

		// A magnitude as decimal digits, split at the point.
		struct Digits {
			std::array<char, 400> Buffer;
			std::string_view Whole;
			std::string_view Fraction;
			bool Negative = false;
		};

		// Rounds to `decimals` places, half to even on the exact binary value.
		bool Write(double value, int decimals, Digits &out) {
			if (!std::isfinite(value)) return false;
			out.Negative = value < 0.0;
			const auto result = std::to_chars(
				out.Buffer.data(),
				out.Buffer.data() + out.Buffer.size(),
				std::abs(value),
				std::chars_format::fixed,
				decimals
			);
			if (result.ec != std::errc{}) return false;
			const std::string_view text(
				out.Buffer.data(), static_cast<size_t>(result.ptr - out.Buffer.data())
			);
			const size_t point = text.find('.');
			out.Whole = text.substr(0, point);
			out.Fraction = point == std::string_view::npos ? std::string_view{} : text.substr(point + 1);
			while (out.Fraction.ends_with('0'))
				out.Fraction.remove_suffix(1);
			if (out.Whole == "0" && out.Fraction.empty()) out.Negative = false;
			return true;
		}

		void AppendScalar(std::string &out, char32_t scalar) {
			if (scalar < 0x80) {
				out += static_cast<char>(scalar);
			} else if (scalar < 0x800) {
				out += static_cast<char>(0xC0 | (scalar >> 6));
				out += static_cast<char>(0x80 | (scalar & 0x3F));
			} else {
				out += static_cast<char>(0xE0 | (scalar >> 12));
				out += static_cast<char>(0x80 | ((scalar >> 6) & 0x3F));
				out += static_cast<char>(0x80 | (scalar & 0x3F));
			}
		}

		void AppendDigit(std::string &out, const FormatRow &format, char digit) {
			AppendScalar(out, format.ZeroDigit + static_cast<char32_t>(digit - '0'));
		}

		void AppendCounter(std::string &out, const FormatRow &format, int64_t value, int width) {
			if (value < 0) out += '-';
			std::array<char, 24> buffer{};
			const uint64_t magnitude =
				value < 0 ? uint64_t{0} - static_cast<uint64_t>(value) : static_cast<uint64_t>(value);
			const auto end = std::to_chars(buffer.data(), buffer.data() + buffer.size(), magnitude).ptr;
			for (auto length = static_cast<int>(end - buffer.data()); length < width; length++)
				AppendDigit(out, format, '0');
			for (const char *at = buffer.data(); at != end; at++)
				AppendDigit(out, format, *at);
		}
	}

	std::string_view Describe(PluralCategory category) {
		switch (category) {
		case PluralCategory::Zero:
			return "zero";
		case PluralCategory::One:
			return "one";
		case PluralCategory::Two:
			return "two";
		case PluralCategory::Few:
			return "few";
		case PluralCategory::Many:
			return "many";
		case PluralCategory::Other:
			return "other";
		}
		return "other";
	}

	std::string NormalizeLocale(std::string_view tag) {
		// A POSIX name carries its encoding and modifier after these.
		tag = tag.substr(0, tag.find_first_of(".@"));
		if (tag.empty() || tag.size() > MAXIMUM_LOCALE_BYTES) return {};

		std::string out;
		out.reserve(tag.size() + 1);
		// Which subtag may come next: script, region or variant.
		int stage = 0;
		for (size_t begin = 0; begin <= tag.size();) {
			const size_t end = std::min(tag.find_first_of("-_", begin), tag.size());
			const std::string_view part = tag.substr(begin, end - begin);
			begin = end + 1;

			if (out.empty()) {
				if (part.size() < 2 || part.size() > 3 || !All(part, Alpha)) return {};
				for (const char character : part)
					out += Lower(character);
				for (const auto &[retired, replacement] : RETIRED_LANGUAGES)
					if (out == retired) out = replacement;
				if (out == "und") return {};
				continue;
			}
			// An extension starts here and says nothing this module reads.
			if (part.size() == 1 && (Alpha(part[0]) || Digit(part[0]))) break;

			out += '-';
			if (stage < 1 && part.size() == 4 && All(part, Alpha)) {
				out += Upper(part[0]);
				for (const char character : part.substr(1))
					out += Lower(character);
				stage = 1;
			} else if (stage < 2 &&
					   ((part.size() == 2 && All(part, Alpha)) || (part.size() == 3 && All(part, Digit)))) {
				for (const char character : part)
					out += Upper(character);
				stage = 2;
			} else if (part.size() <= 8 && (part.size() >= 5 || (part.size() == 4 && Digit(part[0]))) &&
					   All(part, [](char character) { return Alpha(character) || Digit(character); })) {
				for (const char character : part)
					out += Lower(character);
				stage = 2;
			} else {
				return {};
			}
		}
		return out.size() <= MAXIMUM_LOCALE_BYTES ? out : std::string{};
	}

	std::string LocaleParent(std::string_view locale) {
		for (const ParentRow &row : PARENTS)
			if (Holds(row.Locales, locale)) return std::string(row.Parent);
		if (Holds(SEPARATE_SCRIPTS, locale)) return {};
		const size_t dash = locale.rfind('-');
		return dash == std::string_view::npos ? std::string{} : std::string(locale.substr(0, dash));
	}

	bool LocaleIsRightToLeft(std::string_view locale) {
		const TagParts parts = Split(locale);
		return parts.Script.empty() ? Holds(RIGHT_TO_LEFT_LANGUAGES, parts.Language)
									: Holds(RIGHT_TO_LEFT_SCRIPTS, parts.Script);
	}

	PluralCategory PluralCategoryOf(std::string_view locale, double value) {
		using enum PluralCategory;
		const PluralRule rule = RuleOf(locale);
		Digits digits;
		if (rule == PluralRule::None || !Write(value, 3, digits)) return Other;

		// CLDR's operands. `i` and `f` keep their last digits only where the
		// rules look no further: a modulus of a million, or a magnitude compared
		// with something small.
		uint64_t i = 0;
		for (const char digit : digits.Whole)
			i = i >= 1'000'000'000'000u ? i % 1'000'000u * 10 + 1'000'000'000'000u + uint64_t(digit - '0')
										: i * 10 + uint64_t(digit - '0');
		uint64_t f = 0;
		for (const char digit : digits.Fraction)
			f = f * 10 + uint64_t(digit - '0');
		const bool whole = digits.Fraction.empty();
		const uint64_t i10 = i % 10, i100 = i % 100, f10 = f % 10, f100 = f % 100;
		// `n is X` holds only for a whole number.
		const auto n = [&](uint64_t wanted) { return whole && i == wanted; };
		const auto within = [](uint64_t operand, uint64_t low, uint64_t high) {
			return operand >= low && operand <= high;
		};
		const bool millions = whole && i != 0 && i % 1'000'000 == 0;

		switch (rule) {
		case PluralRule::None:
			return Other;
		case PluralRule::One:
			return n(1) ? One : Other;
		case PluralRule::ZeroOrOne:
			return n(0) || n(1) ? One : Other;
		case PluralRule::UnderOne:
			return i == 0 || n(1) ? One : Other;
		case PluralRule::UnderTwo:
			return i <= 1 ? One : Other;
		case PluralRule::French:
			return i <= 1 ? One : millions ? Many : Other;
		case PluralRule::Spanish:
			return n(1) ? One : millions ? Many : Other;
		case PluralRule::Danish:
			return n(1) || (!whole && i <= 1) ? One : Other;
		case PluralRule::Icelandic:
			return (whole && i10 == 1 && i100 != 11) || (f10 == 1 && f100 != 11) ? One : Other;
		case PluralRule::Filipino: {
			const uint64_t last = whole ? i10 : f10;
			return (whole && within(i, 1, 3)) || (last != 4 && last != 6 && last != 9) ? One : Other;
		}
		case PluralRule::Sinhala:
			return n(0) || n(1) || (i == 0 && f == 1) ? One : Other;
		case PluralRule::Arabic:
			if (!whole) return Other;
			if (i <= 2) return i == 0 ? Zero : i == 1 ? One : Two;
			return within(i100, 3, 10) ? Few : within(i100, 11, 99) ? Many : Other;
		case PluralRule::Hebrew:
			return n(1) || (i == 0 && !whole) ? One : n(2) ? Two : Other;
		case PluralRule::Dual:
			return n(1) ? One : n(2) ? Two : Other;
		case PluralRule::Russian:
			if (!whole) return Other;
			if (i10 == 1 && i100 != 11) return One;
			return within(i10, 2, 4) && !within(i100, 12, 14) ? Few : Many;
		case PluralRule::Serbian:
			if ((whole && i10 == 1 && i100 != 11) || (f10 == 1 && f100 != 11)) return One;
			return (whole && within(i10, 2, 4) && !within(i100, 12, 14)) ||
						   (within(f10, 2, 4) && !within(f100, 12, 14))
					   ? Few
					   : Other;
		case PluralRule::Polish:
			if (!whole) return Other;
			if (i == 1) return One;
			return within(i10, 2, 4) && !within(i100, 12, 14) ? Few : Many;
		case PluralRule::Czech:
			if (!whole) return Many;
			return i == 1 ? One : within(i, 2, 4) ? Few : Other;
		case PluralRule::Slovene:
			if (!whole) return Few;
			return i100 == 1 ? One : i100 == 2 ? Two : within(i100, 3, 4) ? Few : Other;
		case PluralRule::Sorbian: {
			const uint64_t last = whole ? i100 : f100;
			return last == 1 ? One : last == 2 ? Two : within(last, 3, 4) ? Few : Other;
		}
		case PluralRule::Lithuanian:
			if (!whole) return Many;
			if (within(i100, 11, 19) || i10 == 0) return Other;
			return i10 == 1 ? One : Few;
		case PluralRule::Latvian:
			if (whole && (i10 == 0 || within(i100, 11, 19))) return Zero;
			if (digits.Fraction.size() == 2 && within(f100, 11, 19)) return Zero;
			return (whole && i10 == 1) || (f10 == 1 && !(digits.Fraction.size() == 2 && f100 == 11)) ? One
																									 : Other;
		case PluralRule::Romanian:
			return n(1) ? One : !whole || i == 0 || within(i100, 1, 19) ? Few : Other;
		case PluralRule::Irish:
			if (!whole) return Other;
			return i == 1 ? One : i == 2 ? Two : within(i, 3, 6) ? Few : within(i, 7, 10) ? Many : Other;
		case PluralRule::Gaelic:
			if (!whole) return Other;
			if (i == 1 || i == 11) return One;
			if (i == 2 || i == 12) return Two;
			return within(i, 3, 10) || within(i, 13, 19) ? Few : Other;
		case PluralRule::Manx:
			if (!whole) return Many;
			return i10 == 1 ? One : i10 == 2 ? Two : i100 % 20 == 0 ? Few : Other;
		case PluralRule::Breton:
			if (!whole) return Other;
			if (i10 == 1 && i100 != 11 && i100 != 71 && i100 != 91) return One;
			if (i10 == 2 && i100 != 12 && i100 != 72 && i100 != 92) return Two;
			if ((i10 == 3 || i10 == 4 || i10 == 9) && !within(i100, 10, 19) && !within(i100, 70, 79) &&
				!within(i100, 90, 99))
				return Few;
			return millions ? Many : Other;
		case PluralRule::Welsh:
			if (!whole) return Other;
			return i == 0 ? Zero : i == 1 ? One : i == 2 ? Two : i == 3 ? Few : i == 6 ? Many : Other;
		case PluralRule::Cornish: {
			if (!whole) return Other;
			if (i <= 1) return i == 0 ? Zero : One;
			const uint64_t twenties = i100 % 20;
			const uint64_t hundredThousands = i % 100'000;
			if (twenties == 2 ||
				(i % 1'000 == 0 && (within(hundredThousands, 1'000, 20'000) || hundredThousands == 40'000 ||
									hundredThousands == 60'000 || hundredThousands == 80'000)) ||
				i % 1'000'000 == 100'000)
				return Two;
			return twenties == 3 ? Few : twenties == 1 ? Many : Other;
		}
		case PluralRule::Maltese:
			if (!whole) return Other;
			if (i == 1) return One;
			if (i == 2) return Two;
			return i == 0 || within(i100, 3, 10) ? Few : within(i100, 11, 19) ? Many : Other;
		case PluralRule::Tachelhit:
			return i == 0 || n(1) ? One : whole && within(i, 2, 10) ? Few : Other;
		case PluralRule::Tamazight:
			return whole && (i <= 1 || within(i, 11, 99)) ? One : Other;
		case PluralRule::Langi:
			return n(0) ? Zero : i <= 1 ? One : Other;
		case PluralRule::Colognian:
			return n(0) ? Zero : n(1) ? One : Other;
		}
		return Other;
	}

	std::string FormatNumber(std::string_view locale, double value, NumberStyle style) {
		Digits digits;
		if (!Write(
				style == NumberStyle::Percent ? value * 100.0 : value,
				style == NumberStyle::Decimal ? 3 : 0,
				digits
			))
			return {};

		const FormatRow &format = FormatOf(locale);
		const std::string_view percent =
			format.ZeroDigit == 0x0660 || format.ZeroDigit == 0x06F0 ? "\xD9\xAA" : "%";
		std::string out;
		if (digits.Negative) {
			// A direction mark keeps the sign on the number's left inside
			// right-to-left text: ALM for Arabic-Indic digits, LRM for the rest.
			if (LocaleIsRightToLeft(locale)) out += format.ZeroDigit == 0x0660 ? "\xD8\x9C" : "\xE2\x80\x8E";
			out += format.TrueMinus ? "\xE2\x88\x92" : "-";
		}
		if (style == NumberStyle::Percent &&
			(format.Percent == PercentStyle::Before || format.Percent == PercentStyle::BeforeSpaced)) {
			out += percent;
			if (format.Percent == PercentStyle::BeforeSpaced) out += "\xC2\xA0";
		}

		const size_t count = digits.Whole.size();
		const bool grouped = count >= (format.LongGroupsOnly ? 5u : 4u);
		for (size_t index = 0; index < count; index++) {
			const size_t left = count - index;
			const bool boundary =
				left == 3 || (left > 3 && (format.PairedGroups ? (left - 3) % 2 == 0 : left % 3 == 0));
			if (grouped && index != 0 && boundary) out += format.Group;
			AppendDigit(out, format, digits.Whole[index]);
		}
		if (!digits.Fraction.empty()) {
			out += format.Decimal;
			for (const char digit : digits.Fraction)
				AppendDigit(out, format, digit);
		}

		if (style == NumberStyle::Percent &&
			(format.Percent == PercentStyle::After || format.Percent == PercentStyle::AfterSpaced)) {
			if (format.Percent == PercentStyle::AfterSpaced) out += "\xC2\xA0";
			out += percent;
		}
		return out;
	}

	std::string FormatDate(std::string_view locale, int64_t unixSeconds) {
		// Howard Hinnant's civil-from-days, counting from 0000-03-01.
		int64_t days = unixSeconds / 86'400;
		if (unixSeconds % 86'400 < 0) days--;
		const int64_t shifted = days + 719'468;
		const int64_t era = (shifted >= 0 ? shifted : shifted - 146'096) / 146'097;
		const int64_t dayOfEra = shifted - era * 146'097;
		const int64_t yearOfEra =
			(dayOfEra - dayOfEra / 1'460 + dayOfEra / 36'524 - dayOfEra / 146'096) / 365;
		const int64_t dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
		const int64_t monthIndex = (5 * dayOfYear + 2) / 153;
		const int64_t day = dayOfYear - (153 * monthIndex + 2) / 5 + 1;
		const int64_t month = monthIndex + (monthIndex < 10 ? 3 : -9);
		const int64_t year = yearOfEra + era * 400 + (month <= 2 ? 1 : 0);

		const FormatRow &format = FormatOf(locale);
		std::string out;
		for (size_t index = 0; index < format.Date.size(); index++) {
			const char token = format.Date[index];
			if (token != 'd' && token != 'M' && token != 'y') {
				out += token;
				continue;
			}
			const bool padded = index + 1 < format.Date.size() && format.Date[index + 1] == token;
			AppendCounter(out, format, token == 'd' ? day : token == 'M' ? month : year, padded ? 2 : 1);
			index += padded ? 1 : 0;
		}
		return out;
	}
}
