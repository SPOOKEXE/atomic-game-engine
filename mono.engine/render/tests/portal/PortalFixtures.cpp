// A translated doorway must show the same rays as the destination unfolded
// into this room. The reference has no PortalView or renderer warp calculation.

#include "../RenderFixture.hpp"

#include <engine/assets/ContentHash.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/gui/ReferenceRaster.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/render/capture/SceneTextures.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/render/resources/ResourceImage.hpp>
#include <engine/render/resources/ResourceImageQueue.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/render/resources/ShaderLibrary.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/content/Materials.hpp>
#include <engine/scene/content/ShaderLens.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/generators/catch_generators.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/packing.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <sstream>
#include <string_view>
#include <utility>

TEST_SUITE_ID("engine.render.portalfixtures")
TEST_DEPENDS("engine.render.imagecomparison")
TEST_DEPENDS("engine.graph.pipelinedocument")

namespace {

	using namespace engine;
	using namespace engine::render::test;

	constexpr uint32_t WIDTH = 129;
	constexpr uint32_t HEIGHT = 97;
	constexpr float HALF_WIDTH = 1.7f;
	constexpr float HALF_HEIGHT = 1.4f;
	constexpr float DESTINATION_X = 100;

	assets::MeshData DoorwayPlane() {
		assets::MeshData mesh;
		mesh.Vertices = {
			{{-0.5f, -0.5f, 0}, {0, 0, 1}, {0, 1}},
			{{0.5f, -0.5f, 0}, {0, 0, 1}, {1, 1}},
			{{0.5f, 0.5f, 0}, {0, 0, 1}, {1, 0}},
			{{-0.5f, 0.5f, 0}, {0, 0, 1}, {0, 0}},
			{{-0.5f, -0.5f, 0}, {0, 0, -1}, {0, 1}},
			{{0.5f, -0.5f, 0}, {0, 0, -1}, {1, 1}},
			{{0.5f, 0.5f, 0}, {0, 0, -1}, {1, 0}},
			{{-0.5f, 0.5f, 0}, {0, 0, -1}, {0, 0}},
		};
		mesh.Indices = {0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6};
		mesh.ComputeBounds();
		return mesh;
	}

	scene::DrawInstance
	Plane(uint32_t source, core::Vector3 position, float halfWidth, float halfHeight, core::Color3 tint) {
		scene::DrawInstance instance;
		instance.Source = source;
		instance.Frame.Position = position;
		instance.HalfExtent = {halfWidth, halfHeight, 0.01f};
		instance.Tint = tint;
		instance.Mesh = core::Name("portal.fixture.plane");
		instance.Texture = core::Name("portal.fixture.white");
		instance.CastShadow = false;
		return instance;
	}

	graph::PipelineDocument InstallPortalFixture(
		render::Renderer &renderer,
		bool hdr = false,
		bool separateCaptures = false,
		bool flatMirrorFeedback = false
	) {
		const auto basis = hdr ? graph::DefaultWorldHdrDocument() : graph::DefaultPbrDocument();
		graph::PipelineDocument document;
		bool replacingCapture = false;
		for (const auto &edit : basis.Edits()) {
			if (edit.Kind == graph::EditKind::AddNode) {
				replacingCapture = separateCaptures && edit.NodeKind == core::Name("surface-capture");
				if (replacingCapture) {
					for (const char *kind : {"mirror-capture", "portal-capture"}) {
						document.Record(
							{.Kind = graph::EditKind::AddNode,
							 .Name = core::Name(kind),
							 .NodeKind = core::Name(kind),
							 .Scope = graph::NodeScope::View}
						);
						for (const auto &input :
							 {std::pair{"shadow", "shadow"},
							  std::pair{"ordered-entities", "entities"},
							  std::pair{"lod-instances", "instances"}})
							document.Record(
								{.Kind = graph::EditKind::Reads,
								 .Target = core::Name(input.first),
								 .Key = core::Name(input.second)}
							);
						if (core::Name(kind) == core::Name("mirror-capture")) {
							if (flatMirrorFeedback)
								document.Record(
									{.Kind = graph::EditKind::Set,
									 .Key = core::Name("feedback"),
									 .Value = "flat"}
								);
							document.Record(
								{.Kind = graph::EditKind::Reads,
								 .Target = core::Name("world-entities"),
								 .Key = core::Name("world-state")}
							);
							document.Record(
								{.Kind = graph::EditKind::Writes,
								 .Target = core::Name("mirror-views"),
								 .Key = core::Name("surface")}
							);
						} else {
							for (const auto &output :
								 {std::pair{"portal-image", "portal"}, std::pair{"portal-light", "light"}})
								document.Record(
									{.Kind = graph::EditKind::Writes,
									 .Target = core::Name(output.first),
									 .Key = core::Name(output.second)}
								);
						}
					}
				}
			}
			if (!replacingCapture) document.Record(edit);
		}
		const core::Name captureKind("portal-fixture-capture-boundary");
		graph::NodeKindSpec capture;
		capture.Kind = captureKind;
		capture.Scope = graph::NodeScope::Frame;
		capture.Queue = graph::ExecutionQueue::Cpu;
		capture.Category = graph::NodeCategory::Output;
		for (const auto resource : {"tonemapped", "portaled", "composed-image"}) {
			capture.Inputs.push_back({.Name = core::Name(resource), .Kind = graph::ResourceKind::Texture});
		}
		REQUIRE(graph::RegisterNodeKind(std::move(capture)));
		REQUIRE(renderer.InstallNodeHandler(captureKind, [](const graph::RunContext &) { return true; }));
		document.Record(
			{.Kind = graph::EditKind::AddNode,
			 .Name = captureKind,
			 .NodeKind = captureKind,
			 .Scope = graph::NodeScope::Frame}
		);
		for (const auto resource : {"tonemapped", "portaled", "composed-image"}) {
			document.Record(
				{.Kind = graph::EditKind::Reads, .Target = core::Name(resource), .Key = core::Name(resource)}
			);
		}
		graph::RenderGraph graph;
		core::Name offender;
		REQUIRE(graph::Build(document, graph, offender) == graph::PipelineDocumentStatus::Ok);
		REQUIRE(renderer.SetPipeline(core::Name("portal.fixture.pbr"), graph));
		REQUIRE(renderer.AddMesh(core::Name("portal.fixture.plane"), DoorwayPlane()));
		assets::TextureData white;
		white.Width = 1;
		white.Height = 1;
		white.Format = assets::TextureFormat::RGBA8;
		white.Pixels.assign(4, std::byte{255});
		REQUIRE(renderer.AddTexture(core::Name("portal.fixture.white"), white));
		renderer.SetPortalDepth(1);
		return document;
	}

	struct CameraSample {
		std::string Name;
		core::Vector3 Eye;
		core::Vector3 Aim{};
		float Roll = 0;
		size_t MinimumInterior = 51;
		size_t MinimumExterior = 101;
	};

	// Pixel-centre pinhole rays intersect the authored z=0 rectangle. The
	// fixed geometric guard excludes raster edges and the destination's colour
	// discontinuities, where filtering is implementation dependent. It never
	// inspects the actual image to decide which pixels count.
	void CheckOpening(
		render::Renderer &renderer,
		const CameraSample &sample,
		float ambient,
		const graph::PipelineDocument &document,
		const render::View &view,
		float destinationZ,
		const CapturedImage &before,
		const CapturedImage &unfolded,
		const CapturedImage &actual,
		std::span<const scene::DrawInstance> destination,
		std::span<const scene::DrawInstance> referenceInstances,
		size_t allowedMismatches = 0
	) {
		std::vector<uint32_t> expectedPixels(WIDTH * HEIGHT);
		std::vector<uint32_t> actualPixels(WIDTH * HEIGHT);
		size_t inside = 0;
		size_t outside = 0;
		size_t coloured = 0;
		const double tangent = std::tan(view.Camera.FieldOfViewRadians / 2.0);
		for (uint32_t y = 0; y < HEIGHT; y++) {
			for (uint32_t x = 0; x < WIDTH; x++) {
				const core::Vector3 local{
					static_cast<float>((2 * (x + 0.5) / WIDTH - 1) * tangent * WIDTH / HEIGHT),
					static_cast<float>((1 - 2 * (y + 0.5) / HEIGHT) * tangent),
					-1,
				};
				const auto ray = view.CameraFrame.VectorToWorldSpace(local);
				if (std::abs(ray.Z) < 1e-6f) {
					continue;
				}
				const float distance = -sample.Eye.Z / ray.Z;
				const auto aperture = sample.Eye + ray * distance;
				const bool inOpening =
					distance > 0 && std::abs(aperture.X) < HALF_WIDTH && std::abs(aperture.Y) < HALF_HEIGHT;
				if (distance > 0 && (std::abs(std::abs(aperture.X) - HALF_WIDTH) < 0.08f ||
									 std::abs(std::abs(aperture.Y) - HALF_HEIGHT) < 0.08f)) {
					continue;
				}
				if (inOpening) {
					const float farDistance = (destinationZ - sample.Eye.Z) / ray.Z;
					const auto far = sample.Eye + ray * farDistance;
					if (std::abs(far.X) < 0.15f || std::abs(far.X) > 19.0f || std::abs(far.Y) > 19.0f) {
						continue;
					}
					inside++;
				} else {
					outside++;
				}
				const auto &reference = inOpening ? unfolded : before;
				const auto *referencePixel = reference.Bytes.data() + y * reference.RowStrideBytes + x * 4;
				if (inOpening &&
					std::abs(
						std::to_integer<int>(referencePixel[0]) - std::to_integer<int>(referencePixel[2])
					) > 30) {
					coloured++;
				}
				const size_t pixel = static_cast<size_t>(y) * WIDTH + x;
				std::memcpy(
					&expectedPixels[pixel], reference.Bytes.data() + y * reference.RowStrideBytes + x * 4, 4
				);
				std::memcpy(&actualPixels[pixel], actual.Bytes.data() + y * actual.RowStrideBytes + x * 4, 4);
			}
		}
		INFO(sample.Name << " inside=" << inside << " outside=" << outside);
		REQUIRE(inside >= sample.MinimumInterior);
		REQUIRE(outside >= sample.MinimumExterior);
		REQUIRE(coloured >= sample.MinimumInterior);
		std::ostringstream inputs;
		inputs << "camera=" << sample.Name << " eye=" << sample.Eye.X << ',' << sample.Eye.Y << ','
			   << sample.Eye.Z << " ambient=" << ambient << " destination-x=" << DESTINATION_X
			   << " destination-z=" << destinationZ << " aperture=" << HALF_WIDTH << ',' << HALF_HEIGHT
			   << " inside=" << inside << " outside=" << outside << " seed=0 samples=1\n"
			   << "fov=" << view.Camera.FieldOfViewRadians << " near=" << view.Camera.NearPlane
			   << " far=" << view.Camera.FarPlane << " direct=0 outdoor-ambient=0\n"
			   << "aperture-edge-guard=.08 colour-edge-guard=.15 far-bound=19\n"
			   << "masked-out pixels are zero in both comparisons\n"
			   << graph::Write(document);
		for (const auto &[name, instances] :
			 {std::pair{"destination", destination}, std::pair{"reference", referenceInstances}}) {
			for (const auto &instance : instances) {
				inputs << "\n"
					   << name << " source=" << instance.Source << " position=" << instance.Frame.Position.X
					   << ',' << instance.Frame.Position.Y << ',' << instance.Frame.Position.Z
					   << " extent=" << instance.HalfExtent.X << ',' << instance.HalfExtent.Y
					   << " tint=" << instance.Tint.R << ',' << instance.Tint.G << ',' << instance.Tint.B
					   << " transparency=" << instance.Transparency << " shader=" << instance.Shader.Text();
			}
		}
		for (const auto &light : view.Lights) {
			inputs << "\nlight position=" << light.Position.X << ',' << light.Position.Y << ','
				   << light.Position.Z << " range=" << light.Range << " colour=" << light.Colour.R << ','
				   << light.Colour.G << ',' << light.Colour.B;
		}
		inputs << "\nUI variants replace left destination with a full-span rectangle, fullbright=ambient\n";
		for (const char *name :
			 {"opaque.frag.spv", "tonemap.frag.spv", "interface_spatial.vert.spv", "interface.frag.spv"}) {
			const auto path = std::filesystem::path(SDL_GetBasePath()) / "shaders/resources" / name;
			std::ifstream shader(path, std::ios::binary);
			REQUIRE(shader.good());
			const std::vector<char> bytes{
				std::istreambuf_iterator<char>(shader), std::istreambuf_iterator<char>()
			};
			inputs << "\nshader=" << name << ' '
				   << assets::Hasher::Of(std::as_bytes(std::span(bytes))).ToHex();
		}
		// Portal radiance must retain enough precision to stay within two
		// display codes of the direct view. This catches UNORM8 radiance loss:
		// the packed .1 tint under .25 ambient lands on a half-code boundary
		// before tonemapping, where a round trip can exceed this budget.
		ImageTolerance tolerance;
		tolerance.Absolute = 2.0 / 255;
		tolerance.AllowedMismatchedPixels = allowedMismatches;
		const ImageView expected{
			WIDTH, HEIGHT, ImageFormat::Rgba8Unorm, std::as_bytes(std::span(expectedPixels))
		};
		const ImageView observed{
			WIDTH, HEIGHT, ImageFormat::Rgba8Unorm, std::as_bytes(std::span(actualPixels))
		};
		const auto comparison = CompareImages(expected, observed, tolerance);
		std::cout << "portal " << sample.Name << " ambient=" << ambient << " inside=" << inside
				  << " outside=" << outside << " mismatched=" << comparison.MismatchedPixels
				  << " max=" << comparison.MaximumAbsoluteError << " rmse=" << comparison.RootMeanSquareError
				  << '\n';
		CheckImage(
			renderer,
			std::string("portal-") + sample.Name + "-" + std::to_string(ambient),
			"tonemapped",
			inputs.str(),
			expected,
			observed,
			tolerance
		);
	}
}

