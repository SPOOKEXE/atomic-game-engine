#pragma once

// The data `Locale.cpp` reads: CLDR 48's number marks, date order and cardinal
// plural groups. One row holds every locale that shares it, so a region is
// listed only where it differs from its language.
//
// Private to `core`. Adding a language is a word in a row of each table.

#include <array>
#include <cstdint>
#include <string_view>
#include <utility>

namespace engine::core::localedata {

	// Where a locale puts its percent sign.
	enum class PercentStyle : uint8_t { After, AfterSpaced, Before, BeforeSpaced };

	// How one group of locales writes numbers and dates.
	struct FormatRow {
		// The tags this row answers for, separated by spaces.
		std::string_view Locales;
		std::string_view Decimal;
		std::string_view Group;
		// The code point of zero; the other nine digits follow it.
		char32_t ZeroDigit;
		// Groups of two above the first three, as in 12,34,567.
		bool PairedGroups;
		// Leaves a four digit number ungrouped.
		bool LongGroupsOnly;
		// Writes U+2212 rather than a hyphen.
		bool TrueMinus;
		PercentStyle Percent;
		// `d`, `dd`, `M`, `MM` and `y` are replaced; anything else is copied.
		std::string_view Date;
	};

	// clang-format off
	inline constexpr auto FORMATS = std::to_array<FormatRow>({
		{"af", ",", "\xC2\xA0", '0', false, false, false, PercentStyle::After, "y-MM-dd"},
		{"am cy en-HK en-IE en-ZW es-BR es-BZ es-CU es-DO es-GT es-HN es-MX es-NI es-PE es-SV es-US es-419 gd ig km kn ms sw ta-MY ta-SG th to ur yo zh-HK zh-MO", ".", ",", '0', false, false, false, PercentStyle::After, "d/M/y"},
		{"ar", ".", ",", '0', false, false, false, PercentStyle::After, "d\xE2\x80\x8F""/M\xE2\x80\x8F""/y"},
		{"ar-BH ar-DJ ar-EG ar-ER ar-IL ar-IQ ar-JO ar-KM ar-KW ar-LB ar-MR ar-OM ar-PS ar-QA ar-SA ar-SD ar-SO ar-SS ar-SY ar-TD ar-YE", "\xD9\xAB", "\xD9\xAC", 0x0660, false, false, false, PercentStyle::After, "d\xE2\x80\x8F""/M\xE2\x80\x8F""/y"},
		{"ar-DZ ar-LY ar-MA ar-TN", ",", ".", '0', false, false, false, PercentStyle::After, "d\xE2\x80\x8F""/M\xE2\x80\x8F""/y"},
		{"as", ".", ",", 0x09E6, true, false, false, PercentStyle::After, "dd-MM-y"},
		{"az", ",", ".", '0', false, false, false, PercentStyle::After, "dd.MM.y"},
		{"be", ",", "\xC2\xA0", '0', false, true, false, PercentStyle::AfterSpaced, "d.M.y"},
		{"bg", ",", "\xC2\xA0", '0', false, true, false, PercentStyle::After, "d.MM.y \xD0\xB3""."},
		{"bn", ".", ",", 0x09E6, true, false, false, PercentStyle::After, "d/M/y"},
		{"bo en-CA gv ha ku-IQ kw st zu", ".", ",", '0', false, false, false, PercentStyle::After, "y-MM-dd"},
		{"br en-FI en-NO", ",", "\xC2\xA0", '0', false, false, false, PercentStyle::AfterSpaced, "dd/MM/y"},
		{"bs sr", ",", ".", '0', false, false, false, PercentStyle::After, "d. M. y."},
		{"ca gl", ",", ".", '0', false, false, false, PercentStyle::AfterSpaced, "d/M/y"},
		{"ceb en fil mt sd-IN so ti", ".", ",", '0', false, false, false, PercentStyle::After, "M/d/y"},
		{"ckb", "\xD9\xAB", "\xD9\xAC", 0x0660, false, false, false, PercentStyle::AfterSpaced, "d/M/y"},
		{"cs sk", ",", "\xC2\xA0", '0', false, false, false, PercentStyle::AfterSpaced, "d. M. y"},
		{"da de dsb hsb lb", ",", ".", '0', false, false, false, PercentStyle::AfterSpaced, "d.M.y"},
		{"de-AT", ",", "\xC2\xA0", '0', false, false, false, PercentStyle::AfterSpaced, "d.M.y"},
		{"de-CH de-LI", ".", "'", '0', false, false, false, PercentStyle::After, "d.M.y"},
		{"dz", ".", ",", 0x0F20, true, false, false, PercentStyle::AfterSpaced, "y-M-d"},
		{"el en-BE es-AR es-BO es-CO es-EC es-PY es-UY es-VE id lo ms-BN ms-ID nl-BE su sw-CD vi", ",", ".", '0', false, false, false, PercentStyle::After, "d/M/y"},
		{"en-AE en-AG en-AI en-AU en-BB en-BM en-BS en-BW en-BZ en-CC en-CK en-CM en-CX en-CY en-DG en-DM en-ER en-FJ en-FK en-FM en-GB en-GD en-GG en-GH en-GI en-GM en-GS en-GY en-IL en-IM en-IO en-JE en-JM en-KE en-KI en-KN en-KY en-LC en-LR en-LS en-MG en-MO en-MS en-MT en-MU en-MV en-MW en-MY en-NA en-NF en-NG en-NR en-NU en-PG en-PK en-PN en-PW en-RW en-SB en-SC en-SD en-SG en-SH en-SL en-SS en-SX en-SZ en-TC en-TK en-TO en-TT en-TV en-TZ en-UG en-VC en-VG en-VU en-WS en-ZM en-001 en-150 ga", ".", ",", '0', false, false, false, PercentStyle::After, "dd/MM/y"},
		{"en-AT en-DE en-DK fr-LU fr-MA", ",", ".", '0', false, false, false, PercentStyle::AfterSpaced, "dd/MM/y"},
		{"en-CH", ".", "'", '0', false, false, false, PercentStyle::After, "dd.MM.y"},
		{"en-CZ en-EE en-HU en-LT en-LV en-PT en-SK en-UA pt-AO uz", ",", "\xC2\xA0", '0', false, false, false, PercentStyle::After, "dd/MM/y"},
		{"en-ES en-ID en-IT en-NL en-PL en-RO en-SI pt sc", ",", ".", '0', false, false, false, PercentStyle::After, "dd/MM/y"},
		{"en-FR en-GE", ",", "\xE2\x80\xAF", '0', false, false, false, PercentStyle::After, "dd/MM/y"},
		{"en-IN gu hi ml pa ta te", ".", ",", '0', true, false, false, PercentStyle::After, "d/M/y"},
		{"en-JP", ".", ",", '0', false, false, false, PercentStyle::After, "y/MM/dd"},
		{"en-NZ", ".", ",", '0', false, false, false, PercentStyle::After, "d/MM/y"},
		{"en-SE fr-CA", ",", "\xC2\xA0", '0', false, false, false, PercentStyle::AfterSpaced, "y-MM-dd"},
		{"en-ZA", ",", "\xC2\xA0", '0', false, false, false, PercentStyle::After, "y/MM/dd"},
		{"eo", ",", "\xE2\x80\xAF", '0', false, false, false, PercentStyle::After, "y-MM-dd"},
		{"es", ",", ".", '0', false, true, false, PercentStyle::AfterSpaced, "d/M/y"},
		{"es-CL jv rw wo", ",", ".", '0', false, false, false, PercentStyle::After, "dd-MM-y"},
		{"es-CR", ",", "\xC2\xA0", '0', false, false, false, PercentStyle::After, "d/M/y"},
		{"es-PA es-PR", ".", ",", '0', false, false, false, PercentStyle::After, "MM/dd/y"},
		{"et", ",", "\xC2\xA0", '0', false, true, true, PercentStyle::After, "d.M.y"},
		{"eu", ",", ".", '0', false, false, true, PercentStyle::BeforeSpaced, "y/M/d"},
		{"fa", "\xD9\xAB", "\xD9\xAC", 0x06F0, false, false, true, PercentStyle::After, "y/M/d"},
		{"fa-AF", "\xD9\xAB", "\xD9\xAC", 0x06F0, false, false, true, PercentStyle::After, "M/d/y"},
		{"fi nn no sv-FI", ",", "\xC2\xA0", '0', false, false, true, PercentStyle::AfterSpaced, "d.M.y"},
		{"fo", ",", ".", '0', false, false, true, PercentStyle::AfterSpaced, "dd.MM.y"},
		{"fr", ",", "\xE2\x80\xAF", '0', false, false, false, PercentStyle::AfterSpaced, "dd/MM/y"},
		{"fr-CH", ",", "'", '0', false, false, false, PercentStyle::After, "dd.MM.y"},
		{"fy nl", ",", ".", '0', false, false, false, PercentStyle::After, "d-M-y"},
		{"he", ".", ",", '0', false, false, false, PercentStyle::After, "d.M.y"},
		{"hr", ",", ".", '0', false, false, true, PercentStyle::AfterSpaced, "dd. MM. y."},
		{"hu", ",", "\xC2\xA0", '0', false, true, false, PercentStyle::After, "y. MM. dd."},
		{"hy", ",", "\xC2\xA0", '0', false, true, false, PercentStyle::After, "dd.MM.y"},
		{"ia", ",", ".", '0', false, true, false, PercentStyle::After, "dd-MM-y"},
		{"is", ",", ".", '0', false, false, false, PercentStyle::After, "d.M.y"},
		{"it", ",", ".", '0', false, true, false, PercentStyle::After, "dd/MM/y"},
		{"it-CH", ".", "'", '0', false, true, false, PercentStyle::After, "dd/MM/y"},
		{"ja zh", ".", ",", '0', false, false, false, PercentStyle::After, "y/M/d"},
		{"ka sq", ",", "\xC2\xA0", '0', false, true, false, PercentStyle::After, "d.M.y"},
		{"kk uk", ",", "\xC2\xA0", '0', false, false, false, PercentStyle::After, "dd.MM.y"},
		{"kk-CN ug", ".", ",", '0', false, false, false, PercentStyle::After, "y-d-M"},
		{"ko", ".", ",", '0', false, false, false, PercentStyle::After, "y. M. d."},
		{"ku tr", ",", ".", '0', false, false, false, PercentStyle::Before, "dd.MM.y"},
		{"ky", ",", "\xC2\xA0", '0', false, false, false, PercentStyle::After, "y-dd-MM"},
		{"lt se sv", ",", "\xC2\xA0", '0', false, false, true, PercentStyle::AfterSpaced, "y-MM-dd"},
		{"lv", ",", "\xC2\xA0", '0', false, true, false, PercentStyle::After, "d.MM.y."},
		{"mi", ".", ",", '0', false, false, false, PercentStyle::After, "dd-MM-y"},
		{"mk", ",", ".", '0', false, false, false, PercentStyle::AfterSpaced, "d.M.y \xD0\xB3""."},
		{"mn", ".", ",", '0', false, false, false, PercentStyle::After, "y.MM.dd"},
		{"mr", ".", ",", 0x0966, true, false, false, PercentStyle::After, "d/M/y"},
		{"my", ".", ",", 0x1040, false, false, false, PercentStyle::After, "d/M/y"},
		{"ne", ".", ",", 0x0966, true, false, false, PercentStyle::After, "y-MM-dd"},
		{"or", ".", ",", '0', true, false, false, PercentStyle::After, "M/d/y"},
		{"pa-PK ps uz-AF", "\xD9\xAB", "\xD9\xAC", 0x06F0, false, false, false, PercentStyle::After, "y-MM-dd"},
		{"pl", ",", "\xC2\xA0", '0', false, true, false, PercentStyle::After, "d.MM.y"},
		{"pt-CH pt-CV pt-GQ pt-GW pt-LU pt-MO pt-MZ pt-PT pt-ST pt-TL", ",", "\xC2\xA0", '0', false, true, false, PercentStyle::After, "dd/MM/y"},
		{"qu", ".", ",", '0', false, false, false, PercentStyle::AfterSpaced, "dd-MM-y"},
		{"qu-BO", ",", ".", '0', false, false, false, PercentStyle::AfterSpaced, "dd-MM-y"},
		{"rm", ",", "\xE2\x80\xAF", '0', false, false, false, PercentStyle::After, "d-M-y"},
		{"ro", ",", ".", '0', false, false, false, PercentStyle::AfterSpaced, "dd.MM.y"},
		{"ru tk tt", ",", "\xC2\xA0", '0', false, false, false, PercentStyle::AfterSpaced, "dd.MM.y"},
		{"ru-UA", ",", "\xC2\xA0", '0', false, true, false, PercentStyle::AfterSpaced, "dd.MM.y"},
		{"sd", ".", "\xD9\xAC", 0x0660, false, false, false, PercentStyle::After, "y-MM-dd"},
		{"se-FI", ",", "\xC2\xA0", '0', false, false, true, PercentStyle::AfterSpaced, "dd.MM.y"},
		{"si", ".", ",", '0', false, false, false, PercentStyle::After, "y-M-d"},
		{"sl", ",", ".", '0', false, true, true, PercentStyle::AfterSpaced, "d. M. y"},
		{"tg", ",", "\xC2\xA0", '0', false, false, false, PercentStyle::After, "d.M.y"},
		{"tn", ".", "'", '0', false, false, false, PercentStyle::After, "y-MM-dd"},
		{"ur-IN", "\xD9\xAB", "\xD9\xAC", 0x06F0, false, false, false, PercentStyle::After, "d/M/y"},
		{"xh", ".", "\xC2\xA0", '0', false, false, false, PercentStyle::After, "M/d/y"},
		{"yi", ".", ",", '0', false, false, false, PercentStyle::After, "d-M-y"},
		{"zh-SG", ".", ",", '0', false, false, false, PercentStyle::After, "y\xE5\xB9\xB4""M\xE6\x9C\x88""d\xE6\x97\xA5"},
	});

