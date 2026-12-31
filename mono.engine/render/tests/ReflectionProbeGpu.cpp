// Baked reflection probes on a real device: a room whose light and colours are behind the eye, held
// against rays, a window that shows the sky of the frame and not that of the bake, and what stands
// outside of a box.

#include "raytrace/Truth.hpp"

#include <engine/render/raytrace/ProbeBake.hpp>
#include <engine/render/raytrace/ReflectionPicture.hpp>
#include <engine/scene/environment/ReflectionProbe.hpp>
#include <engine/testing/Suite.hpp>

#include <glm/gtc/packing.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <numbers>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.reflectionprobegpu")
TEST_DEPENDS("engine.render.raytrace.reference")
TEST_DEPENDS("engine.render.bouncedlightgpu")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;
	constexpr uint32_t EXTENT = 160;
	constexpr float RIGHT = std::numbers::pi_v<float> / 2;

	glm::vec4 Texel(const assets::TextureData &picture, uint32_t x, uint32_t y) {
		uint64_t packed;
		std::memcpy(&packed, picture.Pixels.data() + (size_t(y) * picture.Width + x) * 8, 8);
		return glm::unpackHalf4x16(packed);
	}

	// The square of 1.6 metres on the far wall.
	constexpr uint32_t LOW = EXTENT / 2 - 22, HIGH = EXTENT / 2 + 22;

	glm::vec3 Middle(const HdrImage &image) {
		glm::vec3 sum(0.0f);
		for (uint32_t y = LOW; y < HIGH; ++y)
			for (uint32_t x = LOW; x < HIGH; ++x)
				sum += image.At(x, y);
		return sum / float((HIGH - LOW) * (HIGH - LOW));
	}

	// How far apart two pictures are there, as displayed.
	float Apart(const HdrImage &one, const HdrImage &other) {
		const auto shown = [](const glm::vec3 &light) {
			return glm::pow(glm::clamp(light, 0.0f, 1.0f), glm::vec3(1.0f / 2.2f));
		};
		float sum = 0.0f;
		for (uint32_t y = LOW; y < HIGH; ++y)
			for (uint32_t x = LOW; x < HIGH; ++x) {
				const glm::vec3 apart = glm::abs(shown(one.At(x, y)) - shown(other.At(x, y)));
				sum += (apart.r + apart.g + apart.b) / 3.0f;
			}
		return sum / float((HIGH - LOW) * (HIGH - LOW));
	}

	// A room of 6 by 3 by 6 metres with a lamp behind the eye, a red wall on the left and a green one
	// behind. The eye looks at the far wall, which shines.
	struct Hall : Stage {
		core::CFrame Place{core::Vector3{0, 0, 0}};
		scene::ReflectionProbe Probe;
		size_t Mirror = 0;

		Hall() : Stage(EXTENT, EXTENT) {
			Use(Raster());
			View.Lighting.Direct = {0, 0, 0};
			View.Lighting.Ambient = {0.05f, 0.05f, 0.05f};
			View.Camera.FieldOfViewRadians = 1.1f;
			View.CameraFrame = core::CFrame({0, 0, 1});
			const core::Color3 pale{0.8f, 0.8f, 0.8f};
			const auto turned = [](float angle) { return glm::angleAxis(angle, glm::vec3(0, 1, 0)); };
			const auto wall =
				[&](glm::vec3 at, glm::vec3 out, glm::quat in, glm::vec2 size, core::Color3 tint) {
					Add(at, in, size, tint);
					const glm::vec3 across =
						std::fabs(out.y) > 0.5f ? glm::vec3(1, 0, 0) : glm::vec3(0, 1, 0);
					Add(at + out * 0.3f, glm::angleAxis(2 * RIGHT, across) * in, size + 0.6f, pale);
				};
			wall({0, 0, -3}, {0, 0, -1}, glm::quat(1, 0, 0, 0), {6, 3}, pale);
			wall({0, 0, 3}, {0, 0, 1}, turned(2 * RIGHT), {6, 3}, {0.1f, 0.8f, 0.1f});
			wall({-3, 0, 0}, {-1, 0, 0}, turned(RIGHT), {6, 3}, {0.9f, 0.1f, 0.05f});
			wall({3, 0, 0}, {1, 0, 0}, turned(-RIGHT), {6, 3}, pale);
			wall({0, 1.5f, 0}, {0, 1, 0}, glm::angleAxis(RIGHT, glm::vec3(1, 0, 0)), {6, 6}, pale);
			wall({0, -1.5f, 0}, {0, -1, 0}, UPWARDS, {6, 6}, pale);
			Add({0, 1.0f, 2.9f}, turned(2 * RIGHT), {1.5f, 0.5f}, {1, 1, 1}).EmissiveStrength = 12.0f;
			Probe.Size = {6, 3, 6};
			Probe.Resolution = 128;
		}

		// Hangs a square of 1.6 metres on the far wall, before the eye.
		void Hang(float across, bool metal, uint8_t roughness) {
			assets::TextureData even;
			even.Width = even.Height = 1;
			even.Format = assets::TextureFormat::RGBA8;
			even.Pixels.assign(4, std::byte{roughness});
			const core::Name name("hall.rough" + std::to_string(roughness));
			REQUIRE(Fixture.Render.AddTexture(name, even));
			if (Mirror == 0) {
				Mirror = Rows.size();
				Add({0, 0, 0}, glm::quat(1, 0, 0, 0), {1.6f, 1.6f}, {1, 1, 1});
			}
			scene::DrawInstance &row = Rows[Mirror];
			row.Frame.Position = {across, 0, -2.9f};
			row.Tint = metal ? core::Color3{0.95f, 0.9f, 0.8f} : core::Color3{0, 0, 0};
			row.RoughnessMap = name;
			row.MetalnessMap = core::Name(metal ? "stage.white" : "stage.black");
			row.SpecularFactor = 1.0f;
			View.CameraFrame = core::CFrame({across, 0, 1});
		}

		// The light of the room for what does not shine, so that only the shine is in question.
		void LightWalls() {
			scene::LightProbes probes;
			probes.Size = Probe.Size;
			probes.Spacing = 0.75f;
			View.Instances = Rows;
			ProbeBake bake(core::CFrame(core::Vector3{0, 0, 0}), probes, {.Samples = 64});
			for (int calls = 0; calls < 5000 && bake.Phase() == ProbeBakePhase::Working; ++calls)
				(void)bake.Advance(Fixture.Render, View);
			REQUIRE(bake.Phase() == ProbeBakePhase::Done);
			REQUIRE(Fixture.Render.AddTexture(core::Name("hall-walls"), bake.Picture()));
			scene::LightProbeState &state = View.Lighting.LightProbes[0];
			state.Size = probes.Size;
			state.Counts = scene::ProbeGridOf(probes.Size, probes.Spacing).Counts;
			state.Intensity = 1.0f;
			state.Baked = core::Name("hall-walls");
			View.Lighting.LightProbeCount = 1;
		}

		assets::TextureData Bake(const char *name) {
			View.Instances = Rows;
			View.Lights = Lights;
			ProbeBake bake(Place, Probe, {.Samples = 128});
			const auto begun = std::chrono::steady_clock::now();
			int calls = 0;
			while (bake.Advance(Fixture.Render, View) == ProbeBakePhase::Working && calls < 5000)
				++calls;
			const double took =
				std::chrono::duration<double>(std::chrono::steady_clock::now() - begun).count();
			WARN(name << " baked in " << took << " s, " << calls << " calls");
			REQUIRE(bake.Phase() == ProbeBakePhase::Done);
			CHECK(bake.Buried() == 0);
			REQUIRE(Fixture.Render.AddTexture(core::Name(name), bake.Picture()));
			return bake.Picture();
		}

		void Use(const char *name) {
			View.Lighting.ReflectionProbes[0] = {
				Place, Probe.Size, Probe.Offset, Probe.Intensity, Probe.Fade, core::Name(name)
			};
			View.Lighting.ReflectionProbeCount = 1;
		}
		using Stage::Use;

		HdrImage Shot(const char *name) {
			for (int frame = 0; frame < 3; ++frame)
				Draw();
			HdrImage image = Capture("image-export");
			image.Save(name);
			return image;
		}
	};
}

