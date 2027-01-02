// The capture boundary on both sides: cheap refusal cases for every machine,
// plus an opt-in headless device case for the ownership transfer and readback.
//
// **The success path needs a real device and is not faked.** The `[gpu]` case
// creates Vulkan shaders, pipelines, buffers and textures, dispatches the
// particle compute path, draws to an offscreen target, captures it and reads it
// back. The ordinary runner excludes that tag; `--gpu-tests` opts into the
// driver requirement.

#include "RenderFixture.hpp"
#include "RendererTestHooks.hpp"
#include "capture/SpatialDepth.hpp"
#include "resources/GpuHeap.hpp"

#include <engine/assets/Texture.hpp>
#include <engine/core/GpuFrameGraph.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/graph/PipelineDocument.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Input.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/capture/FrameCapture.hpp>
#include <engine/render/capture/SceneTextures.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/render/interface/SpatialCanvas.hpp>
#include <engine/render/pipeline/PipelineReaders.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/render/presentation/WorldView.hpp>
#include <engine/render/resources/ShaderAssembly.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/Attachments.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <chrono>

TEST_SUITE_ID("engine.render.scenecapture")
TEST_DEPENDS("engine.render.fixtures")

namespace {
	struct VideoSubsystem {
		bool Ready = SDL_Init(SDL_INIT_VIDEO);

		~VideoSubsystem() {
			if (Ready) {
				SDL_QuitSubSystem(SDL_INIT_VIDEO);
			}
		}
	};
}

// No `Initialise`, so there is no device: the same arrangement
// `tests/Passes.cpp` uses to exercise a contract on a build machine with no
// GPU. A headless studio asks for a capture from inside its draw, so every
// capture is refused rather than attempted, and file requests still record and
// clear their pending state.
TEST_CASE("captures without a device are refused and file requests stay pending", "[render]") {
	engine::render::Renderer renderer;
	CHECK_FALSE(
		engine::render::CaptureSceneTexture(renderer, 0, engine::core::Name("studio.thumbnail/fox.amesh"))
	);

	CHECK(engine::render::RequestSceneCapture(renderer, engine::render::SceneCaptureRequest{}) == 0);
	CHECK_FALSE(engine::render::TakeSceneCapture(renderer, 0));
	CHECK_FALSE(engine::render::TakeSceneCapture(renderer, 1));
	CHECK_FALSE(engine::render::CancelSceneCapture(renderer, 0));
	CHECK_FALSE(engine::render::CancelSceneCapture(renderer, 1));

	CHECK_FALSE(engine::render::CapturePending(renderer));
	engine::render::RequestSceneCapture(renderer, "scene.bmp", 3);
	CHECK(engine::render::CapturePending(renderer));
	engine::render::RequestSceneCapture(renderer, std::filesystem::path{});
	CHECK_FALSE(engine::render::CapturePending(renderer));

	engine::render::RequestWindowCapture(renderer, "studio.bmp");
	CHECK(engine::render::CapturePending(renderer));
	engine::render::RequestWindowCapture(renderer, {});
	CHECK_FALSE(engine::render::CapturePending(renderer));
}

