// Ways that were trodden through the plants, in the picture, the motion vectors and the
// traffic. `TrampleWindow.cpp` has the cells they are read from.

#include "../StageFixture.hpp"
#include "../upscale/UpscaleFrame.hpp"
#include "FoliageShapes.hpp"
#include "GrownSpecies.hpp"
#include "RendererAccess.hpp"
#include "foliage/FoliageDevice.hpp"

#include <engine/core/GpuTraffic.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/characters/Upright.hpp>
#include <engine/scene/foliage/Trample.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.render.foliagetrails")
TEST_DEPENDS("engine.render.tramplewindow")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	scene::TrampleTrail TrailOf(float seconds, uint64_t world = 5) {
		scene::TrampleTrail trail;
		trail.World = world;
		trail.Longest = seconds;
		trail.Seconds = 100.0;
		return trail;
	}

	// Walks along x in strips as `scene::StepTrample` makes them.
	void WalkOver(scene::TrampleTrail &trail, double from, double to, double z, double y = 0.0) {
		const double step = to > from ? 0.75 : -0.75;
		for (double x = from; (to - x) * step > 0.0; x += step) {
			scene::TrampleStamp stamp;
			stamp.From = {x, y, z};
			stamp.Way = {float(step), 0.0f, 0.0f};
			stamp.Side = 0.5f;
			stamp.Seconds = trail.Seconds;
			trail.Press(stamp);
		}
	}

}

namespace {
	// A floor seen from the side and slightly above, with a row of reeds or one bush on it.
	struct TrodField {
		Stage Scene{320, 200};
		ecs::Store Store{"foliage-trails"};
		ecs::Entity Field, Species;
		std::vector<FoliageFieldView> Views;
		scene::TrampleTrail Trail = TrailOf(4.0f);
		std::vector<FoliageBender> Walkers;
		double Clock = 10.0;

		explicit TrodField(const char *document = nullptr, const char *bush = nullptr) {
			scene::RegisterSceneClasses();
			Field = Store.CreateInstance(scene::FoliageFieldClass(), "Field");
			Store.Set(Field, scene::Transform{});
			Species = Store.CreateInstance(scene::FoliageSpeciesClass(), "Reed");
			Store.SetParent(Species, Field);
			auto &look = *Store.GetMutable<scene::FoliageSpecies>(Species);
			look.Meshes[0] = core::Name("trails.plant");
			look.WindStrength = look.WindFlutter = look.AlphaCutoff = 0.0f;
			look.BendStrength = 1.0f;
			look.TrailSeconds = 4.0f;
			std::vector<scene::FoliageInstance> plants;
			if (bush != nullptr) {
				REQUIRE(Scene.Fixture.Render.AddMesh(look.Meshes[0], GrownSpecies(bush)));
				plants.push_back(scene::MakeFoliageInstance(core::CFrame({0, 0, 0})));
			} else {
				FoliageShape reed;
				for (int band = 0; band < 8; ++band)
					reed.Quad(
						{core::Vector3{-0.05f, float(band) * 0.1f, 0},
						 {0.05f, float(band) * 0.1f, 0},
						 {0.05f, float(band + 1) * 0.1f, 0},
						 {-0.05f, float(band + 1) * 0.1f, 0}},
						{0.2f, 0.9f - 0.08f * float(band), 0.1f},
						true
					);
				REQUIRE(Scene.Fixture.Render.AddMesh(look.Meshes[0], reed.Finish().Mesh));
				for (int z = 0; z < 5; ++z)
					for (int x = 0; x < 40; ++x)
						plants.push_back(
							scene::MakeFoliageInstance(
								core::CFrame({float(x) * 0.25f - 4.9f, 0.0f, float(z) * 0.25f - 0.5f})
							)
						);
			}
			REQUIRE(scene::AddFoliage(Store, Field, core::Name("Reed"), plants));
			Collect();
			Scene.View.Lighting.Ambient = Scene.View.Lighting.OutdoorAmbient = {0.8f, 0.8f, 0.8f};
			Scene.View.Wind = core::Vector3{};
			Scene.View.CameraFrame = core::CFrame::LookAt({0.0f, 2.0f, 5.0f}, {0.0f, 0.6f, 0.0f});
			Scene.View.Trampled = &Trail;
			Scene.Add({0, 0, 0}, UPWARDS, {40, 40}, {0.4f, 0.2f, 0.1f});
			Scene.Use(document != nullptr ? document : Raster());
		}

