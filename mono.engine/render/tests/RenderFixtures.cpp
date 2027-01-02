// Analytic planes exercise actual graph images. The oracle uses pinhole rays,
// independent of ResolveCamera, renderer matrices and shader projection code.

#include "GroundFixture.hpp"
#include "RenderFixture.hpp"
#include "RendererTestHooks.hpp"
#include "raytrace/PathTracer.hpp"
#include "resources/BakeShader.hpp"
#include "resources/ResourceImageQueue.hpp"

#include <engine/assets/Builtin.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/assets/Resample.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/graph/PipelineCatalogue.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/capture/SceneTextures.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/render/resources/TextureStreaming.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/content/TileSets.hpp>
#include <engine/scene/materials/MaterialGraphs.hpp>
#include <engine/scene/materials/MaterialLayers.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/testing/Suite.hpp>

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/packing.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <future>
#include <limits>
#include <map>
#include <numeric>
#include <sstream>

TEST_SUITE_ID("engine.render.fixtures")
TEST_DEPENDS("engine.render.imagecomparison")
TEST_DEPENDS("engine.graph.pipelinedocument")

namespace {

	using namespace engine;
	using namespace engine::render::test;

	struct Plane {
		float X = 0;
		float Y = 0;
		float Distance = 4;
		float HalfWidth = 1;
		float HalfHeight = 1;
		uint32_t Colour = 0xFF0000FFu;
	};

	struct ExpectedImages {
		std::vector<uint32_t> Albedo;
		std::vector<float> Depth;
	};

	struct FittedLens {
		double Left = -1;
		double Right = 1;
		double Bottom = -1;
		double Top = 1;
		bool Orthographic = false;
		core::Vector3 ClipNormal{};
		double ClipDistance = 0;
	};

	// Scalar ray intersections stay independent of the fitted GPU matrix.
	ExpectedImages ProjectFittedPlanes(
		std::span<const Plane> planes,
		uint32_t width,
		uint32_t height,
		const scene::Camera &camera,
		const core::CFrame &eye,
		const FittedLens &lens
	) {
		ExpectedImages images;
		images.Albedo.resize(static_cast<size_t>(width) * height);
		images.Depth.resize(images.Albedo.size(), camera.FarPlane);
		for (uint32_t y = 0; y < height; y++) {
			for (uint32_t x = 0; x < width; x++) {
				const size_t pixel = static_cast<size_t>(y) * width + x;
				const double nearX = lens.Left + (lens.Right - lens.Left) * (x + 0.5) / width;
				const double nearY = lens.Top - (lens.Top - lens.Bottom) * (y + 0.5) / height;
				for (const Plane &plane : planes) {
					const double depth = plane.Distance + eye.Position.Z;
					if (depth < camera.NearPlane || depth >= images.Depth[pixel]) {
						continue;
					}
					const double scale = lens.Orthographic ? 1 : depth / camera.NearPlane;
					const double worldX = eye.Position.X + nearX * scale;
					const double worldY = eye.Position.Y + nearY * scale;
					const double clip = lens.ClipNormal.X * worldX + lens.ClipNormal.Y * worldY -
										lens.ClipNormal.Z * plane.Distance;
					if (clip < lens.ClipDistance || std::abs(worldX - plane.X) >= plane.HalfWidth ||
						std::abs(worldY - plane.Y) >= plane.HalfHeight) {
						continue;
					}
					images.Albedo[pixel] = plane.Colour;
					images.Depth[pixel] = static_cast<float>(depth);
				}
			}
		}
		return images;
	}

	// Intersects pixel-centre rays with finite front-facing planes and chooses
	// the nearest in the lens interval. Row zero is the top of the image.
	ExpectedImages ProjectPlanes(
		std::span<const Plane> planes,
		uint32_t width,
		uint32_t height,
		const scene::Camera &camera,
		const core::CFrame &eye
	) {
		ExpectedImages images;
		images.Albedo.resize(static_cast<size_t>(width) * height);
		images.Depth.resize(images.Albedo.size(), camera.FarPlane);
		const double tangent = std::tan(static_cast<double>(camera.FieldOfViewRadians) / 2);
		const double aspect = static_cast<double>(width) / height;
		for (uint32_t y = 0; y < height; y++) {
			for (uint32_t x = 0; x < width; x++) {
				const size_t pixel = static_cast<size_t>(y) * width + x;
				for (const Plane &plane : planes) {
					const double depth = plane.Distance + eye.Position.Z;
					if (depth < camera.NearPlane || depth >= images.Depth[pixel]) {
						continue;
					}
					const double worldX =
						eye.Position.X + (2 * (x + 0.5) / width - 1) * tangent * aspect * depth;
					const double worldY = eye.Position.Y + (1 - 2 * (y + 0.5) / height) * tangent * depth;
					if (std::abs(worldX - plane.X) < plane.HalfWidth &&
						std::abs(worldY - plane.Y) < plane.HalfHeight) {
						images.Albedo[pixel] = plane.Colour;
						images.Depth[pixel] = static_cast<float>(depth);
					}
				}
			}
		}
		return images;
	}

	assets::MeshData PlaneMesh() {
		assets::MeshData mesh;
		mesh.Vertices = {
			{{-0.5f, -0.5f, 0}, {0, 0, 1}, {0, 1}},
			{{0.5f, -0.5f, 0}, {0, 0, 1}, {1, 1}},
			{{0.5f, 0.5f, 0}, {0, 0, 1}, {1, 0}},
			{{-0.5f, 0.5f, 0}, {0, 0, 1}, {0, 0}},
		};
		mesh.Indices = {0, 1, 2, 0, 2, 3};
		mesh.ComputeBounds();
		return mesh;
	}

	std::vector<scene::DrawInstance> DrawPlanes(std::span<const Plane> planes) {
		std::vector<scene::DrawInstance> instances;
		for (const Plane &plane : planes) {
			scene::DrawInstance instance;
			instance.Source = static_cast<uint32_t>(instances.size() + 1);
			instance.Frame.Position = {plane.X, plane.Y, -plane.Distance};
			instance.HalfExtent = {plane.HalfWidth, plane.HalfHeight, 0.01f};
			instance.Tint = {
				static_cast<float>(plane.Colour & 255u) / 255,
				static_cast<float>((plane.Colour >> 8) & 255u) / 255,
				static_cast<float>((plane.Colour >> 16) & 255u) / 255
			};
			instance.Mesh = core::Name("fixture.plane");
			instance.Texture = core::Name("fixture.white");
			instance.CastShadow = false;
			instances.push_back(instance);
		}
		return instances;
	}

	graph::PipelineDocument InstallFixture(render::Renderer &renderer) {
		graph::PipelineDocument document = graph::FlatDocument(graph::DefaultPbrDocument());
		// This final consumer keeps captured intermediates alive through every graph write.
		const core::Name captureKind("fixture-capture-boundary");
		graph::NodeKindSpec capture;
		capture.Kind = captureKind;
		capture.Scope = graph::NodeScope::Frame;
		capture.Queue = graph::ExecutionQueue::Cpu;
		capture.Category = graph::NodeCategory::Output;
		for (const auto resource :
			 {"albedo", "linear-depth", "composed-image", "object-ids", "semantic-ids", "part-ids"}) {
			capture.Inputs.push_back({.Name = core::Name(resource), .Kind = graph::ResourceKind::Texture});
		}
		REQUIRE(graph::RegisterNodeKind(std::move(capture)));
		REQUIRE(renderer.InstallNodeHandler(captureKind, [](const graph::RunContext &) { return true; }));
		document.Record({
			.Kind = graph::EditKind::AddNode,
			.Name = captureKind,
			.NodeKind = captureKind,
			.Scope = graph::NodeScope::Frame,
		});
		for (const auto resource :
			 {"albedo", "linear-depth", "composed-image", "object-ids", "semantic-ids", "part-ids"}) {
			document.Record({
				.Kind = graph::EditKind::Reads,
				.Target = core::Name(resource),
				.Key = core::Name(resource),
			});
		}
		const std::array captures{
			std::pair{"fixture-lit-capture", "lit"},
			std::pair{"fixture-god-rays-capture", "god-rays"},
		};
		for (const auto &[name, resource] : captures) {
			document.Record({
				.Kind = graph::EditKind::AddNode,
				.Name = core::Name(name),
				.NodeKind = core::Name("capture"),
				.Scope = graph::NodeScope::Frame,
			});
			document.Record({
				.Kind = graph::EditKind::Reads,
				.Target = core::Name(resource),
				.Key = core::Name("source"),
			});
		}
		graph::RenderGraph graph;
		core::Name offender;
		REQUIRE(graph::Build(document, graph, offender) == graph::PipelineDocumentStatus::Ok);
		REQUIRE(renderer.SetPipeline(core::Name("fixture.pbr"), graph));
		REQUIRE(renderer.AddMesh(core::Name("fixture.plane"), PlaneMesh()));
		assets::TextureData white;
		white.Width = 1;
		white.Height = 1;
		white.Format = assets::TextureFormat::RGBA8;
		white.Pixels.assign(4, std::byte{255});
		REQUIRE(renderer.AddTexture(core::Name("fixture.white"), white));
		return document;
	}

	void CheckPlanes(
		render::Renderer &renderer,
		const graph::PipelineDocument &document,
		std::string_view name,
		std::span<const Plane> planes,
		const render::View &view
	) {
		const uint32_t width = view.Target->Width;
		const uint32_t height = view.Target->Height;
		const ExpectedImages expected = ProjectPlanes(planes, width, height, view.Camera, view.CameraFrame);
		std::ostringstream inputs;
		inputs << "slot=" << view.Slot << " world=" << view.World << " fov=" << view.Camera.FieldOfViewRadians
			   << " near=" << view.Camera.NearPlane << " far=" << view.Camera.FarPlane
			   << " eye=" << view.CameraFrame.Position.X << ',' << view.CameraFrame.Position.Y << ','
			   << view.CameraFrame.Position.Z << "\nseed=0 samples=1 projection=perspective\n";
		for (const Plane &plane : planes) {
			inputs << "plane=" << plane.X << ',' << plane.Y << ',' << plane.Distance << ',' << plane.HalfWidth
				   << ',' << plane.HalfHeight << ',' << plane.Colour << '\n';
		}
		inputs << graph::Write(document);
		const CapturedImage albedo = CaptureResource(
			renderer, core::Name("albedo"), view.Slot, width, height, ImageFormat::Rgba8Unorm
		);
		CheckImage(
			renderer,
			name,
			"albedo",
			inputs.str(),
			{width, height, ImageFormat::Rgba8Unorm, std::as_bytes(std::span(expected.Albedo))},
			albedo.View()
		);
		const CapturedImage depth = CaptureResource(
			renderer, core::Name("linear-depth"), view.Slot, width, height, ImageFormat::R32Float
		);
		// D24 quantization propagates through the perspective inverse. At far=32
		// and near=.25, 0.001 covers its worst-case depth error with margin.
		ImageTolerance depthTolerance;
		depthTolerance.Absolute = 0.001;
		CheckImage(
			renderer,
			name,
			"linear-depth",
			inputs.str(),
			{width, height, ImageFormat::R32Float, std::as_bytes(std::span(expected.Depth))},
			depth.View(),
			depthTolerance
		);
	}
}

TEST_CASE(
	"pinhole oracle fixes image orientation, depth order and odd target pitch", "[render][gpu][fixture][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	const auto document = InstallFixture(fixture.Render);
	const std::array planes{
		Plane{-1.1f, 0.7f, 4, 0.72f, 0.46f, 0xFF0000FFu},
		Plane{0.65f, -0.5f, 3, 0.52f, 0.65f, 0xFF00FF00u},
		// Wide enough to look larger than `graph::SMALLEST_PIXELS` in the picture of one pixel.
		Plane{0.65f, -0.5f, 6, 3.0f, 3.0f, 0xFFFF0000u},
	};
	const auto instances = DrawPlanes(planes);
	render::View view;
	view.World = 901;
	view.WorldName = core::Name("fixture.projection");
	view.Pipeline = core::Name("fixture.pbr");
	view.Instances = instances;
	view.Camera.FieldOfViewRadians = 1.5707963267948966f;
	view.Camera.NearPlane = 0.25f;
	view.Camera.FarPlane = 32;
	render::OverlayImage overlay;
	for (const render::SceneTarget target : {render::SceneTarget{65, 37}, {113, 71}, {1, 1}}) {
		view.Target = &target;
		const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(frame.Ran(core::Name("gbuffer")));
		REQUIRE(frame.Ran(core::Name("depth-linearise")));
		CheckPlanes(fixture.Render, document, "pinhole-" + std::to_string(target.Width), planes, view);
	}
}

TEST_CASE(
	"scaled depth exports resample the active rectangle of a padded target",
	"[render][gpu][fixture][projection][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	const auto basis = InstallFixture(fixture.Render);
	graph::PipelineDocument document;
	const core::Name exported("fixture-scaled-depth");
	constexpr uint32_t outputWidth = 32, outputHeight = 16;
	const auto addExport = [&] {
		document.Record({
			.Kind = graph::EditKind::AddResource,
			.Name = exported,
			.Resource = graph::ResourceKind::Colour,
			.Format = graph::ResourceFormat::R32F,
			.Width = outputWidth,
			.Height = outputHeight,
		});
		document.Record({
			.Kind = graph::EditKind::AddNode,
			.Name = core::Name("fixture-scaled-depth-export"),
			.NodeKind = core::Name("depth-linearise"),
			.Scope = graph::NodeScope::View,
		});
		document.Record(
			{.Kind = graph::EditKind::Reads, .Target = core::Name("depth"), .Key = core::Name("depth")}
		);
		document.Record({.Kind = graph::EditKind::Writes, .Target = exported, .Key = core::Name("linear")});
		document.Record({.Kind = graph::EditKind::Set, .Key = core::Name("background"), .Value = "zero"});
	};
	for (const auto &edit : basis.Edits()) {
		if (edit.Kind == graph::EditKind::AddNode && edit.Name == core::Name("present")) addExport();
		document.Record(edit);
	}
	graph::NodeKindSpec boundary;
	boundary.Kind = core::Name("fixture-scaled-depth-boundary");
	boundary.Scope = graph::NodeScope::Frame;
	boundary.Queue = graph::ExecutionQueue::Cpu;
	boundary.Category = graph::NodeCategory::Output;
	boundary.Inputs.push_back({.Name = core::Name("depth"), .Kind = graph::ResourceKind::Texture});
	REQUIRE(graph::RegisterNodeKind(boundary));
	REQUIRE(fixture.Render.InstallNodeHandler(boundary.Kind, [](const graph::RunContext &) { return true; }));
	document.Record(
		{.Kind = graph::EditKind::AddNode,
		 .Name = boundary.Kind,
		 .NodeKind = boundary.Kind,
		 .Scope = graph::NodeScope::Frame}
	);
	document.Record({.Kind = graph::EditKind::Reads, .Target = exported, .Key = core::Name("depth")});
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(graph::Build(document, pipeline, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(fixture.Render.SetPipeline(core::Name("fixture.scaled-depth"), pipeline));
	const std::array planes{
		Plane{-1.1f, 0.7f, 4, 0.72f, 0.46f, 0xFF0000FFu},
		Plane{0.65f, -0.5f, 3, 0.52f, 0.65f, 0xFF00FF00u},
		Plane{0.65f, -0.5f, 6, 1.5f, 1.5f, 0xFFFF0000u},
	};
	const auto instances = DrawPlanes(planes);
	// Two fraction bits on each axis keep corner weights exact at four bits.
	const render::SceneTarget target{80, 40};
	render::View view;
	view.World = 907;
	view.Pipeline = core::Name("fixture.scaled-depth");
	view.Instances = instances;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.5707963267948966f;
	view.Camera.NearPlane = 0.25f;
	view.Camera.FarPlane = 32;
	render::OverlayImage overlay;
	const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(frame.Submitted);
	REQUIRE(frame.Ran(core::Name("fixture-scaled-depth-export")));
	// G-buffer attachments share the allocation; albedo reports its active fraction before publication.
	const auto extent = render::ResourceTextureExtent(fixture.Render, core::Name("albedo"));
	CHECK(extent.U < 1.0f);
	CHECK(extent.V < 1.0f);
	const auto source = ProjectPlanes(planes, target.Width, target.Height, view.Camera, {});
	const double nearPlane = view.Camera.NearPlane, farPlane = view.Camera.FarPlane;
	// A D24-quantized reference interpolates raw depth before distance, rather than blending metres.
	const auto rawAt = [&](int x, int y) {
		x = std::clamp(x, 0, static_cast<int>(target.Width) - 1);
		y = std::clamp(y, 0, static_cast<int>(target.Height) - 1);
		const double distance = source.Depth[static_cast<size_t>(y) * target.Width + x];
		const double raw =
			farPlane / (farPlane - nearPlane) - farPlane * nearPlane / ((farPlane - nearPlane) * distance);
		constexpr double d24 = 16777215.0;
		return std::round(raw * d24) / d24;
	};
	std::vector<float> expected(outputWidth * outputHeight);
	size_t blendedPixels = 0;
	for (uint32_t y = 0; y < outputHeight; ++y) {
		for (uint32_t x = 0; x < outputWidth; ++x) {
			const double sourceX = (x + 0.5) * target.Width / outputWidth - 0.5;
			const double sourceY = (y + 0.5) * target.Height / outputHeight - 0.5;
			const int left = static_cast<int>(std::floor(sourceX)),
					  top = static_cast<int>(std::floor(sourceY));
			const double horizontal = sourceX - left, vertical = sourceY - top;
			const double upper = std::lerp(rawAt(left, top), rawAt(left + 1, top), horizontal);
			const double lower = std::lerp(rawAt(left, top + 1), rawAt(left + 1, top + 1), horizontal);
			const double raw = std::lerp(upper, lower, vertical);
			blendedPixels += raw != rawAt(left, top);
			expected[y * outputWidth + x] = static_cast<float>(
				raw >= 0.999999 ? 0.0 : farPlane * nearPlane / (farPlane - raw * (farPlane - nearPlane))
			);
		}
	}
	CHECK(blendedPixels > 0);
	const auto actual =
		CaptureResource(fixture.Render, exported, 0, outputWidth, outputHeight, ImageFormat::R32Float);
	ImageTolerance tolerance;
	tolerance.Absolute = 0.001;
	CheckImage(
		fixture.Render,
		"scaled-depth",
		"linear-depth",
		graph::Write(document),
		{outputWidth, outputHeight, ImageFormat::R32Float, std::as_bytes(std::span(expected))},
		actual.View(),
		tolerance
	);
}

TEST_CASE(
	"default PBR preserves distinct part tints through the display transform", "[render][gpu][colour][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	InstallFixture(fixture.Render);
	const std::array planes{
		Plane{-1.2f, 0.0f, 4.0f, .8f, 1.0f, 0xFF0000FFu},
		Plane{1.2f, 0.0f, 4.0f, .8f, 1.0f, 0xFF00FF00u},
	};
	const auto instances = DrawPlanes(planes);
	CHECK(instances[0].EmissiveStrength == 0.0f);
	CHECK(instances[1].EmissiveStrength == 0.0f);
	render::SceneTarget target{96, 64};
	render::View view;
	view.World = 905;
	view.WorldName = core::Name("fixture.part-colour");
	view.Pipeline = core::Name("fixture.pbr");
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.5707963267948966f;
	view.Camera.NearPlane = .25f;
	view.Camera.FarPlane = 32.0f;
	view.Instances = instances;
	view.OverrideLighting = true;
	view.Lighting.Ambient = {1.0f, 1.0f, 1.0f};
	view.Lighting.OutdoorAmbient = {};
	view.Lighting.Direct = {};
	render::OverlayImage overlay;
	const uint64_t litToken = render::QueueResourceImage(
		fixture.Render, view.Pipeline, core::Name("fixture-lit-capture"), view.Slot
	);
	const uint64_t godRaysToken = render::QueueResourceImage(
		fixture.Render, view.Pipeline, core::Name("fixture-god-rays-capture"), view.Slot
	);
	REQUIRE(litToken != 0);
	REQUIRE(godRaysToken != 0);
	const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(frame.Ran(core::Name("gbuffer")));
	REQUIRE(frame.Ran(core::Name("deferred-lighting")));
	REQUIRE(frame.Ran(core::Name("tonemap")));

	const auto sample = [](const CapturedImage &image, uint32_t x, uint32_t y) {
		const std::byte *pixel = image.Bytes.data() + y * image.RowStrideBytes + x * 4;
		return std::array{
			std::to_integer<uint8_t>(pixel[0]),
			std::to_integer<uint8_t>(pixel[1]),
			std::to_integer<uint8_t>(pixel[2]),
		};
	};
	const CapturedImage albedo = CaptureResource(
		fixture.Render, core::Name("albedo"), view.Slot, target.Width, target.Height, ImageFormat::Rgba8Unorm
	);
	const CapturedImage display = CapturePresentationResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, target.Width, target.Height
	);
	const auto redAlbedo = sample(albedo, 38, 32);
	const auto greenAlbedo = sample(albedo, 58, 32);
	const auto redDisplay = sample(display, 38, 32);
	const auto greenDisplay = sample(display, 58, 32);
	const auto await = [&fixture](uint64_t token) {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
		while (std::chrono::steady_clock::now() < deadline) {
			if (auto image = render::TakeResourceImage(fixture.Render, token)) return std::move(*image);
			SDL_Delay(1);
		}
		FAIL("HDR fixture image did not complete");
		return render::ResourceImage{};
	};
	const render::ResourceImage lit = await(litToken);
	const render::ResourceImage godRays = await(godRaysToken);
	const auto sampleHdr = [](const render::ResourceImage &image, uint32_t x, uint32_t y) {
		REQUIRE(image.Status == render::ResourceImageStatus::Ok);
		REQUIRE(image.Format == render::ResourceImageFormat::RGBA16_Float);
		const std::byte *pixel = image.Pixels.data() + y * image.RowStride + x * 8;
		uint32_t redGreen, blueAlpha;
		std::memcpy(&redGreen, pixel, sizeof(redGreen));
		std::memcpy(&blueAlpha, pixel + sizeof(redGreen), sizeof(blueAlpha));
		const glm::vec2 redGreenValue = glm::unpackHalf2x16(redGreen);
		const glm::vec2 blueAlphaValue = glm::unpackHalf2x16(blueAlpha);
		return std::array{redGreenValue.x, redGreenValue.y, blueAlphaValue.x};
	};
	const auto redLit = sampleHdr(lit, 38, 32);
	const auto greenLit = sampleHdr(lit, 58, 32);
	const auto redGodRays = sampleHdr(godRays, 38, 32);
	const auto greenGodRays = sampleHdr(godRays, 58, 32);
	INFO(
		"red albedo=" << int(redAlbedo[0]) << ',' << int(redAlbedo[1]) << ',' << int(redAlbedo[2])
					  << " display=" << int(redDisplay[0]) << ',' << int(redDisplay[1]) << ','
					  << int(redDisplay[2])
	);
	INFO(
		"green albedo=" << int(greenAlbedo[0]) << ',' << int(greenAlbedo[1]) << ',' << int(greenAlbedo[2])
						<< " display=" << int(greenDisplay[0]) << ',' << int(greenDisplay[1]) << ','
						<< int(greenDisplay[2])
	);
	INFO(
		"red lit=" << redLit[0] << ',' << redLit[1] << ',' << redLit[2] << " god-rays=" << redGodRays[0]
				   << ',' << redGodRays[1] << ',' << redGodRays[2]
	);
	INFO(
		"green lit=" << greenLit[0] << ',' << greenLit[1] << ',' << greenLit[2]
					 << " god-rays=" << greenGodRays[0] << ',' << greenGodRays[1] << ',' << greenGodRays[2]
	);
	CHECK(redAlbedo[0] > redAlbedo[1] + 80);
	CHECK(redAlbedo[0] > redAlbedo[2] + 80);
	CHECK(greenAlbedo[1] > greenAlbedo[0] + 80);
	CHECK(greenAlbedo[1] > greenAlbedo[2] + 80);
	CHECK(redLit[0] > .95f);
	CHECK(std::abs(redLit[1]) < .02f);
	CHECK(std::abs(redLit[2]) < .02f);
	CHECK(greenLit[1] > .95f);
	CHECK(std::abs(greenLit[0]) < .02f);
	CHECK(std::abs(greenLit[2]) < .02f);
	CHECK(redGodRays[0] > .95f);
	CHECK(std::abs(redGodRays[1]) < .02f);
	CHECK(std::abs(redGodRays[2]) < .02f);
	CHECK(greenGodRays[1] > .95f);
	CHECK(std::abs(greenGodRays[0]) < .02f);
	CHECK(std::abs(greenGodRays[2]) < .02f);
	CHECK(redDisplay[0] > redDisplay[1] + 40);
	CHECK(redDisplay[0] > redDisplay[2] + 40);
	CHECK(greenDisplay[1] > greenDisplay[0] + 40);
	CHECK(greenDisplay[1] > greenDisplay[2] + 40);
}

// Fog is authored as a display colour. Opaque surfaces are fogged in the
// deferred pass and blended surfaces in the forward transparent pass; both must
// reach the same display colour, or a far glass pane reads brighter than the
// fogged ground behind it.
TEST_CASE("blended surfaces fog to the same display colour as opaque ones", "[render][gpu][colour][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	InstallFixture(fixture.Render);
	// Every plane is far past the fog end, so each is pure fog colour.
	const std::array planes{
		Plane{0.0f, 0.0f, 12.0f, 8.0f, 8.0f, 0xFF00FF00u},
		Plane{-1.2f, 0.0f, 6.0f, .8f, 1.0f, 0xFF0000FFu},
		Plane{1.2f, 0.0f, 6.0f, .8f, 1.0f, 0xFFFF0000u},
	};
	auto instances = DrawPlanes(planes);
	instances[2].Transparency = .5f;
	render::SceneTarget target{96, 64};
	render::View view;
	view.World = 906;
	view.WorldName = core::Name("fixture.blended-fog");
	view.Pipeline = core::Name("fixture.pbr");
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.5707963267948966f;
	view.Camera.NearPlane = .25f;
	view.Camera.FarPlane = 32.0f;
	view.Instances = instances;
	view.OverrideLighting = true;
	view.Lighting.FogColor = {.6f, .3f, .2f};
	view.Lighting.FogStart = 1.0f;
	view.Lighting.FogEnd = 2.0f;
	render::OverlayImage overlay;
	const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(frame.Ran(core::Name("deferred-lighting")));
	REQUIRE(frame.Ran(core::Name("transparent")));

	const CapturedImage display = CapturePresentationResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, target.Width, target.Height
	);
	const auto sample = [&display](uint32_t x, uint32_t y) {
		const std::byte *pixel = display.Bytes.data() + y * display.RowStrideBytes + x * 4;
		return std::array{
			int(std::to_integer<uint8_t>(pixel[0])),
			int(std::to_integer<uint8_t>(pixel[1])),
			int(std::to_integer<uint8_t>(pixel[2])),
		};
	};
	const auto opaque = sample(38, 32);
	const auto blended = sample(58, 32);
	const auto behind = sample(48, 20);
	INFO("opaque=" << opaque[0] << ',' << opaque[1] << ',' << opaque[2]);
	INFO("blended=" << blended[0] << ',' << blended[1] << ',' << blended[2]);
	INFO("behind=" << behind[0] << ',' << behind[1] << ',' << behind[2]);
	for (size_t channel = 0; channel < 3; channel++) {
		CHECK(std::abs(opaque[channel] - behind[channel]) <= 2);
		CHECK(std::abs(blended[channel] - opaque[channel]) <= 3);
	}
}

