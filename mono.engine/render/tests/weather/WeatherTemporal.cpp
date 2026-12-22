#include "weather/WeatherTemporal.hpp"

#include "RenderTypes.hpp"

#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <limits>

TEST_SUITE_ID("engine.render.weathertemporal")

namespace {
	using namespace engine::render;

	WeatherTemporalFrame Frame() {
		WeatherTemporalFrame frame;
		frame.Key.World = 31;
		frame.Key.Provider = 71;
		frame.Key.Content = 113;
		frame.Key.Epoch = 4;
		frame.Key.TimelineRevision = 8;
		frame.Key.Tick = 100;
		frame.Key.Width = 320;
		frame.Key.Height = 180;
		frame.Eye = {0, 10, 0};
		return frame;
	}
}

TEST_CASE(
	"weather history accepts bounded movement and rejects changed ownership and timeline",
	"[weather][temporal]"
) {
	const auto previous = Frame();
	{
		auto current = previous;
		current.Eye.x = 1;
		current.Key.Tick++;
		current.Key.DisplacementQ8[0] = 20;
		CHECK(WeatherTemporalCompatible(previous, current));
		CHECK(WeatherCloudDisplacement(previous.Key, current.Key).x == 5.0f);
	}
	{
		// Displacement stays continuous across integer wrapping.
		auto wrapped = previous;
		wrapped.Key.DisplacementQ8 = {UINT32_MAX - 9, 0, 3};
		auto current = wrapped;
		current.Key.DisplacementQ8 = {10, UINT32_MAX - 19, 3};
		CHECK(WeatherCloudDisplacement(wrapped.Key, current.Key) == glm::vec3(5, -5, 0));
		CHECK(WeatherTemporalCompatible(wrapped, current));
	}
	for (unsigned change = 0; change < 12; ++change) {
		auto current = previous;
		switch (change) {
		case 0:
			current.Key.World++;
			break;
		case 1:
			current.Key.Provider++;
			break;
		case 2:
			current.Key.Content++;
			break;
		case 3:
			current.Key.Epoch++;
			break;
		case 4:
			current.Key.TimelineRevision++;
			break;
		case 5:
			current.Key.Width++;
			break;
		case 6:
			current.Key.Height++;
			break;
		case 7:
			current.Key.CameraCut = true;
			break;
		case 8:
			current.Key.Tick--;
			break;
		case 9:
			current.Key.Tick += 11;
			break;
		case 10:
			current.Key.CellSizeMetres *= 2;
			break;
		case 11:
			current.Key.TickRate *= 2;
			break;
		}
		CHECK_FALSE(WeatherTemporalCompatible(previous, current));
	}
	auto current = previous;
	current.Eye.x = 129;
	CHECK_FALSE(WeatherTemporalCompatible(previous, current));
	current = previous;
	current.Key.DisplacementQ8[0] = 513;
	CHECK_FALSE(WeatherTemporalCompatible(previous, current));
	current = previous;
	current.ViewProjection[0][0] = std::numeric_limits<float>::quiet_NaN();
	CHECK_FALSE(WeatherTemporalCompatible(previous, current));
}

TEST_CASE("weather history publishes only its own submitted command", "[weather][temporal]") {
	WeatherTemporalHistory history;
	uint8_t firstCommand = 0;
	uint8_t otherCommand = 0;
	auto first = Frame();
	history.Stage(first, &firstCommand);
	history.Commit(&otherCommand);
	CHECK_FALSE(history.Ready);
	history.Commit(&firstCommand);
	REQUIRE(history.Ready);
	CHECK(history.Accepted.Key.Tick == 100);
	auto second = first;
	second.Key.Tick++;
	history.Stage(second, &otherCommand);
	history.Discard(&firstCommand);
	CHECK(history.PendingCommand == &otherCommand);
	history.Discard(&otherCommand);
	history.Commit(&otherCommand);
	CHECK_FALSE(history.Ready);
	CHECK(history.Accepted.Key.Tick == 100);
	CHECK(history.PendingCommand == nullptr);
}

TEST_CASE(
	"weather reconstruction distinguishes occluder depths and applies cloud transmittance once",
	"[weather][temporal]"
) {
	CHECK(WeatherDepthCompatible(10, 11));
	CHECK_FALSE(WeatherDepthCompatible(10, 20));
	CHECK(WeatherDepthCompatible(1000, 1016));
	CHECK_FALSE(WeatherDepthCompatible(1000, 1100));
	CHECK_FALSE(WeatherDepthCompatible(10, std::numeric_limits<float>::infinity()));
	CHECK_FALSE(WeatherDepthCompatible(-1, 1));
	// Cloud-only reconstruction applies transmittance once.
	const glm::vec4 scene{.8f, .4f, .2f, 1};
	CHECK(WeatherCloudComposite(scene, {0, 0, 0, 1}) == scene);
	CHECK(WeatherCloudComposite(scene, {.1f, .2f, .3f, 0}) == glm::vec4(.1f, .2f, .3f, 1));
	CHECK(WeatherCloudComposite(scene, {.1f, .2f, .3f, .5f}) == glm::vec4(.5f, .4f, .4f, 1));
}

TEST_CASE("sky rays hold still while the eye moves far from the origin", "[weather][sky]") {
	engine::scene::Camera camera;
	camera.NearPlane = .1f;
	camera.FarPlane = 5112;
	camera.FieldOfViewRadians = 1.2f;
	const glm::vec4 clip{.2f, .6f, 1, 1};
	const auto rayAt = [&](engine::core::Vector3 eye) {
		const auto matrices = engine::scene::ResolveCamera(engine::core::CFrame(eye), camera, 16.0f / 9);
		return glm::normalize(glm::vec3(ClipToEye(matrices.ViewProjection, {eye.X, eye.Y, eye.Z}) * clip));
	};
	const glm::vec3 still = rayAt({});
	float widest = 0;
	for (int step = 0; step < 64; ++step)
		widest =
			std::max(widest, glm::length(rayAt({1703.2f - step * .11f, 5.2f, 51.1f + step * 3.4f}) - still));
	// A pixel of a 720 line picture spans about .002.
	CHECK(widest < .00001f);
}
