// Woods that shade themselves and the land beside them kilometres away: as far as
// `Lighting.ShadowDistance` says, in a map that is kept while nothing changes.

#include "RendererAccess.hpp"
#include "StageFixture.hpp"
#include "foliage/FoliageDevice.hpp"
#include "foliage/FoliageShapes.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/render/pipeline/PipelineRecords.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <functional>
#include <string>
#include <vector>

using namespace engine;
using namespace engine::render;
using namespace engine::render::test;

TEST_SUITE_ID("engine.render.sunfarwoods")
TEST_DEPENDS("engine.render.sunmapskept")

namespace {
	// The wide maps some frames drew.
	struct Drawn {
		size_t Far = 0, Middle = 0, Outer = 0;
		bool operator==(const Drawn &) const = default;
	};

	// Open land with a hedge of trees across the view, 1400 metres off, under a sun that stands
	// behind it: its shade falls towards the camera.
	struct WoodStage : Stage {
		static constexpr float AWAY = 1400.0f;
		ecs::Store Store{"sun-far-woods"};
		ecs::Entity Field = ecs::NULL_ENTITY;
		std::vector<FoliageFieldView> Fields;

		// @param across Half the side of the land.
		explicit WoodStage(float across) : Stage(480, 270) {
			Use(Raster());
			// Not on the edge of a step on any axis.
			View.CameraFrame = core::CFrame::LookAt({2.0f, 130.0f, 2.0f}, {0.0f, 0.0f, -AWAY});
			View.Camera.FarPlane = 20'000.0f;
			View.Camera.FieldOfViewRadians = 0.15f;
			View.Lighting.Direct = {1.4f, 1.4f, 1.4f};
			View.Lighting.Direction = core::Vector3{0.0f, -0.45f, 0.9f}.Unit();
			View.Lighting.Ambient = View.Lighting.OutdoorAmbient = {0.15f, 0.15f, 0.15f};
			scene::DrawInstance ground;
			ground.Source = 1;
			ground.Texture = core::Name("stage.white");
			ground.Frame.Position = {0.0f, -0.5f, 0.0f};
			ground.HalfExtent = {across, 0.5f, across};
			ground.Tint = {0.5f, 0.5f, 0.5f};
			ground.SpecularFactor = 0.0f;
			Rows.push_back(ground);

			scene::RegisterSceneClasses();
			Field = Store.CreateInstance(scene::FoliageFieldClass(), "Wood");
			Store.Set(Field, scene::Transform{});
			const ecs::Entity oak = Store.CreateInstance(scene::FoliageSpeciesClass(), "Oak");
			Store.SetParent(oak, Field);
			REQUIRE(Fixture.Render.AddMesh(core::Name("woods.oak"), FoliageTreeShape(24).Mesh));
			auto &look = *Store.GetMutable<scene::FoliageSpecies>(oak);
			look.Meshes[0] = core::Name("woods.oak");
			look.AlphaCutoff = 0.0f;
			look.ImpostorDistance = -1.0f;
			Plant(-AWAY);
		}

		void Plant(float z) {
			std::vector<scene::FoliageInstance> trees;
			for (float x = -200.0f; x <= 200.0f; x += 5.0f) {
				core::CFrame at;
				at.Position = {x, 0.0f, z};
				trees.push_back(scene::MakeFoliageInstance(at, 2.0f, {1.0f, 1.0f, 1.0f}, 1.0f, 0.3f));
			}
			REQUIRE(scene::AddFoliage(Store, Field, core::Name("Oak"), trees));
			CollectFoliage(Store, Fields);
			View.Foliage = Fields;
		}

		Drawn Frames(int count) {
			AskRenderHooks(
				Fixture.Render, core::HookConsumer::Host, core::HookMask(core::HookFamily::Render)
			);
			const uint64_t before = LatestRenderRecord(Fixture.Render);
			for (int frame = 0; frame < count; ++frame)
				REQUIRE(Draw().Submitted);
			Drawn drawn;
			for (const RenderNodeRecord &node : RenderNodeRecords(Fixture.Render, before)) {
				if (node.Boundary != RenderBoundary::Pass) continue;
				drawn.Far += node.Name == core::Name("shadow.far");
				drawn.Middle += node.Name == core::Name("shadow.middle");
				drawn.Outer += node.Name == core::Name("shadow.outer");
			}
			return drawn;
		}

		HdrImage Shown() {
			Frames(4);
			return Capture("image-export");
		}

