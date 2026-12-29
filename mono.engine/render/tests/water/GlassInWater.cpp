// What water covers: glass that stands in it or behind it, and grains that lie under it.

#include "../raytrace/GlassBlock.hpp"
#include "../raytrace/WetStage.hpp"

#include <engine/testing/Suite.hpp>

#include <cmath>
#include <functional>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.water.covers")
TEST_DEPENDS("engine.render.water.glass")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	// No multiple of 64, which the images of a scene are rounded up to.
	constexpr uint32_t WIDTH = 480, HEIGHT = 270;
	constexpr core::Color3 RED{0.9f, 0.25f, 0.2f}, BLUE{0.3f, 0.55f, 0.95f}, WHITE{1, 1, 1};
	constexpr float PANE = 0.06f;
	const glm::quat AHEAD(1, 0, 0, 0);

	// The middle of the picture, or as large a part `up` pixels over it.
	glm::vec3 Middle(const HdrImage &image, uint32_t up = 0) {
		glm::dvec3 sum(0.0);
		for (uint32_t y = 125 - up; y < 145 - up; ++y)
			for (uint32_t x = 230; x < 250; ++x)
				sum += glm::dvec3(image.At(x, y));
		return glm::vec3(sum / 400.0);
	}

	std::string Told(glm::vec3 light) {
		return std::to_string(light.r) + " " + std::to_string(light.g) + " " + std::to_string(light.b);
	}

	struct Tank : WetStage {
		size_t Solid = 0;

		Tank() : WetStage(WIDTH, HEIGHT) {}

		// A box of water three metres ahead of an eye that looks along the ground.
		void Stand(bool wall) {
			if (wall) {
				scene::DrawInstance &behind = Add({0, 0, -7}, AHEAD, {20, 12}, {0, 0, 0});
				behind.EmissiveTint = {0.5f, 0.5f, 0.5f};
				behind.EmissiveStrength = 1.0f;
			}
			Fill(scene::WaterShape::Box, {0, 0, -3.5f}, {2.4f, 1.6f, 1.0f});
			View.CameraFrame = core::CFrame({0.0f, 0.1f, 0.0f}, AHEAD);
			Solid = Rows.size();
		}

		// A lake 1.5 metres deep over a pale bed, seen from `high`.
		void Lie(float high, float down) {
			Add({0, -1.5f, -3.0f}, UPWARDS, {30, 30}, {0.7f, 0.7f, 0.7f});
			Fill(scene::WaterShape::Rectangle, {0, 0, -3}, {30, 1.6f, 30});
			View.CameraFrame = core::CFrame::Angles(down, 0.0f, 0.0f);
			View.CameraFrame.Position = {0.0f, high, -1.0f};
			Solid = Rows.size();
		}

		void Pane(glm::vec3 at, core::Color3 colour, float side, glm::quat turn = AHEAD) {
			// It mirrors nothing, which a drawn frame would know less of than rays.
			AddGlass(*this, at, turn, {side, side, PANE}, colour, PANE).SpecularFactor = 0.0f;
		}
	};

	struct Case {
		const char *Name;
		std::function<void(Tank &)> Set;
		std::function<void(Tank &, bool white)> Glaze;
		// How far a drawn frame may be off the rays, and how many pixels over the middle to look.
		float Off = 0.04f;
		uint32_t Up = 0;
	};

	const std::vector<Case> &Cases() {
		static const std::vector<Case> cases{
			{"a pane behind a tank",
			 [](Tank &tank) { tank.Stand(true); },
			 [](Tank &tank, bool white) { tank.Pane({0, 0, -4.04f}, white ? WHITE : RED, 2.4f); }},
			{"panes on both sides of a tank",
			 [](Tank &tank) { tank.Stand(true); },
			 [](Tank &tank, bool white) {
				 tank.Pane({0, 0, -4.04f}, white ? WHITE : RED, 2.4f);
				 tank.Pane({0, 0, -2.96f}, white ? WHITE : BLUE, 2.4f);
			 }},
			{"a pane within a tank",
			 [](Tank &tank) { tank.Stand(true); },
			 [](Tank &tank, bool white) { tank.Pane({0, 0, -3.5f}, white ? WHITE : RED, 1.2f); }},
			// It is higher than the water, and is seen beside it over the rim.
			{"the rim of the pane behind a tank",
			 [](Tank &tank) { tank.Stand(true); },
			 [](Tank &tank, bool white) { tank.Pane({0, 0.4f, -4.04f}, white ? WHITE : RED, 2.8f); },
			 0.04f,
			 70},
			{"a pane sunk in a lake",
			 [](Tank &tank) { tank.Lie(2.0f, -1.2f); },
			 [](Tank &tank, bool white) { tank.Pane({0, -0.6f, -2.0f}, white ? WHITE : RED, 1.6f, UPWARDS); },
			 0.1f},
		};
		return cases;
	}

	// How many pixels of one picture differ from another.
	size_t Strays(const HdrImage &one, const HdrImage &other) {
		size_t count = 0;
		for (size_t at = 0; at < one.Pixels.size(); ++at)
			count += one.Pixels[at] != other.Pixels[at] ? 1 : 0;
		return count;
	}
}