TEST_CASE("completed camera submission publishes bounded visibility facts", "[render][gpu][visibility][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	InstallFixture(fixture.Render);
	std::array instances{
		DrawPlanes(std::array{Plane{0, 0, 4, .5f, .5f}}).front(),
		DrawPlanes(std::array{Plane{8, 0, 4, .5f, .5f}}).front(),
		DrawPlanes(std::array{Plane{0, 0, 5, .5f, .5f}}).front(),
	};
	instances[0].Source = 101;
	instances[1].Source = 202;
	instances[2].Source = 303;
	instances[2].Transparency = .5f;
	render::SceneTarget target{64, 64};
	render::View view;
	view.Slot = 17;
	view.World = 17;
	view.WorldName = core::Name("visibility.fixture");
	view.Pipeline = core::Name("fixture.pbr");
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.5707963267948966f;
	view.Camera.NearPlane = .25f;
	view.Camera.FarPlane = 32;
	view.Instances = instances;
	render::OverlayImage overlay;
	const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(frame.Ran(core::Name("gbuffer")));
	const auto snapshot = fixture.Render.Visibility();
	REQUIRE(snapshot.Valid);
	CHECK(snapshot.ViewSlot == view.Slot);
	CHECK(snapshot.World == view.WorldName);
	REQUIRE(snapshot.Observations.size() == 3);
	CHECK(snapshot.Observations[0].Entity == 101);
	CHECK(snapshot.Observations[0].State == render::VisibilityState::SubmittedOpaqueOrMasked);
	CHECK(snapshot.Observations[1].Entity == 202);
	CHECK(snapshot.Observations[1].State == render::VisibilityState::FrustumCulled);
	CHECK(snapshot.Observations[2].Entity == 303);
	CHECK(snapshot.Observations[2].State == render::VisibilityState::SubmittedBlended);

	view.VisibilityFrame = view.CameraFrame;
	view.CameraFrame = core::CFrame(core::Vector3{8, 0, 0});
	view.Damage.Scene = true;
	const auto lockedFrame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	CHECK(lockedFrame.Submitted);
	CHECK(lockedFrame.DrawCalls > 0);
	const auto locked = fixture.Render.Visibility();
	REQUIRE(locked.Valid);
	REQUIRE(locked.Observations.size() == 3);
	CHECK(locked.Observations[0].State == render::VisibilityState::SubmittedOpaqueOrMasked);
	CHECK(locked.Observations[1].State == render::VisibilityState::FrustumCulled);

	view.VisibilityFrame.reset();
	view.Damage.Scene = true;
	const auto unlockedFrame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	CHECK(unlockedFrame.Submitted);
	CHECK(unlockedFrame.DrawCalls > 0);
	const auto unlocked = fixture.Render.Visibility();
	REQUIRE(unlocked.Valid);
	REQUIRE(unlocked.Observations.size() == 3);
	CHECK(unlocked.Observations[0].State == render::VisibilityState::FrustumCulled);
	CHECK(unlocked.Observations[1].State == render::VisibilityState::SubmittedOpaqueOrMasked);
	view.CameraFrame = {};

	view.Instances = {};
	fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	const auto empty = fixture.Render.Visibility();
	CHECK(empty.Valid);
	CHECK(empty.Observations.empty());

	view.Instances = instances;
	view.Projection = glm::mat4{std::numeric_limits<float>::infinity()};
	fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	CHECK_FALSE(fixture.Render.Visibility().Valid);

	view.Projection.reset();
	render::View second = view;
	second.Slot = 18;
	second.World = 18;
	second.WorldName = core::Name("visibility.second");
	std::array views{view, second};
	fixture.Render.Render(views, overlay, nullptr, false);
	const auto finalView = fixture.Render.Visibility();
	REQUIRE(finalView.Valid);
	CHECK(finalView.ViewSlot == second.Slot);
	CHECK(finalView.World == second.WorldName);

	graph::RenderGraph forwardGraph;
	core::Name forwardOffender;
	REQUIRE(
		graph::Build(graph::DefaultForwardTierCDocument(), forwardGraph, forwardOffender) ==
		graph::PipelineDocumentStatus::Ok
	);
	REQUIRE(fixture.Render.SetPipeline(core::Name("visibility.forward"), forwardGraph));
	view.Pipeline = core::Name("visibility.forward");
	view.Instances = instances;
	fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	const auto forward = fixture.Render.Visibility();
	REQUIRE(forward.Valid);
	REQUIRE(forward.Observations.size() == 3);
	CHECK(forward.Observations[0].Entity == 101);
	CHECK(forward.Observations[0].State == render::VisibilityState::SubmittedOpaqueOrMasked);

	render::ShaderCompiler compiler;
	const auto program = compiler.Compile(
		"#version 450\nlayout(location=0) out vec4 colour; void main(){colour=vec4(1);}",
		render::ShaderStage::Fragment,
		"visibility-authored.frag"
	);
	INFO(program.Error);
	REQUIRE_FALSE(program.Failed);
	const core::Name authoredShader("visibility.authored");
	REQUIRE(fixture.Render.AddShader(authoredShader, program.SpirV));
	instances[0].Shader = authoredShader;
	view.Pipeline = core::Name("fixture.pbr");
	view.Instances = std::span(instances).first(1);
	fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	const auto authored = fixture.Render.Visibility();
	REQUIRE(authored.Valid);
	REQUIRE(authored.Observations.size() == 1);
	CHECK(authored.Observations[0].Entity == 101);
	CHECK(authored.Observations[0].State == render::VisibilityState::SubmittedOpaqueOrMasked);
}

TEST_CASE(
	"rendered assets follow native and copied world content owners", "[render][gpu][content-binding][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	const auto document = InstallFixture(fixture.Render);
	const core::Name first("session:first"), second("session:second"), foreignWorld("world:foreign");
	const core::Name red("reference.red"), green("reference.green"), common("shared-spelling.texture");
	const auto upload = [&](core::Name name, uint32_t colour, core::Name owner = {}) {
		assets::TextureData texture;
		texture.Width = texture.Height = 1;
		for (size_t channel = 0; channel < 4; ++channel)
			texture.Pixels.push_back(std::byte((colour >> (channel * 8)) & 255u));
		REQUIRE(fixture.Render.AddTexture(name, texture, owner));
	};
	upload(red, 0xFF0000FFu);
	upload(green, 0xFF00FF00u);
	upload(common, 0xFF0000FFu, first);
	upload(common, 0xFF00FF00u, second);
	auto instances = DrawPlanes(
		std::array{Plane{-1, 0, 4, .65f, .65f, 0xFFFFFFFFu}, Plane{1, 0, 4, .65f, .65f, 0xFFFFFFFFu}}
	);
	bool namedMesh = false;
	SECTION("shared built-in meshes still split same-name texture runs") {
		for (auto &row : instances)
			row.Mesh = core::Name(assets::BuiltinName(assets::BuiltinMesh::Cube));
	}
	SECTION("named meshes use their own world's residency") {
		namedMesh = true;
		auto mesh = PlaneMesh();
		assets::Submesh material;
		material.IndexCount = 6;
		material.Texture = common.Text();
		mesh.Submeshes.push_back(std::move(material));
		REQUIRE(fixture.Render.AddMesh(core::Name("fixture.plane"), mesh, first));
		REQUIRE(fixture.Render.AddMesh(core::Name("fixture.plane"), mesh, second));
	}
	render::SceneTarget target{65, 37};
	render::View view;
	view.World = 931;
	view.WorldName = core::Name("world:native");
	view.Pipeline = core::Name("fixture.pbr");
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.5707963267948966f;
	view.Camera.NearPlane = .25f;
	view.Camera.FarPlane = 32;
	view.Instances = instances;
	render::OverlayImage overlay;
	const auto capture = [&] {
		const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(frame.Ran(core::Name("gbuffer")));
		return CaptureResource(
			fixture.Render,
			core::Name("albedo"),
			view.Slot,
			target.Width,
			target.Height,
			ImageFormat::Rgba8Unorm
		);
	};
	instances[0].Texture = red;
	instances[1].Texture = green;
	const auto expected = capture();
	instances[0].Texture = green;
	instances[1].Texture = red;
	const auto reversed = capture();
	CHECK_FALSE(CompareImages(expected.View(), reversed.View()).Passed());
	instances[1].Texture = green;
	const auto sameOwner = capture();
	view.Instances = std::span(instances).first(1);
	const auto retired = capture();
	view.Instances = instances;
	instances[0].Texture = instances[1].Texture = namedMesh ? core::Name{} : common;
	instances[1].SourceWorld = foreignWorld;
	std::array bindings{render::WorldContentOwner{foreignWorld, second}};
	view.ContentOwner = first;
	view.ForeignContentOwners = bindings;
	const auto scoped = capture();
	CheckImage(
		fixture.Render,
		"content-binding",
		"native-and-copied",
		graph::Write(document),
		expected.View(),
		scoped.View()
	);
	view.ContentOwner = second;
	bindings[0].Owner = first;
	view.Damage = {};
	const auto swapped = capture();
	CheckImage(
		fixture.Render,
		"content-binding",
		"owner-switch",
		graph::Write(document),
		reversed.View(),
		swapped.View()
	);
	bindings[0].Owner = second;
	const auto rebound = capture();
	CheckImage(
		fixture.Render,
		"content-binding",
		"foreign-owner-switch",
		graph::Write(document),
		sameOwner.View(),
		rebound.View()
	);
	if (namedMesh) {
		bindings[0].Owner = first;
		const auto survivor = fixture.Render.TextureHandle(common, second);
		uint64_t settledBufferBytes = 0;
		for (size_t cycle = 0; cycle < 12; ++cycle) {
			INFO("owner retirement cycle " << cycle);
			view.Damage.Scene = true;
			const auto submitted = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			REQUIRE(submitted.Ran(core::Name("gbuffer")));
			view.Damage = {};
			const auto before = fixture.Render.MemoryStatistics();
			// Retire before any readback wait. The submitted draw still owns its reads.
			fixture.Render.DropContentOwner(first);
			const auto after = fixture.Render.MemoryStatistics();
			// A flat pixel of zeros and ones keeps one byte.
			CHECK(after.TextureBytes + 1 == before.TextureBytes);
			CHECK(after.Textures + 1 == before.Textures);
			CHECK(after.ReleasedBytes == before.ReleasedBytes + 1);
			CHECK(fixture.Render.TextureHandle(common, first) == nullptr);
			CHECK(fixture.Render.TextureHandle(common, second) == survivor);
			const auto inFlight = CaptureResource(
				fixture.Render,
				core::Name("albedo"),
				view.Slot,
				target.Width,
				target.Height,
				ImageFormat::Rgba8Unorm
			);
			CHECK(CompareImages(reversed.View(), inFlight.View()).Passed());
			const auto removed = capture();
			CheckImage(
				fixture.Render,
				"content-binding",
				"retired-mesh",
				graph::Write(document),
				retired.View(),
				removed.View()
			);
			// Reusing the owner must invalidate quiet views and refill its retired ranges.
			upload(common, 0xFF0000FFu, first);
			auto mesh = PlaneMesh();
			assets::Submesh material;
			material.IndexCount = 6;
			material.Texture = common.Text();
			mesh.Submeshes.push_back(std::move(material));
			REQUIRE(fixture.Render.AddMesh(core::Name("fixture.plane"), mesh, first));
			const auto restored = capture();
			CHECK(CompareImages(reversed.View(), restored.View()).Passed());
			const auto resident = fixture.Render.MemoryStatistics();
			CHECK(resident.TextureBytes == before.TextureBytes);
			CHECK(resident.Textures == before.Textures);
			if (cycle == 3) settledBufferBytes = resident.BufferBytes;
			if (cycle > 3) CHECK(resident.BufferBytes == settledBufferBytes);
		}
	}
}

TEST_CASE("graph images replace stale geometry after edits and camera motion", "[render][gpu][fixture][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	const auto document = InstallFixture(fixture.Render);
	std::array planes{Plane{0.7f, 0.35f, 3, 0.62f, 0.39f, 0xFF0000FFu}};
	render::SceneTarget target{79, 53};
	render::View view;
	view.World = 902;
	view.WorldName = core::Name("fixture.edits");
	view.Pipeline = core::Name("fixture.pbr");
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.5707963267948966f;
	view.Camera.NearPlane = 0.25f;
	view.Camera.FarPlane = 32;
	render::OverlayImage overlay;
	for (uint32_t step = 0; step < 4; step++) {
		if (step == 1) {
			planes[0].X = -0.65f;
			planes[0].Colour = 0xFF00FF00u;
		}
		if (step == 2) {
			view.CameraFrame.Position = {0.35f, -0.2f, 0.5f};
		}
		const std::span<const Plane> visible = step == 3 ? std::span<const Plane>{} : std::span(planes);
		const auto instances = DrawPlanes(visible);
		view.Instances = instances;
		fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		CheckPlanes(fixture.Render, document, "edit-" + std::to_string(step), visible, view);
	}
}

TEST_CASE("static scene residency stays bounded and settles after edits", "[render][gpu][fixture][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	InstallFixture(fixture.Render);
	std::array planes{
		Plane{-.70f, -.35f, 4, .09f, .09f, 0xFF0000FFu},
		Plane{-.50f, -.25f, 4, .09f, .09f, 0xFF00FF00u},
		Plane{-.30f, -.15f, 4, .09f, .09f, 0xFFFF0000u},
		Plane{-.10f, -.05f, 4, .09f, .09f, 0xFFFFFF00u},
		Plane{.10f, .05f, 4, .09f, .09f, 0xFFFF00FFu},
		Plane{.30f, .15f, 4, .09f, .09f, 0xFF00FFFFu},
		Plane{.50f, .25f, 4, .09f, .09f, 0xFFFFFFFFu},
		Plane{.70f, .35f, 4, .09f, .09f, 0xFF8080FFu},
	};
	auto instances = DrawPlanes(planes);
	render::SceneTarget target{79, 53};
	render::View view;
	view.World = 907;
	view.WorldName = core::Name("fixture.residency");
	view.Pipeline = core::Name("fixture.pbr");
	view.Target = &target;
	view.Instances = instances;
	view.Camera.FieldOfViewRadians = 1.5707963267948966f;
	view.Camera.NearPlane = .25f;
	view.Camera.FarPlane = 32;
	render::OverlayImage overlay;
	const auto render = [&] { return fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false); };
	const auto checkSettled = [&](const render::GpuMemoryStatistics &baseline) {
		const auto frame = render();
		CHECK(frame.UploadedBytes == 0);
		const auto memory = fixture.Render.MemoryStatistics();
		CHECK(memory.BufferAllocations == baseline.BufferAllocations);
		CHECK(memory.TransferBufferAllocations == baseline.TransferBufferAllocations);
		CHECK(memory.TextureAllocations == baseline.TextureAllocations);
	};

	// Warm the index versions and the first changed-row transfer before measuring reuse.
	for (size_t frame = 0; frame < 8; ++frame) {
		if (frame == 3) {
			planes[0].X += .01f;
			instances = DrawPlanes(planes);
			view.Instances = instances;
		}
		REQUIRE(render().Submitted);
	}
	const auto warm = fixture.Render.MemoryStatistics();
	for (size_t frame = 0; frame < 8; ++frame) {
		checkSettled(warm);
	}

	planes[1].X += .12f;
	instances = DrawPlanes(planes);
	view.Instances = instances;
	const auto oneRow = render();
	INFO("one changed row uploaded " << oneRow.UploadedBytes << " bytes");
	REQUIRE(oneRow.UploadedBytes > 0);
	for (size_t frame = 0; frame < 8; ++frame) {
		checkSettled(warm);
	}

	planes[0].Y += .11f;
	planes.back().Y -= .11f;
	instances = DrawPlanes(planes);
	view.Instances = instances;
	const auto distantRows = render();
	INFO("two distant changed rows uploaded " << distantRows.UploadedBytes << " bytes");
	CHECK(distantRows.UploadedBytes == oneRow.UploadedBytes * 2);
	for (size_t frame = 0; frame < 8; ++frame) {
		checkSettled(warm);
	}
}

