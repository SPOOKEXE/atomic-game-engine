// The `ray-trace` and `path-trace` nodes inside the frames the engine ships, held
// against the picture `reference-trace` settles on from the same camera.

#include "../StageFixture.hpp"
#include "../foliage/FoliageShapes.hpp"
#include "RendererAccess.hpp"
#include "RendererState.hpp"
#include "Truth.hpp"
#include "WideLand.hpp"
#include "raytrace/GeometryRays.hpp"
#include "raytrace/PathTracer.hpp"
#include "raytrace/RayLighting.hpp"
#include "raytrace/RayScene.hpp"
#include "upscale/TemporalViews.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/render/foliage/FoliageView.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <numbers>
#include <string>
#include <thread>
#include <tuple>
#include <utility>

TEST_SUITE_ID("engine.render.raytrace.realtime")
TEST_DEPENDS("engine.render.raytrace.node")
TEST_DEPENDS("engine.render.upscalegpu")

namespace {
	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr uint32_t WIDTH = 240, HEIGHT = 160;
	const glm::quat AHEAD(1, 0, 0, 0);

	// Nothing drawn small, so what is left is the lighting's own error.
	std::string FullSize(const char *name, std::string_view settings = {}) {
		return Preset(name, "set \"scale\" \"1\" \"upscale\"\n" + std::string(settings));
	}

	// A room lit through its open side and by a panel in the ceiling, with a red
	// wall, a green wall, a block, and a mirror that shows what is behind the camera.
	void Furnish(Stage &stage) {
		stage.View.Lighting.Direct = {2.4f, 2.2f, 2.0f};
		stage.View.Lighting.Direction = {0.35f, -0.62f, -0.7f};
		const core::Color3 white{0.8f, 0.8f, 0.8f};
		const float quarter = std::numbers::pi_v<float> / 2;
		const glm::quat rightwards = glm::angleAxis(quarter, glm::vec3(0, 1, 0));
		const glm::quat leftwards = glm::angleAxis(-quarter, glm::vec3(0, 1, 0));
		stage.Add({0, -2, -5}, UPWARDS, {8, 10}, white);
		stage.Add({0, 2.4f, -6}, glm::angleAxis(quarter, glm::vec3(1, 0, 0)), {8, 6}, white);
		stage.Add({0, 0, -9}, AHEAD, {8, 6}, white);
		stage.Add({-4, 0, -5}, rightwards, {10, 6}, {0.75f, 0.1f, 0.08f});
		stage.Add({4, 0, -5}, leftwards, {10, 6}, {0.12f, 0.6f, 0.16f});
		scene::DrawInstance &panel =
			stage.Add({-1, 2.35f, -6}, glm::angleAxis(quarter, glm::vec3(1, 0, 0)), {2, 2}, white);
		panel.EmissiveTint = {1.0f, 0.9f, 0.7f};
		panel.EmissiveStrength = 5.0f;
		// A block of four sides and a top.
		const glm::vec3 at{1.2f, -1.2f, -6};
		for (int side = 0; side < 4; ++side) {
			const glm::quat turn = glm::angleAxis(0.4f + quarter * float(side), glm::vec3(0, 1, 0));
			stage.Add(at + turn * glm::vec3(0, 0, 0.8f), turn, {1.6f, 1.6f}, white);
		}
		stage.Add(
			at + glm::vec3(0, 0.8f, 0),
			glm::angleAxis(0.4f, glm::vec3(0, 1, 0)) * UPWARDS,
			{1.6f, 1.6f},
			white
		);
		scene::DrawInstance &mirror =
			stage.Add({-1.6f, 0, -8.95f}, AHEAD, {2.6f, 2.6f}, {0.95f, 0.95f, 0.95f});
		mirror.RoughnessMap = core::Name("stage.black");
		mirror.MetalnessMap = core::Name("stage.white");
		mirror.SpecularFactor = 1.0f;
		// Behind the camera, seen only in the mirror.
		scene::DrawInstance &sign = stage.Add(
			{-3.5f, 0, 6}, glm::angleAxis(2 * quarter, glm::vec3(0, 1, 0)), {4, 4}, {0.1f, 0.2f, 0.9f}
		);
		sign.EmissiveTint = {0.1f, 0.25f, 1.0f};
		sign.EmissiveStrength = 1.0f;
	}

	// The settled picture of the scene as it stands, over the bounces that still show.
	HdrImage Settled(Stage &stage) {
		return TracedTruth(stage, 2048, 6);
	}

	// The part of the picture whose displayed value is off by more than `limit`.
	float Outliers(const HdrImage &image, const HdrImage &truth, float limit) {
		size_t count = 0;
		for (size_t index = 0; index < image.Pixels.size(); ++index) {
			const glm::vec3 apart = glm::min(glm::vec3(image.Pixels[index]), glm::vec3(1.0f)) -
									glm::min(glm::vec3(truth.Pixels[index]), glm::vec3(1.0f));
			count += std::max({apart.r, apart.g, apart.b}) > limit ? 1 : 0;
		}
		return float(count) / float(image.Pixels.size());
	}

	// The mean light of a picture, where no single pixel counts for more than four.
	float MeanLight(const HdrImage &image) {
		glm::dvec3 sum(0.0);
		for (const glm::vec4 &pixel : image.Pixels)
			sum += glm::dvec3(glm::min(glm::vec3(pixel), glm::vec3(4.0f)));
		return float((sum.r + sum.g + sum.b) / double(image.Pixels.size()));
	}

	// The land of `WideLand` under a low sun, seen from sixty metres up.
	void OverLand(Stage &stage, const WideLand &land) {
		stage.Rows = land.Rows;
		stage.View.InstanceRevision = 7;
		stage.View.Camera.FieldOfViewRadians = 1.1f;
		stage.View.Camera.FarPlane = 12'000.0f;
		stage.View.Lighting.Direct = {2.2f, 2.0f, 1.8f};
		stage.View.Lighting.Direction = {0.5f, -0.55f, -0.65f};
		stage.View.Lighting.OutdoorAmbient = {0.45f, 0.55f, 0.75f};
		stage.View.CameraFrame = core::CFrame::Angles(-0.12f, 0.0f, 0.0f);
		stage.View.CameraFrame.Position = {0.0f, 60.0f, 0.0f};
	}

	// Draws until rays meet the whole of what they are meant to.
	RayScene &Arrived(Stage &stage) {
		stage.Draw();
		RayScene &scene =
			RaySceneFor(*RendererAccess::State(stage.Fixture.Render), stage.View, RayUse::Light);
		for (int frame = 0; frame < 400 && (frame < 16 || !scene.Complete()); ++frame)
			stage.Draw();
		return scene;
	}

	// A surface shader that paints a part as bright as its first parameter.
	core::Name AddLevelShader(Stage &stage) {
		const core::Name name("traced.level");
		ShaderCompiler compiler;
		const auto assembled = AssembleShader(
			"traced.level",
			"#pragma parameter float level = 0\n"
			"void Surface(SurfaceInput i, inout SurfaceOutput o) {\n	o.Albedo = vec3(level);\n}\n",
			{}
		);
		INFO(assembled.Error);
		REQUIRE(assembled.Error.empty());
		const auto forward = compiler.Compile(assembled.Forward, ShaderStage::Fragment, "traced.level");
		const auto gbuffer = compiler.Compile(assembled.GBuffer, ShaderStage::Fragment, "traced.level");
		INFO(forward.Error << gbuffer.Error);
		REQUIRE(stage.Fixture.Render.AddMaterialShader(name, forward.SpirV, {}, gbuffer.SpirV));
		return name;
	}

	// Ends the program when what it stands for takes longer than `most`, as a loop that
	// never ends has no other way to fail.
	class EndsWithin {
	  public:
		EndsWithin(std::chrono::seconds most, const char *what)
			: Watch([this, most, what] {
				  std::unique_lock lock(Guard);
				  if (Ended.wait_for(lock, most, [this] { return Done; })) return;
				  std::fprintf(stderr, "still not done after %lld s: %s\n", (long long)most.count(), what);
				  std::fflush(stderr);
				  std::_Exit(EXIT_FAILURE);
			  }) {}
		~EndsWithin() {
			{
				const std::lock_guard lock(Guard);
				Done = true;
			}
			Ended.notify_one();
			Watch.join();
		}
		EndsWithin(const EndsWithin &) = delete;
		EndsWithin &operator=(const EndsWithin &) = delete;

	  private:
		std::mutex Guard;
		std::condition_variable Ended;
		bool Done = false;
		std::thread Watch;
	};

	// A block of clear glass, closed all round so that light bends going in and coming out.
	scene::DrawInstance &AddGlass(
		Stage &stage, glm::vec3 at, glm::quat turn, glm::vec3 size, core::Color3 colour, float thickness
	) {
		const core::Name name("stage.block");
		assets::MeshData block;
		const float quarter = std::numbers::pi_v<float> / 2;
		for (int side = 0; side < 6; ++side) {
			const glm::quat turned = side < 4
										 ? glm::angleAxis(quarter * float(side), glm::vec3(0, 1, 0))
										 : glm::angleAxis(side == 4 ? quarter : -quarter, glm::vec3(1, 0, 0));
			const auto first = uint32_t(block.Vertices.size());
			const glm::vec3 out = turned * glm::vec3(0, 0, 1);
			for (const glm::vec2 corner : {glm::vec2(-1, -1), {1, -1}, {1, 1}, {-1, 1}}) {
				const glm::vec3 place = turned * glm::vec3(corner * 0.5f, 0.5f);
				block.Vertices.push_back(
					{{place.x, place.y, place.z}, {out.x, out.y, out.z}, {corner.x, corner.y}}
				);
			}
			for (const uint32_t index : {0u, 1u, 2u, 0u, 2u, 3u})
				block.Indices.push_back(first + index);
		}
		block.ComputeBounds();
		REQUIRE(stage.Fixture.Render.AddMesh(name, block));
		scene::DrawInstance &row = stage.Add(at, turn, {size.x, size.y}, colour);
		row.Mesh = name;
		row.HalfExtent.Z = size.z * 0.5f;
		row.RoughnessMap = core::Name("stage.black");
		row.MetalnessMap = core::Name("stage.black");
		row.SpecularFactor = 1.0f;
		row.TransmissionFactor = 1.0f;
		row.IndexOfRefraction = 1.5f;
		row.Thickness = thickness;
		return row;
	}

