// The `reference-trace` node inside a whole frame: the same picture
// `TraceReference` draws, built up a frame at a time without waiting, under the
// frame's own sky, and held against what the rasteriser drew beside it.

#include "../StageFixture.hpp"
#include "raytrace/PathTracer.hpp"

#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <numbers>

TEST_SUITE_ID("engine.render.raytrace.node")
TEST_DEPENDS("engine.render.raytrace.reference")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;
	constexpr uint32_t EXTENT = 48;
	const core::Name NODE("reference");

	// The default frame with a reference beside it. `sky` wires the sky image.
	std::string Frame(std::string_view settings, bool sky) {
		std::string traced = "resource \"reference-radiance\" storage RGBA16F\n"
							 "node \"reference\" \"reference-trace\" view\n"
							 "reads \"view-camera\" \"camera\"\n";
		if (sky) traced += "reads \"environment-clouds\" \"environment\"\n";
		traced += "writes \"reference-radiance\" \"radiance\"\n";
		traced += settings;
		return BeforeOutput(graph::Write(graph::DefaultPbrDocument()), traced) +
			   ExportNode("reference-export", "reference-radiance") +
			   ExportNode("raster-export", "wormholed") + ExportNode("sky-export", "environment-clouds");
	}

	struct ReferenceStage : Stage {
		ReferenceStage() : Stage(EXTENT, EXTENT) {}
		void Use(std::string_view settings, bool sky = false) {
			Stage::Use(Frame(settings, sky));
		}
		void Draw() {
			REQUIRE(Stage::Draw().Ran(NODE));
		}
		ReferenceState State() const {
			return ReferenceStateOf(Fixture.Render, View.Slot, NODE);
		}
	};
}

TEST_CASE("the reference node builds the same picture a frame at a time", "[render][gpu][raytrace][.]") {
	ReferenceStage stage;
	stage.View.Lighting.Ambient = {0.3f, 0.3f, 0.4f};
	stage.View.Lighting.Direct = {1, 1, 1};
	stage.View.Lighting.Direction = {0.4f, -0.8f, -0.4f};
	stage.Add({0, -1, -4}, UPWARDS, {10, 10}, {0.8f, 0.8f, 0.8f});
	stage.Add({1.5f, 0, -5}, glm::quat(1, 0, 0, 0), {2, 2}, {0.9f, 0.1f, 0.1f});
	CHECK(stage.State().Phase == ReferencePhase::Idle);

	// Three a frame, stopping by count.
	stage.Use(
		"set \"samples-per-frame\" \"3\"\nset \"max-bounces\" \"4\"\nset \"seed\" \"5\"\n"
		"set \"noise-target\" \"0\"\nset \"sample-target\" \"64\"\n"
	);
	stage.Draw();
	CHECK(stage.State().Samples == 3);
	CHECK(stage.State().Phase == ReferencePhase::Accumulating);
	for (int frame = 0; frame < 40; ++frame)
		stage.Draw();
	const ReferenceState done = stage.State();
	CHECK(done.Samples == 64);
	CHECK(done.Phase == ReferencePhase::Converged);
	CHECK(done.Restarts == 0);
	const HdrImage drawn = stage.Capture("reference-export");
	REQUIRE(drawn.Width == EXTENT);

	std::vector<float> pixels;
	REQUIRE(TraceReference(
		stage.Fixture.Render,
		stage.View,
		64,
		pixels,
		ReferenceSettings{.Bounces = 4, .Seed = 5, .NoiseTarget = 0}
	));
	float apart = 0;
	for (size_t index = 0; index < drawn.Pixels.size(); ++index)
		for (int channel = 0; channel < 3; ++channel)
			apart = std::max(apart, std::abs(drawn.Pixels[index][channel] - pixels[index * 4 + channel]));
	// What a half float rounds off.
	CHECK(apart < 0.002f);

	// A move starts it again.
	stage.Rows[1].Frame.Position.X = 1.0f;
	stage.Draw();
	CHECK(stage.State().Samples == 3);
	CHECK(stage.State().Restarts == 1);

	// Stopping by noise ends at the same count however the frames fell.
	uint32_t ends[2];
	float noises[2];
	for (const uint32_t run : {0u, 1u}) {
		stage.Use(
			std::string("set \"samples-per-frame\" \"") + (run == 0 ? "1" : "16") +
			"\"\nset \"max-bounces\" \"4\"\nset \"noise-target\" \"0.003\"\n"
		);
		stage.View.Slot = 1 + run;
		for (int frame = 0; frame < 5000 && stage.State().Phase != ReferencePhase::Converged; ++frame)
			stage.Draw();
		const ReferenceState settled = stage.State();
		REQUIRE(settled.Phase == ReferencePhase::Converged);
		CHECK(settled.Noise <= 0.003f);
		CHECK(settled.NoiseSamples == settled.Samples);
		ends[run] = settled.Samples;
		noises[run] = settled.Noise;
	}
	INFO(noises[0] << " and " << noises[1]);
	CHECK(ends[0] == ends[1]);
	CHECK(noises[0] == noises[1]);
	CHECK(ends[0] > 16);
}