TEST_CASE("a mirror shows the room behind the eye by a baked probe", "[render][gpu][reflection-probes]") {
	Hall hall;
	hall.Hang(0.0f, true, 0);
	hall.LightWalls();
	hall.Probe.Offset = {0.6f, 0.2f, 0.4f};
	const assets::TextureData picture = hall.Bake("hall-plain");
	const ReflectionPicture layout = ReflectionPictureOf(hall.Probe.Resolution);
	REQUIRE(picture.Width == layout.Width);
	REQUIRE(picture.Height == layout.Height);
	// The same box said another way round has the same to say.
	core::CFrame &place = hall.Place;
	place = core::CFrame(core::Vector3{0, 0, 0}, glm::angleAxis(RIGHT, glm::vec3(0, 1, 0)));
	const core::Vector3 turned = place.PointToObjectSpace(core::Vector3{0.6f, 0.2f, 0.4f});

	struct Look {
		const char *Name;
		bool Metal;
		uint8_t Roughness;
		float Across;
		// Of the error without the probe, as displayed.
		float Most;
	};
	for (const Look look :
		 {Look{"mirror", true, 0, 0.0f, 0.5f},
		  Look{"mirror-aside", true, 0, 1.6f, 0.5f},
		  Look{"brushed", true, 64, 0.0f, 0.5f},
		  Look{"lacquer", false, 25, 0.0f, 0.5f},
		  Look{"satin", false, 77, 1.6f, 0.7f}}) {
		const std::string name = look.Name;
		hall.Hang(look.Across, look.Metal, look.Roughness);
		hall.View.Lighting.ReflectionProbeCount = 0;
		const HdrImage without = hall.Shot(("hall-" + name + "-without").c_str());
		place = core::CFrame(core::Vector3{0, 0, 0});
		hall.Probe.Offset = {0.6f, 0.2f, 0.4f};
		hall.Use("hall-plain");
		const HdrImage with = hall.Shot(("hall-" + name + "-with").c_str());
		hall.View.Lighting.ScreenSpaceReflections = scene::ScreenSpaceReflectionsQuality::Full;
		const HdrImage both = hall.Shot(("hall-" + name + "-both").c_str());
		hall.View.Lighting.ScreenSpaceReflections = scene::ScreenSpaceReflectionsQuality::Off;
		place = core::CFrame(core::Vector3{0, 0, 0}, glm::angleAxis(RIGHT, glm::vec3(0, 1, 0)));
		hall.Probe.Offset = turned;
		hall.Use("hall-plain");
		const HdrImage aside = hall.Shot(("hall-" + name + "-turned").c_str());
		const HdrImage truth = TracedTruth(hall, 256, 6);
		truth.Save("hall-" + name + "-truth");
		const glm::vec3 seen = Middle(with), wanted = Middle(truth), plain = Middle(without);
		WARN(
			name << ": error " << Apart(without, truth) << " without, " << Apart(with, truth) << " with, "
				 << Apart(both, truth) << " with the screen too; light " << plain.g << " without, " << seen.r
				 << " " << seen.g << " " << seen.b << " with, " << wanted.r << " " << wanted.g << " "
				 << wanted.b << " traced"
		);
		CHECK(Apart(with, truth) < look.Most * Apart(without, truth));
		CHECK(Apart(both, truth) < look.Most * Apart(without, truth));
		CHECK(Apart(with, aside) < 0.004f);
	}
}

