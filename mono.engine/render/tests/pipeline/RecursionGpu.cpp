// Real-device proof that a frame's recursion settings are what the renderer does:
// two mirrors facing each other, and the pictures of two render cameras.

#include "../RenderFixture.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/graph/Recursion.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/presentation/RenderCameras.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/RenderCameras.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdlib>
#include <span>
#include <string>

TEST_SUITE_ID("engine.render.recursiongpu")
TEST_DEPENDS("engine.graph.recursion")
TEST_DEPENDS("engine.render.surfacecaptureplan")

namespace {
	using namespace engine;
	using namespace engine::render::test;
	using core::Name;
	using graph::RecursionSource;

	const Name MAIN("Main"), INNER("Inner");

	struct Setting {
		const char *Node;
		const char *Key;
		std::string Value;
	};

	// Installs the default frame with these settings, and a cheap one beside it.
	Name Install(render::Renderer &renderer, uint64_t world, std::initializer_list<Setting> settings) {
		graph::PipelineDocument document = graph::DefaultPbrDocument();
		for (const Setting &one : settings)
			document.Record(
				{.Kind = graph::EditKind::Set,
				 .Name = Name(one.Node),
				 .Key = Name(one.Key),
				 .Value = one.Value}
			);
		graph::PipelineSet set;
		REQUIRE(set.Set(MAIN, document));
		REQUIRE(set.Set(INNER, graph::DefaultPbrTierBDocument()));
		const Name key = render::InstallWorldPipeline(set, renderer, world, MAIN);
		REQUIRE(key == render::WorldPipelineKey(MAIN, world));
		return key;
	}

	// Two mirrors eight apart that face each other, a red block beside the eye, and
	// a view down the tunnel between them.
	struct FacingMirrors {
		std::array<scene::DrawInstance, 3> Rows;
		std::array<render::SurfaceView, 2> Surfaces;
		render::SceneTarget Target{256, 144};
		render::View View;

		FacingMirrors() {
			View.CameraFrame = core::CFrame::LookAt({0.8f, 0.4f, 1.0f}, {0.0f, 0.0f, -4.0f});
			for (size_t index = 0; index < 2; ++index) {
				const float side = index == 0 ? 1.0f : -1.0f;
				scene::SurfacePane pane;
				pane.Centre = {0, 0, -4 * side};
				pane.Normal = {0, 0, side};
				pane.First = {3, 0, 0};
				pane.Second = {0, 2, 0};
				const auto eye = scene::ReflectCamera(pane, View.CameraFrame, {});
				render::SurfaceView &surface = Surfaces[index];
				surface.Index = static_cast<int16_t>(index);
				surface.Frame = eye.Frame;
				surface.Projection = scene::SurfaceProjection(eye.Lens, eye.Frame);
				surface.PaneCentre = pane.Centre;
				surface.PaneNormal = pane.Normal;
				surface.PaneFirst = pane.First;
				surface.PaneSecond = pane.Second;
				surface.Width = Target.Width;
				surface.Height = Target.Height;

				scene::DrawInstance &row = Rows[index];
				row.Source = static_cast<uint32_t>(index + 1);
				row.Mesh = Name(assets::BuiltinName(assets::BuiltinMesh::Cube));
				row.Frame.Position = {0, 0, -4.05f * side};
				row.HalfExtent = {3, 2, 0.04f};
				row.Surface = surface.Index;
				row.CastShadow = false;
			}
			Rows[2].Source = 3;
			Rows[2].Mesh = Rows[0].Mesh;
			Rows[2].Frame.Position = {-1.2f, -0.6f, 0.5f};
			Rows[2].HalfExtent = {0.4f, 0.4f, 0.4f};
			Rows[2].Tint = {1, 0.05f, 0.05f};
			View.World = 9200;
			View.WorldName = Name("facing-mirrors");
			View.Target = &Target;
			View.Instances = Rows;
			View.Surfaces = Surfaces;
			View.OverrideLighting = true;
			View.Lighting.Ambient = {1, 1, 1};
			View.Lighting.OutdoorAmbient = {1, 1, 1};
			View.Lighting.Direct = {};
		}
	};
}

