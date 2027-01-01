// How far the wind leans plants round a planet, in the picture, in the shadows and in the motion
// vectors, held against the same plant in a flat world.

#include "../StageFixture.hpp"
#include "../upscale/UpscaleFrame.hpp"
#include "FoliageShapes.hpp"
#include "RendererAccess.hpp"
#include "foliage/FoliageDevice.hpp"
#include "impostor/ImpostorLibrary.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/testing/Suite.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.foliagewind")
TEST_DEPENDS("engine.render.foliagepicture")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	// Both waves of a gust in a wind of 10 m/s go round a whole number of times in as many seconds, so
	// a mean over them does not hang on where in the field a plant stands.
	constexpr double ROUND_SECONDS = 20.0 * std::numbers::pi;
	constexpr int SAMPLES = 50;
	constexpr float LEANS = 0.6f;

	// A thin stem with a red crown on it, over a pale floor, on some side of a ball or in a flat world.
	struct Blown {
		Stage Scene{160, 160};
		ecs::Store Store{"foliage-wind"};
		std::vector<FoliageFieldView> Views;
		core::CFrame Turn;
		double Clock = 0.0;
		ecs::Entity Species;

		// @param wind Along which it blows there, over X and Z, as an author tells it.
		Blown(const std::optional<core::Vector3> &up, const core::Vector3 &wind, float radius = 60'000.0f) {
			scene::RegisterSceneClasses();
			const ecs::Entity field = Store.CreateInstance(scene::FoliageFieldClass(), "Field");
			Species = Store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
			Store.SetParent(Species, field);
			auto &look = *Store.GetMutable<scene::FoliageSpecies>(Species);
			look.Meshes[0] = core::Name("wind.tree");
			look.WindFlutter = look.AlphaCutoff = look.Translucency = 0.0f;
			look.WindStrength = LEANS;
			FoliageShape tree;
			tree.Box({-0.04f, 0.0f, -0.04f}, {0.04f, 1.9f, 0.04f}, {0.0f, 0.1f, 0.4f});
			tree.Box({-0.3f, 1.7f, -0.3f}, {0.3f, 2.1f, 0.3f}, {0.9f, 0.02f, 0.02f});
			tree.Finish();
			// Without a sway of its own it leans as its species says.
			tree.Mesh.Attributes[1].clear();
			REQUIRE(Scene.Fixture.Render.AddMesh(look.Meshes[0], tree.Mesh));
			REQUIRE(
				scene::AddFoliage(
					Store, field, core::Name("Tree"), {{scene::MakeFoliageInstance(core::CFrame({0, 0, 0}))}}
				)
			);
			View &view = Scene.View;
			view.Wind = wind;
			if (up) {
				// X down the wind: that turns about the axis whose east it is told by.
				const core::Vector3 axis = core::Vector3{wind.Z, wind.X, 0.0f}.Unit();
				Turn = core::CFrame::FromMatrix({}, axis.Cross(*up).Unit(), *up);
				scene::PlanetSet &planets = view.Lighting.EnvironmentState.Planets;
				planets.Count = 1;
				planets.Bodies[0].Planet.Radius = radius;
				planets.Bodies[0].Planet.HasAir = planets.Bodies[0].Planet.HasSea = false;
				planets.Bodies[0].Middle = {
					-double(radius) * double(up->X),
					-double(radius) * double(up->Y),
					-double(radius) * double(up->Z)
				};
			}
			Store.Set(field, scene::Transform{Turn});
			view.Lighting.Ambient = view.Lighting.OutdoorAmbient = {0.3f, 0.3f, 0.3f};
			view.Lighting.Direct = {1.0f, 1.0f, 1.0f};
			view.Lighting.Direction = Turn.VectorToWorldSpace(core::Vector3{0.0f, -1.0f, 0.75f}.Unit());
			Scene.Add({0, 0, 0}, UPWARDS, {40, 40}, {0.7f, 0.9f, 0.9f});
			Scene.Rows[0].Frame = Turn * Scene.Rows[0].Frame;
			CollectFoliage(Store, Views);
			view.Foliage = Views;
			Scene.Use(Raster());
			Look({0.0f, 1.0f, 6.0f}, {0.0f, 1.0f, 0.0f}, 1.0f);
		}

		// @param lens How much longer than the picture's own the lens is.
		void Look(const core::Vector3 &eye, const core::Vector3 &at, float lens) {
			Scene.View.CameraFrame = Turn * core::CFrame::LookAt(eye, at);
			Scene.View.Camera.FieldOfViewRadians = 2.0f * std::atan(0.4f / lens);
		}

		void At(double seconds) {
			Scene.Fixture.Render.SetAnimationTime(Clock = seconds);
		}

		// Waits until the far picture of the tree is baked, and shows it from here on.
		void Far() {
			Store.GetMutable<scene::FoliageSpecies>(Species)->ImpostorDistance = 0.5f;
			CollectFoliage(Store, Views);
			Scene.View.Foliage = Views;
			Scene.Draw();
			const RendererAccess::Impl &state = *RendererAccess::State(Scene.Fixture.Render);
			for (int tries = 0; tries < 900 && state.Foliage->Counts().Impostors == 0; ++tries) {
				Scene.Draw();
				SDL_Delay(1);
			}
			REQUIRE(state.Impostors->Refused() == 0);
			REQUIRE(state.Foliage->Counts().Impostors == 1);
		}
	};

	struct Middle {
		glm::dvec2 At{0.0};
		double Pixels = 0.0;
	};
	template <class Counts> Middle MiddleOf(const HdrImage &image, const Counts &counts) {
		Middle middle;
		for (uint32_t y = 0; y < image.Height; ++y)
			for (uint32_t x = 0; x < image.Width; ++x)
				if (counts(image.At(x, y))) middle.At += glm::dvec2(x, y), middle.Pixels += 1.0;
		middle.At /= std::max(middle.Pixels, 1.0);
		return middle;
	}
	bool IsCrown(const glm::vec3 &pixel) {
		return pixel.r > 0.08f && pixel.r > 3.0f * pixel.g;
	}
	// Where the crown stands over a round of the gusts, in pixels: the mean from the side and from
	// above, and that of its shadow from above.
	struct Leaned {
		glm::dvec2 Side{0.0}, Above{0.0}, Shade{0.0};
	};
	Leaned LeanOf(Blown &blown, const std::string &name) {
		Leaned leaned;
		const auto time = [](int sample) { return 100.0 + ROUND_SECONDS * double(sample) / SAMPLES; };
		for (const bool above : {false, true}) {
			if (above)
				blown.Look({0.0f, 9.0f, 0.01f}, {0.0f, 0.0f, 0.0f}, 1.0f);
			else
				blown.Look({0.0f, 1.0f, 6.0f}, {0.0f, 1.0f, 0.0f}, 1.0f);
			blown.At(time(0));
			blown.Scene.Draw();
			for (int sample = 0; sample < SAMPLES; ++sample) {
				blown.At(time(sample));
				const HdrImage image = blown.Scene.Capture("image-export");
				if (sample == 20) image.Save((above ? "wind-above-" : "wind-side-") + name);
				const Middle crown = MiddleOf(image, IsCrown);
				REQUIRE(crown.Pixels > 100.0);
				(above ? leaned.Above : leaned.Side) += crown.At / double(SAMPLES);
				if (!above) continue;
				// Nothing stands over the corner of the floor.
				const float lit = image.At(0, 0).g;
				const Middle shade = MiddleOf(image, [&](const glm::vec3 &pixel) {
					return !IsCrown(pixel) && pixel.r > 0.5f * pixel.g && pixel.g < 0.75f * lit;
				});
				REQUIRE(shade.Pixels > 100.0);
				leaned.Shade += shade.At / double(SAMPLES);
			}
		}
		return leaned;
	}

	// Checks the motion vectors of the crown against the way it goes in a third of a second. A frame of
	// this method lies up to half a pixel off, and the next one elsewhere.
	void CheckMotion(Blown &blown) {
		const std::string both = UpscaledFrame("temporal", 1.0f) + ExportNode("velocity-export", "velocity") +
								 ExportNode("image-export", "wormholed");
		blown.Scene.Use(both);
		blown.Look({0.0f, 1.0f, 6.0f}, {0.0f, 1.0f, 0.0f}, 1.0f);
		double fastest = 0.0;
		glm::dvec2 off{0.0};
		for (int sample = 0; sample < 8; ++sample) {
			const double from = 100.0 + 1.7 * double(sample);
			blown.At(from);
			for (int frame = 0; frame < 2; ++frame)
				blown.Scene.Draw();
			const Middle before = MiddleOf(blown.Scene.Capture("image-export"), IsCrown);
			blown.At(from + 0.33);
			const HdrImage motion = blown.Scene.Capture("velocity-export");
			const HdrImage image = blown.Scene.Capture("image-export");
			const Middle after = MiddleOf(image, IsCrown);
			glm::dvec2 told{0.0};
			for (uint32_t y = 0; y < image.Height; ++y)
				for (uint32_t x = 0; x < image.Width; ++x)
					if (IsCrown(image.At(x, y)))
						told += glm::dvec2(motion.At(x, y)) * glm::dvec2(image.Width, image.Height) /
								after.Pixels;
			const glm::dvec2 went = after.At - before.At;
			INFO("went " << went.x << ", " << went.y << ", told " << told.x << ", " << told.y);
			CHECK(glm::distance(went, told) < 2.5);
			off += (went - told) / 8.0;
			fastest = std::max(fastest, glm::length(told));
		}
		INFO("off by " << off.x << ", " << off.y << " in the mean");
		CHECK(glm::length(off) < 0.6);
		CHECK(fastest > 3.0);
	}
	std::string Told(const Leaned &leaned) {
		const auto two = [](const glm::dvec2 &at) {
			return std::to_string(at.x) + ", " + std::to_string(at.y);
		};
		return "side " + two(leaned.Side) + "; above " + two(leaned.Above) + "; shade " + two(leaned.Shade);
	}
}

