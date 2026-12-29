#include <engine/render/interface/Overlay.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <client/SettingsMenu.hpp>
#include <string>
#include <vector>

TEST_SUITE_ID("client.settingsmenu")

using client::Options;
using client::SettingsMenu;
using client::SettingsMenuResult;

TEST_CASE("the settings menu toggles live presentation features", "[client][settings]") {
	Options settings;
	SettingsMenu menu;

	menu.Toggle();
	REQUIRE(menu.IsOpen());
	REQUIRE(menu.Selected() == 0);
	REQUIRE(menu.Activate(settings).Result == SettingsMenuResult::Changed);
	CHECK_FALSE(settings.EnableEditableMeshes);

	menu.Move(1);
	REQUIRE(menu.Activate(settings).Result == SettingsMenuResult::Changed);
	CHECK_FALSE(settings.EnableEditableImages);

	menu.Move(1);
	REQUIRE(menu.Activate(settings).Result == SettingsMenuResult::Changed);
	CHECK_FALSE(settings.EnableParticles);

	menu.Move(1);
	REQUIRE(menu.Activate(settings).Result == SettingsMenuResult::Changed);
	CHECK_FALSE(settings.EnablePostProcessing);
}

TEST_CASE(
	"the language row cycles the system and every locale a table has", "[client][settings][localization]"
) {
	Options settings;
	SettingsMenu menu;
	menu.Toggle();
	for (int row = 0; row < 7; row++)
		menu.Move(1);

	// With no table there is nothing to choose.
	REQUIRE(menu.Activate(settings).Result == SettingsMenuResult::Changed);
	CHECK(settings.Locale.empty());

	menu.SetLocales({"en", "fr"}, "de-AT");
	CHECK(menu.LanguageRow(settings) == "LANGUAGE: SYSTEM (de-AT)");
	for (const char *expected : {"en", "fr", "", "en"}) {
		REQUIRE(menu.Activate(settings).Result == SettingsMenuResult::Changed);
		CHECK(settings.Locale == expected);
	}
	CHECK(menu.LanguageRow(settings) == "LANGUAGE: en");

	settings.Locale = "ja";
	(void)menu.Activate(settings);
	CHECK(settings.Locale.empty());
}

TEST_CASE(
	"the upscaling rows cycle what this machine and the upscaler can do", "[client][settings][upscale]"
) {
	using engine::scene::Upscaler;
	Options settings;
	SettingsMenu menu;
	menu.SetUpscalers(
		{{Upscaler::Default, {}},
		 {Upscaler::None, {}},
		 {Upscaler::Temporal, {}},
		 {Upscaler::FSR1, {}},
		 {Upscaler::FSR2, {}},
		 {Upscaler::Neural, "this build has no trained network"},
		 {Upscaler::DLSS, "the card is not one of NVIDIA's"}},
		{2560, 1440}
	);
	menu.Toggle();
	const auto press = [&] { return menu.Activate(settings).Result; };
	CHECK(menu.Notes(settings).empty());
	for (int row = 0; row < 4; row++)
		menu.Move(1);
	CHECK(menu.UpscaleRows(settings)[0] == "UPSCALER: Default");
	// Why two are not offered is said while the row is the selected one.
	REQUIRE(menu.Notes(settings).size() == 2);
	CHECK(menu.Notes(settings)[1] == "no DLSS: the card is not one of NVIDIA's");

	// The sizes wait for an upscaler.
	menu.Move(1);
	CHECK(menu.Notes(settings).empty());
	CHECK(press() == SettingsMenuResult::None);
	menu.Move(1);
	CHECK(press() == SettingsMenuResult::None);
	CHECK(settings.Upscale == engine::scene::UpscaleOptions{});

	menu.Move(-1);
	menu.Move(-1);
	for (const Upscaler expected :
		 {Upscaler::None, Upscaler::Temporal, Upscaler::FSR1, Upscaler::FSR2, Upscaler::Default}) {
		REQUIRE(press() == SettingsMenuResult::Changed);
		CHECK(settings.Upscale.Method == expected);
	}

	settings.Upscale.Method = Upscaler::FSR2;
	CHECK(menu.UpscaleRows(settings)[1] == "RENDER SIZE: 1707 x 960 (67%)");
	CHECK(menu.UpscaleRows(settings)[2] == "UPSCALE TO: window 2560 x 1440");
	menu.Move(1);
	for (const char *expected :
		 {"1485 x 835 (58%)", "1280 x 720 (50%)", "853 x 480 (33%)", "2560 x 1440 (100%)"}) {
		REQUIRE(press() == SettingsMenuResult::Changed);
		CHECK(menu.UpscaleRows(settings)[1] == "RENDER SIZE: " + std::string(expected));
	}
	menu.Move(1);
	for (const char *expected :
		 {"1280 x 720", "1920 x 1080", "2560 x 1440", "3840 x 2160", "window 2560 x 1440"}) {
		REQUIRE(press() == SettingsMenuResult::Changed);
		CHECK(menu.UpscaleRows(settings)[2] == "UPSCALE TO: " + std::string(expected));
	}
	settings.Upscale.TargetLines = 1080;
	settings.Upscale.RenderScale = 0.5f;
	CHECK(menu.UpscaleRows(settings)[1] == "RENDER SIZE: 960 x 540 (50%)");

	// One from a settings file that cannot run stays, says so, and gives way to the next press.
	settings.Upscale.Method = Upscaler::DLSS;
	menu.Move(-1);
	menu.Move(-1);
	CHECK(menu.Notes(settings).size() == 3);
	REQUIRE(press() == SettingsMenuResult::Changed);
	CHECK(settings.Upscale.Method == Upscaler::Default);
}