	// How far a picture is from the reference where it shows a surface. The sky is
	// none, and only the reference draws one in a world without.
	float LandError(const HdrImage &image, const HdrImage &truth) {
		return DisplayError(image, truth, [&image](uint32_t x, uint32_t y) {
			return glm::dot(image.At(x, y), glm::vec3(1.0f)) > 0.0f;
		});
	}
}

TEST_CASE("the traced frames come close to the reference and stay still", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	Furnish(stage);
	const HdrImage truth = Settled(stage);
	truth.Save("room-reference");
	stage.Use(Raster());
	const HdrImage plain = stage.Capture("image-export");
	plain.Save("room-raster");
	const float raster = DisplayError(plain, truth);
	const std::array names{"Ray Traced Performance", "Ray Traced Quality", "Path Traced"};
	std::array<float, 3> errors{};
	for (size_t index = 0; index < names.size(); ++index) {
		stage.Use(Preset(names[index]));
		stage.View.Slot = 1 + index;
		const FrameResult first = stage.Draw();
		CHECK(first.Ran(core::Name(index == 2 ? "path-trace" : "ray-trace")));
		const float cold = DisplayError(stage.Capture("image-export"), truth);
		for (int frame = 0; frame < 80; ++frame)
			stage.Draw();
		const HdrImage settled = stage.Capture("image-export");
		settled.Save("room-" + std::string(names[index]));
		const HdrImage next = stage.Capture("image-export");
		errors[index] = DisplayError(settled, truth);
		const float boil = DisplayError(next, settled);
		UNSCOPED_INFO(
			names[index] << ": first " << cold << ", settled " << errors[index] << ", boil " << boil
						 << ", brighter by a quarter " << Outliers(settled, truth, 0.25f)
		);
		CHECK(boil < 0.01f);
		CHECK(Outliers(settled, truth, 0.25f) < 0.01f);
		// Averages stored again every frame neither darken nor smear with time.
		for (int frame = 0; frame < 160; ++frame)
			stage.Draw();
		const HdrImage last = stage.Capture("image-export");
		const float later = DisplayError(last, truth);
		// What a store that rounds down takes is 0.0035 of it by now.
		const float kept = MeanLight(last) / MeanLight(settled);
		UNSCOPED_INFO("two hundred and forty frames in " << later << ", light kept " << kept);
		CHECK(later < errors[index] + 0.002f);
		CHECK(kept > 0.9985f);
	}
	INFO("raster " << raster);
	CHECK(errors[0] < 0.6f * raster);
	CHECK(errors[1] < errors[0]);
	CHECK(errors[2] < errors[0]);
	CHECK(errors[2] < 0.032f);
}

TEST_CASE("the traced light follows a moving camera and a moving block", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	Furnish(stage);
	for (const char *name : {"Ray Traced Quality", "Path Traced"}) {
		stage.View.CameraFrame.Position.X = -0.8f;
		stage.Use(Preset(name));
		for (int frame = 0; frame < 40; ++frame)
			stage.Draw();
		for (int frame = 0; frame < 20; ++frame) {
			stage.View.CameraFrame.Position.X += 0.04f;
			for (size_t row = 6; row < 11; ++row)
				stage.Rows[row].Frame.Position.X -= 0.03f;
			stage.Draw();
		}
		stage.View.CameraFrame.Position.X += 0.04f;
		const HdrImage image = stage.Capture("image-export");
		const HdrImage truth = Settled(stage);
		image.Save(std::string("moving-") + name);
		truth.Save(std::string("moving-reference-") + name);
		for (size_t row = 6; row < 11; ++row)
			stage.Rows[row].Frame.Position.X += 0.6f;
		const float error = DisplayError(image, truth), spots = Outliers(image, truth, 0.25f);
		INFO(name << ": " << error << ", brighter by a quarter " << spots);
		CHECK(error < 0.11f);
		CHECK(spots < 0.02f);
	}
}

TEST_CASE("the traced frames are right for a camera with parallel rays", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	Furnish(stage);
	// The camera stands outside, above and to the right, where the rasteriser leaves out
	// the back of the ceiling and of the right wall and a ray does not: so they go, and
	// the panel hangs on the left wall.
	for (const size_t row : {1, 4})
		stage.Rows[row].Frame.Position.Y = -1000.0f;
	stage.Rows[5].Frame = stage.Rows[3].Frame;
	stage.Rows[5].Frame.Position = {-3.95f, 0.6f, -7.0f};
	// Dim enough that nothing is lost past white.
	stage.View.Lighting.Direct = {0.8f, 0.74f, 0.66f};
	stage.View.Camera.OrthographicSize = 5.0f;
	stage.View.Camera.ObliqueAngleRadians = 0.8f;
	stage.View.Camera.ObliqueDepth = 0.35f;
	stage.View.Camera.FarPlane = 400.0f;
	// Seen a little from above and from one side, since straight ahead the floor is a line.
	const core::CFrame oblique = core::CFrame::Angles(-0.12f, 0.0f, 0.0f);
	const core::CFrame turned = core::CFrame::Angles(-0.3f, 0.22f, 0.0f);
	// Where a camera with parallel rays stands says nothing of what it shows, only what is
	// behind it: far off, everything is as far apart as before.
	struct Shot {
		scene::CameraProjection Projection;
		float Back;
		std::vector<const char *> Presets;
	};
	const std::array shots{
		Shot{
			scene::CameraProjection::Orthographic,
			9.0f,
			{"Ray Traced Performance", "Ray Traced Quality", "Path Traced"}
		},
		Shot{scene::CameraProjection::Oblique, 9.0f, {"Ray Traced Quality", "Path Traced"}},
		Shot{scene::CameraProjection::Orthographic, 160.0f, {"Ray Traced Performance"}},
	};
	const std::vector<scene::DrawInstance> rows = stage.Rows;
	const core::Vector3 middle{0.0f, -0.1f, -6.0f};
	// A quarter of the samples of a settled picture: its grain is far under these limits.
	const auto truthNow = [&] { return TracedTruth(stage, 512, 6); };
	for (const auto &[projection, back, presets] : shots) {
		const std::string lens(scene::Describe(projection));
		stage.View.Camera.Projection = projection;
		core::CFrame from = projection == scene::CameraProjection::Oblique ? oblique : turned;
		from.Position = middle - from.LookVector() * back;
		stage.View.Camera.ObliqueDistance = back;
		// The history has to follow the surfaces, and what is in the mirror. That moves with
		// its glass while the camera only slides, so it also turns.
		const auto step = [&](int frame) {
			core::CFrame at = core::CFrame::Angles(0.0f, 0.006f * float(frame), 0.0f) * from;
			at.Position = middle + from.RightVector() * (0.04f * float(frame)) - at.LookVector() * back;
			stage.View.CameraFrame = at;
			for (size_t row = 6; row < 11; ++row)
				stage.Rows[row].Frame.Position.X = rows[row].Frame.Position.X - 0.03f * float(frame);
		};
		constexpr int STEPS = 21;
		const bool near = back < 10.0f;
		step(STEPS);
		const HdrImage moving = truthNow();
		// Which pixels show the mirror there: alone and glowing, it is all there is.
		const std::vector<scene::DrawInstance> furnished = stage.Rows;
		constexpr size_t MIRROR = 11;
		for (size_t row = 0; row < stage.Rows.size(); ++row)
			if (row != MIRROR) stage.Rows[row].Frame.Position.Y = -1000.0f;
		stage.Rows[MIRROR].EmissiveTint = {1, 1, 1};
		stage.Rows[MIRROR].EmissiveStrength = 8.0f;
		stage.Use(Raster());
		const HdrImage glass = stage.Capture("image-export");
		const auto mirrored = [&glass](uint32_t x, uint32_t y) { return glass.At(x, y).g > 4.0f; };
		stage.Rows = furnished;
		step(0);
		const HdrImage truth = truthNow();
		stage.Use(Raster());
		const HdrImage plain = stage.Capture("image-export");
		const float raster = LandError(plain, truth);
		if (near) {
			truth.Save("parallel-" + lens + "-reference");
			moving.Save("parallel-" + lens + "-moving-reference");
			plain.Save("parallel-" + lens + "-raster");
		}
		for (const std::string_view name : presets) {
			INFO(lens << " from " << back << " with " << name);
			stage.Use(Preset(std::string(name).c_str()));
			for (int frame = 0; frame < 80; ++frame)
				stage.Draw();
			const HdrImage settled = stage.Capture("image-export"), next = stage.Capture("image-export");
			const float error = LandError(settled, truth), boil = DisplayError(next, settled);
			CHECK(error < 0.6f * raster);
			CHECK(error < (name.ends_with("Performance") ? 0.09f : 0.07f));
			CHECK(boil < 0.01f);
			CHECK(Outliers(settled, truth, 0.25f) < 0.05f);

			for (int frame = 1; frame < STEPS; ++frame) {
				step(frame);
				stage.Draw();
			}
			step(STEPS);
			const HdrImage moved = stage.Capture("image-export");
			const float trails = LandError(moved, moving), mirror = DisplayError(moved, moving, mirrored);
			UNSCOPED_INFO(
				"still " << error << ", moving " << trails << ", its mirror " << mirror << ", raster "
						 << raster << ", boil " << boil
			);
			// Over six seeds each, all lenses and presets: 0.052 to 0.070 as it should be, and
			// 0.098 to 0.108 with a history that stays on the glass in place of what is in it.
			CHECK(mirror < 0.085f);
			CHECK(trails < (name.ends_with("Performance") ? 0.079f : 0.057f));
			if (near) {
				settled.Save("parallel-" + lens + "-" + std::string(name));
				moved.Save("parallel-" + lens + "-moving-" + std::string(name));
			}
			step(0);
		}
	}
}

