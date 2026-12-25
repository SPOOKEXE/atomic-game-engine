// Real-device proof that a view's highlights tint and outline the rows they
// cover, through what stands in front for AlwaysOnTop and not for Occluded.

#include "RenderFixture.hpp"

#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/gui/Highlights.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <span>
#include <vector>

TEST_SUITE_ID("engine.render.highlightgpu")
TEST_DEPENDS("engine.graph.pipelinedocument")

namespace {
	using namespace engine;
	using namespace engine::render::test;

	// The default PBR graph with a boundary that keeps `tonemapped` live for capture.
	// `tonemapped` is in the presentation format, so it is read back as RGBA.
	void Install(render::Renderer &renderer) {
		auto document = graph::DefaultPbrDocument();
		const core::Name kind("highlight-test-boundary");
		graph::NodeKindSpec boundary;
		boundary.Kind = kind;
		boundary.Scope = graph::NodeScope::Frame;
		boundary.Queue = graph::ExecutionQueue::Cpu;
		boundary.Category = graph::NodeCategory::Output;
		boundary.Inputs.push_back({.Name = core::Name("tonemapped"), .Kind = graph::ResourceKind::Texture});
		if (graph::NodeCatalogue::Find(kind) == nullptr)
			REQUIRE(graph::RegisterNodeKind(std::move(boundary)));
		REQUIRE(renderer.InstallNodeHandler(kind, [](const graph::RunContext &) { return true; }));
		document.Record(
			{.Kind = graph::EditKind::AddNode,
			 .Name = kind,
			 .NodeKind = kind,
			 .Scope = graph::NodeScope::Frame}
		);
		document.Record(
			{.Kind = graph::EditKind::Reads,
			 .Target = core::Name("tonemapped"),
			 .Key = core::Name("tonemapped")}
		);
		graph::RenderGraph pipeline;
		core::Name offender;
		REQUIRE(graph::Build(document, pipeline, offender) == graph::PipelineDocumentStatus::Ok);
		REQUIRE(renderer.SetPipeline(core::Name("highlight-test"), pipeline));
	}

	struct Counts {
		// Pixels the red fill made red.
		size_t Fill = 0;
		// Pixels the white outline made white.
		size_t Outline = 0;
	};

	Counts Count(const CapturedImage &image) {
		Counts counts;
		for (uint32_t y = 0; y < image.Height; ++y) {
			for (uint32_t x = 0; x < image.Width; ++x) {
				const auto *pixel =
					reinterpret_cast<const uint8_t *>(image.Bytes.data() + y * image.RowStrideBytes + x * 4);
				counts.Fill += pixel[0] > 120 && pixel[1] < 70 && pixel[2] < 70;
				counts.Outline += pixel[0] > 150 && pixel[1] > 150 && pixel[2] > 150;
			}
		}
		return counts;
	}
}