TEST_CASE("a probe leaves the sky to the frame", "[render][gpu][reflection-probes]") {
	Hall hall;
	hall.Hang(0.0f, true, 0);
	// Take the wall and the lamp behind the eye away, both faces.
	std::erase_if(hall.Rows, [](const scene::DrawInstance &row) { return row.Frame.Position.Z > 2.5f; });
	const assets::TextureData picture = hall.Bake("open");
	const ReflectionPicture layout = ReflectionPictureOf(hall.Probe.Resolution);
	// The way out is +Z: the middle of the lower side of the square's inner diamond.
	const uint32_t half = layout.Side / 2;
	const glm::vec4 out = Texel(picture, 1 + half, 1 + layout.Side - 3), in = Texel(picture, 1 + half, 3),
					up = Texel(picture, 1 + half, 1 + half);
	CAPTURE(out.r, out.a, in.r, in.a, up.r, up.a);
	CHECK(out == glm::vec4(0.0f));
	CHECK(in.a == 1.0f);
	CHECK(up.a == 1.0f);
	CHECK(up.r > 0.0f);
	// The roughest copy has some of both everywhere.
	const uint32_t last = layout.Levels - 1;
	const glm::vec4 rough = Texel(
		picture, layout.LeftOf(last) + 1 + layout.SideOf(last) / 2, layout.TopOf(last) + layout.SideOf(last)
	);
	CAPTURE(rough.a);
	CHECK(rough.a > 0.1f);
	CHECK(rough.a < 0.9f);

	// The mirror shows the sky of the frame through the opening, as it does without a probe, and
	// another sky without another bake. It keeps nothing of the flat light.
	auto &sky = hall.View.Lighting.EnvironmentState;
	sky.Skybox = scene::SkyboxSource::Compute;
	sky.SkyCompute.Enabled = true;
	const auto centre = [&](const char *name) {
		const HdrImage image = hall.Shot(name);
		glm::vec3 sum(0.0f);
		for (uint32_t y = EXTENT / 2 - 6; y < EXTENT / 2 + 6; ++y)
			for (uint32_t x = EXTENT / 2 - 6; x < EXTENT / 2 + 6; ++x)
				sum += image.At(x, y);
		return sum / 144.0f;
	};
	std::array<glm::vec3, 2> shown;
	for (const size_t hour : {0u, 1u}) {
		sky.SkyCompute.Zenith = sky.SkyCompute.Horizon = sky.SkyCompute.Ground =
			hour == 0 ? core::Color3{0.3f, 0.5f, 0.9f} : core::Color3{0.6f, 0.2f, 0.05f};
		hall.View.Lighting.ReflectionProbeCount = 0;
		hall.View.Lighting.ScreenSpaceReflections = scene::ScreenSpaceReflectionsQuality::Full;
		const glm::vec3 open = centre("open-sky");
		hall.View.Lighting.ScreenSpaceReflections = scene::ScreenSpaceReflectionsQuality::Off;
		const glm::vec3 none = centre("open-none");
		hall.Use("open");
		const glm::vec3 seen = shown[hour] = centre("open-probe");
		const glm::vec3 wanted = open - none;
		CAPTURE(hour, wanted.r, wanted.g, wanted.b, none.g, seen.r, seen.g, seen.b);
		CHECK(wanted.r > 0.02f);
<<<<<<< /home/declan/.cache/planets/lanes/probes/src/mono.engine/render/tests/ReflectionProbeGpu.cpp
		// The lit image keeps blue in steps of 3 %.
		for (int channel = 0; channel < 3; ++channel)
			CHECK(std::fabs(seen[channel] - wanted[channel]) < 0.03f * wanted[channel] + 0.002f);
=======
		for (int channel = 0; channel < 3; ++channel)
			CHECK(std::fabs(seen[channel] - wanted[channel]) < 0.02f * wanted.r + 0.002f);
>>>>>>> /home/declan/.cache/planets/lanes/probes/tmp/theirs
	}
	CHECK(shown[0].b > shown[0].r);
	CHECK(shown[1].b < shown[1].r);
}