// Every kind of light goes on from its own last frame, so a turn of the camera that brings
// glass into view leaves the rest of the picture as still as it was.
TEST_CASE("glass coming into view leaves the light around it settled", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	Furnish(stage);
	stage.Use(FullSize("Ray Traced Quality"));
	++stage.View.Slot;
	for (int frame = 0; frame < 64; ++frame)
		stage.Draw();
	const HdrImage before = stage.Capture("image-export");
	AddGlass(stage, {-2.4f, 1.4f, -5}, AHEAD, {0.4f, 0.4f, 0.4f}, {1, 1, 1}, 1);
	stage.Draw();
	const HdrImage after = stage.Capture("image-export");
	after.Save("glass-arrives");
	// What a frame that knows nothing looks like.
	++stage.View.Slot;
	stage.Draw();
	const HdrImage fresh = stage.Capture("image-export");
	const auto away = [](uint32_t x, uint32_t) { return x > WIDTH * 11 / 20; };
	const float shift = DisplayError(after, before, away), noise = DisplayError(fresh, before, away);
	INFO("off by " << shift << " with the glass, by " << noise << " for a new view");
	CHECK(shift < 0.5f * noise);
}

TEST_CASE("light bends through a pane as far as glass bends it", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	const float quarter = std::numbers::pi_v<float> / 2;
	// A wall that glows left of the middle and is black right of it, behind a pane two metres
	// thick turned by an eighth. The side of a pane it leaves by is parallel to the first, so a
	// ray goes on as it came, moved to the side.
	const float wall = 8.0f, depth = 2.0f, index = 1.5f;
	scene::DrawInstance &lit = stage.Add({-10, 0, -wall}, AHEAD, {20, 20}, {0, 0, 0});
	lit.EmissiveTint = {1.0f, 1.0f, 1.0f};
	lit.EmissiveStrength = 0.8f;
	stage.Add({10, 0, -wall}, AHEAD, {20, 20}, {0, 0, 0});
	AddGlass(
		stage, {0, 0, -4}, glm::angleAxis(quarter / 2, glm::vec3(0, 1, 0)), {5, 5, depth}, {1, 1, 1}, depth
	);
	// The angle the wall's edge is seen at: where the way to the side is undone by the pane.
	float seen = 0.0f;
	for (int turn = 0; turn < 32; ++turn) {
		const float enters = quarter / 2 + seen, sine = std::sin(enters);
		const float beside =
			depth * sine * (1.0f - std::cos(enters) / std::sqrt(index * index - sine * sine));
		seen = std::atan(beside / std::cos(seen) / wall);
	}
	const float expected = std::tan(seen) * HEIGHT / 2.0f;
	REQUIRE(expected > 5.0f);

	const auto edge = [](const HdrImage &image) {
		const auto level = [&](uint32_t x) { return image.At(x, HEIGHT / 2).g; };
		const float half = 0.5f * level(WIDTH / 2 - 10);
		for (uint32_t x = WIDTH / 2 - 10; x < WIDTH / 2 + 30; ++x)
			if (level(x + 1) < half) {
				const float before = level(x), after = level(x + 1);
				return float(x) + 0.5f + (before - half) / std::max(before - after, 1e-6f) - WIDTH / 2.0f;
			}
		return 1e3f;
	};
	for (const char *name : {"Ray Traced Quality", "Path Traced"}) {
		stage.Use(FullSize(name));
		++stage.View.Slot;
		for (int frame = 0; frame < 48; ++frame)
			stage.Draw();
		const HdrImage image = stage.Capture("image-export");
		image.Save(std::string("pane-") + name);
		INFO(name << ": the edge is " << edge(image) << " pixels right of the middle, for " << expected);
		CHECK(std::abs(edge(image) - expected) < 1.0f);
	}
	const HdrImage truth = TracedTruth(stage, 256, 6);
	truth.Save("pane-reference");
	INFO("the reference has it " << edge(truth) << " pixels right, for " << expected);
	CHECK(std::abs(edge(truth) - expected) < 1.0f);
}

// A tank: a pane, water and a pane, twice. The water reaches a little into the panes, as an author
// makes it, for two sides at one place are met in either order.
TEST_CASE(
	"light keeps its way and its colour through a stack of clear things", "[render][gpu][raytrace][.]"
) {
	Stage stage(WIDTH, HEIGHT);
	const float leans = std::numbers::pi_v<float> / 6;
	const float wall = 9.0f, pane = 0.3f, water = 1.5f, over = 0.02f;
	const core::Color3 blue{0.55f, 0.8f, 0.9f};
	scene::DrawInstance &lit = stage.Add({-10, 0, -wall}, AHEAD, {20, 20}, {0, 0, 0});
	lit.EmissiveTint = {1.0f, 1.0f, 1.0f};
	lit.EmissiveStrength = 0.8f;
	stage.Add({10, 0, -wall}, AHEAD, {20, 20}, {0, 0, 0});
	const glm::quat turn = glm::angleAxis(leans, glm::vec3(0, 1, 0));
	const auto add = [&](float at, float deep, float index, core::Color3 colour) {
		scene::DrawInstance &row = AddGlass(
			stage, glm::vec3(0, 0, -4.5f) + turn * glm::vec3(0, 0, at), turn, {8, 8, deep}, colour, 1.0f
		);
		row.IndexOfRefraction = index;
	};
	for (const float middle : {-1.5f, 1.5f}) {
		add(middle - (water + pane) / 2, pane, 1.5f, {1, 1, 1});
		add(middle + (water + pane) / 2, pane, 1.5f, {1, 1, 1});
		add(middle, water + 2 * over, 1.333f, blue);
	}
	// All sides are parallel, so a ray leaves the stack as it came, moved to the side by each layer.
	float seen = 0.0f, inWater = 0.0f;
	for (int round = 0; round < 32; ++round) {
		const float enters = leans + seen, sine = std::sin(enters);
		float beside = 0.0f;
		for (const auto &[deep, index] : {std::pair{4 * pane, 1.5f}, {2 * water, 1.333f}})
			beside += deep * sine * (1.0f - std::cos(enters) / std::sqrt(index * index - sine * sine));
		seen = std::atan(beside / std::cos(seen) / wall);
		inWater = 2 * water / std::sqrt(1.0f - sine * sine / (1.333f * 1.333f));
	}
	const float expected = std::tan(seen) * HEIGHT / 2.0f;
	// The part of light that a border lets through, over both ways it swings.
	const auto passes = [&](float before, float after) {
		const float sine = std::sin(leans + seen),
					one = std::sqrt(1.0f - sine * sine / (before * before)),
					two = std::sqrt(1.0f - sine * sine / (after * after));
		const float across = (before * one - after * two) / (before * one + after * two),
					along = (after * one - before * two) / (after * one + before * two);
		return 1.0f - 0.5f * (across * across + along * along);
	};
	const float borders = std::pow(passes(1.0f, 1.5f) * passes(1.5f, 1.333f), 4.0f);
	const glm::vec3 left = 0.8f * borders * glm::pow(glm::vec3(blue.R, blue.G, blue.B), glm::vec3(inWater));

	const auto check = [&](const HdrImage &image, const std::string &name) {
		image.Save("tank-" + name);
		const auto level = [&](uint32_t x) { return image.At(x, HEIGHT / 2).g; };
		const float half = 0.5f * level(WIDTH / 2 - 10);
		float edge = 1e3f;
		for (uint32_t x = WIDTH / 2 - 10; x < WIDTH / 2 + 40 && edge > 1e2f; ++x)
			if (level(x + 1) < half)
				edge = float(x) + 0.5f + (level(x) - half) / std::max(level(x) - level(x + 1), 1e-6f) -
					   WIDTH / 2.0f;
		glm::vec3 light(0.0f);
		for (uint32_t x = WIDTH / 2 - 6; x < WIDTH / 2 + 2; ++x)
			light += glm::vec3(image.At(x, HEIGHT / 2)) / 8.0f;
		INFO(name << ": the edge is " << edge << " pixels right of the middle, for " << expected);
		INFO(
			"light " << light.r << " " << light.g << " " << light.b << ", for " << left.r << " " << left.g
					 << " " << left.b
		);
		CHECK(std::abs(edge - expected) < 1.0f);
		// What bounces to and fro between the sides comes on top.
		for (int channel = 0; channel < 3; ++channel)
			CHECK(std::abs(light[channel] - left[channel]) < 0.12f * left[channel]);
	};
	check(TracedTruth(stage, 256, 6), "reference");
	for (const char *name : {"Ray Traced Quality", "Path Traced"}) {
		stage.Use(FullSize(name));
		++stage.View.Slot;
		for (int frame = 0; frame < 48; ++frame)
			stage.Draw();
		check(stage.Capture("image-export"), name);
	}
}

