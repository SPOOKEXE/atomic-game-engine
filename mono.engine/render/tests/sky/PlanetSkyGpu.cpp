// The sky of a round world as a frame draws it, from the ground to space: against plain sums, over a
// climb, without air, and before all that is drawn.

#include "../StageFixture.hpp"
#include "AirSums.hpp"

#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/testing/Suite.hpp>

#include <array>
#include <cmath>
#include <numbers>
#include <string>

TEST_SUITE_ID("engine.render.planetsky")
TEST_DEPENDS("engine.render.planetair")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr double PI = std::numbers::pi;
	constexpr float RADIUS = 1'000'000.0f;
	const glm::quat FACING(1, 0, 0, 0);

	float Shown(float light) {
		return 255.0f * std::pow(std::clamp(light, 0.0f, 1.0f), 1.0f / 2.2f);
	}
	// The most two lights are apart as shown, of 255.
	float Apart(const glm::vec3 &one, const glm::vec3 &other) {
		float most = 0.0f;
		for (int channel = 0; channel < 3; ++channel)
			most = std::max(most, std::abs(Shown(one[channel]) - Shown(other[channel])));
		return most;
	}

	// The world's zero lies on top of a body, and there the eye climbs along +Y and looks to -Z.
	struct SkyStage : Stage {
		SkyStage(uint32_t width, uint32_t height) : Stage(width, height) {
			View.Lighting.Direct = {1.0f, 0.95f, 0.9f};
			View.Camera.FarPlane = 400'000.0f;
			scene::PlanetSet &planets = View.Lighting.EnvironmentState.Planets;
			planets.Count = 1;
			planets.Bodies[0].Middle = {0.0, -double(RADIUS), 0.0};
			planets.Bodies[0].Planet = {.Radius = RADIUS};
			Use(Raster());
		}

		scene::TerrainPlanet &Planet() {
			return View.Lighting.EnvironmentState.Planets.Bodies[0].Planet;
		}

		// @param sine Of the sun over level ground at the zero.
		// @param turn Radians from ahead to the right.
		void Sun(double sine, double turn) {
			const double side = std::sqrt(1.0 - sine * sine);
			View.Lighting.Direction = {
				-float(side * std::sin(turn)), -float(sine), float(side * std::cos(turn))
			};
		}

		// @param up Radians over level.
		void Eye(float metres, float up) {
			View.CameraFrame = core::CFrame({0, metres, 0}, glm::angleAxis(up, glm::vec3(1, 0, 0)));
		}

		glm::vec3 Way(uint32_t x, uint32_t y) const {
			const float half = std::tan(View.Camera.FieldOfViewRadians * 0.5f);
			const float across = (float(x) + 0.5f) / float(Target.Width) * 2.0f - 1.0f;
			const float down = (float(y) + 0.5f) / float(Target.Height) * 2.0f - 1.0f;
			const glm::vec3 ray{
				across * half * float(Target.Width) / float(Target.Height), -down * half, -1.0f
			};
			return glm::normalize(View.CameraFrame.Rotation() * ray);
		}

		glm::vec3 EyeAt() const {
			const core::Vector3 &at = View.CameraFrame.Position;
			return {at.X, at.Y, at.Z};
		}

		// What the eye sees along `way` by plain sums: air alone, up to `far` metres, or for less than
		// zero to its end, with the bare ground behind it.
		glm::vec3 Summed(const glm::vec3 &from, const glm::vec3 &way, double far) const {
			const scene::WorldLighting &lighting = View.Lighting;
			const PlaceRows rows = PlaceRowsOf(lighting, {from.x, from.y, from.z});
			const AirNumbers air =
				AirNumbersOf(lighting.EnvironmentState, lighting.EnvironmentState.Planets.Bodies[0].Planet);
			const glm::dvec3 up = rows.Up(), toSun = glm::dvec3(rows.Head[7]), along = way;
			const double altitude = rows.Head[1].w, level = glm::dot(up, along);
			glm::dvec3 light =
				AirSummed(air, rows, altitude, level, glm::dot(up, toSun), glm::dot(along, toSun), far, 600);
			const double out = air.Radius + altitude, ahead = out * level;
			const double into = air.Radius * air.Radius - (out * out - ahead * ahead);
			if (far < 0.0 && level < 0.0 && into > 0.0) {
				const double ends = -ahead - std::sqrt(into);
				glm::dvec3 depth{0.0};
				constexpr int STEPS = 2000;
				for (int step = 0; step < STEPS; ++step)
					depth +=
						TakesAt(air, HeightAlong(air.Radius, altitude, level, (step + 0.5) * ends / STEPS)) *
						(ends / STEPS);
				const glm::dvec3 place = up * out + along * ends;
				const glm::dvec3 at = glm::dvec3(from) + along * ends;
				const PlaceRows there = PlaceRowsOf(lighting, {float(at.x), float(at.y), float(at.z)});
				const glm::dvec3 noon{rows.Table[0].w, rows.Table[1].w, rows.Table[2].w};
				light += glm::exp(-depth) * glm::dvec3(rows.Head[9]) *
						 (glm::dvec3(there.SunHere()) * std::max(glm::dot(place, toSun) / air.Radius, 0.0) +
						  glm::dvec3(there.SkyHere()) * noon);
			}
			return light * glm::dvec3(rows.Head[8]);
		}
	};

	glm::vec3 Mean(const HdrImage &image) {
		glm::dvec3 sum{0.0};
		for (const glm::vec4 &pixel : image.Pixels)
			for (int channel = 0; channel < 3; ++channel)
				sum[channel] += Shown(pixel[channel]);
		return sum / double(image.Pixels.size());
	}
}