	// The distinct cardinal rules, named for the language that reads easiest.
	enum class PluralRule : uint8_t {
		None, One, ZeroOrOne, UnderOne, UnderTwo, French, Spanish, Danish, Icelandic, Filipino, Sinhala,
		Arabic, Hebrew, Dual, Russian, Serbian, Polish, Czech, Slovene, Sorbian, Lithuanian, Latvian,
		Romanian, Irish, Gaelic, Manx, Breton, Welsh, Cornish, Maltese, Tachelhit, Tamazight, Langi, Colognian,
	};

	struct PluralRow {
		PluralRule Rule;
		std::string_view Languages;
	};

	// A language in no row reads as `One`, which is the commonest rule.
	inline constexpr auto PLURALS = std::to_array<PluralRow>({
		{PluralRule::None, "bm bo dz hnj id ig ii ja jbo jv kde kea km ko lkt lo ms my nqo osa sah ses sg su th to tpi vi wo yo yue zh"},
		{PluralRule::ZeroOrOne, "ak bho csw guw ln mg nso pa ti wa"},
		{PluralRule::UnderOne, "am as bn doi fa gu hi kn kok pcm zu"},
		{PluralRule::UnderTwo, "ff hy kab"},
		{PluralRule::French, "fr pt"},
		{PluralRule::Spanish, "ca es it lld scn vec"},
		{PluralRule::Danish, "da"},
		{PluralRule::Icelandic, "is mk"},
		{PluralRule::Filipino, "ceb fil"},
		{PluralRule::Sinhala, "si"},
		{PluralRule::Arabic, "ar ars"},
		{PluralRule::Hebrew, "he"},
		{PluralRule::Dual, "iu naq sat se sma smi smj smn sms"},
		{PluralRule::Russian, "be ru uk"},
		{PluralRule::Serbian, "bs hr sr"},
		{PluralRule::Polish, "pl"},
		{PluralRule::Czech, "cs sk"},
		{PluralRule::Slovene, "sl"},
		{PluralRule::Sorbian, "dsb hsb"},
		{PluralRule::Lithuanian, "lt"},
		{PluralRule::Latvian, "lv prg"},
		{PluralRule::Romanian, "ro"},
		{PluralRule::Irish, "ga"},
		{PluralRule::Gaelic, "gd"},
		{PluralRule::Manx, "gv"},
		{PluralRule::Breton, "br"},
		{PluralRule::Welsh, "cy"},
		{PluralRule::Cornish, "kw"},
		{PluralRule::Maltese, "mt"},
		{PluralRule::Tachelhit, "shi"},
		{PluralRule::Tamazight, "tzm"},
		{PluralRule::Langi, "lag"},
		{PluralRule::Colognian, "blo cv ksh"},
	});