TEST_CASE("traced glass comes close to the reference", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	Furnish(stage);
	AddGlass(
		stage,
		{-0.9f, -0.7f, -4.2f},
		glm::angleAxis(0.5f, glm::vec3(0, 1, 0)),
		{1.5f, 1.8f, 1.5f},
		{0.6f, 0.85f, 1.0f},
		1.5f
	);
	const HdrImage truth = Settled(stage);
	truth.Save("glass-reference");
	// The middle of the block, off its outline.
	const auto within = [](uint32_t x, uint32_t y) {
		return x > WIDTH / 2 - 32 && x < WIDTH / 2 - 4 && y > HEIGHT / 2 - 2 && y < HEIGHT / 2 + 28;
	};
	const auto settled = [&](const std::string &document, const char *shot) {
		stage.Use(document);
		++stage.View.Slot;
		for (int frame = 0; frame < 64; ++frame)
			stage.Draw();
		const HdrImage image = stage.Capture("image-export");
		image.Save(shot);
		return image;
	};
	const float raster = DisplayError(
		settled(FullSize("Ray Traced Quality", "set \"refraction\" \"off\" \"ray-trace\"\n"), "glass-off"),
		truth,
		within
	);
	// How far one frame may be from the next. What is left are the edges seen in the block, a
	// pixel wide, as the upscaler moves the camera within a pixel.
	for (const auto &[name, node, size, boils] :
		 {std::tuple{"Ray Traced Quality", "ray-trace", "full", 0.03f},
		  {"Ray Traced Quality", "ray-trace", "half", 0.05f},
		  {"Path Traced", "path-trace", "full", 0.03f}}) {
		const std::string document =
			FullSize(name, "set \"refraction\" \"" + std::string(size) + "\" \"" + node + "\"\n");
		const HdrImage image = settled(document, (std::string("glass-") + name + "-" + size).c_str());
		const HdrImage next = stage.Capture("image-export");
		next.Save(std::string("glass-next-") + name + "-" + size);
		const float error = DisplayError(image, truth, within), boil = DisplayError(next, image, within);
		INFO(name << " at " << size << ": " << error << ", untraced " << raster << ", boil " << boil);
		CHECK(error < 0.5f * raster);
		CHECK(boil < boils);
	}
}

// Strips of light over dim lacquer, seen through a block that turns. Nothing says how the picture
// in the block moves, so frames kept of it would draw each strip several times over, and to keep
// none would leave the lit wall in grain.
TEST_CASE(
	"a turning glass shows neon without a trail and a wall without grain", "[render][gpu][raytrace][.]"
) {
	Stage stage(WIDTH, HEIGHT);
	stage.Add({0, 0, -8}, AHEAD, {24, 24}, {0.3f, 0.3f, 0.3f});
	for (int strip = -3; strip <= 3; ++strip) {
		scene::DrawInstance &lit = stage.Add({1.4f * float(strip), 0, -7.6f}, AHEAD, {0.16f, 9}, {0, 0, 0});
		lit.EmissiveTint = {0.4f, 1.0f, 0.8f};
		lit.EmissiveStrength = 1.5f;
	}
	const size_t block = stage.Rows.size();
	const auto pose = [](int frame) {
		const float angle = 0.3f + 0.012f * float(frame);
		return glm::angleAxis(angle, glm::vec3(0, 1, 0)) * glm::angleAxis(0.4f, glm::vec3(1, 0, 0));
	};
	AddGlass(stage, {0, 0, -4}, pose(0), {1.9f, 1.9f, 1.9f}, {0.7f, 1.0f, 0.8f}, 1.9f);
	const auto turnTo = [&](int frame) { stage.Rows[block].Frame = core::CFrame({0, 0, -4}, pose(frame)); };
	const auto within = [](uint32_t x, uint32_t y) {
		return std::abs(int(x) - int(WIDTH / 2)) < 24 && std::abs(int(y) - int(HEIGHT / 2)) < 24;
	};
	for (const auto &[name, most] : {std::pair{"Ray Traced Quality", 0.05f}, {"Path Traced", 0.05f}}) {
		stage.Use(FullSize(name));
		++stage.View.Slot;
		for (int frame = 0; frame < 40; ++frame) {
			turnTo(frame);
			stage.Draw();
		}
		turnTo(40);
		const HdrImage turning = stage.Capture("image-export");
		++stage.View.Slot;
		for (int frame = 0; frame < 64; ++frame)
			stage.Draw();
		const HdrImage still = stage.Capture("image-export");
		turning.Save(std::string("turning-") + name);
		still.Save(std::string("turned-") + name);
		const float error = DisplayError(turning, still, within);
		INFO(name << ": " << error << " from the same block at rest");
		CHECK(error < most);
	}
}

// The same block over a floor that mirrors it, whose own surface tells the denoiser nothing of the
// edges in its picture.
TEST_CASE("a mirror shows neon and a turning glass without flicker", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	stage.Add({0, 0, -8}, AHEAD, {24, 24}, {0.3f, 0.3f, 0.3f});
	for (int strip = -3; strip <= 3; ++strip) {
		scene::DrawInstance &lit = stage.Add({1.4f * float(strip), 0, -7.6f}, AHEAD, {0.16f, 9}, {0, 0, 0});
		lit.EmissiveTint = {0.4f, 1.0f, 0.8f};
		lit.EmissiveStrength = 1.5f;
	}
	scene::DrawInstance &floor = stage.Add({0, -1.2f, -4}, UPWARDS, {24, 7}, {0.8f, 0.85f, 0.9f});
	floor.RoughnessMap = core::Name("stage.black");
	floor.MetalnessMap = core::Name("stage.white");
	floor.SpecularFactor = 1.0f;
	const size_t block = stage.Rows.size();
	const auto pose = [](int frame) {
		const float angle = 0.3f + 0.012f * float(frame);
		return glm::angleAxis(angle, glm::vec3(0, 1, 0)) * glm::angleAxis(0.4f, glm::vec3(1, 0, 0));
	};
	const glm::vec3 at{0, 0.3f, -4};
	AddGlass(stage, at, pose(0), {1.9f, 1.9f, 1.9f}, {0.7f, 1.0f, 0.8f}, 1.9f);
	const auto turnTo = [&](int frame) {
		stage.Rows[block].Frame = core::CFrame({at.x, at.y, at.z}, pose(frame));
	};
	// Where the floor shows the block, and all of the floor in front of the wall.
	const auto within = [](uint32_t x, uint32_t y) {
		return std::abs(int(x) - int(WIDTH / 2)) < 14 && y > 122 && y < 146;
	};
	const auto mirrored = [](uint32_t, uint32_t y) { return y > 110; };
	for (const auto &[name, node, size] :
		 {std::tuple{"Ray Traced Quality", "ray-trace", "full"},
		  {"Ray Traced Quality", "ray-trace", "half"},
		  {"Path Traced", "path-trace", "full"}}) {
		const char *const effect = std::string_view(node) == "path-trace" ? "indirect" : "reflections";
		// With no upscaler each frame has the same edges, and what differs is noise or a trail.
		stage.Use(Preset(
			name,
			"set \"method\" \"none\" \"upscale\"\nset \"" + std::string(effect) + "\" \"" + size + "\" \"" +
				node + "\"\n"
		));
		++stage.View.Slot;
		for (int frame = 0; frame < 40; ++frame) {
			turnTo(frame);
			stage.Draw();
		}
		turnTo(40);
		const HdrImage turning = stage.Capture("image-export");
		++stage.View.Slot;
		for (int frame = 0; frame < 64; ++frame)
			stage.Draw();
		const HdrImage still = stage.Capture("image-export"), next = stage.Capture("image-export");
		const std::string shot = std::string(name) + "-" + size;
		turning.Save("mirrored-turning-" + shot);
		still.Save("mirrored-still-" + shot);
		next.Save("mirrored-next-" + shot);
		const float error = DisplayError(turning, still, within), boil = DisplayError(next, still, mirrored);
		INFO(shot << ": " << error << " from the same block at rest, boil " << boil);
		CHECK(error < 0.05f);
		CHECK(boil < 0.02f);
	}
}