TEST_CASE("highlights fill and outline their rows in both depth modes", "[render][gpu][highlight][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	Install(fixture.Render);
	const render::SceneTarget target{128, 128};
	render::View view;
	view.World = 412;
	view.WorldName = core::Name("highlight-gpu-world");
	view.Pipeline = core::Name("highlight-test");
	view.Target = &target;
	view.CameraFrame = core::CFrame::LookAt({0, 0, 0}, {0, 0, -1});
	view.Camera.NearPlane = .1f;
	view.Camera.FarPlane = 64;
	view.Camera.FieldOfViewRadians = 1.0471975512f;
	view.OverrideLighting = true;
	view.Lighting.Ambient = {.2f, .2f, .2f};
	view.Lighting.OutdoorAmbient = view.Lighting.Ambient;
	view.Lighting.Direct = {};

	// A blue box, and a green wall in front of it filling the view.
	std::array<scene::DrawInstance, 2> rows;
	rows[0].Source = 1;
	rows[0].Frame.Position = {0, 0, -6};
	rows[0].HalfExtent = {1, 1, 1};
	rows[0].Tint = {.2f, .2f, .8f};
	rows[1].Source = 2;
	rows[1].Frame.Position = {0, 0, -3};
	rows[1].HalfExtent = {4, 4, .2f};
	rows[1].Tint = {.1f, .8f, .2f};

	std::array<gui::HighlightStyle, 1> styles;
	styles[0].FillColor = {1, 0, 0};
	styles[0].FillOpacity = 1;
	styles[0].OutlineColor = {1, 1, 1};
	styles[0].OutlineOpacity = 1;
	const std::array<gui::HighlightSource, 1> sources{gui::HighlightSource{{}, 1, 0, 0}};

	render::OverlayImage overlay;
	const auto render = [&](bool wall, bool highlighted, gui::HighlightDepthMode mode) {
		view.Instances = std::span(rows).first(wall ? 2 : 1);
		styles[0].DepthMode = mode;
		view.Highlights = highlighted ? std::span<const gui::HighlightStyle>(styles)
									  : std::span<const gui::HighlightStyle>{};
		view.HighlightSources = highlighted ? std::span<const gui::HighlightSource>(sources)
											: std::span<const gui::HighlightSource>{};
		view.Damage.Scene = true;
		fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		return Count(CapturePresentationResource(
			fixture.Render, core::Name("tonemapped"), view.Slot, target.Width, target.Height
		));
	};

	const Counts plain = render(false, false, gui::HighlightDepthMode::AlwaysOnTop);
	const Counts walled = render(true, false, gui::HighlightDepthMode::AlwaysOnTop);
	const Counts top = render(false, true, gui::HighlightDepthMode::AlwaysOnTop);
	const Counts occluded = render(false, true, gui::HighlightDepthMode::Occluded);
	const Counts topWalled = render(true, true, gui::HighlightDepthMode::AlwaysOnTop);
	const Counts occludedWalled = render(true, true, gui::HighlightDepthMode::Occluded);
	INFO(
		"fill/outline plain " << plain.Fill << '/' << plain.Outline << " walled " << walled.Fill << '/'
							  << walled.Outline << " top " << top.Fill << '/' << top.Outline << " occluded "
							  << occluded.Fill << '/' << occluded.Outline << " top walled " << topWalled.Fill
							  << '/' << topWalled.Outline << " occluded walled " << occludedWalled.Fill << '/'
							  << occludedWalled.Outline
	);

	// Nothing red or white without a highlight.
	CHECK(plain.Fill < 10);
	CHECK(plain.Outline < 10);
	CHECK(walled.Fill < 10);
	CHECK(walled.Outline < 10);
	// In plain view both modes fill the box's face and ring it.
	CHECK(top.Fill > 400);
	CHECK(top.Outline > 60);
	CHECK(occluded.Fill > 400);
	CHECK(occluded.Outline > 60);
	// A box that is half way through appearing is filled and ringed as a whole one.
	rows[0].Reveal = 0.5f;
	const Counts fading = render(false, true, gui::HighlightDepthMode::AlwaysOnTop);
	rows[0].Reveal = 0.0f;
	CHECK(fading.Fill == top.Fill);
	CHECK(fading.Outline == top.Outline);
	// The same leaning box five kilometres out: the mask is drawn where the picture is. Half a millimetre
	// of rounding does not show here, the mask is pulled further than that towards the eye.
	const auto standAt = [&](core::Vector3 place) {
		view.CameraFrame = core::CFrame::LookAt(place, place + core::Vector3{0, 0, -1});
		rows[0].Frame =
			core::CFrame(place + core::Vector3{0, 0, -6}, core::CFrame::Angles(.5f, .7f, .3f).Rotation());
	};
	standAt({0, 0, 0});
	const Counts leaning = render(false, true, gui::HighlightDepthMode::Occluded);
	standAt({4608, 32, -2048});
	const Counts away = render(false, true, gui::HighlightDepthMode::Occluded);
	INFO(
		"a leaning box, fill/outline " << leaning.Fill << '/' << leaning.Outline << " five kilometres out "
									   << away.Fill << '/' << away.Outline
	);
	CHECK(leaning.Fill > 400);
	CHECK(leaning.Outline > 60);
	CHECK(std::max(away.Fill, leaning.Fill) - std::min(away.Fill, leaning.Fill) < 10);
	CHECK(std::max(away.Outline, leaning.Outline) - std::min(away.Outline, leaning.Outline) < 10);
	standAt({0, 0, 0});
	rows[0].Frame = core::CFrame(core::Vector3{0, 0, -6});
	// Behind the wall only AlwaysOnTop shows.
	CHECK(topWalled.Fill > 400);
	CHECK(topWalled.Outline > 60);
	CHECK(occludedWalled.Fill < 10);
	CHECK(occludedWalled.Outline < 10);
}