TEST_CASE("headless Vulkan runs resource, particle, capture, and readback paths", "[render][gpu][.]") {
	using namespace engine;

	VideoSubsystem video;
	REQUIRE(video.Ready);
	render::Renderer renderer;
	INFO(SDL_GetError());
	REQUIRE(renderer.Initialise(nullptr));
	REQUIRE(renderer.IsHeadless());
	REQUIRE(renderer.BackendName() == "vulkan");

	auto *device = static_cast<SDL_GPUDevice *>(renderer.Backend().Device);
	REQUIRE(device != nullptr);

	const render::GpuMemoryStatistics resourceBaseline = renderer.MemoryStatistics();
	SDL_GPUBufferCreateInfo bufferInfo{};
	bufferInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
	bufferInfo.size = 4096;
	SDL_GPUBuffer *buffer = render::gpu::CreateBuffer(device, &bufferInfo);
	REQUIRE(buffer != nullptr);

	SDL_GPUTextureCreateInfo textureInfo{};
	textureInfo.type = SDL_GPU_TEXTURETYPE_2D;
	textureInfo.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
	textureInfo.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
	textureInfo.width = 16;
	textureInfo.height = 8;
	textureInfo.layer_count_or_depth = 1;
	textureInfo.num_levels = 1;
	SDL_GPUTexture *texture = render::gpu::CreateTexture(device, &textureInfo);
	REQUIRE(texture != nullptr);

	const render::GpuMemoryStatistics allocated = renderer.MemoryStatistics();
	CHECK(allocated.Buffers == resourceBaseline.Buffers + 1);
	CHECK(allocated.BufferBytes == resourceBaseline.BufferBytes + bufferInfo.size);
	CHECK(allocated.Textures == resourceBaseline.Textures + 1);
	CHECK(allocated.TextureBytes == resourceBaseline.TextureBytes + 16u * 8u * 4u);

	render::gpu::ReleaseBuffer(device, buffer);
	render::gpu::ReleaseTexture(device, texture);
	const render::GpuMemoryStatistics released = renderer.MemoryStatistics();
	CHECK(released.Buffers == resourceBaseline.Buffers);
	CHECK(released.BufferBytes == resourceBaseline.BufferBytes);
	CHECK(released.Textures == resourceBaseline.Textures);
	CHECK(released.TextureBytes == resourceBaseline.TextureBytes);
	CHECK(released.ReleasedBytes >= allocated.ReleasedBytes + bufferInfo.size + 16u * 8u * 4u);

	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(
		graph::Build(graph::DefaultPbrDocument(), pipeline, offender) == graph::PipelineDocumentStatus::Ok
	);
	const core::Name pipelineName("headless-gpu-test");
	REQUIRE(renderer.SetPipeline(pipelineName, pipeline));

	effects::EmitterBlock block;
	block.Frame.Position = core::Vector3{0.0f, 0.0f, -4.0f};
	block.First = 0;
	block.Capacity = 8;
	block.ParticleLimit = 8;
	for (size_t index = 0; index < effects::CURVE_SAMPLES; index++) {
		block.Curves.Size[index] = 0.5f;
		block.Curves.Alpha[index] = 1.0f;
		block.Curves.Colour[index] = 0x00FFFFFFu;
	}
	effects::EmitterSpawnState spawn;
	spawn.Lifetime = core::NumberRange{1.0f};
	effects::EmitterRuntime runtime;
	runtime.Requested = 1;

	render::ParticleBatch particle;
	particle.Block = &block;
	particle.Spawn = &spawn;
	particle.Runtime = &runtime;
	particle.Index = 0;
	const std::array<render::ParticleBatch, 1> particles{particle};
	const render::SceneTarget target{64, 32};
	render::View view;
	view.Target = &target;
	view.Slot = 0;
	view.World = 71;
	view.WorldName = core::Name("headless-gpu-world");
	view.Pipeline = pipelineName;
	view.ParticleRevision = 1;
	view.ParticleLayoutRevision = 1;
	view.ParticleResidentRevision = 1;
	view.ParticleDelta = 1.0f / 60.0f;

	render::OverlayImage overlay;
	// A world can publish its initial empty particle snapshot before the first
	// emitter claims a block. The next frame must stage that block even though
	// both snapshots begin their revision counters at one.
	const std::array<render::View, 1> emptyViews{view};
	const render::FrameResult emptyFrame = renderer.Render(emptyViews, overlay, nullptr, false);
	CHECK(emptyFrame.Particles == 0);

	view.Particles = particles;
	view.ParticleBlocks = 1;
	view.ParticlePool = block.Capacity;
	const core::Name inspectedResource("albedo");
	renderer.Inspect(inspectedResource, 0);
	const std::array<render::View, 1> views{view};
	const render::FrameResult frame = renderer.Render(views, overlay, nullptr, false);
	CHECK(frame.Submitted);
	CHECK(frame.ComputeDispatches > 0);
	CHECK(frame.Particles == block.Capacity);
	CHECK(renderer.ResourceTexture(core::Name("first-surface-validity"), view.Slot) == nullptr);

	const render::GpuMemoryStatistics particleResident = renderer.MemoryStatistics();
	CHECK(particleResident.Buffers > released.Buffers);
	CHECK(particleResident.BufferBytes > released.BufferBytes);

	const core::Name captureName("headless-gpu-capture");
	const uint64_t texturesBeforeCapture = renderer.MemoryStatistics().Textures;
	// A default `Name` is the "nothing" value: a texture published under it
	// could never be named again. A slot the frame never drew into has nothing
	// to copy, and a blank texture would cache an empty picture for ever.
	CHECK_FALSE(engine::render::CaptureSceneTexture(renderer, 0, core::Name()));
	CHECK_FALSE(engine::render::CaptureSceneTexture(renderer, 64, core::Name("headless-gpu-late")));
	CHECK(renderer.MemoryStatistics().Textures == texturesBeforeCapture);
	REQUIRE(engine::render::CaptureSceneTexture(renderer, 0, captureName));
	CHECK(renderer.TextureHandle(captureName) != nullptr);
	CHECK_FALSE(renderer.TextureSamplesSRGB(captureName));
	CHECK(renderer.MemoryStatistics().Textures == texturesBeforeCapture + 1);

	renderer.Inspect({});
	REQUIRE(SDL_WaitForGPUIdle(device));
	view.ParticleDelta = 0.0f;
	const std::array<render::View, 1> pollingViews{view};
	renderer.Render(pollingViews, overlay, nullptr, false);
	CHECK(renderer.SceneTexture(0) != nullptr);
	const render::Renderer::ReadbackImage readback = renderer.Readback();
	REQUIRE(readback.IsValid());
	CHECK(readback.Source == inspectedResource);
	CHECK(readback.Slot == 0);
	CHECK(readback.Width > 0);
	CHECK(readback.Height > 0);

	REQUIRE(SDL_WaitForGPUIdle(device));
	const uint64_t texturesBeforeDrop = renderer.MemoryStatistics().Textures;
	CHECK(renderer.DropTexture(captureName));
	CHECK(renderer.TextureHandle(captureName) == nullptr);
	CHECK(renderer.MemoryStatistics().Textures + 1 == texturesBeforeDrop);

	// File and owned consumers share one native scene download and preserve its bytes.
	const auto captureToken =
		engine::render::RequestSceneCapture(renderer, render::SceneCaptureRequest{.ViewSlot = 0});
	REQUIRE(captureToken != 0);
	CHECK_FALSE(engine::render::TakeSceneCapture(renderer, captureToken));
	const auto capturePath = std::filesystem::temp_directory_path() /
							 ("atomic-scene-capture-" + std::to_string(captureToken) + ".bmp");
	struct RemoveCapture {
		std::filesystem::path Path;
		~RemoveCapture() {
			std::error_code ignored;
			std::filesystem::remove(Path, ignored);
		}
	} removeCapture{capturePath};
	engine::render::RequestSceneCapture(renderer, capturePath, 0);
	render::RenderCounterReader work(renderer);
	const uint64_t downloadsBefore = work[render::RenderCounter::SceneCaptureDownloads];
	const uint64_t downloadBytesBefore = work[render::RenderCounter::SceneCaptureDownloadBytes];
	const auto capturedFrame = renderer.Render(pollingViews, overlay, nullptr, true);
	REQUIRE(capturedFrame.Submitted);
	CHECK(work[render::RenderCounter::SceneCaptureDownloads] - downloadsBefore == 1);
	CHECK(work[render::RenderCounter::SceneCaptureDownloadBytes] - downloadBytesBefore == 64 * 32 * 4);
	auto owned = engine::render::TakeSceneCapture(renderer, captureToken);
	REQUIRE(owned);
	REQUIRE(owned->Status == render::SceneCaptureStatus::Ready);
	CHECK(owned->Format == render::ResourceImageFormat::RGBA8_UNorm);
	CHECK(owned->Width == 64);
	CHECK(owned->Height == 32);
	CHECK(owned->RowStride == 64 * 4);
	CHECK(owned->Pixels.size() == 64 * 32 * 4);
	CHECK(owned->Token == captureToken);
	CHECK(owned->Frame > 0);
	CHECK(owned->World == view.World);
	CHECK(owned->WorldName == view.WorldName.Text());
	CHECK(owned->ViewSlot == view.Slot);
	CHECK(owned->Pipeline == pipelineName);
	CHECK(owned->PipelineRevision > 0);
	CHECK(owned->SnapshotId.empty());
	CHECK(owned->CameraFrame.FuzzyEq(view.CameraFrame, 0));
	CHECK_FALSE(engine::render::TakeSceneCapture(renderer, captureToken));
	CHECK_FALSE(engine::render::CancelSceneCapture(renderer, captureToken));
	SDL_Surface *bmp = SDL_LoadBMP(capturePath.string().c_str());
	REQUIRE(bmp != nullptr);
	SDL_Surface *rgba = SDL_ConvertSurface(bmp, SDL_PIXELFORMAT_RGBA32);
	SDL_DestroySurface(bmp);
	REQUIRE(rgba != nullptr);
	REQUIRE(rgba->w == static_cast<int>(owned->Width));
	REQUIRE(rgba->h == static_cast<int>(owned->Height));
	bool samePixels = true;
	for (uint32_t row = 0; row < owned->Height; ++row) {
		const auto *pixels = static_cast<const uint8_t *>(rgba->pixels) + row * rgba->pitch;
		samePixels =
			samePixels &&
			std::equal(pixels, pixels + owned->RowStride, owned->Pixels.begin() + row * owned->RowStride);
	}
	SDL_DestroySurface(rgba);
	CHECK(samePixels);

	CHECK(engine::render::RequestSceneCapture(renderer, render::SceneCaptureRequest{.MaxBytes = 0}) == 0);
	std::array<uint64_t, 4> tickets{};
	for (auto &ticket : tickets) {
		ticket = engine::render::RequestSceneCapture(renderer, render::SceneCaptureRequest{.ViewSlot = 0});
		REQUIRE(ticket != 0);
		CHECK(ticket > captureToken);
	}
	CHECK(engine::render::RequestSceneCapture(renderer, render::SceneCaptureRequest{}) == 0);
	for (const auto ticket : tickets)
		CHECK(engine::render::CancelSceneCapture(renderer, ticket));
	for (const auto ticket : tickets)
		CHECK_FALSE(engine::render::TakeSceneCapture(renderer, ticket));
	const auto oversized = engine::render::RequestSceneCapture(
		renderer, render::SceneCaptureRequest{.ViewSlot = 0, .MaxBytes = 1}
	);
	const auto absent =
		engine::render::RequestSceneCapture(renderer, render::SceneCaptureRequest{.ViewSlot = 73});
	renderer.Render(pollingViews, overlay, nullptr, false);
	const auto refused = engine::render::TakeSceneCapture(renderer, oversized);
	REQUIRE(refused);
	CHECK(refused->Status == render::SceneCaptureStatus::OverBudget);
	CHECK(refused->Pixels.empty());
	const auto missingView = engine::render::TakeSceneCapture(renderer, absent);
	REQUIRE(missingView);
	CHECK(missingView->Status == render::SceneCaptureStatus::Failed);
	const auto staleTicket = engine::render::RequestSceneCapture(
		renderer, render::SceneCaptureRequest{.ViewSlot = 0, .ExpectedSnapshotId = "stale-snapshot"}
	);
	const auto exactEmptyTicket = engine::render::RequestSceneCapture(
		renderer, render::SceneCaptureRequest{.ViewSlot = 0, .ExpectedSnapshotId = std::string{}}
	);
	const auto downloadsBeforeStale = work[render::RenderCounter::SceneCaptureDownloads];
	REQUIRE(renderer.Render(pollingViews, overlay, nullptr, false).Submitted);
	const auto staleImage = engine::render::TakeSceneCapture(renderer, staleTicket);
	const auto exactEmptyImage = engine::render::TakeSceneCapture(renderer, exactEmptyTicket);
	REQUIRE(staleImage);
	REQUIRE(exactEmptyImage);
	CHECK(staleImage->Status == render::SceneCaptureStatus::Failed);
	CHECK(staleImage->Pixels.empty());
	CHECK(exactEmptyImage->Status == render::SceneCaptureStatus::Ready);
	CHECK(exactEmptyImage->SnapshotId.empty());
	CHECK(work[render::RenderCounter::SceneCaptureDownloads] - downloadsBeforeStale == 1);
	CHECK(
		engine::render::RequestSceneCapture(
			renderer, render::SceneCaptureRequest{.ExpectedSnapshotId = std::string(4097, 'x')}
		) == 0
	);

	// A fitted projection is reported as given.
	auto rasterView = view;
	rasterView.Projection = scene::ResolveCamera(rasterView.CameraFrame, rasterView.Camera, 2.0f).Projection;
	const auto fittedTicket =
		engine::render::RequestSceneCapture(renderer, render::SceneCaptureRequest{.ViewSlot = 0});
	REQUIRE(renderer.Render(std::span(&rasterView, 1), overlay, nullptr, false).Submitted);
	const auto fittedImage = engine::render::TakeSceneCapture(renderer, fittedTicket);
	REQUIRE(fittedImage);
	REQUIRE(fittedImage->Status == render::SceneCaptureStatus::Ready);
	CHECK(fittedImage->Camera.NearPlane == rasterView.Camera.NearPlane);
	CHECK(fittedImage->Projection == *rasterView.Projection);

	// A nonfinal view's pixels must survive until the shared batch's final fence.
	auto secondView = view;
	secondView.Slot = 1;
	secondView.World = 72;
	secondView.WorldName = core::Name("headless-second-world");
	secondView.SnapshotId = "second-world-snapshot";
	const std::array pairedViews{view, secondView};
	const auto firstTicket =
		engine::render::RequestSceneCapture(renderer, render::SceneCaptureRequest{.ViewSlot = 0});
	const auto secondTicket = engine::render::RequestSceneCapture(
		renderer, render::SceneCaptureRequest{.ViewSlot = 1, .ExpectedSnapshotId = secondView.SnapshotId}
	);
	REQUIRE(renderer.Render(pairedViews, overlay, nullptr, false).Submitted);
	const auto firstImage = engine::render::TakeSceneCapture(renderer, firstTicket);
	const auto secondImage = engine::render::TakeSceneCapture(renderer, secondTicket);
	REQUIRE(firstImage);
	REQUIRE(secondImage);
	CHECK(firstImage->Status == render::SceneCaptureStatus::Ready);
	CHECK(secondImage->Status == render::SceneCaptureStatus::Ready);
	CHECK(firstImage->Frame == secondImage->Frame);
	CHECK(firstImage->World == view.World);
	CHECK(secondImage->World == secondView.World);
	CHECK(firstImage->ViewSlot == 0);
	CHECK(secondImage->ViewSlot == 1);
	CHECK(secondImage->SnapshotId == secondView.SnapshotId);

	const auto failedSubmit =
		engine::render::RequestSceneCapture(renderer, render::SceneCaptureRequest{.ViewSlot = 0});
	render::test_support::FrameBatchSubmitFailure.Arm();
	CHECK_FALSE(renderer.Render(pollingViews, overlay, nullptr, false).Submitted);
	const auto submitFailure = engine::render::TakeSceneCapture(renderer, failedSubmit);
	REQUIRE(submitFailure);
	CHECK(submitFailure->Status == render::SceneCaptureStatus::Failed);
	CHECK(submitFailure->Pixels.empty());

	const auto skipped = engine::render::RequestSceneCapture(renderer, render::SceneCaptureRequest{});
	renderer.Render({}, overlay, nullptr, false);
	const auto skippedResult = engine::render::TakeSceneCapture(renderer, skipped);
	REQUIRE(skippedResult);
	CHECK(skippedResult->Status == render::SceneCaptureStatus::Failed);
	const auto retained =
		engine::render::RequestSceneCapture(renderer, render::SceneCaptureRequest{.ViewSlot = 0});
	renderer.Render(pollingViews, overlay, nullptr, false);
	CHECK(engine::render::CancelSceneCapture(renderer, retained));
	CHECK_FALSE(engine::render::TakeSceneCapture(renderer, retained));

	renderer.ForgetWorld(secondView.World, secondView.WorldName);
	const core::Name skyHistory("environment-sky");
	REQUIRE(renderer.ResourceTexture(skyHistory, view.Slot) != nullptr);
	const uint64_t texturesBeforeWorldDrop = renderer.MemoryStatistics().Textures;
	renderer.ForgetWorld(view.World, core::Name("other-world"));
	CHECK(renderer.ResourceTexture(skyHistory, view.Slot) != nullptr);
	CHECK(renderer.MemoryStatistics().Textures == texturesBeforeWorldDrop);
	renderer.ForgetWorld(view.World, view.WorldName);
	const render::GpuMemoryStatistics worldReleased = renderer.MemoryStatistics();
	CHECK(worldReleased.Buffers < particleResident.Buffers);
	CHECK(worldReleased.BufferBytes < particleResident.BufferBytes);
	CHECK(worldReleased.Textures < texturesBeforeWorldDrop);
	CHECK(renderer.ResourceTexture(skyHistory, view.Slot) == nullptr);

	const auto teardownTicket = engine::render::RequestSceneCapture(renderer, render::SceneCaptureRequest{});
	renderer.Shutdown();
	CHECK(renderer.MemoryStatistics().LiveBytes == 0);
	CHECK_FALSE(engine::render::TakeSceneCapture(renderer, teardownTicket));
	CHECK(owned->Pixels.size() == 64 * 32 * 4);
}