		void Collect() {
			CollectFoliage(Store, Views);
			Scene.View.Foliage = Views;
		}

		void Step(double seconds = 1.0 / 60.0) {
			Trail.Seconds += seconds;
			Scene.Fixture.Render.SetAnimationTime(Clock += seconds);
			Scene.View.FoliageBenders = Walkers;
		}

		HdrImage Look(const char *node = "image-export") {
			for (int frame = 0; frame < 3; ++frame)
				Scene.Draw();
			return Scene.Capture(node);
		}

		// The pixels of the upload label in the frame that is drawn now.
		uint64_t Sent() {
			core::GpuTraffic::Reset();
			core::GpuTraffic::SetEnabled(true);
			Scene.Draw();
			core::GpuTraffic::EndFrame();
			core::GpuTrafficSample sample;
			core::GpuTraffic::Read(sample);
			core::GpuTraffic::SetEnabled(false);
			uint64_t bytes = 0;
			for (const core::GpuTrafficSource &source : sample.Sources)
				if (source.Name.starts_with("foliage")) bytes += source.Total.UploadBytes;
			return bytes;
		}
	};

	// Pixels that differ, left and right of a column.
	std::array<size_t, 2>
	Differing(const HdrImage &a, const HdrImage &b, uint32_t column, uint32_t below = 0) {
		std::array<size_t, 2> count{};
		for (uint32_t y = below; y < a.Height; ++y)
			for (uint32_t x = 0; x < a.Width; ++x)
				count[x < column ? 0 : 1] += glm::distance(a.At(x, y), b.At(x, y)) > 0.02f ? 1 : 0;
		return count;
	}
}

TEST_CASE("a trail stands after its walker left, rises and is gone", "[render][foliage][trample][gpu]") {
	TrodField field;
	const HdrImage still = field.Look();
	// Over the left half alone.
	WalkOver(field.Trail, -5.0, -0.6, 0.0);
	field.Step(0.5);
	const HdrImage walked = field.Look();
	walked.Save("trail-walked");
	// The last of them lie as far past its end as they are long.
	const auto fresh = Differing(still, walked, 195);
	INFO(fresh[0] << " pixels of the trail and " << fresh[1] << " beside it");
	CHECK(fresh[0] > 1500);
	CHECK(fresh[1] == 0);

	// It stands without a byte sent and without a pixel that moves.
	field.Step(0.4);
	(void)field.Look();
	CHECK(field.Sent() == 0);
	field.Step(0.1);
	CHECK(field.Sent() == 0);
	CHECK(DisplayError(walked, field.Look()) == 0.0f);
	CHECK_FALSE(TrampleMoves(field.Trail, field.Views));

	// Half risen, and still nothing sent.
	field.Step(1.6);
	const HdrImage rising = field.Look();
	rising.Save("trail-rising");
	CHECK(TrampleMoves(field.Trail, field.Views));
	CHECK(field.Sent() == 0);
	CHECK(DisplayError(rising, walked) > 0.01f);
	CHECK(DisplayError(rising, still) > 0.01f);
	CHECK(DisplayError(rising, still) < DisplayError(walked, still));

	field.Step(1.6);
	CHECK(DisplayError(field.Look(), still) == 0.0f);

	// Plants that keep no trail leave the same ground alone.
	WalkOver(field.Trail, -5.0, -0.6, 0.0);
	field.Step(0.5);
	CHECK(DisplayError(field.Look(), still) > 0.01f);
	field.Store.GetMutable<scene::FoliageSpecies>(field.Species)->TrailSeconds = 0.0f;
	field.Collect();
	CHECK(DisplayError(field.Look(), still) == 0.0f);
	field.Store.GetMutable<scene::FoliageSpecies>(field.Species)->TrailSeconds = 4.0f;
	field.Collect();
	field.Trail.Forget();
	field.Step(20.0);

	// Who walked on a floor above or below pressed nothing here.
	WalkOver(field.Trail, -5.0, 5.0, 0.0, 4.0);
	WalkOver(field.Trail, -5.0, 5.0, 0.0, -4.0);
	field.Step(0.5);
	CHECK(DisplayError(field.Look(), still) == 0.0f);
}

