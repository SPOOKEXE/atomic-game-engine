// Transparent layers, peeled glass, oblique floor canvases and copied portal
// layers around the current body.
#include "ResourceImageFixture.hpp"
#include "resources/ResourceImageQueue.hpp"

#include <engine/render/portal/PortalImageQueue.hpp>

#include <SDL3/SDL_gpu.h>

TEST_SUITE_ID("engine.render.resourceimagetransparency")

TEST_CASE(
	"ordered transparent layers preserve opaque body depth",
	"[render][gpu][resourceimage][transparent-depth-compose][.]"
) {
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	auto &renderer = fixture.Render;
	InstallImageCapture(renderer, "lit", true);
	graph::PipelineDocument document;
	const auto opaqueDocument = graph::FlatDocument(graph::DefaultPortalBodyDocument());
	for (const auto &edit : opaqueDocument.Edits()) {
		document.Record(edit);
		if (edit.Kind == graph::EditKind::AddNode && edit.Name == core::Name("body-compose"))
			document.Record(
				{.Kind = graph::EditKind::Set, .Key = core::Name("mode"), .Value = "transparent"}
			);
	}
	graph::RenderGraph graph;
	core::Name offender;
	REQUIRE(graph::Build(document, graph, offender) == graph::PipelineDocumentStatus::Ok);
	const core::Name composition("transparent-depth-compose");
	REQUIRE(renderer.SetPipeline(composition, graph));
	assets::TextureData texture;
	texture.Width = texture.Height = 1;
	texture.Format = assets::TextureFormat::RGBA8;
	texture.Pixels.assign(4, std::byte{255});
	const core::Name emission("layer-emission"), mask("layer-alpha");
	REQUIRE(renderer.AddTexture(emission, texture));
	// Request ids keep rising across passes, as a live portal's would.
	uint64_t requestId = 0;
	for (const uint8_t opacity : {uint8_t{0}, uint8_t{128}, uint8_t{255}}) {
		texture.Pixels[3] = std::byte{opacity};
		REQUIRE(renderer.AddTexture(mask, texture));
		render::SceneTarget target{33, 33};
		render::View view;
		view.Target = &target;
		view.WorldName = core::Name("layer-world");
		view.OverrideLighting = true;
		view.Lighting.Ambient = {};
		view.Lighting.OutdoorAmbient = {};
		view.Lighting.Direct = {};
		scene::DrawInstance layer;
		layer.Source = 1;
		layer.HalfExtent = {.5f, .5f, .5f};
		layer.CastShadow = false;
		layer.Tint = {};
		layer.Texture = mask;
		layer.Alpha = scene::AlphaMode::Transparency;
		layer.AlphaCutoff = 0;
		layer.EmissiveMap = emission;
		view.Instances = std::span(&layer, 1);
		const auto capture = [&](core::Name pipeline, core::Name node) {
			view.Pipeline = pipeline;
			const auto token = render::QueueResourceImage(renderer, pipeline, node);
			REQUIRE(token != 0);
			render::OverlayImage overlay;
			REQUIRE(renderer.Render(std::span(&view, 1), overlay, nullptr, false).Ran(node));
			return AwaitImage(renderer, token);
		};
		const auto colourAt = [](const render::ResourceImage &image, size_t pixel) {
			core::ByteReader reader(std::span(image.Pixels).subspan(pixel * 8, 8));
			const auto rg = glm::unpackHalf2x16(reader.ReadUInt32());
			return glm::vec4(rg, glm::unpackHalf2x16(reader.ReadUInt32()));
		};
		const auto depthAt = [](const render::ResourceImage &image, size_t pixel) {
			core::ByteReader reader(std::span(image.Depth).subspan(pixel * 4, 4));
			return reader.ReadFloat();
		};
		for (const float opaqueDepth : {0.f, 2.f, 2.5f, 5.f}) {
			for (const float backgroundOpacity :
				 opaqueDepth == 0 ? std::vector{0.f, 1.f} : std::vector{1.f}) {
				CAPTURE(opaqueDepth, opacity, backgroundOpacity);
				render::ResourceImage background;
				background.Width = background.Height = 33;
				background.RowStride = 33 * 8;
				core::ByteWriter pixels, depths;
				for (size_t pixel = 0; pixel < 33 * 33; ++pixel) {
					pixels.WriteUInt32(glm::packHalf2x16({0, 0}));
					pixels.WriteUInt32(glm::packHalf2x16({2 * backgroundOpacity, backgroundOpacity}));
					depths.WriteFloat(opaqueDepth);
				}
				background.Pixels.assign(pixels.Bytes().begin(), pixels.Bytes().end());
				background.Depth.assign(depths.Bytes().begin(), depths.Bytes().end());
				render::PortalImageBinding binding;
				binding.WorldName = view.WorldName;
				binding.Portal = core::Name("layer-background");
				binding.Expected.PortalKey = "layer-background";
				binding.ExpectedScope = render::PortalImageScope::OpaqueLighting;
				binding.ExpectedProjection = render::PortalImageProjection::Eye;
				view.EyeImageKey = binding.Portal;
				// Two layers are applied back to front over a body, a far wall or empty depth.
				for (int index = 0; index < 2; ++index) {
					layer.Frame.Position = {0, 0, index == 0 ? -4.f : -3.f};
					layer.EmissiveTint = index == 0 ? core::Color3{0, 4, 0} : core::Color3{4, 0, 0};
					const auto foreground =
						capture(core::Name("image-export-pipeline"), core::Name("image-export"));
					const auto centre = colourAt(foreground, 16 * 33 + 16);
					REQUIRE(std::abs(centre.a - float(opacity) / 255) < .001f);
					render::PortalImageReply reply;
					binding.Expected.RequestId = ++requestId;
					reply.Key = binding.Expected;
					reply.Scope = binding.ExpectedScope;
					reply.Status = render::PortalImageStatus::Ok;
					reply.Width = background.Width;
					reply.Height = background.Height;
					reply.RowStride = background.RowStride;
					reply.Pixels = background.Pixels;
					reply.Depth = background.Depth;
					reply.PixelHash = assets::Hasher::Of(reply.Pixels);
					reply.DepthHash = assets::Hasher::Of(reply.Depth);
					view.EyeImage = render::QueuePortalImage(renderer, binding, std::move(reply));
					REQUIRE(view.EyeImage != 0);
					auto composed = capture(composition, core::Name("export"));
					std::vector<glm::vec4> expectedPixels(33 * 33), actualPixels(33 * 33);
					for (size_t pixel = 0; pixel < 33 * 33; ++pixel) {
						const auto front = colourAt(foreground, pixel), back = colourAt(background, pixel);
						const float distance = depthAt(foreground, pixel);
						// The independent PBR capture clears depth to the far plane;
						// the compositing graph exports that empty sample as zero.
						const bool visible = distance > 0 && distance < view.Camera.FarPlane &&
											 (opaqueDepth == 0 || distance < opaqueDepth);
						const float alpha = visible ? front.a : 0;
						const glm::vec4 expected(
							glm::vec3(front) * alpha + glm::vec3(back) * (1 - alpha),
							alpha + back.a * (1 - alpha)
						);
						const auto actual = colourAt(composed, pixel);
						expectedPixels[pixel] = expected;
						actualPixels[pixel] = actual;
						for (int channel = 0; channel < 4; ++channel)
							CHECK(std::abs(actual[channel] - expected[channel]) < .004f);
						CHECK(depthAt(composed, pixel) == opaqueDepth);
					}
					if (const char *output = std::getenv("MONO_RENDER_PREVIEW_DIR");
						output && opacity == 128 && index == 1 && backgroundOpacity == 1) {
						const auto directory = std::filesystem::path(output);
						std::filesystem::create_directories(directory);
						const auto stem = "transparent-depth-" + std::to_string(opaqueDepth);
						for (const bool expected : {true, false}) {
							const auto &samples = expected ? expectedPixels : actualPixels;
							const render::test::ImageView preview{
								33,
								33,
								render::test::ImageFormat::Rgba32Float,
								std::as_bytes(std::span(samples)),
								0
							};
							render::test::WriteImagePreview(
								directory / (stem + (expected ? "-expected.ppm" : "-actual.ppm")), preview
							);
						}
					}
					background = std::move(composed);
				}
				REQUIRE(render::DropPortalImage(renderer, view.EyeImage));
			}
		}
	}
}