TEST_CASE(
	"portal pixels match an unfolded room through both faces and oblique views",
	"[slow][render][gpu][fixture][portal][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	const auto document = InstallPortalFixture(fixture.Render);
	const render::SceneTarget target{WIDTH, HEIGHT};
	std::vector<CameraSample> samples{
		CameraSample{"front", {0, 0, 4}},
		CameraSample{"back", {0, 0, -4}},
		CameraSample{"off-centre", {1.1f, 0.6f, 4}},
		CameraSample{"grazing", {4, 0.3f, 0.8f}},
	};
	for (const float elevation : {-50.0f, 0.0f, 50.0f}) {
		for (const float azimuth :
			 {-165.0f,
			  -135.0f,
			  -105.0f,
			  -75.0f,
			  -45.0f,
			  -15.0f,
			  15.0f,
			  45.0f,
			  75.0f,
			  105.0f,
			  135.0f,
			  165.0f}) {
			constexpr float radians = 0.01745329252f;
			const float horizontal = 4 * std::cos(elevation * radians);
			samples.push_back(
				{"azimuth-" + std::to_string(azimuth) + "-elevation-" + std::to_string(elevation),
				 {horizontal * std::sin(azimuth * radians),
				  4 * std::sin(elevation * radians),
				  horizontal * std::cos(azimuth * radians)}}
			);
		}
	}
	samples.push_back({"rolled-off-centre", {1.1f, -0.6f, 4}, {0.3f, 0.2f, 0}, 0.7f});
	samples.push_back({"near-plane-front", {0, 0, 0.05f}, {}, 0, 51, 0});
	samples.push_back({"near-plane-back", {0, 0, -0.05f}, {}, 0, 51, 0});
	samples.push_back({"look-away-front", {0, 0, 4}, {0, 0, 8}, 0, 0, 101});
	samples.push_back({"look-away-back", {0, 0, -4}, {0, 0, -8}, 0, 0, 101});
	for (const auto &sample : samples) {
		for (const float ambient : {0.25f, 0.75f, 2.0f}) {
			if (ambient > 1 && std::string_view(sample.Name) != "front") {
				continue;
			}
			for (const std::string_view appearance :
				 {"material", "custom", "depth-ui", "top-ui", "transparent"}) {
				if (appearance != "material" && ambient != 2.0f) {
					continue;
				}
				DYNAMIC_SECTION(sample.Name << " ambient=" << ambient << " appearance=" << appearance) {
					const float destinationZ = sample.Eye.Z > 0 ? -4.0f : 4.0f;
					std::array reference{
						Plane(1, {-10, 0, destinationZ}, 10, 20, {0.8f, 0.2f, 0.1f}),
						Plane(2, {10, 0, destinationZ}, 10, 20, {0.1f, 0.6f, 0.8f}),
					};
					std::vector<scene::DrawInstance> destination(reference.begin(), reference.end());
					for (auto &instance : destination) {
						instance.Frame.Position.X += DESTINATION_X;
					}
					ecs::Store interfaceWorld("portal.fixture.ui");
					std::unique_ptr<render::InterfacePass> interface;
					if (appearance == "custom") {
						const auto path =
							std::filesystem::path(SDL_GetBasePath()) / "shaders/resources/opaque.frag.spv";
						std::ifstream shader(path, std::ios::binary | std::ios::ate);
						REQUIRE(shader.good());
						const std::streamsize bytes = shader.tellg();
						REQUIRE(bytes > 0);
						REQUIRE(bytes % sizeof(uint32_t) == 0);
						std::vector<uint32_t> words(static_cast<size_t>(bytes) / sizeof(uint32_t));
						shader.seekg(0);
						REQUIRE(shader.read(reinterpret_cast<char *>(words.data()), bytes).good());
						const core::Name name("portal.fixture.custom");
						REQUIRE(fixture.Render.AddShader(name, words));
						for (auto &instance : destination) {
							instance.Shader = name;
						}
					} else if (appearance == "transparent") {
						// One layer over an opaque black wall has radiance alpha*tint.
						// The reference is an opaque wall of that analytically mixed tint.
						// A single face avoids blending coincident front/back triangles.
						auto mesh = DoorwayPlane();
						mesh.Vertices.resize(4);
						mesh.Indices.resize(6);
						const core::Name meshName("portal.fixture.single-face");
						REQUIRE(fixture.Render.AddMesh(meshName, mesh));
						destination[0].Tint = {};
						auto glass =
							Plane(4, {DESTINATION_X - 10, 0, destinationZ + .1f}, 10, 20, {1, .4f, .2f});
						glass.Mesh = meshName;
						glass.Transparency = .5f;
						destination.push_back(glass);
						// Instance opacity is packed to eight bits before either draw.
						constexpr float alpha = 128.0f / 255;
						reference[0].Tint = {alpha, .4f * alpha, .2f * alpha};
					} else if (appearance == "depth-ui" || appearance == "top-ui") {
						// Replace the left destination wall with a real spatial UI quad.
						// The independently unfolded reference remains a lit mesh.
						destination.erase(destination.begin());
						gui::RegisterGuiClasses();
						const auto collector =
							interfaceWorld.CreateInstance(gui::GuiClass("SurfaceGui"), "Sign");
						gui::SpatialCanvas spatial;
						spatial.Size = {100, 100};
						spatial.Origin = {DESTINATION_X - 20, 20, destinationZ};
						spatial.AxisX = {20, 0, 0};
						spatial.AxisY = {0, -40, 0};
						spatial.Normal = {0, 0, 1};
						spatial.Brightness = ambient;
						spatial.AlwaysOnTop = appearance == "top-ui";
						interfaceWorld.Set(collector, spatial);
						gui::DrawCommand rectangle;
						rectangle.Collector = collector;
						rectangle.Spatial = true;
						rectangle.Bounds = {{0, 0}, {100, 100}};
						rectangle.Clip = rectangle.Bounds;
						rectangle.Tint = reference[0].Tint;
						gui::DrawList list;
						list.Commands.push_back(rectangle);
						interface = std::make_unique<render::InterfacePass>();
						const auto backend = fixture.Render.Backend();
						REQUIRE(interface->Initialise(backend.Device, backend.ColourFormat));
						interface->Submit(list, {WIDTH, HEIGHT}, {WIDTH, HEIGHT}, interfaceWorld);
					}
					auto pane = Plane(3, {}, HALF_WIDTH, HALF_HEIGHT, {0.3f, 0.3f, 0.3f});
					pane.Surface = 0;
					destination.push_back(pane);
					render::PortalView portal;
					portal.Normal = {0, 0, 1};
					portal.First = {HALF_WIDTH, 0, 0};
					portal.Second = {0, HALF_HEIGHT, 0};
					portal.Warp.Frame.Position = {DESTINATION_X, 0, 0};
					std::array<render::View, 2> views;
					for (size_t index = 0; index < views.size(); index++) {
						auto &view = views[index];
						view.Slot = index;
						view.World = 920 + index;
						view.WorldName = core::Name(index == 0 ? "portal.room" : "portal.unfolded");
						view.Pipeline = core::Name("portal.fixture.pbr");
						view.Target = &target;
						view.CameraFrame = core::CFrame::LookAt(sample.Eye, sample.Aim) *
										   core::CFrame::Angles(0, 0, sample.Roll);
						view.Camera.FieldOfViewRadians = 1.0471975512f;
						view.Camera.NearPlane = 0.1f;
						view.Camera.FarPlane = 64;
						view.OverrideLighting = true;
						view.Lighting.Ambient = {ambient, ambient, ambient};
						view.Lighting.Direct = {};
					}
					views[0].Instances = destination;
					views[0].Portals = std::span(&portal, 1);
					views[1].Instances = reference;
					render::OverlayImage overlay;
					// The exterior oracle is a separate render with no portal.
					auto baseline = views[0];
					baseline.Portals = {};
					baseline.Damage.Scene = true;
					fixture.Render.Render(std::span(&baseline, 1), overlay, interface.get(), false);
					const auto before = CaptureResource(
						fixture.Render, core::Name("tonemapped"), 0, WIDTH, HEIGHT, ImageFormat::Rgba8Unorm
					);
					const auto frame = fixture.Render.Render(views, overlay, interface.get(), false);
					REQUIRE(frame.Ran(core::Name("surface-capture")));
					// Looking away leaves no portal rows to composite. Its identity
					// image is forwarded while the exterior pixel oracle still runs.
					CHECK(frame.Ran(core::Name("portal-overlay")) == (sample.MinimumInterior > 0));
					if (sample.MinimumInterior > 0) {
						REQUIRE(frame.PortalPasses > 0);
					}
					for (const auto resource : {"tonemapped", "portaled"}) {
						for (const size_t slot : {size_t{0}, size_t{1}}) {
							const auto extent =
								render::ResourceTextureExtent(fixture.Render, core::Name(resource), slot);
							CHECK(extent.U == 1);
							CHECK(extent.V == 1);
							CHECK(extent.DrawnWidth == WIDTH);
							CHECK(extent.DrawnHeight == HEIGHT);
						}
					}

					const auto unfolded = CaptureResource(
						fixture.Render, core::Name("tonemapped"), 1, WIDTH, HEIGHT, ImageFormat::Rgba8Unorm
					);
					const auto actual = CaptureResource(
						fixture.Render, core::Name("tonemapped"), 0, WIDTH, HEIGHT, ImageFormat::Rgba8Unorm
					);
					const std::string label = std::string(sample.Name) +
											  (appearance == "material" ? "" : "-" + std::string(appearance));
					auto labelledSample = sample;
					labelledSample.Name = label;
					CheckOpening(
						fixture.Render,
						labelledSample,
						ambient,
						document,
						views[0],
						destinationZ,
						before,
						unfolded,
						actual,
						destination,
						reference
					);
				}
			}
		}
	}
}

TEST_CASE(
	"portal recursion follows the locked behavior eye while inspection moves",
	"[render][gpu][fixture][portal][camera-lock][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	InstallPortalFixture(fixture.Render);

	auto pane = Plane(3, {}, HALF_WIDTH, HALF_HEIGHT, {0.3f, 0.3f, 0.3f});
	pane.Surface = 0;
	render::PortalView portal;
	portal.Normal = {0, 0, 1};
	portal.First = {HALF_WIDTH, 0, 0};
	portal.Second = {0, HALF_HEIGHT, 0};
	portal.Warp.Frame.Position = {DESTINATION_X, 0, 0};
	render::SceneTarget target{WIDTH, HEIGHT};
	render::View view;
	view.World = 939;
	view.WorldName = core::Name("portal.camera-lock");
	view.Pipeline = core::Name("portal.fixture.pbr");
	view.Target = &target;
	view.CameraFrame = core::CFrame::LookAt({0, 0, 4}, {});
	view.VisibilityFrame = view.CameraFrame;
	view.Camera.FieldOfViewRadians = 1.0471975512f;
	view.Camera.NearPlane = 0.1f;
	view.Camera.FarPlane = 64;
	view.Instances = std::span(&pane, 1);
	view.Portals = std::span(&portal, 1);
	render::OverlayImage overlay;

	const auto locked = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(locked.PortalPasses > 0);

	view.CameraFrame = core::CFrame::LookAt({50, 0, 4}, {50, 0, 0});
	view.Damage.Scene = true;
	const auto inspected = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	CHECK(inspected.PortalPasses == locked.PortalPasses);

	view.VisibilityFrame.reset();
	view.Damage.Scene = true;
	const auto unlocked = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	CHECK(unlocked.PortalPasses == 0);
}

TEST_CASE(
	"portal pixels follow destination light edits with a fixed viewer",
	"[render][gpu][fixture][portal-lighting][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	const auto document = InstallPortalFixture(fixture.Render);
	const render::SceneTarget target{WIDTH, HEIGHT};
	const CameraSample camera{"moving-light", {0.6f, -0.3f, 4}};
	constexpr float ambient = 0.12f;
	constexpr float destinationZ = -4;
	const std::array reference{
		Plane(1, {-10, 0, destinationZ}, 10, 20, {0.8f, 0.2f, 0.1f}),
		Plane(2, {10, 0, destinationZ}, 10, 20, {0.1f, 0.6f, 0.8f}),
	};
	std::vector<scene::DrawInstance> destination(reference.begin(), reference.end());
	for (auto &instance : destination) {
		instance.Frame.Position.X += DESTINATION_X;
	}
	auto pane = Plane(3, {}, HALF_WIDTH, HALF_HEIGHT, {0.3f, 0.3f, 0.3f});
	pane.Surface = 0;
	destination.push_back(pane);
	render::PortalView portal;
	portal.Normal = {0, 0, 1};
	portal.First = {HALF_WIDTH, 0, 0};
	portal.Second = {0, HALF_HEIGHT, 0};
	portal.Warp.Frame.Position = {DESTINATION_X, 0, 0};
	std::array<render::View, 2> views;
	std::array<render::SceneLight, 2> lights;
	for (size_t slot = 0; slot < views.size(); ++slot) {
		auto &view = views[slot];
		view.Slot = slot;
		view.World = 930 + slot;
		view.WorldName = core::Name(slot == 0 ? "portal.lit" : "portal.lit-unfolded");
		view.Pipeline = core::Name("portal.fixture.pbr");
		view.Target = &target;
		view.CameraFrame = core::CFrame::LookAt(camera.Eye, {});
		view.Camera.FieldOfViewRadians = 1.0471975512f;
		view.Camera.NearPlane = 0.1f;
		view.Camera.FarPlane = 64;
		view.OverrideLighting = true;
		view.Lighting.Ambient = {ambient, ambient, ambient};
		view.Lighting.Direct = {};
		view.Lights = std::span(&lights[slot], 1);
	}
	views[0].Instances = destination;
	views[0].Portals = std::span(&portal, 1);
	views[1].Instances = reference;
	const std::array<core::Vector3, 3> positions{{{-2, 1, -1}, {2, -1, -2}, {0, 3, -0.5f}}};
	std::optional<assets::ContentHash> previous;
	for (size_t step = 0; step < positions.size(); ++step) {
		INFO("destination light step=" << step);
		lights[1].Position = positions[step];
		lights[1].Range = 12;
		lights[1].Colour = {2, 2, 2};
		lights[0] = lights[1];
		lights[0].Position.X += DESTINATION_X;
		render::OverlayImage overlay;
		// The exterior oracle is a separate render with no portal.
		auto baseline = views[0];
		baseline.Portals = {};
		baseline.Damage.Scene = true;
		fixture.Render.Render(std::span(&baseline, 1), overlay, nullptr, false);
		const auto before = CaptureResource(
			fixture.Render, core::Name("tonemapped"), 0, WIDTH, HEIGHT, ImageFormat::Rgba8Unorm
		);
		const auto frame = fixture.Render.Render(views, overlay, nullptr, false);
		REQUIRE(frame.Ran(core::Name("surface-capture")));
		REQUIRE(frame.PortalPasses > 0);

		const auto unfolded = CaptureResource(
			fixture.Render, core::Name("tonemapped"), 1, WIDTH, HEIGHT, ImageFormat::Rgba8Unorm
		);
		const auto actual = CaptureResource(
			fixture.Render, core::Name("tonemapped"), 0, WIDTH, HEIGHT, ImageFormat::Rgba8Unorm
		);
		const auto hash = assets::Hasher::Of(actual.Bytes);
		if (previous) {
			CHECK(hash != *previous);
		}
		previous = hash;
		CameraSample sample = camera;
		sample.Name += '-' + std::to_string(step);
		CheckOpening(
			fixture.Render,
			sample,
			ambient,
			document,
			views[0],
			destinationZ,
			before,
			unfolded,
			actual,
			destination,
			reference
		);
	}
}