// What a ball shows moves over it as nothing else does, so a history that follows the ball, or
// takes its picture for one behind flat glass, has the shadows in it somewhere else and wipes
// them out. Where they belong is worked out here from the shapes alone.
TEST_CASE("a mirror ball keeps the shadows it shows as the camera moves", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	const float quarter = std::numbers::pi_v<float> / 2, ground = -1.0f, radius = 1.0f, wall = 1.6f;
	const glm::vec3 middle{0, 0, -3}, sun = glm::normalize(glm::vec3(0.75f, 1.0f, 0.25f));
	// The wall's sides along z and y.
	const glm::vec2 low{-2.2f, ground}, high{-0.6f, 1.4f};
	stage.View.Lighting.Direct = {2.4f, 2.2f, 2.0f};
	stage.View.Lighting.Direction = {-sun.x, -sun.y, -sun.z};
	stage.View.Lighting.OutdoorAmbient = {0.3f, 0.35f, 0.45f};
	stage.Add({0, ground, -1}, UPWARDS, {30, 30}, {0.7f, 0.7f, 0.7f});
	stage.Add(
		{wall, (low.y + high.y) / 2, (low.x + high.x) / 2},
		glm::angleAxis(-quarter, glm::vec3(0, 1, 0)),
		{high.x - low.x, high.y - low.y},
		{0.7f, 0.7f, 0.7f}
	);
	const core::Name sphere("stage.sphere");
	REQUIRE(stage.Fixture.Render.AddMesh(sphere, assets::MakeBuiltin(assets::BuiltinMesh::Sphere)));
	scene::DrawInstance &ball = stage.Add(middle, AHEAD, {2 * radius, 2 * radius}, {0.95f, 0.95f, 0.95f});
	ball.Mesh = sphere;
	ball.HalfExtent.Z = radius;
	ball.RoughnessMap = core::Name("stage.black");
	ball.MetalnessMap = core::Name("stage.white");
	ball.SpecularFactor = 1.0f;

	// How a way from a place runs into the wall, which is `wider` than it is by some metres.
	const auto walled = [&](glm::vec3 from, glm::vec3 way, float wider) {
		const float far = (wall - from.x) / way.x;
		const glm::vec3 at = from + way * far;
		return far > 0.0f && at.z > low.x - wider && at.z < high.x + wider && at.y > low.y - wider &&
			   at.y < high.y + wider;
	};
	// What of the ground each pixel shows in the ball, off all edges.
	enum class Shows : uint8_t { Other, Lit, Shaded };
	const auto shownFrom = [&](float eye) {
		std::vector<Shows> shows(size_t(WIDTH) * HEIGHT, Shows::Other);
		for (uint32_t y = 0; y < HEIGHT; ++y)
			for (uint32_t x = 0; x < WIDTH; ++x) {
				const glm::vec2 screen = (glm::vec2(x, y) + 0.5f) / glm::vec2(WIDTH, HEIGHT) * 2.0f - 1.0f;
				const glm::vec3 way =
					glm::normalize(glm::vec3(screen.x * float(WIDTH) / HEIGHT, -screen.y, -1.0f));
				const glm::vec3 from = glm::vec3(eye, 0, 0) - middle;
				const float along = glm::dot(from, way),
							left = along * along - glm::dot(from, from) + radius * radius;
				if (left <= 0.0f) continue;
				const glm::vec3 normal = (from + way * (-along - std::sqrt(left))) / radius;
				const glm::vec3 off = glm::reflect(way, normal), start = middle + normal * radius;
				if (glm::dot(way, normal) > -0.25f || off.y > -0.05f || walled(start, off, 0.1f)) continue;
				const glm::vec3 place = start + off * ((ground - start.y) / off.y);
				if (std::abs(place.x) > 6.0f || std::abs(place.z + 1.0f) > 6.0f) continue;
				// Not in the shade of the ball itself.
				const glm::vec3 apart = place - middle;
				const float nears = glm::dot(apart, sun);
				if (nears < 0.0f && glm::dot(apart, apart) - nears * nears < 1.96f * radius * radius)
					continue;
				const bool shaded = walled(place, sun, -0.12f);
				if (shaded == walled(place, sun, 0.12f))
					shows[y * WIDTH + x] = shaded ? Shows::Shaded : Shows::Lit;
			}
		return shows;
	};
	// The light of the shaded ground for each part of the light of the rest.
	const auto shade = [](const HdrImage &image, const std::vector<Shows> &shows) {
		std::array<float, 3> light{}, count{};
		for (size_t index = 0; index < shows.size(); ++index) {
			light[size_t(shows[index])] += image.Pixels[index].g;
			++count[size_t(shows[index])];
		}
		REQUIRE(count[size_t(Shows::Lit)] > 100.0f);
		REQUIRE(count[size_t(Shows::Shaded)] > 100.0f);
		return light[size_t(Shows::Shaded)] / count[size_t(Shows::Shaded)] /
			   (light[size_t(Shows::Lit)] / count[size_t(Shows::Lit)]);
	};

	const float begins = -1.4f, ends = 0.6f;
	const auto shows = shownFrom(ends);
	const auto within = [&](uint32_t x, uint32_t y) { return shows[y * WIDTH + x] != Shows::Other; };
	stage.View.CameraFrame.Position.X = ends;
	const HdrImage truth = Settled(stage);
	truth.Save("ball-reference");
	const float truly = shade(truth, shows);
	REQUIRE(truly < 0.5f);
	for (const char *name : {"Ray Traced Quality", "Path Traced"}) {
		// Without an upscaler, whose own history would hide what this one does.
		stage.Use(FullSize(name, "set \"method\" \"none\" \"upscale\"\n"));
		stage.View.CameraFrame.Position.X = ends;
		// The rays' world is whole before the view whose first frame is looked at begins.
		Arrived(stage);
		++stage.View.Slot;
		const HdrImage first = stage.Capture("image-export");
		for (int frame = 0; frame < 64; ++frame)
			stage.Draw();
		const HdrImage still = stage.Capture("image-export");
		++stage.View.Slot;
		stage.View.CameraFrame.Position.X = begins;
		for (int frame = 0; frame < 24; ++frame)
			stage.Draw();
		const int steps = 20;
		for (int step = 1; step < steps; ++step) {
			stage.View.CameraFrame.Position.X = begins + (ends - begins) * float(step) / float(steps);
			stage.Draw();
		}
		stage.View.CameraFrame.Position.X = ends;
		const HdrImage moving = stage.Capture("image-export");
		first.Save(std::string("ball-first-") + name);
		still.Save(std::string("ball-still-") + name);
		moving.Save(std::string("ball-moving-") + name);
		const float trail = DisplayError(moving, still, within);
		INFO(
			name << ": shade truly " << truly << ", in the first frame " << shade(first, shows)
				 << ", at rest " << shade(still, shows) << ", moving " << shade(moving, shows)
				 << ", which is " << trail << " from the picture at rest"
		);
		CHECK(std::abs(shade(first, shows) - truly) < 0.1f);
		CHECK(std::abs(shade(still, shows) - truly) < 0.1f);
		CHECK(std::abs(shade(moving, shows) - truly) < 0.1f);
		CHECK(trail < 0.06f);
	}
}

TEST_CASE("each traced effect can be switched off by itself", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	Furnish(stage);
	const auto settled = [&](const std::string &document) {
		stage.Use(document);
		++stage.View.Slot;
		for (int frame = 0; frame < 48; ++frame)
			stage.Draw();
		return stage.Capture("image-export");
	};
	const HdrImage raster = settled(FullSize(
		"Ray Traced Quality",
		"set \"shadows\" \"off\" \"ray-trace\"\nset \"indirect\" \"off\" \"ray-trace\"\n"
		"set \"reflections\" \"off\" \"ray-trace\"\n"
	));
	// The mirror's middle shows the blue sign only once reflections are traced.
	const uint32_t x = uint32_t((0.5f - 1.6f / 8.95f / (2 * 1.5f)) * WIDTH), y = HEIGHT / 2;
	CHECK(raster.At(x, y).b < 0.3f);
	const HdrImage reflected = settled(FullSize(
		"Ray Traced Quality",
		"set \"shadows\" \"off\" \"ray-trace\"\nset \"indirect\" \"off\" \"ray-trace\"\n"
	));
	reflected.Save("reflections-only");
	CHECK(reflected.At(x, y).b > 0.7f);
	CHECK(reflected.At(x, y).b > 2.0f * reflected.At(x, y).r);

	// The ceiling panel lights the room only through a bounce.
	const HdrImage bounced = settled(FullSize(
		"Ray Traced Quality",
		"set \"shadows\" \"off\" \"ray-trace\"\nset \"reflections\" \"off\" \"ray-trace\"\n"
	));
	bounced.Save("bounce-only");
	const HdrImage shut = settled(FullSize(
		"Ray Traced Quality",
		"set \"shadows\" \"off\" \"ray-trace\"\nset \"reflections\" \"off\" \"ray-trace\"\n"
		"set \"indirect-kind\" \"occlusion\" \"ray-trace\"\n"
	));
	const glm::vec3 wall = bounced.At(WIDTH / 8, HEIGHT / 3);
	CHECK(wall.r > raster.At(WIDTH / 8, HEIGHT / 3).r + 0.05f);
	CHECK(wall.r > shut.At(WIDTH / 8, HEIGHT / 3).r + 0.05f);
}

// No frame was drawn, so nobody has worked out the colour the part's shader gives it.
TEST_CASE("rays that ask for the whole world do not wait for a frame", "[render][gpu][raytrace][.]") {
	Stage stage(32, 32);
	scene::DrawInstance &wall = stage.Add({0, 0, -4}, AHEAD, {4, 4}, {1, 1, 1});
	wall.Shader = AddLevelShader(stage);
	wall.MaterialParameters[0] = 0.5f;
	wall.MaterialParameterMask = 1;
	stage.View.Instances = stage.Rows;
	const EndsWithin limit(std::chrono::seconds(10), "a whole query beside a surface shader");
	const Ray ray{.Direction = {0, 0, -1}, .Maximum = 100.0f};
	const GeometryRayBatch met =
		TraceGeometryRays(stage.Fixture.Render, stage.View, {&ray, 1}, {.Whole = true});
	REQUIRE(met.Results.size() == 1);
	CHECK(met.Complete);
	CHECK(std::abs(met.Results[0].Distance - 4.0f) < 1e-3f);
	std::vector<float> pixels;
	CHECK(TraceReference(stage.Fixture.Render, stage.View, 1, pixels));
}

// Each new value makes the part another surface, whose colour a ray has to be told.
TEST_CASE("a shader value that never rests is not averaged for every frame", "[render][gpu][raytrace][.]") {
	Stage stage(64, 48);
	stage.View.Lighting.Direct = {2.4f, 2.2f, 2.0f};
	stage.Add({0, -2, -5}, UPWARDS, {8, 10}, {0.8f, 0.8f, 0.8f});
	stage.Add({0, 0, -8}, AHEAD, {4, 4}, {1, 1, 1});
	const size_t wall = stage.Rows.size() - 1;
	stage.Rows[wall].Shader = AddLevelShader(stage);
	stage.Rows[wall].MaterialParameters[0] = 0.1f;
	stage.Rows[wall].MaterialParameterMask = 1;
	stage.Use(FullSize("Ray Traced Performance"));
	const RayScene &scene = Arrived(stage);
	REQUIRE(scene.Complete());
	CHECK(scene.Done.Asked >= 1);
	const auto asks = [&](int frames, float step) {
		const uint64_t before = scene.Done.Asked;
		for (int frame = 0; frame < frames; ++frame) {
			stage.Rows[wall].MaterialParameters[0] += step;
			stage.Draw();
		}
		return scene.Done.Asked - before;
	};

	// One new value is asked for at once.
	stage.Rows[wall].MaterialParameters[0] = 0.2f;
	CHECK(asks(8, 0.0f) == 1);
	CHECK(scene.Complete());

	// A value of every frame is asked for when it begins, and then twice a second.
	const uint64_t moving = asks(90, 0.005f);
	INFO(moving << " averages in 90 frames of a moving value");
	CHECK(moving >= 3);
	CHECK(moving <= 6);

	// Where it stops is what rays see in the end.
	CHECK(asks(45, 0.0f) >= 1);
	CHECK(scene.Complete());
}