TEST_CASE("a trail is the same picture wherever the world's origin is", "[render][foliage][trample][gpu]") {
	TrodField field;
	WalkOver(field.Trail, -5.0, 0.0, 0.0);
	field.Step(0.5);
	const HdrImage before = field.Look();

	// The origin goes there, so all that is relative to it gets a place that much smaller, but
	// what was trodden is numbered from the world's zero.
	world::WorldOrigin origin = field.Scene.View.ParticleOrigin;
	origin.Steps = {3, 1, -7};
	const glm::vec3 shift = glm::vec3(3, 1, -7) * origin.Step;
	const core::Vector3 by{shift.x, shift.y, shift.z};
	field.Scene.View.ParticleOrigin = origin;
	field.Scene.View.CameraFrame.Position = field.Scene.View.CameraFrame.Position - by;
	field.Scene.Rows[0].Frame.Position = field.Scene.Rows[0].Frame.Position - by;
	field.Store.Set(field.Field, scene::Transform{core::CFrame(core::Vector3{} - by)});
	field.Collect();
	const HdrImage after = field.Look();
	after.Save("trail-origin");
	INFO("error " << DisplayError(before, after));
	CHECK(DisplayError(before, after) < 0.004f);
}

TEST_CASE(
	"a trail moves nothing while it stands and tells how it rises", "[render][foliage][trample][gpu][upscale]"
) {
	const std::string document = UpscaledFrame("temporal", 1.0f) + ExportNode("velocity-export", "velocity");
	TrodField field(document.c_str());
	const auto fastest = [&] {
		field.Step();
		const HdrImage motion = field.Scene.Capture("velocity-export");
		float most = 0.0f;
		for (const glm::vec4 &pixel : motion.Pixels)
			most = std::max(most, glm::length(glm::vec2(pixel) * glm::vec2(motion.Width, motion.Height)));
		return most;
	};
	for (int frame = 0; frame < 4; ++frame) {
		field.Step();
		field.Scene.Draw();
	}
	CHECK(fastest() == 0.0f);
	WalkOver(field.Trail, -5.0, 5.0, 0.0);
	for (int frame = 0; frame < 8; ++frame) {
		field.Step();
		field.Scene.Draw();
	}
	const float arriving = fastest();
	for (int frame = 0; frame < 30; ++frame) {
		field.Step();
		field.Scene.Draw();
	}
	const float standing = fastest();
	for (int frame = 0; frame < 100; ++frame) {
		field.Step();
		field.Scene.Draw();
	}
	const float rising = fastest();
	INFO(arriving << " arriving, " << standing << " standing, " << rising << " rising");
	CHECK(arriving > 1.0f);
	CHECK(standing == 0.0f);
	CHECK(rising > 0.05f);
	CHECK(rising < arriving);
}

TEST_CASE("a bush parts beside a body and nowhere else", "[render][foliage][trample][gpu]") {
	TrodField field(nullptr, "Hazel");
	field.Scene.View.CameraFrame = core::CFrame::LookAt({0.0f, 1.6f, 4.2f}, {0.0f, 1.1f, 0.0f});
	const HdrImage still = field.Look();
	still.Save("bush-still");
	const auto stand = [&](core::Vector3 feet, const char *name) {
		field.Walkers = {{ecs::Entity{77}, feet, 1.1f, {}, 0.45f, 1.75f}};
		// Three seconds: whoever came is there, and no twig shakes any more.
		for (int frame = 0; frame < 12; ++frame) {
			field.Step(0.25);
			field.Scene.Draw();
		}
		const HdrImage seen = field.Look();
		seen.Save(name);
		return Differing(still, seen, 160);
	};
	const auto left = stand({-0.75f, 0.0f, 0.0f}, "bush-left");
	INFO(left[0] << " left, " << left[1] << " right");
	CHECK(left[0] > 300);
	// Twigs swing towards their stem, and the longest get past it.
	CHECK(left[1] * 10 < left[0]);
	const auto right = stand({0.75f, 0.0f, 0.0f}, "bush-right");
	CHECK(right[1] > 300);
	CHECK(right[0] * 10 < right[1]);
	// In the middle of it, and over it.
	const auto within = stand({0.0f, 0.0f, 0.15f}, "bush-within");
	CHECK(within[0] > 300);
	CHECK(within[1] > 300);
	const auto over = stand({0.0f, 6.0f, 0.0f}, "bush-over");
	CHECK(over[0] + over[1] == 0);
	field.Walkers.clear();
	field.Step(3.0);
	CHECK(DisplayError(field.Look(), still) == 0.0f);
}

