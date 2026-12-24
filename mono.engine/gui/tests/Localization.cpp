#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Folding.hpp>
#include <engine/gui/Localization.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/TextResolution.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

TEST_SUITE_ID("engine.gui.localization")

using engine::core::Name;
using namespace engine::gui;

TEST_CASE("localization prefers exact locale then parent then source", "[gui][localization]") {
	LocalizationCatalogue catalogue;
	REQUIRE(catalogue.Set(CatalogueEntry{"fr", Name("menu.play"), "Jouer {player}"}));
	REQUIRE(catalogue.Set(CatalogueEntry{"fr-CA", Name("menu.play"), "Jouer icitte {player}"}));

	LocalizedMessage message;
	message.Key = Name("menu.play");
	message.Source = "Play {player}";
	REQUIRE(message.AddArgument(LocalizedArgument{Name("player"), "Ada"}));

	CHECK(catalogue.Resolve(message, "fr-CA") == "Jouer icitte Ada");
	CHECK(catalogue.Resolve(message, "fr-FR") == "Jouer Ada");
	CHECK(catalogue.Resolve(message, "de") == "Play Ada");
}

TEST_CASE("localization leaves malformed or unknown placeholders visible", "[gui][localization]") {
	LocalizationCatalogue catalogue;
	LocalizedMessage message;
	message.Key = Name("menu.exit");
	message.Source = "Exit {player}";

	CHECK(catalogue.Resolve(message, "en") == "Exit {player}");
	CHECK(catalogue.Resolve(message, "en", true) == "[missing menu.exit] Exit {player}");
}

TEST_CASE("localization bounds arguments, catalogues and formatted output", "[gui][localization]") {
	SECTION("localization bounds message arguments and catalogue entries") {
		LocalizedMessage message;
		for (size_t index = 0; index < 8; index++) {
			REQUIRE(
				message.AddArgument(LocalizedArgument{Name("argument" + std::to_string(index)), "value"})
			);
		}
		CHECK_FALSE(message.AddArgument(LocalizedArgument{Name("extra"), "value"}));

		LocalizationCatalogue catalogue;
		CHECK_FALSE(catalogue.Set(CatalogueEntry{"", Name("key"), "value"}));
		CHECK_FALSE(catalogue.Set(CatalogueEntry{std::string(65, 'a'), Name("key"), "value"}));
		CHECK_FALSE(catalogue.Set(CatalogueEntry{"en", Name("key"), std::string(4097, 'a')}));
		CHECK_FALSE(catalogue.Set(CatalogueEntry{"not a locale", Name("key"), "value"}));
		CHECK_FALSE(catalogue.SetSourceLocale(std::string(65, 'a')));
		CHECK(catalogue.TextCount() == 0);
	}

	SECTION("localization bounds formatted output before appending arguments") {
		LocalizationCatalogue catalogue;
		LocalizedMessage message;
		message.Key = Name("large");
		message.Source = "{value}{value}{value}";
		CHECK_FALSE(message.AddArgument(LocalizedArgument{Name("oversized"), std::string(8193, 'a')}));
		REQUIRE(message.AddArgument(LocalizedArgument{Name("value"), std::string(4096, 'a')}));
		CHECK(catalogue.Resolve(message, "en") == "[localization limit]");
	}
}