TEST_CASE("a world's own effect draws over traced light", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	Furnish(stage);
	ShaderCompiler compiler;
	compiler.SetOptimise(true);
	const auto assembled = AssembleShader(
		"traced.stripe", "vec4 Pass(PassInput i) { return vec4(0, 0, 3, step(i.UV.x, .25)); }", {}
	);
	REQUIRE(assembled.Error.empty());
	const auto compiled = compiler.Compile(assembled.Forward, ShaderStage::Fragment, "traced.stripe");
	INFO(compiled.Error);
	REQUIRE_FALSE(compiled.Failed);
	REQUIRE(stage.Fixture.Render.AddPassShader(core::Name("traced.stripe"), compiled.SpirV, {}, {}));
	for (const char *name : {"Ray Traced Quality", "Path Traced"}) {
		INFO(name);
		stage.Use(FullSize(name));
		++stage.View.Slot;
		const auto settled = [&](size_t passes) {
			stage.View.Lighting.Passes[0] = {.Shader = core::Name("traced.stripe")};
			stage.View.Lighting.PassCount = passes;
			for (int frame = 0; frame < 48; ++frame)
				stage.Draw();
			return stage.Capture("image-export");
		};
		const HdrImage plain = settled(0);
		const HdrImage striped = settled(1);
		striped.Save(std::string("effect-over-") + name);
		// The middle of the stripe, and of the rest of the picture.
		const auto mean = [](const HdrImage &image, uint32_t from) {
			glm::vec3 sum(0.0f);
			for (uint32_t y = 40; y < 120; ++y)
				for (uint32_t x = from; x < from + 40; ++x)
					sum += glm::vec3(image.At(x, y));
			return sum / 3200.0f;
		};
		const uint32_t left = 8, right = 140;
		CHECK(mean(striped, left).b > 0.7f);
		CHECK(mean(striped, left).b > 5.0f * mean(striped, left).r);
		// The rest of the picture keeps its light, and the stripe is not averaged in.
		CHECK(glm::distance(mean(striped, right), mean(plain, right)) < 0.01f);
		const HdrImage after = settled(0);
		CHECK(std::abs(mean(after, left).b - mean(plain, left).b) < 0.003f);
	}
}

TEST_CASE("traced histories belong to one view each and do not outlive a cut", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	Furnish(stage);
	stage.Use(Preset("Path Traced"));
	const auto look = [&](size_t slot, float x) {
		stage.View.Slot = slot;
		stage.View.CameraFrame.Position.X = x;
		stage.Draw();
	};
	for (int frame = 0; frame < 48; ++frame) {
		look(3, -0.5f);
		look(4, 0.5f);
	}
	look(3, -0.5f);
	const HdrImage together = stage.Capture("image-export");
	for (int frame = 0; frame < 49; ++frame)
		look(5, -0.5f);
	const HdrImage alone = stage.Capture("image-export");
	CHECK(DisplayError(together, alone) < 0.03f);

	// Far off and back: the first frame back knows no more than a new view's.
	look(3, 80.0f);
	stage.View.CameraFrame.Position.X = -0.5f;
	const HdrImage back = stage.Capture("image-export");
	stage.View.Slot = 6;
	const HdrImage fresh = stage.Capture("image-export");
	const float kept = DisplayError(back, alone), started = DisplayError(fresh, alone);
	INFO("after a cut " << kept << ", from nothing " << started);
	CHECK(kept > 0.6f * started);
	CHECK(kept < 1.5f * started);
}

// Plants are boxes of haze to a ray, so what they do to the light around them is
// checked against the same plants traced leaf by leaf. This finds shade that is missing.
// Shade that is half as deep as it should be still passes.
TEST_CASE("a grove shades the ground as its plants do", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	stage.View.Lighting.OutdoorAmbient = {0.35f, 0.45f, 0.6f};
	stage.View.Lighting.Direct = {1.6f, 1.5f, 1.3f};
	stage.View.Lighting.Direction = {0.25f, -0.55f, 0.8f};
	// The grove from close by, where the sun's maps show the plants, and through a long
	// lens from past where they do.
	const bool far = GENERATE(false, true);
	const float away = far ? 900.0f : 47.0f;
	stage.View.CameraFrame = core::CFrame::Angles(-0.5f, 0.0f, 0.0f);
	stage.View.CameraFrame.Position = {0.0f, away * std::sin(0.5f), -30.0f + away * std::cos(0.5f)};
	stage.View.Camera.FieldOfViewRadians = far ? 0.082f : 1.4f;
	stage.View.Camera.FarPlane = 2000.0f;
	const std::string shot = far ? "grove-far-" : "grove-near-";
	stage.Add({0, 0, -20}, UPWARDS, {300, 300}, {0.6f, 0.6f, 0.6f});

	scene::RegisterSceneClasses();
	ecs::Store store("ray-grove");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(field, scene::Transform{});
	const ecs::Entity species = store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
	store.SetParent(species, field);
	const core::Name mesh("ray-grove.tree");
	auto &look = *store.GetMutable<scene::FoliageSpecies>(species);
	look.Meshes[0] = mesh;
	look.AlphaCutoff = 0.0f;
	const FoliageShape tree = FoliageTreeShape(60);
	REQUIRE(stage.Fixture.Render.AddMesh(mesh, tree.Mesh));

	const size_t bare = stage.Rows.size();
	FoliageChance chance{11};
	std::vector<scene::FoliageInstance> plants;
	const core::Vector3 centre = (tree.Mesh.Minimum + tree.Mesh.Maximum) * 0.5f;
	const core::Vector3 half = (tree.Mesh.Maximum - tree.Mesh.Minimum) * 0.5f;
	for (int plant = 0; plant < 60; ++plant) {
		core::CFrame frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
		frame.Position = {chance(-24.0f, 24.0f), 0.0f, chance(-46.0f, -18.0f)};
		const float size = chance(0.9f, 1.3f);
		plants.push_back(scene::MakeFoliageInstance(frame, size));
		scene::DrawInstance row;
		row.Source = 100 + uint64_t(plant);
		row.Mesh = mesh;
		row.Texture = core::Name("stage.white");
		row.Tint = {0.2f, 0.35f, 0.1f};
		row.Frame = frame;
		row.Frame.Position = row.Frame.Position + centre * size;
		row.HalfExtent = half * size;
		row.SpecularFactor = 0.0f;
		stage.Rows.push_back(row);
	}
	// Only the mean over some thousand pixels is asked for.
	const HdrImage truth = TracedTruth(stage, 16, 6);
	truth.Save(shot + "reference");
	stage.Rows.resize(bare);
	const HdrImage empty = TracedTruth(stage, 16, 6);
	empty.Save(shot + "empty");

	REQUIRE(scene::AddFoliage(store, field, core::Name("Tree"), plants));
	std::vector<FoliageFieldView> fields;
	CollectFoliage(store, fields);
	stage.View.Foliage = fields;
	stage.View.Slot = 3;
	stage.Use(FullSize("Path Traced"));
	for (int frame = 0; frame < 60; ++frame)
		stage.Draw();
	const HdrImage image = stage.Capture("image-export");
	image.Save(shot + "haze");

	// The open ground this side of the grove, where its shadows fall.
	const auto brightness = [&](const HdrImage &of) {
		double sum = 0.0;
		for (uint32_t y = HEIGHT * 6 / 10; y < HEIGHT * 8 / 10; ++y)
			for (uint32_t x = WIDTH / 4; x < WIDTH * 3 / 4; ++x)
				sum += glm::dot(of.At(x, y), glm::vec3(1.0f / 3.0f));
		return float(sum / (HEIGHT / 5 * (WIDTH / 2)));
	};
	const float real = brightness(truth), hazed = brightness(image), open = brightness(empty);
	INFO("traced leaf by leaf " << real << ", as haze " << hazed << ", without " << open);
	CHECK(real < 0.95f * open);
	CHECK(std::abs(hazed - real) < (far ? 0.75f : 0.25f) * (open - real));

	// A felled grove takes its shade with it.
	stage.View.Foliage = {};
	for (int frame = 0; frame < 60; ++frame)
		stage.Draw();
	const HdrImage felled = stage.Capture("image-export");
	felled.Save(shot + "felled");
	CHECK(std::abs(brightness(felled) - open) < 0.04f * open);
}