TEST_CASE(
	"live image particle textures resolve their world namespace before ordinary content aliases",
	"[render][gpu][particle-image-owner][.]"
) {
	using namespace engine;
	const core::Name textureName(
		GENERATE("imagegraph-instance://scope#image", "editable-image://4294967297")
	);
	const bool foreignContentOwner = GENERATE(false, true);
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	auto &renderer = fixture.Render;
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(
		graph::Build(graph::DefaultPbrDocument(), pipeline, offender) == graph::PipelineDocumentStatus::Ok
	);
	const core::Name pipelineName("particle-image-owner-pipeline"), worldName("particle-image-world");
	const core::Name contentOwner = foreignContentOwner ? core::Name("foreign-asset-alias") : core::Name{};
	INFO("live texture=" << textureName.Text() << " ordinary owner=" << contentOwner.Text());
	REQUIRE(renderer.SetPipeline(pipelineName, pipeline));
	assets::TextureData image;
	image.Width = image.Height = 1;
	image.Format = assets::TextureFormat::RGBA8_LINEAR;
	image.Pixels = {std::byte{255}, std::byte{0}, std::byte{0}, std::byte{255}};
	REQUIRE(renderer.AddTexture(textureName, image, contentOwner));
	image.Pixels = {std::byte{0}, std::byte{0}, std::byte{255}, std::byte{255}};
	REQUIRE(renderer.AddTexture(textureName, image, worldName));
	REQUIRE(
		renderer.TextureHandle(textureName, worldName) != renderer.TextureHandle(textureName, contentOwner)
	);
	effects::EmitterBlock block;
	block.Frame.Position = {0, 0, -4};
	block.Capacity = 1;
	block.ParticleLimit = 1;
	for (size_t index = 0; index < effects::CURVE_SAMPLES; index++) {
		block.Curves.Size[index] = 2;
		block.Curves.Alpha[index] = 1;
		block.Curves.Colour[index] = 0x00FFFFFFu;
	}
	effects::EmitterSpawnState spawn;
	spawn.Speed = core::NumberRange{0};
	spawn.Lifetime = core::NumberRange{10};
	effects::EmitterRuntime runtime;
	runtime.Requested = 1;
	render::ParticleBatch particle;
	particle.Block = &block;
	particle.Spawn = &spawn;
	particle.Runtime = &runtime;
	particle.Texture = textureName;
	particle.LightEmission = 1;
	particle.LightInfluence = 0;
	const std::array particles{particle};
	const render::SceneTarget target{64, 64};
	render::View view;
	view.Target = &target;
	view.World = 797;
	view.WorldName = worldName;
	view.ContentOwner = contentOwner;
	view.Pipeline = pipelineName;
	view.Particles = particles;
	view.ParticleBlocks = 1;
	view.ParticlePool = 1;
	view.ParticleRevision = view.ParticleLayoutRevision = view.ParticleResidentRevision = 1;
	view.ParticleDelta = 1.0f / 60;
	render::OverlayImage overlay;
	const auto colourTicket =
		engine::render::RequestSceneCapture(renderer, render::SceneCaptureRequest{.ViewSlot = view.Slot});
	const auto frame = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
	const auto colourCapture = engine::render::TakeSceneCapture(renderer, colourTicket);
	REQUIRE(colourCapture);
	REQUIRE(colourCapture->Status == render::SceneCaptureStatus::Ready);
	CHECK(colourCapture->Format == render::ResourceImageFormat::RGBA8_UNorm);

	REQUIRE(frame.Submitted);
	REQUIRE(frame.ComputeDispatches > 0);
	REQUIRE(frame.ParticlesDrawn > 0);
	const auto captured = render::test::CaptureResource(
		renderer, core::Name("composed-image"), 0, 64, 64, render::test::ImageFormat::Bgra8Unorm
	);
	const size_t centre = 32 * captured.RowStrideBytes + 32 * 4;
	const auto red = std::to_integer<uint8_t>(captured.Bytes[centre + 2]);
	const auto green = std::to_integer<uint8_t>(captured.Bytes[centre + 1]);
	const auto blue = std::to_integer<uint8_t>(captured.Bytes[centre]);
	INFO("particle centre RGB=" << unsigned(red) << ',' << unsigned(green) << ',' << unsigned(blue));
	CHECK(blue > 128);
	CHECK(red < 16);
	CHECK(blue > green + 64);
	const size_t ownedCentre = 32 * colourCapture->RowStride + 32 * 4;
	CHECK(colourCapture->Pixels[ownedCentre] == red);
	CHECK(colourCapture->Pixels[ownedCentre + 1] == green);
	CHECK(colourCapture->Pixels[ownedCentre + 2] == blue);
}

