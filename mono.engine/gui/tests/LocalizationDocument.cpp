#include <engine/gui/LocalizationDocument.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

TEST_SUITE_ID("engine.gui.localization_document")

using namespace engine::gui;

namespace {
	// The first problem a text is refused for, or an empty string.
	std::string Refusal(std::string_view csv, uint32_t line) {
		LocalizationDocument kept;
		REQUIRE(kept.SetRow("kept", "Kept"));
		DocumentReport report;
		if (DecodeLocalizationCsv(csv, kept, report)) return {};
		REQUIRE_FALSE(report.Issues.empty());
		CHECK(report.Issues.front().SourceLine == line);
		// A refused text changes nothing.
		CHECK(kept.Find("kept") != nullptr);
		return report.Issues.front().Message;
	}
}

TEST_CASE("a localization table survives its CSV", "[gui][localization_document]") {
	LocalizationDocument table;
	REQUIRE(table.SetRow("menu.play", "Play", "Main menu", "Play"));
	REQUIRE(table.SetRow({}, "Say \"hi\", then leave"));
	REQUIRE(table.SetValue("menu.play", "fr_ca", "Jouer\nicitte"));
	REQUIRE(table.SetValue("menu.play", "ja", " 遊ぶ "));
	REQUIRE(table.SetValue("Say \"hi\", then leave", "ja", "挨拶"));
	CHECK(table.Locales == std::vector<std::string>{"fr-CA", "ja"});

	const std::string csv = EncodeLocalizationCsv(table);
	CHECK(csv.starts_with("Key,Source,Context,Example,fr-CA,ja\n"));
	LocalizationDocument read;
	DocumentReport report;
	REQUIRE(DecodeLocalizationCsv(csv, read, report));
	CHECK(read.Locales == table.Locales);
	REQUIRE(read.Rows.size() == 2);
	for (size_t row = 0; row < read.Rows.size(); row++) {
		CHECK(read.Rows[row].Key == table.Rows[row].Key);
		CHECK(read.Rows[row].Source == table.Rows[row].Source);
		CHECK(read.Rows[row].Context == table.Rows[row].Context);
		CHECK(read.Rows[row].Example == table.Rows[row].Example);
		CHECK(read.Rows[row].Values == table.Rows[row].Values);
	}
	CHECK(EncodeLocalizationCsv(read) == csv);

	// A spreadsheet's column order, byte order mark, line ends and short rows.
	REQUIRE(DecodeLocalizationCsv(
		"\xEF\xBB\xBF"
		"fr,SOURCE,key\r\nJouer,Play,menu.play\r\n\r\n",
		read,
		report
	));
	CHECK(read.Find("menu.play")->Source == "Play");
	CHECK(read.Find("menu.play")->Values == std::vector<std::string>{"Jouer"});

	// One translation per line, with a new locale arriving half way down.
	REQUIRE(DecodeLocalizationCsv("locale,key,text\nen,a,A\nen,b,\"B, b\"\nfr,a,Ah\n", read, report));
	CHECK(read.Locales == std::vector<std::string>{"en", "fr"});
	CHECK(read.Find("a")->Values == std::vector<std::string>{"A", "Ah"});
	CHECK(read.Find("b")->Values == std::vector<std::string>{"B, b", ""});

	REQUIRE(DecodeLocalizationCsv("", read, report));
	CHECK(read.Rows.empty());
}

TEST_CASE("a localization CSV is refused whole with the line at fault", "[gui][localization_document]") {
	CHECK(Refusal("locale,key,text\nen,key,\"value\"tail\n", 2) == "CSV text follows a closing quote");
	CHECK(Refusal("Key,fr\na\"b,c\n", 2) == "quote begins after unquoted CSV text");
	CHECK(Refusal("Key,fr\na,\"c\n", 3) == "CSV quoted field is unterminated");
	CHECK(Refusal("locale,key,text\nen,\xC3\x28,value\n", 1) == "CSV must be valid UTF-8");
	CHECK(Refusal("locale,key,text\nen,same,First\nen,same,Second\n", 3) == "locale and key are duplicated");
	CHECK(
		Refusal("locale,key,text\nen,first,\"one\ntwo\"\nen,first,again\n", 4) ==
		"locale and key are duplicated"
	);
	CHECK(Refusal("locale,key,text\nen,a\n", 2) == "CSV row must have three fields");
	CHECK(Refusal("Key,fr\na,b\na,c\n", 3) == "key is duplicated");
	CHECK(Refusal("Key,fr\na,b,c\n", 2) == "CSV row has more fields than the header");
	CHECK(Refusal("Key,fr\n,b\n", 2) == "row has neither a key nor a source text");
	CHECK(Refusal("Key,not a locale\n", 1).starts_with("CSV header must be"));
	CHECK(Refusal("Key,fr,FR\n", 1) == "CSV header names a column twice");
	CHECK(Refusal("fr,de\n", 1) == "CSV header needs a Key or a Source column");
	CHECK(Refusal("Key,fr\n" + std::string(257, 'k') + ",b\n", 2) == "key is too long");
	CHECK(Refusal("Key,fr\nk," + std::string(4097, 'b') + "\n", 2) == "text is too long");

	std::string many = "Key,Source\n";
	for (size_t index = 0; index <= LocalizationDocument::MAXIMUM_ROWS; index++)
		many += "key" + std::to_string(index) + ",text\n";
	CHECK(Refusal(many, 1) == "localization row limit exceeded");
	CHECK(
		Refusal(std::string(LocalizationDocument::MAXIMUM_CSV_BYTES + 1, 'a'), 1) ==
		"localization source exceeds byte limit"
	);
}

TEST_CASE("editing a localization table keeps it rectangular and unique", "[gui][localization_document]") {
	LocalizationDocument table;
	CHECK_FALSE(table.SetRow({}, {}));
	CHECK_FALSE(table.SetRow("bad\xFF", "text"));
	REQUIRE(table.SetRow("a", "A"));
	REQUIRE(table.SetRow("b", "B"));
	CHECK_FALSE(table.SetValue("missing", "fr", "x"));
	CHECK_FALSE(table.SetValue("a", "not a locale", "x"));
	REQUIRE(table.SetValue("a", "fr", "Ah"));
	for (const LocalizationRow &row : table.Rows)
		CHECK(row.Values.size() == table.Locales.size());

	// Changing a row keeps its translations, and a rename cannot collide.
	REQUIRE(table.SetRow("a", "Changed", "Note"));
	CHECK(table.Find("a")->Values[0] == "Ah");
	CHECK_FALSE(table.RenameRow("a", "b"));
	REQUIRE(table.RenameRow("a", "c"));
	CHECK(table.Find("a") == nullptr);
	CHECK(table.Find("c")->Source == "Changed");
	REQUIRE(table.RenameRow("c", {}));
	CHECK(table.Find("Changed") != nullptr);

	REQUIRE(table.AddLocale("de"));
	CHECK(table.AddLocale("DE"));
	REQUIRE(table.RemoveLocale("fr"));
	CHECK_FALSE(table.RemoveLocale("fr"));
	CHECK(table.Locales == std::vector<std::string>{"de"});
	for (const LocalizationRow &row : table.Rows)
		CHECK(row.Values.size() == 1);
	REQUIRE(table.RemoveRow("b"));
	CHECK_FALSE(table.RemoveRow("b"));
	CHECK(table.Rows.size() == 1);
}