TEST_CASE("the reference node is lit by the frame's sky", "[render][gpu][raytrace][.]") {
	ReferenceStage stage;
	auto &environment = stage.View.Lighting.EnvironmentState;
	environment.Skybox = scene::SkyboxSource::Compute;
	environment.SkyCompute.Zenith = {0.1f, 0.2f, 0.9f};
	environment.SkyCompute.Horizon = {0.9f, 0.6f, 0.2f};
	// A floor two below a camera that looks straight down.
	stage.View.CameraFrame = core::CFrame({0, 0, 0}, UPWARDS);
	stage.Add({0, -2, 0}, UPWARDS, {60, 60}, {0.5f, 0.5f, 0.5f});
	stage.Use(
		"set \"samples-per-frame\" \"64\"\nset \"max-bounces\" \"1\"\nset \"noise-target\" \"0\"\n"
		"set \"sample-target\" \"1024\"\n",
		true
	);
	for (int frame = 0; frame < 20; ++frame)
		stage.Draw();
	const ReferenceState state = stage.State();
	CHECK(state.Phase == ReferencePhase::Converged);
	CHECK(state.Restarts <= 1);
	const glm::vec3 drawn = stage.Capture("reference-export").At(EXTENT / 2, EXTENT / 2);

	// The same from the sky image itself: its upper half, weighed by the cosine.
	const HdrImage sky = stage.Capture("sky-export");
	glm::dvec3 arriving(0.0);
	for (uint32_t y = 0; y < sky.Height / 2; ++y) {
		const double rise = (0.5 - (y + 0.5) / sky.Height) * std::numbers::pi;
		const double cell = std::cos(rise) * std::numbers::pi / sky.Height * 2 * std::numbers::pi / sky.Width;
		for (uint32_t x = 0; x < sky.Width; ++x)
			arriving += glm::dvec3(sky.At(x, y)) * std::sin(rise) * cell;
	}
	const glm::dvec3 expected = arriving * 0.5 / std::numbers::pi;
	INFO(
		drawn.r << "," << drawn.g << "," << drawn.b << " for " << expected.r << "," << expected.g << ","
				<< expected.b
	);
	CHECK(expected.b > 0.05);
	for (int channel = 0; channel < 3; ++channel)
		CHECK(std::abs(drawn[channel] - expected[channel]) < 0.02 * expected[channel]);
	// A frame of the same sky is no change.
	CHECK(stage.State().Samples == 1024);
}

TEST_CASE(
	"the rasteriser and the reference agree where light arrives straight", "[render][gpu][raytrace][.]"
) {
	ReferenceStage stage;
	stage.View.Lighting.Direct = {0.8f, 0.7f, 0.6f};
	stage.View.Lighting.Direction = {0.48f, -0.8f, -0.36f};
	SceneLight lamp;
	lamp.Position = {-1.5f, 0.5f, -3};
	lamp.Range = 8;
	lamp.Colour = {2, 2, 3};
	lamp.Shadows = false;
	SceneLight torch;
	torch.Position = {2.5f, 2, -2.5f};
	torch.Direction = {-0.3f, -0.8f, -0.52f};
	torch.ConeCosine = 0.8f;
	torch.Range = 9;
	torch.Colour = {4, 3, 2};
	torch.Shadows = false;
	stage.Lights = {lamp, torch};
	stage.Add({0, -1, -4}, UPWARDS, {20, 20}, {0.6f, 0.5f, 0.4f});
	stage.Add({1.5f, 0, -6}, glm::quat(1, 0, 0, 0), {3, 2}, {0.2f, 0.7f, 0.3f});
	stage.Use(
		"set \"samples-per-frame\" \"64\"\nset \"max-bounces\" \"1\"\nset \"noise-target\" \"0\"\n"
		"set \"sample-target\" \"256\"\n"
	);
	stage.View.Camera.OrthographicSize = 5;
	stage.View.Camera.ObliqueDepth = 0.4f;
	stage.View.Camera.ObliqueDistance = 5;
	for (const auto projection :
		 {scene::CameraProjection::Perspective,
		  scene::CameraProjection::Orthographic,
		  scene::CameraProjection::Oblique}) {
		INFO(scene::Describe(projection));
		stage.View.Camera.Projection = projection;
		// Parallel rays from straight ahead would see the floor edge on.
		if (projection != scene::CameraProjection::Perspective)
			stage.View.CameraFrame = core::CFrame::LookAt({0, 3, 1}, {0, -0.5f, -4.5f});
		for (int frame = 0; frame < 8; ++frame)
			stage.Draw();
		const HdrImage reference = stage.Capture("reference-export"), raster = stage.Capture("raster-export");
		REQUIRE(raster.Width == EXTENT);
		uint32_t compared = 0, apart = 0;
		float total = 0;
		for (uint32_t y = 2; y < EXTENT - 2; ++y)
			for (uint32_t x = 2; x < EXTENT - 2; ++x) {
				// Away from edges, which the two filter differently.
				const glm::vec3 here = reference.At(x, y);
				if (here.g < 0.02f) continue;
				bool flat = true;
				for (const auto &[dx, dy] : {std::pair(-2, 0), {2, 0}, {0, -2}, {0, 2}})
					flat =
						flat && glm::distance(reference.At(x + dx, y + dy), here) < 0.15f * glm::length(here);
				if (!flat) continue;
				++compared;
				const float off = glm::distance(raster.At(x, y), here) / glm::length(here);
				apart += off > 0.05f ? 1 : 0;
				total += off;
			}
		INFO(
			compared << " compared, " << apart << " apart, off by " << total / float(compared)
					 << " on average"
		);
		CHECK(compared > 500);
		CHECK(apart < compared / 50);
		CHECK(total / float(compared) < 0.01f);
	}
}
