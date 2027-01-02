// Real-device proof that coincident local media are integrated as one field.

#include "RenderFixture.hpp"

#include <engine/assets/Mesh.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/environment/CloudDensity.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <span>

TEST_SUITE_ID("engine.render.volumegpu")
TEST_DEPENDS("engine.graph.pipelinedocument")

namespace {

	using namespace engine;
	using namespace engine::render;
	using namespace engine::render::test;

	constexpr uint32_t EXTENT = 65;
	const core::Name PIPELINE("volume.gpu");

	assets::MeshData Receiver() {
		assets::MeshData mesh;
		mesh.Vertices = {
			{{-1.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f}},
			{{1.0f, -1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
			{{1.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f}},
			{{-1.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}},
		};
		mesh.Indices = {0, 1, 2, 0, 2, 3};
		mesh.ComputeBounds();
		return mesh;
	}

	void InstallCapturePipeline(Renderer &renderer, core::Name pipeline, core::Name kind) {
		graph::PipelineDocument document = graph::DefaultPbrDocument();
		graph::NodeKindSpec boundary;
		boundary.Kind = kind;
		boundary.Scope = graph::NodeScope::Frame;
		boundary.Queue = graph::ExecutionQueue::Cpu;
		boundary.Category = graph::NodeCategory::Output;
		boundary.Inputs.push_back({.Name = core::Name("tonemapped"), .Kind = graph::ResourceKind::Texture});
		REQUIRE(graph::RegisterNodeKind(std::move(boundary)));
		REQUIRE(renderer.InstallNodeHandler(kind, [](const graph::RunContext &) { return true; }));
		document.Record({
			.Kind = graph::EditKind::AddNode,
			.Name = kind,
			.NodeKind = kind,
			.Scope = graph::NodeScope::Frame,
		});
		document.Record({
			.Kind = graph::EditKind::Reads,
			.Target = core::Name("tonemapped"),
			.Key = core::Name("tonemapped"),
		});
		graph::RenderGraph graph;
		core::Name offender;
		REQUIRE(graph::Build(document, graph, offender) == graph::PipelineDocumentStatus::Ok);
		REQUIRE(renderer.SetPipeline(pipeline, graph));
	}

	scene::VolumeState Volume(const core::Color3 &colour) {
		scene::VolumeState volume;
		volume.Frame.Position = {0.0f, 0.0f, -3.0f};
		volume.Colour = colour;
		volume.HalfExtent = {3.0f, 3.0f, 2.0f};
		volume.Density = 0.45f;
		volume.Extinction = 0.3f;
		volume.Falloff = 0.0f;
		volume.NoiseStrength = 0.0f;
		volume.Steps = 32;
		volume.ShadowSteps = 1;
		volume.Enabled = true;
		return volume;
	}

	void SetVolumeOrder(View &view, bool reversed) {
		const std::array colours{
			core::Color3{1.0f, 0.05f, 0.0f},
			core::Color3{0.0f, 0.15f, 1.0f},
			core::Color3{0.1f, 1.0f, 0.0f},
			core::Color3{1.0f, 0.7f, 0.0f},
			core::Color3{0.8f, 0.0f, 0.8f},
			core::Color3{0.0f, 0.9f, 0.8f},
			core::Color3{0.9f, 0.4f, 0.1f},
			core::Color3{0.3f, 0.4f, 1.0f},
			core::Color3{0.65f, 0.25f, 0.12f},
			core::Color3{0.12f, 0.55f, 0.34f},
			core::Color3{0.88f, 0.22f, 0.51f},
			core::Color3{0.31f, 0.73f, 0.25f},
			core::Color3{0.41f, 0.36f, 0.93f},
			core::Color3{0.91f, 0.75f, 0.18f},
			core::Color3{0.17f, 0.76f, 0.71f},
			core::Color3{0.72f, 0.47f, 0.29f},
		};
		view.Lighting.VolumeCount = colours.size();
		for (size_t index = 0; index < colours.size(); index++) {
			const size_t source = reversed ? colours.size() - index - 1 : index;
			view.Lighting.Volumes[index] = Volume(colours[source]);
			if (source >= 2) {
				view.Lighting.Volumes[index].Frame.Position.X = -1.5f + float(source - 2) * 0.22f;
				view.Lighting.Volumes[index].HalfExtent = {0.55f, 3.0f, 2.0f};
			}
		}
	}

	// A deliberately saturated environment makes every producer visible in the
	// final LDR capture: generated sky and scattering feed clouds, clouds feed
	// sky, local media shades the receiver, and the projected sun feeds shafts.
	void ConfigureCombinedLighting(View &view) {
		scene::WorldLighting &lighting = view.Lighting;
		lighting.Direction = {0.0f, 0.0f, 1.0f};
		lighting.FogStart = 1'000.0f;
		lighting.FogEnd = 1'001.0f;
		lighting.GodRayIntensity = 1.5f;
		lighting.GodRayThreshold = 0.15f;
		lighting.GodRayRadius = 40.0f;

		scene::Environment &environment = lighting.EnvironmentState;
		environment.Skybox = scene::SkyboxSource::Compute;
		environment.SkyCompute.Zenith = {0.03f, 0.08f, 0.28f};
		environment.SkyCompute.Horizon = {1.0f, 0.38f, 0.05f};
		environment.SkyCompute.Ground = {0.01f, 0.015f, 0.025f};
		environment.SkyCompute.SunSize = 0.18f;
		environment.SkyCompute.Seed = 67;
		environment.SkyCompute.Shader = scene::SkyboxComputeShader::Sunset;
		environment.SkyCompute.Enabled = true;
		environment.HasAtmosphere = true;
		environment.HasAtmosphereCompute = true;
		// Blue scattering contrasts with the orange source sky. That makes the
		// atmosphere's final LDR contribution visible beneath the cloud layer.
		environment.Air.Colour = {0.08f, 0.72f, 1.0f};
		environment.Air.Decay = {0.08f, 0.05f, 0.02f};
		environment.Air.Density = 0.9f;
		environment.Air.Glare = 4.0f;
		environment.Air.Haze = 8.0f;
		environment.AirCompute.Rayleigh = 1.8f;
		environment.AirCompute.Mie = 0.45f;
		environment.AirCompute.Samples = 24;
		environment.AirCompute.Enabled = true;
		environment.HasClouds = true;
		environment.CloudLayer.Colour = {1.0f, 0.72f, 0.46f};
		// Storm clouds are deliberately broad but not opaque, leaving enough sky
		// for the atmosphere capture while exposing the compute path's darkening.
		environment.CloudLayer.Cover = 0.7f;
		environment.CloudLayer.Density = 0.8f;
		environment.CloudLayer.WindSpeed = 8.0f;
		environment.CloudLayer.WindDirection = {0.6f, 0.8f};
		environment.CloudLayer.Enabled = true;
		environment.CloudVolume.CellSize = 0.14f;
		environment.CloudVolume.Detail = 0.8f;
		environment.CloudVolume.Height = 0.25f;
		environment.CloudVolume.Thickness = 0.2f;
		environment.CloudVolume.Seed = 91;
		environment.CloudVolume.Steps = 32;
		environment.CloudVolume.Shader = scene::CloudComputeShader::Storm;
		environment.CloudTime = 0.75;
	}

	CapturedImage RenderOrder(Renderer &renderer, View &view, bool reversed) {
		SetVolumeOrder(view, reversed);
		OverlayImage overlay;
		REQUIRE(renderer.Render(std::span(&view, 1), overlay, nullptr, false).Ran(core::Name("fog")));
		return CaptureResource(
			renderer, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, ImageFormat::Rgba8Unorm
		);
	}
}

TEST_CASE(
	"overlapping local fog volumes are invariant to resolved order", "[render][gpu][volume][volume-stress][.]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	InstallCapturePipeline(fixture.Render, PIPELINE, core::Name("volume-test-boundary"));

	const core::Name receiver("volume.gpu.receiver");
	REQUIRE(fixture.Render.AddMesh(receiver, Receiver()));
	scene::DrawInstance instance;
	instance.Source = 1;
	instance.Mesh = receiver;
	instance.Frame.Position = {0.0f, 0.0f, -6.0f};
	instance.HalfExtent = {4.0f, 4.0f, 0.01f};
	instance.Tint = {0.65f, 0.65f, 0.65f};
	instance.CastShadow = false;

	SceneTarget target{EXTENT, EXTENT};
	View view;
	view.World = 221;
	view.WorldName = core::Name("volume.gpu.world");
	view.Pipeline = PIPELINE;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.5707963267948966f;
	view.Camera.NearPlane = 0.25f;
	view.Camera.FarPlane = 32.0f;
	view.Instances = std::span(&instance, 1);
	view.OverrideLighting = true;
	view.Lighting.Ambient = {1.0f, 1.0f, 1.0f};
	view.Lighting.OutdoorAmbient = {};
	view.Lighting.Direct = {};

	view.Lighting.VolumeCount = 0;
	OverlayImage overlay;
	const auto empty = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(empty.Submitted);
	CHECK_FALSE(empty.Ran(core::Name("fog")));
	CHECK_FALSE(fixture.Render.ViewPassActivity(view.Slot).Fog);
	const CapturedImage withoutVolumes = CaptureResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, ImageFormat::Rgba8Unorm
	);
	scene::CloudDensityGpuNode cloudNode;
	cloudNode.ChildrenLow.fill(UINT32_MAX);
	cloudNode.ChildrenHigh.fill(UINT32_MAX);
	cloudNode.Values[0] = 1.0f;
	view.CloudDensity = scene::CloudDensitySnapshot{
		.Centre = {},
		.Config = {.RootMinimum = {-3.0f, -3.0f, -7.0f}, .RootSize = {6.0f, 6.0f, 6.0f}, .MaximumDepth = 1},
		.Nodes = {cloudNode},
	};
	REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Ran(core::Name("fog")));
	const CapturedImage sparseCloud = CaptureResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, ImageFormat::Rgba8Unorm
	);
	const ImageComparison cloudEffect = CompareImages(withoutVolumes.View(), sparseCloud.View());
	INFO(
		"cloud changed pixels=" << cloudEffect.MismatchedPixels
								<< ", max=" << cloudEffect.MaximumAbsoluteError
	);
	CHECK(cloudEffect.MismatchedPixels > size_t(EXTENT) * EXTENT / 4);
	view.CloudDensity.reset();
	const CapturedImage forward = RenderOrder(fixture.Render, view, false);
	const CapturedImage reverse = RenderOrder(fixture.Render, view, true);
	SetVolumeOrder(view, false);
	view.Lighting.VolumeCount = 8;
	REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Ran(core::Name("fog")));
	const CapturedImage firstEight = CaptureResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, ImageFormat::Rgba8Unorm
	);
	view.Lighting.VolumeCount = 10;
	REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Ran(core::Name("fog")));
	const CapturedImage firstTen = CaptureResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, ImageFormat::Rgba8Unorm
	);
	const ImageComparison ninthAndTenth = CompareImages(firstEight.View(), firstTen.View());
	CHECK(ninthAndTenth.MismatchedPixels > 0);

	const ImageComparison fogEffect = CompareImages(withoutVolumes.View(), forward.View());
	ImageTolerance orderTolerance;
	orderTolerance.Absolute = 1.0 / 255.0;
	orderTolerance.MaximumRootMeanSquareError = 1.0 / 255.0;
	INFO("fog changed pixels=" << fogEffect.MismatchedPixels << ", max=" << fogEffect.MaximumAbsoluteError);
	CHECK(fogEffect.MismatchedPixels > size_t(EXTENT) * EXTENT / 4);
	CheckImage(
		fixture.Render,
		"volume-order",
		"tonemapped",
		"two coincident and fourteen overlapping displaced volumes reversed in resolved order",
		forward.View(),
		reverse.View(),
		orderTolerance
	);

	const char *configuredFrames = std::getenv("MONO_VOLUME_STRESS_FRAMES");
	if (configuredFrames == nullptr) return;
	const unsigned long requested = std::strtoul(configuredFrames, nullptr, 10);
	REQUIRE(requested > 0);
	const uint32_t frames = static_cast<uint32_t>(std::min(requested, 10'000ul));
	for (uint32_t frame = 0; frame < 8; frame++) {
		SetVolumeOrder(view, (frame & 1u) != 0);
		REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
	}
	auto *device = static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device);
	REQUIRE(device != nullptr);
	REQUIRE(SDL_WaitForGPUIdle(device));
	const auto started = std::chrono::steady_clock::now();
	for (uint32_t frame = 0; frame < frames; frame++) {
		SetVolumeOrder(view, (frame & 1u) != 0);
		REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
	}
	REQUIRE(SDL_WaitForGPUIdle(device));
	const double milliseconds =
		std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
	std::cout << "volume stress frames=" << frames
			  << ", end-to-end ms/frame=" << milliseconds / double(frames) << '\n';
}