TEST_CASE(
	"transparent parts draw the same behind a world interface",
	"[render][gpu][resourceimage][transparent-interface][.]"
) {
	// Leaves its own transform on the pass, as a drawn `BillboardGui` does.
	struct WorldInterface final : render::FrameOverlayHook {
		int Recorded = 0;
		bool Prepare(void *) override {
			return true;
		}
		bool AffectsScene() const override {
			return true;
		}
		uint32_t
		RecordWorld(const render::WorldInterfaceCapture &capture, bool, render::WorldColourTarget) override {
			const std::array<glm::mat4, 3> transforms{};
			SDL_PushGPUVertexUniformData(
				static_cast<SDL_GPUCommandBuffer *>(capture.Command), 0, transforms.data(), sizeof(transforms)
			);
			Recorded++;
			return 0;
		}
		void Record(void *, void *) override {}
	} interface;

	render::test::FixtureDevice fixture;
	fixture.Initialise();
	auto &renderer = fixture.Render;
	InstallImageCapture(renderer, "wormholed");
	render::SceneTarget target{33, 33};
	render::View view;
	view.Pipeline = core::Name("image-export-pipeline");
	view.WorldName = core::Name("pane-world");
	view.Target = &target;
	scene::DrawInstance pane;
	pane.Source = 1;
	pane.Frame.Position = {0, 0, -4};
	pane.HalfExtent = {.5f, .5f, .5f};
	pane.Tint = {1, 0, 0};
	pane.Transparency = .5f;
	view.Instances = std::span(&pane, 1);
	const auto capture = [&](render::FrameOverlayHook *hook) {
		const core::Name node("image-export");
		const auto token = render::QueueResourceImage(renderer, view.Pipeline, node);
		REQUIRE(token != 0);
		render::OverlayImage overlay;
		REQUIRE(renderer.Render(std::span(&view, 1), overlay, hook, false).Ran(node));
		return AwaitImage(renderer, token).Pixels;
	};
	const auto plain = capture(nullptr);
	const auto behindInterface = capture(&interface);
	CHECK(interface.Recorded > 0);
	CHECK(plain == behindInterface);
	view.Instances = {};
	CHECK(plain != capture(nullptr));
}

