// The sun's shadows over sixteen kilometres of hills with a forest and a village on
// them: that a tree or a house some hundred metres off still darkens the ground.

#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "StageFixture.hpp"
#include "foliage/FoliageShapes.hpp"
#include "impostor/ImpostorLibrary.hpp"
#include "nodes/SunCasters.hpp"
#include "raytrace/PathTracer.hpp"
#include "raytrace/WideLand.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>

using namespace engine;
using namespace engine::render;
using namespace engine::render::test;

TEST_SUITE_ID("engine.render.sunwideland")
TEST_DEPENDS("engine.render.suncasters")

namespace {
	FoliageShape HouseShape() {
		FoliageShape shape;
		const FoliageShape::Colour wall{0.8f, 0.76f, 0.68f}, roof{0.5f, 0.2f, 0.14f};
		shape.Box({-4.5f, 0.0f, -3.5f}, {4.5f, 4.2f, 3.5f}, wall);
		const core::Vector3 a{-4.9f, 4.0f, 3.9f}, b{4.9f, 4.0f, 3.9f}, c{4.9f, 7.4f, 0.0f},
			d{-4.9f, 7.4f, 0.0f};
		const core::Vector3 e{4.9f, 4.0f, -3.9f}, f{-4.9f, 4.0f, -3.9f};
		shape.Quad({a, b, c, d}, roof);
		shape.Quad({e, f, d, c}, roof);
		shape.Quad({b, e, c, c}, wall);
		shape.Quad({f, a, d, d}, wall);
		return shape.Finish();
	}

	// A forest ahead of the origin, down -Z, and a village behind it.
	struct WideStage : Stage {
		WideStage(uint32_t width, uint32_t height) : Stage(width, height) {
			const WideLand land(Fixture.Render, 0);
			Rows = land.Rows;
			const FoliageShape tree = FoliageTreeShape(9), house = HouseShape();
			REQUIRE(Fixture.Render.AddMesh(core::Name("wide.tree"), tree.Mesh));
			REQUIRE(Fixture.Render.AddMesh(core::Name("wide.house"), house.Mesh));
			FoliageChance chance{41};
			const auto stand = [&](const char *mesh,
								   const assets::MeshData &shape,
								   float x,
								   float z,
								   float size,
								   core::Color3 colour) {
				scene::DrawInstance row;
				row.Source = Rows.size() + 1;
				row.Mesh = core::Name(mesh);
				row.Texture = core::Name("stage.white");
				row.HalfExtent = (shape.Maximum - shape.Minimum) * (0.5f * size);
				row.Frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
				row.Frame.Position = {x, WideLand::Height(x, z) + row.HalfExtent.Y - 0.1f, z};
				row.Tint = colour;
				row.SpecularFactor = 0.0f;
				row.LodImpostorDistance = 80.0f;
				Rows.push_back(row);
			};
			const auto plant = [&](float x, float z) {
				const float green = chance(0.8f, 1.2f);
				stand("wide.tree", tree.Mesh, x, z, chance(1.3f, 2.1f), {0.13f * green, 0.3f * green, 0.07f});
			};
			for (float z = -30.0f; z > -1500.0f; z -= 13.0f)
				for (float x = -500.0f; x < 500.0f; x += 13.0f) {
					const float at = x + chance(-5.0f, 5.0f), along = z + chance(-5.0f, 5.0f);
					// Clearings, and a ride down the middle.
					const float thick = std::sin(at * 0.021f) + std::sin(along * 0.017f + at * 0.006f);
					if (std::abs(at) > 14.0f && thick > chance(-1.0f, 1.0f)) plant(at, along);
				}
			for (float z = 30.0f; z < 1200.0f; z += 34.0f)
				for (float x = -340.0f; x < 340.0f; x += 34.0f) {
					const float at = x + chance(-6.0f, 6.0f), along = z + chance(-6.0f, 6.0f);
					const float shade = chance(0.75f, 1.0f);
					if (std::abs(at) > 9.0f)
						stand(
							"wide.house", house.Mesh, at, along, 1.0f, {shade, shade * 0.85f, shade * 0.7f}
						);
					if (chance(0.0f, 1.0f) > 0.5f) plant(at + 17.0f, along + 12.0f);
				}
			View.Camera.FieldOfViewRadians = 1.0f;
			View.Camera.FarPlane = 12'000.0f;
			View.Lighting.Direct = {2.2f, 2.0f, 1.8f};
			View.Lighting.Direction = core::Vector3{0.75f, -0.5f, 0.15f}.Unit();
			View.Lighting.Ambient = View.Lighting.OutdoorAmbient = {0.4f, 0.5f, 0.7f};
			Use(Raster());
		}

		// @param turn Zero looks at the forest, half a turn at the village.
		void Look(float turn, float up, float ahead = 0.0f) {
			View.CameraFrame = core::CFrame::Angles(0.0f, turn, 0.0f) *
							   core::CFrame::Angles(up > 10.0f ? -0.22f : -0.03f, 0.0f, 0.0f);
			const float z = turn == 0.0f ? -ahead : ahead;
			View.CameraFrame.Position = {0.0f, WideLand::Height(0.0f, z) + up, z};
		}