TEST_CASE(
	"combined atmosphere clouds local fog and god rays change one Vulkan capture",
	"[render][gpu][volume][lighting]"
) {
	FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Capabilities().HasCompute) SKIP("the selected GPU has no compute support");
	const core::Name pipeline("volume.gpu.lighting");
	InstallCapturePipeline(fixture.Render, pipeline, core::Name("volume-lighting-test-boundary"));

	const core::Name receiver("volume.gpu.lighting.receiver");
	REQUIRE(fixture.Render.AddMesh(receiver, Receiver()));
	scene::DrawInstance instance;
	instance.Source = 1;
	instance.Mesh = receiver;
	instance.Frame.Position = {0.0f, 0.0f, -6.0f};
	// Leave a broad sky border. The first version filled the 90-degree view with
	// this receiver, which reduced the generated environment to a few edge
	// pixels and made its cloud and shaft captures meaningless.
	instance.HalfExtent = {2.0f, 2.0f, 0.01f};
	instance.Tint = {0.65f, 0.65f, 0.65f};
	instance.CastShadow = false;

	SceneTarget target{EXTENT, EXTENT};
	View view;
	view.World = 222;
	view.WorldName = core::Name("volume.gpu.lighting.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.5707963267948966f;
	view.Camera.NearPlane = 0.25f;
	view.Camera.FarPlane = 32.0f;
	view.Instances = std::span(&instance, 1);
	view.OverrideLighting = true;
	view.Lighting.Ambient = {1.0f, 1.0f, 1.0f};
	view.Lighting.OutdoorAmbient = {};
	view.Lighting.Direct = {};
	SetVolumeOrder(view, false);
	ConfigureCombinedLighting(view);
	OverlayImage overlay;

	const FrameResult combinedFrame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	// Compute handlers do not open a render pass, so `FrameResult::Ran` has no
	// entry for them. Their two real environment dispatches are the execution
	// evidence, while the captured images prove their pixels reached the view.
	CHECK(combinedFrame.ComputeDispatches >= 2);
	CHECK(combinedFrame.Ran(core::Name("fog")));
	CHECK(combinedFrame.Ran(core::Name("god-rays")));
	const CapturedImage combined = CaptureResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, ImageFormat::Rgba8Unorm
	);

	view.Lighting.VolumeCount = 0;
	fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	const CapturedImage withoutVolumes = CaptureResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, ImageFormat::Rgba8Unorm
	);
	CHECK(CompareImages(combined.View(), withoutVolumes.View()).MismatchedPixels > EXTENT * EXTENT / 8);

	SetVolumeOrder(view, false);
	view.Lighting.GodRayIntensity = 0.0f;
	fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	const CapturedImage withoutGodRays = CaptureResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, ImageFormat::Rgba8Unorm
	);
	CHECK(CompareImages(combined.View(), withoutGodRays.View()).MismatchedPixels > EXTENT / 2);

	view.Lighting.GodRayIntensity = 1.5f;
	view.Lighting.EnvironmentState.HasClouds = false;
	fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	const CapturedImage withoutClouds = CaptureResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, ImageFormat::Rgba8Unorm
	);
	// Clouds occupy a bounded sky region around the receiver. One tenth of the
	// capture rejects a sparse dispatch artifact while avoiding a boundary that
	// changes when one antialiased sky edge moves by a few pixels.
	CHECK(CompareImages(combined.View(), withoutClouds.View()).MismatchedPixels > EXTENT * EXTENT / 10);

	view.Lighting.EnvironmentState.HasClouds = true;
	view.Lighting.EnvironmentState.HasAtmosphere = false;
	view.Lighting.EnvironmentState.HasAtmosphereCompute = false;
	fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	const CapturedImage withoutAtmosphere = CaptureResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, ImageFormat::Rgba8Unorm
	);
	CHECK(CompareImages(combined.View(), withoutAtmosphere.View()).MismatchedPixels > EXTENT * EXTENT / 8);
}

