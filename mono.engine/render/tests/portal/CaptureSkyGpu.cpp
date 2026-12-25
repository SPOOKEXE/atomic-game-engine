// Real-device proof that the sky in a mirror's picture is the sky the view draws.

#include "../RenderFixture.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <span>

TEST_SUITE_ID("engine.render.captureskygpu")
TEST_DEPENDS("engine.render.surfacecaptureplan")

namespace {
	using namespace engine;
	using namespace engine::render::test;
	using core::Name;

	// One upright mirror ahead of the eye with nothing behind either of them. A mirror
	// facing the eye keeps how high a ray points, and this sky depends on nothing else, so
	// every pixel of the pane shows what the view would draw there without it.
	struct SkyMirror {
		std::array<scene::DrawInstance, 1> Rows;
		std::array<render::SurfaceView, 1> Surfaces;
		render::SceneTarget Target{192, 108};
		render::View View;

		SkyMirror() {
			View.CameraFrame = core::CFrame::LookAt({0.5f, 1.0f, 3.0f}, {0.2f, 1.6f, -4.0f});
			scene::SurfacePane pane;
			pane.Centre = {0, 1.5f, -4};
			pane.Normal = {0, 0, 1};
			pane.First = {3, 0, 0};
			pane.Second = {0, 2, 0};
			const auto eye = scene::ReflectCamera(pane, View.CameraFrame, {});
			render::SurfaceView &surface = Surfaces[0];
			surface.Index = 0;
			surface.Frame = eye.Frame;
			surface.Projection = scene::SurfaceProjection(eye.Lens, eye.Frame);
			surface.PaneCentre = pane.Centre;
			surface.PaneNormal = pane.Normal;
			surface.PaneFirst = pane.First;
			surface.PaneSecond = pane.Second;
			surface.Width = Target.Width;
			surface.Height = Target.Height;
			scene::DrawInstance &row = Rows[0];
			row.Source = 1;
			row.Mesh = Name(assets::BuiltinName(assets::BuiltinMesh::Cube));
			row.Frame.Position = {0, 1.5f, -4.05f};
			row.HalfExtent = {3, 2, 0.04f};
			row.Surface = surface.Index;
			row.CastShadow = false;
			View.World = 9210;
			View.WorldName = Name("sky-mirror");
			View.Target = &Target;
			View.OverrideLighting = true;
			View.Lighting.Ambient = {1, 1, 1};
			View.Lighting.OutdoorAmbient = {1, 1, 1};
			View.Lighting.Direct = {};
			View.Lighting.FogColor = {0, 0, 0};
			scene::Environment &environment = View.Lighting.EnvironmentState;
			environment.Skybox = scene::SkyboxSource::Compute;
			environment.SkyCompute.Zenith = {0.1f, 0.2f, 0.7f};
			environment.SkyCompute.Horizon = {0.6f, 0.7f, 0.5f};
			environment.SkyCompute.Ground = {0.2f, 0.1f, 0.05f};
			environment.SkyCompute.SunSize = 0.0f;
			environment.SkyCompute.Enabled = true;
		}
	};
}