TEST_CASE("headless Vulkan particle pools grow to the host ceiling and release", "[render][gpu][.]") {
	using namespace engine;

	VideoSubsystem video;
	REQUIRE(video.Ready);
	render::Renderer renderer;
	INFO(SDL_GetError());
	REQUIRE(renderer.Initialise(nullptr));
	REQUIRE(renderer.IsHeadless());

	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(
		graph::Build(graph::DefaultPbrDocument(), pipeline, offender) == graph::PipelineDocumentStatus::Ok
	);
	const core::Name pipelineName("headless-particle-pool-test");
	REQUIRE(renderer.SetPipeline(pipelineName, pipeline));

	ecs::Store store("headless-particle-pool-world");
	effects::RegisterEffectClasses();
	effects::InstallParticles(store, 4, 8);
	store.ResourceMutable<effects::ParticleSystem>()->DeviceStepped = true;

	scene::PartDesc description;
	description.Simulated = false;
	const ecs::Entity part = scene::MakePart(store, description);
	REQUIRE(part != ecs::NULL_ENTITY);

	const auto addEmitter = [&store, part]() {
		const ecs::Entity emitter = store.CreateInstance(ecs::Classes::Find(core::Name("ParticleEmitter")));
		REQUIRE(emitter != ecs::NULL_ENTITY);
		REQUIRE(store.SetParent(emitter, part));
		auto *settings = store.GetMutable<effects::ParticleEmitter>(emitter);
		REQUIRE(settings != nullptr);
		// Three particles with a one-second lifetime need four slots. This makes
		// each claim land exactly on the pool's four-row growth boundary.
		settings->Rate = 3.0f;
		settings->Lifetime = core::NumberRange{1.0f, 1.0f};
		return emitter;
	};

	const render::SceneTarget target{64, 32};
	render::View view;
	view.Target = &target;
	view.Slot = 0;
	view.World = 93;
	view.WorldName = core::Name(store.Name());
	view.Pipeline = pipelineName;
	render::OverlayImage overlay;
	const std::array<render::View, 1> emptyViews{view};
	renderer.Render(emptyViews, overlay, nullptr, false);
	const render::GpuMemoryStatistics warm = renderer.MemoryStatistics();

	render::ParticleFrame particles;
	const auto renderParticles = [&]() {
		scene::ResolveAttachments(store);
		effects::RefreshEmitters(store);
		const effects::ParticleStatistics statistics = effects::StepParticles(store, 1.0f / 60.0f);
		render::CollectParticleBatches(store, particles);
		view.Particles = particles.Batches;
		view.ParticleRevision = particles.Revision;
		view.ParticleLayoutRevision = particles.LayoutRevision;
		view.ParticleResidentRevision = particles.ResidentRevision;
		view.ParticleDelta = 1.0f / 60.0f;
		view.ParticleBlocks = particles.BlockCount;
		view.ParticlePool = particles.Pool;
		const std::array<render::View, 1> views{view};
		return std::pair{statistics, renderer.Render(views, overlay, nullptr, false)};
	};

	addEmitter();
	const auto [initialStatistics, initialFrame] = renderParticles();
	const auto *system = store.Resource<effects::ParticleSystem>();
	REQUIRE(system != nullptr);
	CHECK(system->Capacity == 4);
	CHECK(system->Used == 4);
	CHECK(initialStatistics.EmittersRefused == 0);
	CHECK(initialFrame.ComputeDispatches > 0);
	CHECK(initialFrame.Particles == 4);
	const render::GpuMemoryStatistics initial = renderer.MemoryStatistics();
	CHECK(initial.BufferAllocations > warm.BufferAllocations);
	CHECK(initial.TransferBufferAllocations > warm.TransferBufferAllocations);

	addEmitter();
	const auto [grownStatistics, grownFrame] = renderParticles();
	system = store.Resource<effects::ParticleSystem>();
	REQUIRE(system != nullptr);
	CHECK(system->Capacity == 8);
	CHECK(system->MaximumCapacity == 8);
	CHECK(system->Used == 8);
	CHECK(grownStatistics.EmittersRefused == 0);
	CHECK(grownFrame.Particles == 8);
	const render::GpuMemoryStatistics grown = renderer.MemoryStatistics();
	CHECK(grown.BufferAllocations == initial.BufferAllocations + 1);
	CHECK(grown.TransferBufferAllocations == initial.TransferBufferAllocations + 1);
	CHECK(grown.BufferBytes == initial.BufferBytes + 4 * sizeof(effects::ParticleState));
	CHECK(grown.TransferBufferBytes == initial.TransferBufferBytes + 4 * sizeof(effects::ParticleState));

	addEmitter();
	const auto [fullStatistics, fullFrame] = renderParticles();
	system = store.Resource<effects::ParticleSystem>();
	REQUIRE(system != nullptr);
	CHECK(system->Capacity == 8);
	CHECK(system->Used == 8);
	CHECK(system->Blocks.size() == 2);
	CHECK(fullStatistics.EmittersRefused == 1);
	CHECK(fullStatistics.EmitterClaimAttempts == 1);
	CHECK(fullFrame.Particles == 8);
	const render::GpuMemoryStatistics full = renderer.MemoryStatistics();
	CHECK(full.BufferAllocations == grown.BufferAllocations);
	CHECK(full.TransferBufferAllocations == grown.TransferBufferAllocations);
	CHECK(full.BufferBytes == grown.BufferBytes);
	CHECK(full.TransferBufferBytes == grown.TransferBufferBytes);

	renderer.ForgetWorld(view.World, view.WorldName);
	const render::GpuMemoryStatistics released = renderer.MemoryStatistics();
	CHECK(released.Buffers == warm.Buffers);
	CHECK(released.TransferBuffers == warm.TransferBuffers);
	CHECK(released.BufferBytes == warm.BufferBytes);
	CHECK(released.TransferBufferBytes == warm.TransferBufferBytes);

	renderer.Shutdown();
	CHECK(renderer.MemoryStatistics().LiveBytes == 0);
}

TEST_CASE(
	"client particle pools sharing authored images remain independent", "[render][gpu][particle-source][.]"
) {
	using namespace engine;
	const bool genericField = GENERATE(false, true);
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(
		graph::Build(graph::DefaultPbrDocument(), pipeline, offender) == graph::PipelineDocumentStatus::Ok
	);
	const core::Name pipelineName("replica-particle-source");
	REQUIRE(fixture.Render.SetPipeline(pipelineName, pipeline));
	const core::Name authoredWorld("replica-particle-authority");
	const core::Name texture(
		GENERATE("editable-image://particle-source", "imagegraph-instance://particle-source")
	);
	assets::TextureData image;
	image.Width = image.Height = 1;
	image.Format = assets::TextureFormat::RGBA8_LINEAR;
	image.Pixels = {std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255}};
	REQUIRE(fixture.Render.AddTexture(texture, image, authoredWorld));
	std::array<effects::EmitterBlock, 3> blocks;
	std::array<effects::EmitterSpawnState, 3> spawn;
	std::array<effects::EmitterRuntime, 3> runtime;
	std::array<render::ParticleBatch, 3> batches;
	std::array<render::View, 3> views;
	const render::SceneTarget target{64, 64};
	for (size_t index = 0; index < views.size(); ++index) {
		auto &block = blocks[index];
		block.Frame.Position = {0, 0, -4};
		block.Capacity = block.ParticleLimit = 1;
		for (size_t curve = 0; curve < effects::CURVE_SAMPLES; ++curve) {
			block.Curves.Size[curve] = 2;
			block.Curves.Alpha[curve] = 1;
			block.Curves.Colour[curve] = index == 2 ? 0x0000FF00u : 0x00FFFFFFu;
		}
		spawn[index].Speed = core::NumberRange{0};
		spawn[index].Lifetime = core::NumberRange{10};
		runtime[index].Requested = 1;
		auto &batch = batches[index];
		batch.Block = &block;
		batch.Spawn = &spawn[index];
		batch.Runtime = &runtime[index];
		batch.Texture = texture;
		batch.LightEmission = 1;
		batch.LightInfluence = 0;
		auto &view = views[index];
		view.Target = &target;
		view.Slot = index;
		view.World = 790;
		view.WorldName = authoredWorld;
		view.Pipeline = pipelineName;
		view.ParticleWorld = 791 + index;
		view.ParticleWorldName = core::Name(
			index == 0	 ? "replica-particle-ada"
			: index == 1 ? "replica-particle-grace"
						 : "replica-particle-sam"
		);
		batch.SourceWorld = view.ParticleWorldName;
		if (index != 2) {
			image.Pixels =
				index == 0
					? std::vector<std::byte>{std::byte{255}, std::byte{0}, std::byte{0}, std::byte{255}}
					: std::vector<std::byte>{std::byte{0}, std::byte{0}, std::byte{255}, std::byte{255}};
			REQUIRE(fixture.Render.AddTexture(texture, image, batch.SourceWorld));
		}
		view.Particles = std::span(&batch, 1);
		view.ParticleBlocks = view.ParticlePool = 1;
		view.ParticleRevision = view.ParticleLayoutRevision = view.ParticleResidentRevision = 1;
		view.ParticleDelta = 1.0f / 60;
		if (genericField) {
			view.Particles = {};
			view.GpuParticles.emplace();
			auto &field = view.GpuParticles->Field;
			field.RequestedCount = 262144;
			field.Layers = static_cast<uint8_t>(scene::GpuParticleLayer::First);
			field.VelocityResponse = 0;
			field.Styles[0].Colour = index == 0	  ? core::Color3{1, 0, 0}
									 : index == 1 ? core::Color3{0, 0, 1}
												  : core::Color3{0, 1, 0};
			field.Styles[0].Alpha = .8f;
			field.Styles[0].Size = .4f;
			field.SpawnSamples.push_back({{0, 0, -4}, 15, {}, 0});
			view.Lighting.Ambient = {1, 1, 1};
			view.OverrideLighting = true;
		}
	}
	render::OverlayImage overlay;
	const auto frame = fixture.Render.Render(views, overlay, nullptr, false);
	REQUIRE(frame.Submitted);
	CHECK(frame.ComputeDispatches >= 3);
	if (genericField) CHECK(fixture.Render.MemoryStatistics().BufferBytes >= 3ull * 262144 * 32);
	for (size_t index = 0; index < views.size(); ++index) {
		// Compare each view before its frame composition, which shares one image.
		const auto captured = render::test::CapturePresentationResource(
			fixture.Render, core::Name("tonemapped"), index, 64, 64
		);
		const size_t centre = 32 * captured.RowStrideBytes + 32 * 4;
		const int red = std::to_integer<uint8_t>(captured.Bytes[centre]);
		const int blue = std::to_integer<uint8_t>(captured.Bytes[centre + 2]);
		const int green = std::to_integer<uint8_t>(captured.Bytes[centre + 1]);
		INFO("client=" << index << " red=" << red << " blue=" << blue);
		CHECK(
			(index == 0	  ? red > blue + 64
			 : index == 1 ? blue > red + 64
						  : green > red + 64 && green > blue + 64)
		);
	}
}