TEST_CASE("glass in water and behind it has its colour", "[render][gpu][water][raytrace][.]") {
	for (const Case &one : Cases()) {
		Tank tank;
		one.Set(tank);
		glm::vec3 left[2];
		for (const bool traced : {true, false}) {
			tank.Use(traced ? FullSize("Ray Traced Quality") : Raster());
			const auto look = [&](bool white) {
				tank.Rows.resize(tank.Solid);
				one.Glaze(tank, white);
				return Middle(
					tank.Settled(
						std::string(one.Name) + (white ? "-white" : "") + (traced ? "-rays" : "-drawn"),
						traced ? 40 : 3
					),
					one.Up
				);
			};
			const glm::vec3 white = look(true);
			left[traced ? 1 : 0] = look(false) / white;
		}
		UNSCOPED_INFO(one.Name << ": drawn " << Told(left[0]) << ", in rays " << Told(left[1]));
		CHECK(left[1].g < 0.8f);
		for (int channel = 0; channel < 3; ++channel)
			CHECK(std::abs(left[0][channel] - left[1][channel]) < one.Off);
	}
}

TEST_CASE("glass between water and the sky has its colour", "[render][gpu][water][.]") {
	Tank tank;
	tank.View.Lighting.EnvironmentState.Skybox = scene::SkyboxSource::Compute;
	tank.Stand(false);
	tank.Use(Raster());
	const auto look = [&](const char *name, core::Color3 behind, core::Color3 before) {
		tank.Rows.resize(tank.Solid);
		tank.Pane({0, 0.4f, -4.04f}, behind, 2.8f);
		tank.Pane({0, 0.4f, -2.96f}, before, 2.8f);
		return tank.Settled(std::string("sky ") + name, 3);
	};
	const HdrImage white = look("white", WHITE, WHITE), far = look("far", RED, WHITE);
	const HdrImage near = look("near", WHITE, RED), both = look("both", RED, RED);
	// Through the water, and over its rim where glass alone stands before the sky.
	for (const uint32_t up : {0u, 70u}) {
		const glm::vec3 clear = Middle(white, up), one = Middle(far, up) / clear;
		const glm::vec3 other = Middle(near, up) / clear, two = Middle(both, up) / clear;
		CAPTURE(up, Told(clear), Told(one), Told(other), Told(two));
		CHECK(clear.g > 0.05f);
		for (int channel = 0; channel < 3; ++channel) {
			// What the glass and the water mirror comes on top, more of it on the near side.
			CHECK(std::abs(one[channel] - other[channel]) < 0.12f);
			CHECK(std::abs(two[channel] - one[channel] * other[channel]) < 0.12f);
		}
		CHECK(one.g < 0.5f);
	}
}

TEST_CASE("grains under water do not flash", "[render][gpu][water][raytrace][.]") {
	for (const auto &[name, shape] :
		 {std::pair("lake", scene::WaterShape::Rectangle),
		  std::pair("pond", scene::WaterShape::Ellipse),
		  std::pair("tank", scene::WaterShape::Box)}) {
		WetStage stage(WIDTH, HEIGHT);
		stage.Add({0, -0.5f, -3.0f}, UPWARDS, {40, 40}, {0.6f, 0.5f, 0.35f});
		scene::DrawInstance &sand = stage.Rows.front();
		sand.SparkleGrains = 512.0f;
		// Towards a low sun, where a beach glints.
		stage.View.Lighting.Direction = core::Vector3{0.0f, -0.6f, 0.8f}.Unit();
		stage.View.CameraFrame = core::CFrame::Angles(-0.7f, 0.0f, 0.0f);
		stage.View.CameraFrame.Position = {0.0f, 2.0f, 0.0f};
		// Wider than the picture in both directions.
		for (const std::string kind : {"Drawn", "Ray Traced Quality"}) {
			const bool traced = kind != "Drawn";
			stage.Use(traced ? FullSize(kind.c_str()) : Raster());
			const auto look = [&](const std::string &what, float sparkle) {
				stage.Rows.front().Sparkle = sparkle;
				return stage.Settled(std::string(name) + "-" + what + "-" + kind, 4);
			};
			const std::string stood = "grains";
			if (!stage.Store.CountMatching<scene::WaterBody>()) {
				const size_t dry = Strays(look("dry-" + stood, 1.0f), look("dry-plain", 0.0f));
				INFO(kind << ", dry: " << dry << " pixels sparkle");
				CHECK(dry > 1000);
				stage.Fill(shape, {0, 0, -3}, {39, 1.2f, 39});
			}
			const size_t wet = Strays(look(stood, 1.0f), look("plain", 0.0f));
			INFO(name << ", " << kind << ": " << wet << " pixels sparkle under water");
			CHECK(wet == 0);
		}
	}
}