TEST_CASE("feet and trails bend the plants on every side of a planet", "[render][foliage][trample][gpu]") {
	// What a walker and a trail do to the reeds of a level floor, and then to the same floor turned to lie
	// on the side of a ball. The light of the two differs, so what is compared is which pixels moved.
	struct Moved {
		std::vector<bool> Trail, Feet;
	};
	const auto moved = [](const HdrImage &a, const HdrImage &b) {
		std::vector<bool> pixels(a.Pixels.size());
		for (size_t at = 0; at < pixels.size(); ++at)
			pixels[at] = glm::distance(a.Pixels[at], b.Pixels[at]) > 0.02f;
		return pixels;
	};
	const auto look = [&](const core::Vector3 &up, const char *name) {
		TrodField field;
		const core::CFrame turn = scene::UprightOf(up);
		View &view = field.Scene.View;
		view.CameraFrame = turn * view.CameraFrame;
		view.Lighting.Direction = turn.VectorToWorldSpace(view.Lighting.Direction);
		field.Scene.Rows[0].Frame = turn * field.Scene.Rows[0].Frame;
		field.Store.Set(field.Field, scene::Transform{turn});
		field.Collect();
		if (up != core::Vector3::YAxis) {
			scene::PlanetSet &planets = view.Lighting.EnvironmentState.Planets;
			planets.Count = 1;
			planets.Bodies[0].Planet.Radius = 60'000.0f;
			planets.Bodies[0].Planet.HasAir = planets.Bodies[0].Planet.HasSea = false;
			planets.Bodies[0].Middle = {-6e4 * up.X, -6e4 * up.Y, -6e4 * up.Z};
		}
		const HdrImage still = field.Look();
		scene::TrampleTrail level = TrailOf(4.0f);
		WalkOver(level, -5.0, -0.6, 0.0);
		for (uint64_t number = level.First; number < level.Next; ++number) {
			scene::TrampleStamp stamp = level.At(number);
			const core::Vector3 from =
				turn.PointToWorldSpace({float(stamp.From[0]), float(stamp.From[1]), float(stamp.From[2])});
			stamp.From = {from.X, from.Y, from.Z};
			stamp.Way = turn.VectorToWorldSpace(stamp.Way);
			field.Trail.Press(stamp);
		}
		field.Step(0.5);
		Moved result;
		const HdrImage walked = field.Look();
		walked.Save(std::string("trail-round-") + name);
		result.Trail = moved(still, walked);
		field.Trail.Forget();
		field.Step(20.0);
		field.Walkers = {
			{ecs::Entity{77}, turn.PointToWorldSpace({2.0f, 0.0f, 0.0f}), 1.1f, {}, 0.45f, 1.75f}
		};
		for (int frame = 0; frame < 12; ++frame) {
			field.Step(0.25);
			field.Scene.Draw();
		}
		result.Feet = moved(still, field.Look());
		return result;
	};
	const auto unlike = [](const std::vector<bool> &a, const std::vector<bool> &b) {
		size_t count = 0;
		for (size_t at = 0; at < a.size(); ++at)
			count += a[at] != b[at] ? 1 : 0;
		return count;
	};
	const Moved flat = look(core::Vector3::YAxis, "flat");
	const auto trodden = size_t(std::ranges::count(flat.Trail, true)),
			   pushed = size_t(std::ranges::count(flat.Feet, true));
	CHECK(trodden > 1500);
	CHECK(pushed > 500);
	for (const auto &[up, name] :
		 {std::pair{core::Vector3{1.0f, 0.0f, 0.0f}, "side"},
		  std::pair{core::Vector3{0.0f, -1.0f, 0.0f}, "below"},
		  std::pair{core::Vector3{-0.5f, -0.6f, 0.4f}.Unit(), "askew"}}) {
		const Moved round = look(up, name);
		const size_t trail = unlike(flat.Trail, round.Trail), feet = unlike(flat.Feet, round.Feet);
		INFO(
			name << ": " << trail << " pixels of " << trodden << " unlike in the trail, " << feet << " of "
				 << pushed << " round the feet"
		);
		CHECK(trail * 10 < trodden);
		CHECK(feet * 10 < pushed);
	}
}