TEST_CASE(
	"compact particle emission preserves bursts, retirement, regrouping and recycled blocks",
	"[render][gpu][particle-emission][.]"
) {
	using namespace engine;
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(
		graph::Build(graph::DefaultPbrDocument(), pipeline, offender) == graph::PipelineDocumentStatus::Ok
	);
	const core::Name pipelineName("compact-particle-emission");
	REQUIRE(fixture.Render.SetPipeline(pipelineName, pipeline));
	std::array<effects::EmitterBlock, 2> blocks;
	std::array<effects::EmitterSpawnState, 2> spawns;
	std::array<effects::EmitterRuntime, 2> runtimes;
	std::array<render::ParticleBatch, 2> batches;
	for (uint32_t index = 0; index < blocks.size(); ++index) {
		auto &block = blocks[index];
		block.Frame.Position = {index == 0 ? -1.0f : 1.0f, 0, -4};
		block.First = index == 0 ? 13 : 173;
		block.Capacity = block.ParticleLimit = 101;
		block.Generation = 1;
		for (size_t curve = 0; curve < effects::CURVE_SAMPLES; ++curve) {
			block.Curves.Size[curve] = 1;
			block.Curves.Alpha[curve] = 1;
			block.Curves.Colour[curve] = index == 0 ? 0x000000FFu : 0x00FF0000u;
		}
		spawns[index].Speed = core::NumberRange{0};
		spawns[index].Lifetime = core::NumberRange{index == 0 ? 2.0f : .2f};
		runtimes[index].ContinuousRate = index == 0 ? 20 : 0;
		runtimes[index].Requested = index == 0 ? 0 : 1;
		auto &batch = batches[index];
		batch.Block = &block;
		batch.Spawn = &spawns[index];
		batch.Runtime = &runtimes[index];
		batch.Index = index == 0 ? 3 : 9;
		batch.LightEmission = 1;
		batch.LightInfluence = 0;
	}
	const render::SceneTarget target{96, 64};
	render::View view;
	view.Target = &target;
	view.World = 815;
	view.WorldName = core::Name("compact-particle-emission-world");
	view.Pipeline = pipelineName;
	view.Particles = batches;
	view.ParticleBlocks = 10;
	view.ParticlePool = 274;
	view.ParticleRevision = view.ParticleLayoutRevision = view.ParticleResidentRevision = 1;
	view.ParticleDelta = .05f;
	render::OverlayImage overlay;
	render::RenderCounterReader work(fixture.Render);
	const auto renderFrame = [&] {
		const auto frame = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(frame.Submitted);
		CHECK(frame.Particles == (view.Particles.empty() ? 0 : 202));
		return render::test::CapturePresentationResource(fixture.Render, core::Name("tonemapped"), 0, 96, 64);
	};
	const auto colourPixels = [](const render::test::CapturedImage &image, size_t channel) {
		uint32_t found = 0;
		for (uint32_t y = 0; y < image.Height; ++y) {
			for (uint32_t x = 0; x < image.Width; ++x) {
				const size_t at = y * image.RowStrideBytes + x * 4;
				const int sampled = std::to_integer<uint8_t>(image.Bytes[at + channel]);
				const int other = std::max(
					std::to_integer<uint8_t>(image.Bytes[at + (channel + 1) % 3]),
					std::to_integer<uint8_t>(image.Bytes[at + (channel + 2) % 3])
				);
				if (sampled > other + 64) ++found;
			}
		}
		return found;
	};
	const auto emittedBefore = work[render::RenderCounter::ParticlesEmissionDispatchLanes];
	const auto integratedBefore = work[render::RenderCounter::ParticlesIntegrationDispatchLanes];
	const auto uploadedBefore = work[render::RenderCounter::ParticlesEmitWorkUploadBytes];
	const auto initial = renderFrame();
	CHECK(colourPixels(initial, 0) > 0);
	CHECK(colourPixels(initial, 2) > 0);
	CHECK(work[render::RenderCounter::ParticlesEmissionDispatchLanes] - emittedBefore == 64);
	CHECK(work[render::RenderCounter::ParticlesIntegrationDispatchLanes] - integratedBefore == 256);
	CHECK(work[render::RenderCounter::ParticlesEmitWorkUploadBytes] - uploadedBefore == 16);

	// The burst expires while the unmodified continuous emitter keeps advancing.
	const auto warmUploads = work[render::RenderCounter::ParticlesEmitWorkUploadBytes];
	view.ParticleDelta = .25f;
	++view.ParticleRevision;
	const auto retired = renderFrame();
	CHECK(colourPixels(retired, 0) > 0);
	CHECK(colourPixels(retired, 2) == 0);
	CHECK(work[render::RenderCounter::ParticlesEmitWorkUploadBytes] == warmUploads);

	// A monotonic burst request changes parameters without changing work layout.
	runtimes[1].Requested = 2;
	++blocks[1].Revision;
	++view.ParticleRevision;
	++view.ParticleResidentRevision;
	view.ParticleDelta = .05f;
	const auto secondBurst = renderFrame();
	CHECK(colourPixels(secondBurst, 0) > 0);
	CHECK(colourPixels(secondBurst, 2) > 0);
	CHECK(work[render::RenderCounter::ParticlesEmitWorkUploadBytes] == warmUploads);

	// Recycling a block and regrouping its material must keep the new emission
	// row tied to its absolute state range, including holes in the block table.
	++blocks[1].Generation;
	++blocks[1].Revision;
	++blocks[1].CurveRevision;
	std::fill(std::begin(blocks[1].Curves.Colour), std::end(blocks[1].Curves.Colour), 0x0000FF00u);
	runtimes[1].Requested = 1;
	batches[1].Additive = true;
	++view.ParticleRevision;
	++view.ParticleResidentRevision;
	++view.ParticleLayoutRevision;
	const auto recycled = renderFrame();
	CHECK(colourPixels(recycled, 0) > 0);
	CHECK(colourPixels(recycled, 1) > 0);
	CHECK(colourPixels(recycled, 2) == 0);
	CHECK(work[render::RenderCounter::ParticlesEmitWorkUploadBytes] - warmUploads == 16);

	view.Particles = {};
	++view.ParticleRevision;
	++view.ParticleLayoutRevision;
	renderFrame();
	view.Particles = batches;
	++blocks[1].Generation;
	++blocks[1].Revision;
	++view.ParticleRevision;
	++view.ParticleResidentRevision;
	++view.ParticleLayoutRevision;
	const auto rebound = renderFrame();
	CHECK(colourPixels(rebound, 0) > 0);
	CHECK(colourPixels(rebound, 1) > 0);
	fixture.Render.Shutdown();
	CHECK(fixture.Render.MemoryStatistics().LiveBytes == 0);
}