TEST_CASE(
	"instance prefix batches match full uploads and recover cancelled frames",
	"[render][gpu][fixture][instance-prefix][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	const auto document = InstallFixture(fixture.Render);
	graph::PipelineDocument transfer;
	for (const auto &edit : document.Edits()) {
		transfer.Record(edit);
		if (edit.Kind == graph::EditKind::AddNode &&
			(edit.NodeKind == core::Name("mesh-residency") || edit.NodeKind == core::Name("delta-upload"))) {
			transfer.Record({.Kind = graph::EditKind::Set, .Key = core::Name("queue"), .Value = "transfer"});
		}
	}
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(graph::Build(transfer, pipeline, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(fixture.Render.SetPipeline(core::Name("fixture.full-upload"), pipeline));

	std::vector<Plane> planes;
	for (size_t index = 0; index < 512; index++) {
		planes.push_back(
			{-1.55f + .1f * (index % 32),
			 -.75f + .1f * (index / 32),
			 4,
			 .035f,
			 .035f,
			 index % 2 == 0 ? 0xFF0000FFu : 0xFF00FF00u}
		);
	}
	auto instances = DrawPlanes(planes);
	const render::SceneTarget target{83, 59};
	std::array<render::View, 2> views;
	for (size_t index = 0; index < views.size(); index++) {
		auto &view = views[index];
		view.World = 920 + index;
		view.WorldName = core::Name(index == 0 ? "fixture.prefix" : "fixture.full");
		view.Slot = index;
		view.Pipeline = core::Name(index == 0 ? "fixture.pbr" : "fixture.full-upload");
		view.Instances = instances;
		view.Target = &target;
		view.Camera.FieldOfViewRadians = 1.5707963267948966f;
		view.Camera.NearPlane = .25f;
		view.Camera.FarPlane = 32;
	}
	render::OverlayImage overlay;
	const auto render = [&] { return fixture.Render.Render(views, overlay, nullptr, false); };
	const auto move = [&] {
		for (auto &instance : instances)
			instance.Frame.Position.X += .1f;
		for (auto &view : views) {
			view.Instances = instances;
			view.Damage.Objects = true;
		}
	};
	const auto samePixels = [&] {
		const auto compact = CaptureResource(
			fixture.Render, core::Name("albedo"), 0, target.Width, target.Height, ImageFormat::Rgba8Unorm
		);
		const auto full = CaptureResource(
			fixture.Render, core::Name("albedo"), 1, target.Width, target.Height, ImageFormat::Rgba8Unorm
		);
		CHECK(compact.Bytes == full.Bytes);
	};
	for (size_t frame = 0; frame < 8; frame++)
		REQUIRE(render().Submitted);
	CHECK(render().UploadedBytes == 0);
	const auto before = CaptureResource(
		fixture.Render, core::Name("albedo"), 0, target.Width, target.Height, ImageFormat::Rgba8Unorm
	);

	move();
	const auto compact = render();
	REQUIRE(compact.Submitted);
	CHECK(compact.UploadedBytes == 512 * (36 + 80));
	CHECK(compact.ComputeDispatches == 1);
	const auto after = CaptureResource(
		fixture.Render, core::Name("albedo"), 0, target.Width, target.Height, ImageFormat::Rgba8Unorm
	);
	CHECK(after.Bytes != before.Bytes);
	samePixels();

	// One changed tail escalates the complete batch, even when every other row only moved.
	move();
	instances[0].HalfExtent.X += .005f;
	const auto changedTail = render();
	REQUIRE(changedTail.Submitted);
	CHECK(changedTail.UploadedBytes == 512 * 80 * 2);
	CHECK(changedTail.ComputeDispatches == 0);
	samePixels();

	move();
	instances.back().Source += 1000;
	const auto newIdentity = render();
	REQUIRE(newIdentity.Submitted);
	CHECK(newIdentity.ComputeDispatches == 0);
	samePixels();
	for (size_t frame = 0; frame < 8; frame++)
		REQUIRE(render().Submitted);

	struct ResetFailure {
		~ResetFailure() {
			render::test_support::FrameBatchSubmitFailure.Disarm();
		}
	} reset;
	move();
	render::test_support::FrameBatchSubmitFailure.Arm();
	const auto cancelled = render();
	CHECK_FALSE(cancelled.Submitted);
	CHECK(cancelled.ComputeDispatches == 1);
	render::test_support::FrameBatchSubmitFailure.Disarm();
	const auto recovered = render();
	REQUIRE(recovered.Submitted);
	CHECK(recovered.ComputeDispatches == 0);
	CHECK(recovered.UploadedBytes >= 512 * 80 * 2);
	samePixels();
	move();
	const auto resumed = render();
	REQUIRE(resumed.Submitted);
	CHECK(resumed.UploadedBytes == 512 * (36 + 80));
	CHECK(resumed.ComputeDispatches == 1);
	samePixels();
}

TEST_CASE("pinhole reference has known coverage and rejects clipped planes", "[render][fixture-math]") {
	scene::Camera camera;
	camera.FieldOfViewRadians = 1.5707963267948966f;
	camera.NearPlane = 0.25f;
	camera.FarPlane = 32;
	const std::array planes{Plane{0, 0, 2, 1, 1, 0xFF0000FFu}};
	const ExpectedImages expected = ProjectPlanes(planes, 4, 4, camera, {});
	const std::vector<uint32_t> colours{
		0,
		0,
		0,
		0,
		0,
		0xFF0000FFu,
		0xFF0000FFu,
		0,
		0,
		0xFF0000FFu,
		0xFF0000FFu,
		0,
		0,
		0,
		0,
		0,
	};
	CHECK(expected.Albedo == colours);
	CHECK(expected.Depth[0] == 32);
	CHECK(expected.Depth[5] == 2);
	camera.NearPlane = 2.5f;
	CHECK(ProjectPlanes(planes, 4, 4, camera, {}).Albedo == std::vector<uint32_t>(16));
	camera.NearPlane = 0.25f;
	camera.FarPlane = 1.5f;
	CHECK(ProjectPlanes(planes, 4, 4, camera, {}).Albedo == std::vector<uint32_t>(16));
}

TEST_CASE(
	"graph projection honours changed field of view and clipping distances", "[render][gpu][fixture][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	const auto document = InstallFixture(fixture.Render);
	const std::array planes{
		Plane{0, 0, 0.2f, 2, 2, 0xFFFFFFFFu},
		Plane{-0.6f, 0.4f, 4, 0.47f, 0.32f, 0xFF0000FFu},
		Plane{0.5f, -0.3f, 5, 0.54f, 0.62f, 0xFF00FF00u},
		Plane{0, 0, 20, 20, 20, 0xFFFF0000u},
	};
	const auto instances = DrawPlanes(planes);
	const render::SceneTarget target{97, 61};
	render::View view;
	view.World = 903;
	view.WorldName = core::Name("fixture.lens");
	view.Pipeline = core::Name("fixture.pbr");
	view.Instances = instances;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.0471975511965977f;
	view.Camera.NearPlane = 0.5f;
	view.Camera.FarPlane = 12;
	render::OverlayImage overlay;
	fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	CheckPlanes(fixture.Render, document, "changed-lens", planes, view);
}

TEST_CASE(
	"fitted camera projections preserve clipping and linear depth", "[render][gpu][fixture][projection][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	const auto document = InstallFixture(fixture.Render);
	const std::array planes{
		Plane{-1, 0.5f, 4, 0.8f, 0.6f, 0xFF0000FFu},
		Plane{3.7f, -0.3f, 3, 0.6f, 0.7f, 0xFF00FF00u},
		Plane{0.2f, -0.4f, 6, 4, 3, 0xFFFF0000u},
		Plane{0, 0, 0.1f, 20, 20, 0xFFFFFFFFu},
	};
	const auto instances = DrawPlanes(planes);
	const render::SceneTarget target{107, 73};
	render::View view;
	view.World = 906;
	view.WorldName = core::Name("fixture.fitted-camera");
	view.Pipeline = core::Name("fixture.pbr");
	view.Target = &target;
	view.Instances = instances;
	view.Camera.NearPlane = 0.5f;
	view.Camera.FarPlane = 32;
	view.Camera.FieldOfViewRadians = 1.0471975511965977f;
	render::OverlayImage overlay;
	for (const bool placed : {false, true}) {
		// Apply the same rigid placement to camera and geometry. The independent
		// local-space pinhole oracle is unchanged, while graph culling must use
		// both the fitted projection and the non-identity camera transform.
		view.CameraFrame = placed ? core::CFrame::LookAt({30, 4, 10}, {29, 3, 6}) : core::CFrame{};
		auto placedInstances = instances;
		for (auto &instance : placedInstances) {
			instance.Frame = view.CameraFrame * instance.Frame;
		}
		view.Instances = placedInstances;
		for (const bool orthographic : {false, true}) {
			for (const bool clipped : {false, true}) {
				// The oblique replacement tilts the far plane as well. All fixture
				// geometry lies well inside that plane; the independent near half-space
				// is the boundary tested here.
				if (orthographic && clipped) {
					continue;
				}
				FittedLens lens;
				lens.Orthographic = orthographic;
				lens.Left = orthographic ? -2.5 : -0.3;
				lens.Right = orthographic ? 4.5 : 0.9;
				lens.Bottom = orthographic ? -2 : -0.4;
				lens.Top = orthographic ? 2 : 0.6;
				if (clipped) {
					lens.ClipNormal = {0.25f, 0.1f, -1};
					lens.ClipDistance = 4.2;
				}
				view.Projection = orthographic ? glm::ortho(
													 static_cast<float>(lens.Left),
													 static_cast<float>(lens.Right),
													 static_cast<float>(lens.Bottom),
													 static_cast<float>(lens.Top),
													 view.Camera.NearPlane,
													 view.Camera.FarPlane
												 )
											   : glm::frustum(
													 static_cast<float>(lens.Left),
													 static_cast<float>(lens.Right),
													 static_cast<float>(lens.Bottom),
													 static_cast<float>(lens.Top),
													 view.Camera.NearPlane,
													 view.Camera.FarPlane
												 );
				if (clipped) {
					view.Projection = scene::ObliqueProjection(
						*view.Projection,
						view.CameraFrame,
						view.CameraFrame.VectorToWorldSpace(lens.ClipNormal),
						static_cast<float>(lens.ClipDistance) +
							view.CameraFrame.VectorToWorldSpace(lens.ClipNormal)
								.Dot(view.CameraFrame.Position)
					);
				}
				const ExpectedImages expected =
					ProjectFittedPlanes(planes, target.Width, target.Height, view.Camera, {}, lens);
				REQUIRE(std::count_if(expected.Albedo.begin(), expected.Albedo.end(), [](uint32_t pixel) {
							return pixel != 0;
						}) > 100);
				const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
				REQUIRE(frame.Ran(core::Name("gbuffer")));
				REQUIRE(frame.Ran(core::Name("depth-linearise")));
				const std::string name = std::string(
											 orthographic ? "orthographic"
											 : clipped	  ? "oblique"
														  : "off-axis"
										 ) +
										 (placed ? "-placed" : "");
				std::ostringstream inputs;
				inputs << "projection=" << name << " extents=" << lens.Left << ',' << lens.Right << ','
					   << lens.Bottom << ',' << lens.Top << " near=" << view.Camera.NearPlane
					   << " far=" << view.Camera.FarPlane << " clip=" << lens.ClipNormal.X << ','
					   << lens.ClipNormal.Y << ',' << lens.ClipNormal.Z << ',' << lens.ClipDistance
					   << "\ncamera=" << view.CameraFrame.Position.X << ',' << view.CameraFrame.Position.Y
					   << ',' << view.CameraFrame.Position.Z << " placed=" << placed << "\nseed=0 samples=1\n"
					   << graph::Write(document);
				const CapturedImage albedo = CaptureResource(
					fixture.Render,
					core::Name("albedo"),
					0,
					target.Width,
					target.Height,
					ImageFormat::Rgba8Unorm
				);
				CheckImage(
					fixture.Render,
					name,
					"albedo",
					inputs.str(),
					{target.Width,
					 target.Height,
					 ImageFormat::Rgba8Unorm,
					 std::as_bytes(std::span(expected.Albedo))},
					albedo.View()
				);
				const CapturedImage depth = CaptureResource(
					fixture.Render,
					core::Name("linear-depth"),
					0,
					target.Width,
					target.Height,
					ImageFormat::R32Float
				);
				ImageTolerance tolerance;
				tolerance.Absolute = 0.001;
				CheckImage(
					fixture.Render,
					name,
					"linear-depth",
					inputs.str(),
					{target.Width,
					 target.Height,
					 ImageFormat::R32Float,
					 std::as_bytes(std::span(expected.Depth))},
					depth.View(),
					tolerance
				);
			}
		}
	}
	view.CameraFrame = {};
	view.Instances = instances;
	for (const float invalid : {0.0f, std::numeric_limits<float>::infinity()}) {
		view.Projection = glm::mat4{invalid};
		const auto refused = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		CHECK_FALSE(refused.Ran(core::Name("gbuffer")));
	}
	view.Projection.reset();
	fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	CheckPlanes(fixture.Render, document, "fitted-to-perspective", planes, view);
}

TEST_CASE("batched cameras keep world residency and view images separate", "[render][gpu][fixture][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	const auto document = InstallFixture(fixture.Render);
	std::array firstPlanes{Plane{-0.5f, 0.4f, 3, 0.43f, 0.37f, 0xFF0000FFu}};
	std::array secondPlanes{Plane{0.6f, -0.35f, 4, 0.57f, 0.46f, 0xFFFF0000u}};
	auto firstInstances = DrawPlanes(firstPlanes);
	auto secondInstances = DrawPlanes(secondPlanes);
	const render::SceneTarget target{83, 59};
	std::array<render::View, 3> views;
	for (size_t index = 0; index < views.size(); index++) {
		auto &view = views[index];
		view.Slot = index;
		view.World = index == 1 ? 905 : 904;
		view.WorldName = core::Name(index == 1 ? "fixture.world-b" : "fixture.world-a");
		view.Pipeline = core::Name("fixture.pbr");
		view.Instances = index == 1 ? std::span(secondInstances) : std::span(firstInstances);
		view.Damage.Objects = true;
		view.Target = &target;
		view.Camera.FieldOfViewRadians = 1.5707963267948966f;
		view.Camera.NearPlane = 0.25f;
		view.Camera.FarPlane = 32;
	}
	views[2].CameraFrame.Position.X = 0.4f;
	render::OverlayImage overlay;
	fixture.Render.Render(views, overlay, nullptr, false);
	CheckPlanes(fixture.Render, document, "world-a-first", firstPlanes, views[0]);
	CheckPlanes(fixture.Render, document, "world-b-first", secondPlanes, views[1]);
	CheckPlanes(fixture.Render, document, "world-a-second-camera", firstPlanes, views[2]);
	views[0].Damage = {};
	views[2].Damage = {};
	secondPlanes[0].Y = 0.6f;
	secondInstances = DrawPlanes(secondPlanes);
	views[1].Instances = secondInstances;
	views[1].Damage.Objects = true;
	fixture.Render.Render(views, overlay, nullptr, false);
	CheckPlanes(fixture.Render, document, "world-a-retained", firstPlanes, views[0]);
	CheckPlanes(fixture.Render, document, "world-b-edited", secondPlanes, views[1]);
	firstPlanes[0].X += .1f;
	secondPlanes[0].X -= .1f;
	firstInstances = DrawPlanes(firstPlanes);
	secondInstances = DrawPlanes(secondPlanes);
	views[0].Instances = views[2].Instances = firstInstances;
	views[1].Instances = secondInstances;
	for (auto &view : views) {
		view.Damage.Scene = true;
		view.Damage.Objects = true;
	}
	const auto prefixes = fixture.Render.Render(views, overlay, nullptr, false);
	REQUIRE(prefixes.Submitted);
	CHECK(prefixes.ComputeDispatches == 2);
	CheckPlanes(fixture.Render, document, "world-a-edited", firstPlanes, views[0]);
	CheckPlanes(fixture.Render, document, "world-b-edited-prefix", secondPlanes, views[1]);
	CheckPlanes(fixture.Render, document, "world-a-edited-second-camera", firstPlanes, views[2]);
}

TEST_CASE(
	"authored opaque colour and discard survive occlusion phases", "[render][gpu][authored-occlusion][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	const auto document = InstallFixture(fixture.Render);
	graph::PipelineDocument occlusion;
	for (const auto &edit : document.Edits()) {
		occlusion.Record(edit);
		if (edit.Kind == graph::EditKind::AddNode && edit.NodeKind == core::Name("cull-frustum"))
			occlusion.Record(
				{.Kind = graph::EditKind::Set, .Key = core::Name("culling"), .Value = "occlusion"}
			);
	}
	graph::RenderGraph graph;
	core::Name offender;
	REQUIRE(graph::Build(occlusion, graph, offender) == graph::PipelineDocumentStatus::Ok);
	REQUIRE(fixture.Render.SetPipeline(core::Name("fixture.occlusion"), graph));
	render::ShaderCompiler compiler;
	const auto program = compiler.Compile(
		"#version 450\nlayout(location=0) out vec4 colour;\n"
		"void main(){if(gl_FragCoord.x<64)discard;colour=vec4(0,0,1,1);}",
		render::ShaderStage::Fragment,
		"cutout.frag"
	);
	INFO(program.Error);
	REQUIRE_FALSE(program.Failed);
	const core::Name shader("fixture.cutout");
	REQUIRE(fixture.Render.AddShader(shader, program.SpirV));
	// Large rows enter the early phase. Small rows enter the late phase, with
	// both authored and ordinary materials on each side of the cutout.
	const std::array planes{
		Plane{0, 0, 6, 8, 8, 0xFF00FF00u},
		Plane{0, 0, 4, 4, 4, 0xFFFFFFFFu},
		Plane{1, 0, 2, .25f, 1, 0xFF0000FFu},
		Plane{-1, 0, 3, .1f, .1f, 0xFF00FFFFu},
		Plane{1.3f, .8f, 3, .1f, .1f, 0xFFFFFFFFu}
	};
	auto rows = DrawPlanes(planes);
	rows[1].Shader = rows[4].Shader = shader;
	render::SceneTarget target{129, 97};
	render::View view;
	view.World = 906;
	view.WorldName = core::Name("fixture.authored-occlusion");
	view.Pipeline = core::Name("fixture.pbr");
	view.Target = &target;
	view.Instances = rows;
	view.Camera.FieldOfViewRadians = 1.5707963267948966f;
	view.Camera.NearPlane = .25f;
	view.Camera.FarPlane = 32;
	render::OverlayImage overlay;
	uint32_t drawCalls = 0;
	const auto capture = [&] {
		view.Damage.Scene = true;
		const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(frame.Ran(core::Name("gbuffer")));
		drawCalls = frame.DrawCalls;
		return std::array{
			CaptureResource(
				fixture.Render, core::Name("composed-image"), 0, 129, 97, ImageFormat::Rgba8Unorm
			),
			CaptureResource(fixture.Render, core::Name("linear-depth"), 0, 129, 97, ImageFormat::R32Float)
		};
	};
	const auto expected = capture();
	const auto ordinaryPassDraws = drawCalls;
	rows[1].Shader = rows[4].Shader = {};
	const auto ordinary = capture();
	REQUIRE_FALSE(CompareImages(expected[0].View(), ordinary[0].View()).Passed());
	REQUIRE_FALSE(CompareImages(expected[1].View(), ordinary[1].View()).Passed());
	rows[1].Shader = rows[4].Shader = shader;
	view.Pipeline = core::Name("fixture.occlusion");
	for (int repeat = 0; repeat < 2; ++repeat) {
		const auto actual = capture();
		CHECK(drawCalls > ordinaryPassDraws);
		CheckImage(
			fixture.Render,
			"authored-occlusion",
			"colour",
			graph::Write(occlusion),
			expected[0].View(),
			actual[0].View()
		);
		CheckImage(
			fixture.Render,
			"authored-occlusion",
			"depth",
			graph::Write(occlusion),
			expected[1].View(),
			actual[1].View()
		);
	}
}

namespace {
	// One plane facing the camera, captured after tonemapping.
	struct PlaneScene {
		FixtureDevice Fixture;
		render::SceneTarget Target{129, 65};
		render::View View;
		render::OverlayImage Overlay;
		scene::DrawInstance Surface;
		std::vector<scene::DrawInstance> Drawn;

		explicit PlaneScene(core::Name texture) {
			Fixture.Initialise();
			InstallFixture(Fixture.Render);
			Surface = DrawPlanes(std::array{Plane{0, 0, 4, 2.5f, 2.5f, 0xFFFFFFFFu}}).front();
			Surface.Texture = texture;
			View.World = 933;
			View.WorldName = core::Name("world:skin");
			View.Pipeline = core::Name("fixture.pbr");
			View.Target = &Target;
			View.Camera.FieldOfViewRadians = 1.5707963267948966f;
			View.Camera.NearPlane = .25f;
			View.Camera.FarPlane = 32;
		}
		// Drawn with the plane, such as a shadow caster.
		std::vector<scene::DrawInstance> Others;
		CapturedImage Capture() {
			Drawn = Others;
			Drawn.push_back(Surface);
			View.Instances = Drawn;
			View.Damage.Scene = true;
			const auto frame = Fixture.Render.Render(std::span(&View, 1), Overlay, nullptr, false);
			REQUIRE(frame.Ran(core::Name("deferred-lighting")));
			return CapturePresentationResource(
				Fixture.Render, core::Name("composed-image"), View.Slot, Target.Width, Target.Height
			);
		}
		std::array<int, 3> At(const CapturedImage &image, uint32_t x, uint32_t y) const {
			const size_t offset = size_t(y) * image.RowStrideBytes + size_t(x) * 4;
			return {
				std::to_integer<int>(image.Bytes[offset]),
				std::to_integer<int>(image.Bytes[offset + 1]),
				std::to_integer<int>(image.Bytes[offset + 2])
			};
		}
		int AlphaAt(const CapturedImage &image, uint32_t x, uint32_t y) const {
			return std::to_integer<int>(image.Bytes[size_t(y) * image.RowStrideBytes + size_t(x) * 4 + 3]);
		}
	};
}

namespace {
	// Appends a closed surface of revolution about +Y to mesh: a sphere when
	// halfHeight is zero, else a capped cylinder. UVs fill UDIM tile `tile`
	// (1001 + u) with a small inset, as a body's seven tiles do.
	void
	AppendPart(assets::MeshData &mesh, core::Vector3 centre, float radius, float halfHeight, uint32_t tile) {
		constexpr uint32_t AROUND = 24, ALONG = 16;
		const auto base = static_cast<uint32_t>(mesh.Vertices.size());
		const float tileU = float(tile - 1001);
		for (uint32_t row = 0; row <= ALONG; ++row) {
			const float t = float(row) / ALONG;
			for (uint32_t column = 0; column <= AROUND; ++column) {
				const float angle = float(column) / AROUND * 6.2831853f;
				core::Vector3 normal, position;
				if (halfHeight == 0.0f) {
					const float polar = t * 3.14159265f;
					normal = {
						std::sin(polar) * std::sin(angle), std::cos(polar), std::sin(polar) * std::cos(angle)
					};
					position = centre + normal * radius;
				} else {
					normal = {std::sin(angle), 0.0f, std::cos(angle)};
					position =
						centre + normal * radius + core::Vector3{0.0f, halfHeight * (1.0f - 2.0f * t), 0.0f};
				}
				mesh.Vertices.push_back(
					{{position.X, position.Y, position.Z},
					 {normal.X, normal.Y, normal.Z},
					 {tileU + 0.02f + 0.96f * float(column) / AROUND, 0.02f + 0.96f * t}}
				);
			}
		}
		for (uint32_t row = 0; row < ALONG; ++row)
			for (uint32_t column = 0; column < AROUND; ++column) {
				const uint32_t a = base + row * (AROUND + 1) + column, b = a + 1, c = a + AROUND + 1,
							   d = c + 1;
				// Counter-clockwise seen from outside, matching PlaneMesh.
				for (const uint32_t index : {a, c, b, b, c, d})
					mesh.Indices.push_back(index);
			}
	}

	// Centres a mesh on its bounds so an instance's HalfExtent places it unscaled.
	core::Vector3 Centre(assets::MeshData &mesh) {
		mesh.ComputeBounds();
		const core::Vector3 middle = (mesh.Minimum + mesh.Maximum) * 0.5f;
		for (auto &vertex : mesh.Vertices) {
			vertex.Position[0] -= middle.X;
			vertex.Position[1] -= middle.Y;
			vertex.Position[2] -= middle.Z;
		}
		mesh.ComputeBounds();
		return middle;
	}
}

namespace {
	// Tiles 1001 to 1007.
	constexpr uint32_t UDIM_TILES = 7;

	// A distinct solid colour for each tile.
	std::array<uint8_t, 4> UdimColour(uint32_t tile) {
		const uint32_t number = tile + 1;
		return {
			uint8_t(number & 1 ? 255 : 20),
			uint8_t(number & 2 ? 255 : 20),
			uint8_t(number & 4 ? 255 : 20),
			255
		};
	}

	// Seven solid textures at full tier size: tile 1001 is the Ultra 8192 face
	// tile, the rest are High tier 4096.
	//
	// @return The composed tile set naming them.
	template <typename ColourOf>
	std::string AddUdimSet(FixtureDevice &fixture, const std::string &prefix, const ColourOf &colourOf) {
		std::vector<scene::UdimTile> tiles;
		for (uint32_t tile = 0; tile < UDIM_TILES; ++tile) {
			assets::TextureData texture;
			texture.Width = texture.Height = tile == 0 ? 8192 : 4096;
			texture.Format = assets::TextureFormat::RGBA8_LINEAR;
			texture.Pixels.resize(size_t(texture.Width) * texture.Height * 4);
			const std::array<uint8_t, 4> colour = colourOf(tile);
			std::memcpy(texture.Pixels.data(), colour.data(), colour.size());
			for (size_t filled = colour.size(); filled < texture.Pixels.size(); filled *= 2)
				std::memcpy(texture.Pixels.data() + filled, texture.Pixels.data(), filled);
			const core::Name name(prefix + std::to_string(1001 + tile));
			REQUIRE(fixture.Render.AddTexture(name, texture));
			tiles.push_back({uint16_t(1001 + tile), name});
		}
		return scene::ComposeTileSet(tiles);
	}

	// A flat row of quads, each showing its own tile of the set named `colours`.
	void CheckUdimStrip(FixtureDevice &fixture, const std::string &colours) {
		// Seven quads in a row; quad k carries UVs inside tile 1001 + k, as a body's tiles do.
		constexpr uint32_t TILES = UDIM_TILES;
		assets::MeshData strip;
		for (uint32_t tile = 0; tile < TILES; ++tile) {
			const float left = -3.5f + float(tile), u = float(tile);
			const auto base = static_cast<uint32_t>(strip.Vertices.size());
			strip.Vertices.push_back({{left, -0.5f, 0}, {0, 0, 1}, {u + 0.02f, 0.98f}});
			strip.Vertices.push_back({{left + 1, -0.5f, 0}, {0, 0, 1}, {u + 0.98f, 0.98f}});
			strip.Vertices.push_back({{left + 1, 0.5f, 0}, {0, 0, 1}, {u + 0.98f, 0.02f}});
			strip.Vertices.push_back({{left, 0.5f, 0}, {0, 0, 1}, {u + 0.02f, 0.02f}});
			for (const uint32_t index : {0u, 1u, 2u, 0u, 2u, 3u})
				strip.Indices.push_back(base + index);
		}
		strip.ComputeBounds();
		REQUIRE(fixture.Render.AddMesh(core::Name("fixture.udim-strip"), strip));
		scene::DrawInstance body;
		body.Source = 1;
		body.Frame.Position = {0, 0, -4};
		body.HalfExtent = {3.5f, 0.5f, 0.01f};
		body.Tint = {1, 1, 1};
		body.Mesh = core::Name("fixture.udim-strip");
		body.Texture = core::Name(colours);
		body.CastShadow = false;
		render::SceneTarget target{TILES * 16 + 1, 33};
		render::View view;
		view.World = 932;
		view.WorldName = core::Name("world:udim");
		view.Pipeline = core::Name("fixture.pbr");
		view.Target = &target;
		view.Camera.FieldOfViewRadians = 1.5707963267948966f;
		view.Camera.NearPlane = .25f;
		view.Camera.FarPlane = 32;
		view.Instances = std::span(&body, 1);
		render::OverlayImage overlay;
		const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(frame.Ran(core::Name("gbuffer")));
		const auto albedo = CaptureResource(
			fixture.Render,
			core::Name("albedo"),
			view.Slot,
			target.Width,
			target.Height,
			ImageFormat::Rgba8Unorm
		);
		// A 90 degree vertical lens at distance 4 sees half-height 4 and half-width 4 * aspect.
		const double halfWidth = 4.0 * target.Width / target.Height;
		for (uint32_t tile = 0; tile < TILES; ++tile) {
			const double world = -3.5 + tile + 0.5;
			const auto x = static_cast<uint32_t>((world / halfWidth * 0.5 + 0.5) * target.Width);
			const size_t offset = size_t(target.Height / 2) * albedo.RowStrideBytes + size_t(x) * 4;
			const auto expected = UdimColour(tile);
			INFO("tile " << 1001 + tile << " at column " << x);
			// Bright and dark channels stay apart; the albedo target may store them encoded.
			for (size_t channel = 0; channel < 3; ++channel)
				CHECK(
					(std::to_integer<uint8_t>(albedo.Bytes[offset + channel]) > 200) ==
					(expected[channel] == 255)
				);
		}
	}
}

TEST_CASE(
	"a UDIM set draws each tile on its own UV tile of a strip and on its part of a body",
	"[render][gpu][udim][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	InstallFixture(fixture.Render);
	struct Part {
		core::Vector3 Centre;
		float Radius;
		float HalfHeight;
	};
	// Head 1001, torso 1002, arms 1003 and 1004, legs 1005 and 1006, right hand 1007.
	const std::array<Part, 7> parts{{
		{{0.0f, 1.55f, 0.0f}, 0.24f, 0.0f},
		{{0.0f, 0.75f, 0.0f}, 0.3f, 0.45f},
		{{-0.55f, 0.85f, 0.0f}, 0.1f, 0.38f},
		{{0.55f, 0.85f, 0.0f}, 0.1f, 0.38f},
		{{-0.16f, -0.25f, 0.0f}, 0.12f, 0.5f},
		{{0.16f, -0.25f, 0.0f}, 0.12f, 0.5f},
		{{0.55f, 0.32f, 0.0f}, 0.12f, 0.0f},
	}};
	assets::MeshData body;
	for (uint32_t index = 0; index < parts.size(); ++index)
		AppendPart(body, parts[index].Centre, parts[index].Radius, parts[index].HalfHeight, 1001 + index);
	const core::Vector3 middle = Centre(body);
	REQUIRE(fixture.Render.AddMesh(core::Name("fixture.body"), body));
	const std::string colours = AddUdimSet(fixture, "fixture.body.albedo.", UdimColour);
	CheckUdimStrip(fixture, colours);
	const std::string normals = AddUdimSet(fixture, "fixture.body.normal.", [](uint32_t) {
		return std::array<uint8_t, 4>{128, 128, 255, 255};
	});
	scene::DrawInstance instance;
	instance.Source = 1;
	instance.Frame.Position = core::Vector3{0.0f, 0.0f, -3.0f} + middle;
	instance.HalfExtent = (body.Maximum - body.Minimum) * 0.5f;
	instance.Tint = {1, 1, 1};
	instance.Mesh = core::Name("fixture.body");
	instance.Texture = core::Name(colours);
	instance.NormalMap = core::Name(normals);
	instance.CastShadow = false;
	render::SceneTarget target{257, 193};
	render::View view;
	view.World = 934;
	view.WorldName = core::Name("world:body");
	view.Pipeline = core::Name("fixture.pbr");
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.5707963267948966f;
	view.Camera.NearPlane = .25f;
	view.Camera.FarPlane = 32;
	view.Instances = std::span(&instance, 1);
	render::OverlayImage overlay;
	REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Ran(core::Name("gbuffer")));
	const auto albedo = CaptureResource(
		fixture.Render, core::Name("albedo"), view.Slot, target.Width, target.Height, ImageFormat::Rgba8Unorm
	);
	// A 90 degree vertical lens at distance 3 maps a world unit to half the height over 3.
	const double scale = target.Height * 0.5 / 3.0;
	for (uint32_t tile = 0; tile < parts.size(); ++tile) {
		// The front of each part, nearest the camera.
		const auto &part = parts[tile];
		const double depth = 3.0 - part.Radius;
		const double perUnit = target.Height * 0.5 / depth;
		const auto x = static_cast<uint32_t>(target.Width * 0.5 + part.Centre.X * perUnit);
		const auto y = static_cast<uint32_t>(target.Height * 0.5 - part.Centre.Y * perUnit);
		const size_t offset = size_t(y) * albedo.RowStrideBytes + size_t(x) * 4;
		const auto expected = UdimColour(tile);
		INFO("tile " << 1001 + tile << " at " << x << "," << y << " (scale " << scale << ")");
		for (size_t channel = 0; channel < 3; ++channel)
			CHECK(
				(std::to_integer<uint8_t>(albedo.Bytes[offset + channel]) > 200) == (expected[channel] == 255)
			);
	}
}

TEST_CASE(
	"authored surfaces draw in the G-buffer with their own normals and light", "[render][gpu][skin][.]"
) {
	PlaneScene plane(core::Name("fixture.white"));
	scene::WorldLighting sun;
	sun.Direction = core::Vector3{0.0f, 0.0f, -1.0f};
	sun.Direct = {0.5f, 0.5f, 0.5f};
	sun.Ambient = {0, 0, 0};
	sun.OutdoorAmbient = {0, 0, 0};
	plane.Fixture.Render.SetLighting(sun);
	plane.View.Lighting = sun;
	const auto install = [&](const char *name, std::string source) {
		const auto assembled = render::AssembleShader(name, source, {});
		REQUIRE(assembled.Error.empty());
		render::ShaderCompiler compiler;
		compiler.SetOptimise(true);
		const auto forward = compiler.Compile(assembled.Forward, render::ShaderStage::Fragment, name);
		const auto gbuffer = compiler.Compile(assembled.GBuffer, render::ShaderStage::Fragment, name);
		INFO(forward.Error << gbuffer.Error);
		REQUIRE_FALSE(forward.Failed);
		REQUIRE_FALSE(gbuffer.Failed);
		REQUIRE(plane.Fixture.Render.AddMaterialShader(core::Name(name), forward.SpirV, {}, gbuffer.SpirV));
	};
	install(
		"surface.red", "void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(1, 0, 0); }"
	);
	install(
		"surface.flat",
		"void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(0, 0, 1);"
		" o.Normal = normalize(vec3(1, 0, 1)); o.User = 0.5; }\n"
		"vec3 Light(SurfaceOutput s, LightSample l) { return vec3(0, l.IsSun ? 1.0 : 0.0, 0) * l.Colour; }"
	);
	const uint32_t x = plane.Target.Width / 2, y = plane.Target.Height / 2;
	const auto plain = plane.At(plane.Capture(), x, y);
	CHECK(plain[0] == plain[1]);

	// Surface only: the engine lights it.
	plane.Surface.Shader = core::Name("surface.red");
	const auto red = plane.At(plane.Capture(), x, y);
	CHECK(red[0] > 60);
	CHECK(red[1] < red[0] / 3);

	// Surface and Light: the author lights it, and the G-buffer keeps the surface.
	plane.Surface.Shader = core::Name("surface.flat");
	const auto litImage = plane.Capture();
	const auto lit = plane.At(litImage, x, y);
	CHECK(lit[1] > 60);
	CHECK(lit[0] < 10);
	CHECK(lit[2] < 10);
	// User rides in the G-buffer's emissive alpha for passes; the image stays opaque,
	// or anything composing it by alpha washes the surface toward what is behind.
	CHECK(plane.AlphaAt(litImage, x, y) == 255);
	// Its G-buffer normal is the author's, and the marker tells deferred lighting
	// to leave the pixel alone.
	const auto normal = CaptureResource(
		plane.Fixture.Render,
		core::Name("normal"),
		plane.View.Slot,
		plane.Target.Width,
		plane.Target.Height,
		ImageFormat::Rgba8Unorm
	);
	uint32_t texel = 0;
	std::memcpy(&texel, normal.Bytes.data() + size_t(y) * normal.RowStrideBytes + size_t(x) * 4, 4);
	const auto axis = [&](uint32_t shift) { return float(texel >> shift & 1023u) / 1023.0f * 2.0f - 1.0f; };
	CHECK(std::abs(axis(0) - 0.7071f) < 0.01f);
	CHECK(std::abs(axis(20) - 0.7071f) < 0.01f);
	CHECK((texel >> 30) == 1u);

	// A whole program is drawn ahead of the G-buffer and writes no albedo. Its pixels
	// cover the picture like any others, also where the program says less than one.
	render::ShaderCompiler compiler;
	const auto whole = compiler.Compile(
		"#version 450\nlayout(location=0) out vec4 colour; void main() { colour = vec4(0, 0, 1, 0.5); }",
		render::ShaderStage::Fragment,
		"whole.frag"
	);
	INFO(whole.Error);
	REQUIRE_FALSE(whole.Failed);
	REQUIRE(plane.Fixture.Render.AddMaterialShader(core::Name("whole"), whole.SpirV));
	plane.Surface.Shader = core::Name("whole");
	const auto wholeImage = plane.Capture();
	const auto drawn = plane.At(wholeImage, x, y);
	CHECK(drawn[2] > 60);
	CHECK(drawn[0] < 10);
	CHECK(plane.AlphaAt(wholeImage, x, y) == 255);
	plane.Surface.Shader = core::Name("surface.flat");

	// The forward module draws the same light when the surface is transparent.
	plane.Surface.Transparency = 0.02f;
	const auto blended = plane.At(plane.Capture(), x, y);
	CHECK(blended[1] > 60);
	CHECK(blended[2] < 20);
}

TEST_CASE("an authored surface keeps the part's ids and mesh coordinates", "[render][gpu][material][.]") {
	PlaneScene plane(core::Name("fixture.white"));
	const auto assembled = render::AssembleShader(
		"ids",
		"void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(1, 0, 0); }\n"
		"vec3 Light(SurfaceOutput s, LightSample l) { return s.Albedo * l.Colour; }\n",
		{}
	);
	REQUIRE(assembled.Error.empty());
	render::ShaderCompiler compiler;
	compiler.SetOptimise(true);
	const auto forward = compiler.Compile(assembled.Forward, render::ShaderStage::Fragment, "ids");
	const auto gbuffer = compiler.Compile(assembled.GBuffer, render::ShaderStage::Fragment, "ids");
	REQUIRE_FALSE(gbuffer.Failed);
	REQUIRE(plane.Fixture.Render.AddMaterialShader(core::Name("ids"), forward.SpirV, {}, gbuffer.SpirV));
	plane.Surface.ObjectLabel = 41;
	plane.Surface.SemanticLabel = 42;
	plane.Surface.PartLabel = 43;
	const auto ids = [&] {
		(void)plane.Capture();
		std::array<CapturedImage, 3> held;
		const std::array names{"object-ids", "semantic-ids", "part-ids"};
		for (size_t index = 0; index < names.size(); ++index)
			held[index] = CaptureResource(
				plane.Fixture.Render,
				core::Name(names[index]),
				plane.View.Slot,
				plane.Target.Width,
				plane.Target.Height,
				ImageFormat::R32Float
			);
		return held;
	};
	const auto engine = ids();
	uint32_t centre = 0;
	std::memcpy(
		&centre,
		engine[0].Bytes.data() + size_t(plane.Target.Height / 2) * engine[0].RowStrideBytes +
			size_t(plane.Target.Width / 2) * 4,
		4
	);
	CHECK(centre != 0);
	plane.Surface.Shader = core::Name("ids");
	const auto authored = ids();
	for (size_t index = 0; index < engine.size(); ++index) {
		INFO("plane " << index);
		CHECK(engine[index].Bytes == authored[index].Bytes);
	}
}

TEST_CASE("a part's grade reaches the engine and authored surface paths", "[render][gpu][material][.]") {
	PlaneScene plane(core::Name("fixture.white"));
	const auto assembled = render::AssembleShader(
		"plain", "void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(0.8); }\n", {}
	);
	REQUIRE(assembled.Error.empty());
	render::ShaderCompiler compiler;
	const auto forward = compiler.Compile(assembled.Forward, render::ShaderStage::Fragment, "plain");
	const auto gbuffer = compiler.Compile(assembled.GBuffer, render::ShaderStage::Fragment, "plain");
	REQUIRE_FALSE(forward.Failed);
	REQUIRE_FALSE(gbuffer.Failed);
	REQUIRE(plane.Fixture.Render.AddMaterialShader(core::Name("plain"), forward.SpirV, {}, gbuffer.SpirV));
	const uint32_t x = plane.Target.Width / 2, y = plane.Target.Height / 2;
	for (const core::Name shader : {core::Name{}, core::Name("plain")}) {
		INFO("shader " << shader.Text());
		plane.Surface.Shader = shader;
		plane.Surface.Effect = scene::SurfaceEffect::None;
		const auto ungraded = plane.At(plane.Capture(), x, y);
		CHECK(std::abs(ungraded[0] - ungraded[1]) < 24);
		// Night vision is the unambiguous grade: green well above the others.
		plane.Surface.Effect = scene::SurfaceEffect::NightVision;
		const auto graded = plane.At(plane.Capture(), x, y);
		CHECK(graded[1] > graded[0] + 40);
		CHECK(graded[1] > graded[2] + 40);
	}
}

TEST_CASE("authored parameters and textures come from the part", "[render][gpu][material][.]") {
	PlaneScene plane(core::Name("fixture.white"));
	const std::string source =
		"#pragma parameter vec3 tint = 0, 1, 0\n"
		"#pragma parameter float gain = 1\n"
		"#pragma texture mask\n"
		"void Surface(SurfaceInput i, inout SurfaceOutput o) {}\n"
		"vec3 Light(SurfaceOutput s, LightSample l) {\n"
		"	if (!l.IsSun) return vec3(0);\n"
		"	return tint * gain * (maskBound() ? texture(mask, vec2(0.5)).rgb : vec3(1));\n"
		"}\n";
	const auto assembled = render::AssembleShader("values", source, {});
	REQUIRE(assembled.Error.empty());
	render::ShaderCompiler compiler;
	compiler.SetOptimise(true);
	const auto forward = compiler.Compile(assembled.Forward, render::ShaderStage::Fragment, "values");
	const auto gbuffer = compiler.Compile(assembled.GBuffer, render::ShaderStage::Fragment, "values");
	INFO(forward.Error << gbuffer.Error);
	REQUIRE_FALSE(gbuffer.Failed);
	REQUIRE(plane.Fixture.Render.AddMaterialShader(core::Name("values"), forward.SpirV, {}, gbuffer.SpirV));
	scene::WorldLighting dark;
	dark.Ambient = {0, 0, 0};
	dark.OutdoorAmbient = {0, 0, 0};
	plane.Fixture.Render.SetLighting(dark);
	plane.View.Lighting = dark;
	plane.Surface.Shader = core::Name("values");
	const uint32_t x = plane.Target.Width / 2, y = plane.Target.Height / 2;
	const auto defaults = plane.At(plane.Capture(), x, y);
	CHECK(defaults[1] > 100);
	CHECK(defaults[0] < 10);

	const auto layout = scene::ParseMaterialLayout(source);
	scene::SurfaceAppearance appearance;
	const auto set = [&](const char *name, std::vector<float> values) {
		REQUIRE(scene::SetMaterialParameter(appearance, *layout.Find(name), values.data(), values.size()));
		std::copy(
			std::begin(appearance.MaterialParameters),
			std::end(appearance.MaterialParameters),
			std::begin(plane.Surface.MaterialParameters)
		);
		plane.Surface.MaterialParameterMask = appearance.MaterialParameterMask;
	};
	set("tint", {1, 0, 0});
	const auto red = plane.At(plane.Capture(), x, y);
	CHECK(red[0] > 100);
	CHECK(red[1] < 10);
	// A zero that was set is a zero, not the default.
	set("gain", {0});
	CHECK(plane.At(plane.Capture(), x, y)[0] < 10);
	set("gain", {});
	CHECK(plane.At(plane.Capture(), x, y)[0] > 100);

	assets::TextureData blue;
	blue.Width = blue.Height = 1;
	blue.Format = assets::TextureFormat::RGBA8;
	blue.Pixels = {std::byte{0}, std::byte{0}, std::byte{255}, std::byte{255}};
	REQUIRE(plane.Fixture.Render.AddTexture(core::Name("values.blue"), blue));
	plane.Surface.MaterialTexture0 = core::Name("values.blue");
	set("tint", {1, 1, 1});
	const auto masked = plane.At(plane.Capture(), x, y);
	CHECK(masked[2] > 100);
	CHECK(masked[0] < 10);
}

TEST_CASE("authored passes chain, read the user tag and run on demand", "[render][gpu][material][.]") {
	PlaneScene plane(core::Name("fixture.white"));
	render::ShaderCompiler compiler;
	compiler.SetOptimise(true);
	const auto compile = [&](const char *name, const char *source) {
		const auto assembled = render::AssembleShader(name, source, {});
		REQUIRE(assembled.Error.empty());
		auto compiled = compiler.Compile(assembled.Forward, render::ShaderStage::Fragment, name);
		INFO(compiled.Error);
		REQUIRE_FALSE(compiled.Failed);
		return std::pair(assembled, compiled);
	};
	const char *const tagged = "void Surface(SurfaceInput i, inout SurfaceOutput o) { o.User = 0.5; }\n"
							   "vec3 Light(SurfaceOutput s, LightSample l) { return vec3(0); }\n";
	const auto [surface, forward] = compile("tagged", tagged);
	const auto gbuffer = compiler.Compile(surface.GBuffer, render::ShaderStage::Fragment, "tagged");
	REQUIRE(plane.Fixture.Render.AddMaterialShader(core::Name("tagged"), forward.SpirV, {}, gbuffer.SpirV));
	const auto add = [&](const char *name, const char *source) {
		const auto [assembled, compiled] = compile(name, source);
		CHECK(assembled.Pass);
		REQUIRE(plane.Fixture.Render.AddPassShader(core::Name(name), compiled.SpirV));
	};
	add("first", "vec4 Pass(PassInput i) { return vec4(User(i.UV) > 0.4 ? 1.0 : 0.0, 0, 0, 1); }");
	add("second",
		"#pragma parameter float gain = 1\n"
		"vec4 Pass(PassInput i) { return vec4(0, 0, Previous(i.UV).r * gain, Previous(i.UV).r); }");
	scene::WorldLighting lighting;
	lighting.Ambient = lighting.OutdoorAmbient = {0, 0, 0};
	lighting.Passes[0] = {
		.Shader = core::Name("first"), .Demand = core::Name("tagged"), .Scale = 0.5f, .Composite = false
	};
	lighting.Passes[1] = {.Shader = core::Name("second"), .Demand = core::Name("tagged")};
	lighting.PassCount = 2;
	const auto light = [&] {
		plane.Fixture.Render.SetLighting(lighting);
		plane.View.Lighting = lighting;
	};
	light();
	const uint32_t x = plane.Target.Width / 2, y = plane.Target.Height / 2;
	// Nothing drawn asks for them.
	const auto idle = plane.At(plane.Capture(), x, y);
	CHECK(idle[0] == idle[2]);
	plane.Surface.Shader = core::Name("tagged");
	const auto blue = plane.At(plane.Capture(), x, y);
	CHECK(blue[2] > 100);
	CHECK(blue[0] < 10);
	lighting.Passes[1].Parameters[0] = 0.0f;
	lighting.Passes[1].ParameterMask = 1;
	light();
	CHECK(plane.At(plane.Capture(), x, y)[2] < 10);
}

TEST_CASE(
	"authored passes share named images and run after transparent draws", "[render][gpu][material][.]"
) {
	PlaneScene plane(core::Name("fixture.white"));
	render::ShaderCompiler compiler;
	compiler.SetOptimise(true);
	const auto add = [&](const char *name, const char *source) {
		const auto assembled = render::AssembleShader(name, source, {});
		INFO(assembled.Error);
		REQUIRE(assembled.Error.empty());
		const auto compiled = compiler.Compile(assembled.Forward, render::ShaderStage::Fragment, name);
		INFO(compiled.Error);
		REQUIRE_FALSE(compiled.Failed);
		std::vector<core::Name> images;
		for (const auto &image : assembled.Images)
			images.emplace_back(image);
		REQUIRE(plane.Fixture.Render.AddPassShader(core::Name(name), compiled.SpirV, {}, images));
	};
	add("mask.write", "vec4 Pass(PassInput i) { return vec4(1, 0, 0, 1); }");
	// A pass between them leaves `Previous` holding something else.
	add("mask.other", "vec4 Pass(PassInput i) { return vec4(0, 0, 1, 1); }");
	add("mask.read",
		"#pragma image mask\n"
		"vec4 Pass(PassInput i) { return vec4(mask(i.UV).r, 0, Previous(i.UV).b * 0.0, 1); }");
	add("late.green", "vec4 Pass(PassInput i) { return vec4(0, Colour(i.UV).r, 0, 1); }");
	scene::WorldLighting lighting;
	lighting.Ambient = lighting.OutdoorAmbient = {0, 0, 0};
	lighting.Direct = {0, 0, 0};
	lighting.Passes[0] = {
		.Shader = core::Name("mask.write"), .Output = core::Name("mask"), .Scale = 0.5f, .Composite = false
	};
	lighting.Passes[1] = {.Shader = core::Name("mask.other"), .Composite = false};
	lighting.Passes[2] = {.Shader = core::Name("mask.read")};
	lighting.PassCount = 3;
	const auto light = [&] {
		plane.Fixture.Render.SetLighting(lighting);
		plane.View.Lighting = lighting;
	};
	light();
	const uint32_t x = plane.Target.Width / 2, y = plane.Target.Height / 2;
	const auto red = plane.At(plane.Capture(), x, y);
	INFO(int(red[0]) << " " << int(red[1]) << " " << int(red[2]));
	CHECK(red[0] > 100);
	CHECK(red[2] < 10);
	// After transparent draws, the scene so far is what `Colour` reads.
	lighting.Passes[3] = {.Shader = core::Name("late.green"), .Stage = scene::PassStage::Transparent};
	lighting.PassCount = 4;
	light();
	const auto green = plane.At(plane.Capture(), x, y);
	INFO(int(green[0]) << " " << int(green[1]) << " " << int(green[2]));
	CHECK(green[1] > 100);
	CHECK(green[0] < 10);
	// Unwritten, an image reads as nothing.
	lighting.Passes[0] = lighting.Passes[1];
	lighting.Passes[1] = lighting.Passes[2];
	lighting.PassCount = 2;
	light();
	CHECK(plane.At(plane.Capture(), x, y)[0] < 10);
}

// A pass that works out by itself where the plane is, painted green where the scene drew the
// same and red where it did not, with what was drawn in blue.
TEST_CASE("a pass looks along the rays of the picture it is drawn over", "[render][gpu][material][.]") {
	PlaneScene plane(core::Name("fixture.white"));
	render::ShaderCompiler compiler;
	const auto assembled = render::AssembleShader(
		"rays",
		"#pragma parameter vec3 middle\n"
		"vec4 Pass(PassInput i) {\n"
		"	vec3 from = CameraPosition(i.UV) - middle, ray = CameraRay(i.UV);\n"
		"	vec3 met = from - ray * (from.z / ray.z);\n"
		"	bool meets = from.z * ray.z < 0.0 && all(lessThan(abs(met.xy), vec2(2.5)));\n"
		"	bool drawn = !IsSky(i.UV);\n"
		"	return vec4(meets == drawn ? 0.0 : 9.0, meets == drawn ? 9.0 : 0.0, drawn ? 9.0 : 0.0, 1);\n"
		"}\n",
		{}
	);
	INFO(assembled.Error);
	REQUIRE(assembled.Error.empty());
	const auto compiled = compiler.Compile(assembled.Forward, render::ShaderStage::Fragment, "rays");
	INFO(compiled.Error);
	REQUIRE_FALSE(compiled.Failed);
	REQUIRE(plane.Fixture.Render.AddPassShader(core::Name("rays"), compiled.SpirV));
	scene::WorldLighting lighting;
	lighting.Passes[0] = {.Shader = core::Name("rays"), .ParameterMask = 1};
	lighting.PassCount = 1;
	const core::Vector3 home = plane.Surface.Frame.Position;
	// Only the camera changes from one frame to the next.
	const auto check = [&](const char *label, const core::CFrame &camera, const core::Vector3 &moved) {
		INFO(label);
		plane.View.CameraFrame = core::CFrame(moved) * camera;
		plane.Surface.Frame.Position = home + moved;
		const core::Vector3 middle = plane.Surface.Frame.Position;
		lighting.Passes[0].Parameters = {middle.X, middle.Y, middle.Z};
		plane.Fixture.Render.SetLighting(lighting);
		plane.View.Lighting = lighting;
		const auto image = plane.Capture();
		int wrong = 0, drawn = 0;
		for (uint32_t y = 0; y < plane.Target.Height; ++y)
			for (uint32_t x = 0; x < plane.Target.Width; ++x) {
				const auto pixel = plane.At(image, x, y);
				wrong += pixel[0] > pixel[1];
				drawn += pixel[2] > 128;
			}
		INFO("wrong " << wrong << ", drawn " << drawn);
		CHECK(wrong <= 8);
		CHECK(drawn > 300);
		CHECK(drawn < 7000);
	};
	const core::Vector3 here{0, 0, 0}, away{12000, 300, -9000};
	const core::CFrame turned = core::CFrame(core::Vector3{1.5f, -0.5f, 1}) *
								core::CFrame::FromAxisAngle(core::Vector3{0.3f, 0.9f, 0.2f}, 0.4f);
	check("straight", {}, here);
	check("turned", turned, here);
	check("turned, fifteen kilometres out", turned, away);
	plane.View.Camera.OrthographicSize = 9;
	plane.View.Camera.Projection = scene::CameraProjection::Orthographic;
	check("orthographic", turned, here);
	plane.View.Camera.Projection = scene::CameraProjection::Oblique;
	plane.View.Camera.ObliqueDistance = 4;
	check("oblique", turned, here);
}

TEST_CASE("a compute pass writes any pixel of its image", "[render][gpu][material][.]") {
	PlaneScene plane(core::Name("fixture.white"));
	render::ShaderCompiler compiler;
	const auto add = [&](const char *name, const char *source) {
		const auto assembled = render::AssembleShader(name, source, {});
		INFO(assembled.Error);
		REQUIRE(assembled.Error.empty());
		const auto compiled = compiler.Compile(
			assembled.Forward,
			assembled.Compute ? render::ShaderStage::Compute : render::ShaderStage::Fragment,
			name
		);
		INFO(compiled.Error);
		REQUIRE_FALSE(compiled.Failed);
		std::vector<core::Name> images;
		for (const auto &image : assembled.Images)
			images.emplace_back(image);
		REQUIRE(plane.Fixture.Render.AddPassShader(
			core::Name(name), compiled.SpirV, {}, images, assembled.Compute
		));
	};
	// Each pixel stores its own column at the mirrored one, so the image runs
	// bright to dark from left to right.
	add("mirror.compute",
		"void Compute(PassInput i, ivec2 pixel) {\n"
		"	Store(OutputSize() - 1 - pixel, vec4(i.UV.x, 0, 0, 1));\n}\n");
	add("mirror.show",
		"#pragma image mirrored\nvec4 Pass(PassInput i) { return vec4(mirrored(i.UV).r, 0, 0, 1); }");
	scene::WorldLighting lighting;
	lighting.Ambient = lighting.OutdoorAmbient = {0, 0, 0};
	lighting.Direct = {0, 0, 0};
	lighting.Passes[0] = {
		.Shader = core::Name("mirror.compute"), .Output = core::Name("mirrored"), .Composite = false
	};
	lighting.Passes[1] = {.Shader = core::Name("mirror.show")};
	lighting.PassCount = 2;
	plane.Fixture.Render.SetLighting(lighting);
	plane.View.Lighting = lighting;
	const auto image = plane.Capture();
	const uint32_t y = plane.Target.Height / 2;
	// Both inside the plane, which is all the scene draws.
	const auto left = plane.At(image, plane.Target.Width * 2 / 5, y);
	const auto right = plane.At(image, plane.Target.Width * 3 / 5, y);
	INFO(int(left[0]) << " " << int(right[0]));
	CHECK(left[0] > right[0] + 10);
	CHECK(left[1] < 10);
}

TEST_CASE("a surface's Vertex moves what it draws and the shadow it casts", "[render][gpu][material][.]") {
	PlaneScene plane(core::Name("fixture.white"));
	scene::WorldLighting sun;
	sun.Direction = core::Vector3{0.0f, 0.0f, -1.0f};
	sun.Direct = {1, 1, 1};
	sun.Ambient = sun.OutdoorAmbient = {0.05f, 0.05f, 0.05f};
	plane.Fixture.Render.SetLighting(sun);
	plane.View.Lighting = sun;
	render::ShaderCompiler compiler;
	const auto install = [&](const char *name, const std::string &source) {
		const auto assembled = render::AssembleShader(name, source, {});
		INFO(assembled.Error);
		REQUIRE(assembled.Error.empty());
		const auto forward = compiler.Compile(assembled.Forward, render::ShaderStage::Fragment, name);
		const auto gbuffer = compiler.Compile(assembled.GBuffer, render::ShaderStage::Fragment, name);
		std::vector<std::vector<uint32_t>> vertex;
		for (const auto &stage : assembled.Vertex) {
			if (stage.empty()) {
				vertex.emplace_back();
				continue;
			}
			auto compiled = compiler.Compile(stage, render::ShaderStage::Vertex, name);
			INFO(compiled.Error);
			REQUIRE_FALSE(compiled.Failed);
			vertex.push_back(std::move(compiled.SpirV));
		}
		REQUIRE(
			plane.Fixture.Render.AddMaterialShader(core::Name(name), forward.SpirV, {}, gbuffer.SpirV, vertex)
		);
	};
	const std::string surface = "void Surface(SurfaceInput i, inout SurfaceOutput o) {}\n";
	install("vertex.still", surface + "void Vertex(inout VertexInput v) {}\n");
	install(
		"vertex.away",
		"#pragma parameter float shift = 100\n" + surface +
			"void Vertex(inout VertexInput v) { v.Position.x += shift; }\n"
	);
	// Facing away from the sun and the camera, so only its shadow is seen.
	auto caster = DrawPlanes(std::array{Plane{0, 0, 3, 0.6f, 0.6f, 0xFFFFFFFFu}}).front();
	caster.Source = 77;
	caster.CastShadow = true;
	caster.Frame = core::CFrame(caster.Frame.Position, glm::angleAxis(3.14159265f, glm::vec3(0, 1, 0)));
	const uint32_t x = plane.Target.Width / 2, y = plane.Target.Height / 2;
	const auto open = plane.At(plane.Capture(), x, y)[0];
	plane.Others = {caster};
	const auto shaded = plane.At(plane.Capture(), x, y)[0];
	INFO("open " << open << " shaded " << shaded);
	REQUIRE(shaded + 40 < open);
	// A hook that moves nothing still casts the same shadow.
	plane.Others[0].Shader = core::Name("vertex.still");
	const auto still = plane.At(plane.Capture(), x, y)[0];
	INFO("still " << still);
	CHECK(still + 40 < open);
	// Moved away, its shadow goes with it.
	plane.Others[0].Shader = core::Name("vertex.away");
	const auto away = plane.At(plane.Capture(), x, y)[0];
	INFO("away " << away);
	CHECK(std::abs(away - open) < 10);
	// The plane itself moves out of view by its own hook.
	plane.Others.clear();
	plane.Surface.Shader = core::Name("vertex.away");
	const auto gone = plane.At(plane.Capture(), x, y)[0];
	INFO("gone " << gone);
	CHECK(gone + 40 < open);
}

TEST_CASE("a caster beyond the near sun cascade still shadows a large world", "[render][gpu][shadow]") {
	// A world a few thousand studs across fits its near sun map to a cube around
	// the eye. A receiver 150 studs away is outside it, so only the far cascade
	// can say it is in shadow.
	PlaneScene plane(core::Name("fixture.white"));
	scene::WorldLighting sun;
	sun.Direction = core::Vector3{0.0f, 0.0f, -1.0f};
	sun.Direct = {1, 1, 1};
	sun.Ambient = sun.OutdoorAmbient = {0.05f, 0.05f, 0.05f};
	plane.Fixture.Render.SetLighting(sun);
	plane.View.Lighting = sun;
	plane.View.Camera.FarPlane = 400;
	plane.Surface = DrawPlanes(std::array{Plane{0, 0, 150, 120, 120, 0xFFFFFFFFu}}).front();
	plane.Surface.Texture = core::Name("fixture.white");

	// Far behind the eye, only so the world is large. It casts nothing.
	auto distant = DrawPlanes(std::array{Plane{0, 0, -2000, 1, 1, 0xFFFFFFFFu}}).front();
	distant.Source = 78;
	// Ten studs in front of the receiver, facing away from the sun and the camera.
	auto caster = DrawPlanes(std::array{Plane{0, 0, 140, 20, 20, 0xFFFFFFFFu}}).front();
	caster.Source = 77;
	caster.CastShadow = true;
	caster.Frame = core::CFrame(caster.Frame.Position, glm::angleAxis(3.14159265f, glm::vec3(0, 1, 0)));

	const uint32_t x = plane.Target.Width / 2, y = plane.Target.Height / 2;
	plane.Others = {distant};
	const auto open = plane.At(plane.Capture(), x, y)[0];
	plane.Others = {distant, caster};
	const auto shaded = plane.At(plane.Capture(), x, y)[0];
	INFO("open " << open << " shaded " << shaded);
	CHECK(shaded + 40 < open);
}

TEST_CASE("a caster sunward of the near sun cascade still shadows inside it", "[render][gpu][shadow]") {
	// The near map culls casters by its side planes only. One far towards the sun,
	// before the map's near plane, is clamped onto it and must still shadow a
	// receiver inside the map.
	PlaneScene plane(core::Name("fixture.white"));
	scene::WorldLighting sun;
	sun.Direction = core::Vector3{0.0f, 0.0f, -1.0f};
	sun.Direct = {1, 1, 1};
	sun.Ambient = sun.OutdoorAmbient = {0.05f, 0.05f, 0.05f};
	plane.Fixture.Render.SetLighting(sun);
	plane.View.Lighting = sun;
	plane.View.Camera.FarPlane = 400;
	plane.Surface = DrawPlanes(std::array{Plane{0, 0, 40, 60, 60, 0xFFFFFFFFu}}).front();
	plane.Surface.Texture = core::Name("fixture.white");

	// Far behind the eye, only so the world is large. It casts nothing.
	auto distant = DrawPlanes(std::array{Plane{0, 0, -2000, 1, 1, 0xFFFFFFFFu}}).front();
	distant.Source = 78;
	// Two hundred studs sunward of the eye, out of every view but the sun's.
	auto caster = DrawPlanes(std::array{Plane{0, 0, -200, 20, 20, 0xFFFFFFFFu}}).front();
	caster.Source = 77;
	caster.CastShadow = true;
	caster.Frame = core::CFrame(caster.Frame.Position, glm::angleAxis(3.14159265f, glm::vec3(0, 1, 0)));

	const uint32_t x = plane.Target.Width / 2, y = plane.Target.Height / 2;
	plane.Others = {distant};
	const auto open = plane.At(plane.Capture(), x, y)[0];
	plane.Others = {distant, caster};
	const auto shaded = plane.At(plane.Capture(), x, y)[0];
	INFO("open " << open << " shaded " << shaded);
	CHECK(shaded + 40 < open);
}

TEST_CASE("a texture array reads each layer it was given", "[render][gpu][material][.]") {
	PlaneScene plane(core::Name("fixture.white"));
	scene::WorldLighting bright;
	bright.Ambient = bright.OutdoorAmbient = {1, 1, 1};
	bright.Direct = {0, 0, 0};
	plane.Fixture.Render.SetLighting(bright);
	plane.View.Lighting = bright;
	const auto solid = [&](const char *name, uint8_t r, uint8_t g, uint8_t b, uint32_t side) {
		assets::TextureData map;
		map.Width = map.Height = side;
		map.Format = assets::TextureFormat::RGBA8;
		for (uint32_t texel = 0; texel < side * side; ++texel)
			for (const uint8_t channel : {r, g, b, uint8_t(255)})
				map.Pixels.push_back(std::byte{channel});
		REQUIRE(plane.Fixture.Render.AddTexture(core::Name(name), map));
	};
	solid("layer.red", 255, 0, 0, 4);
	// A different size is scaled to the first layer's.
	solid("layer.blue", 0, 0, 255, 8);
	const auto assembled = render::AssembleShader(
		"arrayed",
		"#pragma texture details[2]\n#pragma parameter float layer = 0\n"
		"void Surface(SurfaceInput i, inout SurfaceOutput o) {\n"
		"	o.Albedo = detailsBound() ? texture(details, vec3(i.UV, layer)).rgb : vec3(0, 1, 0);\n}\n",
		{}
	);
	REQUIRE(assembled.Error.empty());
	render::ShaderCompiler compiler;
	const auto forward = compiler.Compile(assembled.Forward, render::ShaderStage::Fragment, "arrayed");
	const auto gbuffer = compiler.Compile(assembled.GBuffer, render::ShaderStage::Fragment, "arrayed");
	INFO(forward.Error << gbuffer.Error);
	REQUIRE(plane.Fixture.Render.AddMaterialShader(core::Name("arrayed"), forward.SpirV, {}, gbuffer.SpirV));
	plane.Surface.Shader = core::Name("arrayed");
	const uint32_t x = plane.Target.Width / 2, y = plane.Target.Height / 2;
	// Nothing given: the slot is unbound and the shader says so.
	const auto unbound = plane.At(plane.Capture(), x, y);
	CHECK(unbound[1] > 100);
	CHECK(unbound[0] < 20);
	const std::array layers{core::Name("layer.red"), core::Name("layer.blue")};
	plane.Surface.MaterialTexture0 = core::Name(scene::ComposeLayerSet(layers));
	const auto first = plane.At(plane.Capture(), x, y);
	INFO(first[0] << " " << first[1] << " " << first[2]);
	CHECK(first[0] > 100);
	CHECK(first[2] < 20);
	plane.Surface.MaterialParameters[0] = 1.0f;
	plane.Surface.MaterialParameterMask = 1;
	const auto second = plane.At(plane.Capture(), x, y);
	INFO(second[0] << " " << second[1] << " " << second[2]);
	CHECK(second[2] > 100);
	CHECK(second[0] < 20);
	// A plain id in an array slot is not an array, so the slot stays unbound.
	plane.Surface.MaterialTexture0 = core::Name("layer.red");
	CHECK(plane.At(plane.Capture(), x, y)[1] > 100);
}

TEST_CASE("a baked layer prefix draws as the live stack does", "[render][gpu][material][.]") {
	PlaneScene plane(core::Name("fixture.white"));
	scene::WorldLighting flat;
	flat.Ambient = {1, 1, 1};
	flat.OutdoorAmbient = {0, 0, 0};
	flat.Direct = {0, 0, 0};
	plane.Fixture.Render.SetLighting(flat);
	plane.View.Lighting = flat;
	// Nine layers of three colours at partial opacity: order matters to the result.
	// Red runs down the mesh, so a bake upside down would not match.
	const std::array<std::string, 3> colours{"vec3(i.MeshUV.y, 0, 0)", "vec3(0, 1, 0)", "vec3(0, 0, 1)"};
	std::map<std::string, std::string> modules;
	std::vector<scene::LayerSource> stack;
	for (size_t index = 0; index < 9; ++index) {
		const std::string module = "paint" + std::to_string(index % 3);
		modules[module] =
			"void Layer(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = " + colours[index % 3] +
			"; o.Roughness = 0.3; }\n";
		stack.push_back({module, modules[module], "", 0.1f + 0.02f * float(index)});
	}
	const render::ShaderModuleResolver resolve = [&](std::string_view name) -> std::optional<std::string> {
		const auto found = modules.find(std::string(name));
		return found == modules.end() ? std::nullopt : std::optional(found->second);
	};
	render::ShaderCompiler compiler;
	const auto install = [&](const char *name, const std::string &source, bool bake) {
		const auto assembled = render::AssembleShader(name, source, resolve);
		INFO(assembled.Error);
		REQUIRE(assembled.Error.empty());
		const auto forward = compiler.Compile(assembled.Forward, render::ShaderStage::Fragment, name);
		const auto gbuffer = compiler.Compile(assembled.GBuffer, render::ShaderStage::Fragment, name);
		INFO(forward.Error << gbuffer.Error);
		REQUIRE(plane.Fixture.Render.AddMaterialShader(core::Name(name), forward.SpirV, {}, gbuffer.SpirV));
		if (!bake) return;
		const auto baked = compiler.Compile(assembled.Bake, render::ShaderStage::Fragment, name);
		INFO(baked.Error);
		REQUIRE(render::AddBakeShader(plane.Fixture.Render, core::Name(name), baked.SpirV));
	};
	// Opacities written in, as the bake and this reference both have them.
	install("stack.whole", scene::ComposeLayers("", stack, {}, true).Source, false);
	const std::span<const scene::LayerSource> prefix(stack.data(), 2), rest(stack.data() + 2, 7);
	install("bake/stack", scene::ComposeLayers("", prefix, {}, true).Source, true);
	install("stack.live", scene::ComposeLayers(scene::BakedBase(""), rest, {}, true).Source, false);

	const uint32_t x = plane.Target.Width / 2, y = plane.Target.Height / 2;
	const uint32_t high = plane.Target.Height * 3 / 8, low = plane.Target.Height * 5 / 8;
	plane.Surface.Shader = core::Name("stack.whole");
	const auto wholeImage = plane.Capture();
	const auto whole = plane.At(wholeImage, x, y);
	const auto wholeHigh = plane.At(wholeImage, x, high), wholeLow = plane.At(wholeImage, x, low);
	REQUIRE(std::abs(wholeHigh[0] - wholeLow[0]) > 6);
	const render::SurfaceBake bake{
		.Shader = core::Name("bake/stack"),
		.Mesh = core::Name("fixture.plane"),
		.Output = core::Name("bake/plane"),
		.Size = 64,
		.Revision = 1
	};
	plane.View.Bakes = std::span(&bake, 1);
	render::RenderCounterReader work(plane.Fixture.Render);
	plane.Surface.Shader = core::Name("stack.live");
	const std::array layers{
		core::Name("bake/plane/0"),
		core::Name("bake/plane/1"),
		core::Name("bake/plane/2"),
		core::Name("bake/plane/3"),
		core::Name("bake/plane/4")
	};
	plane.Surface.MaterialTexture0 = core::Name(scene::ComposeLayerSet(layers));
	(void)plane.Capture();
	const auto bakedImage = plane.Capture();
	CHECK(work[render::RenderCounter::SurfaceBakes] == 1);
	const auto baked = plane.At(bakedImage, x, y);
	CHECK(std::abs(plane.At(bakedImage, x, high)[0] - wholeHigh[0]) <= 3);
	CHECK(std::abs(plane.At(bakedImage, x, low)[0] - wholeLow[0]) <= 3);
	INFO(
		"whole " << whole[0] << "," << whole[1] << "," << whole[2] << " baked " << baked[0] << "," << baked[1]
				 << "," << baked[2]
	);
	for (size_t channel = 0; channel < 3; ++channel)
		CHECK(std::abs(whole[channel] - baked[channel]) <= 3);
	// The prefix is what the bake holds: without it the live seven differ.
	plane.Surface.MaterialTexture0 = {};
	const auto unbaked = plane.At(plane.Capture(), x, y);
	CHECK(
		std::abs(unbaked[0] - whole[0]) + std::abs(unbaked[1] - whole[1]) + std::abs(unbaked[2] - whole[2]) >
		6
	);
}

TEST_CASE("a dissolve graph's two variants cut away different amounts", "[render][gpu][material][.]") {
	PlaneScene plane(core::Name("fixture.white"));
	scene::WorldLighting bright;
	bright.Ambient = bright.OutdoorAmbient = {1, 1, 1};
	bright.Direct = {0, 0, 0};
	plane.Fixture.Render.SetLighting(bright);
	plane.View.Lighting = bright;
	const auto graph = scene::CompileMaterialGraph(
		"parameter float amount = 0.3\nnode n = noise uv 6\noutput Albedo = vec3 1 0 0\ndiscard step amount "
		"n\n",
		"dissolve"
	);
	REQUIRE(graph.Error.empty());
	const auto assembled = render::AssembleShader("dissolve", graph.Source, {});
	REQUIRE(assembled.Error.empty());
	render::ShaderCompiler compiler;
	const auto forward = compiler.Compile(assembled.Forward, render::ShaderStage::Fragment, "dissolve");
	const auto gbuffer = compiler.Compile(assembled.GBuffer, render::ShaderStage::Fragment, "dissolve");
	INFO(forward.Error << gbuffer.Error);
	REQUIRE(plane.Fixture.Render.AddMaterialShader(core::Name("dissolve"), forward.SpirV, {}, gbuffer.SpirV));
	plane.Surface.Shader = core::Name("dissolve");
	// Red pixels that survive, across the middle of the plane.
	const auto kept = [&](float amount) {
		plane.Surface.MaterialParameters[0] = amount;
		plane.Surface.MaterialParameterMask = 1;
		const auto image = plane.Capture();
		size_t red = 0;
		for (uint32_t x = plane.Target.Width / 4; x < plane.Target.Width * 3 / 4; ++x)
			for (uint32_t y = plane.Target.Height / 4; y < plane.Target.Height * 3 / 4; ++y) {
				const auto pixel = plane.At(image, x, y);
				if (pixel[0] > 100 && pixel[1] < 40) ++red;
			}
		return red;
	};
	const size_t whole = kept(0.0f), half = kept(0.5f), none = kept(1.01f);
	INFO(whole << " " << half << " " << none);
	CHECK(whole > half);
	CHECK(half > none);
	CHECK(half > 0);
	CHECK(none == 0);
}

namespace {
	// A square RGBA8 texture of `side` with its full box-filtered chain.
	assets::TextureData Chained(uint32_t side, uint8_t shade) {
		assets::TextureData image;
		image.Width = image.Height = side;
		image.Format = assets::TextureFormat::RGBA8;
		image.Pixels.assign(size_t(side) * side * 4, std::byte{shade});
		for (uint32_t level = 1; assets::MipExtent(side, level - 1) > 1; ++level) {
			const uint32_t extent = assets::MipExtent(side, level);
			image.Mips.emplace_back(size_t(extent) * extent * 4, std::byte{shade});
		}
		return image;
	}
}

TEST_CASE("streamed textures hold the detail views ask for inside a budget", "[render][gpu][streaming][.]") {
	FixtureDevice fixture;
	fixture.Initialise();
	auto &renderer = fixture.Render;
	const size_t full = 1024 * 1024 * 4 * 4 / 3 + 64;
	// Room for one texture at full detail and the other near its base.
	render::SetTextureStreaming(renderer, full + 300 * 1024, 64 * 1024 * 1024, 64);
	REQUIRE(renderer.AddTexture(core::Name("stream.a"), Chained(1024, 200)));
	REQUIRE(renderer.AddTexture(core::Name("stream.b"), Chained(1024, 100)));
	auto a = render::TextureStreaming(renderer, core::Name("stream.a"));
	REQUIRE(a.Streamed);
	CHECK(a.Base == 4);
	CHECK(a.Resident == 4);
	for (int step = 0; step < 8; ++step) {
		render::PrewarmTexture(renderer, core::Name("stream.a"), 0, 2);
		render::PrewarmTexture(renderer, core::Name("stream.b"), 0, 2);
		render::OverlayImage overlay;
		(void)renderer.Render(std::span<const render::View>{}, overlay, nullptr, false);
		CHECK(render::TextureBytes(renderer) <= full + 300 * 1024);
	}
	a = render::TextureStreaming(renderer, core::Name("stream.a"));
	const auto b = render::TextureStreaming(renderer, core::Name("stream.b"));
	INFO("a " << a.Resident << " b " << b.Resident);
	// Asked for equally: the budget holds both short of full, evenly.
	CHECK(a.Resident == b.Resident);
	CHECK(a.Resident > 0);
	CHECK(a.Resident < 4);
	// Nobody asks: both fall back to their base level.
	for (int step = 0; step < 70; ++step) {
		render::OverlayImage overlay;
		(void)renderer.Render(std::span<const render::View>{}, overlay, nullptr, false);
	}
	CHECK(render::TextureStreaming(renderer, core::Name("stream.a")).Resident == 4);
	CHECK(render::TextureStreaming(renderer, core::Name("stream.b")).Resident == 4);
}

TEST_CASE(
	"travelling past textured planes keeps near detail fine and far detail coarse",
	"[render][gpu][streaming][.]"
) {
	PlaneScene plane(core::Name("fixture.white"));
	plane.Target = render::SceneTarget{1024, 512};
	const size_t budget = 6 * 1024 * 1024;
	render::SetTextureStreaming(plane.Fixture.Render, budget, 2 * 1024 * 1024, 32);
	// The built-in sheets stream beside the street's.
	const size_t builtins = render::TextureStreamingTotals(plane.Fixture.Render).Textures;
	// A row of planes down the view, each with its own 512 texture.
	std::vector<scene::DrawInstance> row;
	for (int index = 0; index < 8; ++index) {
		const core::Name name("street." + std::to_string(index));
		REQUIRE(plane.Fixture.Render.AddTexture(name, Chained(512, uint8_t(60 + index * 20))));
		auto instance =
			DrawPlanes(
				std::array{Plane{float(index % 2 ? 2 : -2), 0, 4.0f + index * 6.0f, 1.5f, 1.5f, 0xFFFFFFFFu}}
			)
				.front();
		instance.Source = 100 + index;
		instance.Texture = name;
		row.push_back(instance);
	}
	plane.Others = row;
	size_t peak = 0;
	const auto travel = [&](float z, int frames) {
		plane.View.CameraFrame.Position = {0, 0, z};
		for (int frame = 0; frame < frames; ++frame) {
			(void)plane.Capture();
			peak = std::max(peak, render::TextureBytes(plane.Fixture.Render));
		}
	};
	travel(0, 12);
	const auto near = render::TextureStreaming(plane.Fixture.Render, core::Name("street.0"));
	const auto far = render::TextureStreaming(plane.Fixture.Render, core::Name("street.7"));
	INFO(
		"near " << near.Resident << "/" << near.Requested << " far " << far.Resident << "/" << far.Requested
	);
	CHECK(near.Resident < far.Resident);
	CHECK(near.Resident <= 1);
	// Walk down the street: the far end becomes the near end.
	for (float z = 0; z > -42; z -= 6)
		travel(z, 4);
	travel(-42, 12);
	CHECK(render::TextureStreaming(plane.Fixture.Render, core::Name("street.7")).Resident <= 1);
	CHECK(
		render::TextureStreaming(plane.Fixture.Render, core::Name("street.0")).Resident >
		render::TextureStreaming(plane.Fixture.Render, core::Name("street.7")).Resident
	);
	// A teleport back, prewarmed: detail is there on arrival.
	render::PrewarmTexture(plane.Fixture.Render, core::Name("street.0"), 0, 30);
	for (int frame = 0; frame < 10; ++frame)
		travel(-42, 1);
	CHECK(render::TextureStreaming(plane.Fixture.Render, core::Name("street.0")).Resident == 0);
	// A mirror's eye asks as the camera does: the camera has left the street, and the pane sees its end.
	travel(-60, 70);
	CHECK(render::TextureStreaming(plane.Fixture.Render, core::Name("street.7")).Requested > 1);
	render::SurfaceView pane;
	pane.Frame = core::CFrame(core::Vector3{2, 0, -44.0f});
	pane.Projection = glm::perspective(1.0f, 1.0f, 0.1f, 100.0f);
	pane.Width = pane.Height = 512;
	plane.View.Surfaces = std::span(&pane, 1);
	travel(-60, 12);
	CHECK(render::TextureStreaming(plane.Fixture.Render, core::Name("street.7")).Resident <= 1);
	const auto totals = render::TextureStreamingTotals(plane.Fixture.Render);
	CHECK(totals.Textures == builtins + row.size());
	CHECK(totals.Budget == budget);
	CHECK(totals.Peak <= budget);
	CHECK(peak <= budget);
}

TEST_CASE(
	"a camera without a vanishing point asks for detail by its zoom, not its distance",
	"[render][gpu][streaming][.]"
) {
	PlaneScene plane(core::Name("flat.wall"));
	plane.Target = render::SceneTarget{256, 256};
	plane.View.Camera.FarPlane = 128;
	render::SetTextureStreaming(plane.Fixture.Render, 64 * 1024 * 1024, 64 * 1024 * 1024, 32);
	REQUIRE(plane.Fixture.Render.AddTexture(core::Name("flat.wall"), Chained(1024, 180)));
	// The wall is 5 units across and 4 ahead of the origin.
	const auto asked = [&](float back, scene::CameraProjection projection, float size) {
		plane.View.Camera.Projection = projection;
		plane.View.Camera.OrthographicSize = size;
		plane.View.CameraFrame.Position = {0, 0, -back};
		for (int frame = 0; frame < 3; ++frame)
			(void)plane.Capture();
		return render::TextureStreaming(plane.Fixture.Render, core::Name("flat.wall")).Requested;
	};
	for (const auto projection : {scene::CameraProjection::Orthographic, scene::CameraProjection::Oblique}) {
		// 1024 texels over 5 units and 256 pixels over `size`: 2.4, 9.6 and 38.4 texels a pixel.
		for (const auto &[size, level] : {std::pair{3.0f, 1u}, std::pair{12.0f, 3u}, std::pair{48.0f, 5u}}) {
			INFO("projection " << int(projection) << " size " << size);
			CHECK(asked(0, projection, size) == level);
			CHECK(asked(60, projection, size) == level);
		}
	}
	// With one, distance counts.
	CHECK(
		asked(0, scene::CameraProjection::Perspective, 10) <
		asked(60, scene::CameraProjection::Perspective, 10)
	);
}

TEST_CASE(
	"detail follows an interface image, fast flight and a view that stands still",
	"[render][gpu][streaming][.]"
) {
	PlaneScene plane(core::Name("seen.wall"));
	auto &renderer = plane.Fixture.Render;
	const core::Name wall("seen.wall");
	plane.Target = render::SceneTarget{256, 256};
	plane.View.Camera.FarPlane = 1000;
	render::SetTextureStreaming(renderer, 64 * 1024 * 1024, 64 * 1024 * 1024, 32);
	REQUIRE(renderer.AddTexture(wall, Chained(1024, 180)));
	const auto state = [&] { return render::TextureStreaming(renderer, wall); };
	// The camera at `back` units behind the origin; the wall is 4 ahead of that.
	const auto at = [&](float back) {
		plane.View.CameraFrame.Position = {0, 0, -back};
		(void)plane.Capture();
	};
	const auto gauged = [](const char *name) {
		for (const core::Gauge &gauge : core::Metrics::Snapshot().Gauges)
			if (gauge.Name == core::Name(name)) return gauge.Value;
		return -1.0;
	};
	const auto rowsRead = [&] { return gauged("textures.streaming.rows_read"); };
	const auto rowsNamed = [&] { return gauged("textures.streaming.rows_named"); };

	SECTION("a picture shown far away and in the interface is whole, and coarse again after") {
		for (int frame = 0; frame < 4; ++frame)
			at(200);
		CHECK(state().Requested >= state().Base);
		CHECK(state().Resident == state().Base);
		for (int frame = 0; frame < 20; ++frame) {
			// What an interface does with each image it draws, each frame.
			REQUIRE(renderer.TextureHandle(wall) != nullptr);
			at(200);
		}
		CHECK(state().Requested == 0);
		CHECK(state().Resident == 0);
		for (int frame = 0; frame < 3; ++frame)
			at(200);
		CHECK(state().Requested >= state().Base);
	}

	SECTION("steady flight of twelve units a frame loads what it comes to") {
		for (int step = 0; step <= 25; ++step)
			at(500 - 12.0f * float(step));
		INFO("requested " << state().Requested << " resident " << state().Resident);
		// Still too far for the picture itself to need it.
		CHECK(state().Requested >= state().Base);
		CHECK(state().Resident < state().Base);
	}

	SECTION("a teleport is no flight") {
		for (int frame = 0; frame < 4; ++frame)
			at(500);
		for (int frame = 0; frame < 10; ++frame)
			at(200);
		CHECK(state().Resident == state().Base);
	}

	SECTION("a view that stands still over the same rows reads none of them") {
		plane.View.InstanceRevision = 7;
		at(20);
		const uint32_t asked = state().Requested;
		CHECK(rowsRead() == 1);
		for (int frame = 0; frame < 80; ++frame)
			at(20);
		CHECK(rowsRead() == 0);
		// It goes on asking, or the texture would have fallen back by now.
		CHECK(state().Requested == asked);
		CHECK(state().Resident == asked);
		at(10);
		CHECK(rowsRead() == 1);
		// What the row wears was found for the last place, and holds for this one.
		CHECK(rowsNamed() == 0);
		CHECK(state().Requested < asked);
		at(10);
		CHECK(rowsRead() == 0);
		// Another lens, other rows and another picture under the name are each noticed.
		plane.View.Camera.FieldOfViewRadians = 0.4f;
		at(10);
		CHECK(rowsRead() == 1);
		at(10);
		plane.Surface.Frame.Position.Z = 100;
		plane.View.InstanceRevision = 8;
		const uint32_t near = state().Requested;
		at(10);
		CHECK(rowsRead() == 1);
		CHECK(state().Requested > near);
		at(10);
		CHECK(rowsRead() == 0);
		REQUIRE(renderer.DropTexture(wall));
		REQUIRE(renderer.AddTexture(wall, Chained(1024, 90)));
		at(10);
		CHECK(rowsRead() == 1);
		CHECK(rowsNamed() == 1);
		CHECK(state().Requested > near);
		// The same rows from a ring of buffers, as the client hands them over: each is read once.
		std::array<std::vector<scene::DrawInstance>, 3> ring;
		ring.fill({plane.Surface});
		plane.View.InstanceRevision = 9;
		const auto turn = [&](size_t frame) {
			plane.View.Instances = ring[frame % ring.size()];
			(void)renderer.Render(std::span(&plane.View, 1), plane.Overlay, nullptr, false);
			return rowsRead();
		};
		for (size_t frame = 0; frame < 9; ++frame) {
			INFO("frame " << frame);
			CHECK(turn(frame) == (frame < ring.size() ? 1 : 0));
		}
		// Nobody vouches for the rows.
		plane.View.InstanceRevision = 0;
		at(10);
		at(10);
		CHECK(rowsRead() == 1);
		CHECK(rowsNamed() == 1);
	}
}

namespace {
	// A fixture plane: `size` across, at `position`, facing `facing` (from +z).
	scene::DrawInstance
	Panel(glm::vec3 position, glm::vec2 size, glm::quat facing, core::Color3 colour, uint64_t source) {
		scene::DrawInstance instance =
			DrawPlanes(std::array{Plane{0, 0, 0, size.x * 0.5f, size.y * 0.5f, 0xFFFFFFFFu}}).front();
		instance.Frame = core::CFrame(core::Vector3{position.x, position.y, position.z}, facing);
		instance.Tint = colour;
		instance.Source = source;
		return instance;
	}

	// One wall sheet: courses of brick in their own colour, with grain down to a texel so a
	// level that is missing shows. Empty if its levels cannot be made.
	assets::TextureData Bricks(uint32_t side, uint32_t seed) {
		assets::TextureData image;
		image.Width = image.Height = side;
		image.Format = assets::TextureFormat::RGBA8;
		image.Pixels.resize(size_t(side) * side * 4);
		const auto noise = [](uint32_t value) {
			value = (value ^ 61u) ^ (value >> 16);
			value *= 9u;
			value ^= value >> 4;
			value *= 0x27d4eb2du;
			return (value ^ (value >> 15)) & 255u;
		};
		const uint32_t course = side / 32, brick = side / 16;
		for (uint32_t y = 0; y < side; ++y)
			for (uint32_t x = 0; x < side; ++x) {
				const uint32_t row = y / course, shifted = x + (row % 2) * brick / 2;
				const bool mortar = y % course < course / 8 || shifted % brick < course / 8;
				const uint32_t own = noise(seed * 7919u + row * 131u + shifted / brick % 16);
				const uint32_t grain = noise(y * side + x + seed) / 5;
				for (uint32_t channel = 0; channel < 3; ++channel) {
					const uint32_t base = 60 + noise(seed * 31u + channel) / 2;
					image.Pixels[(size_t(y) * side + x) * 4 + channel] =
						std::byte(std::min(mortar ? 190 + grain : base + own / 6 + grain, 255u));
				}
				image.Pixels[(size_t(y) * side + x) * 4 + 3] = std::byte{255};
			}
		if (!assets::BuildMipChain(image)) return {};
		return image;
	}

	// Twelve houses a side, each with its own sheet, and a second camera that watches the far end.
	struct Town {
		static constexpr int HOUSES = 24;
		PlaneScene Plane{core::Name("fixture.white")};
		render::View Second;
		render::SceneTarget SecondTarget{160, 90};

		Town(size_t budget, size_t upload, const std::vector<assets::TextureData> &sheets) {
			auto &renderer = Plane.Fixture.Render;
			Plane.Target = render::SceneTarget{640, 360};
			Plane.View.Camera.FarPlane = 200;
			Plane.View.Lighting.Ambient = Plane.View.Lighting.OutdoorAmbient = {1, 1, 1};
			Plane.View.Lighting.Direct = {0, 0, 0};
			Plane.View.OverrideLighting = true;
			render::SetTextureStreaming(renderer, budget, upload, 64);
			for (int house = 0; house < HOUSES; ++house) {
				const core::Name name("town." + std::to_string(house));
				REQUIRE(renderer.AddTexture(name, sheets[house]));
				const float side = house % 2 == 0 ? -1.0f : 1.0f;
				auto wall = Panel(
					{side * 5, 0, -8.0f * float(house / 2) - 6},
					{7, 6},
					glm::angleAxis(-side * 1.5707963f, glm::vec3(0, 1, 0)),
					{1, 1, 1},
					uint64_t(200 + house)
				);
				wall.Texture = name;
				Plane.Others.push_back(wall);
			}
			Plane.Surface.Texture = core::Name("town.0");
			Plane.Surface.Frame = core::CFrame(core::Vector3{0, -50, 0});
		}

		std::vector<float> Draw(float z, bool cut = false) {
			Plane.View.CameraFrame = core::CFrame(core::Vector3{0, 0, z});
			Plane.View.CameraCut = cut;
			Plane.Drawn = Plane.Others;
			Plane.Drawn.push_back(Plane.Surface);
			Plane.View.Instances = Plane.Drawn;
			Second = Plane.View;
			Second.Slot = 1;
			Second.CameraCut = false;
			Second.Target = &SecondTarget;
			Second.CameraFrame =
				core::CFrame(core::Vector3{0, 0, -96}, glm::angleAxis(3.1415927f, glm::vec3(0, 1, 0)));
			// The picture read back is the last view's.
			const std::array views{Second, Plane.View};
			const auto frame = Plane.Fixture.Render.Render(views, Plane.Overlay, nullptr, false);
			REQUIRE(frame.Ran(core::Name("deferred-lighting")));
			const auto image = CapturePresentationResource(
				Plane.Fixture.Render, core::Name("composed-image"), 0, Plane.Target.Width, Plane.Target.Height
			);
			std::vector<float> pixels;
			pixels.reserve(size_t(Plane.Target.Width) * Plane.Target.Height * 3);
			for (uint32_t y = 0; y < Plane.Target.Height; ++y)
				for (uint32_t x = 0; x < Plane.Target.Width; ++x)
					for (const int channel : Plane.At(image, x, y))
						pixels.push_back(float(channel));
			return pixels;
		}

		// The mean difference of each 40 by 40 block, in byte steps.
		std::vector<float> Blocks(const std::vector<float> &a, const std::vector<float> &b) const {
			const uint32_t across = Plane.Target.Width / 40, down = Plane.Target.Height / 40;
			std::vector<float> blocks(size_t(across) * down, 0.0f);
			for (uint32_t y = 0; y < Plane.Target.Height; ++y)
				for (uint32_t x = 0; x < Plane.Target.Width; ++x)
					for (uint32_t channel = 0; channel < 3; ++channel) {
						const size_t at = (size_t(y) * Plane.Target.Width + x) * 3 + channel;
						blocks[y / 40 * across + x / 40] += std::abs(a[at] - b[at]) / (40 * 40 * 3);
					}
			return blocks;
		}
	};
}

// A striped floor seen at a low angle. A pixel far out covers many texels along the floor and few
// across it, so plain filtering mixes the stripes into one colour long before they are too fine.
TEST_CASE("a floor keeps its stripes at a low angle, streamed or not", "[render][gpu][streaming][.]") {
	assets::TextureData stripes = Chained(1024, 0);
	for (size_t texel = 0; texel < stripes.Pixels.size() / 4; ++texel)
		for (size_t channel = 0; channel < 3; ++channel)
			stripes.Pixels[texel * 4 + channel] = std::byte(texel % 64 < 32 ? 230 : 20);
	stripes.Mips.clear();
	REQUIRE(assets::BuildMipChain(stripes));

	struct Seen {
		std::vector<int> Row, Whole;
		uint32_t Level = 0;
	};
	// `places` of zero leaves the renderer as it comes.
	const auto draw = [&](uint32_t places, bool streamed, bool pixelated = false) {
		PlaneScene plane{core::Name("floor")};
		auto &renderer = plane.Fixture.Render;
		plane.Target = render::SceneTarget{640, 360};
		plane.View.Camera.FarPlane = 100;
		plane.View.CameraFrame = core::CFrame(core::Vector3{0, 0, 0});
		plane.View.Lighting.Ambient = plane.View.Lighting.OutdoorAmbient = {1, 1, 1};
		plane.View.Lighting.Direct = {0, 0, 0};
		plane.View.OverrideLighting = true;
		if (places != 0) render::SetTextureAnisotropy(renderer, places);
		if (streamed) render::SetTextureStreaming(renderer, 64 << 20, 64 << 20, 64);
		REQUIRE(renderer.AddTexture(core::Name("floor"), stripes));
		plane.Surface = Panel(
			{0, -1, -14}, {8, 16}, glm::angleAxis(-1.5707963f, glm::vec3(1, 0, 0)), {1, 1, 1}, uint64_t(300)
		);
		plane.Surface.Texture = core::Name("floor");
		if (pixelated) plane.Surface.Resample = scene::SurfaceResampleMode::Pixelated;
		for (int frame = 0; frame < (streamed ? 40 : 2); ++frame)
			(void)plane.Capture();
		const auto image = plane.Capture();
		Seen seen;
		// The row where the floor is 12 units away.
		for (uint32_t x = 280; x < 360; ++x)
			seen.Row.push_back(plane.At(image, x, 195)[1]);
		for (uint32_t y = 180; y < 360; ++y)
			for (uint32_t x = 0; x < 640; ++x)
				seen.Whole.push_back(plane.At(image, x, y)[1]);
		seen.Level = render::TextureStreaming(renderer, core::Name("floor")).Resident;
		return seen;
	};
	const auto contrast = [](const Seen &seen) {
		const auto [low, high] = std::ranges::minmax(seen.Row);
		return high - low;
	};

	const Seen plain = draw(1, false), usual = draw(0, false), four = draw(4, false);
	INFO("contrast " << contrast(plain) << " plain, " << contrast(usual) << " as it comes");
	CHECK(contrast(usual) > 3 * contrast(plain) + 20);
	CHECK(usual.Whole == four.Whole);
	// More than a device can do is as much as it can.
	CHECK(draw(16, false).Whole == draw(1000, false).Whole);
	// Nearest filtering is asked for by the art and stays as it is.
	CHECK(draw(1, false, true).Whole == draw(16, false, true).Whole);

	// The levels that a low angle reads are on the device, and no finer ones than the near edge needs.
	const Seen streamed = draw(0, true);
	int most = 0, places = 0;
	for (size_t at = 0; at < usual.Whole.size(); ++at) {
		const int apart = std::abs(streamed.Whole[at] - usual.Whole[at]);
		most = std::max(most, apart);
		places += apart != 0;
	}
	INFO("level " << streamed.Level << ", " << places << " pixels differ, by " << most << " at most");
	CHECK(streamed.Level > 0);
	// Near the edges of the picture a read could use a level a little finer than depth asks for.
	CHECK(most <= 2);
}

namespace {
	// Flat ground seen from straight above, drawn by a Surface that calls engine/ground with two
	// materials, the first of them bumps whose colour is their height. `show` 0 is the colour and 1 the
	// normal; 3 and 2 are the same from the maps alone, read as any normal map is.
	struct GroundScene {
		static constexpr uint32_t SIDE = 240;
		// Metres that one copy of the maps covers. The picture is 8 metres wide and high.
		static constexpr float REPEAT = render::test::GROUND_REPEAT;
		PlaneScene Plane{core::Name("fixture.white")};
		render::ShaderCompiler Compiler;

		GroundScene() {
			auto &renderer = Plane.Fixture.Render;
			Plane.Target = render::SceneTarget{SIDE, SIDE};
			Plane.View.CameraFrame =
				core::CFrame(core::Vector3{0, 0, 0}, glm::angleAxis(-1.5707963f, glm::vec3(1, 0, 0)));
			Plane.View.Lighting.Ambient = Plane.View.Lighting.OutdoorAmbient = {1, 1, 1};
			Plane.View.Lighting.Direct = {0, 0, 0};
			Plane.View.OverrideLighting = true;
			Plane.Surface = Panel(
				{0, -4, 0},
				{16, 16},
				glm::angleAxis(-1.5707963f, glm::vec3(1, 0, 0)),
				{1, 1, 1},
				uint64_t(300)
			);
			render::test::AddGroundMaps(renderer);
			Draw("ground", "");
			render::test::WearGround(Plane.Surface);
		}
		void Draw(const char *name, const std::string &extra) {
			render::test::AddGroundShader(Plane.Fixture.Render, Compiler, name, extra);
			Plane.Surface.Shader = core::Name(name);
		}
		std::vector<std::array<int, 3>> Picture(float show, float anchor, float share) {
			Plane.Surface.MaterialParameters[0] = show;
			Plane.Surface.MaterialParameters[1] = anchor;
			Plane.Surface.MaterialParameters[2] = share;
			(void)Plane.Capture();
			const auto image = Plane.Capture();
			if (const char *output = std::getenv("MONO_RENDER_PREVIEW_DIR"); output != nullptr) {
				std::filesystem::create_directories(output);
				const std::string name = "ground-" + std::to_string(int(show)) + "-" +
										 std::to_string(int(anchor)) + "-" +
										 std::to_string(int(share * 100)) + ".ppm";
				render::test::WriteImagePreview(std::filesystem::path(output) / name, image.View());
			}
			std::vector<std::array<int, 3>> out;
			for (uint32_t y = 0; y < SIDE; ++y)
				for (uint32_t x = 0; x < SIDE; ++x)
					out.push_back(Plane.At(image, x, y));
			return out;
		}
	};

	// How alike a picture is to itself a number of pixels to the side: 1 the same, 0 unrelated.
	float Alike(const std::vector<std::array<int, 3>> &picture, uint32_t side, uint32_t step) {
		double mean = 0, own = 0, both = 0;
		for (const auto &pixel : picture)
			mean += pixel[0];
		mean /= double(picture.size());
		for (uint32_t y = 0; y < side; ++y)
			for (uint32_t x = 0; x + step < side; ++x) {
				const double a = picture[y * side + x][0] - mean, b = picture[y * side + x + step][0] - mean;
				own += a * a;
				both += a * b;
			}
		return float(both / std::max(own, 1.0));
	}

	// How well normals lean away from where a picture of heights rises, over both directions: 1 all of
	// them, 0 no relation, -1 the wrong way.
	float Follows(
		const std::vector<std::array<int, 3>> &heights,
		const std::vector<std::array<int, 3>> &normals,
		uint32_t side
	) {
		double both = 0, falls = 0, leans = 0;
		for (const auto &[step, channel] : {std::pair{size_t(1), size_t(0)}, {size_t(side), size_t(2)}}) {
			double middle = 0;
			for (const auto &pixel : normals)
				middle += pixel[channel];
			middle /= double(normals.size());
			for (uint32_t y = 1; y + 1 < side; ++y)
				for (uint32_t x = 1; x + 1 < side; ++x) {
					const size_t at = size_t(y) * side + x;
					const double fall = heights[at - step][0] - heights[at + step][0];
					const double lean = normals[at][channel] - middle;
					both += fall * lean;
					falls += fall * fall;
					leans += lean * lean;
				}
		}
		return float(both / std::sqrt(std::max(falls * leans, 1.0)));
	}
}

TEST_CASE(
	"ground shows no repeat, stays with a moving anchor and joins its materials",
	"[render][gpu][material][ground][.]"
) {
	GroundScene scene;
	const auto largest = [](const auto &a, const auto &b) {
		int most = 0;
		for (size_t at = 0; at < a.size(); ++at)
			for (size_t channel = 0; channel < 3; ++channel)
				most = std::max(most, std::abs(a[at][channel] - b[at][channel]));
		return most;
	};
	const auto still = scene.Picture(0, 0, 0);
	// One copy is 60 pixels. The maps alone would be the same again there.
	INFO(
		"alike one copy on " << Alike(still, scene.SIDE, 60) << ", at 2 pixels "
							 << Alike(still, scene.SIDE, 2)
	);
	CHECK(Alike(still, scene.SIDE, 2) > 0.7f);
	CHECK(std::abs(Alike(still, scene.SIDE, 60)) < 0.4f);

	// The patches start again in the middle of this picture, and nothing shows there: the pixels on
	// either side are no further apart than anywhere else.
	std::vector<double> steps(scene.SIDE, 0.0);
	for (uint32_t y = 0; y < scene.SIDE; ++y)
		for (uint32_t x = 1; x < scene.SIDE; ++x)
			steps[x] += std::abs(still[y * scene.SIDE + x][0] - still[y * scene.SIDE + x - 1][0]);
	const double middle = steps[scene.SIDE / 2],
				 usual = std::accumulate(steps.begin(), steps.end(), 0.0) / (scene.SIDE - 1);
	INFO("a pixel's step in the middle " << middle / scene.SIDE << ", anywhere " << usual / scene.SIDE);
	CHECK(middle < 2 * usual);

	// The same ground from another anchor, two of them where the patches start again. A joint that
	// moves by the rounding of a metre is a few steps of colour; other patches are over two hundred.
	for (const float anchor : {77.0f, 130.0f, -130.0f}) {
		INFO("anchor " << anchor);
		CHECK(largest(still, scene.Picture(0, anchor, 0)) <= 6);
	}

	// Every patch leans away from where its own bumps rise, as the engine's normal maps do, however far
	// the patch is turned.
	const auto normals = scene.Picture(1, 0, 0), plainNormals = scene.Picture(2, 0, 0);
	const auto plain = scene.Picture(3, 0, 0);
	INFO("the maps alone are alike " << Alike(plain, scene.SIDE, 60) << " one copy on");
	CHECK(Alike(plain, scene.SIDE, 60) > 0.95f);
	INFO(
		"leans with the bumps " << Follows(still, normals, scene.SIDE) << ", with a plain normal map "
								<< Follows(plain, plainNormals, scene.SIDE)
	);
	// The picture's curve keeps even a plain normal map from a full score.
	CHECK(Follows(plain, plainNormals, scene.SIDE) > 0.6f);
	CHECK(Follows(still, normals, scene.SIDE) > 0.9f * Follows(plain, plainNormals, scene.SIDE));

	// Nothing of a material whose share is nothing, all of it at one, and it never comes in with a step.
	const auto blueOf = [&](float share) {
		double sum = 0;
		for (const auto &pixel : scene.Picture(0, 0, share))
			sum += pixel[2];
		return sum / (scene.SIDE * scene.SIDE);
	};
	double before = blueOf(0), step = 0;
	const double first = before;
	for (int part = 1; part <= 25; ++part) {
		const double now = blueOf(float(part) / 25);
		step = std::max(step, now - before);
		CHECK(now >= before - 0.5);
		before = now;
	}
	INFO("blue from " << first << " to " << before << ", largest step " << step);
	CHECK(first < 2);
	CHECK(before > 200);
	// The two change places over a fifth of the shares or more, and the picture's curve steepens that.
	CHECK(step < 80);
	CHECK(blueOf(0.02f) == first);
	CHECK(blueOf(0.04f) - first < 4);
}

// The same ride through a town drawn twice, once with every sheet whole and once under a
// budget a tenth of that, which is about two sheets at full size. Two things can show. Blur is
// how far a frame is from the whole one. A pop is a block that changes from one frame to the
// next by more than the ride itself changes it, which on a still camera is any change at all.
TEST_CASE(
	"a fast ride and a teleport through a textured town stay in budget and never pop",
	"[render][gpu][streaming][town-ride][.]"
) {
	constexpr size_t BUDGET = 12 * 1024 * 1024, UPLOAD = 2 * 1024 * 1024;
	std::vector<assets::TextureData> sheets(Town::HOUSES);
	{
		constexpr int PAINTERS = 4;
		std::vector<std::future<void>> painters;
		for (int first = 0; first < PAINTERS; ++first)
			painters.push_back(std::async(std::launch::async, [&sheets, first] {
				for (int house = first; house < Town::HOUSES; house += PAINTERS)
					sheets[house] = Bricks(1024, uint32_t(house) + 1);
			}));
		for (std::future<void> &painter : painters)
			painter.get();
	}
	for (const assets::TextureData &sheet : sheets)
		REQUIRE_FALSE(sheet.Pixels.empty());
	struct Frame {
		float Z;
		bool Cut;
	};
	std::vector<Frame> ride;
	for (int frame = 0; frame < 20; ++frame)
		ride.push_back({6, false});
	for (int frame = 0; frame < 60; ++frame)
		ride.push_back({6 - 1.2f * float(frame), false});
	ride.push_back({4, true});
	for (int frame = 0; frame < 40; ++frame)
		ride.push_back({4, false});

	const auto reported = [] {
		for (const core::Gauge &gauge : core::Metrics::Snapshot().Gauges)
			if (gauge.Name == core::Name("textures.streaming.held_bytes")) return size_t(gauge.Value);
		return size_t(0);
	};
	std::vector<std::vector<float>> whole;
	size_t before = 0;
	{
		Town town(0, 0, sheets);
		for (size_t index = 0; index < ride.size(); ++index) {
			// With every sheet there, a camera that stands still sees the same picture again.
			const bool still = index > 2 && ride[index - 3].Z == ride[index].Z;
			whole.push_back(still ? whole.back() : town.Draw(ride[index].Z, ride[index].Cut));
		}
		before = render::TextureBytes(town.Plane.Fixture.Render);
		CHECK(reported() == before);
	}

	Town town(BUDGET, UPLOAD, sheets);
	const char *output = std::getenv("MONO_RENDER_PREVIEW_DIR");
	std::vector<float> last;
	float worstPop = 0, worstBlur = 0, worstArrival = 0, settled = 0;
	size_t peak = 0, uploaded = 0, waiting = 0;
	std::ostringstream log;
	for (size_t index = 0; index < ride.size(); ++index) {
		const auto pixels = town.Draw(ride[index].Z, ride[index].Cut);
		const auto totals = render::TextureStreamingTotals(town.Plane.Fixture.Render);
		peak = std::max(peak, totals.Held);
		uploaded = std::max(uploaded, totals.UploadedLastFrame);
		const auto blocks = town.Blocks(pixels, whole[index]);
		const float worst = *std::max_element(blocks.begin(), blocks.end());
		float pop = 0;
		// The first frames load from nothing and the teleport is a cut: neither has a frame before it.
		if (index >= 20 && !ride[index].Cut) {
			const auto shown = town.Blocks(pixels, last), moved = town.Blocks(whole[index], whole[index - 1]);
			for (size_t block = 0; block < shown.size(); ++block)
				pop = std::max(pop, shown[block] - moved[block]);
			worstBlur = std::max(worstBlur, worst);
		}
		worstPop = std::max(worstPop, pop);
		if (ride[index].Cut) {
			worstArrival = worst;
			waiting = totals.Waiting;
		}
		settled = worst;
		last = pixels;
		const auto blockOf = std::max_element(blocks.begin(), blocks.end()) - blocks.begin();
		log << "frame " << index << " z " << ride[index].Z << " held " << totals.Held / 1024 << " KiB sent "
			<< totals.UploadedLastFrame / 1024 << " KiB waiting " << totals.Waiting << " worst block "
			<< blockOf << ' ' << worst << " pop " << pop << '\n';
		if (output != nullptr && (index % 5 == 0 || index >= 78)) {
			std::filesystem::create_directories(output);
			std::vector<uint8_t> bytes;
			for (size_t at = 0; at < pixels.size(); at += 3)
				bytes.insert(
					bytes.end(),
					{uint8_t(pixels[at]), uint8_t(pixels[at + 1]), uint8_t(pixels[at + 2]), uint8_t(255)}
				);
			render::test::WriteImagePreview(
				std::filesystem::path(output) / ("town-" + std::to_string(1000 + index) + ".ppm"),
				{town.Plane.Target.Width,
				 town.Plane.Target.Height,
				 render::test::ImageFormat::Rgba8Unorm,
				 std::as_bytes(std::span(bytes)),
				 0}
			);
		}
	}
	const auto totals = render::TextureStreamingTotals(town.Plane.Fixture.Render);
	WARN(
		"whole " << before / 1024 << " KiB, peak held " << peak / 1024 << " of " << BUDGET / 1024
				 << " KiB, most sent in a frame " << uploaded / 1024 << " KiB, worst pop " << worstPop
				 << ", worst blur " << worstBlur << ", at the teleport " << worstArrival << " with "
				 << waiting << " waiting, settled " << settled
	);
	INFO(log.str());
	CHECK(before > 10 * BUDGET);
	CHECK(peak <= BUDGET);
	CHECK(totals.Peak <= BUDGET);
	CHECK(reported() == totals.Held);
	CHECK(uploaded <= UPLOAD);
	// Materials read at several places along the walls, so the whole town is sharper and a missing level
	// counts for more. The levels held are the same as without: 0.6 and 3.8 against a plain whole one.
	CHECK(worstPop < 1.25f);
	CHECK(worstBlur < 6.0f);
	CHECK(settled < 1.5f);
}

namespace {
	struct Traced {
		std::vector<float> Pixels;
		uint32_t Width = 0;
		glm::vec3 At(uint32_t x, uint32_t y) const {
			const size_t at = (size_t(y) * Width + x) * 4;
			return {Pixels[at], Pixels[at + 1], Pixels[at + 2]};
		}
		// The mean over a square of pixels around (x, y).
		glm::vec3 Around(uint32_t x, uint32_t y, uint32_t half = 3) const {
			glm::vec3 sum(0.0f);
			for (uint32_t j = y - half; j <= y + half; ++j)
				for (uint32_t i = x - half; i <= x + half; ++i)
					sum += At(i, j);
			return sum / float((2 * half + 1) * (2 * half + 1));
		}
	};

	Traced Trace(PlaneScene &plane, std::vector<scene::DrawInstance> instances, uint32_t samples) {
		plane.Drawn = std::move(instances);
		plane.View.Instances = plane.Drawn;
		Traced out;
		out.Width = plane.Target.Width;
		REQUIRE(engine::render::TraceReference(plane.Fixture.Render, plane.View, samples, out.Pixels));
		return out;
	}
}

// One device traces each scene in turn: a mirror showing what is behind the
// camera, a shadow from a roof off screen, a red wall bleeding onto the floor
// and settling with more samples, a part's colour texture, and sharp against
// broad reflections from packed roughness.
TEST_CASE(
	"path tracing sees off-screen geometry, bleeds colour, reads textures and roughness",
	"[render][gpu][raytrace][.]"
) {
	PlaneScene plane(core::Name("fixture.white"));
	plane.Target = render::SceneTarget{64, 64};
	// Path tracing sees an object behind the camera in a mirror.
	{
		plane.View.Lighting.Ambient = {1, 1, 1};
		plane.View.Lighting.Direct = {0, 0, 0};
		const glm::quat back = glm::angleAxis(3.14159265f, glm::vec3(0, 1, 0));
		auto mirror = Panel({0, 0, -4}, {4, 4}, glm::quat(1, 0, 0, 0), {1, 1, 1}, 1);
		mirror.Surface = 0;
		const auto red = Panel({0, 0, 4}, {10, 10}, back, {1, 0.05f, 0.05f}, 2);
		const auto with = Trace(plane, {mirror, red}, 48).Around(32, 32);
		const auto without = Trace(plane, {mirror}, 48).Around(32, 32);
		INFO("with " << with.r << "," << with.g << " without " << without.r << "," << without.g);
		CHECK(with.r > 3.0f * with.g);
		CHECK(std::abs(without.r - without.g) < 0.1f * without.r);
	}
	// Path tracing casts a shadow from geometry outside the view.
	{
		plane.View.Lighting.Ambient = {0.05f, 0.05f, 0.05f};
		plane.View.Lighting.Direct = {1, 1, 1};
		plane.View.Lighting.Direction = core::Vector3{0.0f, -0.5547f, -0.8321f};
		const glm::quat up = glm::angleAxis(-1.5707963f, glm::vec3(1, 0, 0));
		const auto floor = Panel({0, -1, -6}, {30, 30}, up, {0.8f, 0.8f, 0.8f}, 1);
		// Above and behind the camera: never on screen, but between the sun and the floor.
		auto roof = Panel({0, 3, 2}, {3, 3}, up, {0.8f, 0.8f, 0.8f}, 2);
		roof.CastShadow = true;
		// Where the roof's shadow falls: (0, -1, -4), a quarter down from the centre.
		const auto open = Trace(plane, {floor}, 32).Around(32, 40, 2);
		const auto shaded = Trace(plane, {floor, roof}, 32).Around(32, 40, 2);
		INFO("open " << open.r << " shaded " << shaded.r);
		CHECK(shaded.r < 0.5f * open.r);
	}
	// Path tracing carries a red wall's colour onto a white floor.
	{
		plane.View.Lighting.Ambient = {0.1f, 0.1f, 0.1f};
		plane.View.Lighting.Direct = {1, 1, 1};
		plane.View.Lighting.Direction = core::Vector3{0.7071f, -0.7071f, 0.0f};
		const glm::quat up = glm::angleAxis(-1.5707963f, glm::vec3(1, 0, 0));
		const glm::quat left = glm::angleAxis(-1.5707963f, glm::vec3(0, 1, 0));
		const auto floor = Panel({0, -1, -6}, {30, 30}, up, {0.9f, 0.9f, 0.9f}, 1);
		const auto wall = Panel({2, 1, -6}, {30, 4}, left, {0.9f, 0.05f, 0.05f}, 2);
		// The floor just beside the wall: (1.6, -1, -4).
		const uint32_t x = uint32_t((1.6f / 4.0f + 1.0f) * 0.5f * 64.0f),
					   y = uint32_t((0.25f + 1.0f) * 0.5f * 64.0f);
		const auto bare = Trace(plane, {floor}, 64).Around(x, y, 1);
		auto bled = Trace(plane, {floor, wall}, 64).Around(x, y, 1);
		INFO("bare " << bare.r << "," << bare.g << " bled " << bled.r << "," << bled.g);
		CHECK(std::abs(bare.r - bare.g) < 0.05f * bare.r);
		CHECK(bled.r > 1.15f * bled.g);
		// More samples settle the same picture: the change shrinks as they add up.
		const glm::vec3 early = bled;
		const auto later = Trace(plane, {floor, wall}, 64).Around(x, y, 1);
		const auto latest = Trace(plane, {floor, wall}, 128).Around(x, y, 1);
		CHECK(engine::render::ReferenceSamples(plane.Fixture.Render) == 64 + 64 + 128);
		CHECK(glm::length(latest - later) <= glm::length(later - early) + 5e-3f);
	}
	// Path tracing reads a part's colour texture.
	{
		plane.View.Lighting.Ambient = {1, 1, 1};
		plane.View.Lighting.Direct = {0, 0, 0};
		// Left half red, right half blue.
		assets::TextureData halves;
		halves.Width = 2;
		halves.Height = 1;
		halves.Format = assets::TextureFormat::RGBA8_LINEAR;
		for (const uint8_t value : {230, 10, 10, 255, 10, 10, 230, 255})
			halves.Pixels.push_back(std::byte{value});
		REQUIRE(plane.Fixture.Render.AddTexture(core::Name("halves"), halves));
		(void)plane.Capture();
		auto panel = Panel({0, 0, -4}, {4, 4}, glm::quat(1, 0, 0, 0), {1, 1, 1}, 1);
		panel.Texture = core::Name("halves");
		const auto traced = Trace(plane, {panel}, 32);
		// The middles of the two texels, which blend into each other between them.
		const auto left = traced.Around(24, 32, 1), right = traced.Around(40, 32, 1);
		INFO("left " << left.r << "," << left.b << " right " << right.r << "," << right.b);
		CHECK(left.r > 4.0f * left.b);
		CHECK(right.b > 4.0f * right.r);
	}
	// Path tracing reflects sharply off a smooth surface and broadly off a rough one.
	{
		plane.View.Lighting.Ambient = {0, 0, 0};
		plane.View.Lighting.Direct = {0, 0, 0};
		// Packed maps: red roughness, green metalness.
		const auto packed = [](uint8_t roughness) {
			assets::TextureData map;
			map.Width = map.Height = 1;
			map.Format = assets::TextureFormat::RGBA8_LINEAR;
			for (const uint8_t value : {roughness, uint8_t(255), uint8_t(0), uint8_t(255)})
				map.Pixels.push_back(std::byte{value});
			return map;
		};
		REQUIRE(plane.Fixture.Render.AddTexture(core::Name("smooth"), packed(13)));
		REQUIRE(plane.Fixture.Render.AddTexture(core::Name("rough"), packed(255)));
		// Uploads land with a frame.
		(void)plane.Capture();
		const glm::quat up = glm::angleAxis(-1.5707963f, glm::vec3(1, 0, 0));
		const glm::quat down = glm::angleAxis(1.5707963f, glm::vec3(1, 0, 0));
		auto light = Panel({0, 3, -8}, {3, 3}, down, {0, 0, 0}, 2);
		light.EmissiveTint = {1, 1, 1};
		light.EmissiveStrength = 5;
		const auto floorWith = [&](const char *map) {
			auto floor = Panel({0, -1, -10}, {30, 30}, up, {0.9f, 0.9f, 0.9f}, 1);
			floor.PackedPbrMap = core::Name(map);
			floor.RoughnessChannel = 0;
			floor.MetalnessChannel = 1;
			return floor;
		};
		// Where the floor mirrors the light: towards (0, -1, -1.6) from the eye.
		const uint32_t x = 32, y = uint32_t((1.0f + 1.0f / 1.6f) * 0.5f * 64.0f);
		const auto smooth = Trace(plane, {floorWith("smooth"), light}, 64).Around(x, y, 1);
		const auto rough = Trace(plane, {floorWith("rough"), light}, 64).Around(x, y, 1);
		INFO("smooth " << smooth.r << " rough " << rough.r);
		CHECK(smooth.r > 3.0f * rough.r);
		CHECK(rough.r > 0.0f);
	}
}

TEST_CASE("a UDIM tile whose graph output is not ready draws the default", "[render][gpu][udim][.]") {
	PlaneScene plane(core::Name("fixture.white"));
	scene::WorldLighting bright;
	bright.Ambient = {1, 1, 1};
	bright.Direct = {0, 0, 0};
	plane.Fixture.Render.SetLighting(bright);
	plane.View.Lighting = bright;
	plane.Surface.Texture = core::Name("udim:1001=imagegraph-instance://pending#albedo");
	const auto image = plane.Capture();
	const auto centre = plane.At(image, plane.Target.Width / 2, plane.Target.Height / 2);
	INFO(centre[0] << " " << centre[1] << " " << centre[2]);
	// Neither the discarded background nor the magenta marker.
	CHECK(centre[1] > 100);
	CHECK(std::abs(centre[0] - centre[1]) < 20);
}

TEST_CASE("a material texture takes a UDIM set", "[render][gpu][material][udim][.]") {
	PlaneScene body(core::Name("fixture.white"));
	scene::WorldLighting dark;
	dark.Direct = {0, 0, 0};
	dark.Ambient = {0, 0, 0};
	dark.OutdoorAmbient = {0, 0, 0};
	body.Fixture.Render.SetLighting(dark);
	body.View.Lighting = dark;
	const auto solid = [](uint8_t value) {
		assets::TextureData map;
		map.Width = map.Height = 1;
		map.Format = assets::TextureFormat::RGBA8_LINEAR;
		map.Pixels.assign(4, std::byte{value});
		return map;
	};
	REQUIRE(body.Fixture.Render.AddTexture(core::Name("thin"), solid(8)));
	REQUIRE(body.Fixture.Render.AddTexture(core::Name("thick"), solid(255)));
	// Two quads: tile 1001 on the left and 1002 on the right.
	assets::MeshData strip;
	for (uint32_t tile = 0; tile < 2; ++tile) {
		const float left = -1.0f + float(tile), u = float(tile);
		const auto base = static_cast<uint32_t>(strip.Vertices.size());
		strip.Vertices.push_back({{left, -1, 0}, {0, 0, 1}, {u + .1f, .9f}});
		strip.Vertices.push_back({{left + 1, -1, 0}, {0, 0, 1}, {u + .9f, .9f}});
		strip.Vertices.push_back({{left + 1, 1, 0}, {0, 0, 1}, {u + .9f, .1f}});
		strip.Vertices.push_back({{left, 1, 0}, {0, 0, 1}, {u + .1f, .1f}});
		for (const uint32_t index : {0u, 1u, 2u, 0u, 2u, 3u})
			strip.Indices.push_back(base + index);
	}
	strip.ComputeBounds();
	REQUIRE(body.Fixture.Render.AddMesh(core::Name("fixture.strip"), strip));
	body.Surface.Mesh = core::Name("fixture.strip");
	body.Surface.HalfExtent = {1, 1, 0.01f};
	body.Surface.Frame.Position = {0, 0, -2};
	const auto assembled = render::AssembleShader(
		"tiled",
		"#pragma texture amount\n"
		"void Surface(SurfaceInput i, inout SurfaceOutput o) { o.Custom[0] = texture(amount, i.UV); }\n"
		"vec3 Light(SurfaceOutput s, LightSample l) { return l.IsSun ? s.Custom[0].rrr : vec3(0); }\n",
		{}
	);
	REQUIRE(assembled.Error.empty());
	render::ShaderCompiler compiler;
	compiler.SetOptimise(true);
	const auto forward = compiler.Compile(assembled.Forward, render::ShaderStage::Fragment, "tiled");
	const auto gbuffer = compiler.Compile(assembled.GBuffer, render::ShaderStage::Fragment, "tiled");
	REQUIRE_FALSE(gbuffer.Failed);
	REQUIRE(body.Fixture.Render.AddMaterialShader(core::Name("tiled"), forward.SpirV, {}, gbuffer.SpirV));
	body.Surface.Shader = core::Name("tiled");
	body.Surface.MaterialTexture0 = core::Name("udim:1001=thin|1002=thick");
	const auto image = body.Capture();
	const uint32_t y = body.Target.Height / 2, x = body.Target.Width / 2;
	const auto thin = body.At(image, x - 8, y), thick = body.At(image, x + 8, y);
	INFO("thin " << thin[0] << " thick " << thick[0]);
	CHECK(thin[0] < 80);
	CHECK(thick[0] > thin[0] + 60);
}