TEST_CASE("plants lean along the ground on every side of a planet", "[render][foliage][wind][planet][gpu]") {
	struct Side {
		const char *Name;
		core::Vector3 Up, Wind;
	};
	const Side sides[] = {
		{"equator", {1.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 0.0f}},
		{"back", {0.0f, 0.0f, -1.0f}, {6.0f, 0.0f, 8.0f}},
		// The ends of the axis of any wind lie elsewhere for one that is not from the west.
		{"south-pole", {0.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 10.0f}},
		{"south", core::Vector3{-0.5f, -0.6f, 0.4f}.Unit(), {10.0f, 0.0f, 0.0f}},
		{"north", core::Vector3{0.3f, 0.7f, -0.6f}.Unit(), {-8.0f, 0.0f, 6.0f}},
	};
	for (const bool far : {false, true}) {
		const std::string kind = far ? "far-" : "near-";
		Blown calm(std::nullopt, {});
		if (far) calm.Far();
		calm.At(100.0);
		(void)calm.Scene.Draw();
		const Middle still = MiddleOf(calm.Scene.Capture("image-export"), IsCrown);
		Blown level(std::nullopt, {10.0f, 0.0f, 0.0f});
		if (far) level.Far();
		const Leaned flat = LeanOf(level, kind + "flat");
		INFO(kind << "still " << still.At.x << ", " << still.At.y << "\nflat: " << Told(flat));
		// Some 0.33 m of the 4.8 m that fill the picture.
		CHECK(flat.Side.x - still.At.x > 7.0);
		CheckMotion(level);
		for (const Side &side : sides) {
			Blown blown(side.Up, side.Wind);
			if (far) blown.Far();
			const Leaned round = LeanOf(blown, kind + side.Name);
			INFO(side.Name << ": " << Told(round));
			CHECK(glm::distance(round.Side, flat.Side) < 0.5);
			CHECK(glm::distance(round.Above, flat.Above) < 0.5);
			CHECK(glm::distance(round.Shade, flat.Shade) < 0.7);
			CheckMotion(blown);
		}
	}
}

