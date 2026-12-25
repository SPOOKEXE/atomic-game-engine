// Several views of one world in one frame, each somewhere else: each must show the
// shadows it shows when it is the only one.

#include "PictureScenes.hpp"
#include "StageFixture.hpp"

#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/pipeline/PipelineRecords.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.viewsapart")

// Two places, 5 km apart, each with a block and, past the reach of the near map, a tower
// before a wall. No place is like the other: a view that reads its neighbour's maps would
// else find the same shadow there.
TEST_CASE("a view keeps its shadows beside another one far away", "[render][gpu][shadow]") {
	using namespace engine;
	using namespace engine::render;
	constexpr uint32_t WIDTH = 160, HEIGHT = 100;
	constexpr float HERE = 0.0f, THERE = 5000.0f;

	test::Stage stage(WIDTH, HEIGHT);
	stage.Use(test::Raster());
	stage.View.Lighting.Direction = core::Vector3{0.5f, -0.3f, -0.5f}.Unit();
	stage.View.Lighting.Direct = {1.0f, 1.0f, 1.0f};
	stage.View.Lighting.Ambient = stage.View.Lighting.OutdoorAmbient = {0.1f, 0.1f, 0.1f};
	const auto block = [&](core::Vector3 at, core::Vector3 half) {
		scene::DrawInstance row;
		row.Source = stage.Rows.size() + 1;
		row.Frame.Position = at;
		row.HalfExtent = half;
		row.Tint = {0.8f, 0.8f, 0.8f};
		row.SpecularFactor = 0.0f;
		stage.Rows.push_back(row);
	};
	for (const bool here : {true, false}) {
		const float yard = here ? HERE : THERE;
		block({yard, -2.5f, -7.0f}, {9.0f, 0.5f, 9.0f});
		block({yard + (here ? -1.5f : 1.0f), -1.0f, -7.0f}, {here ? 0.8f : 0.3f, 1.0f, 0.2f});
		block({yard, 30.0f, -400.0f}, {250.0f, 60.0f, 5.0f});
		block({yard + (here ? 100.0f : -120.0f), 30.0f, -340.0f}, {here ? 25.0f : 10.0f, 40.0f, 5.0f});
	}
	stage.View.Instances = stage.Rows;

	auto &renderer = stage.Fixture.Render;
	struct Seen {
		std::vector<std::vector<uint8_t>> Views;
		// The slots of the views that drew the sun's near map, and its middle one.
		std::vector<size_t> Near, Middle;
	};
	AskRenderHooks(renderer, core::HookConsumer::Host, core::HookMask(core::HookFamily::Render));
	// What the views at `places` show, all drawn in one frame, and who drew the sun's maps.
	const auto draw = [&](const std::vector<float> &places) {
		std::vector<View> views(places.size(), stage.View);
		std::vector<SceneTarget> targets(places.size(), stage.Target);
		std::vector<uint64_t> tokens;
		for (size_t at = 0; at < places.size(); ++at) {
			views[at].Slot = at;
			views[at].Target = &targets[at];
			views[at].Damage.Scene = true;
			views[at].CameraFrame.Position = {places[at], 0.0f, 0.0f};
			tokens.push_back(RequestSceneCapture(renderer, SceneCaptureRequest{.ViewSlot = at}));
			REQUIRE(tokens.back() != 0);
		}
		OverlayImage overlay;
		const uint64_t before = LatestRenderRecord(renderer);
		REQUIRE(renderer.Render(views, overlay, nullptr, false).Submitted);
		Seen seen;
		for (const RenderNodeRecord &node : RenderNodeRecords(renderer, before)) {
			if (node.Boundary != RenderBoundary::Pass) continue;
			if (node.Name == core::Name("shadow")) seen.Near.push_back(node.Source.ViewSlot);
			if (node.Name == core::Name("shadow.middle")) seen.Middle.push_back(node.Source.ViewSlot);
		}
		for (const uint64_t token : tokens) {
			auto taken = TakeSceneCapture(renderer, token);
			for (int tries = 0; tries < 10000 && !taken; ++tries) {
				SDL_Delay(1);
				taken = TakeSceneCapture(renderer, token);
			}
			REQUIRE(taken);
			seen.Views.push_back(std::move(taken->Pixels));
		}
		return seen;
	};
	const auto apart = [](const std::vector<uint8_t> &one, const std::vector<uint8_t> &other) {
		REQUIRE(one.size() == other.size());
		size_t count = 0;
		for (size_t at = 1; at < one.size(); at += 4)
			count += one[at] != other[at];
		return count;
	};

	(void)draw({HERE});
	const std::vector<uint8_t> here = draw({HERE}).Views[0], there = draw({THERE}).Views[0];
	REQUIRE(apart(here, there) > 200);
	struct Case {
		const char *Says;
		std::vector<float> Places;
		std::vector<size_t> Draws;
	};
	for (const Case &each : {
			 Case{"two places", {HERE, THERE}, {0, 1}},
			 Case{"two views of one place share its maps", {HERE, HERE}, {0}},
			 Case{"a place again, after another", {THERE, HERE, HERE, THERE}, {0, 1, 3}},
		 }) {
		const Seen seen = draw(each.Places);
		CAPTURE(each.Says);
		CHECK(seen.Near == each.Draws);
		CHECK(seen.Middle == each.Draws);
		for (size_t at = 0; at < each.Places.size(); ++at) {
			CAPTURE(at);
			CHECK(apart(seen.Views[at], each.Places[at] == HERE ? here : there) == 0);
		}
	}
}