TEST_CASE(
	"peeled glass layers match direct transparent drawing and expose overflow",
	"[render][gpu][resourceimage][transparent-layer][.]"
) {
	using namespace graph;
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	auto &renderer = fixture.Render;
	PipelineDocument document;
	const auto worldDocument = FlatDocument(DefaultWorldHdrDocument());
	for (const auto &edit : worldDocument.Edits()) {
		if (edit.Kind == EditKind::AddNode && edit.Name == core::Name("present")) break;
		document.Record(edit);
	}
	const auto resource =
		[&](const std::string &name, ResourceFormat format, ResourceKind kind = ResourceKind::Colour) {
			document.Record(
				{.Kind = EditKind::AddResource, .Name = core::Name(name), .Resource = kind, .Format = format}
			);
		};
	const auto node = [&](const std::string &name, const char *kind, NodeScope scope = NodeScope::View) {
		document.Record(
			{.Kind = EditKind::AddNode,
			 .Name = core::Name(name),
			 .NodeKind = core::Name(kind),
			 .Scope = scope}
		);
	};
	const auto edge = [&](EditKind kind, const std::string &name, const char *port) {
		document.Record({.Kind = kind, .Target = core::Name(name), .Key = core::Name(port)});
	};
	for (int layer = 0; layer < 3; ++layer) {
		const auto name = "glass-" + std::to_string(layer);
		resource(name, ResourceFormat::RGBA16F);
		resource(name + "-depth", ResourceFormat::R32F);
		resource(name + "-z", ResourceFormat::D32F, ResourceKind::Depth);
		node(name, "transparent-layer");
		edge(EditKind::Reads, "depth", "opaque-z");
		if (layer > 0) edge(EditKind::Reads, "glass-" + std::to_string(layer - 1) + "-z", "previous-z");
		edge(EditKind::Reads, "ordered-entities", "entities");
		edge(EditKind::Reads, "view-instances", "instances");
		edge(EditKind::Reads, "shadow", "shadow");
		edge(EditKind::Writes, name, "colour");
		edge(EditKind::Writes, name + "-depth", "depth");
		edge(EditKind::Writes, name + "-z", "z");
	}
	for (int layer = 1; layer >= 0; --layer) {
		const auto name = "compose-" + std::to_string(layer);
		resource(name, ResourceFormat::RGBA16F);
		resource(name + "-depth", ResourceFormat::R32F);
		node(name, "depth-compose");
		document.Record({.Kind = EditKind::Set, .Key = core::Name("mode"), .Value = "premultiplied"});
		edge(EditKind::Reads, "glass-" + std::to_string(layer), "foreground");
		edge(EditKind::Reads, "glass-" + std::to_string(layer) + "-depth", "foreground-depth");
		edge(EditKind::Reads, layer == 1 ? "mirrored" : "compose-1", "background");
		edge(EditKind::Reads, layer == 1 ? "linear-depth" : "compose-1-depth", "background-depth");
		edge(EditKind::Writes, name, "colour");
		edge(EditKind::Writes, name + "-depth", "depth");
	}
	for (int layer = 0; layer < 3; ++layer) {
		const auto name = "glass-" + std::to_string(layer);
		node(name + "-export", "capture", NodeScope::Frame);
		edge(EditKind::Reads, name, "source");
		edge(EditKind::Reads, name + "-depth", "depth");
	}
	for (const bool direct : {true, false}) {
		node(direct ? "direct-export" : "composed-export", "capture", NodeScope::Frame);
		edge(EditKind::Reads, direct ? "display" : "compose-0", "source");
	}
	node("room-export", "capture", NodeScope::Frame);
	edge(EditKind::Reads, "lit", "source");
	edge(EditKind::Reads, "linear-depth", "depth");
	node("native-lens-export", "capture", NodeScope::Frame);
	edge(EditKind::Reads, "lens-b", "source");
	edge(EditKind::Reads, "linear-depth", "depth");
	RenderGraph graph;
	core::Name offender;
	REQUIRE(Build(document, graph, offender) == PipelineDocumentStatus::Ok);
	const core::Name pipeline("glass-peeling");
	REQUIRE(renderer.SetPipeline(pipeline, graph));
	assets::MeshData plane;
	plane.Vertices = {
		{{-1, -1, 0}, {0, 0, 1}, {0, 1}},
		{{1, -1, 0}, {0, 0, 1}, {1, 1}},
		{{1, 1, 0}, {0, 0, 1}, {1, 0}},
		{{-1, 1, 0}, {0, 0, 1}, {0, 0}}
	};
	plane.Indices = {0, 1, 2, 0, 2, 3};
	plane.ComputeBounds();
	const core::Name mesh("glass-plane"), emission("glass-white");
	REQUIRE(renderer.AddMesh(mesh, plane));
	assets::TextureData white;
	white.Width = white.Height = 1;
	white.Format = assets::TextureFormat::RGBA8;
	white.Pixels.assign(4, std::byte{255});
	REQUIRE(renderer.AddTexture(emission, white));
	for (const int scenario : {0, 1, 2, 3, 4, 5}) {
		for (const bool rotated : {false, true}) {
			for (const bool offsetCoplanar : scenario == 3 ? std::vector{false, true} : std::vector{false}) {
				CAPTURE(scenario, rotated, offsetCoplanar);
				INFO(
					(scenario == 5 ? "intersecting panes: centre=(0,0,-3), half extent=(1,1), red yaw=+.35, "
									 "green yaw=-.35 radians"
								   : "parallel panes")
				);
				std::vector<scene::DrawInstance> rows;
				for (int index = 0; index < (scenario == 2 ? 3 : 2); ++index) {
					scene::DrawInstance row;
					row.Source = index + 1;
					row.Mesh = mesh;
					row.HalfExtent = {1, 1, 1};
					row.Frame.Position = {0, 0, -3.f - index};
					row.Transparency = .5f;
					row.CastShadow = false;
					row.Tint = {};
					row.EmissiveMap = emission;
					row.EmissiveStrength = 4;
					row.EmissiveTint = index == 0	? core::Color3{1, 0, 0}
									   : index == 1 ? core::Color3{0, 1, 0}
													: core::Color3{0, 0, 1};
					rows.push_back(row);
				}
				if (scenario == 3) {
					rows.back().Frame.Position.Z = -3;
					if (offsetCoplanar) {
						rows.back().Frame.Position.X = .25f;
						rows.back().Frame.Position.Y = .125f;
					}
				}
				if (scenario == 5) {
					INFO(
						"intersecting panes: centre=(0,0,-3), half extent=(1,1), red yaw=+.35, green "
						"yaw=-.35 radians"
					);
					rows[0].Frame = core::CFrame(core::Vector3{0, 0, -3}) * core::CFrame::Angles(0, .35f, 0);
					rows[1].Frame = core::CFrame(core::Vector3{0, 0, -3}) * core::CFrame::Angles(0, -.35f, 0);
				}
				if (scenario == 1 || scenario == 4) {
					auto body = rows.front();
					body.Source = 9;
					body.Frame.Position.Z = scenario == 4 ? -3.f : -3.5f;
					body.Transparency = 0;
					body.EmissiveTint = {0, 0, 1};
					rows.push_back(body);
				}
				render::SceneTarget target{33, 33};
				render::View view;
				view.Pipeline = pipeline;
				view.WorldName = core::Name("glass-world");
				view.Target = &target;
				if (rotated) {
					view.CameraFrame =
						core::CFrame(core::Vector3{7, 2, 3}) * core::CFrame::Angles(-.2f, .37f, .1f);
					for (auto &row : rows)
						row.Frame = view.CameraFrame * row.Frame;
				}
				view.Instances = rows;
				view.OverrideLighting = true;
				view.Lighting.Ambient = {};
				view.Lighting.OutdoorAmbient = {};
				view.Lighting.Direct = {};
				const std::array<uint64_t, 4> tokens{100, 101, 102, 103};
				std::array<render::ResourceImageRequest, 4> requests;
				for (size_t layer = 0; layer < 3; ++layer)
					requests[layer] = {
						tokens[layer], pipeline, core::Name("glass-" + std::to_string(layer) + "-export")
					};
				requests[3] = {tokens[3], pipeline, core::Name("direct-export")};
				REQUIRE(render::RequestResourceImages(renderer, requests));
				CHECK_FALSE(render::TakeResourceImages(renderer, tokens));
				render::OverlayImage overlay;
				REQUIRE(
					renderer.Render(std::span(&view, 1), overlay, nullptr, false).Ran(core::Name("glass-2"))
				);
				const auto captured = AwaitImageGroup(renderer, tokens);
				REQUIRE(captured.front().CaptureFrame != 0);
				for (const auto &image : captured)
					CHECK(image.CaptureFrame == captured.front().CaptureFrame);
				std::array<float, 3> centreDepths;
				for (size_t layer = 0; layer < 3; ++layer) {
					core::ByteReader depth(std::span(captured[layer].Depth).subspan((16 * 33 + 16) * 4, 4));
					centreDepths[layer] = depth.ReadFloat();
				}
				const float alpha = 128.f / 255;
				float transmittance = 1;
				for (size_t layer = 0; layer < 3; ++layer) {
					const float expected = scenario == 4								  ? 0.f
										   : layer == 0									  ? 3.f
										   : layer == 1 && scenario != 1 && scenario != 3 ? 4.f
										   : layer == 2 && scenario == 2				  ? 5.f
																						  : 0.f;
					if (((scenario == 3 && offsetCoplanar) || scenario == 5) && layer == 1) {
						// Coplanar faces and the intersection centre can round to adjacent depths.
						// They may occupy two groups, but neither colour nor opacity may disappear.
						CHECK((centreDepths[layer] == 0 || std::abs(centreDepths[layer] - 3) < .001f));
					} else
						CHECK(std::abs(centreDepths[layer] - expected) < .001f);
					core::ByteReader colour(std::span(captured[layer].Pixels).subspan((16 * 33 + 16) * 8, 8));
					const auto rg = glm::unpackHalf2x16(colour.ReadUInt32());
					const auto ba = glm::unpackHalf2x16(colour.ReadUInt32());
					transmittance *= 1 - ba.y;
					if (centreDepths[layer] != 0) {
						const float expectedAlpha =
							(scenario == 3 || scenario == 5) && layer == 0 && centreDepths[1] == 0
								? 1 - (1 - alpha) * (1 - alpha)
								: alpha;
						CHECK(std::abs(ba.y - expectedAlpha) < .001f);
						CHECK(
							((scenario == 3 || scenario == 5) ? std::max(rg.x, rg.y)
							 : layer == 0					  ? rg.x
							 : layer == 1					  ? rg.y
															  : ba.x) > 1.9f
						);
					} else {
						CHECK(rg == glm::vec2(0));
						CHECK(ba == glm::vec2(0));
					}
				}
				if (scenario == 5) {
					// Samples straddle the intersection, with a physical depth separation
					// well above float rounding. The nearest retained colour must reverse.
					for (const uint32_t x : {14u, 18u}) {
						CAPTURE(x);
						const size_t pixel = 16 * 33 + x;
						core::ByteReader nearest(std::span(captured[0].Pixels).subspan(pixel * 8, 8));
						const auto redGreen = glm::unpackHalf2x16(nearest.ReadUInt32());
						CHECK((x < 16 ? redGreen.x : redGreen.y) > 1.9f);
						CHECK((x < 16 ? redGreen.y : redGreen.x) == 0);
						core::ByteReader front(std::span(captured[0].Depth).subspan(pixel * 4, 4));
						core::ByteReader back(std::span(captured[1].Depth).subspan(pixel * 4, 4));
						const float nearDepth = front.ReadFloat(), farDepth = back.ReadFloat();
						CHECK(nearDepth < 2.95f);
						CHECK(farDepth > 3.05f);
						core::ByteReader overflow(std::span(captured[2].Depth).subspan(pixel * 4, 4));
						CHECK(overflow.ReadFloat() == 0);
					}
				}
				const int visiblePanes = scenario == 4 ? 0 : scenario == 1 ? 1 : scenario == 2 ? 3 : 2;
				CHECK(std::abs((1 - transmittance) - (1 - std::pow(1 - alpha, visiblePanes))) < .001f);
				if (scenario != 2) {
					const auto token =
						render::QueueResourceImage(renderer, pipeline, core::Name("composed-export"));
					REQUIRE(token != 0);
					REQUIRE(renderer.Render(std::span(&view, 1), overlay, nullptr, false)
								.Ran(core::Name("compose-0")));
					const auto composed = AwaitImage(renderer, token);
					core::ByteReader expected(captured[3].Pixels), actual(composed.Pixels);
					std::vector<float> directPixels, composedPixels;
					const bool perPixelOrder = scenario == 5 || (scenario == 3 && rotated && offsetCoplanar);
					size_t reorderedPixels = 0;
					while (!expected.AtEnd()) {
						const auto directRedGreen = glm::unpackHalf2x16(expected.ReadUInt32());
						const auto directBlueAlpha = glm::unpackHalf2x16(expected.ReadUInt32());
						const auto layeredRedGreen = glm::unpackHalf2x16(actual.ReadUInt32());
						const auto layeredBlueAlpha = glm::unpackHalf2x16(actual.ReadUInt32());
						directPixels.insert(
							directPixels.end(),
							{directRedGreen.x, directRedGreen.y, directBlueAlpha.x, directBlueAlpha.y}
						);
						composedPixels.insert(
							composedPixels.end(),
							{layeredRedGreen.x, layeredRedGreen.y, layeredBlueAlpha.x, layeredBlueAlpha.y}
						);
						if (perPixelOrder) {
							// Direct transparency has one object order. Intersecting and raster-drift
							// coplanar panes need per-pixel ordering, so compare the complete contributions
							// independent of which pane is in front at a pixel.
							CHECK(
								std::abs(
									std::min(directRedGreen.x, directRedGreen.y) -
									std::min(layeredRedGreen.x, layeredRedGreen.y)
								) < .004f
							);
							CHECK(
								std::abs(
									std::max(directRedGreen.x, directRedGreen.y) -
									std::max(layeredRedGreen.x, layeredRedGreen.y)
								) < .004f
							);
							if (std::abs(directRedGreen.x - layeredRedGreen.x) >= .004f ||
								std::abs(directRedGreen.y - layeredRedGreen.y) >= .004f)
								++reorderedPixels;
						} else {
							CHECK(std::abs(directRedGreen.x - layeredRedGreen.x) < .004f);
							CHECK(std::abs(directRedGreen.y - layeredRedGreen.y) < .004f);
						}
						CHECK(std::abs(directBlueAlpha.x - layeredBlueAlpha.x) < .004f);
						CHECK(std::abs(directBlueAlpha.y - layeredBlueAlpha.y) < .004f);
					}
					if (perPixelOrder) {
						// Panes that cross are in front of each other by turns. Coplanar ones drift
						// apart only where the device rounds their corners differently.
						if (scenario == 5) CHECK(reorderedPixels > 0);
						core::ByteReader overflow(captured[2].Depth);
						while (!overflow.AtEnd())
							CHECK(overflow.ReadFloat() == 0);
					}
					if (const char *output = std::getenv("MONO_RENDER_PREVIEW_DIR")) {
						const auto directory = std::filesystem::path(output);
						std::filesystem::create_directories(directory);
						const auto stem = "peeled-glass-" + std::to_string(scenario) +
										  (rotated ? "-rotated" : "-front") +
										  (offsetCoplanar ? "-offset" : "");
						for (const bool direct : {true, false}) {
							const auto &samples = direct ? directPixels : composedPixels;
							const render::test::ImageView preview{
								33,
								33,
								render::test::ImageFormat::Rgba32Float,
								std::as_bytes(std::span(samples)),
								0
							};
							render::test::WriteImagePreview(
								directory / (stem + (direct ? "-direct.ppm" : "-composed.ppm")), preview
							);
						}
					}
				}
				if (scenario == 0) {
					const auto savedView = view;
					render::PortalCaptureLighting captureLighting;
					std::array<render::SceneLight, render::MAX_PORTAL_CAPTURE_LIGHTS> captureLights{};
					REQUIRE(render::ResolvePortalCaptureLighting(captureLighting, view, captureLights));
					auto roomRows = rows;
					auto wall = rows.front();
					wall.Source = 20;
					wall.Frame = view.CameraFrame * core::CFrame(core::Vector3{0, 0, -6});
					wall.HalfExtent = {20, 20, 1};
					wall.Transparency = 0;
					wall.EmissiveTint = {0, 0, 1};
					wall.EmissiveStrength = 2;
					roomRows.push_back(wall);
					view.Instances = roomRows;
					view.Damage = {.Scene = true, .Objects = true, .Environment = true, .Portals = true};
					const std::array roomNodes{
						core::Name("room-export"), core::Name("glass-0-export"), core::Name("glass-1-export")
					};
					std::array<uint64_t, 3> roomTokens{};
					REQUIRE(
						render::QueueResourceImages(
							renderer,
							pipeline,
							roomNodes,
							view.Slot,
							render::ResourceImageDelivery::CopiedPixels,
							roomTokens
						)
					);
					REQUIRE(renderer.Render(std::span(&view, 1), overlay, nullptr, false)
								.Ran(core::Name("room-export")));
					auto roomImages = AwaitImageGroup(renderer, roomTokens);
					render::PortalImageLayerSet roomLayers;
					for (size_t layer = 0; layer < roomImages.size(); ++layer) {
						auto &reply = layer == 0 ? roomLayers.Opaque : roomLayers.Transparent.emplace_back();
						auto &image = roomImages[layer];
						REQUIRE(image.Status == render::ResourceImageStatus::Ok);
						CHECK(image.CaptureFrame == roomImages.front().CaptureFrame);
						reply.Key = {1, "native-glass-lens", 1, 1};
						reply.Scope = render::PortalImageScope::OpaqueLighting;
						reply.Status = render::PortalImageStatus::Ok;
						reply.CaptureTick = reply.ContentRevision = reply.LightingRevision = 1;
						reply.Width = image.Width;
						reply.Height = image.Height;
						reply.RowStride = image.RowStride;
						reply.Pixels = std::move(image.Pixels);
						reply.Depth = std::move(image.Depth);
						reply.PixelHash = assets::Hasher::Of(reply.Pixels);
						reply.DepthHash = assets::Hasher::Of(reply.Depth);
						reply.CaptureLighting = captureLighting;
					}
					render::PortalImageCapture accepted;
					accepted.Producer.World = "native-glass-lens-owner";
					accepted.Width = accepted.Height = 33;
					accepted.CaptureLighting = captureLighting;
					const auto rotation = view.CameraFrame.Rotation();
					accepted.Camera.Position = {
						view.CameraFrame.Position.X, view.CameraFrame.Position.Y, view.CameraFrame.Position.Z
					};
					accepted.Camera.Orientation = {rotation.x, rotation.y, rotation.z, rotation.w};
					const float near = view.Camera.NearPlane;
					const float half = near * std::tan(view.Camera.FieldOfViewRadians / 2);
					accepted.Camera.Frustum = {-half, half, -half, half, near, view.Camera.FarPlane};
					accepted.Binding.World = view.World;
					accepted.Binding.WorldName = view.WorldName;
					accepted.Binding.ViewSlot = view.Slot;
					accepted.Binding.Portal = core::Name("native-glass-lens");
					accepted.Binding.Expected = roomLayers.Opaque.Key;
					accepted.Binding.ExpectedScope = render::PortalImageScope::OpaqueLighting;
					accepted.Binding.ExpectedProjection = render::PortalImageProjection::Eye;
					accepted.Binding.Sampling =
						scene::ResolveCamera(view.CameraFrame, view.Camera, 1).ViewProjection;
					std::array<uint64_t, 3> roomHandles{};
					REQUIRE(
						render::QueuePortalImageLayerSet(
							renderer, accepted.Binding, std::move(roomLayers), roomHandles
						)
					);
					accepted.Image = roomHandles[0];
					accepted.TransparentImages = {roomHandles[1], roomHandles[2]};
					const auto uploadFence =
						render::QueueResourceImage(renderer, pipeline, core::Name("room-export"));
					REQUIRE(uploadFence != 0);
					renderer.Render(std::span(&view, 1), overlay, nullptr, false);
					REQUIRE(AwaitImage(renderer, uploadFence).Status == render::ResourceImageStatus::Ok);
					REQUIRE(render::PortalImageLayerSetReady(renderer, accepted.Image));

					const core::Name owner(accepted.Producer.World), shift("native-lens-shift"),
						turn("native-lens-turn");
					render::ShaderCompiler compiler;
					for (const auto shader : {shift, turn}) {
						const std::string source =
							std::string(R"glsl(#version 450
			layout(location=0) in vec2 uv;
			layout(location=0) out vec4 colour;
			layout(set=2,binding=0) uniform sampler2D sceneColour;
			layout(set=2,binding=1) uniform sampler2D sceneDepth;
			struct Lens {vec4 centre;vec4 x;vec4 y;vec4 z;vec4 spin;};
			layout(set=3,binding=0) uniform LensPass {
			 mat4 vp;mat4 inverseVp;vec4 target;vec4 eye;vec4 timeCount;Lens lenses[16];vec4 cameraDepth;
			} pass;
			void main(){ivec2 size=textureSize(sceneColour,0);ivec2 pixel=ivec2(gl_FragCoord.xy);
			)glsl") +
							(shader == shift ? "pixel.x=(pixel.x+int(pass.timeCount.x))%size.x;"
											 : "pixel=ivec2(pixel.y,size.x-1-pixel.x);") +
							"colour=texelFetch(sceneColour,pixel,0);}";
						const auto compiled = compiler.Compile(source, render::ShaderStage::Fragment);
						REQUIRE_FALSE(compiled.Failed);
						REQUIRE(renderer.AddLensShader(shader, compiled.SpirV, owner));
						accepted.Lenses.Programs.push_back(
							{.Hash = renderer.LensShaderHash(shader, owner), .SpirV = compiled.SpirV}
						);
					}
					accepted.Lenses.TimeSeconds = 3;
					for (const auto shader : {shift, turn, shift}) {
						render::PortalCaptureLens lens;
						lens.Position = accepted.Camera.Position;
						lens.Shader = shader.Text();
						lens.ProgramHash = renderer.LensShaderHash(shader, owner);
						lens.Radius = 100;
						lens.Strength = 1;
						accepted.Lenses.Entries.push_back(lens);
						view.Lighting.ShaderLenses[view.Lighting.ShaderLensCount++] = {
							.Frame = core::CFrame(view.CameraFrame.Position),
							.Shader = shader,
							.Radius = 100,
							.Strength = 1
						};
					}
					view.LensTimeSeconds = accepted.Lenses.TimeSeconds;
					view.LensContentOwner = owner;
					accepted.LensPrograms = render::RetainPortalLensPrograms(renderer, accepted.Lenses);
					REQUIRE(accepted.LensPrograms != 0);
					const auto retainedAgain = render::RetainPortalLensPrograms(renderer, accepted.Lenses);
					REQUIRE(retainedAgain == accepted.LensPrograms);
					render::ReleasePortalLensPrograms(renderer, retainedAgain);
					if (!rotated) {
						for (int invalidKind = 0; invalidKind < 4; ++invalidKind) {
							CAPTURE(invalidKind);
							auto invalid = accepted.Lenses;
							auto &program = invalid.Programs.front();
							const auto replacedHash = program.Hash;
							if (invalidKind == 0) {
								REQUIRE(program.SpirV.size() > 5);
								program.SpirV[5] = 0;
							} else {
								const auto source =
									invalidKind == 1
										? std::string("#version 450\nvoid main(){gl_Position=vec4(0,0,0,1);}")
										: std::string(
											  "#version 450\nlayout(location=0) out vec4 colour;\nlayout(set="
										  ) + (invalidKind == 2 ? "0,binding=0" : "2,binding=2") +
											  ") uniform sampler2D image;\nvoid "
											  "main(){colour=texture(image,vec2(.5));}";
								const auto module = compiler.Compile(
									source,
									invalidKind == 1 ? render::ShaderStage::Vertex
													 : render::ShaderStage::Fragment
								);
								REQUIRE_FALSE(module.Failed);
								program.SpirV = module.SpirV;
							}
							program.Hash = assets::Hasher::Of(std::as_bytes(std::span(program.SpirV)));
							for (auto &lens : invalid.Entries)
								if (lens.ProgramHash == replacedHash) lens.ProgramHash = program.Hash;
							REQUIRE(render::ValidPortalCaptureLenses(invalid));
							CHECK(render::RetainPortalLensPrograms(renderer, invalid) == 0);
							const auto retainedValid =
								render::RetainPortalLensPrograms(renderer, accepted.Lenses);
							REQUIRE(retainedValid == accepted.LensPrograms);
							render::ReleasePortalLensPrograms(renderer, retainedValid);
						}
					}
					const core::Name collidingOwner("portal.lens.programs/0");
					const auto collisionProgram = compiler.Compile(
						"#version 450\nlayout(location=0) out vec4 colour;\nvoid "
						"main(){colour=vec4(16,0,16,1);}",
						render::ShaderStage::Fragment
					);
					REQUIRE_FALSE(collisionProgram.Failed);
					const auto collisionHash =
						assets::Hasher::Of(std::as_bytes(std::span(collisionProgram.SpirV)));
					for (const auto shader : {shift, turn})
						REQUIRE(renderer.AddLensShader(shader, collisionProgram.SpirV, collidingOwner));
					render::ReleasePortalLensPrograms(renderer, accepted.LensPrograms);
					for (const auto shader : {shift, turn}) {
						CHECK(renderer.HasLensShader(shader, collidingOwner));
						CHECK(renderer.LensShaderHash(shader, collidingOwner) == collisionHash);
					}
					renderer.DropContentOwner(collidingOwner);
					REQUIRE(render::DropPortalImage(renderer, accepted.Image));
					view = savedView;
				}
				if (scenario == 0 && !rotated) {
					rows.front().Shader = core::Name("uncaptured-material");
					const core::Name unrelated("unrelated-glass-pipeline");
					REQUIRE(renderer.SetPipeline(unrelated, graph));
					const auto waiting =
						render::QueueResourceImage(renderer, unrelated, core::Name("glass-0-export"));
					REQUIRE(waiting != 0);
					const auto token =
						render::QueueResourceImage(renderer, pipeline, core::Name("glass-0-export"));
					REQUIRE(token != 0);
					CHECK_FALSE(renderer.Render(std::span(&view, 1), overlay, nullptr, false)
									.Ran(core::Name("glass-0")));
					CHECK(AwaitImage(renderer, token).Status == render::ResourceImageStatus::Failed);
					CHECK_FALSE(render::TakeResourceImage(renderer, waiting).has_value());
					rows.front().Shader = {};
					view.Pipeline = unrelated;
					REQUIRE(renderer.Render(std::span(&view, 1), overlay, nullptr, false)
								.Ran(core::Name("glass-0")));
					CHECK(AwaitImage(renderer, waiting).Status == render::ResourceImageStatus::Ok);
				}
			}
		}
	}
}

TEST_CASE(
	"oblique portal captures retain a depth-tested floor canvas",
	"[render][gpu][resourceimage][portal-floor-canvas][.]"
) {
	using namespace engine;
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	auto &renderer = fixture.Render;
	InstallImageCapture(renderer, "lens-b", true);
	gui::RegisterGuiClasses();
	ecs::Store world("floor-canvas-capture");
	const auto collector = world.CreateInstance(gui::GuiClass("SurfaceGui"), "FloorCanvas");
	gui::SpatialCanvas canvas;
	canvas.Size = {100, 100};
	canvas.Origin = {-50, .001f, -50};
	canvas.AxisX = {100, 0, 0};
	canvas.AxisY = {0, 0, 100};
	canvas.Normal = {0, 1, 0};
	world.Set(collector, canvas);
	gui::DrawCommand paint;
	paint.Collector = collector;
	paint.Spatial = true;
	paint.Bounds = {{0, 0}, {100, 100}};
	paint.Clip = paint.Bounds;
	paint.Tint = {0, 0, 1};
	gui::DrawList list;
	render::InterfacePass interface;
	REQUIRE(interface.Initialise(renderer.Backend().Device, renderer.Backend().ColourFormat));
	for (const bool authored : {false, true}) {
		CAPTURE(authored);
		if (authored) {
			render::ShaderCompiler compiler;
			const auto compiled = compiler.Compile(
				"#version 450\nlayout(location=0) out vec4 colour;\n"
				"void main(){colour=vec4(0,0,1,1);}",
				render::ShaderStage::Fragment
			);
			REQUIRE_FALSE(compiled.Failed);
			paint.Shader = core::Name("FloorBlue");
			REQUIRE(interface.AddShaderVariant(paint.Shader, compiled.SpirV));
		}
		list.Commands.assign(1, paint);
		interface.Submit(list, {128, 128}, {128, 128}, world);
		scene::DrawInstance floor;
		floor.Source = 1;
		floor.Frame.Position = {0, -1, 0};
		floor.HalfExtent = {50, 1, 50};
		render::SceneTarget target{128, 128};
		render::View view;
		view.Pipeline = core::Name("image-export-pipeline");
		view.World = 1;
		view.WorldName = core::Name("floor-canvas-capture");
		view.Target = &target;
		view.Instances = std::span(&floor, 1);
		for (const bool oblique : {false, true}) {
			CAPTURE(oblique);
			for (const int seamPose : {0, 1, 2}) {
				CAPTURE(seamPose);
				// The occluder pass below points the view at its own rows; each pose starts from the floor.
				view.Instances = std::span(&floor, 1);
				render::PortalCaptureCamera camera;
				camera.Position = {-1.3462248f, 3.9990549f, -3.1353846f};
				camera.Orientation = {0, .14647098f, 0, -.98921496f};
				camera.Frustum = {-.013879966f, .013879966f, -.013879966f, .013879966f, .019859195f, 500};
				if (oblique) camera.ClipPlane = {-8.7422777e-8f, 0, -1, -3.1552439f};
				// Retain capture poses from product frames that lost the floor near the seam.
				if (seamPose == 1) {
					camera.Position = {-2.0254967f, 4.0006418f, -3.0771480f};
					camera.Orientation = {0, .18787664f, 0, -.98219270f};
					camera.Frustum = {-.034231212f, .034231212f, -.034231212f, .034231212f, .048977375f, 500};
					if (oblique) camera.ClipPlane = {-8.7422777e-8f, 0, -1, -3.1261256f};
				}
				if (seamPose == 2) {
					camera.Position = {-1.9555125f, 4.0011396f, -3.1463609f};
					camera.Orientation = {0, .19474730f, 0, -.98085344f};
					camera.Frustum = {-.010044106f, .010044106f, -.010044106f, .010044106f, .014370918f, 500};
					if (oblique) camera.ClipPlane = {-8.7422777e-8f, 0, -1, -3.1607320f};
				}
				REQUIRE(
					render::ResolvePortalCaptureCamera(
						camera,
						oblique ? render::PortalImageProjection::Seam : render::PortalImageProjection::Eye,
						view
					)
				);
				render::OverlayImage overlay;
				const auto capture = [&](render::FrameOverlayHook *hook) {
					const auto token =
						render::QueueResourceImage(renderer, view.Pipeline, core::Name("image-export"));
					REQUIRE(token != 0);
					REQUIRE(renderer.Render(std::span(&view, 1), overlay, hook, false)
								.Ran(core::Name("image-export")));
					return AwaitImage(renderer, token);
				};
				const auto bare = capture(nullptr);
				const auto painted = capture(&interface);
				REQUIRE(interface.LastBatchCount() > 0);
				const auto pixel = [](const render::ResourceImage &image, uint32_t x, uint32_t y) {
					core::ByteReader bytes(
						std::span(image.Pixels).subspan(size_t(y) * image.RowStride + x * 8, 8)
					);
					const auto rg = glm::unpackHalf2x16(bytes.ReadUInt32());
					const auto ba = glm::unpackHalf2x16(bytes.ReadUInt32());
					return glm::vec4(rg.x, rg.y, ba.x, ba.y);
				};
				for (uint32_t x : {16u, 48u, 80u, 112u}) {
					const auto before = pixel(bare, x, 126), after = pixel(painted, x, 126);
					CAPTURE(x, before.r, before.g, before.b, after.r, after.g, after.b);
					REQUIRE(before.r > .1f);
					CHECK(after.b > .9f);
					CHECK(after.r < .01f);
					CHECK(after.g < .01f);
				}
				const auto matrices = view.Projection
										  ? scene::ResolveSurfaceCamera(view.CameraFrame, *view.Projection)
										  : scene::ResolveCamera(view.CameraFrame, view.Camera, 1);
				const glm::dmat4 projection(matrices.ViewProjection), inverse = glm::inverse(projection);
				const glm::dvec3 eye(
					view.CameraFrame.Position.X, view.CameraFrame.Position.Y, view.CameraFrame.Position.Z
				);
				for (const float top : {.011f, .3f}) {
					std::array occluded{floor, floor};
					occluded[1].Source = 2;
					occluded[1].Frame.Position.Y = top - .1f;
					occluded[1].HalfExtent.Y = .1f;
					occluded[1].Tint = {1, 0, 0};
					view.Instances = occluded;
					const auto blocker = capture(nullptr);
					const auto hidden = capture(&interface);
					for (uint32_t x : {16u, 48u, 80u, 112u}) {
						const auto visible = pixel(blocker, x, 126);
						core::ByteReader floorDepth(
							std::span(bare.Depth).subspan((126 * bare.Width + x) * 4, 4)
						);
						core::ByteReader blockerDepth(
							std::span(blocker.Depth).subspan((126 * blocker.Width + x) * 4, 4)
						);
						const float floorDistance = floorDepth.ReadFloat(),
									blockerDistance = blockerDepth.ReadFloat();
						const glm::dvec4 near =
							inverse * glm::dvec4(2 * (double(x) + .5) / 128 - 1, 1 - 2 * 126.5 / 128, 0, 1);
						const glm::dvec3 ray = glm::dvec3(near) / near.w - eye;
						const auto rawAt = [&](double height) {
							const glm::dvec3 position = eye + ray * ((height - eye.y) / ray.y);
							const glm::dvec4 clip = projection * glm::dvec4(position, 1);
							return clip.z / clip.w;
						};
						const double rawGap = rawAt(.001) - rawAt(top);
						CAPTURE(
							top, x, visible.r, visible.g, visible.b, floorDistance, blockerDistance, rawGap
						);
						REQUIRE(rawGap > 1.0 / 524288.0);
						REQUIRE(visible.r > visible.b * 2);
						REQUIRE(blockerDistance < floorDistance - .001f);
						const auto colour = pixel(hidden, x, 126);
						CAPTURE(colour.r, colour.g, colour.b);
						CHECK(colour.r > colour.b * 2);
					}
				}
			}
		}
	}
}
