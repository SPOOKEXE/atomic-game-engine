// Real-device proof that a wall hides a depth-tested adornment, that one which
// is always on top shows through it, and that rows upload once per change.

#include "RenderFixture.hpp"

#include <engine/core/Metrics.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/render/interface/AdornmentGeometry.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <span>

TEST_SUITE_ID("engine.render.adornmentgpu")
TEST_DEPENDS("engine.render.adornmentbatch")
TEST_DEPENDS("engine.graph.pipelinedocument")

namespace {
	using namespace engine;
	using namespace engine::render::test;

	// The default PBR graph with a boundary that keeps `tonemapped` live for capture.
	void Install(render::Renderer &renderer) {
		auto document = graph::DefaultPbrDocument();
		const core::Name kind("adornment-test-boundary");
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
		REQUIRE(renderer.SetPipeline(core::Name("adornment-test"), pipeline));
	}

	struct Counts {
		// Pixels of the outline's pure red, and of the fill's pure magenta.
		size_t Line = 0;
		size_t Fill = 0;
		// Columns the outline touches on the middle row.
		size_t LineWidth = 0;
		// Pixels redder than anything in the scene, so a line's faded edges too.
		size_t Reddish = 0;
	};

	Counts Count(const CapturedImage &image) {
		Counts counts;
		for (uint32_t y = 0; y < image.Height; ++y) {
			for (uint32_t x = 0; x < image.Width; ++x) {
				const auto *pixel =
					reinterpret_cast<const uint8_t *>(image.Bytes.data() + y * image.RowStrideBytes + x * 4);
				// Exact display colours: a tone-mapped red would come back darker.
				const bool line = pixel[0] > 250 && pixel[1] < 5 && pixel[2] < 5;
				counts.Line += line;
				counts.Reddish += pixel[0] > 150 && pixel[1] < 150 && pixel[2] < 100;
				counts.Fill += pixel[0] > 250 && pixel[1] < 5 && pixel[2] > 250;
				counts.LineWidth += line && y == image.Height / 2;
			}
		}
		return counts;
	}
}

TEST_CASE(
	"a wall hides a depth-tested adornment and not one that is always on top", "[render][gpu][adornment][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	Install(fixture.Render);

	gui::RegisterGuiClasses();
	scene::EnsureClassTree();
	ecs::Store store("adornment-gpu");
	store.SetFrame(1.0f / 60.0f, 1.0f);
	const ecs::Entity workspace =
		store.CreateInstance(ecs::Classes::Find(core::Name("Instance")), std::string(gui::WORKSPACE));
	const ecs::Entity part = store.CreateInstance(scene::PartClass(), "Adornee");
	store.SetParent(part, workspace);
	store.Set(part, scene::Transform{core::CFrame(core::Vector3{0, 0, -6})});
	store.Set(part, scene::PreviousTransform{core::CFrame(core::Vector3{0, 0, -6})});
	store.Set(part, scene::Bounds{core::Vector3{1, 1, 1}});
	const ecs::Entity box = store.CreateInstance(gui::GuiClass("SelectionBox"), "Box");
	store.SetParent(box, part);

	const render::SceneTarget target{128, 128};
	render::View view;
	view.World = 413;
	view.WorldName = core::Name("adornment-gpu-world");
	view.Pipeline = core::Name("adornment-test");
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

	render::AdornmentGeometry geometry;
	render::OverlayImage overlay;
	uint64_t uploaded = 0;
	bool ran = false;
	const auto draw = [&](bool wall, bool adorned) {
		view.Instances = std::span(rows).first(wall ? 2 : 1);
		view.Adornments = adorned ? &geometry : nullptr;
		view.Damage.Scene = true;
		core::Metrics::Clear();
		const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		const auto counter = core::Metrics::Get("render.adornments.upload_bytes");
		uploaded = counter ? static_cast<uint64_t>(counter->Value) : 0;
		ran = frame.Ran(core::Name("adornments"));
		return Count(CapturePresentationResource(
			fixture.Render, core::Name("tonemapped"), view.Slot, target.Width, target.Height
		));
	};
	const auto style = [&](bool alwaysOnTop, float thickness) {
		gui::Adornment state = *store.Get<gui::Adornment>(box);
		state.AlwaysOnTop = alwaysOnTop;
		state.Color = {1, 0, 0};
		store.Set(box, state);
		gui::SelectionOutline outline = *store.Get<gui::SelectionOutline>(box);
		outline.LineThickness = thickness;
		outline.SurfaceColor = {1, 0, 1};
		outline.SurfaceTransparency = 0;
		store.Set(box, outline);
		geometry.Build(store);
	};

	// Nothing to draw runs nothing.
	const Counts plain = draw(false, false);
	CHECK_FALSE(ran);
	CHECK(plain.Line == 0);
	CHECK(plain.Fill == 0);
	geometry.Build(store);
	CHECK_FALSE(geometry.Empty());

	style(false, 0.2f);
	const Counts tested = draw(false, true);
	CHECK(ran);
	// Twelve edges and six faces, one 64-byte row each.
	CHECK(uploaded == 18 * 64);
	const Counts testedWalled = draw(true, true);
	// The same rows from another frame upload nothing.
	CHECK(uploaded == 0);

	style(true, 0.2f);
	const Counts top = draw(false, true);
	CHECK(uploaded == 18 * 64);
	const Counts topWalled = draw(true, true);
	CHECK(uploaded == 0);

	// An edge thinner than a pixel still draws a pixel wide.
	style(true, 0.0001f);
	const Counts thin = draw(true, true);

	INFO(
		"line/fill tested " << tested.Line << '/' << tested.Fill << " walled " << testedWalled.Line << '/'
							<< testedWalled.Fill << " top " << top.Line << '/' << top.Fill << " walled "
							<< topWalled.Line << '/' << topWalled.Fill << " thin " << thin.Reddish << " of "
							<< topWalled.Reddish << " widths " << tested.LineWidth << ' '
							<< topWalled.LineWidth << ' ' << thin.LineWidth
	);
	// In plain view both modes outline the box and fill it in unaltered colours.
	CHECK(tested.Line > 200);
	CHECK(tested.Fill > 400);
	CHECK(top.Line > 200);
	CHECK(top.Fill > 400);
	// Behind the wall only AlwaysOnTop shows.
	CHECK(testedWalled.Line == 0);
	CHECK(testedWalled.Fill == 0);
	CHECK(topWalled.Line == top.Line);
	CHECK(topWalled.Fill == top.Fill);
	// Depth testing hides the box's own back edges behind its front face.
	CHECK(tested.LineWidth < top.LineWidth);
	CHECK(thin.Reddish > 100);
	CHECK(thin.Reddish < topWalled.Reddish / 2);
}