TEST_CASE("a table's texts are found by key, by source and by fallback", "[gui][localization]") {
	LocalizationDocument table;
	REQUIRE(table.SetRow("menu.play", "Play"));
	REQUIRE(table.SetValue("menu.play", "pt-PT", "Jogar"));
	REQUIRE(table.SetValue("menu.play", "zh-Hans", "Play in Simplified"));
	REQUIRE(table.SetRow({}, "Settings"));
	REQUIRE(table.SetValue("Settings", "pt-PT", "Definições"));
	LocalizationCatalogue catalogue;
	REQUIRE(catalogue.Add(table, "en"));
	CHECK(catalogue.HasKey("menu.play"));
	CHECK_FALSE(catalogue.HasKey("Settings"));
	CHECK(catalogue.HasSource("Settings"));
	CHECK(catalogue.HasSource("Play"));

	const LocalizedMessage play{.Key = Name("menu.play"), .Source = "fallback"};
	std::string_view locale;
	// The source text is the translation for its own language.
	CHECK(catalogue.Resolve(play, "en-GB", true, &locale) == "Play");
	CHECK(locale == "en");
	// Another region of the same language beats the source language.
	CHECK(catalogue.Resolve(play, "pt-BR", true, &locale) == "Jogar");
	CHECK(locale == "pt-PT");
	// Traditional Chinese readers are not shown Simplified.
	CHECK(catalogue.Resolve(play, "zh-Hant-TW") == "Play");
	CHECK(catalogue.Resolve(play, "de", true) == "[missing menu.play] Play");

	const LocalizedMessage settings{.Source = "Settings"};
	CHECK(catalogue.Resolve(settings, "pt") == "Definições");
	CHECK(catalogue.Resolve(settings, "de", true) == "[missing] Settings");
	CHECK(catalogue.Resolve(LocalizedMessage{.Source = "Unknown"}, "pt", true) == "Unknown");

	// A later table replaces the cells it has and keeps the rest.
	const uint64_t before = catalogue.Revision();
	LocalizationDocument later;
	REQUIRE(later.SetRow("menu.play", "Start"));
	REQUIRE(later.SetValue("menu.play", "fr", "Lancer"));
	REQUIRE(catalogue.Add(later, "en"));
	CHECK(catalogue.Revision() != before);
	CHECK(catalogue.Resolve(play, "en") == "Start");
	CHECK(catalogue.Resolve(play, "fr") == "Lancer");
	CHECK(catalogue.Resolve(play, "pt") == "Jogar");
	CHECK(catalogue.Locales() == std::vector<std::string_view>{"en", "pt-PT", "zh-Hans", "fr"});

	// Equal contents share a revision, and equally many different ones do not.
	LocalizationCatalogue left;
	LocalizationCatalogue right;
	REQUIRE(left.Set({"fr", Name("a"), "un"}));
	REQUIRE(right.Set({"fr", Name("a"), "deux"}));
	CHECK(left.Revision() != right.Revision());
	LocalizationCatalogue again;
	REQUIRE(again.Set({"fr", Name("a"), "un"}));
	CHECK(left.Revision() == again.Revision());
}

TEST_CASE("a catalogue holds a game's worth of messages and then refuses", "[gui][localization]") {
	LocalizationCatalogue catalogue;
	size_t accepted = 0;
	for (size_t index = 0; index < 4; index++) {
		LocalizationDocument table;
		for (size_t row = 0; row < LocalizationDocument::MAXIMUM_ROWS; row++)
			table.Rows.push_back(
				{"key" + std::to_string(index) + "." + std::to_string(row), "text", {}, {}, {}}
			);
		REQUIRE(catalogue.Add(table, "en"));
		accepted += table.Rows.size();
	}
	CHECK(catalogue.TextCount() == accepted);
	CHECK(accepted == LocalizationCatalogue::MAXIMUM_TEXTS);
	CHECK_FALSE(catalogue.Set({"fr", Name("key0.0"), "texte"}));
	CHECK(catalogue.Resolve(LocalizedMessage{.Key = Name("key3.16383")}, "en") == "text");

	LocalizationCatalogue locales;
	size_t held = 0;
	for (char first = 'a'; first <= 'z'; first++)
		for (char second = 'a'; second <= 'z'; second++)
			held += locales.Set({std::string{first, second}, Name("key"), "text"}) ? 1 : 0;
	CHECK(locales.Locales().size() == LocalizationCatalogue::MAXIMUM_LOCALES);
	CHECK(held >= LocalizationCatalogue::MAXIMUM_LOCALES);
}

TEST_CASE(
	"localization uses the project source locale after a viewer's parent locales", "[gui][localization]"
) {
	LocalizationCatalogue catalogue;
	REQUIRE(catalogue.SetSourceLocale("en-AU"));
	REQUIRE(catalogue.Set(CatalogueEntry{"en-AU", Name("greeting"), "G'day"}));
	REQUIRE(catalogue.Set(CatalogueEntry{"fr", Name("greeting"), "Bonjour"}));
	LocalizedMessage message;
	message.Key = Name("greeting");
	message.Source = "Hello";
	CHECK(catalogue.Resolve(message, "fr-CA") == "Bonjour");
	CHECK(catalogue.Resolve(message, "de-DE") == "G'day");
}

TEST_CASE("localization formats typed plural select number and date arguments", "[gui][localization]") {
	LocalizationCatalogue catalogue;
	LocalizedMessage message;
	message.Key = Name("summary");
	message.Source =
		"{count, plural, =0 {No items} one {# item} other {# items}}. "
		"{gender, select, female {She} male {He} other {They}} paid {amount, number} on {day, date}.";
	REQUIRE(message.AddArgument(LocalizedArgument::FromNumber(Name("count"), 2.0)));
	REQUIRE(message.AddArgument(LocalizedArgument{Name("gender"), "female"}));
	REQUIRE(message.AddArgument(LocalizedArgument::FromNumber(Name("amount"), 12.5)));
	REQUIRE(message.AddArgument(LocalizedArgument::FromDate(Name("day"), 0)));
	CHECK(catalogue.Resolve(message, "en") == "2 items. She paid 12.5 on 1/1/1970.");

	// The viewer's region formats a text in the viewer's language. One in
	// another language keeps its own rules.
	CHECK(catalogue.Resolve(message, "en-GB") == "2 items. She paid 12.5 on 01/01/1970.");
	CHECK(catalogue.Resolve(message, "fr") == "2 items. She paid 12.5 on 1/1/1970.");

	message.Arguments[0] = LocalizedArgument::FromNumber(Name("count"), 1.0);
	CHECK(catalogue.Resolve(message, "en") == "1 item. She paid 12.5 on 1/1/1970.");
	message.Arguments[0] = LocalizedArgument::FromNumber(Name("count"), 0.0);
	CHECK(catalogue.Resolve(message, "en") == "No items. She paid 12.5 on 1/1/1970.");
}