TEST_CASE("a plant leans alike wherever the eye is", "[render][foliage][wind][planet][gpu]") {
	// A ball so small that the ground of one eye lies 15 degrees off that of the other: what trails are
	// told by is turned between them, and the line on which turns begin again runs through the plant.
	const core::Vector3 up{0.0f, 0.0f, -1.0f};
	Blown blown(up, {10.0f, 0.0f, 0.0f}, 150.0f);
	double most = 0.0, least = 1e9;
	for (int sample = 0; sample < 24; ++sample) {
		blown.At(100.0 + 0.37 * double(sample));
		glm::dvec2 seen[4];
		for (int eye = 0; eye < 4; ++eye) {
			const float away = eye < 2 ? 6.0f : 40.0f;
			blown.Look({eye % 2 == 0 ? -0.05f : 0.05f, 1.0f, away}, {0.0f, 1.0f, 0.0f}, away / 6.0f);
			(void)blown.Scene.Draw();
			seen[eye] = MiddleOf(blown.Scene.Capture("image-export"), IsCrown).At;
		}
		INFO("sample " << sample);
		// The nearer eye sees more of the sides of the crown.
		CHECK(glm::distance(seen[1], seen[0]) < 0.8);
		CHECK(glm::distance(seen[3], seen[2]) < 0.8);
		CHECK(glm::distance(seen[2], seen[0]) < 1.5);
		most = std::max(most, seen[0].x), least = std::min(least, seen[0].x);
	}
	CHECK(most - least > 5.0);
}

