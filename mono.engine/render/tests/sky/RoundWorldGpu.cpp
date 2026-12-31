// One scene on top of a round body, on its far side and on its flank, with the eye and the sun turned
// along: whatever takes a way for up gives the same picture everywhere, however light is worked out.

#include "../StageFixture.hpp"
#include "../terrain/GroundWorld.hpp"
#include "sky/AirModel.hpp"

#include <engine/scene/planets/Planets.hpp>
#include <engine/testing/Suite.hpp>

#include <array>
#include <cmath>
#include <string>
#include <utility>

TEST_SUITE_ID("engine.render.roundworld")
TEST_DEPENDS("engine.render.planetsky")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr float RADIUS = 1'000'000.0f;
	constexpr float HALF_TURN = std::numbers::pi_v<float>;

	struct RoundStage : Stage {
		// Turns the scene as it is with +Y up. The origin of the world is where it stands.
		glm::quat Turn{1, 0, 0, 0};
		// The way to the sun over level ground.
		glm::vec3 ToSun = glm::normalize(glm::vec3(0.5f, 0.35f, 0.45f));
		glm::vec3 Eye{0, 2, 9};
		glm::quat Look = glm::angleAxis(-0.08f, glm::vec3(1, 0, 0));

		RoundStage() : Stage(240, 160) {
			View.Lighting.Ambient = {0.03f, 0.03f, 0.04f};
			View.Lighting.OutdoorAmbient = {0.3f, 0.36f, 0.45f};
			View.Lighting.Direct = {1.0f, 0.95f, 0.85f};
			View.Camera.FieldOfViewRadians = 1.1f;
			View.Camera.FarPlane = 20'000.0f;
			View.Lighting.EnvironmentState.Planets.Count = 1;
			View.Lighting.EnvironmentState.Planets.Bodies[0].Planet = {.Radius = RADIUS};
			Use(Raster());
		}

		static core::Vector3 Of(const glm::vec3 &at) {
			return {at.x, at.y, at.z};
		}

		scene::DrawInstance &
		Put(const glm::vec3 &at, const glm::quat &turn, const glm::vec2 &size, const core::Color3 &colour) {
			return Add(Turn * at, Turn * turn, size, colour);
		}

		// Level ground out to the haze, walls that stand and lean, a clear pane, a shiny plate that
		// lies and one that stands.
		void Place(const glm::quat &turn) {
			Turn = turn;
			Rows.clear();
			const auto about = [](float angle, glm::vec3 axis) { return glm::angleAxis(angle, axis); };
			const glm::vec3 up(0, 1, 0), side(1, 0, 0);
			Put({0, 0, 0}, UPWARDS, {12'000, 12'000}, {0.45f, 0.4f, 0.35f});
			Put({-3, 1.5f, 0}, about(0.5f, up), {3, 3}, {0.8f, 0.3f, 0.2f});
			Put({-3, 1.5f, -0.02f}, about(0.5f + HALF_TURN, up), {3, 3}, {0.8f, 0.3f, 0.2f});
			Put({3, 1.2f, -1}, about(-0.4f, up) * about(-0.7f, side), {2.5f, 2.5f}, {0.2f, 0.6f, 0.3f});
			Put({0, 3, -6}, about(0.9f, up), {4, 6}, {0.7f, 0.7f, 0.75f});
			scene::DrawInstance &clear = Put({1, 1, 3}, about(0.2f, up), {1.6f, 1.6f}, {0.3f, 0.5f, 0.9f});
			clear.Transparency = 0.5f;
			clear.CastShadow = false;
			for (const auto &[at, own] :
				 {std::pair{glm::vec3(-0.8f, 0.05f, 4), UPWARDS}, {glm::vec3(4, 1, 2), about(-0.5f, up)}}) {
				scene::DrawInstance &plate = Put(at, own, {1.5f, 1.5f}, {0.9f, 0.85f, 0.8f});
				plate.SpecularFactor = 1;
			}
			Put({900, 300, -4'000}, FACE, {600, 600}, {0.4f, 0.4f, 0.4f}).CastShadow = false;
			View.CameraFrame = core::CFrame(Of(turn * Eye), turn * Look);
			View.Lighting.Direction = Of(turn * -ToSun);
			const glm::vec3 middle = turn * glm::vec3(0, -RADIUS, 0);
			View.Lighting.EnvironmentState.Planets.Bodies[0].Middle = {middle.x, middle.y, middle.z};
		}

		HdrImage Seen(int frames) {
			for (int frame = 0; frame < frames; ++frame)
				Draw(frame == 0);
			return Capture("image-export");
		}

		static constexpr glm::quat FACE{1, 0, 0, 0};
	};

	float Shown(float light) {
		return 255.0f * std::pow(std::clamp(light, 0.0f, 1.0f), 1.0f / 2.2f);
	}

	struct Difference {
		float Mean = 0.0f, Most = 0.0f;
		// Of all pixels, those that are over 2 of 255 apart.
		float Share = 0.0f;
	};
	// A pixel on an edge takes a share of either side by where its samples fall, so one that lies
	// between its neighbours in the other picture is as right.
	Difference Between(const HdrImage &one, const HdrImage &other) {
		Difference found;
		for (int y = 0; y < int(one.Height); ++y)
			for (int x = 0; x < int(one.Width); ++x) {
				float apart = 0.0f;
				for (int channel = 0; channel < 3; ++channel) {
					float least = 1e9f, most = -1e9f;
					for (int beside = 0; beside < 9; ++beside) {
						const int at = std::clamp(x + beside % 3 - 1, 0, int(other.Width) - 1);
						const int row = std::clamp(y + beside / 3 - 1, 0, int(other.Height) - 1);
						const float near = Shown(other.At(uint32_t(at), uint32_t(row))[channel]);
						least = std::min(least, near), most = std::max(most, near);
					}
					const float value = Shown(one.At(uint32_t(x), uint32_t(y))[channel]);
					apart = std::max(apart, std::max(least - value, value - most));
				}
				found.Mean += std::max(apart, 0.0f);
				found.Most = std::max(found.Most, apart);
				found.Share += apart > 2.0f;
			}
		found.Mean /= float(one.Pixels.size());
		found.Share /= float(one.Pixels.size());
		return found;
	}
}

TEST_CASE(
	"a scene looks the same on top of a planet, on its flank and on its far side", "[render][gpu][planet]"
) {
	RoundStage stage;
	const std::array places{
		std::pair{"far side", glm::angleAxis(HALF_TURN, glm::vec3(1, 0, 0))},
		std::pair{"flank", glm::angleAxis(-HALF_TURN / 2, glm::vec3(0, 0, 1))},
		std::pair{"between", glm::angleAxis(2.1f, glm::normalize(glm::vec3(0.6f, 0.3f, -0.74f)))},
	};
	struct Way {
		const char *Name;
		std::string Frame;
		int Frames;
		glm::vec3 ToSun;
	};
	const glm::vec3 day = glm::normalize(glm::vec3(0.5f, 0.35f, 0.45f)),
					dusk = glm::normalize(glm::vec3(0.6f, 0.06f, -0.8f));
	for (const Way &way : {
			 Way{"raster by day", Raster(), 6, day},
			 {"raster at dusk", Raster(), 6, dusk},
			 {"rays", Preset("PathTraced", "set \"scale\" \"1\" \"upscale\"\n"), 90, day},
		 }) {
		stage.Use(way.Frame);
		stage.ToSun = way.ToSun;
		stage.Place({1, 0, 0, 0});
		const HdrImage top = stage.Seen(way.Frames);
		top.Save(std::string("roundworld ") + way.Name + " top");
		for (const auto &[name, turn] : places) {
			stage.Place(turn);
			const HdrImage there = stage.Seen(way.Frames);
			there.Save(std::string("roundworld ") + way.Name + " " + name);
			const Difference found = Between(there, top);
			INFO(
				way.Name << ", " << name << ": mean " << found.Mean << ", most " << found.Most
						 << ", over two " << found.Share * 100.0f << " %"
			);
			CHECK(found.Mean <= 0.5f);
			CHECK(found.Share <= 0.002f);
			WARN(
				way.Name << ", " << name << ": mean " << found.Mean << ", most " << found.Most
						 << ", over two " << found.Share * 100.0f << " %"
			);
		}
	}
}

TEST_CASE(
	"a wall in the shade sees half the sky and half the lit ground of its planet", "[render][gpu][planet]"
) {
	RoundStage stage;
	stage.Eye = {0, 1.5f, 6}, stage.Look = glm::quat(1, 0, 0, 0);
	// Behind the wall and high, so the wall and the ground before it lie in its shade.
	stage.ToSun = glm::normalize(glm::vec3(0.0f, 0.8f, -0.6f));
	stage.View.Lighting.Ambient = {0.0f, 0.0f, 0.0f};
	const core::Color3 grey{0.5f, 0.5f, 0.5f};
	const auto lay = [&](const glm::quat &turn, float round) {
		stage.Place(turn);
		stage.Rows.clear();
		stage.Put({0, 0, 0}, UPWARDS, {4'000, 4'000}, grey);
		stage.Put({0, 10, 0}, RoundStage::FACE, {30, 20}, grey);
		stage.Put({0, 10, -0.02f}, glm::angleAxis(HALF_TURN, glm::vec3(0, 1, 0)), {30, 20}, grey);
		// What looks down: the lower side of a roof.
		stage.Put({0, 2.4f, 2}, glm::angleAxis(HALF_TURN / 2, glm::vec3(1, 0, 0)), {3, 1}, grey);
		stage.View.Lighting.EnvironmentState.Planets.Count = round > 0.0f ? 1 : 0;
		return stage.Seen(4);
	};
	// The mean light of 8 by 8 pixels, for a place of the picture from 0 to 1.
	const auto light = [](const HdrImage &image, float x, float y) {
		float sum = 0.0f;
		for (int at = 0; at < 64; ++at)
			sum += image.At(
				uint32_t(x * float(image.Width)) + at % 8, uint32_t(y * float(image.Height)) + at / 8
			)[1];
		return sum / 64.0f;
	};
	for (const auto &[name, turn] :
		 {std::pair{"top", glm::quat(1, 0, 0, 0)},
		  {"flank", glm::angleAxis(-HALF_TURN / 2, glm::vec3(0, 0, 1))}}) {
		const HdrImage seen = lay(turn, 1.0f);
		seen.Save(std::string("roundworld wall ") + name);
		const float wall = light(seen, 0.2f, 0.5f), floor = light(seen, 0.2f, 0.85f),
					roof = light(seen, 0.48f, 0.28f);
		INFO(name << ": wall " << wall << ", floor " << floor << ", roof " << roof);
		CHECK(floor > 0.0f);
		// Half of what the floor gets, and as much again from the ground in the sun.
		CHECK(wall > 0.5f * floor);
		CHECK(wall < 1.1f * floor);
		// What looks down has the ground alone.
		CHECK(roof > 0.1f * floor);
		CHECK(roof < wall);
	}
	// A flat world has `Ambient` for that, and here there is none.
	const HdrImage flat = lay({1, 0, 0, 0}, 0.0f);
	flat.Save("roundworld wall flat");
	CHECK(light(flat, 0.2f, 0.85f) > 0.01f);
	CHECK(light(flat, 0.2f, 0.5f) < 0.002f);
}

TEST_CASE("layers of round ground go by the up and the height of their own place", "[render][gpu][planet]") {
	GroundWorld world(160, 100);
	world.AddLayer("Low", {.Colour = {0.05f, 0.6f, 0.05f}, .Index = 0});
	const ecs::Entity high = world.AddLayer(
		"High", {.Colour = {0.7f, 0.02f, 0.02f}, .MinimumHeight = 60.0f, .HeightBlend = 2.0f, .Index = 1}
	);
	world.AddLayer("Wall", {.Colour = {0.02f, 0.02f, 0.8f}, .MinimumSlope = 20.0f, .Index = 2});
	const ecs::Entity ball =
		world.Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Ball");
	scene::TerrainPlanet planet{.Radius = 20'000.0f, .Relief = 4.0f, .HasAir = false};
	world.Store.Set(ball, planet);
	REQUIRE(world.Store.SetParent(ball, scene::TerrainInstanceOf(world.Store)));
	world.Seen.Lighting.OutdoorAmbient = {0.0f, 0.0f, 0.0f};
	world.Seen.Lighting.Ambient = {0.6f, 0.6f, 0.6f};
	world.Seen.Camera.FarPlane = 50'000.0f;

	const size_t all = 160 * 100;
	const auto red = [](int r, int g, int b) { return r > g + 80 && r > b + 80; };
	const auto green = [](int r, int g, int b) { return g > r + 80 && g > b + 80; };
	const auto blue = [](int r, int g, int b) { return b > r + 80 && b > g + 80; };
	for (const auto &[name, up] :
		 {std::pair{"top", glm::vec3(0, 1, 0)},
		  {"far side", glm::vec3(0, -1, 0)},
		  {"flank", glm::vec3(1, 0, 0)},
		  {"between", glm::normalize(glm::vec3(-0.6f, -0.5f, 0.62f))}}) {
		INFO(name);
		// The eye is at the world's zero, wherever on the ball that is.
		const glm::vec3 middle = up * -(planet.Radius + 40.0f);
		planet.Position = {middle.x, middle.y, middle.z};
		world.Store.Set(ball, planet);
		world.Seen.Lighting.EnvironmentState.Planets = scene::LocalPlanetsOf(world.Store);
		const glm::vec3 side = std::abs(up.y) > 0.9f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
		const glm::vec3 look = glm::normalize(glm::cross(side, up)) - 0.6f * up;
		world.Seen.CameraFrame = core::CFrame::LookAt({}, {look.x, look.y, look.z}, {up.x, up.y, up.z});
		world.Seen.Lighting.Direction = core::Vector3{-up.x, -up.y, -up.z};
		world.Store.GetMutable<scene::TerrainLayer>(high)->MinimumHeight = 60.0f;
		world.Settle();
		const auto low = world.Take((std::string("round-ground-low-") + name + ".bmp").c_str());
		CHECK(Count(low, green) > all * 7 / 10);
		CHECK(Count(low, red) == 0);
		CHECK(Count(low, blue) == 0);
		// The same ground once the layer begins below it.
		world.Store.GetMutable<scene::TerrainLayer>(high)->MinimumHeight = -60.0f;
		world.Settle();
		const auto above = world.Take((std::string("round-ground-high-") + name + ".bmp").c_str());
		CHECK(Count(above, red) > all * 7 / 10);
		CHECK(Count(above, green) == 0);
	}
}

TEST_CASE("hills of a planet do not shade themselves, seen from far up", "[render][gpu][planet]") {
	GroundWorld world(320, 200);
	const ecs::Entity ball =
		world.Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Ball");
	const scene::TerrainPlanet planet{
		.Position = {0.0f, -40'000.0f, 0.0f}, .Radius = 40'000.0f, .Relief = 9'000.0f, .HasAir = false
	};
	world.Store.Set(ball, planet);
	REQUIRE(world.Store.SetParent(ball, scene::TerrainInstanceOf(world.Store)));
	world.Seen.Lighting.EnvironmentState.Planets = scene::LocalPlanetsOf(world.Store);
	// The sun is straight overhead, where no hill has a shade, and nothing else gives light.
	world.Seen.Lighting.Direction = {0.0f, -1.0f, 0.0f};
	world.Seen.Lighting.Ambient = world.Seen.Lighting.OutdoorAmbient = {0.0f, 0.0f, 0.0f};
	world.Seen.Camera.FarPlane = 400'000.0f;

	// It does not widen the texels of a map round the eye.
	scene::DrawInstance far;
	far.Source = 1;
	far.Frame.Position = {0.0f, -90'000.0f, 0.0f};
	far.HalfExtent = {2.0f, 2.0f, 2.0f};
	world.Seen.Instances = {&far, 1};

	const std::shared_ptr<const scene::RoundGround> round = scene::TerrainSnapshotOf(world.Store).Round;
	REQUIRE(round != nullptr);
	const double land = round->Bodies()[0].Land->HeightAt({0.0, 1.0, 0.0});
	for (const float metres : {800.0f, 2'600.0f}) {
		const core::Vector3 eye{0.0f, float(planet.Position.Y + planet.Radius + land) + metres, 0.0f};
		world.Seen.CameraFrame = core::CFrame::LookAt(eye, eye + core::Vector3{0.3f, -2.0f, -1.0f});
		world.Settle();
		const auto seen = world.Take(("round-shade-" + std::to_string(int(metres)) + ".bmp").c_str());
		const size_t dark = Count(seen, [](int r, int g, int b) { return std::max({r, g, b}) < 40; });
		INFO(metres << " m over the ground, " << dark << " pixels in the shade");
		CHECK(dark < 10);
	}
}