TEST_CASE("a mirror shows the sky the view draws", "[render][gpu][capture-sky][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	render::Renderer &renderer = fixture.Render;
	SkyMirror mirror;
	const auto draw = [&](bool shown) {
		mirror.View.Instances =
			shown ? std::span<scene::DrawInstance>(mirror.Rows) : std::span<scene::DrawInstance>{};
		mirror.View.Surfaces =
			shown ? std::span<render::SurfaceView>(mirror.Surfaces) : std::span<render::SurfaceView>{};
		render::OverlayImage overlay;
		uint32_t captures = 0;
		// The capture settles once its texture is built and the sky it reads was made.
		for (int frame = 0; frame < 8; ++frame)
			captures += renderer.Render(std::span(&mirror.View, 1), overlay, nullptr, false).SurfacePasses;
		CHECK((captures > 0) == shown);
		return CaptureResource(
			renderer,
			Name("scene-image"),
			mirror.View.Slot,
			mirror.Target.Width,
			mirror.Target.Height,
			ImageFormat::Bgra8Unorm
		);
	};
	const auto at = [](const CapturedImage &image, uint32_t x, uint32_t y) {
		const size_t offset = y * image.RowStrideBytes + x * 4;
		return std::array{
			int(image.Bytes[offset + 2]), int(image.Bytes[offset + 1]), int(image.Bytes[offset])
		};
	};

	struct Frame {
		const char *Label;
		graph::PipelineDocument Document;
	};
	// The first draws the world's sky image. The second makes none, and works the sky out
	// in each picture.
	const std::array frames{
		Frame{"environment image", graph::DefaultPbrDocument()},
		Frame{"no environment image", graph::DefaultPbrTierBDocument()},
	};
	for (const Frame &frame : frames) {
		INFO(frame.Label);
		graph::RenderGraph built;
		Name offender;
		REQUIRE(graph::Build(frame.Document, built, offender) == graph::PipelineDocumentStatus::Ok);
		REQUIRE(renderer.SetPipeline(Name("sky-mirror.frame"), built));
		mirror.View.Pipeline = Name("sky-mirror.frame");
		const CapturedImage sky = draw(false);
		const CapturedImage pane = draw(true);

		// A band down the middle of the pane, from well above the horizon to below it.
		int worst = 0, least = 255, most = 0;
		for (uint32_t y = 30; y < 80; ++y)
			for (uint32_t x = 60; x < 130; ++x) {
				const auto expected = at(sky, x, y), found = at(pane, x, y);
				for (size_t channel = 0; channel < 3; ++channel)
					worst = std::max(worst, std::abs(expected[channel] - found[channel]));
				least = std::min(least, expected[2]);
				most = std::max(most, expected[2]);
			}
		INFO("blue of the sky from " << least << " to " << most << ", the pane is off by " << worst);
		CHECK(least > 40);
		CHECK(most - least > 20);
		CHECK(worst <= 6);

		// A sky that changes changes in the mirror too, though nothing else in it moved.
		auto &zenith = mirror.View.Lighting.EnvironmentState.SkyCompute.Zenith;
		const auto before = zenith;
		zenith = {0.8f, 0.1f, 0.1f};
		const CapturedImage red = draw(true);
		zenith = before;
		CHECK(at(red, 96, 32)[0] > at(pane, 96, 32)[0] + 20);
	}
}

// The sky goes into a mirror's picture after what stands in it, and only where nothing does.
TEST_CASE("a mirror's sky stays behind what the mirror shows", "[render][gpu][capture-sky]") {
	FixtureDevice fixture;
	fixture.Initialise();
	graph::RenderGraph built;
	Name offender;
	REQUIRE(graph::Build(graph::DefaultPbrDocument(), built, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(fixture.Render.SetPipeline(Name("sky-mirror.frame"), built));
	SkyMirror mirror;
	mirror.View.Pipeline = Name("sky-mirror.frame");
	// A red board behind the eye, which only the mirror sees.
	std::array<scene::DrawInstance, 2> rows{mirror.Rows[0], mirror.Rows[0]};
	rows[1].Source = 2;
	rows[1].Surface = scene::DrawInstance{}.Surface;
	rows[1].Frame.Position = {0, 1.5f, 8};
	rows[1].HalfExtent = {3, 2, 0.1f};
	rows[1].Tint = {1, 0, 0};
	mirror.View.Surfaces = mirror.Surfaces;
	const auto draw = [&](size_t shown) {
		mirror.View.Instances = std::span<const scene::DrawInstance>(rows).first(shown);
		render::OverlayImage overlay;
		for (int frame = 0; frame < 8; ++frame)
			(void)fixture.Render.Render(std::span(&mirror.View, 1), overlay, nullptr, false);
		return CaptureResource(
			fixture.Render,
			Name("scene-image"),
			mirror.View.Slot,
			mirror.Target.Width,
			mirror.Target.Height,
			ImageFormat::Bgra8Unorm
		);
	};
	const CapturedImage sky = draw(1), board = draw(2);
	size_t red = 0, same = 0;
	for (uint32_t y = 30; y < 80; ++y)
		for (uint32_t x = 60; x < 130; ++x) {
			const size_t at = y * board.RowStrideBytes + x * 4;
			const auto channel = [&](const CapturedImage &image, size_t which) {
				return int(image.Bytes[at + which]);
			};
			red += channel(board, 2) > 100 && channel(board, 1) < 40 && channel(board, 0) < 40;
			same += std::abs(channel(board, 0) - channel(sky, 0)) < 4 &&
					std::abs(channel(board, 2) - channel(sky, 2)) < 4;
		}
	INFO(red << " pixels show the board, " << same << " the sky");
	CHECK(red > 200);
	CHECK(same > 500);
}