TEST_CASE(
	"portal material pipelines resolve each copied world's shader owner",
	"[render][gpu][shader-owner-draw][.]"
) {
	bool transparent = false;
	SECTION("opaque") {}
	SECTION("transparent") {
		transparent = true;
	}
	FixtureDevice fixture;
	fixture.Initialise();
	InstallPortalFixture(fixture.Render);
	const core::Name first("shader:first"), second("shader:second"), foreign("shader:foreign");
	const core::Name common("shader.common"), red("shader.reference.red"), green("shader.reference.green");
	render::ShaderCompiler compiler;
	const auto program = [&](const char *colour) {
		const std::string source =
			std::string("#version 450\nlayout(location=0) out vec4 colour;\nvoid main(){colour=") + colour +
			";}\n";
		auto compiled = compiler.Compile(source, render::ShaderStage::Fragment, "owner.frag");
		INFO(compiled.Error);
		REQUIRE_FALSE(compiled.Failed);
		return compiled.SpirV;
	};
	const auto redWords = program("vec4(1,0,0,1)");
	const auto greenWords = program("vec4(0,1,0,1)");
	REQUIRE(fixture.Render.AddShader(red, redWords));
	REQUIRE(fixture.Render.AddShader(green, greenWords));
	REQUIRE(fixture.Render.AddShader(common, redWords));
	REQUIRE(fixture.Render.AddShader(common, redWords, first));
	const auto acceptedResources = fixture.Render.ResourceRevision();
	REQUIRE(fixture.Render.AddShader(common, redWords, first));
	CHECK(fixture.Render.ResourceRevision() == acceptedResources);
	REQUIRE(fixture.Render.AddShader(common, greenWords, second));
	CHECK(fixture.Render.HasShader(common, first));
	CHECK_FALSE(fixture.Render.HasShader(common, core::Name("shader:absent")));
	for (const auto owner : {first, second}) {
		REQUIRE(fixture.Render.AddMesh(core::Name("portal.fixture.plane"), DoorwayPlane(), owner));
		assets::TextureData white;
		white.Width = white.Height = 1;
		white.Pixels.assign(4, std::byte{255});
		REQUIRE(fixture.Render.AddTexture(core::Name("portal.fixture.white"), white, owner));
	}
	std::array rows{
		Plane(1, {DESTINATION_X - 10, 0, -4}, 10, 20, {1, 1, 1}),
		Plane(2, {DESTINATION_X + 10, 0, -4}, 10, 20, {1, 1, 1}),
		Plane(3, {}, HALF_WIDTH, HALF_HEIGHT, {.3f, .3f, .3f})
	};
	rows[0].Transparency = rows[1].Transparency = transparent ? .5f : 0;
	rows[2].Surface = 0;
	render::PortalView portal;
	portal.Normal = {0, 0, 1};
	portal.First = {HALF_WIDTH, 0, 0};
	portal.Second = {0, HALF_HEIGHT, 0};
	portal.Warp.Frame.Position = {DESTINATION_X, 0, 0};
	render::SceneTarget target{WIDTH, HEIGHT};
	render::View view;
	view.World = 955;
	view.WorldName = core::Name("shader:native");
	view.Pipeline = core::Name("portal.fixture.pbr");
	view.Target = &target;
	view.CameraFrame = core::CFrame::LookAt({0, 0, 4}, {});
	view.Camera.FieldOfViewRadians = 1.0471975512f;
	view.Camera.NearPlane = .1f;
	view.Camera.FarPlane = 64;
	view.Instances = rows;
	view.Portals = std::span(&portal, 1);
	render::OverlayImage overlay;
	const auto capture = [&] {
		fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		return CaptureResource(
			fixture.Render, core::Name("tonemapped"), 0, WIDTH, HEIGHT, ImageFormat::Rgba8Unorm
		);
	};
	rows[0].Shader = red;
	rows[1].Shader = green;
	const auto expected = capture();
	rows[0].Shader = green;
	rows[1].Shader = red;
	const auto reversed = capture();
	REQUIRE_FALSE(CompareImages(expected.View(), reversed.View()).Passed());
	rows[0].Shader = rows[1].Shader = common;
	rows[1].SourceWorld = foreign;
	std::array bindings{render::WorldContentOwner{foreign, second}};
	view.ContentOwner = first;
	view.ForeignContentOwners = bindings;
	CHECK(CompareImages(expected.View(), capture().View()).Passed());
	view.ContentOwner = second;
	bindings[0].Owner = first;
	view.Damage = {};
	CHECK(CompareImages(reversed.View(), capture().View()).Passed());
	REQUIRE(fixture.Render.AddShader(common, greenWords, first));
	const auto replaced = capture();
	CHECK_FALSE(CompareImages(reversed.View(), replaced.View()).Passed());
	REQUIRE(fixture.Render.AddShader(common, redWords, first));
	CHECK(CompareImages(reversed.View(), capture().View()).Passed());
	CHECK_FALSE(fixture.Render.AddShader(common, {}, first));
	CHECK(CompareImages(reversed.View(), capture().View()).Passed());
	REQUIRE(fixture.Render.DropShader(common, first));
	CHECK_FALSE(fixture.Render.HasShader(common, first));
	CHECK(fixture.Render.HasShader(common, second));
	CHECK(fixture.Render.HasShader(common));
	const auto missing = capture();
	CHECK_FALSE(CompareImages(reversed.View(), missing.View()).Passed());
	REQUIRE(fixture.Render.AddShader(common, redWords, first));
	CHECK(CompareImages(reversed.View(), capture().View()).Passed());
	gui::RegisterGuiClasses();
	scene::RegisterSceneClasses();
	ecs::Store prepared("prepared.material");
	const auto source = prepared.CreateInstance(scene::ShaderScriptClass(), common.Text());
	const auto material = prepared.CreateInstance(scene::MaterialClass(), "Material");
	prepared.GetMutable<scene::MaterialRef>(material)->Shader = common;
	const auto redSource =
		"#version 450\nlayout(location=0) out vec4 colour;\nvoid main(){colour=vec4(1,0,0,1);}";
	const auto greenSource =
		"#version 450\nlayout(location=0) out vec4 colour;\nvoid main(){colour=vec4(0,1,0,1);}";
	REQUIRE(scene::SetShaderSource(prepared, source, redSource));
	render::ShaderLibrary library;
	const auto prepare = [&] {
		return render::PrepareWorldShaders(prepared, first, library, fixture.Render);
	};
	prepare();
	CHECK_FALSE(prepare());
	CHECK(CompareImages(reversed.View(), capture().View()).Passed());
	REQUIRE(scene::SetShaderSource(prepared, source, greenSource));
	library.Refresh(prepared, first);
	library.Refresh(prepared, first);
	CHECK(prepare());
	CHECK(CompareImages(replaced.View(), capture().View()).Passed());
	REQUIRE(scene::SetShaderSource(prepared, source, "not a shader"));
	CHECK_FALSE(prepare());
	CHECK(CompareImages(replaced.View(), capture().View()).Passed());
	prepared.GetMutable<scene::MaterialRef>(material)->Shader = {};
	CHECK(prepare());
	CHECK(CompareImages(missing.View(), capture().View()).Passed());
	prepared.GetMutable<scene::MaterialRef>(material)->Shader = common;
	REQUIRE(scene::SetShaderSource(prepared, source, redSource));
	CHECK(prepare());
	CHECK(CompareImages(reversed.View(), capture().View()).Passed());
	const std::array survivingRows{rows[0], rows[2]};
	view.Instances = survivingRows;
	view.Damage.Scene = true;
	const auto surviving = capture();
	view.Instances = rows;
	view.Damage = {};
	fixture.Render.DropContentOwner(first);
	CHECK_FALSE(fixture.Render.HasShader(common, first));
	CHECK(fixture.Render.HasShader(common, second));
	CHECK(fixture.Render.HasShader(common));
	const auto retired = capture();
	CheckImage(
		fixture.Render,
		"shader-owner-retirement",
		transparent ? "transparent" : "opaque",
		"owner-scoped material pipeline retirement",
		surviving.View(),
		retired.View()
	);
}

