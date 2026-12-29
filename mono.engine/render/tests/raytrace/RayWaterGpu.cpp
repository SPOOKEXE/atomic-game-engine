// Water as traced rays meet it, held against the water the rasteriser draws and against the
// picture `reference-trace` settles on.

#include "../StageFixture.hpp"
#include "GlassBlock.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "RendererTestHooks.hpp"
#include "Truth.hpp"
#include "raytrace/RayLighting.hpp"
#include "raytrace/RayScene.hpp"
#include "raytrace/RayWater.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/render/water/Water.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/WaterStep.hpp>

#include <cmath>
#include <limits>
#include <string>

TEST_SUITE_ID("engine.render.raytrace.water")
TEST_DEPENDS("engine.render.raytrace.realtime")
TEST_DEPENDS("engine.render.water")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr uint32_t WIDTH = 320, HEIGHT = 200;
	const glm::quat AHEAD(1, 0, 0, 0);

	std::string FullSize(const char *name) {
		return Preset(name, "set \"scale\" \"1\" \"upscale\"\n");
	}

	// The mean light over a part of the picture, in parts of its width and height.
	glm::vec3 Mean(const HdrImage &image, glm::vec2 low, glm::vec2 high) {
		glm::dvec3 sum(0.0);
		size_t count = 0;
		for (auto y = uint32_t(low.y * HEIGHT); y < uint32_t(high.y * HEIGHT); ++y)
			for (auto x = uint32_t(low.x * WIDTH); x < uint32_t(high.x * WIDTH); ++x, ++count)
				sum += glm::dvec3(image.At(x, y));
		return glm::vec3(sum / double(count));
	}

	// A stage with a world whose water it draws.
	struct WetStage : Stage {
		ecs::Store Store{"ray-water"};
		ecs::Entity Workspace;

		WetStage() : Stage(WIDTH, HEIGHT) {
			scene::RegisterSceneClasses();
			water::RegisterWaterTypes();
			Workspace = scene::InstallServices(Store);
			View.Lighting.Direct = {1.6f, 1.5f, 1.35f};
			View.Lighting.Direction = {0.35f, -0.8f, -0.45f};
			View.Lighting.Ambient = {0.3f, 0.36f, 0.45f};
			View.Camera.FieldOfViewRadians = 1.1f;
			View.Camera.FarPlane = 3000.0f;
		}

		// Still water without a net of light on its bed, which rays do not see.
		ecs::Entity Fill(scene::WaterShape shape, glm::vec3 at, glm::vec3 size) {
			const ecs::Entity body = Store.CreateInstance(scene::WaterBodyClass(), "Water");
			auto *water = Store.GetMutable<scene::WaterBody>(body);
			water->Shape = shape;
			water->Size = {size.x, size.y, size.z};
			water->ShoreFade = 0.0f;
			Store.GetMutable<scene::Transform>(body)->Frame.Position = {at.x, at.y, at.z};
			Store.GetMutable<scene::WaterWaves>(body)->Model = scene::WaterWaveModel::Calm;
			auto *look = Store.GetMutable<scene::WaterAppearance>(body);
			look->Foam = look->Ripples = look->Caustics = look->WetShore = 0.0f;
			REQUIRE(Store.SetParent(body, Workspace));
			return body;
		}

		HdrImage Settled(const std::string &name, int frames = 40) {
			++View.Slot;
			for (int frame = 0; frame < frames; ++frame) {
				SyncWater(Fixture.Render, Store, View.WorldName);
				Draw();
			}
			const HdrImage image = Capture("image-export");
			image.Save("water-" + name);
			return image;
		}

		// The settled picture with every ray followed, of the water as it is now.
		HdrImage Truth(const std::string &name) {
			SyncWater(Fixture.Render, Store, View.WorldName);
			HdrImage image = TracedTruth(*this, 256, 6);
			image.Save("water-" + name + "-reference");
			return image;
		}

		// The scene in both presets, each with rays that meet water and with rays that do not. What
		// is seen from `low` to `high` is what `reference-trace` finds there, but for `spared`.
		void Shoot(const std::string &scene, glm::vec2 low, glm::vec2 high, float spared = 0.15f) {
			const glm::vec3 truth = Mean(Truth(scene), low, high);
			for (const char *name : {"Ray Traced Quality", "Path Traced"}) {
				Use(FullSize(name));
				const glm::vec3 seen = Mean(Settled(scene + "-" + name), low, high);
				test_support::RayWaterOff.Arm();
				const glm::vec3 before = Mean(Settled(scene + "-before-" + name), low, high);
				test_support::RayWaterOff.Disarm();
				UNSCOPED_INFO(
					scene << " " << name << ": reference " << truth.r << " " << truth.g << " " << truth.b
						  << ", seen " << seen.r << " " << seen.g << " " << seen.b
				);
				for (int channel = 0; channel < 3; ++channel)
					CHECK(std::abs(seen[channel] - truth[channel]) < spared * truth[channel] + 0.01f);
				CHECK(glm::distance(before, truth) > 2.0f * glm::distance(seen, truth));
			}
		}

		RayScene &Rays() {
			return RaySceneFor(*RendererAccess::State(Fixture.Render), View, RayUse::Light);
		}
	};

	// A basin of stones of many colours under the water at zero height, with a wall and posts
	// that stand in it at its far end.
	void Furnish(WetStage &stage, float deep) {
		for (int x = -4; x < 4; ++x)
			for (int z = -4; z < 8; ++z)
				stage.Add(
					{float(x) * 1.5f + 0.75f, -deep, -2.75f - float(z) * 1.5f},
					UPWARDS,
					{1.5f, 1.5f},
					((x + z) & 1) != 0 ? core::Color3{0.55f, 0.3f, 0.2f} : core::Color3{0.75f, 0.7f, 0.6f}
				);
		stage.Add({0, 1.0f, -13.8f}, AHEAD, {12, 2.0f + 2 * deep}, {0.65f, 0.62f, 0.58f});
		for (int post = 0; post < 4; ++post)
			stage.Add(
				{-4.5f + 3.0f * float(post), 1.5f, -13.5f},
				AHEAD,
				{0.6f, 3.0f},
				post % 2 == 0 ? core::Color3{0.8f, 0.15f, 0.1f} : core::Color3{0.1f, 0.3f, 0.7f}
			);
	}

	// A pane that bends nothing and colours nothing, so that what is seen in it differs from
	// what is seen beside it by nothing but the rays.
	void AddClearPane(WetStage &stage, core::Vector3 eye, glm::quat turn, glm::vec2 size) {
		const glm::vec3 at = glm::vec3(eye.X, eye.Y, eye.Z) + turn * glm::vec3(0, 0, -0.8f);
		AddGlass(stage, at, turn, {size, 0.02f}, {1, 1, 1}, 1.0f).IndexOfRefraction = 1.0f;
	}
}