TEST_CASE(
	"the sky of a planet is what plain sums of its air give, from the ground to space",
	"[render][gpu][planet]"
) {
	SkyStage stage(96, 64);
	struct Look {
		float Metres, Up;
		double Sun, Turn;
	};
	float worst = 0.0f;
	for (const Look &look : {
			 Look{2.0f, 0.5f, 0.7, 1.0},
			 {2.0f, 0.2f, 0.03, 0.9},
			 {2.0f, 0.5f, -0.05, 0.4},
			 {10'000.0f, -0.1f, 0.05, 0.6},
			 {243'000.0f, -0.8f, 0.3, 1.2},
			 {243'000.0f, -0.6f, -0.6, 0.0},
			 {2'316'000.0f, -1.4f, 0.8, 1.0},
		 }) {
		stage.Eye(look.Metres, look.Up);
		stage.Sun(look.Sun, look.Turn);
		stage.Draw();
		const HdrImage image = stage.Capture("image-export");
		image.Save(
			"planetsky " + std::to_string(int(look.Metres)) + " " + std::to_string(int(look.Sun * 100))
		);
		for (uint32_t y = 3; y < 64; y += 9)
			for (uint32_t x = 5; x < 96; x += 17) {
				const glm::vec3 seen = image.At(x, y);
				const glm::vec3 sum = stage.Summed(stage.EyeAt(), stage.Way(x, y), -1.0);
				const float apart = Apart(seen, sum);
				INFO(
					look.Metres << " m, sun " << look.Sun << ", pixel " << x << ", " << y << ": " << seen.r
								<< ", " << seen.g << ", " << seen.b << " for " << sum.r << ", " << sum.g
								<< ", " << sum.b << ": " << apart
				);
				CHECK(apart <= 2.0f);
				worst = std::max(worst, apart);
			}
	}
	WARN("furthest from the plain sums: " << worst << " of 255");
}

TEST_CASE("nothing jumps on a climb from the ground into space", "[render][gpu][planet]") {
	SkyStage stage(96, 64);
	stage.Sun(0.25, 0.7);
	// A sixth of the frames of a minute, so each step is six times what one sees.
	constexpr int FRAMES = 600;
	for (const float up : {0.15f, -1.2f}) {
		glm::vec3 last{-1.0f};
		float most = 0.0f, where = 0.0f;
		for (int frame = 0; frame <= FRAMES; ++frame) {
			const float metres = 2.0f * std::pow(2'316'000.0f / 2.0f, float(frame) / FRAMES);
			stage.Eye(metres, up);
			const glm::vec3 mean = Mean(stage.Capture("image-export"));
			if (last.x >= 0.0f)
				for (int channel = 0; channel < 3; ++channel)
					if (std::abs(mean[channel] - last[channel]) > most)
						most = std::abs(mean[channel] - last[channel]), where = metres;
			last = mean;
		}
		INFO("looking " << up << " up: " << most << " of 255 at " << where << " m");
		CHECK(most <= 2.0f);
		WARN("largest step of the mean picture: " << most << " of 255 at " << where << " m");
	}
}

TEST_CASE("a body without air has black sky, sharp stars and a white sun by day", "[render][gpu][planet]") {
	SkyStage stage(320, 192);
	stage.View.Camera.FieldOfViewRadians = 0.5f;
	stage.Planet().HasAir = false;
	stage.View.Lighting.Stars.Enabled = true;
	stage.View.Lighting.Stars.Density = 0.35f;
	stage.Eye(2.0f, 0.4f);
	stage.Sun(std::sin(0.4), 0.0);
	stage.Draw();
	const HdrImage moon = stage.Capture("image-export");
	moon.Save("planetsky moon");
	const auto count = [](const HdrImage &image, float over) {
		size_t bright = 0;
		for (const glm::vec4 &pixel : image.Pixels)
			bright += std::max({pixel.r, pixel.g, pixel.b}) > over;
		return bright;
	};
	const size_t all = moon.Pixels.size();
	CHECK(moon.At(160, 96).r > 5.0f);
	CHECK(count(moon, 0.02f) > 40);
	// All but the stars and the sun is black.
	CHECK(count(moon, 0.002f) < all / 4);
	stage.Planet().HasAir = true;
	const HdrImage earth = stage.Capture("image-export");
	CHECK(count(earth, 0.02f) == all);
	// Nor does a star show by day where there is air: apart from the sun no two neighbours differ much.
	size_t sharp = 0;
	for (uint32_t y = 0; y < 60; ++y)
		for (uint32_t x = 1; x < 320; ++x)
			sharp += Apart(earth.At(x, y), earth.At(x - 1, y)) > 4.0f;
	CHECK(sharp == 0);
	// Nor high over a sunlit land, where the sky is black, and far off they are back.
	const auto brightest = [&](float metres) {
		stage.Eye(metres, 1.2f);
		const HdrImage seen = stage.Capture("image-export");
		seen.Save("planetsky stars from " + std::to_string(int(metres)));
		float most = 0.0f;
		for (const glm::vec4 &pixel : seen.Pixels)
			most = std::max(most, pixel.g);
		return most;
	};
	const float over = brightest(60'000.0f), space = brightest(2'316'000.0f);
	INFO("over the land " << over << ", in space " << space);
	CHECK(over < 0.2f * space);
	CHECK(space > 0.5f);
	stage.Eye(2.0f, 0.4f);
	// By night the stars come through the air.
	stage.Sun(-0.5, 0.0);
	const HdrImage night = stage.Capture("image-export");
	night.Save("planetsky night");
	CHECK(count(night, 0.02f) > 40);
	CHECK(count(night, 0.02f) < all / 4);
}

TEST_CASE(
	"the radius, the height and the samples of an Atmosphere show round a planet", "[render][gpu][planet]"
) {
	SkyStage stage(96, 64);
	scene::Environment &environment = stage.View.Lighting.EnvironmentState;
	environment.HasAtmosphere = environment.HasAtmosphereCompute = true;
	stage.Eye(243'000.0f, -0.75f);
	stage.Sun(0.1, 1.0);
	stage.Draw();
	const HdrImage usual = stage.Capture("image-export");
	const auto changes = [&](const char *what, auto &&change) {
		const scene::AtmosphereProcedural kept = environment.AirCompute;
		change(environment.AirCompute);
		const float apart = DisplayError(stage.Capture("image-export"), usual) * 255.0f;
		environment.AirCompute = kept;
		INFO(what << ": " << apart << " of 255");
		return apart;
	};
	CHECK(changes("height", [](auto &air) { air.Height *= 2.0f; }) > 3.0f);
	CHECK(changes("radius", [](auto &air) { air.PlanetRadius *= 0.25f; }) > 3.0f);
	const float few = changes("samples", [](auto &air) { air.Samples = 3; });
	CHECK(few > 0.2f);
	CHECK(changes("nothing", [](auto &) {}) < 0.05f);
}

TEST_CASE("the air lies before whatever is drawn, however it is drawn", "[render][gpu][planet]") {
	SkyStage stage(240, 160);
	stage.View.Camera.FieldOfViewRadians = 1.0f;
	stage.View.Lighting.Direct = {1, 1, 1};
	stage.Eye(2.0f, 0.0f);
	stage.Sun(0.2, 0.8);
	const auto post = [&](float x, float z, float size, bool back = false) -> scene::DrawInstance & {
		scene::DrawInstance &row = stage.Add(
			{x, 0, z}, back ? glm::angleAxis(float(PI), glm::vec3(0, 1, 0)) : FACING, {size, size}, {0, 0, 0}
		);
		row.CastShadow = false;
		return row;
	};
	const auto check = [&](const char *way, const glm::vec3 &from, const glm::vec3 &towards, float metres) {
		for (int frame = 0; frame < 4; ++frame)
			stage.Draw();
		const HdrImage image = stage.Capture("image-export");
		image.Save(std::string("planetsky ") + way + " " + std::to_string(int(metres)));
		const glm::vec3 seen = image.At(120, 80), sum = stage.Summed(from, towards, metres);
		INFO(
			way << " at " << metres << " m: " << seen.r << ", " << seen.g << ", " << seen.b << " for "
				<< sum.r << ", " << sum.g << ", " << sum.b
		);
		CHECK(Apart(seen, sum) <= 2.0f);
	};
	constexpr std::array<float, 3> DISTANCES{2'000.0f, 20'000.0f, 90'000.0f};
	SECTION("surfaces") {
		for (const float metres : DISTANCES) {
			stage.Rows.clear();
			post(0, -metres, metres);
			check("a surface", {0, 2, 0}, {0, 0, -1}, metres);
			stage.Rows[0].Transparency = 0.002f;
			check("a clear surface", {0, 2, 0}, {0, 0, -1}, metres);
		}
	}
	SECTION("a bed far under the zero height") {
		// From space a deep bed has the air over it that a shore has.
		stage.Eye(243'000.0f, -1.5f);
		const float down = stage.Way(120, 80).y;
		const auto bed = [&](float height) -> glm::vec3 {
			stage.Rows.clear();
			stage
				.Add(
					{0, height, 0},
					glm::angleAxis(-float(PI) / 2, glm::vec3(1, 0, 0)),
					{9e5f, 9e5f},
					{0, 0, 0}
				)
				.CastShadow = false;
			for (int frame = 0; frame < 4; ++frame)
				stage.Draw();
			return stage.Capture("image-export").At(120, 80);
		};
		REQUIRE(down < -0.9f);
		const glm::vec3 shore = bed(0.0f), deep = bed(-6'000.0f);
		INFO("shore " << shore.r << ", " << shore.b << ", deep " << deep.r << ", " << deep.b);
		CHECK(Apart(shore, deep) <= 1.0f);
		CHECK(Shown(shore.b) < 130.0f);
	}
	SECTION("behind a mirror") {
		scene::SurfacePane pane;
		pane.Centre = {0, 2, -3};
		pane.Normal = {0, 0, 1};
		pane.First = {5, 0, 0};
		pane.Second = {0, 2, 0};
		pane.FarPlane = stage.View.Camera.FarPlane;
		const auto eye = scene::ReflectCamera(pane, stage.View.CameraFrame, {});
		REQUIRE(eye.Renders);
		SurfaceView surface;
		surface.Frame = eye.Frame;
		surface.Projection = scene::SurfaceProjection(eye.Lens, eye.Frame);
		surface.PaneCentre = pane.Centre;
		surface.PaneNormal = pane.Normal;
		surface.PaneFirst = pane.First;
		surface.PaneSecond = pane.Second;
		surface.PaneFar = pane.FarPlane;
		surface.Width = 640;
		surface.Height = 256;
		stage.View.Surfaces = {&surface, 1};
		for (const float metres : DISTANCES) {
			stage.Rows.clear();
			post(0, metres - 6.0f, metres, true);
			scene::DrawInstance &mirror = stage.Add({0, 2, -3}, FACING, {10, 4}, {1, 1, 1});
			mirror.Surface = 0;
			mirror.CastShadow = false;
			check("a post in a mirror", {0, 2, -6}, {0, 0, 1}, metres);
		}
	}
	SECTION("through a doorway to the far side of the body") {
		// The rows are metres of one world, so the far mouth stands where a float still has a tenth.
		scene::WormholeState pair;
		pair.FrameA = core::CFrame{core::Vector3{0, 2, -3}};
		pair.FrameB = core::CFrame{core::Vector3{600'000, -200'000, -3}};
		pair.EntityA = 71;
		pair.EntityB = 72;
		pair.Shape = scene::WormholeShape::Box;
		pair.Size = {3, 1.9f, 0.01f};
		pair.Depth = pair.Softness = 0.01f;
		stage.View.Lighting.WormholeCount = 1;
		stage.View.Lighting.Wormholes[0] = pair;
		for (const float metres : DISTANCES) {
			stage.Rows.clear();
			post(600'000, -metres, metres).Frame.Position.Y = -200'000;
			check("a post through a doorway", {600'000, -200'000, 0}, {0, 0, -1}, metres);
		}
	}
}