TEST_CASE("a probe changes nothing outside of its box", "[render][gpu][reflection-probes]") {
	Hall hall;
	hall.Hang(0.0f, true, 0);
	(void)hall.Bake("shut");
	// Everything shines, the outsides of the walls as well.
	for (scene::DrawInstance &row : hall.Rows) {
		row.RoughnessMap = core::Name("stage.black");
		row.SpecularFactor = 1.0f;
	}
	const core::CFrame inside = hall.View.CameraFrame;
	hall.View.CameraFrame = core::CFrame::LookAt({7, 4, 8}, {0, 0, 0});
	const HdrImage plain = hall.Shot("outside-plain");
	hall.Use("shut");
	CHECK(hall.Shot("outside-probe").Pixels == plain.Pixels);
	// A picture that is none, and one that has not come, give nothing either.
	hall.View.CameraFrame = inside;
	hall.View.Lighting.ReflectionProbeCount = 0;
	const HdrImage none = hall.Shot("inside-plain");
	for (const char *wrong : {"stage.white", "never-sent"}) {
		hall.Use(wrong);
		CHECK(hall.Shot("inside-wrong").Pixels == none.Pixels);
	}
	hall.Use("shut");
	CHECK(hall.Shot("inside-probe").Pixels != none.Pixels);
	// A box that fades is weaker by its sides.
	hall.Probe.Fade = 2.0f;
	hall.Use("shut");
	const glm::vec3 faded = Middle(hall.Shot("inside-fade"));
	hall.Probe.Fade = 0.0f;
	hall.Use("shut");
	const glm::vec3 whole = Middle(hall.Shot("inside-whole"));
	CAPTURE(faded.g, whole.g);
	CHECK(faded.g < 0.5f * whole.g);
}