// The sun's maps hold the plants of a ball around the eye, and rays meet their haze past it.
// A grove just out of the ball shades the ground as much at the side of a wide picture,
// where its depth is far less than its distance, as in the middle of one.
TEST_CASE(
	"a grove past the sun's maps keeps its shade at the side of a wide picture", "[render][gpu][raytrace][.]"
) {
	const std::string preset = GENERATE(std::string("Ray Traced Quality"), std::string("Path Traced"));
	// A strip, as wide as a real picture and only as high as the grove.
	constexpr uint32_t WIDE = 960, LOW = 72;
	constexpr float AWAY = FOLIAGE_SHADOW_REACH + 40.0f, HEIGHT_OF_EYE = 200.0f;
	Stage stage(WIDE, LOW);
	stage.View.Lighting.OutdoorAmbient = {0.35f, 0.45f, 0.6f};
	stage.View.Lighting.Direct = {1.6f, 1.5f, 1.3f};
	stage.View.Lighting.Direction = {0.25f, -0.55f, 0.8f};
	stage.View.Camera.FarPlane = 8000.0f;
	const float across = 1.3f, up = across * float(LOW) / float(WIDE);
	stage.View.Camera.FieldOfViewRadians = 2.0f * std::atan(up);
	// Wide enough for the sun to have its wide maps.
	stage.Add({0, 0, 0}, UPWARDS, {6000, 6000}, {0.6f, 0.6f, 0.6f});

	scene::RegisterSceneClasses();
	ecs::Store store("ray-grove-aside");
	const ecs::Entity field = store.CreateInstance(scene::FoliageFieldClass(), "Field");
	store.Set(field, scene::Transform{});
	const ecs::Entity species = store.CreateInstance(scene::FoliageSpeciesClass(), "Tree");
	store.SetParent(species, field);
	const core::Name mesh("ray-grove-aside.tree");
	auto &look = *store.GetMutable<scene::FoliageSpecies>(species);
	look.Meshes[0] = mesh;
	look.AlphaCutoff = 0.0f;
	REQUIRE(stage.Fixture.Render.AddMesh(mesh, FoliageTreeShape(60).Mesh));
	FoliageChance chance{11};
	std::vector<scene::FoliageInstance> plants;
	for (int plant = 0; plant < 90; ++plant) {
		core::CFrame frame = core::CFrame::Angles(0.0f, chance(0.0f, 6.28f), 0.0f);
		frame.Position = {chance(-30.0f, 30.0f), 0.0f, chance(-30.0f, 0.0f)};
		plants.push_back(scene::MakeFoliageInstance(frame, chance(0.9f, 1.3f)));
	}
	// Where the camera stands to see the grove `side` off the middle of the picture, as a
	// share of the way to its edge.
	const auto stand = [&](float side) {
		// The way to the grove in the camera's own axes, and the tilt that has it come
		// down `HEIGHT_OF_EYE` over `AWAY`.
		const glm::vec3 way = glm::normalize(glm::vec3(side * across, 0.0f, -1.0f));
		core::CFrame frame = core::CFrame::Angles(-std::asin(HEIGHT_OF_EYE / AWAY / -way.z), 0.0f, 0.0f);
		frame.Position = frame.VectorToWorldSpace({way.x, way.y, way.z}) * -AWAY;
		return frame;
	};
	// A tree below each camera, out of its sight, has the maps hold plants at all.
	const float MIDDLE = 0.0f, SIDE = 0.88f;
	for (const float side : {MIDDLE, SIDE}) {
		const core::Vector3 eye = stand(side).Position;
		core::CFrame below;
		below.Position = {eye.X, 0.0f, eye.Z};
		plants.push_back(scene::MakeFoliageInstance(below, 1.0f));
	}
	REQUIRE(scene::AddFoliage(store, field, core::Name("Tree"), plants));
	std::vector<FoliageFieldView> fields;
	CollectFoliage(store, fields);

	// How much light the grove takes from the open ground on this side of it.
	const auto taken = [&](float side) {
		stage.View.CameraFrame = stand(side);
		stage.View.Slot += 1;
		stage.Use(FullSize(preset.c_str()));
		const auto light = [&](bool grown, const char *name) {
			stage.View.Foliage =
				grown ? std::span<const FoliageFieldView>(fields) : std::span<const FoliageFieldView>();
			for (int frame = 0; frame < 40; ++frame)
				stage.Draw();
			const HdrImage image = stage.Capture("image-export");
			image.Save("grove-aside-" + preset + (side > 0.0f ? "-side-" : "-middle-") + name);
			double sum = 0.0;
			int count = 0;
			for (float z = 3.0f; z <= 9.0f; z += 1.0f)
				for (float x = -20.0f; x <= 24.0f; x += 1.0f) {
					const core::Vector3 at = stage.View.CameraFrame.PointToObjectSpace({x, 0.0f, z});
					const float right = at.X / -at.Z / across, above = at.Y / -at.Z / up;
					const glm::vec2 pixel((right * 0.5f + 0.5f) * WIDE, (0.5f - above * 0.5f) * LOW);
					REQUIRE(pixel.x >= 0.0f);
					REQUIRE(pixel.x < WIDE);
					REQUIRE(pixel.y >= 0.0f);
					REQUIRE(pixel.y < LOW);
					sum += glm::dot(image.At(uint32_t(pixel.x), uint32_t(pixel.y)), glm::vec3(1.0f / 3.0f));
					++count;
				}
			return float(sum / count);
		};
		const float open = light(false, "bare"), shaded = light(true, "grown");
		return 1.0f - shaded / open;
	};
	const float middle = taken(MIDDLE), side = taken(SIDE);
	INFO(
		preset << ": the grove takes " << middle << " of the light in the middle, " << side << " at the side"
	);
	CHECK(middle > 0.1f);
	CHECK(side > 0.6f * middle);
	CHECK(side < 2.0f * middle);
}