TEST_CASE("a camera inside a local fog volume still sees it", "[render][gpu][volume]") {
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("volume.gpu.inside");
	InstallCapturePipeline(fixture.Render, pipeline, core::Name("volume-inside-test-boundary"));

	const core::Name receiver("volume.gpu.inside.receiver");
	REQUIRE(fixture.Render.AddMesh(receiver, Receiver()));
	scene::DrawInstance instance;
	instance.Source = 1;
	instance.Mesh = receiver;
	instance.Frame.Position = {0.0f, 0.0f, -6.0f};
	instance.HalfExtent = {4.0f, 4.0f, 0.01f};
	instance.Tint = {0.65f, 0.65f, 0.65f};
	instance.CastShadow = false;

	SceneTarget target{EXTENT, EXTENT};
	View view;
	view.World = 223;
	view.WorldName = core::Name("volume.gpu.inside.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.5707963267948966f;
	view.Camera.NearPlane = 0.25f;
	view.Camera.FarPlane = 32.0f;
	view.Instances = std::span(&instance, 1);
	view.OverrideLighting = true;
	view.Lighting.Ambient = {1.0f, 1.0f, 1.0f};
	view.Lighting.OutdoorAmbient = {};
	view.Lighting.Direct = {};
	OverlayImage overlay;

	view.Lighting.VolumeCount = 0;
	REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
	const CapturedImage withoutVolume = CaptureResource(
		fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, ImageFormat::Rgba8Unorm
	);

	// The eye sits at the volume's centre, so every view ray starts inside it.
	for (const scene::VolumeShape shape : {scene::VolumeShape::Box, scene::VolumeShape::Ellipsoid}) {
		scene::VolumeState volume = Volume({1.0f, 0.05f, 0.0f});
		volume.Frame.Position = {0.0f, 0.0f, 0.0f};
		volume.HalfExtent = {5.0f, 5.0f, 5.0f};
		volume.Shape = shape;
		view.Lighting.Volumes[0] = volume;
		view.Lighting.VolumeCount = 1;
		REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Ran(core::Name("fog")));
		const CapturedImage inside = CaptureResource(
			fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, ImageFormat::Rgba8Unorm
		);
		const ImageComparison effect = CompareImages(withoutVolume.View(), inside.View());
		INFO("shape=" << int(shape) << " changed pixels=" << effect.MismatchedPixels);
		CHECK(effect.MismatchedPixels > size_t(EXTENT) * EXTENT / 2);

		// Behind the eye or past the picture's edge it is not marched, and nothing changes.
		// One whose corner only comes in from the side is.
		for (const core::Vector3 &away : {core::Vector3{0, 0, 12}, core::Vector3{30, 0, -4}}) {
			view.Lighting.Volumes[0].Frame.Position = away;
			const auto drawn = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
			REQUIRE(drawn.Submitted);
			CHECK_FALSE(drawn.Ran(core::Name("fog")));
			const CapturedImage without = CaptureResource(
				fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, ImageFormat::Rgba8Unorm
			);
			CHECK(CompareImages(withoutVolume.View(), without.View()).MismatchedPixels == 0);
		}
		view.Lighting.Volumes[0].Frame.Position = {8.0f, 0.0f, -4.0f};
		CHECK(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Ran(core::Name("fog")));
	}
}

