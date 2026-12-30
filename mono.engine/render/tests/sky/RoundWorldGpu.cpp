// One scene on top of a round body, on its far side and on its flank, with the eye and the sun turned
// along: whatever takes a way for up gives the same picture everywhere, however light is worked out.

#include "../StageFixture.hpp"
#include "sky/AirModel.hpp"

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
			 {"rays", Preset("Path Traced", "set \"scale\" \"1\" \"upscale\"\n"), 90, day},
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