TEST_CASE("plurals, numbers and dates follow the translation's locale", "[gui][localization]") {
	LocalizationCatalogue catalogue;
	REQUIRE(catalogue.Set({"en", Name("coins"), "{n, plural, one {# coin} other {# coins}}"}));
	REQUIRE(catalogue.Set(
		{"pl",
		 Name("coins"),
		 "{n, plural, =0 {brak} one {# moneta} few {# monety} many {# monet} other {# monety}}"}
	));
	REQUIRE(
		catalogue.Set({"de", Name("facts"), "{n} {n, number, integer} {s, number, percent} {d} {t, date}"})
	);
	const auto coins = [&](double count, std::string_view locale) {
		LocalizedMessage message{.Key = Name("coins")};
		REQUIRE(message.AddArgument(LocalizedArgument::FromNumber(Name("n"), count)));
		return catalogue.Resolve(message, locale);
	};
	CHECK(coins(0, "pl") == "brak");
	CHECK(coins(1, "pl") == "1 moneta");
	CHECK(coins(3, "pl") == "3 monety");
	CHECK(coins(5, "pl") == "5 monet");
	CHECK(coins(1.5, "pl") == "1,5 monety");
	CHECK(coins(12345, "en-US") == "12,345 coins");
	CHECK(coins(1, "ja") == "1 coin");

	LocalizedMessage facts{.Key = Name("facts")};
	REQUIRE(facts.AddArgument(LocalizedArgument::FromNumber(Name("n"), 1234567.891)));
	REQUIRE(facts.AddArgument(LocalizedArgument::FromNumber(Name("s"), 0.125)));
	REQUIRE(facts.AddArgument(LocalizedArgument::FromDate(Name("d"), 86400)));
	REQUIRE(facts.AddArgument(LocalizedArgument::FromNumber(Name("t"), 86400.5)));
	CHECK(catalogue.Resolve(facts, "de") == "1.234.567,891 1.234.568 12\xC2\xA0% 2.1.1970 2.1.1970");
}

TEST_CASE(
	"label localization arguments resolve from the canonical authored component", "[gui][localization]"
) {
	engine::ecs::Store store("localized-label");
	RegisterGuiClasses();
	const auto label = store.CreateInstance(GuiClass("TextLabel"), "Summary");
	store.Set(label, Label{"fallback"});
	store.Set(label, LabelPresentation{Name("summary")});
	LabelLocalizationArguments arguments;
	arguments.Count = 3;
	arguments.Values[0] = {Name("name"), LocalizedArgumentType::String, "Ada"};
	arguments.Values[1] = {Name("total"), LocalizedArgumentType::Number, {}, 12.5};
	arguments.Values[2] = {Name("day"), LocalizedArgumentType::Date, {}, 0.0, 86400};
	store.Set(label, arguments);

	LocalizationCatalogue catalogue;
	REQUIRE(catalogue.Set(CatalogueEntry{"en", Name("summary"), "{name}: {total, number} on {day, date}"}));
	const Label *text = store.Get<Label>(label);
	REQUIRE(text != nullptr);
	CHECK(ResolveText(store, label, *text, {&catalogue, "en"}) == "Ada: 12.5 on 1/2/1970");
}