namespace {
	// Summed red channel over columns [first, last) of an RGBA8 capture.
	uint64_t RedSum(const CapturedImage &image, uint32_t first, uint32_t last) {
		uint64_t total = 0;
		for (uint32_t y = 0; y < image.Height; y++)
			for (uint32_t x = first; x < last; x++)
				total += std::to_integer<uint8_t>(image.Bytes[y * image.RowStrideBytes + x * 4]);
		return total;
	}
}

TEST_CASE("the lumps of a fog volume run on across the cells of their noise", "[render][gpu][volume]") {
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("volume.gpu.lumps");
	InstallCapturePipeline(fixture.Render, pipeline, core::Name("volume-lumps-test-boundary"));

	SceneTarget target{EXTENT, EXTENT};
	View view;
	view.World = 226;
	view.WorldName = core::Name("volume.gpu.lumps.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 0.8f;
	view.Camera.NearPlane = 0.25f;
	view.Camera.FarPlane = 32.0f;
	view.OverrideLighting = true;
	view.Lighting.Ambient = {1.0f, 1.0f, 1.0f};
	view.Lighting.OutdoorAmbient = {};
	view.Lighting.Direct = {};

	// Thin along the view, so what is seen is one slice of the noise with cells of some 13 pixels.
	scene::VolumeState &fog = view.Lighting.Volumes[0];
	fog = Volume({1.0f, 1.0f, 1.0f});
	fog.Frame.Position = {0.0f, 0.0f, -6.0f};
	fog.HalfExtent = {6.0f, 6.0f, 0.25f};
	fog.Density = 1.0f;
	fog.Extinction = 2.0f;
	fog.NoiseScale = 1.0f;
	fog.NoiseStrength = 1.0f;
	view.Lighting.VolumeCount = 1;

	OverlayImage overlay;
	for (uint32_t seed = 41; seed < 50; seed++) {
		fog.Seed = seed;
		REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Ran(core::Name("fog")));
		const CapturedImage image = CaptureResource(
			fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, ImageFormat::Rgba8Unorm
		);
		const auto red = [&image](uint32_t x, uint32_t y) {
			return int(std::to_integer<uint8_t>(image.Bytes[y * image.RowStrideBytes + x * 4]));
		};
		int least = 255, most = 0, step = 0;
		for (uint32_t y = 2; y < EXTENT; y++) {
			for (uint32_t x = 2; x < EXTENT; x++) {
				const int here = red(x, y);
				least = std::min(least, here);
				most = std::max(most, here);
				step = std::max(step, std::abs(here - red(x - 2, y)));
				step = std::max(step, std::abs(here - red(x, y - 2)));
			}
		}
		INFO("seed " << seed << ": from " << least << " to " << most << ", largest step " << step);
		CHECK(most - least > 60);
		CHECK(step * 3 < most - least);
	}
}