		// Until every impostor in view has been drawn into its atlas.
		void Settle() {
			for (int frame = 0; frame < 900; ++frame) {
				Draw();
				const auto &library = RendererAccess::State(Fixture.Render)->Impostors;
				const auto &sun = RendererAccess::State(Fixture.Render)->SunPicks;
				if (frame > 8 && (library == nullptr || library->WorkSignature() == 0) &&
					(sun == nullptr || sun->Shapes().Waiting() == 0))
					break;
				SDL_Delay(1);
			}
		}

		// The same view with a ray for every shadow.
		HdrImage Truth() {
			const core::Name pipeline = View.Pipeline;
			const size_t slot = View.Slot;
			View.Pipeline = core::Name("truth");
			View.Slot = 20;
			Use(BeforeOutput(
					graph::Write(graph::DefaultPbrDocument()),
					"resource \"radiance\" storage RGBA16F\nnode \"reference\" \"reference-trace\" view\n"
					"reads \"view-camera\" \"camera\"\nwrites \"radiance\" \"radiance\"\n"
					"set \"samples-per-frame\" \"16\"\nset \"noise-target\" \"0\"\n"
					"set \"sample-target\" \"128\"\nset \"max-bounces\" \"2\"\n"
				) +
				ExportNode("image-export", "radiance"));
			const auto settled = [this] {
				return ReferenceStateOf(Fixture.Render, View.Slot, core::Name("reference")).Phase ==
					   ReferencePhase::Converged;
			};
			for (int frame = 0; frame < 400 && (frame < 2 || !settled()); ++frame)
				Draw();
			CHECK(settled());
			HdrImage image = Capture("image-export");
			View.Pipeline = pipeline;
			View.Slot = slot;
			return image;
		}

		float &FarTexels() {
			return RendererAccess::State(Fixture.Render)->SunPicks->FarTexels;
		}
	};
}

TEST_CASE("a house some hundred metres off darkens the ground of a wide land", "[render][shadow][gpu]") {
	WideStage stage(480, 270);
	stage.Look(std::numbers::pi_v<float>, 55.0f);
	stage.Settle();
	const auto &state = RendererAccess::State(stage.Fixture.Render);
	CHECK(state->Beams.SunCascade.z == 1.0f);
	CHECK(state->BeamMaps == 2);
	const HdrImage lit = stage.Capture("image-export");
	// Without the middle map only the things about the eye still have a shadow.
	const auto things = std::ranges::find_if(stage.Rows, [](const scene::DrawInstance &row) {
		return row.Mesh == core::Name("wide.tree") || row.Mesh == core::Name("wide.house");
	});
	const auto bareBeyond = [&](float reach) {
		for (auto row = things; row != stage.Rows.end(); ++row)
			row->CastShadow = std::abs(row->Frame.Position.Z) < reach;
		stage.Draw();
		return stage.Capture("image-export");
	};
	const HdrImage close = bareBeyond(150.0f), further = bareBeyond(700.0f);
	const float all = DisplayError(close, lit), last = DisplayError(further, lit);
	INFO("shadows past 150 m " << all << ", past 700 m " << last);
	CHECK(all > 0.01f);
	CHECK(last > 0.0005f);
}

TEST_CASE("pictures of a forest and a village in a wide land", "[.][render][sunline][gpu]") {
	WideStage stage(960, 540);
	struct Place {
		const char *Name;
		float Turn, Up;
	};
	const float back = std::numbers::pi_v<float>;
	for (const Place &place :
		 {Place{"forest-eye", 0.0f, 1.7f},
		  Place{"forest-hill", 0.0f, 55.0f},
		  Place{"village-eye", back, 1.7f},
		  Place{"village-hill", back, 55.0f},
		  // Where the middle map ends, a kilometre off, is in plain sight from up there.
		  Place{"forest-high", 0.0f, 260.0f},
		  Place{"village-high", back, 260.0f}}) {
		stage.Look(place.Turn, place.Up);
		stage.Settle();
		for (const float texels : {0.0f, 1.0f}) {
			stage.FarTexels() = texels;
			stage.Draw();
			stage.Capture("image-export").Save(std::string(place.Name) + (texels > 0.0f ? "-now" : "-all"));
		}
		stage.Truth().Save(std::string(place.Name) + "-truth");
	}
}

TEST_CASE("a walk through a forest in a wide land", "[.][render][sunwalk][gpu]") {
	WideStage stage(640, 360);
	stage.Look(0.0f, 55.0f);
	stage.Settle();
	for (int step = 0; step < 24; ++step) {
		stage.Look(0.0f, 55.0f, float(step) * 5.0f);
		stage.Draw();
		const std::string number = std::to_string(100 + step);
		stage.Capture("image-export").Save("walk-" + number);
	}
}