TEST_CASE("upscaling choices end where they began and never offer a refused one", "[client][upscale]") {
	using engine::scene::Upscaler;
	const std::vector<client::UpscalerChoice> none{{Upscaler::DLSS, "no"}};
	CHECK(client::NextUpscaler(Upscaler::DLSS, none) == Upscaler::DLSS);
	CHECK(client::NextUpscaler(Upscaler::DLSS, {}) == Upscaler::DLSS);
	for (const Upscaler upscaler : engine::scene::Upscalers()) {
		INFO(engine::scene::NameOf(upscaler));
		engine::scene::UpscaleOptions options;
		options.Method = upscaler;
		options.RenderScale = engine::scene::FittedRenderScale(upscaler, 0.0f);
		const float first = options.RenderScale;
		const auto sizes = engine::scene::RenderScalesOf(upscaler);
		for (size_t press = 0; press < sizes.size(); press++)
			options.RenderScale = client::NextRenderScale(options);
		CHECK(options.RenderScale == first);
	}
	// No window yet leaves the percentage.
	CHECK(client::RenderSizeText(Upscaler::Neural, 0.0f, 0, {}) == "50%");
	CHECK(client::TargetSizeText(1440, {}) == "1440p");
	CHECK(client::UpscaleTargetSize(720, {3440, 1440}) == client::PixelSize{1720, 720});
}

TEST_CASE("the last built-in row asks for the controls page", "[client][settings]") {
	Options settings;
	SettingsMenu menu;
	menu.Toggle();
	for (size_t index = 0; index + 1 < SettingsMenu::BUILTIN_ROWS; index++)
		menu.Move(1);
	CHECK(menu.Activate(settings).Result == SettingsMenuResult::Controls);
	CHECK(menu.IsOpen());
}

TEST_CASE("settings navigation wraps and resume closes the menu", "[client][settings]") {
	Options settings;
	SettingsMenu menu;
	menu.Toggle();

	menu.Move(-1);
	REQUIRE(menu.Selected() == SettingsMenu::FIXED_ROWS - 1);
	REQUIRE(menu.Activate(settings).Result == SettingsMenuResult::Quit);
	CHECK(menu.IsOpen());

	menu.Move(-1);
	REQUIRE(menu.Activate(settings).Result == SettingsMenuResult::Closed);
	CHECK_FALSE(menu.IsOpen());
}

TEST_CASE("script actions participate in settings navigation", "[client][settings]") {
	Options settings;
	SettingsMenu menu;
	const std::array actions{
		engine::gui::SettingsMenuAction{engine::core::Name("respawn"), "Respawn"},
		engine::gui::SettingsMenuAction{engine::core::Name("photo"), "Photo Mode"},
	};
	menu.Toggle();

	for (size_t index = 0; index < SettingsMenu::BUILTIN_ROWS; index++) {
		menu.Move(1, actions.size());
	}
	const client::SettingsMenuActivation activated = menu.Activate(settings, actions);
	CHECK(activated.Result == SettingsMenuResult::Action);
	CHECK(activated.Action == engine::core::Name("respawn"));

	menu.Move(-1, 0);
	CHECK(menu.Selected() < SettingsMenu::FIXED_ROWS);
}

TEST_CASE("an open settings menu draws into the host overlay", "[client][settings]") {
	Options settings;
	SettingsMenu menu;
	engine::render::OverlayImage image;
	image.Resize(640, 480);

	client::DrawSettingsMenu(image, settings, menu);
	CHECK_FALSE(image.HasContent());

	menu.Toggle();
	client::DrawSettingsMenu(image, settings, menu);
	CHECK(image.HasContent());
	CHECK(image.IsDirty());

	// Long reasons, and a window with no room for them.
	menu.SetUpscalers(
		{{engine::scene::Upscaler::DLSS, std::string(900, 'x') + " " + std::string(90, 'y')}}, {}
	);
	for (int row = 0; row < 4; row++)
		menu.Move(1);
	client::DrawSettingsMenu(image, settings, menu);
	image.Resize(200, 40);
	client::DrawSettingsMenu(image, settings, menu);
	CHECK(image.HasContent());
}
