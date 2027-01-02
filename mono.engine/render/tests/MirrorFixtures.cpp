#include "RenderFixture.hpp"
#include "portal/SurfaceCapturePlan.hpp"
#include "resources/ResourceImageQueue.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/render/resources/ResourceImage.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/generators/catch_generators.hpp>
#include <glm/packing.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <span>
#include <vector>

TEST_SUITE_ID("engine.render.mirrorfixtures")

namespace {
	constexpr float HALF_FLOAT_TOLERANCE = .002f;

	float HalfChannel(std::span<const std::byte> pixels, size_t offset) {
		const auto low = std::to_integer<uint32_t>(pixels[offset]);
		const auto high = std::to_integer<uint32_t>(pixels[offset + 1]);
		return glm::unpackHalf2x16(low | high << 8).x;
	}

	bool MatchesHalfPixels(std::span<const std::byte> pixels, const std::array<float, 4> &expected) {
		if (pixels.empty() || pixels.size() % 8 != 0) return false;
		for (size_t pixel = 0; pixel < pixels.size() / 8; ++pixel) {
			for (size_t channel = 0; channel < expected.size(); ++channel) {
				if (std::abs(HalfChannel(pixels, pixel * 8 + channel * 2) - expected[channel]) >
					HALF_FLOAT_TOLERANCE)
					return false;
			}
		}
		return true;
	}

	// Renders `view` under a different ambient until every surface slot is
	// built, which takes several frames for more slots than
	// `MAX_SURFACE_ALLOCATIONS_PER_FRAME`. The view's own lighting then differs
	// from what the slots hold, so the next frame captures every one of them.
	void BuildSurfaces(engine::render::Renderer &renderer, engine::render::View &view) {
		const auto ambient = view.Lighting.Ambient;
		view.Lighting.Ambient = ambient * .5f;
		engine::render::OverlayImage overlay;
		bool built = false;
		for (int frame = 0; frame < 64 && !built; ++frame)
			built = renderer.Render(std::span(&view, 1), overlay, nullptr, false).SurfaceAllocations == 0;
		view.Lighting.Ambient = ambient;
		REQUIRE(built);
	}
}