TEST_CASE(
	"lens pipelines stay within each view's content owner and compose across skipped passes",
	"[render][gpu][lens-owner-draw][lens-chain-parity][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	const auto lensDocument = InstallPortalFixture(fixture.Render);
	const core::Name first("lens:first"), second("lens:second"), name("lens.common");
	render::ShaderCompiler compiler;
	const auto compile = [&](const char *colour) {
		const auto source =
			std::string("#version 450\nlayout(location=0) out vec4 colour;\nvoid main(){colour=") + colour +
			";}\n";
		auto result = compiler.Compile(source, render::ShaderStage::Fragment, "lens-owner.frag");
		INFO(result.Error);
		REQUIRE_FALSE(result.Failed);
		return result.SpirV;
	};
	const auto red = compile("vec4(1,0,0,1)");
	const auto green = compile("vec4(0,1,0,1)");
	REQUIRE(fixture.Render.AddLensShader(name, red));
	REQUIRE(fixture.Render.AddLensShader(name, red, first));
	const auto acceptedResources = fixture.Render.ResourceRevision();
	REQUIRE(fixture.Render.AddLensShader(name, red, first));
	CHECK(fixture.Render.ResourceRevision() == acceptedResources);
	REQUIRE(fixture.Render.AddLensShader(name, green, second));
	CHECK_FALSE(fixture.Render.HasLensShader(name, core::Name("absent")));
	render::SceneTarget target{WIDTH, HEIGHT};
	std::array<render::View, 2> views;
	for (size_t slot = 0; slot < views.size(); ++slot) {
		auto &view = views[slot];
		view.World = 970 + slot;
		view.WorldName = slot == 0 ? first : second;
		view.Slot = slot;
		view.Target = &target;
		view.Pipeline = core::Name("portal.fixture.pbr");
		view.CameraFrame = core::CFrame::LookAt({0, 0, 4}, {});
		view.Camera.NearPlane = .1f;
		view.Camera.FarPlane = 64;
		view.OverrideLighting = true;
		view.Lighting.ShaderLensCount = 1;
		view.Lighting.ShaderLenses[0].Shader = name;
		view.Lighting.ShaderLenses[0].Radius = 100;
		view.Lighting.ShaderLenses[0].Strength = 1;
	}
	render::OverlayImage overlay;
	const auto draw = [&] { fixture.Render.Render(views, overlay, nullptr, false); };
	const auto capture = [&](size_t slot) {
		return CaptureResource(
			fixture.Render, core::Name("tonemapped"), slot, WIDTH, HEIGHT, ImageFormat::Rgba8Unorm
		);
	};
	draw();
	const auto expectedRed = capture(0);
	REQUIRE(fixture.Render.AddLensShader(name, green));
	draw();
	const auto expectedGreen = capture(0);
	REQUIRE_FALSE(CompareImages(expectedRed.View(), expectedGreen.View()).Passed());
	views[0].ContentOwner = first;
	views[1].ContentOwner = second;
	for (auto &view : views)
		view.Damage = {};
	draw();
	CHECK(CompareImages(expectedRed.View(), capture(0).View()).Passed());
	CHECK(CompareImages(expectedGreen.View(), capture(1).View()).Passed());
	views[0].LensContentOwner = second;
	views[1].LensContentOwner = first;
	draw();
	CHECK(CompareImages(expectedGreen.View(), capture(0).View()).Passed());
	CHECK(CompareImages(expectedRed.View(), capture(1).View()).Passed());
	for (auto &view : views)
		view.LensContentOwner.reset();
	draw();
	CHECK(CompareImages(expectedRed.View(), capture(0).View()).Passed());
	CHECK(CompareImages(expectedGreen.View(), capture(1).View()).Passed());
	const core::Name timedName("lens.captured-time");
	const auto timed = compiler.Compile(
		R"glsl(#version 450
layout(location=0) out vec4 colour;
struct Lens {vec4 a;vec4 b;vec4 c;vec4 d;vec4 e;};
layout(set=3,binding=0) uniform LensPass {mat4 vp;mat4 inverseVp;vec4 target;vec4 eye;vec4 timeCount;Lens lenses[16];} pass;
void main(){colour=vec4(1-pass.timeCount.x,pass.timeCount.x,0,1);}
)glsl",
		render::ShaderStage::Fragment,
		"lens-time.frag"
	);
	REQUIRE_FALSE(timed.Failed);
	REQUIRE(fixture.Render.AddLensShader(timedName, timed.SpirV, first));
	views[0].Lighting.ShaderLenses[0].Shader = timedName;
	views[0].LensTimeSeconds = 0;
	draw();
	CHECK(CompareImages(expectedRed.View(), capture(0).View()).Passed());
	views[0].LensTimeSeconds = 1;
	draw();
	CHECK(CompareImages(expectedGreen.View(), capture(0).View()).Passed());
	views[0].LensTimeSeconds = 0;
	draw();
	CHECK(CompareImages(expectedRed.View(), capture(0).View()).Passed());
	views[0].LensTimeSeconds.reset();
	views[0].Lighting.ShaderLenses[0].Shader = name;

	std::swap(views[0].ContentOwner, views[1].ContentOwner);
	draw();
	CHECK(CompareImages(expectedGreen.View(), capture(0).View()).Passed());
	CHECK(CompareImages(expectedRed.View(), capture(1).View()).Passed());
	CHECK_FALSE(fixture.Render.AddLensShader(name, {}, first));
	draw();
	CHECK(CompareImages(expectedRed.View(), capture(1).View()).Passed());
	REQUIRE(fixture.Render.AddLensShader(name, green, first));
	draw();
	CHECK(CompareImages(expectedGreen.View(), capture(1).View()).Passed());
	REQUIRE(fixture.Render.DropLensShader(name, first));
	draw();
	const auto missing = capture(1);
	CHECK_FALSE(CompareImages(expectedGreen.View(), missing.View()).Passed());
	CHECK(CompareImages(expectedGreen.View(), capture(0).View()).Passed());
	REQUIRE(fixture.Render.AddLensShader(name, red, first));
	draw();
	CHECK(CompareImages(expectedRed.View(), capture(1).View()).Passed());
	fixture.Render.DropContentOwner(first);
	CHECK_FALSE(fixture.Render.HasLensShader(name, first));
	CHECK(fixture.Render.HasLensShader(name, second));
	CHECK(fixture.Render.HasLensShader(name));
	draw();
	CHECK(CompareImages(missing.View(), capture(1).View()).Passed());
	CHECK(CompareImages(expectedGreen.View(), capture(0).View()).Passed());
	gui::RegisterGuiClasses();
	scene::RegisterSceneClasses();
	ecs::Store prepared("prepared.lens");
	const auto source = prepared.CreateInstance(scene::LensShaderClass(), name.Text());
	const auto effect = prepared.CreateInstance(ecs::Classes::Find(core::Name("ShaderLens")), "Lens");
	prepared.GetMutable<scene::ShaderLens>(effect)->Shader = name;
	REQUIRE(
		scene::SetShaderSource(
			prepared,
			source,
			"#version 450\nlayout(location=0) out vec4 colour;\nvoid main(){colour=vec4(1,0,0,1);}"
		)
	);
	render::ShaderLibrary library;
	const auto prepare = [&] {
		return render::PrepareWorldShaders(prepared, first, library, fixture.Render);
	};
	CHECK(prepare());
	CHECK_FALSE(prepare());
	CHECK_FALSE(fixture.Render.HasShader(name, first));
	draw();
	CHECK(CompareImages(expectedRed.View(), capture(1).View()).Passed());
	CHECK(CompareImages(expectedGreen.View(), capture(0).View()).Passed());
	REQUIRE(
		scene::SetShaderSource(
			prepared,
			source,
			"#version 450\nlayout(location=0) out vec4 colour;\nvoid main(){colour=vec4(0,1,0,1);}"
		)
	);
	library.RefreshLenses(prepared, first);
	library.RefreshLenses(prepared, first);
	CHECK(prepare());
	draw();
	CHECK(CompareImages(expectedGreen.View(), capture(1).View()).Passed());
	REQUIRE(scene::SetShaderSource(prepared, source, "not a shader"));
	CHECK_FALSE(prepare());
	draw();
	CHECK(CompareImages(expectedGreen.View(), capture(1).View()).Passed());
	prepared.Destroy(source);
	CHECK(prepare());
	draw();
	CHECK(CompareImages(missing.View(), capture(1).View()).Passed());
	CHECK(CompareImages(expectedGreen.View(), capture(0).View()).Passed());

	// Compare graph compositions with one fused shader over the same scene.
	// The swizzle and offsets make order observable without a tone-map oracle.
	const core::Name scaleName("lens.chain.scale"), swizzleName("lens.chain.swizzle"),
		fusedName("lens.chain.fused");
	const auto compileSample = [&](const std::string &body) {
		const auto source = std::string(R"(#version 450
layout(location=0) in vec2 uv;
layout(location=0) out vec4 colour;
layout(set=2,binding=0) uniform sampler2D sceneColour;
layout(set=2,binding=1) uniform sampler2D sceneDepth;
void main(){vec3 value=texture(sceneColour,uv).rgb;
)") + body + "colour=vec4(value,1);}\n";
		auto result = compiler.Compile(source, render::ShaderStage::Fragment, "lens-chain.frag");
		INFO(result.Error);
		REQUIRE_FALSE(result.Failed);
		return result.SpirV;
	};
	const std::string scale = "value=value*0.5+vec3(0.125,0.25,0.375);\n";
	const std::string swizzle = "value=value.brg*0.5+vec3(0.5,0.125,0);\n";
	const core::Name missingName("lens.chain.missing");
	const std::array chainShaders{scaleName, missingName, swizzleName, scaleName};
	const std::array<std::string_view, 4> operations{scale, "", swizzle, scale};
	REQUIRE(fixture.Render.AddLensShader(scaleName, compileSample(scale)));
	REQUIRE(fixture.Render.AddLensShader(swizzleName, compileSample(swizzle)));
	const auto install = [&](const graph::PipelineDocument &document) {
		graph::RenderGraph graph;
		core::Name offender;
		REQUIRE(graph::Build(document, graph, offender) == graph::PipelineDocumentStatus::Ok);
		REQUIRE(fixture.Render.SetPipeline(core::Name("portal.fixture.pbr"), graph));
	};
	for (const bool repeated : {false, true}) {
		graph::PipelineDocument chainDocument;
		bool resourcesAdded = false;
		bool lensSeen = false;
		for (auto edit : lensDocument.Edits()) {
			if (repeated && edit.Kind == graph::EditKind::AddNode && !resourcesAdded) {
				for (const auto resource : {"lens-repeat-colour", "lens-repeat-scratch"})
					chainDocument.Record(
						{.Kind = graph::EditKind::AddResource,
						 .Name = core::Name(resource),
						 .Resource = graph::ResourceKind::Colour,
						 .Format = graph::ResourceFormat::RGBA16F}
					);
				resourcesAdded = true;
			}
			if (repeated && edit.Kind == graph::EditKind::AddNode && lensSeen) {
				chainDocument.Record(
					{.Kind = graph::EditKind::AddNode,
					 .Name = core::Name("lens-repeat"),
					 .NodeKind = core::Name("shader-lenses"),
					 .Scope = graph::NodeScope::View}
				);
				chainDocument.Record(
					{.Kind = graph::EditKind::Reads,
					 .Target = core::Name("lens-b"),
					 .Key = core::Name("colour")}
				);
				chainDocument.Record(
					{.Kind = graph::EditKind::Reads,
					 .Target = core::Name("linear-depth"),
					 .Key = core::Name("depth")}
				);
				chainDocument.Record(
					{.Kind = graph::EditKind::Writes,
					 .Target = core::Name("lens-repeat-colour"),
					 .Key = core::Name("colour")}
				);
				chainDocument.Record(
					{.Kind = graph::EditKind::Writes,
					 .Target = core::Name("lens-repeat-scratch"),
					 .Key = core::Name("scratch")}
				);
				lensSeen = false;
			}
			if (edit.Kind == graph::EditKind::AddNode && edit.Name == core::Name("shader-lenses"))
				lensSeen = true;
			if (repeated && edit.Kind == graph::EditKind::Reads && edit.Target == core::Name("lens-b"))
				edit.Target = core::Name("lens-repeat-colour");
			chainDocument.Record(edit);
		}
		for (size_t count = 0; count <= chainShaders.size(); ++count) {
			CAPTURE(repeated, count);
			std::string fused;
			for (size_t pass = 0; pass < (repeated ? size_t{2} : size_t{1}); ++pass)
				for (size_t lens = 0; lens < count; ++lens)
					fused += operations[lens];
			REQUIRE(fixture.Render.AddLensShader(fusedName, compileSample(fused)));
			auto &view = views[0];
			view.ContentOwner = {};
			view.Lighting.ShaderLensCount = count == 0 ? 0 : 1;
			view.Lighting.ShaderLenses[0].Shader = fusedName;
			install(lensDocument);
			fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			const auto expected = capture(0);
			view.Lighting.ShaderLensCount = static_cast<uint32_t>(count);
			for (size_t lens = 0; lens < count; ++lens) {
				view.Lighting.ShaderLenses[lens] = view.Lighting.ShaderLenses[0];
				view.Lighting.ShaderLenses[lens].Shader = chainShaders[lens];
			}
			install(chainDocument);
			fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			CheckImage(
				fixture.Render,
				"lens-graph-chain",
				repeated ? "repeated" : "single",
				"authored lens order and graph output",
				expected.View(),
				capture(0).View(),
				// Each graph step rounds to half precision before the final 8-bit output.
				{.Absolute = 1.0 / 255.0, .Region = {}}
			);
		}
	}
	const core::Name depthBoundary("lens-depth-capture-boundary");
	graph::NodeKindSpec depthCapture;
	depthCapture.Kind = depthBoundary;
	depthCapture.Scope = graph::NodeScope::Frame;
	depthCapture.Queue = graph::ExecutionQueue::Cpu;
	depthCapture.Category = graph::NodeCategory::Output;
	for (const auto resource : {"linear-depth", "lens-zero-depth"})
		depthCapture.Inputs.push_back(
			{.Name = core::Name(resource),
			 .Kind = graph::ResourceKind::Colour,
			 .Format = graph::ResourceFormat::R32F}
		);
	REQUIRE(graph::RegisterNodeKind(std::move(depthCapture)));
	REQUIRE(fixture.Render.InstallNodeHandler(depthBoundary, [](const graph::RunContext &) { return true; }));
	const core::Name depthName("lens.chain.depth");
	REQUIRE(fixture.Render.AddLensShader(
		depthName, compileSample("value=vec3(texture(sceneDepth,uv).r/64.0,0,0);\n")
	));
	for (const bool remapDepth : {false, true}) {
		for (const uint32_t divisor : {1u, 2u}) {
			CAPTURE(remapDepth, divisor);
			graph::PipelineDocument depthDocument;
			bool resourcesAdded = false;
			bool inLens = false;
			for (auto edit : lensDocument.Edits()) {
				if (edit.Kind == graph::EditKind::AddResource &&
					(edit.Name == core::Name("lens-b") || edit.Name == core::Name("lens-scratch")))
					edit.Divisor = divisor;
				if (edit.Kind == graph::EditKind::AddNode && !resourcesAdded) {
					depthDocument.Record(
						{.Kind = graph::EditKind::AddResource,
						 .Name = core::Name("lens-zero-depth"),
						 .Resource = graph::ResourceKind::Colour,
						 .Format = graph::ResourceFormat::R32F,
						 .Divisor = 2}
					);
					if (divisor == 2)
						depthDocument.Record(
							{.Kind = graph::EditKind::AddResource,
							 .Name = core::Name("lens-full-colour"),
							 .Resource = graph::ResourceKind::Colour,
							 .Format = graph::ResourceFormat::RGBA16F}
						);
					resourcesAdded = true;
				}
				if (edit.Kind == graph::EditKind::AddNode) {
					if (divisor == 2 && edit.Name == core::Name("dof")) {
						// The lens writes at half resolution; the stock dof node requires full-size inputs.
						depthDocument.Record(
							{.Kind = graph::EditKind::AddNode,
							 .Name = core::Name("lens-upsample"),
							 .NodeKind = core::Name("blit"),
							 .Scope = graph::NodeScope::View}
						);
						depthDocument.Record(
							{.Kind = graph::EditKind::Reads,
							 .Target = core::Name("lens-b"),
							 .Key = core::Name("source")}
						);
						depthDocument.Record(
							{.Kind = graph::EditKind::Writes,
							 .Target = core::Name("lens-full-colour"),
							 .Key = core::Name("colour")}
						);
					}
					inLens = edit.Name == core::Name("shader-lenses");
					if (inLens) {
						depthDocument.Record(
							{.Kind = graph::EditKind::AddNode,
							 .Name = core::Name("lens-depth-source"),
							 .NodeKind = core::Name("depth-linearise"),
							 .Scope = graph::NodeScope::View}
						);
						depthDocument.Record(
							{.Kind = graph::EditKind::Reads,
							 .Target = core::Name("depth"),
							 .Key = core::Name("depth")}
						);
						depthDocument.Record(
							{.Kind = graph::EditKind::Writes,
							 .Target = core::Name("lens-zero-depth"),
							 .Key = core::Name("linear")}
						);
						depthDocument.Record(
							{.Kind = graph::EditKind::Set, .Key = core::Name("background"), .Value = "zero"}
						);
					}
				}
				if (divisor == 2 && edit.Kind == graph::EditKind::Reads &&
					edit.Target == core::Name("lens-b"))
					edit.Target = core::Name("lens-full-colour");
				if (remapDepth && inLens && edit.Kind == graph::EditKind::Reads &&
					edit.Key == core::Name("depth"))
					edit.Target = core::Name("lens-zero-depth");
				depthDocument.Record(edit);
			}
			// Keep both depth images live so pool reuse cannot hide a wrong sampler binding.
			depthDocument.Record(
				{.Kind = graph::EditKind::AddNode,
				 .Name = depthBoundary,
				 .NodeKind = depthBoundary,
				 .Scope = graph::NodeScope::Frame}
			);
			for (const auto resource : {"linear-depth", "lens-zero-depth"})
				depthDocument.Record(
					{.Kind = graph::EditKind::Reads,
					 .Target = core::Name(resource),
					 .Key = core::Name(resource)}
				);

			auto &view = views[0];
			view.Lighting.ShaderLensCount = 1;
			view.Lighting.ShaderLenses[0].Shader = fusedName;
			REQUIRE(fixture.Render.AddLensShader(
				fusedName, compileSample(remapDepth ? "value=vec3(0);" : "value=vec3(1,0,0);")
			));
			install(lensDocument);
			fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			const auto expected = capture(0);
			view.Lighting.ShaderLenses[0].Shader = depthName;
			install(depthDocument);
			const auto rendered = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			if (divisor == 2) CHECK(rendered.Ran(core::Name("lens-upsample")));
			CHECK_FALSE(rendered.Ran(core::Name("dof")));
			CHECK_FALSE(fixture.Render.ViewPassActivity(view.Slot).DepthOfField);
			CHECK(
				fixture.Render.ResourceTexture(core::Name("dof"), view.Slot) ==
				fixture.Render.ResourceTexture(
					core::Name(divisor == 2 ? "lens-full-colour" : "lens-b"), view.Slot
				)
			);
			CheckImage(
				fixture.Render,
				"lens-graph-depth",
				remapDepth ? "alternate" : "default",
				"declared depth sampler and graph-sized lens targets",
				expected.View(),
				capture(0).View()
			);
			CHECK(
				fixture.Render.ResourceTexture(core::Name("linear-depth"), 0) !=
				fixture.Render.ResourceTexture(core::Name("lens-zero-depth"), 0)
			);
			const auto extent = render::ResourceTextureExtent(fixture.Render, core::Name("lens-b"), 0);
			CHECK(extent.DrawnWidth == WIDTH / divisor);
			CHECK(extent.DrawnHeight == HEIGHT / divisor);
		}
	}
}