TEST_CASE("a frame's mirror settings change the picture and what it costs", "[render][gpu][recursion][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	render::Renderer &renderer = fixture.Render;
	FacingMirrors mirrors;

	struct Drawn {
		render::FrameResult Frame;
		CapturedImage Image;
	};
	// Draws until the surfaces are built, then once more under other light, which
	// captures every one of them.
	const auto draw = [&](std::initializer_list<Setting> settings) {
		mirrors.View.Pipeline = Install(renderer, mirrors.View.World, settings);
		render::OverlayImage overlay;
		const auto light = mirrors.View.Lighting.Ambient;
		mirrors.View.Lighting.Ambient = light * 0.5f;
		for (int frame = 0; frame < 32; ++frame) {
			mirrors.View.Damage.Scene = true;
			if (renderer.Render(std::span(&mirrors.View, 1), overlay, nullptr, false).SurfaceAllocations == 0)
				break;
		}
		mirrors.View.Lighting.Ambient = light;
		mirrors.View.Damage.Scene = true;
		Drawn drawn;
		drawn.Frame = renderer.Render(std::span(&mirrors.View, 1), overlay, nullptr, false);
		drawn.Image = CaptureResource(
			renderer,
			Name("scene-image"),
			mirrors.View.Slot,
			mirrors.Target.Width,
			mirrors.Target.Height,
			ImageFormat::Bgra8Unorm
		);
		return drawn;
	};
	const auto pixels = [](const Drawn &drawn) {
		uint64_t sum = 0;
		for (const uint64_t level : drawn.Frame.SurfacePixelsByDepth)
			sum += level;
		return sum;
	};
	const auto levels = [](const Drawn &drawn) {
		size_t deepest = 0;
		for (size_t level = 0; level < drawn.Frame.SurfacePassesByDepth.size(); ++level)
			if (drawn.Frame.SurfacePassesByDepth[level] != 0) deepest = level + 1;
		return deepest;
	};
	// How many pixels moved by more than a few steps.
	const auto changed = [](const Drawn &left, const Drawn &right) {
		size_t count = 0;
		for (uint32_t y = 0; y < left.Image.Height; ++y)
			for (uint32_t x = 0; x < left.Image.Width; ++x) {
				const size_t at = y * left.Image.RowStrideBytes + x * 4;
				int most = 0;
				for (size_t channel = 0; channel < 3; ++channel)
					most = std::max(
						most,
						std::abs(int(left.Image.Bytes[at + channel]) - int(right.Image.Bytes[at + channel]))
					);
				count += most > 12;
			}
		return count;
	};
	const char *node = "surface-capture";

	std::array<Drawn, 3> depth;
	for (size_t index = 0; index < depth.size(); ++index) {
		depth[index] = draw({{node, "recursion.mirror.depth", std::to_string(index + 1)}});
		INFO(
			"depth " << index + 1 << ": " << depth[index].Frame.SurfacePasses << " captures, "
					 << pixels(depth[index]) << " pixels"
		);
		CHECK(levels(depth[index]) == index + 1);
		uint32_t passes = 0;
		for (const uint32_t level : depth[index].Frame.SurfacePassesByDepth)
			passes += level;
		CHECK(passes == depth[index].Frame.SurfacePasses);
		if (index == 0) continue;
		CHECK(pixels(depth[index]) > pixels(depth[index - 1]));
		const size_t moved = changed(depth[index], depth[index - 1]);
		INFO("changed pixels " << moved);
		CHECK(moved > 40);
	}

	// The document outranks the renderer's own count, and says nothing by default.
	renderer.SetSurfaceBounces(1);
	CHECK(levels(draw({})) == 1);
	CHECK(levels(draw({{node, "recursion.mirror.depth", "3"}})) == 3);
	renderer.SetSurfaceBounces(3);

	// Half the size at every level: the first level a quarter of the pixels.
	const Drawn soft = draw({{node, "recursion.mirror.depth", "3"}, {node, "recursion.mirror.scale", "0.5"}});
	CHECK(soft.Frame.SurfacePasses == depth[2].Frame.SurfacePasses);
	for (size_t level = 0; level < 3; ++level) {
		INFO("level " << level + 1);
		const uint64_t whole = depth[2].Frame.SurfacePixelsByDepth[level];
		CHECK(soft.Frame.SurfacePixelsByDepth[level] <= whole >> (2 * level));
		CHECK(soft.Frame.SurfacePixelsByDepth[level] > 0);
	}
	CHECK(changed(soft, depth[2]) > 0);

	// A budget under what the third level costs keeps two.
	const uint64_t goal = pixels(depth[2]) - 1;
	const Drawn fitted = draw(
		{{node, "recursion.mirror.depth", "3"},
		 {node, "recursion.mirror.budget", std::to_string(double(goal) / 1e6)}}
	);
	CHECK(levels(fitted) == 2);
	CHECK(pixels(fitted) <= goal);
	CHECK(changed(fitted, depth[1]) == 0);
	CHECK_FALSE(fitted.Frame.SurfaceBudgetExceeded);
}