		// How bright the ground is on average, `before` metres on the near side of the hedge.
		float Ground(const HdrImage &image, float before) const {
			float sum = 0.0f;
			int count = 0;
			for (float x = -30.0f; x <= 30.0f; x += 1.0f) {
				const core::Vector3 seen = View.CameraFrame.PointToObjectSpace({x, 0.0f, -AWAY + before});
				const float half = std::tan(View.Camera.FieldOfViewRadians * 0.5f) * -seen.Z;
				const auto across = uint32_t(
					(seen.X / half * float(image.Height) / float(image.Width) * 0.5f + 0.5f) *
					float(image.Width)
				);
				const auto down = uint32_t((0.5f - seen.Y / half * 0.5f) * float(image.Height));
				REQUIRE(across < image.Width);
				REQUIRE(down < image.Height);
				sum += image.At(across, down).g;
				++count;
			}
			return sum / float(count);
		}
	};
}

TEST_CASE("a wood shades the ground as far off as the world asks", "[render][shadow][foliage][gpu]") {
	// A land whose far map has texels of nine metres, and one where they are three.
	for (const float across : {6500.0f, 2100.0f}) {
		INFO("land of " << across << " metres each way");
		WoodStage stage(across);
		float &distance = stage.View.Lighting.SunShadows.Distance;
		const HdrImage short_ = stage.Shown();
		const auto &state = RendererAccess::State(stage.Fixture.Render);
		CHECK(state->Beams.SunOuterRegion.x == 0.0f);
		distance = 2000.0f;
		const HdrImage far = stage.Shown();
		short_.Save("woods 512 " + std::to_string(int(across)));
		far.Save("woods 2000 " + std::to_string(int(across)));
		CHECK((state->Beams.SunOuterRegion.x > 0.0f) == (across > 4000.0f));
		const float open = stage.Ground(far, 90.0f);
		CHECK(stage.Ground(short_, 9.0f) > 0.95f * open);
		CHECK(stage.Ground(far, 9.0f) < 0.6f * open);
		CHECK(stage.Ground(short_, 90.0f) > 0.98f * open);
		// Nearer than the trees stand there is none again.
		distance = 1000.0f;
		CHECK(stage.Ground(stage.Shown(), 9.0f) > 0.95f * open);
	}
}

TEST_CASE("the map of far woods is kept until the eye is a long step on", "[render][shadow][foliage][gpu]") {
	WoodStage stage(6500.0f);
	stage.View.Lighting.SunShadows.Distance = 2048.0f;
	stage.Frames(4);
	const auto &state = RendererAccess::State(stage.Fixture.Render);
	REQUIRE(state->Beams.SunOuterRegion.x > 0.0f);
	const auto &plants = RendererAccess::State(stage.Fixture.Render)->Foliage;
	CHECK(plants->Counts().Candidates[size_t(FoliageEye::SunOuter)] == 81);
	CHECK(plants->Counts().Candidates[size_t(FoliageEye::SunFar)] == 0);
	CHECK(stage.Frames(5) == Drawn{0, 0, 0});
	core::Vector3 &eye = stage.View.CameraFrame.Position;
	{
		INFO("turning about");
		stage.View.CameraFrame = stage.View.CameraFrame * core::CFrame::Angles(0.0f, 0.02f, 0.0f);
		CHECK(stage.Frames(2) == Drawn{0, 0, 0});
	}
	{
		INFO("a short step is one of the middle map");
		eye.X += 8.0f;
		CHECK(stage.Frames(3).Outer == 0);
	}
	{
		INFO("thirty two metres on");
		eye.X += 32.0f;
		CHECK(stage.Frames(3).Outer == 1);
		CHECK(stage.Frames(3) == Drawn{0, 0, 0});
	}
	{
		INFO("a mill turns two hundred metres off, which the middle map shows, and one far off");
		scene::DrawInstance mill = stage.Rows.front();
		mill.Source = 2;
		mill.HalfExtent = {8.0f, 8.0f, 1.0f};
		for (const float away : {200.0f, 1700.0f}) {
			mill.Frame.Position = {eye.X, 9.0f, -away};
			stage.Rows.push_back(mill);
			stage.Frames(3);
			size_t outer = 0;
			for (int turn = 0; turn < 3; ++turn) {
				stage.Rows.back().Frame = stage.Rows.back().Frame * core::CFrame::Angles(0.0f, 0.0f, 0.2f);
				outer += stage.Frames(1).Outer;
			}
			CHECK(outer == (away < 1000.0f ? 0 : 3));
			stage.Rows.pop_back();
			stage.Frames(3);
		}
	}
	{
		INFO("another wood grows");
		stage.Plant(-1300.0f);
		const Drawn drawn = stage.Frames(4);
		CHECK(drawn.Outer == 1);
		// Its corners reach that far.
		CHECK(drawn.Middle == 1);
		CHECK(drawn.Far == 0);
	}
	{
		INFO("kept as it was drawn");
		const HdrImage kept = stage.Capture("image-export");
		state->ForgetSunMaps();
		CHECK(DisplayError(kept, stage.Shown()) < 1.0e-3f);
	}
}