// Sixteen kilometres with thousands of things on them, which hold over ten million
// triangles: far more than a tree of boxes can. Then half the triangles it takes,
// which coarser meshes bring about, not holes, a step every thirty frames.
TEST_CASE(
	"rays light a view over kilometres from a small part of its triangles and keep to a budget",
	"[render][gpu][raytrace][.]"
) {
	Stage stage(240, 136);
	const WideLand land(stage.Fixture.Render, 3'000, WideLand::ACROSS, 8);
	OverLand(stage, land);
	const HdrImage truth = TracedTruth(stage, 16, 3);
	truth.Save("wide-reference");

	stage.View.Slot = 3;
	stage.Use(FullSize("Ray Traced Quality"));
	const RayScene &scene = Arrived(stage);
	const size_t whole = scene.Geometry.TriangleCount();
	{
		INFO("arrived with " << whole << " triangles, " << scene.LeftOut << " things left out");
		CHECK(scene.Complete());
		CHECK(whole > 100'000);
		CHECK(whole <= RayThinning{}.MostTriangles);
		CHECK(scene.LeftOut > land.Rows.size() / 5);
	}
	// On the way, and at rest where the reference stands.
	for (int frame = 16; frame > 0; --frame) {
		stage.View.CameraFrame.Position.Z = 0.8f * float(frame);
		stage.Draw();
	}
	stage.View.CameraFrame.Position.Z = 0.0f;
	const HdrImage moving = stage.Capture("image-export");
	moving.Save("wide-moving");
	const auto settled = [&stage] {
		for (int frame = 0; frame < 24; ++frame)
			stage.Draw();
		return stage.Capture("image-export");
	};
	const HdrImage still = settled();
	still.Save("wide-still");
	const float passing = LandError(moving, truth), resting = LandError(still, truth);
	{
		INFO("error on the move " << passing << ", at rest " << resting);
		CHECK(passing < 0.1f);
		CHECK(resting < 0.09f);
	}

	const size_t most = whole / 2;
	stage.Use(FullSize(
		"Ray Traced Quality", "set \"most-triangles\" \"" + std::to_string(most) + "\" \"ray-trace\"\n"
	));
	for (int frame = 0; frame < 400 && scene.Geometry.TriangleCount() > most; ++frame)
		stage.Draw();
	{
		INFO(whole << " triangles, " << scene.Geometry.TriangleCount() << " in a budget of " << most);
		CHECK(scene.Geometry.TriangleCount() <= most);
	}
	const HdrImage tight = settled();
	tight.Save("wide-budget");
	{
		const float after = LandError(tight, truth);
		INFO("error " << resting << ", in the budget " << after);
		CHECK(after < 1.2f * resting);
	}
	// And stays as it is, rather than trying the finer meshes over and over, which would
	// change it with every step.
	uint32_t changes = 0;
	float last = scene.Coarseness;
	for (int frame = 0; frame < 60; ++frame) {
		stage.Draw();
		changes += scene.Coarseness != last ? 1 : 0;
		last = scene.Coarseness;
	}
	INFO(changes << " changes of coarseness in 60 frames");
	CHECK(changes <= 2);
}

// What a change has nothing to do with is not worked out again for it.
TEST_CASE("a change to a traced scene costs what it touched", "[render][gpu][raytrace][.]") {
	// Large enough that the lamp has its own maps before it grows, and not an average.
	Stage stage(192, 128);
	Furnish(stage);
	// Boxes so far off that they wear their texture's average, a named one.
	assets::TextureData paint;
	paint.Width = paint.Height = 8;
	paint.Format = assets::TextureFormat::RGBA8;
	paint.Pixels.assign(8 * 8 * 4, std::byte{200});
	const core::Name coat("stage.coat");
	REQUIRE(stage.Fixture.Render.AddTexture(coat, paint));
	for (int far = 0; far < 8; ++far)
		stage.Add({float(far) * 50.0f - 175.0f, 0, -400}, AHEAD, {40, 40}, {1, 1, 1}).Texture = coat;
	const size_t panel = 5, block = 6;
	REQUIRE(stage.Rows[panel].EmissiveStrength > 0.0f);
	stage.Use(FullSize("Ray Traced Performance"));
	const RayScene &scene = Arrived(stage);
	REQUIRE(scene.Complete());
	for (int frame = 0; frame < 8; ++frame)
		stage.Draw();
	const auto done = [&](auto &&change, int frames = 6) {
		const RayScene::Tally before = scene.Done;
		for (int frame = 0; frame < frames; ++frame) {
			change();
			stage.Draw();
		}
		return RayScene::Tally{
			.Rows = scene.Done.Rows - before.Rows,
			.Means = scene.Done.Means - before.Means,
			.Plants = scene.Done.Plants - before.Plants,
			.Emitters = scene.Done.Emitters - before.Emitters,
			.Materials = scene.Done.Materials - before.Materials,
			.Bytes = scene.Done.Bytes - before.Bytes,
		};
	};
	const float power = scene.EmitterPower;
	REQUIRE(power > 0.0f);
	REQUIRE(scene.EmitterCount > 0);

	// While nothing changes nothing is sent.
	CHECK(done([] {}).Bytes == 0);

	// Things move while something glows, and so does what glows.
	const RayScene::Tally moved = done([&] {
		stage.Rows[block].Frame.Position.X += 0.01f;
		stage.Rows[panel].Frame.Position.X -= 0.02f;
	});
	CHECK(moved.Rows == 6);
	CHECK(moved.Emitters == 0);
	CHECK(moved.Materials == 0);

	// A lamp put out takes its light with it, and one twice as long gives off twice as much.
	const float strength = stage.Rows[panel].EmissiveStrength;
	done([&] { stage.Rows[panel].EmissiveStrength = 0.0f; });
	const float without = scene.EmitterPower;
	CHECK(without < power);
	done([&] { stage.Rows[panel].EmissiveStrength = strength; });
	CHECK(std::abs(scene.EmitterPower / power - 1.0f) < 1e-3f);
	const RayScene::Tally grown = done([&] { stage.Rows[panel].HalfExtent.X = 2.0f; });
	CHECK(grown.Emitters == 1);
	CHECK(grown.Materials == 0);
	CHECK(std::abs((scene.EmitterPower - without) / (power - without) - 2.0f) < 1e-3f);

	// Content that is on nothing here, as a world streaming in brings every frame.
	int arrived = 0;
	const RayScene::Tally unrelated = done([&] {
		REQUIRE(
			stage.Fixture.Render.AddTexture(core::Name("stage.other" + std::to_string(arrived++)), paint)
		);
	});
	CHECK(unrelated.Means == 0);
	CHECK(unrelated.Emitters == 0);
	CHECK(unrelated.Materials == 0);
	// And the coat of the far boxes, whose averages are then taken again.
	paint.Pixels.assign(paint.Pixels.size(), std::byte{90});
	const RayScene::Tally repainted = done([&, first = true]() mutable {
		if (std::exchange(first, false)) REQUIRE(stage.Fixture.Render.AddTexture(coat, paint));
	});
	CHECK(repainted.Means > 0);
	CHECK(repainted.Means <= 2);
	CHECK(repainted.Materials > 0);

	// A row that can never be placed holds nothing else up: rows that say they are as
	// they were are not looked at again. Its mesh puts it right when it comes.
	stage.Add({0, 0, -7}, AHEAD, {1, 1}, {1, 1, 1}).Mesh = core::Name("stage.late");
	stage.View.InstanceRevision = 9;
	done([] {});
	CHECK(scene.MissingRows == 1);
	CHECK_FALSE(scene.Working());
	CHECK(done([] {}).Rows == 0);
	assets::MeshData late;
	late.Vertices = {
		{{-0.5f, -0.5f, 0}, {0, 0, 1}, {0, 1}},
		{{0.5f, -0.5f, 0}, {0, 0, 1}, {1, 1}},
		{{0.5f, 0.5f, 0}, {0, 0, 1}, {1, 0}}
	};
	late.Indices = {0, 1, 2};
	late.ComputeBounds();
	done([&, first = true]() mutable {
		if (std::exchange(first, false))
			REQUIRE(stage.Fixture.Render.AddMesh(core::Name("stage.late"), late));
	});
	CHECK(scene.MissingRows == 0);
	CHECK(scene.Complete());
}

// Skinned things have a mesh of their own each and are never made coarser, so many
// of them must not cost the rest of the world its shape.
TEST_CASE("a crowd leaves the still part of a traced world its triangles", "[render][gpu][raytrace][.]") {
	Stage stage(96, 64);
	stage.View.Lighting.Direct = {2.4f, 2.2f, 2.0f};
	stage.View.Lighting.Direction = {0.35f, -0.62f, -0.7f};
	stage.Add({0, -2, -20}, UPWARDS, {80, 80}, {0.8f, 0.8f, 0.8f});
	const auto ball = [&](const char *name, uint32_t side, bool skinned) {
		assets::MeshData mesh;
		mesh.JointCount = skinned ? 1 : 0;
		for (uint32_t y = 0; y <= side; ++y)
			for (uint32_t x = 0; x <= side; ++x) {
				const float turn = float(x) / float(side) * 2.0f * std::numbers::pi_v<float>;
				const float fall = float(y) / float(side) * std::numbers::pi_v<float>;
				const glm::vec3 way(
					std::sin(fall) * std::cos(turn), std::cos(fall), std::sin(fall) * std::sin(turn)
				);
				assets::MeshVertex vertex{
					{way.x * 0.5f, way.y * 0.5f, way.z * 0.5f}, {way.x, way.y, way.z}, {0, 0}
				};
				if (skinned) vertex.Weights[0] = 65535;
				mesh.Vertices.push_back(vertex);
			}
		for (uint32_t y = 0; y < side; ++y)
			for (uint32_t x = 0; x < side; ++x) {
				const uint32_t at = y * (side + 1) + x;
				for (const uint32_t index : {at, at + 1, at + side + 2, at, at + side + 2, at + side + 1})
					mesh.Indices.push_back(index);
			}
		mesh.ComputeBounds();
		REQUIRE(stage.Fixture.Render.AddMesh(core::Name(name), mesh));
	};
	// 7,200 triangles a body, and a statue of 20,000.
	ball("crowd.body", 60, true);
	ball("crowd.statue", 100, false);
	const auto place = [&](const char *mesh, glm::vec3 at, float size) -> scene::DrawInstance & {
		scene::DrawInstance &row = stage.Add(at, AHEAD, {size, size}, {0.7f, 0.6f, 0.5f});
		row.Mesh = core::Name(mesh);
		row.HalfExtent = {size * 0.5f, size * 0.5f, size * 0.5f};
		return row;
	};
	place("crowd.statue", {0, 0, -6}, 3.0f);
	const std::vector<core::CFrame> joints(1);
	stage.View.JointFrames = joints;
	const size_t budget = 60'000;
	stage.Use(FullSize(
		"Ray Traced Performance", "set \"most-triangles\" \"" + std::to_string(budget) + "\" \"ray-trace\"\n"
	));
	const RayScene &scene = Arrived(stage);
	const size_t still = scene.Geometry.TriangleCount();
	CHECK(still > 20'000);
	CHECK(scene.Coarseness == 1.0f);

	// Sixteen close by, and sixty so far off that they are left out.
	for (int body = 0; body < 16; ++body)
		place("crowd.body", {float(body % 8) * 1.2f - 4.2f, -1.4f, -9.0f - float(body / 8)}, 1.0f).SkinCount =
			1;
	for (int body = 0; body < 60; ++body)
		place("crowd.body", {float(body) * 2.0f - 60.0f, -1.4f, -900.0f}, 0.2f).SkinCount = 1;
	for (int frame = 0; frame < 400; ++frame)
		stage.Draw();
	INFO(scene.Geometry.TriangleCount() << " triangles, coarseness " << scene.Coarseness);
	CHECK(scene.LeftOut == 60);
	CHECK(scene.Coarseness == 1.0f);
	// The bodies' own mesh, one copy each near by, and none far off.
	CHECK(scene.Geometry.TriangleCount() == still + 17 * 7200);
	stage.Rows.resize(2);
	for (int frame = 0; frame < 60; ++frame)
		stage.Draw();
	CHECK(scene.Geometry.TriangleCount() <= still + 7200);
}

// The images behind each profile, and that a change of profile gives them back.
TEST_CASE("a traced view keeps no more images than its frame needs", "[render][gpu][raytrace][.]") {
	Stage stage(256, 256);
	Furnish(stage);
	const auto kept = [&](const char *name) {
		stage.Use(name[0] == 'D' ? Raster() : FullSize(name));
		for (int frame = 0; frame < 3; ++frame)
			stage.Draw();
		uint64_t bytes = 0;
		const auto &temporal = RendererAccess::State(stage.Fixture.Render)->Temporal;
		if (temporal == nullptr || !temporal->Holds(stage.View.Slot)) return bytes;
		CHECK(temporal->At(stage.View.Slot).Rays.size() <= 1);
		for (const auto &[node, images] : temporal->At(stage.View.Slot).Rays)
			bytes += RayLightingBytes(*images);
		return bytes;
	};
	// Bytes a pixel of the scene, as RENDERING_PRESETS.md has them.
	const auto each = [&](const char *name) { return double(kept(name)) / (256.0 * 256.0); };
	const double quality = each("Ray Traced Quality"), performance = each("Ray Traced Performance"),
				 paths = each("Path Traced");
	INFO("bytes a pixel: quality " << quality << ", performance " << performance << ", paths " << paths);
	CHECK(std::abs(quality - 118.0) < 0.5);
	CHECK(std::abs(performance - 66.5) < 0.5);
	CHECK(std::abs(paths - 148.0) < 0.5);
	CHECK(kept("Raster Upscaled") == 0);
	CHECK(kept("Default PBR") == 0);
	// A sun that gives no light sends no rays, and nothing is kept of its shadow.
	const core::Color3 sun = stage.View.Lighting.Direct;
	stage.View.Lighting.Direct = {0, 0, 0};
	const double night = each("Ray Traced Quality");
	stage.View.Lighting.Direct = sun;
	INFO("at night " << night);
	CHECK(std::abs(quality - night - 28.0) < 0.5);
	AddGlass(stage, {0, 0, -3}, AHEAD, {1, 1, 1}, {1, 1, 1}, 1);
	const double glass = each("Ray Traced Quality") - quality;
	INFO("glass adds " << glass);
	CHECK(std::abs(glass - 64.0) < 0.5);
}

// Light that fades by less than its own noise a frame, so that no one pixel can tell,
// and a history of four times as many frames to fade out of.
TEST_CASE("a still view follows light that changes", "[render][gpu][raytrace][.]") {
	Stage stage(WIDTH, HEIGHT);
	Furnish(stage);
	// The panel is the sixth thing in the room.
	scene::DrawInstance &panel = stage.Rows[5];
	REQUIRE(panel.EmissiveStrength > 0.0f);
	const float lit = panel.EmissiveStrength;
	const core::Color3 sun = stage.View.Lighting.Direct;
	for (const bool lamp : {true, false}) {
		const auto change = [&](bool made) {
			const float left = made ? 0.5f : 1.0f;
			if (lamp)
				panel.EmissiveStrength = made ? 0.0f : lit;
			else
				stage.View.Lighting.Direct = {sun.R * left, sun.G * left, sun.B * left};
		};
		change(true);
		const HdrImage truth = Settled(stage);
		// Path Traced has the longest history, so it alone follows both.
		const std::vector<const char *> presets =
			lamp ? std::vector{"Ray Traced Performance", "Ray Traced Quality", "Path Traced"}
				 : std::vector{"Path Traced"};
		for (const char *name : presets) {
			stage.Use(Preset(name));
			change(false);
			for (int frame = 0; frame < 96; ++frame)
				stage.Draw();
			change(true);
			for (int frame = 0; frame < 32; ++frame)
				stage.Draw();
			const HdrImage soon = stage.Capture("image-export");
			soon.Save(std::string(lamp ? "lamp-off-" : "sun-half-") + name);
			for (int frame = 0; frame < 128; ++frame)
				stage.Draw();
			const float early = DisplayError(soon, truth),
						late = DisplayError(stage.Capture("image-export"), truth);
			UNSCOPED_INFO(
				(lamp ? "lamp off, " : "sun half, ")
				<< name << ": after 32 frames " << early << ", after 160 " << late
			);
			CHECK(early < late + 0.008f);
		}
		change(false);
	}
}