TEST_CASE("gravitational lens keeps inward curvature across spin phases", "[render][gpu][lens-gradient][.]") {
	const auto projection = GENERATE(
		std::string_view{"perspective"}, std::string_view{"orthographic"}, std::string_view{"oblique"}
	);
	INFO(projection);
	FixtureDevice fixture;
	fixture.Initialise();
	auto lensDocument = InstallPortalFixture(fixture.Render);
	const core::Name pipeline("portal.fixture.pbr"), captureNode("lens-export");
	lensDocument.Record(
		{.Kind = graph::EditKind::AddNode,
		 .Name = captureNode,
		 .NodeKind = core::Name("capture"),
		 .Scope = graph::NodeScope::Frame}
	);
	lensDocument.Record(
		{.Kind = graph::EditKind::Reads, .Target = core::Name("lens-b"), .Key = core::Name("source")}
	);
	graph::RenderGraph graph;
	core::Name offender;
	REQUIRE(graph::Build(lensDocument, graph, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(fixture.Render.SetPipeline(pipeline, graph));
	const core::Name gradient("lens.gradient");
	render::ShaderCompiler compiler;
	const auto program = compiler.Compile(
		R"glsl(#version 450
layout(location=0) out vec4 colour;
void main(){float blue=gl_FragCoord.x/64.0;colour=vec4(0,0,blue,1);}
)glsl",
		render::ShaderStage::Fragment,
		"lens-gradient.frag"
	);
	INFO(program.Error);
	REQUIRE_FALSE(program.Failed);
	REQUIRE(fixture.Render.AddShader(gradient, program.SpirV));

	render::SceneTarget target{65, 65};
	render::View view;
	view.Target = &target;
	view.Pipeline = pipeline;
	view.CameraFrame = core::CFrame::LookAt({0, 0, 4}, {});
	view.Camera.NearPlane = .1f;
	view.Camera.FarPlane = 64;
	// Keep the fixed gradient probes inside the orthographic lens core.
	if (projection == "orthographic")
		view.Projection = glm::orthoRH_ZO(-1.f, 1.f, -1.f, 1.f, view.Camera.NearPlane, view.Camera.FarPlane);
	else if (projection == "oblique") {
		auto matrix = scene::ResolveCamera(view.CameraFrame, view.Camera, 1.f).Projection;
		for (uint32_t column = 0; column < 4; ++column)
			matrix[column][2] += .08f * matrix[column][0];
		view.Projection = matrix;
	}
	view.OverrideLighting = true;
	auto plane = Plane(1, {0, 0, 0}, 16, 16, {1, 1, 1});
	plane.Shader = gradient;
	view.Instances = std::span(&plane, 1);
	render::OverlayImage overlay;
	const auto capture = [&] {
		const uint64_t token = render::QueueResourceImage(fixture.Render, pipeline, captureNode, 0);
		REQUIRE(token != 0);
		const render::FrameResult rendered =
			fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(rendered.Ran(captureNode));
		if (view.Lighting.ShaderLensCount != 0) REQUIRE(rendered.Ran(core::Name("shader-lenses")));
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (std::chrono::steady_clock::now() < deadline) {
			if (auto image = render::TakeResourceImage(fixture.Render, token)) return std::move(*image);
			SDL_Delay(1);
		}
		FAIL("lens HDR capture did not complete");
		return render::ResourceImage{};
	};
	const auto baseline = capture();
	REQUIRE(baseline.Status == render::ResourceImageStatus::Ok);
	REQUIRE(baseline.Width == 65);
	REQUIRE(baseline.Height == 65);
	REQUIRE(baseline.RowStride == 65 * 8);
	REQUIRE(baseline.Pixels.size() == size_t(65) * 65 * 8);

	scene::RegisterSceneClasses();
	ecs::Store shaders("lens-gradient");
	const auto lensEntity = shaders.CreateInstance(ecs::Classes::Find(core::Name("ShaderLens")), "Lens");
	shaders.GetMutable<scene::ShaderLens>(lensEntity)->Shader = core::Name("gravitational-lens");
	render::ShaderLibrary library;
	REQUIRE(library.RefreshLenses(shaders) == 1);
	const auto *cooked = library.FindLens(core::Name("gravitational-lens"));
	REQUIRE(cooked != nullptr);
	REQUIRE(fixture.Render.AddLensShader(core::Name("gravitational-lens"), cooked->SpirV));
	view.Lighting.ShaderLensCount = 1;
	view.Lighting.ShaderLenses[0].Frame = core::CFrame({0, 0, 2});
	view.Lighting.ShaderLenses[0].Shader = core::Name("gravitational-lens");
	view.Lighting.ShaderLenses[0].Radius = 2.0f;
	view.Lighting.ShaderLenses[0].InnerRadius = .4f;
	view.Lighting.ShaderLenses[0].Strength = 2.0f;
	view.Lighting.ShaderLenses[0].Spin = .25f;
	const auto sample = [](const render::ResourceImage &image, size_t x, size_t y) {
		const auto bytes = std::span(image.Pixels).subspan(y * image.RowStride + x * 8, 8);
		core::ByteReader reader(bytes);
		const glm::vec2 redGreen = glm::unpackHalf2x16(reader.ReadUInt32());
		const glm::vec2 blueAlpha = glm::unpackHalf2x16(reader.ReadUInt32());
		return glm::vec4{redGreen, blueAlpha};
	};
	const auto correctedBlue = [&](const render::ResourceImage &image, size_t x) {
		const glm::vec4 colour = sample(image, x, 32);
		CHECK(std::isfinite(colour.r));
		CHECK(std::isfinite(colour.g));
		CHECK(std::isfinite(colour.b));
		return colour.b - .12f * colour.r;
	};
	const float leftBaseline = correctedBlue(baseline, 24);
	const float rightBaseline = correctedBlue(baseline, 40);
	const float axisBaseline = correctedBlue(baseline, 32);
	for (const float time : {0.0f, 12.5663706f}) {
		view.LensTimeSeconds = time;
		view.Damage.Scene = true;
		const auto lensed = capture();
		REQUIRE(lensed.Status == render::ResourceImageStatus::Ok);
		for (size_t y = 0; y < 65; y++)
			for (size_t x = 0; x < 65; x++) {
				const glm::vec4 colour = sample(lensed, x, y);
				CHECK(std::isfinite(colour.r));
				CHECK(std::isfinite(colour.g));
				CHECK(std::isfinite(colour.b));
				CHECK(std::isfinite(colour.a));
			}
		CHECK(correctedBlue(lensed, 24) > leftBaseline + .01f);
		CHECK(correctedBlue(lensed, 40) < rightBaseline - .01f);
		CHECK(std::abs(correctedBlue(lensed, 32) - axisBaseline) < .01f);
	}
}

TEST_CASE(
	"weather volume reaches portal pixels at the destination canonical tick",
	"[render][gpu][weather][portal][.]"
) {
	const bool separateCaptures = GENERATE(false, true);
	const bool pendingStateful = GENERATE(false, true);
	INFO("separate captures=" << separateCaptures << " pending stateful=" << pendingStateful);
	FixtureDevice fixture;
	fixture.Initialise();
	const auto document = InstallPortalFixture(fixture.Render, false, separateCaptures);
	const render::SceneTarget target{WIDTH, HEIGHT};
	const core::Vector3 translation{DESTINATION_X, 32, 32};
	const std::array destination{
		Plane(1, translation + core::Vector3{-10, 0, -4}, 10, 20, {0.8f, 0.2f, 0.1f}),
		Plane(2, translation + core::Vector3{10, 0, -4}, 10, 20, {0.1f, 0.6f, 0.8f})
	};
	auto pane = Plane(3, {}, HALF_WIDTH, HALF_HEIGHT, {0.3f, 0.3f, 0.3f});
	pane.Surface = 0;
	std::vector<scene::DrawInstance> instances(destination.begin(), destination.end());
	instances.push_back(pane);
	render::PortalView portal;
	portal.Normal = {0, 0, 1};
	portal.First = {HALF_WIDTH, 0, 0};
	portal.Second = {0, HALF_HEIGHT, 0};
	portal.Warp.Frame.Position = translation;
	std::array<render::View, 2> views;
	for (size_t index = 0; index < views.size(); ++index) {
		auto &view = views[index];
		view.Slot = index;
		view.World = 19020 + index;
		view.WorldName = core::Name(index == 0 ? "weather.portal" : "weather.portal.direct");
		view.Pipeline = core::Name("portal.fixture.pbr");
		view.Target = &target;
		view.Camera.FieldOfViewRadians = 1.0471975512f;
		view.Camera.NearPlane = .1f;
		view.Camera.FarPlane = 64;
		view.CameraCut = true;
		view.OverrideLighting = true;
		view.Lighting.Ambient = {.75f, .75f, .75f};
		view.Lighting.OutdoorAmbient = {};
		view.Lighting.Direct = {};
		view.Lighting.FogStart = 1000;
		view.Lighting.FogEnd = 1001;
		auto &environment = view.Lighting.EnvironmentState;
		environment.HasClouds = environment.HasWeatherCompute = environment.HasWeatherClock = true;
		environment.Weather.Mode =
			pendingStateful ? scene::WeatherMode::Stateful : scene::WeatherMode::Procedural;
		environment.CloudLayer.Colour = {.8f, .1f, .05f};
		environment.CloudLayer.Cover = environment.CloudLayer.Density = 1;
		environment.Weather.CellSizeMetres = 2;
		environment.Weather.ExtentMetres = {256, 32, 64};
		environment.Weather.BaseHeightMetres = 24;
		environment.Weather.ThicknessMetres = 16;
		environment.Weather.Coverage = 1;
		environment.Weather.VapourMixingRatio = .029f;
		environment.Weather.BaseTemperatureCelsius = -50;
		environment.Weather.FeatureCells = 8;
		environment.Weather.WindMetresPerSecond = {};
		environment.Weather.Seed = 17;
		environment.Weather.LodError = .0001f;
		environment.Weather.ShadowsEnabled = false;
		environment.Clock.Tick = environment.Clock.AnchorTick = environment.Clock.PhaseTick = 123;
		environment.Clock.WindQ20 = {};
	}
	views[0].Instances = instances;
	views[0].Portals = std::span(&portal, 1);
	views[1].Instances = destination;
	render::OverlayImage overlay;
	const auto capture = [&](size_t slot) {
		return CaptureResource(
			fixture.Render, core::Name("tonemapped"), slot, WIDTH, HEIGHT, ImageFormat::Rgba8Unorm
		);
	};
	const auto scratchCreations = [] {
		const auto count = core::Metrics::Get("render.weather.capture_scratch_image_creations");
		return count ? count->Value : 0.0;
	};
	bool firstCapture = true;
	for (const auto &sample :
		 {CameraSample{"weather-front", {0, 0, 4}}, CameraSample{"weather-off-centre", {1.1f, .6f, 4}}}) {
		views[0].CameraFrame = core::CFrame::LookAt(sample.Eye, sample.Aim);
		views[1].CameraFrame = views[0].CameraFrame;
		views[1].CameraFrame.Position = views[1].CameraFrame.Position + translation;
		for (auto &view : views) {
			view.Damage.Scene = true;
			view.Lighting.EnvironmentState.Weather.Enabled = false;
		}
		REQUIRE(fixture.Render.Render(views, overlay, nullptr, false).Submitted);
		const auto clearPortal = capture(0);
		const auto clearDirect = capture(1);
		for (auto &view : views)
			view.Lighting.EnvironmentState.Weather.Enabled = true;
		// The source aperture lies below the slab. Only a destination capture can
		// put clouds in its opening; the direct oracle samples identical world coordinates.
		auto baseline = views[0];
		baseline.Portals = {};
		REQUIRE(fixture.Render.Render(std::span(&baseline, 1), overlay, nullptr, false).Submitted);
		const auto before = capture(0);
		const double scratchBefore = scratchCreations();
		const auto frame = fixture.Render.Render(views, overlay, nullptr, false);
		REQUIRE(frame.Submitted);
		REQUIRE(frame.PortalPasses > 0);
		CHECK(
			scratchCreations() - scratchBefore ==
			(firstCapture ? (pendingStateful ? 1 : 4) + (separateCaptures ? 1 : 0) : 0)
		);
		firstCapture = false;
		const auto unfolded = capture(1);
		const auto actual = capture(0);
		size_t changedDirect = 0, changedPortal = 0;
		const double tangent = std::tan(views[0].Camera.FieldOfViewRadians / 2);
		for (uint32_t y = 0; y < HEIGHT; ++y)
			for (uint32_t x = 0; x < WIDTH; ++x) {
				const core::Vector3 local{
					static_cast<float>((2 * (x + .5) / WIDTH - 1) * tangent * WIDTH / HEIGHT),
					static_cast<float>((1 - 2 * (y + .5) / HEIGHT) * tangent),
					-1
				};
				const auto ray = views[0].CameraFrame.VectorToWorldSpace(local);
				if (std::abs(ray.Z) < 1e-6f) continue;
				const float distance = -sample.Eye.Z / ray.Z;
				const auto aperture = sample.Eye + ray * distance;
				if (distance <= 0 || std::abs(aperture.X) >= HALF_WIDTH - .08f ||
					std::abs(aperture.Y) >= HALF_HEIGHT - .08f)
					continue;
				const auto changed = [&](const CapturedImage &clear, const CapturedImage &cloudy) {
					for (size_t channel = 0; channel < 3; ++channel)
						if (std::abs(
								std::to_integer<int>(
									clear.Bytes[y * clear.RowStrideBytes + x * 4 + channel]
								) -
								std::to_integer<int>(
									cloudy.Bytes[y * cloudy.RowStrideBytes + x * 4 + channel]
								)
							) > 2)
							return true;
					return false;
				};
				changedDirect += changed(clearDirect, unfolded);
				changedPortal += changed(clearPortal, actual);
			}
		INFO(
			sample.Name << " changed aperture pixels direct=" << changedDirect << " portal=" << changedPortal
		);
		CHECK(changedDirect > 30);
		CHECK(changedPortal > 30);
		CheckOpening(
			fixture.Render,
			sample,
			.75f,
			document,
			views[0],
			-4,
			before,
			unfolded,
			actual,
			destination,
			destination,
			// The cloud march jitters its samples per pixel, and a capture's
			// pixels are not the direct view's. The fine clipmap levels give
			// clouds sharper edges, so a handful of edge pixels land just past
			// two codes; the opening as a whole must still match.
			16
		);
	}
}

TEST_CASE(
	"postprocess grades stay within each view's content owner", "[render][gpu][postprocess-owner-draw][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	InstallPortalFixture(fixture.Render);
	const core::Name first("grade:first"), second("grade:second"), name("grade.common");
	render::ShaderCompiler compiler;
	const auto compile = [&](const char *colour) {
		const auto source =
			std::string("#version 450\nlayout(location=0) out vec4 colour;\nvoid main(){colour=") + colour +
			";}\n";
		auto result = compiler.Compile(source, render::ShaderStage::Fragment, "grade-owner.frag");
		INFO(result.Error);
		REQUIRE_FALSE(result.Failed);
		return result.SpirV;
	};
	const auto red = compile("vec4(1,0,0,1)");
	const auto green = compile("vec4(0,1,0,1)");
	REQUIRE(fixture.Render.SetPostProcessShader(name, red));
	REQUIRE(fixture.Render.SetPostProcessShader(name, red, first));
	const auto acceptedResources = fixture.Render.ResourceRevision();
	REQUIRE(fixture.Render.SetPostProcessShader(name, red, first));
	CHECK(fixture.Render.ResourceRevision() == acceptedResources);
	REQUIRE(fixture.Render.SetPostProcessShader(name, green, second));
	CHECK_FALSE(fixture.Render.PostProcessShaderName(core::Name("absent")).IsValid());
	render::SceneTarget target{WIDTH, HEIGHT};
	std::array<render::View, 2> views;
	for (size_t slot = 0; slot < views.size(); ++slot) {
		auto &view = views[slot];
		view.World = 970 + slot;
		view.WorldName = slot == 0 ? first : second;
		view.Slot = slot;
		view.Target = &target;
		view.Pipeline = core::Name("portal.fixture.pbr");
		view.CameraFrame = core::CFrame::LookAt({0, 0, 4}, {});
		view.Camera.NearPlane = .1f;
		view.Camera.FarPlane = 64;
		view.OverrideLighting = true;
	}
	render::OverlayImage overlay;
	const auto draw = [&] { fixture.Render.Render(views, overlay, nullptr, false); };
	const auto capture = [&](size_t slot) {
		return CaptureResource(
			fixture.Render, core::Name("tonemapped"), slot, WIDTH, HEIGHT, ImageFormat::Rgba8Unorm
		);
	};
	draw();
	const auto expectedRed = capture(0);
	REQUIRE(fixture.Render.SetPostProcessShader(name, green));
	draw();
	const auto expectedGreen = capture(0);
	REQUIRE_FALSE(CompareImages(expectedRed.View(), expectedGreen.View()).Passed());
	views[0].ContentOwner = first;
	views[1].ContentOwner = second;
	for (auto &view : views)
		view.Damage = {};
	draw();
	CHECK(CompareImages(expectedRed.View(), capture(0).View()).Passed());
	CHECK(CompareImages(expectedGreen.View(), capture(1).View()).Passed());
	std::swap(views[0].ContentOwner, views[1].ContentOwner);
	draw();
	CHECK(CompareImages(expectedGreen.View(), capture(0).View()).Passed());
	CHECK(CompareImages(expectedRed.View(), capture(1).View()).Passed());
	CHECK_FALSE(fixture.Render.SetPostProcessShader(name, {}, first));
	draw();
	CHECK(CompareImages(expectedRed.View(), capture(1).View()).Passed());
	REQUIRE(fixture.Render.SetPostProcessShader(name, green, first));
	draw();
	CHECK(CompareImages(expectedGreen.View(), capture(1).View()).Passed());
	fixture.Render.ClearPostProcessShader(first);
	draw();
	const auto missing = capture(1);
	CHECK_FALSE(CompareImages(expectedGreen.View(), missing.View()).Passed());
	CHECK(CompareImages(expectedGreen.View(), capture(0).View()).Passed());
	REQUIRE(fixture.Render.SetPostProcessShader(name, red, first));
	draw();
	CHECK(CompareImages(expectedRed.View(), capture(1).View()).Passed());
	fixture.Render.DropContentOwner(first);
	CHECK_FALSE(fixture.Render.PostProcessShaderName(first).IsValid());
	CHECK(fixture.Render.PostProcessShaderName(second) == name);
	CHECK(fixture.Render.PostProcessShaderName() == name);
	draw();
	CHECK(CompareImages(missing.View(), capture(1).View()).Passed());
	CHECK(CompareImages(expectedGreen.View(), capture(0).View()).Passed());
	gui::RegisterGuiClasses();
	scene::RegisterSceneClasses();
	ecs::Store prepared("prepared.grade");
	const auto source = prepared.CreateInstance(scene::ShaderScriptClass(), name.Text());
	scene::SetPostProcessShader(prepared, name);
	REQUIRE(
		scene::SetShaderSource(
			prepared,
			source,
			"#version 450\nlayout(location=0) out vec4 colour;\nvoid main(){colour=vec4(1,0,0,1);}"
		)
	);
	render::ShaderLibrary library;
	const auto prepare = [&] {
		return render::PrepareWorldShaders(prepared, first, library, fixture.Render);
	};
	CHECK(prepare());
	CHECK_FALSE(prepare());
	CHECK_FALSE(fixture.Render.HasShader(name, first));
	draw();
	CHECK(CompareImages(expectedRed.View(), capture(1).View()).Passed());
	CHECK(CompareImages(expectedGreen.View(), capture(0).View()).Passed());
	REQUIRE(
		scene::SetShaderSource(
			prepared,
			source,
			"#version 450\nlayout(location=0) out vec4 colour;\nvoid main(){colour=vec4(0,1,0,1);}"
		)
	);
	library.Refresh(prepared, first);
	library.Refresh(prepared, first);
	CHECK(prepare());
	draw();
	CHECK(CompareImages(expectedGreen.View(), capture(1).View()).Passed());
	REQUIRE(scene::SetShaderSource(prepared, source, "not a shader"));
	CHECK_FALSE(prepare());
	draw();
	CHECK(CompareImages(expectedGreen.View(), capture(1).View()).Passed());
	CHECK(render::PrepareWorldShaders(prepared, first, library, fixture.Render, nullptr, false));
	draw();
	CHECK(CompareImages(missing.View(), capture(1).View()).Passed());
	CHECK(prepare());
	draw();
	CHECK(CompareImages(expectedGreen.View(), capture(1).View()).Passed());
	prepared.Destroy(source);
	CHECK(prepare());
	draw();
	CHECK(CompareImages(missing.View(), capture(1).View()).Passed());
	CHECK(CompareImages(expectedGreen.View(), capture(0).View()).Passed());
}

TEST_CASE("interface shaders follow the submitted content owner", "[render][gpu][interface-owner-draw][.]") {
	gui::RegisterGuiClasses();
	const bool hdr = GENERATE(false, true);
	int placement = 0;
	SECTION("screen") {}
	SECTION("depth-tested spatial") {
		placement = 1;
	}
	SECTION("always-on-top spatial") {
		placement = 2;
	}
	CAPTURE(placement, hdr);
	FixtureDevice fixture;
	fixture.Initialise();
	const auto document = InstallPortalFixture(fixture.Render, hdr);
	const auto display = std::find_if(document.Edits().begin(), document.Edits().end(), [](const auto &edit) {
		return edit.Kind == graph::EditKind::AddResource && edit.Name == core::Name("display");
	});
	REQUIRE(display != document.Edits().end());
	REQUIRE(display->Format == graph::ResourceFormat::RGBA16F);
	render::InterfacePass interface;
	const auto backend = fixture.Render.Backend();
	REQUIRE(interface.Initialise(backend.Device, backend.ColourFormat));
	const core::Name first("interface:first"), second("interface:second"), name("interface.common");
	render::ShaderCompiler compiler;
	const auto sourceOf = [](const char *colour) {
		const auto source = std::string(
								"#version 450\nlayout(location=2) in vec2 canvas;\n"
								"layout(set=3,binding=0) uniform Batch { vec4 clip; } batch;\n"
								"layout(location=0) out vec4 colour;\nvoid main(){"
								"if(canvas.x<batch.clip.x || canvas.y<batch.clip.y || canvas.x>batch.clip.z "
								"|| canvas.y>batch.clip.w) discard;colour="
							) +
							colour + ";}\n";
		return source;
	};
	const auto compile = [&](const char *colour) {
		auto result =
			compiler.Compile(sourceOf(colour), render::ShaderStage::Fragment, "interface-owner.frag");
		INFO(result.Error);
		REQUIRE_FALSE(result.Failed);
		return result.SpirV;
	};
	const auto red = compile("vec4(1,0,0,1)");
	const auto green = compile("vec4(0,1,0,1)");
	REQUIRE(interface.AddShaderVariant(name, red));
	REQUIRE(interface.AddShaderVariant(name, red, first));
	REQUIRE(interface.AddShaderVariant(name, green, second));
	CHECK_FALSE(interface.HasShaderVariant(name, core::Name("absent")));
	ecs::Store world("interface.owner");
	gui::DrawCommand rectangle;
	rectangle.Bounds = {{0, 0}, {WIDTH, HEIGHT}};
	rectangle.Clip = rectangle.Bounds;
	rectangle.Clip.Max.X *= .5f;
	rectangle.Tint = {1, 1, 1};
	rectangle.Shader = name;
	if (placement != 0) {
		const auto collector = world.CreateInstance(gui::GuiClass("SurfaceGui"), "Surface");
		gui::SpatialCanvas spatial;
		spatial.Size = {WIDTH, HEIGHT};
		spatial.Origin = {-1, 1, 0};
		spatial.AxisX = {2, 0, 0};
		spatial.AxisY = {0, -2, 0};
		spatial.Normal = {0, 0, 1};
		spatial.AlwaysOnTop = placement == 2;
		world.Set(collector, spatial);
		rectangle.Collector = collector;
		rectangle.Spatial = true;
	}

	gui::DrawList list;
	list.Commands.push_back(rectangle);
	const std::array occluders{Plane(1, {0, -.6f, 1}, 2, .5f, {.2f, .3f, .4f})};
	render::SceneTarget target{WIDTH, HEIGHT};
	render::View view;
	view.CameraFrame = core::CFrame::LookAt({0, 0, 4}, {});
	view.World = 989;
	view.WorldName = core::Name("interface.world");
	view.Target = &target;
	view.Instances = occluders;
	view.Pipeline = core::Name("portal.fixture.pbr");
	render::OverlayImage overlay;
	const auto capture = [&](render::InterfacePass *selected = nullptr) {
		if (selected == nullptr) selected = &interface;
		view.Damage.GameInterface = true;
		selected->Submit(list, {WIDTH, HEIGHT}, {WIDTH, HEIGHT}, world, 71);
		fixture.Render.Render(std::span(&view, 1), overlay, selected, false);
		if (placement == 0) REQUIRE(selected->LastBatchCount() > 0);
		return CaptureResource(
			fixture.Render, core::Name("composed-image"), 0, WIDTH, HEIGHT, ImageFormat::Rgba8Unorm
		);
	};
	fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	const auto background = CaptureResource(
		fixture.Render, core::Name("composed-image"), 0, WIDTH, HEIGHT, ImageFormat::Rgba8Unorm
	);
	const auto expectedRed = capture();
	REQUIRE(interface.AddShaderVariant(name, green));
	const auto expectedGreen = capture();
	REQUIRE_FALSE(CompareImages(expectedRed.View(), expectedGreen.View()).Passed());
	const auto matchesBackground = [&](uint32_t x, uint32_t y) {
		const size_t offset = y * expectedGreen.RowStrideBytes + x * 4;

		return std::equal(
			expectedGreen.Bytes.begin() + offset,
			expectedGreen.Bytes.begin() + offset + 4,
			background.Bytes.begin() + offset
		);
	};
	CHECK_FALSE(matchesBackground(WIDTH / 2 - 4, HEIGHT / 2));
	CHECK(matchesBackground(WIDTH / 2 + 4, HEIGHT / 2));
	CHECK(matchesBackground(WIDTH / 2 - 4, HEIGHT / 2 + 8) == (placement == 1));

	interface.SetContentOwner(first);
	CHECK(CompareImages(expectedRed.View(), capture().View()).Passed());
	CHECK(interface.LastUploadedBytes() == 0);
	interface.SetContentOwner(second);
	CHECK(CompareImages(expectedGreen.View(), capture().View()).Passed());
	CHECK(interface.LastUploadedBytes() == 0);
	interface.SetContentOwner(first);
	CHECK_FALSE(interface.AddShaderVariant(name, {}, first));
	CHECK(CompareImages(expectedRed.View(), capture().View()).Passed());
	REQUIRE(interface.AddShaderVariant(name, green, first));
	CHECK(CompareImages(expectedGreen.View(), capture().View()).Passed());
	REQUIRE(interface.DropShaderVariant(name, first));
	const auto missing = capture();
	CHECK_FALSE(CompareImages(expectedGreen.View(), missing.View()).Passed());
	CHECK(interface.HasShaderVariant(name, second));
	CHECK(interface.HasShaderVariant(name));
	REQUIRE(interface.AddShaderVariant(name, red, first));
	CHECK(CompareImages(expectedRed.View(), capture().View()).Passed());
	CHECK(interface.DropContentOwner({}) == 0);
	CHECK(interface.DropContentOwner(first) == 1);
	CHECK(interface.DropContentOwner(first) == 0);
	CHECK(CompareImages(missing.View(), capture().View()).Passed());
	interface.SetContentOwner(second);
	CHECK(CompareImages(expectedGreen.View(), capture().View()).Passed());
	CHECK(interface.HasShaderVariant(name));

	const auto source = world.CreateInstance(scene::ShaderScriptClass(), name.Text());
	REQUIRE(scene::SetShaderSource(world, source, sourceOf("vec4(1,0,0,1)")));
	const auto label = world.CreateInstance(gui::GuiClass("ImageLabel"), "ShaderDemand");
	world.GetMutable<gui::Picture>(label)->Shader = name;
	render::ShaderLibrary library;
	const std::array demand{name};
	REQUIRE(library.Refresh(world, first) == 1);
	REQUIRE(library.Refresh(world, first) == 0);
	REQUIRE(library.Changed().empty());
	CHECK(interface.RefreshShaders(demand, library, first) == 1);
	interface.SetContentOwner(first);
	CHECK(CompareImages(expectedRed.View(), capture().View()).Passed());
	CHECK(interface.RefreshShaders(demand, library, first) == 0);

	render::InterfacePass lagging;
	REQUIRE(lagging.Initialise(backend.Device, backend.ColourFormat));
	lagging.SetContentOwner(first);
	CHECK(render::PrepareWorldShaders(world, first, library, fixture.Render, &lagging));
	CHECK_FALSE(fixture.Render.HasShader(name, first));
	CHECK(CompareImages(expectedRed.View(), capture(&lagging).View()).Passed());
	CHECK(render::PrepareWorldShaders(world, second, library, fixture.Render, &lagging));
	const auto warmedResources = fixture.Render.ResourceRevision();
	CHECK(render::PrepareWorldShaders(world, first, library, fixture.Render, &lagging));
	CHECK(fixture.Render.ResourceRevision() == warmedResources);
	CHECK_FALSE(render::PrepareWorldShaders(world, first, library, fixture.Render, &lagging));
	CHECK(CompareImages(expectedRed.View(), capture(&lagging).View()).Passed());
	CHECK(lagging.LastUploadedBytes() == 0);

	REQUIRE(scene::SetShaderSource(world, source, sourceOf("vec4(0,1,0,1)")));
	REQUIRE(library.Refresh(world, first) == 1);
	CHECK(interface.RefreshShaders(demand, library, first) == 1);
	REQUIRE(library.Refresh(world, first) == 0);
	CHECK(lagging.RefreshShaders(demand, library, first) == 1);
	CHECK(CompareImages(expectedGreen.View(), capture(&lagging).View()).Passed());
	CHECK(lagging.RefreshShaders(demand, library, first) == 0);
	REQUIRE(scene::SetShaderSource(world, source, "not a shader"));
	CHECK(library.Refresh(world, first) == 0);
	CHECK(lagging.RefreshShaders(demand, library, first) == 0);
	CHECK(CompareImages(expectedGreen.View(), capture(&lagging).View()).Passed());
	CHECK(interface.RefreshShaders({}, library, first) == 1);
	CHECK_FALSE(interface.HasShaderVariant(name, first));
	CHECK(interface.HasShaderVariant(name, second));
	CHECK(lagging.HasShaderVariant(name, first));
	CHECK(interface.RefreshShaders(demand, library, first) == 1);
	CHECK(CompareImages(expectedGreen.View(), capture().View()).Passed());
	world.Destroy(source);
	REQUIRE(library.Refresh(world, first) == 1);
	REQUIRE(library.Refresh(world, first) == 0);
	CHECK(lagging.RefreshShaders(demand, library, first) == 1);
	CHECK_FALSE(lagging.HasShaderVariant(name, first));
	CHECK(CompareImages(missing.View(), capture(&lagging).View()).Passed());
}

TEST_CASE(
	"weather clouds reflect inside a horizontal mirror without leaking outside",
	"[render][gpu][weather][mirror][.]"
) {
	const bool separateCaptures = GENERATE(false, true);
	INFO("separate captures=" << separateCaptures);
	FixtureDevice fixture;
	fixture.Initialise();
	REQUIRE(
		fixture.Render.Backend().ColourFormat == static_cast<uint32_t>(SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM)
	);
	InstallPortalFixture(fixture.Render, false, separateCaptures);
	fixture.Render.SetSurfaceBounces(1);
	const render::SceneTarget target{WIDTH, HEIGHT};
	constexpr float MIRROR_HALF_SIZE = 3;
	auto pane = Plane(1, {}, MIRROR_HALF_SIZE, MIRROR_HALF_SIZE, {1, 1, 1});
	pane.Frame = core::CFrame::Angles(-1.5707963268f, 0, 0);
	pane.Surface = 0;
	const std::array instances{pane};
	render::View view;
	view.World = 19137;
	view.WorldName = core::Name("weather.mirror.fixture");
	view.Pipeline = core::Name("portal.fixture.pbr");
	view.Target = &target;
	view.Instances = instances;
	view.CameraFrame = core::CFrame::LookAt({0, 6, 8}, {});
	view.Camera.FieldOfViewRadians = .872664626f;
	view.Camera.NearPlane = .1f;
	view.Camera.FarPlane = 512;
	view.CameraCut = true;
	view.OverrideLighting = true;
	view.Lighting.Ambient = {.75f, .75f, .75f};
	view.Lighting.OutdoorAmbient = {};
	view.Lighting.Direct = {};
	view.Lighting.FogStart = 1000;
	view.Lighting.FogEnd = 1001;
	auto &environment = view.Lighting.EnvironmentState;
	environment.HasClouds = environment.HasWeatherCompute = environment.HasWeatherClock = true;
	environment.CloudLayer.Colour = {1, .04f, .02f};
	environment.CloudLayer.Cover = environment.CloudLayer.Density = 1;
	environment.CloudVolume.Steps = 32;
	environment.Weather.CellSizeMetres = 2;
	environment.Weather.ExtentMetres = {256, 64, 256};
	environment.Weather.BaseHeightMetres = 24;
	environment.Weather.ThicknessMetres = 16;
	environment.Weather.Coverage = 1;
	environment.Weather.VapourMixingRatio = .029f;
	environment.Weather.BaseTemperatureCelsius = -50;
	environment.Weather.FeatureCells = 8;
	environment.Weather.WindMetresPerSecond = {};
	environment.Weather.Seed = 17;
	environment.Weather.LodError = .0001f;
	environment.Weather.ShadowsEnabled = false;
	environment.Clock.Tick = environment.Clock.AnchorTick = environment.Clock.PhaseTick = 123;
	environment.Clock.Paused = true;
	environment.Clock.WindQ20 = {};
	const scene::SurfacePane geometry{
		.Centre = {},
		.Normal = {0, 1, 0},
		.First = {MIRROR_HALF_SIZE, 0, 0},
		.Second = {0, 0, -MIRROR_HALF_SIZE}
	};
	const auto reflected = scene::ReflectCamera(geometry, view.CameraFrame, {});
	REQUIRE(reflected.Renders);
	render::SurfaceView surface;
	surface.Frame = reflected.Frame;
	surface.Projection = scene::SurfaceProjection(reflected.Lens, reflected.Frame);
	surface.PaneCentre = geometry.Centre;
	surface.PaneNormal = geometry.Normal;
	surface.PaneFirst = geometry.First;
	surface.PaneSecond = geometry.Second;
	surface.Width = WIDTH;
	surface.Height = HEIGHT;
	view.Surfaces = std::span(&surface, 1);
	render::OverlayImage overlay;
	static constexpr std::array<std::string_view, 4> metricNames{
		"render.weather.capture_views",
		"render.weather.capture_canonical_fallbacks",
		"render.weather.ray_dispatches",
		"render.weather.reconstruct_dispatches"
	};
	constexpr std::array<std::string_view, 3> captureLabels{"disabled", "enabled", "restored"};
	struct CaptureMetricSample {
		std::array<std::optional<core::Counter>, metricNames.size()> Before;
		std::array<std::optional<core::Counter>, metricNames.size()> After;
		uint32_t SurfacePasses = 0;
	};
	std::array<CaptureMetricSample, captureLabels.size()> captureMetrics{};
	size_t captureIndex = 0;
	const auto readWeatherMetrics = [&] {
		std::array<std::optional<core::Counter>, metricNames.size()> values{};
		for (size_t index = 0; index < metricNames.size(); ++index)
			values[index] = core::Metrics::Get(metricNames[index]);
		return values;
	};
	const auto appendMetricDiagnostic = [&](std::ostringstream &out,
											size_t index,
											const std::optional<core::Counter> &before,
											const std::optional<core::Counter> &after) {
		const double beforeValue = before ? before->Value : 0.0;
		const double afterValue = after ? after->Value : 0.0;
		out << ' ' << metricNames[index] << "={before:" << beforeValue << ",after:" << afterValue
			<< ",delta:";
		if (afterValue < beforeValue)
			out << "reset";
		else
			out << afterValue - beforeValue;
		out << '}';
	};
	const auto capture = [&](bool enabled) {
		auto &metrics = captureMetrics[captureIndex++];
		metrics.Before = readWeatherMetrics();
		environment.Weather.Enabled = enabled;
		view.Damage.Scene = true;
		const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		metrics.SurfacePasses = frame.SurfacePasses;
		metrics.After = readWeatherMetrics();
		std::ostringstream captureDiagnostic;
		const size_t labelIndex = captureIndex - 1;
		captureDiagnostic << "capture=" << captureLabels[labelIndex]
						  << " counter_scope=whole_render SurfacePasses=" << metrics.SurfacePasses;
		for (size_t metricIndex = 0; metricIndex < metricNames.size(); ++metricIndex)
			appendMetricDiagnostic(
				captureDiagnostic, metricIndex, metrics.Before[metricIndex], metrics.After[metricIndex]
			);
		INFO(captureDiagnostic.str());
		REQUIRE(frame.Submitted);
		REQUIRE(frame.SurfacePasses > 0);
		return CaptureResource(
			fixture.Render, core::Name("tonemapped"), view.Slot, WIDTH, HEIGHT, ImageFormat::Bgra8Unorm
		);
	};
	const auto disabled = capture(false);
	const auto enabled = capture(true);
	const auto restored = capture(false);
	struct RgbRange {
		std::array<int, 3> Minimum{255, 255, 255};
		std::array<int, 3> Maximum{};
	};
	std::array<RgbRange, captureLabels.size()> interiorRgbRanges{};
	std::array<int, 3> maxPairwiseRgbChange{};
	constexpr std::array<size_t, 3> rgbChannels{2, 1, 0};
	int minimumRedGain = 255;
	int maximumRedGain = -255;
	int maximumEnabledRedGreen = -255;
	size_t changedInteriorPixels = 0;
	size_t redGainPixels = 0;
	size_t redDominantPixels = 0;
	size_t interior = 0, exterior = 0, reflectedCloudPixels = 0;
	int exteriorDifference = 0;
	const double tangent = std::tan(view.Camera.FieldOfViewRadians * .5);
	for (uint32_t y = 0; y < HEIGHT; ++y)
		for (uint32_t x = 0; x < WIDTH; ++x) {
			const core::Vector3 local{
				static_cast<float>((2 * (x + .5) / WIDTH - 1) * tangent * WIDTH / HEIGHT),
				static_cast<float>((1 - 2 * (y + .5) / HEIGHT) * tangent),
				-1
			};
			const auto ray = view.CameraFrame.VectorToWorldSpace(local);
			// Every primary ray points below the elevated slab. Only reflection can show it.
			REQUIRE(ray.Y < 0);
			const float distance = -view.CameraFrame.Position.Y / ray.Y;
			const auto aperture = view.CameraFrame.Position + ray * distance;
			if (std::abs(std::abs(aperture.X) - MIRROR_HALF_SIZE) < .08f ||
				std::abs(std::abs(aperture.Z) - MIRROR_HALF_SIZE) < .08f)
				continue;
			const bool inside =
				std::abs(aperture.X) < MIRROR_HALF_SIZE && std::abs(aperture.Z) < MIRROR_HALF_SIZE;
			const size_t at = y * enabled.RowStrideBytes + x * 4;
			if (inside) {
				++interior;
				const std::array<std::array<int, 3>, captureLabels.size()> rgb{
					{{{std::to_integer<int>(disabled.Bytes[at + rgbChannels[0]]),
					   std::to_integer<int>(disabled.Bytes[at + rgbChannels[1]]),
					   std::to_integer<int>(disabled.Bytes[at + rgbChannels[2]])}},
					 {{std::to_integer<int>(enabled.Bytes[at + rgbChannels[0]]),
					   std::to_integer<int>(enabled.Bytes[at + rgbChannels[1]]),
					   std::to_integer<int>(enabled.Bytes[at + rgbChannels[2]])}},
					 {{std::to_integer<int>(restored.Bytes[at + rgbChannels[0]]),
					   std::to_integer<int>(restored.Bytes[at + rgbChannels[1]]),
					   std::to_integer<int>(restored.Bytes[at + rgbChannels[2]])}}}
				};
				for (size_t image = 0; image < rgb.size(); ++image)
					for (size_t channel = 0; channel < rgb[image].size(); ++channel) {
						interiorRgbRanges[image].Minimum[channel] =
							std::min(interiorRgbRanges[image].Minimum[channel], rgb[image][channel]);
						interiorRgbRanges[image].Maximum[channel] =
							std::max(interiorRgbRanges[image].Maximum[channel], rgb[image][channel]);
						for (size_t other = image + 1; other < rgb.size(); ++other)
							maxPairwiseRgbChange[channel] = std::max(
								maxPairwiseRgbChange[channel],
								std::abs(rgb[image][channel] - rgb[other][channel])
							);
					}
				const int redGain = rgb[1][0] - rgb[0][0];
				const int enabledRedGreen = rgb[1][0] - rgb[1][1];
				minimumRedGain = std::min(minimumRedGain, redGain);
				maximumRedGain = std::max(maximumRedGain, redGain);
				maximumEnabledRedGreen = std::max(maximumEnabledRedGreen, enabledRedGreen);
				bool changed = false;
				for (size_t channel = 0; channel < 3; ++channel)
					changed = changed || std::abs(rgb[1][channel] - rgb[0][channel]) > 2;
				changedInteriorPixels += changed ? 1u : 0u;
				redGainPixels += redGain > 10 ? 1u : 0u;
				redDominantPixels += enabledRedGreen > 10 ? 1u : 0u;
				const int red = std::to_integer<int>(enabled.Bytes[at + 2]);
				const int green = std::to_integer<int>(enabled.Bytes[at + 1]);
				if (red > std::to_integer<int>(disabled.Bytes[at + 2]) + 10 && red > green + 10)
					++reflectedCloudPixels;
			} else {
				++exterior;
				for (size_t channel = 0; channel < 3; ++channel)
					exteriorDifference = std::max(
						exteriorDifference,
						std::abs(
							std::to_integer<int>(enabled.Bytes[at + channel]) -
							std::to_integer<int>(disabled.Bytes[at + channel])
						)
					);
			}
		}
	std::ostringstream diagnostic;
	diagnostic << "weather mirror diagnostics separate_captures=" << separateCaptures
			   << " counter_scope=whole_render";
	for (size_t captureIndex = 0; captureIndex < captureMetrics.size(); ++captureIndex) {
		const auto &metrics = captureMetrics[captureIndex];
		diagnostic << "\n capture=" << captureLabels[captureIndex]
				   << " counter_scope=whole_render SurfacePasses=" << metrics.SurfacePasses;
		for (size_t metricIndex = 0; metricIndex < metricNames.size(); ++metricIndex)
			appendMetricDiagnostic(
				diagnostic, metricIndex, metrics.Before[metricIndex], metrics.After[metricIndex]
			);
	}
	diagnostic << "\n interior_rgb_stats rgb_units=rgb8_code";
	for (size_t image = 0; image < captureLabels.size(); ++image) {
		diagnostic << ' ' << captureLabels[image] << "_rgb_min=" << interiorRgbRanges[image].Minimum[0] << ','
				   << interiorRgbRanges[image].Minimum[1] << ',' << interiorRgbRanges[image].Minimum[2] << ' '
				   << captureLabels[image] << "_rgb_max=" << interiorRgbRanges[image].Maximum[0] << ','
				   << interiorRgbRanges[image].Maximum[1] << ',' << interiorRgbRanges[image].Maximum[2];
	}
	diagnostic << " max_pairwise_rgb_change=" << maxPairwiseRgbChange[0] << ',' << maxPairwiseRgbChange[1]
			   << ',' << maxPairwiseRgbChange[2] << " red_gain_enabled_minus_disabled=" << minimumRedGain
			   << ".." << maximumRedGain << " max_enabled_red_minus_green=" << maximumEnabledRedGreen
			   << " changed_interior_pixels_gt2=" << changedInteriorPixels
			   << " red_gain_pixels_gt10=" << redGainPixels
			   << " red_dominant_pixels_gt10=" << redDominantPixels;
	const std::string diagnosticText = diagnostic.str();
	INFO(diagnosticText);
	if (const char *diagnostics = std::getenv("MONO_WEATHER_MIRROR_DIAGNOSTICS");
		diagnostics != nullptr && std::string_view(diagnostics) == "1")
		std::cerr << diagnosticText << '\n';
	INFO("interior=" << interior << " exterior=" << exterior << " clouds=" << reflectedCloudPixels);
	REQUIRE(interior > 100);
	REQUIRE(exterior > 100);
	CHECK(reflectedCloudPixels > 30);
	CHECK(exteriorDifference <= 2);
	ImageTolerance tolerance;
	tolerance.Absolute = 2.0 / 255;
	CheckImage(
		fixture.Render,
		separateCaptures ? "weather-mirror-separate-restored" : "weather-mirror-mixed-restored",
		"tonemapped",
		"fixed weather tick123; horizontal mirror; cloud slab24..40m; weather disabled after capture",
		disabled.View(),
		restored.View(),
		tolerance
	);
}

TEST_CASE("device particles reach portal and mirror captures", "[render][gpu][surface-particles][.]") {
	const bool mirror = GENERATE(false, true);
	const bool separateCaptures = GENERATE(false, true);
	FixtureDevice fixture;
	fixture.Initialise();
	InstallPortalFixture(fixture.Render, true, separateCaptures);
	const render::SceneTarget target{WIDTH, HEIGHT};
	// Mirrors multiply the captured image by their pane tint; portals preserve its colour.
	auto pane = Plane(1, {0, 1, 0}, HALF_WIDTH, HALF_HEIGHT, mirror ? core::Color3{1, 1, 1} : core::Color3{});
	pane.Surface = 0;
	const std::array instances{pane};
	render::PortalView portal;
	portal.Centre = pane.Frame.Position;
	portal.Normal = {0, 0, 1};
	portal.First = {HALF_WIDTH, 0, 0};
	portal.Second = {0, HALF_HEIGHT, 0};
	portal.Warp.Frame.Position = {DESTINATION_X, 0, 0};
	render::SurfaceView surface;
	surface.PaneCentre = portal.Centre;
	surface.PaneNormal = portal.Normal;
	surface.PaneFirst = portal.First;
	surface.PaneSecond = portal.Second;
	surface.Width = WIDTH;
	surface.Height = HEIGHT;
	render::View view;
	view.World = 14901;
	view.WorldName = core::Name("portal.fixture.device-particles");
	view.Pipeline = core::Name("portal.fixture.pbr");
	view.Target = &target;
	view.CameraFrame = core::CFrame::LookAt({0, 1, 4}, {0, 1, 0});
	view.Camera.NearPlane = .1f;
	view.Camera.FarPlane = 256;
	view.Instances = instances;
	view.OverrideLighting = true;
	view.Lighting.Ambient = {1, 1, 1};
	view.Lighting.OutdoorAmbient = view.Lighting.Ambient;
	view.Lighting.Direct = {};
	if (mirror) {
		const scene::SurfacePane geometry{
			.Centre = portal.Centre, .Normal = portal.Normal, .First = portal.First, .Second = portal.Second
		};
		const auto reflected = scene::ReflectCamera(geometry, view.CameraFrame, {});
		REQUIRE(reflected.Renders);
		surface.Frame = reflected.Frame;
		surface.Projection = scene::SurfaceProjection(reflected.Lens, reflected.Frame);
		view.Surfaces = std::span(&surface, 1);
		fixture.Render.SetSurfaceBounces(1);
	} else {
		view.Portals = std::span(&portal, 1);
	}
	render::OverlayImage overlay;
	const auto capture = [&] {
		view.Damage.Scene = true;
		const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		CHECK((mirror ? frame.SurfacePasses > 0 : frame.PortalPasses > 0));
		return CapturePresentationResource(fixture.Render, core::Name("tonemapped"), 0, WIDTH, HEIGHT);
	};
	const auto empty = capture();
	view.GpuParticles.emplace();
	auto &field = view.GpuParticles->Field;
	field.RequestedCount = 262144;
	field.Layers = static_cast<uint8_t>(scene::GpuParticleLayer::First);
	field.VelocityResponse = 0;
	field.Styles[0].Colour = {1, 0, 0};
	field.Styles[0].Alpha = .8f;
	field.Styles[0].Size = .25f;
	// The source is behind the primary eye for a mirror and outside its
	// frustum for a portal, so only a real capture can add aperture pixels.
	for (uint32_t sample = 0; sample < 64; ++sample) {
		const core::Vector3 position{
			(mirror ? 0 : DESTINATION_X) + static_cast<float>(sample % 8) * .16f - .56f,
			.44f + static_cast<float>(sample / 8) * .16f,
			mirror ? 6.0f : -2.0f
		};
		field.SpawnSamples.push_back({position, 15, {}, 0});
	}
	const auto populated = capture();
	size_t redPixels = 0;
	for (uint32_t y = 32; y < 65; ++y) {
		for (uint32_t x = 35; x < 95; ++x) {
			const size_t at = y * populated.RowStrideBytes + x * 4;
			const int red = std::to_integer<int>(populated.Bytes[at]);
			const int green = std::to_integer<int>(populated.Bytes[at + 1]);
			const int before = std::to_integer<int>(empty.Bytes[at]);
			if (red > green + 10 && red > before + 10) ++redPixels;
		}
	}
	INFO("mirror=" << mirror << " separate=" << separateCaptures << " particle pixels=" << redPixels);
	CHECK(redPixels > 30);
}

TEST_CASE("editor ground grid reaches portal and mirror captures", "[render][gpu][surface-grid][.]") {
	const bool mirror = GENERATE(false, true);
	const bool separateCaptures = GENERATE(false, true);
	FixtureDevice fixture;
	fixture.Initialise();
	// Exact roundtrips cover current-frame recursion, without prior-frame feedback at the cutoff.
	InstallPortalFixture(fixture.Render, true, separateCaptures, true);
	const render::SceneTarget target{WIDTH, HEIGHT};
	auto pane = Plane(1, {0, 1, 0}, HALF_WIDTH, HALF_HEIGHT, mirror ? core::Color3{1, 1, 1} : core::Color3{});
	pane.Surface = 0;
	std::vector instances{pane};
	std::vector<render::SurfaceView> mirrors;
	render::PortalView portal;
	portal.Centre = pane.Frame.Position;
	portal.Normal = {0, 0, 1};
	portal.First = {HALF_WIDTH, 0, 0};
	portal.Second = {0, HALF_HEIGHT, 0};
	portal.Warp.Frame.Position = {DESTINATION_X, 0, 0};
	render::SurfaceView surface;
	surface.PaneCentre = portal.Centre;
	surface.PaneNormal = portal.Normal;
	surface.PaneFirst = portal.First;
	surface.PaneSecond = portal.Second;
	surface.Width = WIDTH;
	surface.Height = HEIGHT;
	render::View view;
	view.Pipeline = core::Name("portal.fixture.pbr");
	view.Target = &target;
	view.CameraFrame = core::CFrame::LookAt({0, 2, 4}, {0, 1, 0});
	view.Camera.FieldOfViewRadians = 1.0471975512f;
	view.Camera.NearPlane = .1f;
	view.Camera.FarPlane = 256;
	view.OverrideLighting = true;
	view.Lighting.Ambient = {.1f, .1f, .1f};
	view.Lighting.OutdoorAmbient = view.Lighting.Ambient;
	view.Lighting.Direct = {};
	view.Instances = instances;
	if (mirror) {
		const scene::SurfacePane geometry{
			.Centre = portal.Centre, .Normal = portal.Normal, .First = portal.First, .Second = portal.Second
		};
		const auto reflected = scene::ReflectCamera(geometry, view.CameraFrame, {});
		REQUIRE(reflected.Renders);
		surface.Frame = reflected.Frame;
		surface.Projection = scene::SurfaceProjection(reflected.Lens, reflected.Frame);
		mirrors.push_back(surface);
		// Behind the primary eye, but visible from the first reflected eye.
		auto opposite = geometry;
		opposite.Centre.Z = 6;
		opposite.Normal = {0, 0, -1};
		opposite.First = {.45f, 0, 0};
		opposite.Second = {0, .45f, 0};
		const auto secondEye = scene::ReflectCamera(opposite, view.CameraFrame, {});
		REQUIRE(secondEye.Renders);
		auto secondView = surface;
		secondView.Index = 1;
		secondView.Frame = secondEye.Frame;
		secondView.Projection = scene::SurfaceProjection(secondEye.Lens, secondEye.Frame);
		secondView.PaneCentre = opposite.Centre;
		secondView.PaneNormal = opposite.Normal;
		secondView.PaneFirst = opposite.First;
		secondView.PaneSecond = opposite.Second;
		mirrors.push_back(secondView);
		auto secondPane = Plane(2, opposite.Centre, .45f, .45f, {1, 1, 1});
		secondPane.Surface = 1;
		instances.push_back(secondPane);
		view.Instances = instances;
		view.Surfaces = mirrors;
		fixture.Render.SetSurfaceBounces(2);
	} else {
		view.Portals = std::span(&portal, 1);
	}
	view.Grid.Step = 1;
	view.Grid.Major = 4;
	view.Grid.Reach = 128;
	view.Grid.Colour = {1, 0, 1};
	view.Grid.Alpha = 1;
	view.Grid.AxisAlpha = 0;
	view.Grid.Offset = {mirror ? .3f : DESTINATION_X + .3f, 0, .4f};
	render::OverlayImage overlay;
	uint32_t capturedDrawCalls = 0;
	double capturedRasterPasses = 0;
	const auto rasterPasses = [] {
		const core::Name name("render.transparent.raster_passes");
		for (const auto &counter : core::Metrics::Snapshot().Counters)
			if (counter.Name == name) return counter.Value;
		return 0.0;
	};
	const auto capture = [&] {
		view.Damage.Scene = true;
		const auto rasterPassesBefore = rasterPasses();
		const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		capturedDrawCalls = frame.DrawCalls;
		capturedRasterPasses = rasterPasses() - rasterPassesBefore;
		CHECK((mirror ? frame.SurfacePasses >= 2 : frame.PortalPasses > 0));
		return CaptureResource(
			fixture.Render, core::Name("tonemapped"), 0, WIDTH, HEIGHT, ImageFormat::Rgba8Unorm
		);
	};
	const auto disabled = capture();
	CHECK(capturedRasterPasses == 0);
	view.Grid.Enabled = true;
	const auto enabled = capture();
	CHECK(capturedRasterPasses == 1);
	size_t gridPixels = 0;
	// Only the aperture interior counts. The primary grid is behind this opaque pane.
	for (uint32_t y = 50; y < 62; ++y) {
		for (uint32_t x = 45; x < 84; ++x) {
			const size_t at = y * enabled.RowStrideBytes + x * 4;
			const int red = std::to_integer<int>(enabled.Bytes[at]);
			const int before = std::to_integer<int>(disabled.Bytes[at]);
			if (red > before + 10) ++gridPixels;
		}
	}
	INFO("mirror=" << mirror << " separate=" << separateCaptures << " grid pixels=" << gridPixels);
	CHECK(gridPixels > 30);
	view.Grid.Enabled = false;
	const auto restored = capture();
	CHECK(capturedRasterPasses == 0);
	const auto disabledDrawCalls = capturedDrawCalls;
	const bool noGridLeak = restored.Bytes == disabled.Bytes;
	CHECK(noGridLeak);
	view.Grid.Enabled = true;
	view.Grid.Strength = 0;
	const auto muted = capture();
	const bool zeroStrengthHidesGrid = muted.Bytes == disabled.Bytes;
	CHECK(zeroStrengthHidesGrid);
	CHECK(capturedDrawCalls == disabledDrawCalls);
	CHECK(capturedRasterPasses == 0);
	view.Grid.Strength = 1;
	const auto reactivated = capture();
	CHECK(capturedRasterPasses == 1);
	CHECK(reactivated.Bytes == enabled.Bytes);
	if (!mirror) {
		instances.push_back(Plane(3, {DESTINATION_X, 1, -.4f}, 2, 2, {0, 1, 0}));
		view.Instances = instances;
		view.Grid.Enabled = false;
		const auto blockedWithoutGrid = capture();
		view.Grid.Enabled = true;
		const auto blockedWithGrid = capture();
		bool wallHidesGrid = true;
		size_t wallPixels = 0;
		for (uint32_t y = 50; y < 62; ++y) {
			for (uint32_t x = 45; x < 84; ++x) {
				const size_t at = y * blockedWithGrid.RowStrideBytes + x * 4;
				for (size_t channel = 0; channel < 3; ++channel)
					wallHidesGrid = wallHidesGrid && blockedWithGrid.Bytes[at + channel] ==
														 blockedWithoutGrid.Bytes[at + channel];
				if (std::to_integer<int>(blockedWithGrid.Bytes[at + 1]) >
					std::to_integer<int>(blockedWithGrid.Bytes[at]) + 10)
					++wallPixels;
			}
		}
		CHECK(wallPixels > 30);
		CHECK(wallHidesGrid);
		// The same wall on the eye side of the mapped mouth must be clipped from the capture.
		instances.back().Frame.Position.Z = .5f;
		const auto clipped = capture();
		const bool nearSideWallClipped = clipped.Bytes == enabled.Bytes;
		CHECK(nearSideWallClipped);
	}
}

TEST_CASE("interface pass matches the reference raster coverage", "[render][gpu][interface-reference][.]") {
	gui::RegisterGuiClasses();
	FixtureDevice fixture;
	fixture.Initialise();
	InstallPortalFixture(fixture.Render);
	render::InterfacePass interface;
	const auto backend = fixture.Render.Backend();
	REQUIRE(interface.Initialise(backend.Device, backend.ColourFormat));

	ecs::Store world("interface.reference");
	gui::DrawCommand fill;
	fill.Kind = gui::DrawKind::Rectangle;
	fill.Bounds = {{8.0f, 7.0f}, {92.0f, 72.0f}};
	fill.Clip = {{13.0f, 11.0f}, {84.0f, 68.0f}};
	fill.Tint = {0.8f, 0.2f, 0.1f};
	gui::DrawCommand outline = fill;
	outline.Kind = gui::DrawKind::Outline;
	outline.Bounds = {{20.0f, 18.0f}, {76.0f, 59.0f}};
	outline.Thickness = 3.0f;
	outline.Tint = {0.1f, 0.8f, 0.3f};
	gui::DrawList list;
	list.Commands = {fill, outline};

	render::SceneTarget target{WIDTH, HEIGHT};
	render::View view;
	view.CameraFrame = core::CFrame::LookAt({0, 0, 4}, {});
	view.World = 993;
	view.WorldName = core::Name("interface.reference.world");
	view.Target = &target;
	view.Pipeline = core::Name("portal.fixture.pbr");
	render::OverlayImage overlay;
	fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	const auto baseline = CaptureResource(
		fixture.Render, core::Name("composed-image"), 0, WIDTH, HEIGHT, ImageFormat::Rgba8Unorm
	);

	view.Damage.GameInterface = true;
	constexpr uint64_t drawSignature = 0x1A2B3C4Du;
	interface.Submit(list, {WIDTH, HEIGHT}, {WIDTH, HEIGHT}, world, drawSignature, false, {});
	fixture.Render.Render(std::span(&view, 1), overlay, &interface, false);
	const auto captured = CaptureResource(
		fixture.Render, core::Name("composed-image"), 0, WIDTH, HEIGHT, ImageFormat::Rgba8Unorm
	);
	REQUIRE(interface.LastBatchCount() == 1);
	REQUIRE(interface.LastUploadedBytes() > 0);
	REQUIRE(interface.RetainedTargetCount() == 0);
	REQUIRE(interface.RetainedTargetBytes() == 0);

	view.Damage.GameInterface = false;
	interface.Submit(list, {WIDTH, HEIGHT}, {WIDTH, HEIGHT}, world, drawSignature, false, {});
	fixture.Render.Render(std::span(&view, 1), overlay, &interface, false);
	CHECK(interface.LastBatchCount() == 1);
	CHECK(interface.LastUploadedBytes() == 0);
	CHECK(interface.UploadCount() == 1);
	CHECK(interface.ReuseCount() > 0);

	const gui::ReferenceImage reference = gui::RasterizeReference(list, WIDTH, HEIGHT);
	REQUIRE(reference.Valid());
	gui::ReferenceImage expected = reference;
	gui::ReferenceImage observed = reference;
	for (uint32_t y = 0; y < HEIGHT; y++) {
		for (uint32_t x = 0; x < WIDTH; x++) {
			const size_t capturedOffset = static_cast<size_t>(y) * captured.RowStrideBytes + x * 4;
			const size_t pixel = static_cast<size_t>(y) * WIDTH + x;
			const bool expectedDrawn = reference.Pixels[pixel].A != 0;
			bool actualDrawn = false;
			for (size_t channel = 0; channel < 3; channel++) {
				actualDrawn |= std::abs(
								   std::to_integer<int>(captured.Bytes[capturedOffset + channel]) -
								   std::to_integer<int>(baseline.Bytes[capturedOffset + channel])
							   ) > 8;
			}
			expected.Pixels[pixel] =
				expectedDrawn ? gui::ReferencePixel{255, 255, 255, 255} : gui::ReferencePixel{};
			observed.Pixels[pixel] =
				actualDrawn ? gui::ReferencePixel{255, 255, 255, 255} : gui::ReferencePixel{};
		}
	}
	const gui::ReferenceComparison comparison = gui::CompareReferenceImages(expected, observed, 0, 0.0f);
	CHECK(comparison.WithinChangedAreaCap);
}

TEST_CASE("authored surfaces reach portal and mirror captures", "[render][gpu][surface-authored][.]") {
	const bool mirror = GENERATE(false, true);
	const bool lightFunction = GENERATE(false, true);
	FixtureDevice fixture;
	fixture.Initialise();
	InstallPortalFixture(fixture.Render, true);
	// One surface the engine lights, one that lights itself. Both must keep
	// their colour when only a capture can see them.
	const core::Name shader(lightFunction ? "surface.portal-lit" : "surface.portal-plain");
	const auto assembled = render::AssembleShader(
		shader.Text(),
		lightFunction ? "void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(0); }\n"
						"vec3 Light(SurfaceOutput s, LightSample l) { return vec3(0, 1, 0); }\n"
					  : "void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(1, 0, 0); }\n",
		{}
	);
	REQUIRE(assembled.Error.empty());
	render::ShaderCompiler compiler;
	const auto forward = compiler.Compile(assembled.Forward, render::ShaderStage::Fragment, shader.Text());
	const auto gbuffer = compiler.Compile(assembled.GBuffer, render::ShaderStage::Fragment, shader.Text());
	INFO(forward.Error << gbuffer.Error);
	REQUIRE_FALSE(forward.Failed);
	REQUIRE_FALSE(gbuffer.Failed);
	REQUIRE(fixture.Render.AddMaterialShader(shader, forward.SpirV, {}, gbuffer.SpirV));

	const render::SceneTarget target{WIDTH, HEIGHT};
	auto pane = Plane(1, {0, 1, 0}, HALF_WIDTH, HALF_HEIGHT, mirror ? core::Color3{1, 1, 1} : core::Color3{});
	pane.Surface = 0;
	// Behind the eye for a mirror, at the far side for a portal: the primary
	// view never draws it.
	auto subject =
		Plane(2, {mirror ? 0.0f : DESTINATION_X, 1, mirror ? 6.0f : -2.0f}, 1, 1, core::Color3{1, 1, 1});
	std::array instances{pane, subject};
	render::PortalView portal;
	portal.Centre = pane.Frame.Position;
	portal.Normal = {0, 0, 1};
	portal.First = {HALF_WIDTH, 0, 0};
	portal.Second = {0, HALF_HEIGHT, 0};
	portal.Warp.Frame.Position = {DESTINATION_X, 0, 0};
	render::SurfaceView surface;
	surface.PaneCentre = portal.Centre;
	surface.PaneNormal = portal.Normal;
	surface.PaneFirst = portal.First;
	surface.PaneSecond = portal.Second;
	surface.Width = WIDTH;
	surface.Height = HEIGHT;
	render::View view;
	view.World = 14902;
	view.WorldName = core::Name("portal.fixture.authored");
	view.Pipeline = core::Name("portal.fixture.pbr");
	view.Target = &target;
	view.CameraFrame = core::CFrame::LookAt({0, 1, 4}, {0, 1, 0});
	view.Camera.NearPlane = .1f;
	view.Camera.FarPlane = 256;
	view.Instances = instances;
	view.OverrideLighting = true;
	view.Lighting.Ambient = {1, 1, 1};
	view.Lighting.OutdoorAmbient = view.Lighting.Ambient;
	view.Lighting.Direct = {};
	if (mirror) {
		const scene::SurfacePane geometry{
			.Centre = portal.Centre, .Normal = portal.Normal, .First = portal.First, .Second = portal.Second
		};
		const auto reflected = scene::ReflectCamera(geometry, view.CameraFrame, {});
		REQUIRE(reflected.Renders);
		surface.Frame = reflected.Frame;
		surface.Projection = scene::SurfaceProjection(reflected.Lens, reflected.Frame);
		view.Surfaces = std::span(&surface, 1);
		fixture.Render.SetSurfaceBounces(1);
	} else {
		view.Portals = std::span(&portal, 1);
	}
	render::OverlayImage overlay;
	const auto capture = [&] {
		view.Damage.Scene = true;
		const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		CHECK((mirror ? frame.SurfacePasses > 0 : frame.PortalPasses > 0));
		return CapturePresentationResource(fixture.Render, core::Name("tonemapped"), 0, WIDTH, HEIGHT);
	};
	const auto plain = capture();
	instances[1].Shader = shader;
	const auto authored = capture();
	const size_t channel = lightFunction ? 1 : 0;
	size_t pixels = 0;
	for (uint32_t y = 32; y < 65; ++y)
		for (uint32_t x = 35; x < 95; ++x) {
			const size_t at = y * authored.RowStrideBytes + x * 4;
			const int own = std::to_integer<int>(authored.Bytes[at + channel]);
			const int other = std::to_integer<int>(authored.Bytes[at + (channel == 0 ? 1 : 0)]);
			const int before = std::to_integer<int>(plain.Bytes[at + (channel == 0 ? 1 : 0)]);
			// The white plate turns the surface's colour: its own channel stays
			// up while the other falls away from the plain white.
			if (own > other + 30 && before > other + 30) ++pixels;
		}
	INFO("mirror=" << mirror << " light=" << lightFunction << " pixels=" << pixels);
	CHECK(pixels > 30);
}