TEST_CASE(
	"particle emission admits only blocks whose device tables were staged",
	"[render][gpu][particle-emission][.]"
) {
	using namespace engine;
	constexpr uint32_t EMITTERS = 2100;
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(
		graph::Build(graph::DefaultPbrDocument(), pipeline, offender) == graph::PipelineDocumentStatus::Ok
	);
	const core::Name pipelineName("budgeted-particle-emission");
	REQUIRE(fixture.Render.SetPipeline(pipelineName, pipeline));
	std::vector<effects::EmitterBlock> blocks(EMITTERS);
	std::vector<effects::EmitterSpawnState> spawns(EMITTERS);
	std::vector<effects::EmitterRuntime> runtimes(EMITTERS);
	std::vector<render::ParticleBatch> batches(EMITTERS);
	for (uint32_t index = 0; index < EMITTERS; ++index) {
		auto &block = blocks[index];
		block.Frame.Position = {0, 0, -4};
		block.First = index;
		block.Capacity = block.ParticleLimit = 1;
		block.Generation = 1;
		for (size_t curve = 0; curve < effects::CURVE_SAMPLES; ++curve) {
			block.Curves.Size[curve] = index == EMITTERS - 1 ? 1 : 0;
			block.Curves.Alpha[curve] = 1;
			block.Curves.Colour[curve] = 0x00FF0000u;
		}
		spawns[index].Speed = core::NumberRange{0};
		spawns[index].Lifetime = core::NumberRange{10};
		runtimes[index].Requested = 1;
		auto &batch = batches[index];
		batch.Block = &block;
		batch.Spawn = &spawns[index];
		batch.Runtime = &runtimes[index];
		batch.Index = index;
		batch.LightEmission = 1;
		batch.LightInfluence = 0;
	}
	const render::SceneTarget target{64, 64};
	render::View view;
	view.Target = &target;
	view.World = 816;
	view.WorldName = core::Name("budgeted-particle-emission-world");
	view.Pipeline = pipelineName;
	view.Particles = batches;
	view.ParticleBlocks = view.ParticlePool = EMITTERS;
	view.ParticleRevision = view.ParticleLayoutRevision = view.ParticleResidentRevision = 1;
	view.ParticleDelta = 1.0f / 60;
	render::OverlayImage overlay;
	render::RenderCounterReader work(fixture.Render);
	const auto emittedBefore = work[render::RenderCounter::ParticlesEmissionDispatchLanes];
	const auto uploadedBefore = work[render::RenderCounter::ParticlesEmitWorkUploadBytes];
	const auto first = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(first.Submitted);
	CHECK(first.Particles == 2048);
	CHECK(work[render::RenderCounter::ParticlesEmissionDispatchLanes] - emittedBefore == 2048);
	CHECK(work[render::RenderCounter::ParticlesEmitWorkUploadBytes] - uploadedBefore == 2048 * 8);
	const auto incomplete =
		render::test::CapturePresentationResource(fixture.Render, core::Name("tonemapped"), 0, 64, 64);
	const size_t centre = 32 * incomplete.RowStrideBytes + 32 * 4;
	CHECK(
		std::to_integer<uint8_t>(incomplete.Bytes[centre + 2]) <=
		std::to_integer<uint8_t>(incomplete.Bytes[centre]) + 64
	);
	const auto emittedWarm = work[render::RenderCounter::ParticlesEmissionDispatchLanes];
	const auto uploadedWarm = work[render::RenderCounter::ParticlesEmitWorkUploadBytes];
	++view.ParticleRevision;
	const auto second = fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false);
	REQUIRE(second.Submitted);
	CHECK(second.Particles == EMITTERS);
	CHECK(work[render::RenderCounter::ParticlesEmissionDispatchLanes] - emittedWarm == 2112);
	CHECK(work[render::RenderCounter::ParticlesEmitWorkUploadBytes] - uploadedWarm == EMITTERS * 8);
	const auto admitted =
		render::test::CapturePresentationResource(fixture.Render, core::Name("tonemapped"), 0, 64, 64);
	CHECK(
		std::to_integer<uint8_t>(admitted.Bytes[centre + 2]) >
		std::to_integer<uint8_t>(admitted.Bytes[centre]) + 64
	);
}

TEST_CASE("retained spatial depth tracks the scene image", "[render][gpu][spatial-depth][slow][.]") {
	using namespace engine;
	const int scenario = GENERATE(0, 1, 2, 3, 4, 5, 6, 7, 8, 9);
	const bool emptyInterface = scenario == 1;
	const bool missingScreenHook = scenario == 2;
	const bool preparationFailure = scenario == 7 || scenario == 8;
	const bool unusedScreen = scenario == 8;
	const bool screenOnly = scenario == 3 || preparationFailure;
	const bool unprovenNoGui = scenario == 9;
	const bool noGui = scenario == 4 || unprovenNoGui;
	const bool unexpectedScreen = scenario == 5;
	const bool unexpectedSpatial = scenario == 6;
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	graph::RenderGraph pipeline;
	core::Name offender;
	const auto base = graph::FlatDocument(graph::DefaultPbrDocument());
	graph::PipelineDocument document;
	bool output = false;
	for (auto edit : base.Edits()) {
		if (edit.Kind == graph::EditKind::AddNode) output = edit.Name == core::Name("output-image");
		if ((unusedScreen || unprovenNoGui) && output && edit.Kind == graph::EditKind::Reads &&
			edit.Target == core::Name("composed-image"))
			edit.Target = core::Name(unusedScreen ? "scene-image" : "albedo");
		document.Record(edit);
	}
	REQUIRE(graph::Build(document, pipeline, offender) == graph::PipelineDocumentStatus::Ok);
	const core::Name pipelineName("spatial-depth-integration");
	REQUIRE(fixture.Render.SetPipeline(pipelineName, pipeline));
	ecs::Store world("spatial-depth-integration");
	gui::RegisterGuiClasses();
	auto collector = world.CreateInstance(gui::GuiClass("SurfaceGui"), "Sign");
	gui::SpatialCanvas canvas;
	canvas.Size = {64, 64};
	canvas.Interactive = true;
	canvas.Origin = {-1, 1, -5};
	canvas.AxisX = {2, 0, 0};
	canvas.AxisY = {0, -2, 0};
	canvas.Normal = {0, 0, 1};
	if (!screenOnly && !noGui) world.Set(collector, canvas);
	gui::DrawCommand picture;
	picture.Kind = gui::DrawKind::Rectangle;
	picture.Bounds = {{0, 0}, {64, 64}};
	picture.Clip = picture.Bounds;
	picture.Collector = collector;
	picture.Spatial = true;
	if (screenOnly) {
		picture.Collector = ecs::NULL_ENTITY;
		picture.Spatial = false;
	}
	gui::DrawList list;
	if (!emptyInterface && !noGui) list.Commands.push_back(picture);
	if (missingScreenHook || unexpectedScreen) {
		auto screenPicture = picture;
		screenPicture.Collector = ecs::NULL_ENTITY;
		screenPicture.Spatial = false;
		list.Commands.push_back(screenPicture);
	}
	render::InterfacePass interface;
	render::WorldViewInterface missingScreen(&interface, nullptr);
	struct FailedPrepare : render::FrameOverlayHook {
		bool Prepare(void *) override {
			return false;
		}
		render::OverlayRecordStatus PreparationStatus() const override {
			return render::OverlayRecordStatus::Failed;
		}
		render::OverlayRecordStatus LayerAvailability(render::OverlayLayer) const override {
			return render::OverlayRecordStatus::Complete;
		}
		render::OverlayLayerContent LayerContent(render::OverlayLayer layer) const override {
			return layer == render::OverlayLayer::Screen ? render::OverlayLayerContent::Present
														 : render::OverlayLayerContent::Empty;
		}
		void Record(void *, void *) override {}
	} failedPrepare;
	render::FrameOverlayHook *hook =
		missingScreenHook ? static_cast<render::FrameOverlayHook *>(&missingScreen) : &interface;
	if (noGui) hook = nullptr;
	if (preparationFailure) hook = &failedPrepare;
	const auto backend = fixture.Render.Backend();
	REQUIRE(interface.Initialise(backend.Device, backend.ColourFormat));
	interface.Submit(list, {64, 64}, {64, 64}, world);
	scene::DrawInstance obstacle;
	obstacle.Frame.Position = {0, 0, -2};
	obstacle.HalfExtent = {1, 1, .5f};
	obstacle.Source = 1;
	const std::array instances{obstacle};
	const render::SceneTarget target{64, 64};
	render::View view;
	view.Target = &target;
	view.Slot = 0;
	view.World = 7;
	view.WorldName = core::Name("spatial-depth-world");
	view.SpatialStoreIdentity = world.Identity();
	view.SpatialSnapshotSequence = 42;
	view.SnapshotLayersKnown = true;
	view.SnapshotScreenCommands = missingScreenHook || screenOnly;
	view.SnapshotSpatialCommands = !emptyInterface && !screenOnly && !noGui && !unexpectedSpatial;
	view.CaptureSpatialDepth = true;
	view.Pipeline = pipelineName;
	view.Instances = instances;
	render::OverlayImage overlay;
	if (scenario == 3) {
		auto warm = view;
		warm.SpatialSnapshotSequence = 0;
		warm.CaptureSpatialDepth = false;
		REQUIRE(fixture.Render.Render(std::span(&warm, 1), overlay, hook, false).Submitted);
		REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(backend.Device)));
		fixture.Render.PumpCompute();
		view.Damage = {};
		view.Damage.GameInterface = true;
	}
	if (emptyInterface) {
		gui::DrawList prior;
		gui::DrawCommand screenPicture = picture;
		screenPicture.Collector = ecs::NULL_ENTITY;
		screenPicture.Spatial = false;
		prior.Commands.push_back(screenPicture);
		gui::DrawOperation begin;
		begin.Kind = gui::DrawOperationKind::BeginGroup;
		begin.Bounds = begin.Clip = picture.Bounds;
		begin.Transparency = 0.5f;
		gui::DrawOperation end;
		end.Kind = gui::DrawOperationKind::EndGroup;
		end.Command = 1;
		prior.Operations = {begin, end};
		interface.Submit(prior, {64, 64}, {64, 64}, world);
		view.SpatialSnapshotSequence = 41;
		view.SnapshotScreenCommands = true;
		view.SnapshotSpatialCommands = false;
		REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, &interface, false).Submitted);
		REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(backend.Device)));
		fixture.Render.PumpCompute();
		const auto before = render::test::CapturePresentationResource(
			fixture.Render, core::Name("interface-image"), 0, 64, 64
		);
		CHECK(std::to_integer<uint8_t>(before.Bytes[32 * before.RowStrideBytes + 32 * 4 + 3]) > 0);
		interface.Submit(list, {64, 64}, {64, 64}, world);
		view.SpatialSnapshotSequence = 42;
		view.SnapshotScreenCommands = false;
	}
	const auto submitted = fixture.Render.Render(std::span(&view, 1), overlay, hook, false);
	REQUIRE(submitted.Submitted);
	auto *device = static_cast<SDL_GPUDevice *>(backend.Device);
	REQUIRE(SDL_WaitForGPUIdle(device));
	fixture.Render.PumpCompute();
	const auto displayed = fixture.Render.SceneFrameResult(0);
	const auto key = displayed.SpatialDepth;
	INFO("displayed snapshot status: " << int(displayed.SpatialSnapshot));
	if (unusedScreen || unprovenNoGui) {
		REQUIRE(displayed.SpatialSnapshot == render::SpatialSnapshotStatus::Unsupported);
		return;
	}
	if (missingScreenHook || unexpectedScreen || unexpectedSpatial || preparationFailure) {
		REQUIRE(displayed.SpatialSnapshot == render::SpatialSnapshotStatus::Unavailable);
		return;
	}
	REQUIRE(displayed.SpatialSnapshot == render::SpatialSnapshotStatus::Ready);
	if (emptyInterface) {
		const auto after = render::test::CapturePresentationResource(
			fixture.Render, core::Name("interface-image"), 0, 64, 64
		);
		CHECK(std::to_integer<uint8_t>(after.Bytes[32 * after.RowStrideBytes + 32 * 4 + 3]) == 0);
	}
	REQUIRE(key.Frame != 0);
	CHECK(key.World == world.Identity());
	CHECK(displayed.SpatialSnapshotSequence == 42);
	REQUIRE(render::SpatialDepthStatus(fixture.Render, key) == render::SpatialDepthFrameStatus::Ready);
	const auto info = render::SpatialDepthInfo(fixture.Render, key);
	REQUIRE(info.has_value());
	REQUIRE(displayed.SpatialDepthProjection.has_value());
	CHECK(displayed.SpatialDepthProjection->Key == info->Key);
	CHECK(displayed.SpatialDepthProjection->SnapshotSequence == info->SnapshotSequence);
	CHECK(displayed.SpatialDepthProjection->Width == info->Width);
	CHECK(displayed.SpatialDepthProjection->Height == info->Height);
	CHECK(displayed.SpatialDepthProjection->ViewProjection == info->ViewProjection);
	CHECK(displayed.SpatialDepthProjection->CameraFrame.Position == info->CameraFrame.Position);
	CHECK(displayed.SpatialDepthProjection->CameraFrame.Rotation() == info->CameraFrame.Rotation());
	CHECK(displayed.SpatialDepthProjection->GeometryFrame.Position == info->GeometryFrame.Position);
	CHECK(displayed.SpatialDepthProjection->GeometryFrame.Rotation() == info->GeometryFrame.Rotation());
	CHECK(info->Key == key);
	CHECK(info->SnapshotSequence == 42);
	CHECK(info->Width == 64);
	CHECK(info->Height == 64);
	CHECK(render::QueueSpatialDepth(fixture.Render, key, 64, 0) == 0);
	const auto token = render::QueueSpatialDepth(fixture.Render, key, 32, 32);
	REQUIRE(token != 0);
	auto sample = render::TakeSpatialDepth(fixture.Render, key, token);
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (sample.Status == render::SpatialDepthReadbackStatus::Pending &&
		   std::chrono::steady_clock::now() < deadline) {
		SDL_Delay(1);
		sample = render::TakeSpatialDepth(fixture.Render, key, token);
	}
	REQUIRE(sample.Status == render::SpatialDepthReadbackStatus::Ready);
	CHECK(sample.Frame == key);
	CHECK(sample.Depth > 0.0f);
	CHECK(sample.Depth < 1.0f);
	gui::Screen screen;
	screen.Width = screen.Height = 64;
	gui::Pointer pointer;
	pointer.Position = {32, 32};
	render::SpatialPickRay ray;
	REQUIRE(render::MakeSpatialPickRay(screen, pointer, *info, ray));
	render::SpatialPickCandidate candidate;
	REQUIRE(render::ProjectSpatialCollector({collector, canvas}, *info, ray, false, candidate));
	CHECK(candidate.DeviceDepth > sample.Depth);
	render::SpatialPickSelection selection;
	CHECK_FALSE(render::ConsiderSpatialCandidate(selection, candidate, 1, sample.Depth));
	candidate.AlwaysOnTop = true;
	CHECK(render::ConsiderSpatialCandidate(selection, candidate, 1, sample.Depth));
}

