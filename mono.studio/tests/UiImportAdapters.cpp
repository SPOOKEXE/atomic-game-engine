#include "UiImportAdapters.hpp"

#include <engine/core/Name.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("studio.ui_import_adapters")

TEST_CASE(
	"design token import is typed, bounded and refuses what it cannot represent", "[studio][ui_import]"
) {
	SECTION("Studio imports bounded typed design tokens into canonical themes") {
		constexpr std::string_view source = R"json(
	{
	  "version": 1,
	  "theme": {
	    "id": "theme.dark",
	    "name": "Dark",
	    "tokens": {
	      "BackgroundColor": {"type": "color", "value": [0, 0, 0]},
	      "CornerRadius": {"type": "number", "value": 6.5}
	    }
	  }
	}
	)json";
		engine::gui::UiDocument document;
		engine::gui::DocumentReport report;
		REQUIRE(studio::ImportUiDesignTokensJson(source, document, report));
		REQUIRE(document.Themes.size() == 1);
		CHECK(document.Themes.front().Id == "theme.dark");
		const engine::gui::StyleValue *background =
			document.Themes.front().Tokens.Find(engine::core::Name("BackgroundColor"));
		REQUIRE(background != nullptr);
		CHECK(background->Color.R == 0.0f);
		const engine::gui::StyleValue *radius =
			document.Themes.front().Tokens.Find(engine::core::Name("CornerRadius"));
		REQUIRE(radius != nullptr);
		CHECK(radius->Number == 6.5f);
	}

	SECTION("Studio design token import preserves outputs on malformed or bounded input") {
		engine::gui::UiDocument document;
		document.Version = 77;
		engine::gui::DocumentReport report;
		CHECK_FALSE(studio::ImportUiDesignTokensJson("{", document, report));
		REQUIRE_FALSE(report.Issues.empty());
		CHECK(report.Issues.front().SourceLine == 1);
		CHECK(document.Version == 77);

		const std::string overdeep(33, '[');
		CHECK_FALSE(studio::ImportUiDesignTokensJson(overdeep, document, report));
		REQUIRE_FALSE(report.Issues.empty());
		CHECK(report.Issues.front().Message == "JSON nesting limit exceeded");
		CHECK(document.Version == 77);
	}

	SECTION("Studio rejects unsupported design token fields with a source line") {
		constexpr std::string_view source = R"json({
	  "version": 1,
	  "theme": {"id": "theme", "name": "Theme", "tokens": {}, "extension": true}
	})json";
		engine::gui::UiDocument document;
		engine::gui::DocumentReport report;
		CHECK_FALSE(studio::ImportUiDesignTokensJson(source, document, report));
		REQUIRE_FALSE(report.Issues.empty());
		CHECK(report.Issues.front().Path == "$.theme.extension");
		CHECK(report.Issues.front().SourceLine == 3);
	}

	SECTION("Studio design token import rejects duplicate keys before JSON overwrites one") {
		constexpr std::string_view source =
			R"json({"version":1,"theme":{"id":"theme","name":"Theme","tokens":{
	"accent":{"type":"number","value":1},
	"accent":{"type":"number","value":2}
	}}})json";
		engine::gui::UiDocument document;
		engine::gui::DocumentReport report;
		CHECK_FALSE(studio::ImportUiDesignTokensJson(source, document, report));
		REQUIRE_FALSE(report.Issues.empty());
		CHECK(report.Issues.front().Message == "token name is duplicated");
		CHECK(report.Issues.front().SourceLine == 2);
	}

	SECTION("Studio design token import rejects long names before interning them") {
		const std::string longName(engine::gui::DocumentLimits{}.MaximumStringBytes + 1, 'a');
		const std::string source =
			"{\"version\":1,\"theme\":{\"id\":\"theme\",\"name\":\"Theme\",\"tokens\":{\"" + longName +
			"\":{\"type\":\"number\",\"value\":1}}}}";
		engine::gui::UiDocument document;
		engine::gui::DocumentReport report;
		CHECK_FALSE(studio::ImportUiDesignTokensJson(source, document, report));
		REQUIRE_FALSE(report.Issues.empty());
		CHECK(report.Issues.front().Message == "token name exceeds string limit");
	}
}