TEST_CASE("rays meet water as the rasteriser draws it", "[render][gpu][raytrace][water][.]") {
	WetStage stage;
	Furnish(stage, 1.5f);
	const ecs::Entity lake = stage.Fill(scene::WaterShape::Rectangle, {0, 0, -5}, {12, 1.6f, 18});
	const auto look = [&](float down, glm::vec3 from) {
		stage.View.CameraFrame = core::CFrame::Angles(down, 0.0f, 0.0f);
		stage.View.CameraFrame.Position = {from.x, from.y, from.z};
	};
	const auto compare = [&](const std::string &scene, float down) {
		look(down, {0.0f, 2.2f, 0.0f});
		stage.Use(FullSize("Ray Traced Quality"));
		const HdrImage drawn = stage.Settled(scene + "-drawn");
		const HdrImage truth = stage.Truth(scene);
		const size_t rows = stage.Rows.size();
		AddClearPane(stage, stage.View.CameraFrame.Position, stage.View.CameraFrame.Rotation(), {8, 6});
		for (const char *name : {"Ray Traced Quality", "Path Traced"}) {
			stage.Use(FullSize(name));
			const HdrImage seen = stage.Settled(scene + "-pane-" + name);
			const glm::vec3 one = Mean(drawn, {0.2f, 0.4f}, {0.8f, 0.95f});
			const glm::vec3 other = Mean(seen, {0.2f, 0.4f}, {0.8f, 0.95f});
			const float error = DisplayError(seen, truth);
			UNSCOPED_INFO(
				scene << " " << name << ": drawn " << one.r << " " << one.g << " " << one.b << ", in rays "
					  << other.r << " " << other.g << " " << other.b << ", off the reference by " << error
			);
			for (int channel = 0; channel < 3; ++channel)
				CHECK(std::abs(other[channel] - one[channel]) < 0.15f * one[channel]);
			CHECK(error < 0.04f);
			test_support::RayWaterOff.Arm();
			stage.Settled(scene + "-before-" + name);
			test_support::RayWaterOff.Disarm();
		}
		stage.Rows.resize(rows);
	};
	compare("still", -1.1f);
	stage.Store.GetMutable<scene::WaterBody>(lake)->Shape = scene::WaterShape::Ellipse;
	compare("ellipse", -1.1f);
	stage.Store.GetMutable<scene::WaterBody>(lake)->Shape = scene::WaterShape::Rectangle;
	auto *waves = stage.Store.GetMutable<scene::WaterWaves>(lake);
	waves->Model = scene::WaterWaveModel::Swell;
	waves->Height = 0.12f;
	waves->Length = 3.0f;
	stage.Store.GetMutable<scene::WaterAppearance>(lake)->Ripples = 1.0f;
	compare("waves", -0.9f);

	// Every place water may be met from: past real glass, in a mirror, and by an eye within.
	const size_t rows = stage.Rows.size();
	look(-0.35f, {0.0f, 1.6f, 2.0f});
	AddGlass(stage, {1.5f, 1.4f, 0.0f}, AHEAD, {3, 2.4f, 0.1f}, {0.85f, 0.95f, 0.9f}, 0.1f);
	stage.Shoot("window", {0.55f, 0.35f}, {0.95f, 0.7f});
	stage.Rows.resize(rows);

	const auto mirror = [&](glm::vec3 at, glm::quat turn, glm::vec2 size) {
		scene::DrawInstance &row = stage.Add(at, turn, size, {0.95f, 0.95f, 0.95f});
		row.RoughnessMap = core::Name("stage.black");
		row.MetalnessMap = core::Name("stage.white");
		row.SpecularFactor = 1.0f;
	};
	// Seen from the far end, with its back to the lake.
	look(-0.1f, {0.0f, 1.3f, 5.0f});
	mirror({0, 1.6f, 1.0f}, glm::angleAxis(0.0f, glm::vec3(0, 1, 0)), {5, 3});
	stage.Store.GetMutable<scene::Transform>(lake)->Frame.Position = {0, 0, 7};
	stage.Shoot("mirror", {0.25f, 0.5f}, {0.75f, 0.64f});
	stage.Rows.resize(rows);
	stage.Store.GetMutable<scene::Transform>(lake)->Frame.Position = {0, 0, -5};

	look(0.25f, {0.0f, -0.9f, 1.0f});
	AddGlass(
		stage, {1.2f, -0.6f, -2.0f}, glm::angleAxis(0.4f, glm::vec3(0, 1, 0)), {1, 1, 1}, {1, 1, 1}, 1.0f
	);
	stage.Shoot("under", {0.6f, 0.45f}, {0.78f, 0.62f}, 0.4f);
	stage.Rows.resize(rows);
}