// A screenshot is a view of its own ahead of the window's, and shows the same screen.
TEST_CASE("an earlier view of a batch shows the screen interface when asked", "[render][gpu]") {
	using namespace engine;
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(
		graph::Build(graph::DefaultPbrDocument(), pipeline, offender) == graph::PipelineDocumentStatus::Ok
	);
	const core::Name pipelineName("batch-interface-pipeline");
	REQUIRE(fixture.Render.SetPipeline(pipelineName, pipeline));
	ecs::Store world("batch-interface-world");
	gui::DrawCommand picture;
	picture.Kind = gui::DrawKind::Rectangle;
	picture.Bounds = {{0, 0}, {64, 64}};
	picture.Clip = picture.Bounds;
	picture.Tint = {1.0f, 0.0f, 0.0f};
	gui::DrawList list;
	list.Commands.push_back(picture);
	render::InterfacePass interface;
	const auto backend = fixture.Render.Backend();
	REQUIRE(interface.Initialise(backend.Device, backend.ColourFormat));
	interface.Submit(list, {64, 64}, {64, 64}, world);

	const bool asked = GENERATE(false, true);
	CAPTURE(asked);
	const render::SceneTarget target{64, 64};
	std::array<render::View, 2> views;
	for (size_t index = 0; index < views.size(); index++) {
		views[index].Target = &target;
		views[index].Slot = 1 - index;
		views[index].World = 7;
		views[index].WorldName = core::Name("batch-interface-world");
		views[index].Pipeline = pipelineName;
	}
	views[0].ScreenInterface = asked;
	render::OverlayImage overlay;
	REQUIRE(fixture.Render.Render(views, overlay, &interface, false).Submitted);
	REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(backend.Device)));
	fixture.Render.PumpCompute();
	const auto shows = [&](size_t slot) {
		const auto image = render::test::CaptureSlot(fixture.Render, slot, 64, 64);
		const std::byte *centre = &image.Bytes[32 * image.RowStrideBytes + 32 * 4];
		return centre[0] > std::byte{200} && centre[1] < std::byte{40} && centre[2] < std::byte{40};
	};
	CHECK(shows(1) == asked);
	CHECK(shows(0));
}

TEST_CASE("repainting only the host interface keeps the published scene texture", "[render][gpu]") {
	using namespace engine;
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(
		graph::Build(graph::DefaultPbrDocument(), pipeline, offender) == graph::PipelineDocumentStatus::Ok
	);
	const core::Name pipelineName("host-repaint-pipeline");
	REQUIRE(fixture.Render.SetPipeline(pipelineName, pipeline));
	const auto backend = fixture.Render.Backend();
	const render::SceneTarget target{64, 64};
	render::View view;
	view.Target = &target;
	view.World = 7;
	view.WorldName = core::Name("host-repaint-world");
	view.Pipeline = pipelineName;
	render::OverlayImage overlay;
	const auto draw = [&](render::PresentationDamage damage) {
		view.Damage = damage;
		REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
		REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(backend.Device)));
		fixture.Render.PumpCompute();
		return fixture.Render.SceneTexture();
	};

	// The host binds this handle, so a new one is another repaint of the host.
	void *const drawn = draw(render::View{}.Damage);
	REQUIRE(drawn != nullptr);
	for (int repaint = 0; repaint < 3; repaint++)
		CHECK(draw({.HostInterface = true}) == drawn);
	CHECK(draw({.Scene = true}) != drawn);
}

