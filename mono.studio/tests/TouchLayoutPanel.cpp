// The Touch tab: what an edit writes into a map, what it warns of, and a control dragged
// over the picture of a phone.

#include "TouchLayoutPanel.hpp"

#include "PanelPicture.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <client/DevicePresets.hpp>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("studio.touch_layout")
TEST_DEPENDS("engine.inputactions.touch")

using engine::core::Vector2;
using namespace engine::inputactions;

namespace {
	MapDefinition MapOf(std::string_view source) {
		std::vector<MapIssue> issues;
		auto map = ParseMap(source, issues);
		for (const MapIssue &issue : issues)
			UNSCOPED_INFO(issue.Where << ": " << issue.Message);
		REQUIRE(map.has_value());
		return std::move(*map);
	}

	// What a panel does with an edit: the map is written and read again.
	void Settle(MapDefinition &map) {
		std::vector<MapIssue> issues;
		REQUIRE(NormalizeMap(map, issues));
		CHECK(std::ranges::none_of(issues, &MapIssue::Fatal));
		map = MapOf(WriteMap(map));
	}

	const studio::ShownTouchControl &
	Find(const std::vector<studio::ShownTouchControl> &shown, std::string_view name) {
		const auto found = std::ranges::find_if(shown, [name](const studio::ShownTouchControl &control) {
			return control.Definition.Name == name;
		});
		REQUIRE(found != shown.end());
		return *found;
	}

	constexpr TouchScreen PHONE{{44.0f, 0.0f}, {756.0f, 390.0f}, {0.0f, 0.0f}, {844.0f, 390.0f}};
	constexpr TouchScreen TABLET{{}, {1024.0f, 768.0f}, {}, {1024.0f, 768.0f}};
	constexpr TouchScreen UPRIGHT{{}, {390.0f, 844.0f}, {}, {390.0f, 844.0f}};
}