TEST_CASE("rays meet water in a tank and the sea to its horizon", "[render][gpu][raytrace][water][.]") {
	WetStage stage;
	// A tank on a table before a wall, with a stripe that stands half out of the water.
	stage.Add({0, -1, -4}, UPWARDS, {10, 10}, {0.5f, 0.4f, 0.32f});
	stage.Add({0, 1.5f, -7}, AHEAD, {10, 5}, {0.7f, 0.7f, 0.66f});
	stage.Add(
		{0.3f, 0.1f, -4.2f}, glm::angleAxis(0.5f, glm::vec3(0, 0, 1)), {0.25f, 2.2f}, {0.9f, 0.3f, 0.05f}
	);
	const core::Color3 glass{0.9f, 0.97f, 0.95f};
	const float thick = 0.06f;
	AddGlass(stage, {0, 0, -3}, AHEAD, {3, 2, thick}, glass, 0.1f);
	AddGlass(stage, {0, 0, -5}, AHEAD, {3, 2, thick}, glass, 0.1f);
	// A pane's end that lies on its neighbour is seen as one that reaches into it: light crosses
	// the two borders as one.
	const auto sides = [&](float reach) {
		for (const float side : {-1.5f, 1.5f})
			AddGlass(stage, {side, 0, -4}, AHEAD, {thick, 2, 2 - thick + reach}, glass, 0.1f);
	};
	stage.View.CameraFrame = core::CFrame::Angles(-0.28f, -0.35f, 0.0f);
	stage.View.CameraFrame.Position = {-1.2f, 1.1f, 0.0f};
	stage.Use(FullSize("Ray Traced Quality"));
	const auto differ = [](const HdrImage &one, const HdrImage &other) {
		int count = 0;
		for (uint32_t y = 0; y < HEIGHT; ++y)
			for (uint32_t x = 0; x < WIDTH; ++x)
				if (glm::distance(glm::vec3(one.At(x, y)), glm::vec3(other.At(x, y))) > 0.1f) ++count;
		return count;
	};
	sides(0.004f);
	const HdrImage joined = stage.Settled("panes-joined");
	stage.Rows.resize(stage.Rows.size() - 2);
	sides(0.0f);
	const int stray = differ(joined, stage.Settled("panes-touching"));
	INFO("pixels unlike where panes touch " << stray);
	CHECK(stray < 25);

	// Its water reaches a little into the panes.
	const ecs::Entity tank = stage.Fill(scene::WaterShape::Rectangle, {0, 0.5f, -4}, {2.98f, 1.48f, 1.98f});
	stage.Shoot("tank", {0.32f, 0.5f}, {0.65f, 0.72f});
	// Water that ends right at the panes is the same water.
	stage.Use(FullSize("Ray Traced Quality"));
	const HdrImage reaches = stage.Settled("tank-reaches");
	stage.Store.GetMutable<scene::WaterBody>(tank)->Size = {2.94f, 1.48f, 1.94f};
	const float apart = DisplayError(stage.Settled("tank-flush"), reaches);
	INFO("off by " << apart << " where water ends at the panes");
	CHECK(apart < 0.03f);
	CHECK(stage.Rays().WaterBodies == 1);
	stage.Store.DestroyInstance(tank);
	stage.Settled("tank-empty", 2);
	CHECK(stage.Rays().WaterBodies == 0);

	stage.Rows.clear();
	const ecs::Entity sea = stage.Fill(scene::WaterShape::Ocean, {0, 0, 0}, {64, 20, 64});
	auto *waves = stage.Store.GetMutable<scene::WaterWaves>(sea);
	waves->Model = scene::WaterWaveModel::Swell;
	waves->Height = 0.8f;
	waves->Length = 25.0f;
	stage.Store.GetMutable<scene::WaterAppearance>(sea)->Ripples = 1.0f;
	stage.Add({-3, 1, -12}, AHEAD, {1, 6}, {0.8f, 0.2f, 0.1f});
	AddGlass(stage, {1.5f, 3.0f, -3.0f}, AHEAD, {3, 2.6f, 0.1f}, {0.85f, 0.95f, 0.9f}, 0.1f);
	stage.View.CameraFrame = core::CFrame::Angles(-0.05f, 0.0f, 0.0f);
	stage.View.CameraFrame.Position = {0.0f, 3.0f, 0.0f};
	stage.Shoot("sea", {0.55f, 0.55f}, {0.95f, 0.8f});
}