TEST_CASE("a frame's camera settings share out its pictures", "[render][gpu][recursion][.]") {
	gui::RegisterGuiClasses();
	scene::RegisterSceneClasses();
	FixtureDevice fixture;
	fixture.Initialise();
	render::Renderer &renderer = fixture.Render;
	const Name world("recursion-cameras");

	ecs::Store store("recursion-cameras");
	const ecs::Entity workspace = scene::InstallServices(store);
	std::array<ecs::Entity, 2> cameras;
	for (size_t index = 0; index < cameras.size(); ++index) {
		cameras[index] = store.CreateInstance(scene::RenderCameraClass(), index == 0 ? "First" : "Second");
		REQUIRE(store.SetParent(cameras[index], workspace));
		auto *lens = store.GetMutable<scene::Camera>(cameras[index]);
		lens->ImageWidth = 64;
		lens->ImageHeight = 32;
		store.GetMutable<scene::RenderCamera>(cameras[index])->AutoRender = false;
	}
	scene::DrawInstance row;
	row.Mesh = Name(assets::BuiltinName(assets::BuiltinMesh::Cube));
	row.Frame.Position = {0.0f, 0.0f, -6.0f};
	render::SceneTarget target{64, 64};
	render::View view;
	view.World = 9201;
	view.WorldName = world;
	view.ContentOwner = world;
	view.Target = &target;
	view.Instances = std::span(&row, 1);
	const scene::WorldLighting lighting = scene::LightingOf(store);
	render::RenderCameras pictures;
	double seconds = 0.0;
	const auto draw = [&] {
		seconds += 1.0;
		return pictures.Render(
			renderer,
			store,
			{.Displayed = view,
			 .Lighting = lighting,
			 .Extent = {64.0f, 64.0f},
			 .Seconds = seconds,
			 .Owners = std::span(&world, 1)}
		);
	};
	const auto ask = [&] {
		for (const ecs::Entity camera : cameras)
			REQUIRE(scene::RequestCameraRender(store, camera));
	};

	view.Pipeline = Install(renderer, view.World, {});
	ask();
	CHECK(draw() == 2);

	// Half size, one picture's worth of pixels a frame, and the cheap frame.
	view.Pipeline = Install(
		renderer,
		view.World,
		{{"gbuffer", "recursion.camera.scale", "0.5"},
		 {"gbuffer", "recursion.camera.budget", "0.0006"},
		 {"gbuffer", "recursion.camera.graph", "Inner"}}
	);
	const Name inner = render::InnerPipelineKey(view.Pipeline, RecursionSource::Camera, INNER);
	REQUIRE(renderer.InnerPipeline(view.Pipeline, RecursionSource::Camera) == inner);
	render::RenderHookScope hooks(renderer);
	const uint64_t before = render::LatestRenderRecord(renderer);
	ask();
	CHECK(draw() == 1);
	CHECK(draw() == 1);
	CHECK(draw() == 0);
	size_t cheap = 0, usual = 0;
	for (const render::RenderNodeRecord &record : render::RenderNodeRecords(renderer, before)) {
		cheap += record.Source.Pipeline == inner;
		usual += record.Source.Pipeline == view.Pipeline;
	}
	CHECK(cheap > 0);
	CHECK(usual == 0);
	for (const ecs::Entity camera : cameras) {
		uint32_t width = 0, height = 0;
		REQUIRE(renderer.TextureSize(scene::RenderCameraContentName(store, camera), width, height, world));
		CHECK(width == 32);
		CHECK(height == 16);
	}
}