TEST_CASE("local lights scatter in fog and are shadowed by the media between", "[render][gpu][volume]") {
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("volume.gpu.local");
	InstallCapturePipeline(fixture.Render, pipeline, core::Name("volume-local-test-boundary"));

	SceneTarget target{EXTENT, EXTENT};
	View view;
	view.World = 224;
	view.WorldName = core::Name("volume.gpu.local.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.5707963267948966f;
	view.Camera.NearPlane = 0.25f;
	view.Camera.FarPlane = 32.0f;
	view.OverrideLighting = true;
	view.Lighting.Ambient = {};
	view.Lighting.OutdoorAmbient = {};
	view.Lighting.Direct = {};

	// A wide white fog, and a small black blocker on the right holding the lamp.
	scene::VolumeState fog = Volume({1.0f, 1.0f, 1.0f});
	fog.HalfExtent = {6.0f, 6.0f, 2.0f};
	scene::VolumeState blocker = Volume({0.0f, 0.0f, 0.0f});
	blocker.Frame.Position = {2.5f, 0.0f, -3.0f};
	blocker.HalfExtent = {0.6f, 0.6f, 0.6f};
	blocker.Density = 4.0f;
	blocker.Extinction = 0.001f;
	view.Lighting.Volumes[0] = fog;
	view.Lighting.Volumes[1] = blocker;
	view.Lighting.VolumeCount = 2;

	SceneLight lamp;
	lamp.Position = {2.5f, 0.0f, -3.0f};
	lamp.Range = 12.0f;
	lamp.Colour = {40.0f, 40.0f, 40.0f};
	OverlayImage overlay;
	const auto render = [&](bool lit) {
		view.Lights = lit ? std::span(&lamp, 1) : std::span<const SceneLight>{};
		REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Ran(core::Name("fog")));
		return CaptureResource(
			fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, ImageFormat::Rgba8Unorm
		);
	};

	// The left third never sees the blocker, so only the lamp's path differs.
	const uint32_t left = EXTENT / 3;
	const uint64_t dark = RedSum(render(false), 0, left);
	const uint64_t clear = RedSum(render(true), 0, left);
	view.Lighting.Volumes[1].Extinction = 6.0f;
	const uint64_t shadowed = RedSum(render(true), 0, left);
	INFO("dark=" << dark << " clear=" << clear << " shadowed=" << shadowed);
	CHECK(clear > dark + uint64_t(left) * EXTENT * 4);
	CHECK(shadowed + uint64_t(left) * EXTENT * 2 < clear);
}