TEST_CASE("a touch control is moved where it is seen and stays elsewhere", "[studio][inputactions][touch]") {
	MapDefinition map =
		MapOf(R"({"version": 1, "name": "Yard", "actions": [{"name": "Fire", "bindings": ["keyboard/f"]}]})");
	const auto centre = [&map](std::string_view name, const TouchScreen &screen) {
		return Find(studio::ShownTouchControls(map, screen), name).Place.Centre;
	};
	const Vector2 tablet = centre("Jump", TABLET);

	// Kept to the corner it is nearest to, so it follows every size of phone.
	REQUIRE(
		studio::ChangeTouchPlacement(map, "Jump", PHONE, false, studio::PlacementAt({700.4f, 300.0f}, PHONE))
	);
	Settle(map);
	REQUIRE(map.Touch.size() == 1);
	CHECK(map.Touch[0].Place.Anchor == Vector2{1.0f, 1.0f});
	CHECK(map.Touch[0].Place.Offset == Vector2{-100.0f, -90.0f});
	CHECK(map.Touch[0].Label.empty());
	CHECK(centre("Jump", PHONE) == Vector2{700.0f, 300.0f});
	CHECK(centre("Jump", TABLET) == tablet);

	// On a tablet the tablet's own place is what changes.
	REQUIRE(
		studio::ChangeTouchPlacement(
			map, "Jump", TABLET, false, studio::PlacementAt({500.0f, 100.0f}, TABLET)
		)
	);
	Settle(map);
	CHECK(centre("Jump", TABLET) == Vector2{500.0f, 100.0f});
	CHECK(centre("Jump", PHONE) == Vector2{700.0f, 300.0f});

	// For upright screens alone, then for all of them.
	TouchPlacement wide;
	wide.Size = 100.0f;
	REQUIRE(studio::ChangeTouchPlacement(map, "Jump", UPRIGHT, true, wide));
	Settle(map);
	CHECK(Find(studio::ShownTouchControls(map, UPRIGHT), "Jump").Place.Size == 100.0f);
	CHECK(Find(studio::ShownTouchControls(map, PHONE), "Jump").Place.Size == 70.0f);
	CHECK_FALSE(studio::ChangeTouchPlacement(map, "Jump", UPRIGHT, false, wide));
	REQUIRE(studio::ShareTouchPlacement(map, "Jump", UPRIGHT));
	Settle(map);
	CHECK(Find(studio::ShownTouchControls(map, PHONE), "Jump").Place.Size == 100.0f);
	CHECK(Find(studio::ShownTouchControls(map, TABLET), "Jump").Place.Size == 100.0f);
	CHECK_FALSE(studio::ShareTouchPlacement(map, "Jump", PHONE));
	REQUIRE(studio::RestoreTouchControl(map, "Jump"));
	CHECK(map.Touch.empty());
	CHECK(centre("Jump", TABLET) == tablet);

	// Taken away and brought back, one of the engine's and one of its own.
	REQUIRE(studio::RemoveTouchControl(map, "Thumbstick"));
	Settle(map);
	CHECK(studio::ShownTouchControls(map, PHONE).size() == 1);
	CHECK_FALSE(studio::ChangeTouchPlacement(map, "Thumbstick", PHONE, false, wide));
	REQUIRE(studio::RestoreTouchControl(map, "Thumbstick"));
	CHECK(studio::ShownTouchControls(map, PHONE).size() == 2);
	CHECK(studio::AddTouchControl(map, TouchControlKind::Button) == "Button");
	CHECK(studio::AddTouchControl(map, TouchControlKind::Button) == "Button2");
	CHECK(studio::AddTouchControl(map, TouchControlKind::Stick) == "Stick");
	Settle(map);
	CHECK(Find(studio::ShownTouchControls(map, PHONE), "Stick").Own);
	CHECK_FALSE(Find(studio::ShownTouchControls(map, PHONE), "Stick").Engine);
	REQUIRE(studio::RemoveTouchControl(map, "Button2"));
	CHECK_FALSE(studio::RemoveTouchControl(map, "Button2"));
	CHECK(map.Touch.size() == 2);
	while (map.Touch.size() < MAXIMUM_TOUCH_CONTROLS)
		REQUIRE_FALSE(studio::AddTouchControl(map, TouchControlKind::Button).empty());
	CHECK(studio::AddTouchControl(map, TouchControlKind::Button).empty());
	Settle(map);

	// Any point goes to a whole point, and back to where it was.
	for (float across = 60.0f; across < 780.0f; across += 47.3f) {
		TouchControlDefinition control;
		control.Place = studio::PlacementAt({across, 195.0f}, PHONE);
		control.Place.Size = 20.0f;
		CHECK(std::abs(PlaceTouchControl(control, PHONE).Centre.X - across) <= 0.51f);
	}
}

TEST_CASE("the touch layout says what is wrong on a screen", "[studio][inputactions][touch]") {
	const MapDefinition map = MapOf(R"({"version": 1, "name": "Yard",
		"actions": [{"name": "Fire", "bindings": ["keyboard/f"]}],
		"touch": [
			{"name": "Fire", "action": "Fire", "anchor": [1, 1], "offset": [-70, -60], "size": 60},
			{"name": "Far", "action": "Gone", "anchor": [0, 0], "offset": [900, 100], "size": 60},
			{"name": "Small", "action": "Fire", "anchor": [0.5, 0], "offset": [0, 40], "size": 20}]})");
	const auto shown = studio::ShownTouchControls(map, PHONE);
	const auto problems = studio::TouchLayoutProblems(map, shown);
	const auto said = [&problems](std::string_view name, std::string_view text) {
		return std::ranges::count_if(problems, [&](const studio::TouchLayoutProblem &problem) {
			return problem.Control == name && problem.Text.find(text) != std::string::npos;
		});
	};
	CHECK(said("Fire", "covers Jump") == 1);
	CHECK(said("Far", "does not fit") == 1);
	CHECK(said("Far", "asks for Gone") == 1);
	CHECK(said("Small", "44 points") == 1);
	CHECK(problems.size() == 4);
	// The engine's own controls have none, on any phone or tablet, either way up.
	const auto presets = client::DevicePresets();
	REQUIRE(studio::TouchPresets().size() >= 4);
	for (const size_t index : studio::TouchPresets()) {
		for (const bool sideways : {false, true}) {
			const TouchScreen screen = studio::TouchScreenOf(presets[index], sideways);
			INFO(presets[index].Id << (sideways ? " sideways" : ""));
			const auto plain = studio::ShownTouchControls({}, screen);
			REQUIRE(plain.size() == 2);
			CHECK(studio::TouchLayoutProblems({}, plain).empty());
		}
	}
}