TEST_CASE("repaints of the host leave the last timed picture of a still world", "[render][gpu]") {
	using namespace engine;
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	if (!fixture.Render.Timed()) SKIP("this device has no GPU timestamps");
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(
		graph::Build(graph::DefaultPbrDocument(), pipeline, offender) == graph::PipelineDocumentStatus::Ok
	);
	const core::Name pipelineName("still-world-pipeline");
	REQUIRE(fixture.Render.SetPipeline(pipelineName, pipeline));
	const auto backend = fixture.Render.Backend();
	const render::SceneTarget target{64, 64};
	render::View view;
	view.Target = &target;
	view.World = 7;
	view.WorldName = core::Name("still-world");
	view.Pipeline = pipelineName;
	render::OverlayImage overlay;
	fixture.Render.SetProfiling(render::ProfilingTier::Full);
	core::GpuFrameGraph::SetEnabled(true);
	const auto read = [&](render::PresentationDamage damage, int frames) {
		// Device frames that closed, and how many of them drew a world.
		std::pair<uint32_t, uint32_t> closed{0, 0};
		for (int frame = 0; frame < frames; frame++) {
			view.Damage = damage;
			REQUIRE(fixture.Render.Render(std::span(&view, 1), overlay, nullptr, false).Submitted);
			REQUIRE(SDL_WaitForGPUIdle(static_cast<SDL_GPUDevice *>(backend.Device)));
			core::GpuFrameSample sample;
			core::GpuFrameGraph::Drain(sample);
			closed.first += sample.Frames;
			closed.second += std::ranges::count_if(sample.Spans, [](const core::FrameSpan &span) {
				return span.Name == "gpu tonemap" || span.Name == "gpu frame";
			});
		}
		return closed;
	};
	for (const bool precise : {true, false}) {
		INFO(precise);
		core::GpuFrameGraph::SetPrecise(precise);
		// Takes in what the frames before left on the device.
		(void)read({.Scene = true}, 5);
		(void)read({.HostInterface = true}, 1);
		// One picture in four, however many repaints lie between them.
		uint32_t pictures = 0;
		for (int picture = 0; picture < 8; picture++) {
			const auto drawn = read({.Scene = true}, 1), repainted = read({.HostInterface = true}, 5);
			CHECK(drawn.first == drawn.second);
			CHECK(repainted.first == repainted.second);
			pictures += drawn.second + repainted.second;
		}
		CHECK(pictures == 2);
	}
	core::GpuFrameGraph::SetPrecise(false);
	core::GpuFrameGraph::SetEnabled(false);
}

TEST_CASE("walls shadow a shadow-casting local light on particles", "[render][gpu][particle-light]") {
	using namespace engine;
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	auto &renderer = fixture.Render;
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(
		graph::Build(graph::DefaultPbrDocument(), pipeline, offender) == graph::PipelineDocumentStatus::Ok
	);
	const core::Name pipelineName("particle-local-shadow-pipeline");
	REQUIRE(renderer.SetPipeline(pipelineName, pipeline));

	// One white, fully light-influenced particle in front of the camera.
	effects::EmitterBlock block;
	block.Frame.Position = {0, 0, -4};
	block.Capacity = 1;
	block.ParticleLimit = 1;
	for (size_t index = 0; index < effects::CURVE_SAMPLES; index++) {
		block.Curves.Size[index] = 2;
		block.Curves.Alpha[index] = 1;
		block.Curves.Colour[index] = 0x00FFFFFFu;
	}
	effects::EmitterSpawnState spawn;
	spawn.Speed = core::NumberRange{0};
	spawn.Lifetime = core::NumberRange{10};
	effects::EmitterRuntime runtime;
	runtime.Requested = 1;
	render::ParticleBatch particle;
	particle.Block = &block;
	particle.Spawn = &spawn;
	particle.Runtime = &runtime;
	particle.LightEmission = 0;
	particle.LightInfluence = 1;
	const std::array particles{particle};

	// The lamp sits above the particle with a slab between them.
	scene::DrawInstance slab;
	slab.Frame.Position = {0, 2, -4};
	slab.HalfExtent = {3, 0.2f, 3};
	slab.Source = 1;
	const std::array instances{slab};
	render::SceneLight lamp;
	lamp.Position = {0, 4, -4};
	lamp.Range = 12;
	lamp.Colour = {60, 60, 60};

	const render::SceneTarget target{64, 64};
	render::View view;
	view.Target = &target;
	view.World = 798;
	view.WorldName = core::Name("particle-local-shadow-world");
	view.Pipeline = pipelineName;
	view.Instances = instances;
	view.Particles = particles;
	view.ParticleBlocks = 1;
	view.ParticlePool = 1;
	view.ParticleRevision = view.ParticleLayoutRevision = view.ParticleResidentRevision = 1;
	view.ParticleDelta = 1.0f / 60;
	view.OverrideLighting = true;
	view.Lighting.Ambient = {};
	view.Lighting.OutdoorAmbient = {};
	view.Lighting.Direct = {};
	view.Lights = std::span(&lamp, 1);
	render::OverlayImage overlay;
	const auto centreRed = [&](bool shadows) {
		lamp.Shadows = shadows;
		const auto frame = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(frame.ParticlesDrawn > 0);
		const auto captured = render::test::CaptureResource(
			renderer, core::Name("composed-image"), 0, 64, 64, render::test::ImageFormat::Bgra8Unorm
		);
		return std::to_integer<uint8_t>(captured.Bytes[32 * captured.RowStrideBytes + 32 * 4 + 2]);
	};
	const uint8_t lit = centreRed(false);
	const uint8_t shadowed = centreRed(true);
	INFO("unshadowed=" << unsigned(lit) << " shadowed=" << unsigned(shadowed));
	CHECK(lit > 64);
	CHECK(shadowed + 48 < lit);
}

TEST_CASE("a particle's content hook and grade change what it draws", "[render][gpu][particle-content]") {
	using namespace engine;
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	auto &renderer = fixture.Render;
	graph::RenderGraph pipeline;
	core::Name offender;
	REQUIRE(
		graph::Build(graph::DefaultPbrDocument(), pipeline, offender) == graph::PipelineDocumentStatus::Ok
	);
	const core::Name pipelineName("particle-content-pipeline");
	REQUIRE(renderer.SetPipeline(pipelineName, pipeline));

	// A hook that paints every fragment it sees blue, compiled as the library would.
	const auto assembled = render::AssembleShader(
		"blue", "vec4 Content(ContentInput i) { return vec4(0.0, 0.0, 1.0, i.Colour.a); }\n", {}
	);
	REQUIRE(assembled.Error.empty());
	render::ShaderCompiler compiler;
	std::vector<std::vector<uint32_t>> words;
	for (size_t index = 0; index < assembled.ContentPrograms.size(); ++index) {
		const auto compiled = compiler.Compile(
			assembled.ContentPrograms[index],
			render::IsContentCompute(index) ? render::ShaderStage::Compute : render::ShaderStage::Fragment,
			"blue"
		);
		INFO(compiled.Error);
		REQUIRE_FALSE(compiled.Failed);
		words.push_back(compiled.SpirV);
	}
	std::array<std::span<const uint32_t>, render::CONTENT_PROGRAM_COUNT> programs{};
	for (size_t index = 0; index < programs.size(); ++index)
		programs[index] = words[index];

	// One white unlit particle in front of the camera.
	effects::EmitterBlock block;
	block.Frame.Position = {0, 0, -4};
	block.Capacity = 1;
	block.ParticleLimit = 1;
	for (size_t index = 0; index < effects::CURVE_SAMPLES; index++) {
		block.Curves.Size[index] = 2;
		block.Curves.Alpha[index] = 1;
		block.Curves.Colour[index] = 0x00FFFFFFu;
	}
	effects::EmitterSpawnState spawn;
	spawn.Speed = core::NumberRange{0};
	spawn.Lifetime = core::NumberRange{10};
	effects::EmitterRuntime runtime;
	runtime.Requested = 1;
	render::ParticleBatch particle;
	particle.Block = &block;
	particle.Spawn = &spawn;
	particle.Runtime = &runtime;
	std::array particles{particle};

	const render::SceneTarget target{64, 64};
	render::View view;
	view.Target = &target;
	view.World = 799;
	view.WorldName = core::Name("particle-content-world");
	view.Pipeline = pipelineName;
	view.Particles = particles;
	view.ParticleBlocks = 1;
	view.ParticlePool = 1;
	view.ParticleRevision = view.ParticleLayoutRevision = view.ParticleResidentRevision = 1;
	view.ParticleDelta = 1.0f / 60;
	REQUIRE(renderer.AddContentShader(core::Name("blue"), programs));
	render::OverlayImage overlay;
	// Blue, green and red at the centre, from a BGRA capture.
	const auto centre = [&] {
		++view.ParticleRevision;
		++view.ParticleLayoutRevision;
		view.Particles = particles;
		const auto frame = renderer.Render(std::span(&view, 1), overlay, nullptr, false);
		REQUIRE(frame.ParticlesDrawn > 0);
		const auto captured = render::test::CaptureResource(
			renderer, core::Name("composed-image"), 0, 64, 64, render::test::ImageFormat::Bgra8Unorm
		);
		const size_t at = 32 * captured.RowStrideBytes + 32 * 4;
		return std::array<int, 3>{
			std::to_integer<int>(captured.Bytes[at]),
			std::to_integer<int>(captured.Bytes[at + 1]),
			std::to_integer<int>(captured.Bytes[at + 2])
		};
	};
	const auto plain = centre();
	INFO("plain " << plain[0] << " " << plain[1] << " " << plain[2]);
	CHECK(plain[2] > 128);

	particles[0].Shader = core::Name("blue");
	const auto hooked = centre();
	INFO("hooked " << hooked[0] << " " << hooked[1] << " " << hooked[2]);
	CHECK(hooked[0] > 128);
	CHECK(hooked[2] + 64 < plain[2]);

	// Night vision on the plain white particle reads green.
	particles[0].Shader = {};
	particles[0].Effect = scene::SurfaceEffect::NightVision;
	const auto graded = centre();
	INFO("graded " << graded[0] << " " << graded[1] << " " << graded[2]);
	CHECK(graded[1] > graded[0] + 40);
	CHECK(graded[1] > graded[2] + 40);
}