TEST_CASE("a shadow-casting local light is blocked by walls inside fog", "[render][gpu][volume]") {
	FixtureDevice fixture;
	fixture.Initialise();
	const core::Name pipeline("volume.gpu.local-shadow");
	InstallCapturePipeline(fixture.Render, pipeline, core::Name("volume-local-shadow-test-boundary"));

	// A box wall at x = 1.5 between the lamp on the right and the fog on the left. It ends
	// before the eye, which looks past it into the lamp's own side.
	scene::DrawInstance wall;
	wall.Source = 1;
	wall.Frame.Position = {1.5f, 0.0f, -3.2f};
	wall.HalfExtent = {0.2f, 6.0f, 1.2f};
	wall.Tint = {0.2f, 0.2f, 0.2f};
	wall.CastShadow = true;

	SceneTarget target{EXTENT, EXTENT};
	View view;
	view.World = 225;
	view.WorldName = core::Name("volume.gpu.local-shadow.world");
	view.Pipeline = pipeline;
	view.Target = &target;
	view.Camera.FieldOfViewRadians = 1.5707963267948966f;
	view.Camera.NearPlane = 0.25f;
	view.Camera.FarPlane = 32.0f;
	view.Instances = std::span(&wall, 1);
	view.OverrideLighting = true;
	view.Lighting.Ambient = {};
	view.Lighting.OutdoorAmbient = {};
	view.Lighting.Direct = {};
	scene::VolumeState fog = Volume({1.0f, 1.0f, 1.0f});
	fog.HalfExtent = {6.0f, 6.0f, 2.0f};
	view.Lighting.Volumes[0] = fog;
	view.Lighting.VolumeCount = 1;

	SceneLight lamp;
	lamp.Position = {3.0f, 0.0f, -3.0f};
	lamp.Range = 12.0f;
	lamp.Colour = {40.0f, 40.0f, 40.0f};
	view.Lights = std::span(&lamp, 1);
	OverlayImage overlay;
	const auto render = [&](bool shadows) {
		lamp.Shadows = shadows;
		REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Ran(core::Name("fog")));
		return CaptureResource(
			fixture.Render, core::Name("tonemapped"), view.Slot, EXTENT, EXTENT, ImageFormat::Rgba8Unorm
		);
	};

	// Without shadows the lamp reaches through the wall; with them the fog on
	// the far side stays dark while the lamp's own side still glows.
	const uint32_t left = EXTENT / 3;
	const CapturedImage through = render(false);
	const CapturedImage blocked = render(true);
	const uint64_t throughLeft = RedSum(through, 0, left);
	const uint64_t blockedLeft = RedSum(blocked, 0, left);
	const uint64_t blockedRight = RedSum(blocked, EXTENT - 4, EXTENT);
	INFO("through=" << throughLeft << " blocked=" << blockedLeft << " lamp side=" << blockedRight);
	CHECK(blockedLeft + uint64_t(left) * EXTENT * 4 < throughLeft);
	CHECK(blockedRight > 0);
}