TEST_CASE("a control dragged over the screen writes one row", "[studio][inputactions][touch]") {
	const panelpicture::Context context({1100.0f, 520.0f});
	studio::InputActionsPanel panel;
	panel.Rows = MapOf(R"({"version": 1, "name": "Yard",
		"actions": [{"name": "Fire", "bindings": ["keyboard/f"]}],
		"touch": [{"name": "Fire", "action": "Fire", "label": "Fire", "anchor": [1, 1], "offset": [-150, -70],
			"size": 60}]})");
	int edits = 0;
	ImVec2 low{};
	float scale = 0.0f;
	const auto draw = [&] {
		ImGui::Begin("Touch");
		if (auto edit = studio::DrawTouchLayout(panel)) {
			edits++;
			CHECK(edit->Apply(panel.Rows));
			Settle(panel.Rows);
		}
		ImGui::End();
	};
	for (int settle = 0; settle < 4; settle++)
		panelpicture::Frame(draw);
	const auto presets = client::DevicePresets();
	REQUIRE(presets[panel.TouchPreset].Id == "phone-notch");
	const TouchScreen screen = studio::TouchScreenOf(presets[panel.TouchPreset], true);
	const ImGuiTable *split = panelpicture::TableOf(2);
	REQUIRE(split != nullptr);
	low = {split->Columns[0].WorkMinX, split->RowPosY1 + ImGui::GetStyle().CellPadding.y};
	scale = std::min(
		(split->Columns[0].WorkMaxX - low.x) / screen.WholeSize.X,
		(split->OuterRect.Max.y - low.y) / screen.WholeSize.Y
	);
	const auto at = [&](Vector2 point) { return ImVec2(low.x + point.X * scale, low.y + point.Y * scale); };
	const auto centre = [&] {
		return Find(studio::ShownTouchControls(panel.Rows, screen), "Fire").Place.Centre;
	};

	// A click picks it and changes nothing.
	panelpicture::Click(draw, at(centre()));
	CHECK(panel.TouchControl == "Fire");
	CHECK(edits == 0);
	panelpicture::SavePanelPicture("input-actions-touch");

	const Vector2 to{420.0f, 200.0f};
	panelpicture::Frame(draw, at(centre()));
	panelpicture::Frame(draw, at(centre()), true);
	panelpicture::Frame(draw, at({500.0f, 220.0f}), true);
	panelpicture::Frame(draw, at(to), true);
	panelpicture::Frame(draw, at(to), true);
	CHECK(edits == 0);
	panelpicture::Frame(draw, at(to));
	panelpicture::Frame(draw);
	CHECK(edits == 1);
	CHECK((centre() - to).Magnitude() < 2.0f);
	REQUIRE(panel.Rows.Touch.size() == 1);
	CHECK(panel.Rows.Touch[0].Place.Anchor == Vector2{0.5f, 0.5f});
	CHECK_FALSE(panel.TouchDrag.has_value());

	// A tablet, upright, with the places scripts' buttons have.
	panel.TouchPreset = client::FindDevicePreset("tablet-10").value();
	panel.TouchUpright = true;
	panel.TouchButtons = true;
	for (int settle = 0; settle < 3; settle++)
		panelpicture::Frame(draw);
	panelpicture::SavePanelPicture("input-actions-touch-tablet");
	CHECK(edits == 1);
}