	// Languages whose usual script runs right to left.
	inline constexpr std::string_view RIGHT_TO_LEFT_LANGUAGES =
		"ar ars arc ckb dv fa he ks lrc mzn nqo pnb ps rhg sd sdh syr ug ur yi";

	// Scripts that run right to left whatever the language.
	inline constexpr std::string_view RIGHT_TO_LEFT_SCRIPTS =
		"Adlm Arab Aran Hebr Mand Mend Nkoo Rohg Samr Syrc Thaa";

	// Regions whose CLDR parent is not the bare language.
	struct ParentRow {
		std::string_view Parent;
		std::string_view Locales;
	};

	inline constexpr auto PARENTS = std::to_array<ParentRow>({
		{"en-001", "en-150 en-AG en-AI en-AU en-BB en-BM en-BS en-BW en-BZ en-CC en-CK en-CM en-CX en-CY en-DG en-DM en-ER en-FJ en-FK en-FM en-GB en-GD en-GG en-GH en-GI en-GM en-GY en-HK en-IE en-IL en-IM en-IN en-IO en-JE en-JM en-KE en-KI en-KN en-KY en-LC en-LR en-LS en-MG en-MO en-MS en-MT en-MU en-MV en-MW en-MY en-NA en-NF en-NG en-NR en-NU en-NZ en-PG en-PK en-PN en-PW en-RW en-SB en-SC en-SD en-SG en-SH en-SL en-SS en-SX en-SZ en-TC en-TK en-TO en-TT en-TV en-TZ en-UG en-VC en-VG en-VU en-WS en-ZA en-ZM en-ZW"},
		{"en-150", "en-AT en-BE en-CH en-DE en-DK en-FI en-NL en-SE en-SI"},
		{"es-419", "es-AR es-BO es-BR es-BZ es-CL es-CO es-CR es-CU es-DO es-EC es-GT es-HN es-MX es-NI es-PA es-PE es-PR es-PY es-SV es-US es-UY es-VE"},
		{"pt-PT", "pt-AO pt-CH pt-CV pt-GQ pt-GW pt-LU pt-MO pt-MZ pt-ST pt-TL"},
		{"zh-Hans", "zh-CN zh-SG zh-MY"},
		{"zh-Hant", "zh-HK zh-MO zh-TW"},
		{"zh-Hant-HK", "zh-Hant-MO"},
		{"no", "nb nn"},
	});

	// Scripts their language's other readers cannot read, so the chain stops.
	inline constexpr std::string_view SEPARATE_SCRIPTS =
		"az-Arab az-Cyrl bs-Cyrl en-Dsrt en-Shaw ha-Arab hi-Latn iu-Latn kk-Arab ku-Arab mn-Mong ms-Arab "
		"pa-Arab sr-Latn uz-Arab uz-Cyrl yue-Hans zh-Hant";

	// Codes ISO 639 retired, as `old new` pairs.
	inline constexpr auto RETIRED_LANGUAGES = std::to_array<std::pair<std::string_view, std::string_view>>({
		{"in", "id"}, {"iw", "he"}, {"ji", "yi"}, {"jw", "jv"}, {"mo", "ro"}, {"tl", "fil"},
	});
	// clang-format on
}