TEST_CASE("the wind turns without moving the gusts from the eye", "[render][foliage][wind][planet]") {
	scene::PlanetSet::Body ball;
	ball.Planet.Radius = 1.0e6f;
	const core::Vector3 eye{3.0f, 2.0f, -7.0f};
	const core::Vector3 up = core::Vector3{0.6f, -0.5f, 0.62f}.Unit();
	ball.Middle = {-1.0e6 * double(up.X), -1.0e6 * double(up.Y), -1.0e6 * double(up.Z)};
	// The axis of the clouds, along which nothing blows, and of length one with what goes out from it.
	const FoliageRound round = FoliageRound::Of(ball, eye, {1.0f, 0.0f});
	CHECK(glm::distance(glm::vec3(round.Axis), glm::vec3(0.0f, 1.0f, 0.0f)) < 1e-6f);
	CHECK(std::abs(std::hypot(double(round.Axis.w), double(round.Out.w)) - 1.0e6) < 20.0);
	// A step along the ground is that step in the field, where the ball is as wide as at its middle.
	const auto fields = [&](const core::Vector3 &by) {
		const FoliageRound next = FoliageRound::Of(ball, eye + by, {1.0f, 0.0f});
		return glm::dvec2{
			std::remainder(double(next.At.x) - double(round.At.x), FoliageRound::AHEAD),
			std::remainder(double(next.At.y) - double(round.At.y), FoliageRound::ACROSS)
		};
	};
	const double ring = double(round.Out.w) / 1.0e6;
	const glm::vec3 east = glm::cross(glm::vec3(round.Axis), glm::vec3(round.Out));
	const core::Vector3 ahead{east.x, east.y, east.z}, across = ahead.Cross(up);
	CHECK(glm::distance(fields(ahead * 50.0f), glm::dvec2(50.0 / ring, 0.0)) < 0.05);
	CHECK(glm::distance(fields(across * 50.0f), glm::dvec2(0.0, 50.0)) < 0.05);
}