TEST_CASE(
	"rays leave drawn water as it is and hold the bodies that show", "[render][gpu][raytrace][water][.]"
) {
	WetStage stage;
	const auto bytes = [](const HdrImage &one, const HdrImage &other) { return one.Pixels == other.Pixels; };
	for (int x = -4; x < 4; ++x)
		for (int z = -4; z < 8; ++z)
			stage.Add(
				{float(x) * 1.5f + 0.75f, -1.5f, -2.75f - float(z) * 1.5f},
				UPWARDS,
				{1.5f, 1.5f},
				((x + z) & 1) != 0 ? core::Color3{0.55f, 0.3f, 0.2f} : core::Color3{0.75f, 0.7f, 0.6f}
			);
	stage.View.CameraFrame = core::CFrame::Angles(-0.7f, 0.0f, 0.0f);
	stage.View.CameraFrame.Position = {0.0f, 2.2f, 1.0f};
	// A lake over the whole bed that the eye sees itself, from over it and from within, is the
	// picture it was.
	const ecs::Entity lake = stage.Fill(scene::WaterShape::Rectangle, {0, 0, -5}, {14, 1.6f, 20});
	for (const float high : {2.2f, -0.7f}) {
		stage.View.CameraFrame.Position.Y = high;
		for (const char *name : {"Ray Traced Quality", "Path Traced"}) {
			stage.Use(FullSize(name));
			const HdrImage wet = stage.Settled("seen", 12);
			CHECK(stage.Rays().WaterBodies == 1);
			test_support::RayWaterOff.Arm();
			const HdrImage dry = stage.Settled("seen-dry", 12);
			CHECK(stage.Rays().WaterBodies == 0);
			test_support::RayWaterOff.Disarm();
			INFO(name << " from " << high);
			CHECK(bytes(wet, dry));
		}
	}

	// What is held follows the body, and a broken one is none.
	const RendererAccess::Impl &state = *RendererAccess::State(stage.Fixture.Render);
	const auto held = [&] {
		SyncWater(stage.Fixture.Render, stage.Store, stage.View.WorldName);
		stage.Draw();
		return RayWatersOf(state, stage.View);
	};
	const auto size = [&](glm::vec3 to) {
		stage.Store.GetMutable<scene::WaterBody>(lake)->Size = {to.x, to.y, to.z};
	};
	stage.Store.GetMutable<scene::Transform>(lake)->Frame.Position = {3, 1, -7};
	size({6, 2, 8});
	RayWaters waters = held();
	REQUIRE(waters.Counts.x == 1);
	CHECK(waters.Bodies[0].Place == glm::vec4(3, 1, -7, 2));
	CHECK(glm::vec2(waters.Bodies[0].Extent) == glm::vec2(3, 4));
	const float broken = std::numeric_limits<float>::quiet_NaN(),
				endless = std::numeric_limits<float>::infinity();
	for (const glm::vec3 to :
		 {glm::vec3(0), glm::vec3(6, 0, 8), glm::vec3(6, -2, 8), glm::vec3(broken), glm::vec3(endless)}) {
		size(to);
		waters = held();
		INFO("size " << to.x << " " << to.y << " " << to.z << " held " << waters.Counts.x);
		for (uint32_t body = 0; body < waters.Counts.x; ++body) {
			CHECK(waters.Bodies[body].Place.w > 0.0f);
			CHECK(waters.Bodies[body].Place.w < 1e9f);
			CHECK(waters.Bodies[body].Extent.x > 0.0f);
			CHECK(waters.Bodies[body].Extent.x < 1e9f);
		}
	}
	size({6, 2, 8});

	// Of more than fit, the ones that look the largest, and a sea before all.
	for (int pond = 0; pond < 9; ++pond)
		stage.Fill(scene::WaterShape::Ellipse, {0, 0, -30.0f - 10.0f * float(pond)}, {4, 1, 4});
	waters = held();
	CHECK(waters.Counts.x == MOST_RAY_WATERS);
	CHECK(waters.Bodies[0].Place.x == 3.0f);
	for (uint32_t body = 1; body < MOST_RAY_WATERS; ++body)
		CHECK(waters.Bodies[body].Place.z == -20.0f - 10.0f * float(body));
	stage.Fill(scene::WaterShape::Ocean, {0, -40, 0}, {64, 20, 64});
	waters = held();
	CHECK(waters.Counts.x == MOST_RAY_WATERS);
	CHECK(waters.Bodies[0].Place.y == -40.0f);
}