TEST_CASE("labels are translated by key, or by what they say where that is allowed", "[gui][localization]") {
	engine::ecs::Store store("auto-localize");
	RegisterGuiClasses();
	const auto screen = store.CreateInstance(GuiClass("ScreenGui"), "Screen");
	const auto panel = store.CreateInstance(GuiClass("Frame"), "Panel");
	const auto label = store.CreateInstance(GuiClass("TextLabel"), "Title");
	const auto box = store.CreateInstance(GuiClass("TextBox"), "Name");
	REQUIRE(store.SetParent(panel, screen));
	REQUIRE(store.SetParent(label, panel));
	REQUIRE(store.SetParent(box, panel));
	store.Set(label, Label{"Play"});
	store.Set(box, Label{"Play"});

	LocalizationDocument table;
	REQUIRE(table.SetRow({}, "Play"));
	REQUIRE(table.SetValue("Play", "fr", "Jouer"));
	REQUIRE(table.SetValue("Play", "he", "\xD7\xA9\xD7\x97\xD7\xA7"));
	LocalizationCatalogue catalogue;
	REQUIRE(catalogue.Add(table, "en"));
	bool rightToLeft = true;
	const auto shown = [&](engine::ecs::Entity instance, std::string_view locale) {
		return ResolveText(store, instance, *store.Get<Label>(instance), {&catalogue, locale}, &rightToLeft);
	};
	CHECK(shown(label, "fr") == "Jouer");
	CHECK_FALSE(rightToLeft);
	CHECK(shown(label, "he") == "\xD7\xA9\xD7\x97\xD7\xA7");
	CHECK(rightToLeft);
	CHECK(shown(box, "fr") == "Play");
	CHECK_FALSE(rightToLeft);

	// Any ancestor can turn it off, and the property answers its default until
	// something sets it.
	bool automatic = false;
	REQUIRE(store.GetProperty(screen, Name("AutoLocalize"), &automatic, sizeof(automatic)));
	CHECK(automatic);
	automatic = false;
	REQUIRE(store.SetProperty(screen, Name("AutoLocalize"), &automatic, sizeof(automatic)));
	CHECK(shown(label, "fr") == "Play");
	automatic = true;
	REQUIRE(store.SetProperty(screen, Name("AutoLocalize"), &automatic, sizeof(automatic)));

	// A root table answers first and falls back to the world's.
	LocalizationDocument own;
	REQUIRE(own.SetRow({}, "Play"));
	REQUIRE(own.SetValue("Play", "fr", "Lancer"));
	LocalizationCatalogue ownCatalogue;
	REQUIRE(ownCatalogue.Add(own, "en"));
	const auto root = store.CreateInstance(GuiClass("Frame"), "StandsForATable");
	catalogue.SetRoot(root, ownCatalogue);
	CHECK(shown(label, "fr") == "Jouer");
	REQUIRE(store.SetProperty(panel, Name("RootLocalizationTable"), &root, sizeof(root)));
	CHECK(shown(label, "fr") == "Lancer");
	store.Set(label, Label{"Unlisted"});
	CHECK(shown(label, "fr") == "Unlisted");
}

TEST_CASE("localization isolates inserted strings and rejects hostile formatting", "[gui][localization]") {
	LocalizationCatalogue catalogue;
	LocalizedMessage message;
	message.Key = Name("welcome");
	message.Source = "Welcome, {player}!";
	REQUIRE(message.AddArgument(LocalizedArgument{Name("player"), "\xD7\x90\xD7\x93\xD7\x94"}));
	CHECK(catalogue.Resolve(message, "en") == "Welcome, \xE2\x81\xA8\xD7\x90\xD7\x93\xD7\x94\xE2\x81\xA9!");

	message.Source = "{count, plural, one {one}}";
	REQUIRE(message.AddArgument(LocalizedArgument::FromNumber(Name("count"), 2.0)));
	CHECK(catalogue.Resolve(message, "en") == message.Source);
}

TEST_CASE(
	"localization accepts its nesting boundary and leaves deeper formatting visible", "[gui][localization]"
) {
	LocalizationCatalogue catalogue;
	LocalizedMessage message;
	message.Key = Name("nested");
	REQUIRE(message.AddArgument(LocalizedArgument::FromNumber(Name("count"), 2.0)));

	std::string accepted = "done";
	for (size_t index = 0; index < 8; ++index)
		accepted = "{count, plural, other {" + accepted + "}}";
	message.Source = accepted;
	CHECK(catalogue.Resolve(message, "en") == "done");

	message.Source = "{count, plural, other {" + accepted + "}}";
	CHECK(catalogue.Resolve(message, "en") == message.Source);
}

TEST_CASE("text folds to ASCII or says it cannot", "[gui][localization]") {
	CHECK(FoldToAscii("Jump") == "Jump");
	CHECK(FoldToAscii("") == "");
	CHECK(FoldToAscii("Größe ändern") == "Grosse andern");
	CHECK(FoldToAscii("Señal \u2014 « Œuvre »") == "Senal - \" OEuvre \"");
	CHECK(FoldToAscii("Łódź") == "Lodz");
	// Written with a mark of its own rather than as one letter.
	CHECK(FoldToAscii("Cafe\xCC\x81") == "Cafe");
	CHECK_FALSE(FoldToAscii("Прыжок").has_value());
	CHECK_FALSE(FoldToAscii("ジャンプ").has_value());
	CHECK_FALSE(FoldToAscii("bad \xC3").has_value());
}