TEST_CASE(
	"a surface capture in a view with no instances binds valid storage", "[render][gpu][mirror-fixture]"
) {
	// A view that packs no instance rows leaves the renderer's instance
	// storage unset; the capture pass still opens a scene pass and binds it.
	using namespace engine;
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	auto &renderer = fixture.Render;
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(
		graph::Build(graph::DefaultWorldHdrDocument(), pipeline, offender) ==
		graph::PipelineDocumentStatus::Ok
	);
	const core::Name pipelineName("mirror.empty");
	REQUIRE(renderer.SetPipeline(pipelineName, pipeline));

	scene::SurfacePane pane;
	pane.Centre = {0, 0, -4};
	pane.Normal = {0, 0, 1};
	pane.First = {2, 0, 0};
	pane.Second = {0, 2, 0};
	const auto eye = scene::ReflectCamera(pane, {}, {});
	REQUIRE(eye.Renders);
	render::SurfaceView surface;
	surface.Frame = eye.Frame;
	surface.Projection = scene::SurfaceProjection(eye.Lens, eye.Frame);
	surface.PaneCentre = pane.Centre;
	surface.PaneNormal = pane.Normal;
	surface.PaneFirst = pane.First;
	surface.PaneSecond = pane.Second;
	surface.Width = 16;
	surface.Height = 16;
	render::SceneTarget target{32, 32};
	render::View view;
	view.Pipeline = pipelineName;
	view.Target = &target;
	view.Surfaces = std::span(&surface, 1);
	render::OverlayImage overlay;
	for (int frame = 0; frame < 3; ++frame)
		(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
	SUCCEED("rendered without faulting");
}

TEST_CASE("mirror capture preserves declared HDR radiance", "[render][gpu][mirror-fixture][.]") {
	using namespace engine;
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	auto &renderer = fixture.Render;
	graph::PipelineDocument document;
	const auto basis = graph::FlatDocument(graph::DefaultWorldHdrDocument());
	for (auto edit : basis.Edits()) {
		if (edit.Kind == graph::EditKind::AddResource && edit.Name == core::Name("mirror-views")) {
			edit.Format = graph::ResourceFormat::RGBA16F;
		}
		document.Record(std::move(edit));
	}
	document.Record(
		{.Kind = graph::EditKind::AddNode,
		 .Name = core::Name("mirror-export"),
		 .NodeKind = core::Name("capture"),
		 .Scope = graph::NodeScope::Frame}
	);
	document.Record(
		{.Kind = graph::EditKind::Reads, .Target = core::Name("mirror-views"), .Key = core::Name("source")}
	);
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(graph::Build(document, pipeline, offender) == graph::PipelineDocumentStatus::Ok);
	const core::Name pipelineName("mirror.fixture");
	REQUIRE(renderer.SetPipeline(pipelineName, pipeline));

	assets::MeshData mesh;
	mesh.Vertices = {
		{{-1, -1, 0}, {0, 0, 1}, {0, 1}},
		{{1, -1, 0}, {0, 0, 1}, {1, 1}},
		{{1, 1, 0}, {0, 0, 1}, {1, 0}},
		{{-1, 1, 0}, {0, 0, 1}, {0, 0}}
	};
	mesh.Indices = {0, 1, 2, 0, 2, 3};
	mesh.ComputeBounds();
	REQUIRE(renderer.AddMesh(core::Name("mirror.plane"), mesh));
	assets::TextureData white;
	white.Width = white.Height = 1;
	white.Format = assets::TextureFormat::RGBA8;
	white.Pixels.assign(4, std::byte{255});
	REQUIRE(renderer.AddTexture(core::Name("mirror.white"), white));
	std::array<scene::DrawInstance, 2> instances;
	for (size_t index = 0; index < instances.size(); ++index) {
		instances[index].Source = static_cast<uint32_t>(index + 1);
		instances[index].Mesh = core::Name("mirror.plane");
		instances[index].Texture = core::Name("mirror.white");
		instances[index].CastShadow = false;
	}
	instances[0].Frame.Position = {0, 0, -4};
	instances[0].HalfExtent = {2, 2, .01f};
	instances[0].Surface = 0;
	instances[1].Frame = core::CFrame({0, 0, 2}) * core::CFrame::Angles(0, 3.14159265358979323846f, 0);
	instances[1].HalfExtent = {100, 100, .01f};
	instances[1].Tint = {1, 0, 0};
	scene::SurfacePane pane;
	pane.Centre = {0, 0, -4};
	pane.Normal = {0, 0, 1};
	pane.First = {2, 0, 0};
	pane.Second = {0, 2, 0};
	const auto eye = scene::ReflectCamera(pane, {}, {});
	REQUIRE(eye.Renders);
	render::SurfaceView surface;
	surface.Frame = eye.Frame;
	surface.Projection = scene::SurfaceProjection(eye.Lens, eye.Frame);
	surface.PaneCentre = pane.Centre;
	surface.PaneNormal = pane.Normal;
	surface.PaneFirst = pane.First;
	surface.PaneSecond = pane.Second;
	surface.Width = 65;
	surface.Height = 37;
	render::SceneTarget target{65, 37};
	render::View view;
	view.Pipeline = pipelineName;
	view.Target = &target;
	view.Instances = instances;
	view.Surfaces = std::span(&surface, 1);
	view.OverrideLighting = true;
	view.Lighting.Ambient = {2, 2, 2};
	view.Lighting.OutdoorAmbient = {2, 2, 2};
	view.Lighting.Direct = {};
	view.Lighting.RenderFeatures.Disable |= scene::FeatureBit(scene::RenderFeature::AmbientOcclusion);

	SECTION("one authored mirror bounce is independent of the portal depth default") {
		constexpr size_t FACETS = 320;
		renderer.SetSurfaceLimit(FACETS);
		renderer.SetSurfaceBounces(1);
		std::vector<render::SurfaceView> surfaces(FACETS, surface);
		for (size_t index = 0; index < surfaces.size(); ++index) {
			surfaces[index].Index = static_cast<int16_t>(index);
			surfaces[index].Width = 4;
			surfaces[index].Height = 2;
		}
		view.Surfaces = surfaces;
		BuildSurfaces(renderer, view);
		render::OverlayImage overlay;
		const auto frame = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE_FALSE(frame.SurfaceBudgetExceeded);
		CHECK(frame.SurfacePasses == FACETS);
		const auto image = render::test::CaptureResource(
			renderer,
			core::Name("scene-image"),
			view.Slot,
			target.Width,
			target.Height,
			render::test::ImageFormat::Bgra8Unorm
		);
		const auto centre =
			image.Bytes.data() + (target.Height / 2) * image.RowStrideBytes + (target.Width / 2) * 4;
		CHECK(std::to_integer<uint8_t>(centre[2]) > 128);
		CHECK(std::to_integer<uint8_t>(centre[0]) < 32);
		CHECK(std::to_integer<uint8_t>(centre[1]) < 32);
	}

	SECTION("320 distinct mirror runs preserve reflected radiance") {
		constexpr size_t FACETS = 320;
		renderer.SetSurfaceLimit(FACETS);
		renderer.SetSurfaceBounces(1);
		std::vector<scene::DrawInstance> mirrorRows;
		std::vector<render::SurfaceView> mirrorViews;
		for (size_t index = 0; index < FACETS; ++index) {
			auto row = instances[0];
			row.Source = static_cast<uint32_t>(index + 1);
			row.Surface = static_cast<int16_t>(index);
			row.Frame.Position = {(float(index % 20) - 10) * .18f, (float(index / 20) - 8) * .18f, -4};
			row.HalfExtent = {.085f, .085f, .01f};
			mirrorRows.push_back(row);
			auto geometry = pane;
			geometry.Centre = row.Frame.Position;
			geometry.First = {.085f, 0, 0};
			geometry.Second = {0, .085f, 0};
			const auto reflected = scene::ReflectCamera(geometry, {}, {});
			REQUIRE(reflected.Renders);
			auto capture = surface;
			capture.Index = row.Surface;
			capture.Frame = reflected.Frame;
			capture.Projection = scene::SurfaceProjection(reflected.Lens, reflected.Frame);
			capture.PaneCentre = geometry.Centre;
			capture.PaneFirst = geometry.First;
			capture.PaneSecond = geometry.Second;
			capture.Width = 4;
			capture.Height = 2;
			mirrorViews.push_back(capture);
		}
		auto redWall = instances[1];
		redWall.Source = FACETS + 1;
		mirrorRows.push_back(redWall);
		view.Instances = mirrorRows;
		view.Surfaces = mirrorViews;
		BuildSurfaces(renderer, view);
		render::RenderCounterReader work(renderer);
		const bool profilingBefore = core::FrameGraph::IsEnabled();
		struct RestoreProfiling {
			bool Enabled;
			~RestoreProfiling() {
				core::FrameGraph::SetEnabled(Enabled);
			}
		} restore{profilingBefore};
		core::FrameGraph::SetEnabled(true);
		core::FrameGraph::BeginFrame();
		render::OverlayImage overlay;
		const auto frame = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		core::FrameGraph::EndFrame();
		double paneMilliseconds = 0;
		for (const auto &span : core::FrameGraph::Spans())
			if (span.Name == "compose capture opaque panes") paneMilliseconds += span.Milliseconds;
		std::cout << "mirror composition facets=" << FACETS << " views=1 backend=SDL_GPU"
				  << " probes=" << work[render::RenderCounter::SurfaceLookupProbes]
				  << " opaque_panes_ms=" << paneMilliseconds
				  << " dropped_spans=" << core::FrameGraph::Dropped() << '\n';
		REQUIRE_FALSE(frame.SurfaceBudgetExceeded);
		CHECK(frame.SurfacePasses == FACETS);
		// The panes are coplanar, so each lies behind every other capture's clip
		// plane, and the per-capture block and hull tests reject them before any
		// pane lookup: the work no longer grows with the square of the panes.
		CHECK(work[render::RenderCounter::SurfaceLookupProbes] < FACETS);
		const auto image = render::test::CaptureResource(
			renderer,
			core::Name("scene-image"),
			view.Slot,
			target.Width,
			target.Height,
			render::test::ImageFormat::Bgra8Unorm
		);
		const auto centre =
			image.Bytes.data() + (target.Height / 2) * image.RowStrideBytes + (target.Width / 2) * 4;
		CHECK(std::to_integer<uint8_t>(centre[2]) > 128);
		CHECK(std::to_integer<uint8_t>(centre[0]) < 32);
		CHECK(std::to_integer<uint8_t>(centre[1]) < 32);
	}

	SECTION("parts a mirror cannot see split no draw of those it can") {
		constexpr int SEEN = 12;
		renderer.SetSurfaceBounces(1);
		const auto picture = [&](bool unseen) {
			std::vector<scene::DrawInstance> rows{instances[0]};
			for (int index = 0; index < SEEN; ++index)
				for (int hidden = 0; hidden < (unseen ? 2 : 1); ++hidden) {
					auto &row = rows.emplace_back(instances[1]);
					row.Source = uint32_t(rows.size());
					row.HalfExtent = {.2f, 1, .01f};
					row.Frame.Position = {
						(float(index) - SEEN / 2) * .5f + float(hidden) * .25f, float(hidden) * 60, 2
					};
				}
			view.Instances = rows;
			BuildSurfaces(renderer, view);
			render::OverlayImage overlay;
			const auto frame = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			REQUIRE(frame.SurfacePasses == 1);
			return std::pair(
				frame.DrawCalls,
				render::test::CaptureResource(
					renderer,
					core::Name("scene-image"),
					view.Slot,
					target.Width,
					target.Height,
					render::test::ImageFormat::Bgra8Unorm
				)
			);
		};
		const auto [alone, expected] = picture(false);
		const auto [among, image] = picture(true);
		CHECK(among == alone);
		CHECK(image.Bytes == expected.Bytes);
		// The red of a part shows, and the gaps beside it.
		const auto red = [&](uint32_t x) {
			const size_t row = size_t(target.Height / 2) * expected.RowStrideBytes;
			return std::to_integer<uint8_t>(expected.Bytes[row + size_t(x) * 4 + 2]);
		};
		uint8_t least = 255, most = 0;
		for (uint32_t x = 0; x < target.Width; ++x) {
			least = std::min(least, red(x));
			most = std::max(most, red(x));
		}
		CHECK(most > 128);
		CHECK(least < 64);
	}

	SECTION("wide mirror slots preserve the reflected screen image") {
		renderer.SetSurfaceLimit(scene::MAX_SURFACES);
		renderer.SetSurfaceBounces(1);
		render::test::CapturedImage expected;
		for (const int16_t slot :
			 {int16_t{0},
			  int16_t{127},
			  int16_t{128},
			  int16_t{255},
			  int16_t{256},
			  int16_t{319},
			  int16_t{511}}) {
			INFO("surface " << slot);
			REQUIRE(static_cast<size_t>(slot) < scene::MAX_SURFACES);
			instances[0].Surface = slot;
			surface.Index = slot;
			render::OverlayImage overlay;
			const auto frame = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			REQUIRE(frame.SurfacePasses > 0);
			const auto image = render::test::CaptureResource(
				renderer,
				core::Name("scene-image"),
				view.Slot,
				target.Width,
				target.Height,
				render::test::ImageFormat::Bgra8Unorm
			);
			if (slot == 0) {
				expected = image;
				const auto centre = expected.Bytes.data() + (target.Height / 2) * expected.RowStrideBytes +
									(target.Width / 2) * 4;
				CHECK(std::to_integer<uint8_t>(centre[2]) > 128);
				CHECK(std::to_integer<uint8_t>(centre[0]) < 32);
				CHECK(std::to_integer<uint8_t>(centre[1]) < 32);
			} else {
				render::test::CheckImage(
					renderer,
					"wide-mirror-slots",
					"scene-image",
					"only the surface slot changes",
					expected.View(),
					image.View()
				);
			}
		}
	}

	SECTION("primary body selection preserves reflected pixels and cache hits") {
		const bool imported = GENERATE(false, true);
		const std::array<uint32_t, 1> hiddenRows{1};
		instances[1].Rig = imported ? 0 : 7;
		if (imported) instances[1].SourceWorld = core::Name("foreign.body");
		std::vector<std::byte> expected;
		for (uint64_t token = 1; token <= 3; ++token) {
			view.EyeRig = token == 2 && !imported ? 7 : 0;
			view.EyeHiddenRows = token == 2 && imported ? std::span(hiddenRows) : std::span<const uint32_t>{};
			REQUIRE(
				render::RequestResourceImage(renderer, {token, pipelineName, core::Name("mirror-export"), 0})
			);
			render::OverlayImage overlay;
			const auto frame = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			CHECK((token == 1 ? frame.SurfacePasses > 0 : frame.SurfacePasses == 0));
			std::optional<render::ResourceImage> captured;
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
			while (!captured && std::chrono::steady_clock::now() < deadline) {
				captured = render::TakeResourceImage(renderer, token);
				if (!captured) SDL_Delay(1);
			}
			REQUIRE(captured.has_value());
			REQUIRE(captured->Status == render::ResourceImageStatus::Ok);
			if (token == 1) {
				expected = captured->Pixels;
				REQUIRE(expected.size() >= 8);
				CHECK(HalfChannel(expected, 0) > 1.0f);
				CHECK(MatchesHalfPixels(expected, {2.0f, 0.0f, 0.0f, 1.0f}));
			} else
				CHECK(captured->Pixels == expected);
		}
	}

	SECTION("rate-limited mirror captures do not upload untouched ribbons twice") {
		const std::array<effects::RibbonVertex, 4> ribbon{
			effects::RibbonVertex{{-.5f, .1f, -2}, {0, 0}, 0xFF00FF00},
			effects::RibbonVertex{{-.5f, -.1f, -2}, {0, 1}, 0xFF00FF00},
			effects::RibbonVertex{{.5f, .1f, -2}, {1, 0}, 0xFF00FF00},
			effects::RibbonVertex{{.5f, -.1f, -2}, {1, 1}, 0xFF00FF00}
		};
		effects::RibbonRun run{};
		run.Count = static_cast<uint32_t>(ribbon.size());
		const std::array runs{run};
		surface.FPS = 1;
		view.RibbonVertices = ribbon;
		view.RibbonRuns = runs;
		render::OverlayImage overlay;
		renderer.SetAnimationTime(1);
		const auto warm = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(warm.SurfacePasses > 0);
		REQUIRE(warm.RibbonVertices == ribbon.size());
		renderer.SetAnimationTime(1.01);
		view.RibbonVertices = {};
		view.RibbonRuns = {};
		const auto withoutRibbon = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(withoutRibbon.SurfacePasses == 0);
		view.RibbonVertices = ribbon;
		view.RibbonRuns = runs;
		const auto limited = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		CHECK(limited.SurfacePasses == 0);
		REQUIRE(limited.RibbonVertices == ribbon.size());
		CHECK(limited.UploadedBytes == withoutRibbon.UploadedBytes + sizeof(ribbon));
		renderer.SetAnimationTime(2.01);
		CHECK(renderer.Render(std::span(&view, 1), overlay, nullptr, false).SurfacePasses > 0);
	}

	SECTION("ribbon captures restore source uploads only after replacement") {
		const uint32_t captures = GENERATE(0u, 1u, 3u);
		const std::array<effects::RibbonVertex, 4> ribbon{
			effects::RibbonVertex{{-.5f, .1f, -2}, {0, 0}, 0xFF00FF00},
			effects::RibbonVertex{{-.5f, -.1f, -2}, {0, 1}, 0xFF00FF00},
			effects::RibbonVertex{{.5f, .1f, -2}, {1, 0}, 0xFF00FF00},
			effects::RibbonVertex{{.5f, -.1f, -2}, {1, 1}, 0xFF00FF00}
		};
		effects::RibbonRun run{};
		run.Count = static_cast<uint32_t>(ribbon.size());
		run.FaceCamera = true;
		std::array runs{run};
		std::vector<render::SurfaceView> surfaces(captures, surface);
		for (uint32_t index = 0; index < captures; ++index)
			surfaces[index].Index = int16_t(index);
		view.Surfaces = surfaces;
		renderer.SetSurfaceBounces(1);
		render::OverlayImage overlay;
		// The indices of face images go up with the first ribbon of all, once.
		view.RibbonVertices = ribbon;
		view.RibbonRuns = runs;
		(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		view.RibbonVertices = {};
		view.RibbonRuns = {};
		for (int settle = 0; settle < 3; ++settle)
			(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		const auto withoutRibbon = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		view.RibbonVertices = ribbon;
		view.RibbonRuns = runs;
		const auto withRibbon = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(withRibbon.Submitted);
		REQUIRE(withRibbon.RibbonVertices == ribbon.size());
		CHECK(withRibbon.SurfacePasses == captures);
		const uint32_t uploads = 1 + captures + (captures > 0 ? 1 : 0);
		CHECK(withRibbon.UploadedBytes == withoutRibbon.UploadedBytes + uploads * sizeof(ribbon));
		if (captures > 0) {
			const auto expected = render::test::CaptureResource(
				renderer,
				core::Name("scene-image"),
				view.Slot,
				target.Width,
				target.Height,
				render::test::ImageFormat::Bgra8Unorm
			);
			// Another light, so that the retry has a picture to draw.
			const auto ambient = view.Lighting.Ambient;
			view.Lighting.Ambient = ambient * .5f;
			CHECK(renderer.Render(std::span(&view, 1), overlay, nullptr, false).SurfacePasses == captures);
			view.Lighting.Ambient = ambient;
			// A refused capture must not leave a dirty ribbon restoration flag for the retry.
			runs[0].Count = static_cast<uint32_t>(ribbon.size() + 2);
			const auto refused = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			CHECK(refused.SurfacePasses == 0);
			runs[0] = run;
			const auto retried = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			REQUIRE(retried.Submitted);
			CHECK(retried.SurfacePasses == captures);
			CHECK(retried.RibbonVertices == ribbon.size());
			const auto retryImage = render::test::CaptureResource(
				renderer,
				core::Name("scene-image"),
				view.Slot,
				target.Width,
				target.Height,
				render::test::ImageFormat::Bgra8Unorm
			);
			render::test::CheckImage(
				renderer,
				"ribbon-capture-retry",
				"scene-image",
				"valid retry restores ribbon pixels",
				expected.View(),
				retryImage.View()
			);
			view.RibbonVertices = {};
			view.RibbonRuns = {};
			const auto freshBaseline = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			view.RibbonVertices = ribbon;
			view.RibbonRuns = runs;
			const auto steady = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			REQUIRE(steady.Submitted);
			CHECK(steady.SurfacePasses == captures);
			CHECK(steady.UploadedBytes == freshBaseline.UploadedBytes + uploads * sizeof(ribbon));
		}
	}

	SECTION("same-name texture replacement invalidates retained mirrors") {
		instances[1].Tint = {1, 1, 1};
		for (uint64_t token = 1; token <= 2; ++token) {
			if (token == 2) {
				auto green = white;
				green.Pixels[0] = green.Pixels[2] = std::byte{0};
				REQUIRE(renderer.AddTexture(core::Name("mirror.white"), green));
			}
			REQUIRE(
				render::RequestResourceImage(renderer, {token, pipelineName, core::Name("mirror-export"), 0})
			);
			render::OverlayImage overlay;
			CHECK(renderer.Render(std::span(&view, 1), overlay, nullptr, false).SurfacePasses > 0);
			std::optional<render::ResourceImage> image;
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
			while (!image && std::chrono::steady_clock::now() < deadline) {
				image = render::TakeResourceImage(renderer, token);
				if (!image) SDL_Delay(1);
			}
			REQUIRE(image.has_value());
			REQUIRE(image->Status == render::ResourceImageStatus::Ok);
			REQUIRE(image->Pixels.size() == size_t(image->Width) * image->Height * 8);
			const std::array expected{token == 1 ? 2.0f : 0.0f, 2.0f, token == 1 ? 2.0f : 0.0f, 1.0f};
			INFO("texture revision " << token);
			CHECK(HalfChannel(image->Pixels, 2) > 1.0f);
			CHECK(MatchesHalfPixels(image->Pixels, expected));
			CHECK(renderer.Render(std::span(&view, 1), overlay, nullptr, false).SurfacePasses == 0);
		}
	}

	SECTION("retained spatial UI remains in a scene-only redraw") {
		ecs::Store interfaceWorld("mirror.fixture.ui");
		gui::RegisterGuiClasses();
		const auto collector = interfaceWorld.CreateInstance(gui::GuiClass("SurfaceGui"), "Sign");
		gui::SpatialCanvas spatial;
		spatial.Size = {100, 100};
		spatial.Origin = {-100, 100, 1};
		spatial.AxisX = {200, 0, 0};
		spatial.AxisY = {0, -200, 0};
		spatial.Normal = {0, 0, -1};
		spatial.Brightness = 2;
		interfaceWorld.Set(collector, spatial);
		gui::DrawCommand rectangle;
		rectangle.Collector = collector;
		rectangle.Spatial = true;
		rectangle.Bounds = {{0, 0}, {100, 100}};
		rectangle.Clip = rectangle.Bounds;
		rectangle.Tint = {1, 0, 0};
		gui::DrawList list;
		list.Commands.push_back(rectangle);
		render::InterfacePass interface;
		const auto backend = renderer.Backend();
		REQUIRE(interface.Initialise(backend.Device, backend.ColourFormat));
		interface.Submit(list, {65, 37}, {65, 37}, interfaceWorld);
		instances[1].Tint = {};
		for (uint64_t token = 1; token <= 2; ++token) {
			if (token == 2) {
				view.Damage.GameInterface = false;
				view.CameraFrame.Position.X = .1f;
				const auto moved = scene::ReflectCamera(pane, view.CameraFrame, {});
				surface.Frame = moved.Frame;
				surface.Projection = scene::SurfaceProjection(moved.Lens, moved.Frame);
			}
			REQUIRE(
				render::RequestResourceImage(renderer, {token, pipelineName, core::Name("mirror-export"), 0})
			);
			render::OverlayImage overlay;
			CHECK(renderer.Render(std::span(&view, 1), overlay, &interface, false).SurfacePasses > 0);
			std::optional<render::ResourceImage> image;
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
			while (!image && std::chrono::steady_clock::now() < deadline) {
				image = render::TakeResourceImage(renderer, token);
				if (!image) SDL_Delay(1);
			}
			REQUIRE(image.has_value());
			REQUIRE(image->Status == render::ResourceImageStatus::Ok);
			CHECK(HalfChannel(image->Pixels, 0) > 1.0f);
			CHECK(MatchesHalfPixels(image->Pixels, {2.0f, 0.0f, 0.0f, 1.0f}));
		}
	}

	SECTION("an occluded mirror stops capturing and resumes when uncovered") {
		if (!renderer.Timed()) {
			SKIP("GPU occlusion queries need the Vulkan timestamp access");
		}
		std::vector<scene::DrawInstance> rows(instances.begin(), instances.end());
		// A wall between the eye and the mirror, and a far cube that moves each
		// frame so the mirror's picture is never unchanged.
		auto wall = instances[0];
		wall.Source = 10;
		wall.Surface = -1;
		wall.Frame = core::CFrame({0, 0, -2});
		wall.HalfExtent = {20, 20, .01f};
		rows.push_back(wall);
		const size_t wallRow = rows.size() - 1;
		auto mover = instances[0];
		mover.Source = 11;
		mover.Surface = -1;
		mover.HalfExtent = {.1f, .1f, .1f};
		rows.push_back(mover);
		render::OverlayImage overlay;
		int step = 0;
		// Renders until the mirror's capture runs (or stops) as wanted, and
		// returns how many frames that took, or -1.
		const auto renderUntil = [&](bool capturing) {
			for (int frame = 0; frame < 240; ++frame) {
				rows.back().Frame = core::CFrame({50.0f + float(++step) * 0.01f, 0, 50});
				view.Instances = rows;
				const auto result = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
				if ((result.SurfacePasses > 0) == capturing) {
					return frame;
				}
				SDL_Delay(2);
			}
			return -1;
		};
		CHECK(renderUntil(false) >= 0);
		rows[wallRow].Frame = core::CFrame({0, 0, 40});
		CHECK(renderUntil(true) >= 0);
	}

	SECTION("visible mirrors refuse insufficient depth or pixels") {
		for (const render::View::SurfaceCaptureBudget budget :
			 {render::View::SurfaceCaptureBudget{0, 65 * 37}, render::View::SurfaceCaptureBudget{1, 1}}) {
			view.SurfaceBudget = budget;
			render::OverlayImage overlay;
			const auto result = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			CHECK(result.SurfaceBudgetExceeded);
			CHECK(result.SurfacePasses == 0);
		}
	}
	SECTION("nested mirrors debit their own capture pixels") {
		std::vector<scene::DrawInstance> corridor(instances.begin(), instances.end());
		auto second = instances[0];
		second.Source = 3;
		second.Surface = 1;
		second.Frame = core::CFrame({0, 0, 1}) * core::CFrame::Angles(0, 3.14159265358979323846f, 0);
		second.HalfExtent = {.5f, .5f, .01f};
		corridor.push_back(second);
		auto opposite = pane;
		opposite.Centre = {0, 0, 1};
		opposite.Normal = {0, 0, -1};
		opposite.First = {.5f, 0, 0};
		opposite.Second = {0, .5f, 0};
		const auto secondEye = scene::ReflectCamera(opposite, {}, {});
		REQUIRE(secondEye.Renders);
		// At the smallest capture size, so screen-footprint sizing leaves each
		// capture exactly 16 x 16 and the budgets below are exact.
		constexpr uint32_t SIDE = render::MIN_MIRROR_CAPTURE_EXTENT;
		std::array surfaces{surface, surface};
		for (auto &each : surfaces) {
			each.Width = SIDE;
			each.Height = SIDE;
		}
		surfaces[1].Index = 1;
		surfaces[1].Frame = secondEye.Frame;
		surfaces[1].Projection = scene::SurfaceProjection(secondEye.Lens, secondEye.Frame);
		surfaces[1].PaneCentre = opposite.Centre;
		surfaces[1].PaneNormal = opposite.Normal;
		surfaces[1].PaneFirst = opposite.First;
		surfaces[1].PaneSecond = opposite.Second;
		view.Surfaces = surfaces;
		view.Instances = corridor;
		renderer.SetSurfaceBounces(2);
		view.SurfaceBudget = render::View::SurfaceCaptureBudget{2, 4 * SIDE * SIDE};
		render::OverlayImage overlay;
		const auto complete = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		CHECK_FALSE(complete.SurfaceBudgetExceeded);
		// The shared plan captures the visible root and its child.
		const uint32_t captures = 2;
		CHECK(complete.SurfacePasses == captures);
		view.Lighting.Ambient = {.25f, .25f, .25f};
		view.SurfaceBudget->Pixels = (captures - 1) * SIDE * SIDE;
		const auto bounded = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		CHECK(bounded.SurfaceBudgetExceeded);
		CHECK(bounded.SurfacePasses < captures);
	}

	SECTION("HDR lighting edits, projected decals and mesh particles redraw retained mirrors") {
		uint64_t token = 0;
		render::OverlayImage overlay;
		const auto capture = [&]() {
			++token;
			REQUIRE(
				render::RequestResourceImage(renderer, {token, pipelineName, core::Name("mirror-export"), 0})
			);
			CHECK(renderer.Render(std::span(&view, 1), overlay, nullptr, false).SurfacePasses > 0);
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
			std::optional<render::ResourceImage> image;
			while (!image && std::chrono::steady_clock::now() < deadline) {
				image = render::TakeResourceImage(renderer, token);
				if (!image) SDL_Delay(1);
			}
			REQUIRE(image.has_value());
			REQUIRE(image->Status == render::ResourceImageStatus::Ok);
			REQUIRE(image->Pixels.size() == size_t(image->Width) * image->Height * 8);
			return std::move(*image);
		};
		for (const float ambient : {2.0f, 0.25f}) {
			view.Lighting.Ambient = {ambient, ambient, ambient};
			view.Lighting.OutdoorAmbient = view.Lighting.Ambient;
			const render::ResourceImage image = capture();
			// RGBA16F preserves the declared magnitude within one half-float step.
			// A lighting-only edit must invalidate the retained capture without changed geometry.
			if (ambient > 1.0f) CHECK(HalfChannel(image.Pixels, 0) > 1.0f);
			CHECK(MatchesHalfPixels(image.Pixels, {ambient, 0.0f, 0.0f, 1.0f}));
			CHECK(renderer.Render(std::span(&view, 1), overlay, nullptr, false).SurfacePasses == 0);
		}

		// Green over the half of the wall right of the middle: the mirror shows the
		// paint lit like the wall, on that half and nowhere else.
		effects::DecalFrame decals;
		effects::DecalInstance &paint = decals.Instances.emplace_back();
		paint.Frame = core::CFrame({100, 0, 2});
		paint.HalfExtent = {100, 100, 1};
		paint.Colour = {0, 1, 0};
		decals.Revision = 1;
		view.Decals = &decals;
		const render::ResourceImage painted = capture();
		const auto channel = [&](uint32_t x, size_t which) {
			return HalfChannel(
				painted.Pixels, (size_t(painted.Height / 2) * painted.Width + x) * 8 + which * 2
			);
		};
		const uint32_t left = painted.Width / 8, right = painted.Width - 1 - left;
		const bool greenLeft = channel(left, 1) > channel(left, 0);
		const uint32_t green = greenLeft ? left : right, red = greenLeft ? right : left;
		CHECK(channel(green, 0) < 0.01f);
		CHECK(channel(green, 1) > 0.2f);
		CHECK(channel(green, 1) < 0.3f);
		CHECK(channel(red, 0) > 0.2f);
		CHECK(channel(red, 1) < 0.01f);

		// Unchanged paint keeps the picture, and changed paint draws it again.
		CHECK(renderer.Render(std::span(&view, 1), overlay, nullptr, false).SurfacePasses == 0);
		decals.Instances.clear();
		++decals.Revision;
		CHECK(MatchesHalfPixels(capture().Pixels, {0.25f, 0.0f, 0.0f, 1.0f}));

		// A mesh particle in front of the same half is lit as the wall is too.
		assets::MeshData slab = assets::MakeBuiltin(assets::BuiltinMesh::Cube);
		for (auto &vertex : slab.Vertices)
			vertex.Position[2] *= 0.001f;
		const core::Name slabName("mirror.slab");
		REQUIRE(renderer.AddMesh(slabName, slab));
		ecs::Store store("mirror-mesh-particle");
		effects::RegisterEffectClasses();
		effects::InstallParticles(store, 64, 64);
		store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;
		scene::PartDesc place;
		place.Simulated = false;
		place.Size = {0.001f, 0.001f, 0.001f};
		place.Frame.Position = {30, 0, 1.5f};
		const ecs::Entity emitter = store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter")));
		REQUIRE(store.SetParent(emitter, scene::MakePart(store, place)));
		auto &settings = *store.GetMutable<effects::ParticleEmitter>(emitter);
		settings.Rate = 0;
		settings.Lifetime = core::NumberRange{1000, 1000};
		settings.Speed = core::NumberRange{0, 0};
		settings.Size = core::NumberSequence{60};
		settings.Colour = core::ColorSequence{core::Color3{0, 1, 0}};
		effects::ParticleMesh solid;
		solid.Mesh = slabName;
		solid.SpinAxis = {0, 1, 0};
		solid.Roughness = 1;
		store.Set(emitter, solid);
		scene::ResolveAttachments(store);
		effects::RefreshEmitters(store);
		REQUIRE(effects::EmitParticles(store, emitter, 1));
		effects::RefreshEmitters(store);
		(void)effects::StepParticles(store, 1.0f / 60.0f);
		render::ParticleFrame particles;
		render::CollectParticleBatches(store, particles);
		view.Particles = particles.Batches;
		view.ParticleRevision = particles.Revision;
		view.ParticleLayoutRevision = particles.LayoutRevision;
		view.ParticleResidentRevision = particles.ResidentRevision;
		view.ParticleBlocks = particles.BlockCount;
		view.ParticlePool = particles.Pool;
		view.ParticleDelta = 1.0f / 60.0f;
		(void)renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		const render::ResourceImage solidPicture = capture();
		const auto shown = [&](uint32_t x, size_t which) {
			return HalfChannel(
				solidPicture.Pixels,
				(size_t(solidPicture.Height / 2) * solidPicture.Width + x) * 8 + which * 2
			);
		};
		CHECK(shown(green, 0) < 0.02f);
		CHECK(shown(green, 1) > 0.15f);
		CHECK(shown(green, 1) < 0.3f);
		CHECK(shown(red, 0) > 0.2f);
		CHECK(shown(red, 1) < 0.01f);
	}
}

TEST_CASE(
	"a view with many mirrors builds and resizes its surfaces a bounded number per frame",
	"[render][gpu][mirror-fixture]"
) {
	// Every surface texture SDL creates is a submitted command buffer, so a
	// view sizes its mirror slots over several frames, both when they are
	// first built and when the view's target shrinks.
	using namespace engine;
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	auto &renderer = fixture.Render;
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(
		graph::Build(graph::DefaultWorldHdrDocument(), pipeline, offender) ==
		graph::PipelineDocumentStatus::Ok
	);
	const core::Name pipelineName("mirror.many");
	REQUIRE(renderer.SetPipeline(pipelineName, pipeline));

	constexpr int SIDE = 8;
	std::vector<render::SurfaceView> surfaces;
	for (int row = 0; row < SIDE; ++row) {
		for (int column = 0; column < SIDE; ++column) {
			scene::SurfacePane pane;
			pane.Centre = {(column - SIDE / 2 + .5f) * .5f, (row - SIDE / 2 + .5f) * .5f, -4};
			pane.Normal = {0, 0, 1};
			pane.First = {.2f, 0, 0};
			pane.Second = {0, .2f, 0};
			const auto eye = scene::ReflectCamera(pane, {}, {});
			REQUIRE(eye.Renders);
			render::SurfaceView &surface = surfaces.emplace_back();
			surface.Index = static_cast<int16_t>(surfaces.size() - 1);
			surface.Frame = eye.Frame;
			surface.Projection = scene::SurfaceProjection(eye.Lens, eye.Frame);
			surface.PaneCentre = pane.Centre;
			surface.PaneNormal = pane.Normal;
			surface.PaneFirst = pane.First;
			surface.PaneSecond = pane.Second;
			surface.Width = 64;
			surface.Height = 64;
		}
	}
	renderer.SetSurfaceLimit(static_cast<uint32_t>(surfaces.size()));
	render::SceneTarget target{256, 256};
	render::View view;
	view.Pipeline = pipelineName;
	view.Target = &target;
	view.Surfaces = surfaces;
	render::OverlayImage overlay;

	// Each phase sizes every slot once, never more than the cap in a frame.
	const auto settle = [&]() {
		uint32_t total = 0;
		uint32_t frames = 0;
		for (int frame = 0; frame < 16; ++frame) {
			const render::FrameResult result = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
			REQUIRE(result.SurfaceAllocations <= render::MAX_SURFACE_ALLOCATIONS_PER_FRAME);
			total += result.SurfaceAllocations;
			frames += result.SurfaceAllocations > 0 ? 1 : 0;
		}
		CHECK(total == surfaces.size());
		CHECK(frames == surfaces.size() / render::MAX_SURFACE_ALLOCATIONS_PER_FRAME);
	};
	settle();
	target = {64, 64};
	settle();
}
