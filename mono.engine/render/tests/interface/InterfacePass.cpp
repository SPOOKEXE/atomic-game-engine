#include "../RenderFixture.hpp"
#include "RendererState.hpp"
#include "SceneDepth.hpp"

#include <engine/assets/Texture.hpp>
#include <engine/core/Float16.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/InterfaceParticles.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/gui/ShapedText.hpp>
#include <engine/gui/Video.hpp>
#include <engine/render/capture/SceneTextures.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/render/pipeline/PipelineRecords.hpp>
#include <engine/render/resources/ShaderCompiler.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <utility>

TEST_SUITE_ID("engine.render.interfacepass")
TEST_DEPENDS("engine.render.fixtures")

TEST_CASE(
	"interface layer classification handles repeated and interleaved collectors", "[render][interface]"
) {
	using namespace engine;
	gui::RegisterGuiClasses();
	ecs::Store world("interface.layer-content");
	const auto spatial = world.CreateInstance(gui::GuiClass("SurfaceGui"), "spatial");
	const auto otherSpatial = world.CreateInstance(gui::GuiClass("SurfaceGui"), "other spatial");
	world.Set(spatial, gui::SpatialCanvas{});
	world.Set(otherSpatial, gui::SpatialCanvas{});
	const auto screen = world.CreateInstance(gui::GuiClass("ScreenGui"), "screen");
	gui::DrawCommand worldCommand;
	worldCommand.Collector = spatial;
	worldCommand.Spatial = true;
	gui::DrawCommand otherCommand = worldCommand;
	otherCommand.Collector = otherSpatial;
	gui::DrawCommand screenCommand;
	screenCommand.Collector = screen;
	gui::DrawList list;
	list.Commands = {worldCommand, worldCommand, screenCommand, screenCommand, otherCommand, worldCommand};
	render::InterfacePass pass;
	const auto submit = [&] { pass.Submit(list, {8, 8}, {8, 8}, world); };
	submit();
	CHECK(pass.LayerContent(render::OverlayLayer::Screen) == render::OverlayLayerContent::Present);
	CHECK(pass.LayerContent(render::OverlayLayer::Spatial) == render::OverlayLayerContent::Present);

	// A contradiction on the second command of a repeated collector must still fail.
	list.Commands[1].Spatial = false;
	submit();
	CHECK(pass.LayerContent(render::OverlayLayer::Screen) == render::OverlayLayerContent::Invalid);
	CHECK(pass.LayerContent(render::OverlayLayer::Spatial) == render::OverlayLayerContent::Invalid);

	list.Commands = {screenCommand, screenCommand};
	submit();
	CHECK(pass.LayerContent(render::OverlayLayer::Screen) == render::OverlayLayerContent::Present);
	CHECK(pass.LayerContent(render::OverlayLayer::Spatial) == render::OverlayLayerContent::Empty);
	list.Commands.clear();
	submit();
	CHECK(pass.LayerContent(render::OverlayLayer::Screen) == render::OverlayLayerContent::Empty);
	CHECK(pass.LayerContent(render::OverlayLayer::Spatial) == render::OverlayLayerContent::Empty);
}

TEST_CASE("checked world recording preserves legacy overrides", "[render][interface]") {
	using namespace engine;
	struct CustomPass : render::InterfacePass {
		bool ScreenRecorded = false;
		void Record(void *, void *) override {
			ScreenRecorded = true;
		}
		uint32_t RecordWorld(
			const render::WorldInterfaceCapture &capture, bool top, render::WorldColourTarget target
		) override {
			(void)InterfacePass::RecordWorld(capture, top, target);
			return 7;
		}
	} custom;
	uint32_t draws = 0;
	CHECK(
		custom.RecordWorldChecked({}, false, render::WorldColourTarget::Display, draws) ==
		render::OverlayRecordStatus::Unknown
	);
	CHECK(draws == 7);
	CHECK(custom.RecordChecked(nullptr, nullptr) == render::OverlayRecordStatus::Unknown);
	CHECK(custom.ScreenRecorded);

	render::InterfacePass empty;
	CHECK(empty.PreparationStatus() == render::OverlayRecordStatus::Unknown);
	CHECK_FALSE(empty.Prepare(nullptr));
	CHECK(empty.PreparationStatus() == render::OverlayRecordStatus::Failed);
	CHECK_FALSE(empty.PreparedEmpty());
	draws = 7;
	CHECK(
		empty.RecordWorldChecked({}, false, render::WorldColourTarget::Display, draws) ==
		render::OverlayRecordStatus::Complete
	);
	CHECK(draws == 0);
	CHECK(empty.RecordChecked(nullptr, nullptr) == render::OverlayRecordStatus::Failed);
}

namespace {
	using namespace engine;
	using namespace engine::render;

	// Record the actual interface backend into an owned attachment. Only one
	// pixel is downloaded; padded pitch still exercises SDL transfer layout.
	// A spatial draw with a `corner` goes into the 8 x 8 cell at that corner
	// of a larger attachment, as a capture in an atlas page does, and
	// `outside` reads the pixel halfway to the corner instead of the cell's
	// centre.
	std::array<float, 4> InterfacePixel(
		Renderer &renderer,
		InterfacePass &interface,
		SDL_GPUTextureFormat format,
		bool spatial,
		size_t expectedBatches = 1,
		uint32_t corner = 0,
		bool outside = false,
		float stand = 1
	) {
		constexpr uint32_t EXTENT = 8, PITCH_BYTES = 256;
		const uint32_t side = EXTENT + corner;
		auto *device = static_cast<SDL_GPUDevice *>(renderer.Backend().Device);
		const auto releaseTexture = [device](SDL_GPUTexture *texture) {
			gpu::ReleaseTexture(device, texture);
		};
		SDL_GPUTextureCreateInfo textureInfo{};
		textureInfo.type = SDL_GPU_TEXTURETYPE_2D;
		textureInfo.format = format;
		textureInfo.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		textureInfo.width = textureInfo.height = side;
		textureInfo.layer_count_or_depth = textureInfo.num_levels = 1;
		std::unique_ptr<SDL_GPUTexture, decltype(releaseTexture)> colour(
			gpu::CreateTexture(device, &textureInfo), releaseTexture
		);
		REQUIRE(colour != nullptr);
		std::unique_ptr<SDL_GPUTexture, decltype(releaseTexture)> depth(nullptr, releaseTexture);
		if (spatial) {
			textureInfo.format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
			textureInfo.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
			depth.reset(gpu::CreateTexture(device, &textureInfo));
			REQUIRE(depth != nullptr);
		}
		SDL_GPUTransferBufferCreateInfo transferInfo{};
		transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		transferInfo.size = side * PITCH_BYTES;
		const auto releaseTransfer = [device](SDL_GPUTransferBuffer *transfer) {
			gpu::ReleaseTransferBuffer(device, transfer);
		};
		std::unique_ptr<SDL_GPUTransferBuffer, decltype(releaseTransfer)> transfer(
			gpu::CreateTransferBuffer(device, &transferInfo), releaseTransfer
		);
		REQUIRE(transfer != nullptr);
		const auto cancelCommand = [](SDL_GPUCommandBuffer *command) { SDL_CancelGPUCommandBuffer(command); };
		std::unique_ptr<SDL_GPUCommandBuffer, decltype(cancelCommand)> command(
			SDL_AcquireGPUCommandBuffer(device), cancelCommand
		);
		REQUIRE(command != nullptr);
		REQUIRE(interface.Prepare(command.get()));
		SDL_GPUColorTargetInfo attachment{};
		attachment.texture = colour.get();
		attachment.load_op = SDL_GPU_LOADOP_CLEAR;
		attachment.store_op = SDL_GPU_STOREOP_STORE;
		SDL_GPUDepthStencilTargetInfo depthAttachment{};
		depthAttachment.texture = depth.get();
		depthAttachment.clear_depth = SceneDepth::EMPTY;
		depthAttachment.load_op = SDL_GPU_LOADOP_CLEAR;
		depthAttachment.store_op = SDL_GPU_STOREOP_DONT_CARE;
		depthAttachment.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
		depthAttachment.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
		auto *pass =
			SDL_BeginGPURenderPass(command.get(), &attachment, 1, spatial ? &depthAttachment : nullptr);
		REQUIRE(pass != nullptr);
		if (spatial) {
			core::CFrame camera;
			camera.Position = {0, 0, stand};
			const SDL_GPUViewport viewport{float(corner), float(corner), float(EXTENT), float(EXTENT), 0, 1};
			SDL_SetGPUViewport(pass, &viewport);
			CHECK(
				interface.RecordWorld(
					{command.get(), pass, glm::mat4(1), camera, {}, {}, EXTENT, EXTENT, corner, corner},
					true,
					WorldColourTarget::Hdr
				) == expectedBatches
			);
		} else {
			interface.Record(command.get(), pass);
			CHECK(interface.LastBatchCount() == expectedBatches);
		}
		SDL_EndGPURenderPass(pass);
		auto *copy = SDL_BeginGPUCopyPass(command.get());
		REQUIRE(copy != nullptr);
		SDL_GPUTextureRegion source{};
		source.texture = colour.get();
		source.w = source.h = side;
		source.d = 1;
		const uint32_t pixelBytes = spatial ? 8 : 4;
		SDL_GPUTextureTransferInfo destination{};
		destination.transfer_buffer = transfer.get();
		destination.pixels_per_row = PITCH_BYTES / pixelBytes;
		destination.rows_per_layer = side;
		SDL_DownloadFromGPUTexture(copy, &source, &destination);
		SDL_EndGPUCopyPass(copy);
		const auto releaseFence = [device](SDL_GPUFence *fence) { SDL_ReleaseGPUFence(device, fence); };
		std::unique_ptr<SDL_GPUFence, decltype(releaseFence)> fence(
			SDL_SubmitGPUCommandBufferAndAcquireFence(command.release()), releaseFence
		);
		REQUIRE(fence != nullptr);
		interface.CompleteFrame(true);
		SDL_GPUFence *const fences[] = {fence.get()};
		REQUIRE(SDL_WaitForGPUFences(device, true, fences, 1));
		const auto *mapped =
			static_cast<const std::byte *>(SDL_MapGPUTransferBuffer(device, transfer.get(), false));
		REQUIRE(mapped != nullptr);
		std::array<std::byte, 8> pixel{};
		const uint32_t at = outside ? corner / 2 : corner + EXTENT / 2;
		std::memcpy(pixel.data(), mapped + at * PITCH_BYTES + at * pixelBytes, pixelBytes);
		SDL_UnmapGPUTransferBuffer(device, transfer.get());
		std::array<float, 4> result{};
		for (size_t channel = 0; channel < result.size(); channel++) {
			if (spatial) {
				const auto low = std::to_integer<uint32_t>(pixel[channel * 2]);
				const auto high = std::to_integer<uint32_t>(pixel[channel * 2 + 1]);
				result[channel] = core::DecodeFloat16(static_cast<uint16_t>(low | high << 8));
			} else
				result[channel] = std::to_integer<uint8_t>(pixel[channel]) / 255.0f;
		}
		return result;
	}
}

TEST_CASE(
	"signs of several draws are placed, shown and left out as one, whatever changes between two pictures",
	"[render][gpu][interfacepass][.]"
) {
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	gui::RegisterGuiClasses();
	InterfacePass interface;
	REQUIRE(interface.Initialise(fixture.Render.Backend().Device, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT));
	ecs::Store world("interface.sign-runs");
	const auto hud = world.CreateInstance(gui::GuiClass("ScreenGui"), "Hud");
	const auto green = world.CreateInstance(gui::GuiClass("SurfaceGui"), "Green");
	const auto blue = world.CreateInstance(gui::GuiClass("SurfaceGui"), "Blue");
	// The picture is two metres wide and high. A sign stands with its middle at `middle`.
	const auto stand = [&](ecs::Entity sign, float middle, float width = 2.0f) {
		gui::SpatialCanvas canvas;
		canvas.Size = {8, 8};
		canvas.Origin = {middle - width * .5f, width * .5f, .5f};
		canvas.AxisX = {width, 0, 0};
		canvas.AxisY = {0, -width, 0};
		canvas.Normal = {0, 0, 1};
		canvas.LightInfluence = 0;
		canvas.AlwaysOnTop = true;
		world.Set(sign, canvas);
	};
	// A red board, and a smaller plate on it that is a draw of its own.
	gui::DrawList list;
	const auto paint = [&](ecs::Entity collector, const core::Color3 &plate) {
		gui::DrawCommand command;
		command.Kind = gui::DrawKind::Rectangle;
		command.Collector = collector;
		command.Spatial = collector != hud;
		command.Bounds = command.Clip = {{0, 0}, {8, 8}};
		command.Tint = {1, 0, 0};
		list.Commands.push_back(command);
		command.Bounds = command.Clip = {{3, 3}, {5, 5}};
		command.Tint = plate;
		command.Resample = gui::ResampleMode::Pixelated;
		list.Commands.push_back(command);
	};
	paint(hud, {1, 1, 1});
	paint(green, {0, 1, 0});
	paint(blue, {0, 0, 1});
	uint64_t signature = 1;
	const auto expect = [&](const char *when, size_t draws, const std::array<float, 3> &middle) {
		INFO(when);
		interface.Submit(list, {8, 8}, {8, 8}, world, signature);
		const auto seen =
			InterfacePixel(fixture.Render, interface, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, true, draws);
		for (size_t channel = 0; channel < middle.size(); ++channel)
			CHECK(std::abs(seen[channel] - middle[channel]) < .001f);
	};
	constexpr std::array<float, 3> RED{1, 0, 0}, GREEN{0, 1, 0}, BLUE{0, 0, 1}, NOTHING{0, 0, 0};

	stand(green, 0);
	stand(blue, 5);
	expect("one is out of the picture", 2, GREEN);
	stand(green, -5);
	stand(blue, 0);
	expect("only the canvases changed", 2, BLUE);
	world.Remove<gui::SpatialCanvas>(green);
	expect("the first is no sign any more", 2, BLUE);
	stand(green, 0);
	stand(blue, 5);
	expect("and is one again, behind the other in the store", 2, GREEN);
	stand(green, 1.4f);
	expect("its plate is past the edge and its board is not", 1, NOTHING);
	stand(green, 0, .3f);
	expect("its board is seen and its plate is under a pixel", 1, RED);
	stand(green, 0, .02f);
	expect("all of it is under a pixel", 0, NOTHING);

	// A frame that keeps its list tells only where the signs are. The eye behind a mouth or a mirror
	// asks the same pass: what it sees is one number while the signs stand, and another when one moves.
	const auto show = [&](size_t draws, const std::array<float, 3> &middle) {
		const auto seen =
			InterfacePixel(fixture.Render, interface, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, true, draws);
		for (size_t channel = 0; channel < middle.size(); ++channel)
			CHECK(std::abs(seen[channel] - middle[channel]) < .001f);
	};
	InterfaceSight mouth{.ViewProjection = glm::mat4(1), .Camera = {}, .Height = 8};
	mouth.Camera.Position = {0, 0, 1};
	stand(green, 5);
	stand(blue, 0);
	CHECK(interface.PlaceCanvases(world));
	show(2, BLUE);
	const auto first = interface.WorldContent(&mouth);
	for (int still = 0; still < 4; ++still) {
		CHECK_FALSE(interface.PlaceCanvases(world));
		show(2, BLUE);
		CHECK(interface.WorldContent(&mouth) == first);
	}
	stand(blue, .1f);
	CHECK(interface.PlaceCanvases(world));
	CHECK(interface.WorldContent(&mouth) != first);
	stand(green, 0);
	stand(blue, 5);
	CHECK(interface.PlaceCanvases(world));
	show(2, GREEN);

	// Shown at a quarter in the corner of its canvas, it leaves the middle to the other one.
	stand(green, 0);
	stand(blue, 0);
	std::ranges::rotate(list.Commands, list.Commands.begin() + 4);
	list.Transforms = {{blue, {0, 0}, {1, 1}}, {hud, {0, 0}, {1, 1}}, {green, {0, 0}, {.25f, .25f}}};
	signature = 2;
	expect("painted in another order, with a transform", 4, BLUE);
	list.Transforms = {{green, {0, 0}, {1, 1}}};
	signature = 3;
	expect("and with only one that has a transform", 4, GREEN);
}

TEST_CASE(
	"the interface pass samples images in the target's colour space and draws retained ranges in order",
	"[render][gpu][interfacepass][.]"
) {
	// One device for every check; each check builds its own InterfacePass.
	render::test::FixtureDevice fixture;
	fixture.Initialise();

	// An orange 1 x 1 image through each pairing of source encoding and target. Screen targets
	// keep the authored bytes (the sRGB target relies on hardware encoding); a spatial HDR target
	// keeps the sampled linear value.
	struct Sampling {
		const char *Label;
		assets::TextureFormat Source;
		SDL_GPUTextureFormat Target;
		bool Spatial;
	};
	const std::array<Sampling, 4> samplings{{
		{"sRGB image into UNORM screen",
		 assets::TextureFormat::RGBA8,
		 SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
		 false},
		{"linear image into UNORM screen",
		 assets::TextureFormat::RGBA8_LINEAR,
		 SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
		 false},
		{"sRGB image into sRGB screen",
		 assets::TextureFormat::RGBA8,
		 SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB,
		 false},
		{"sRGB spatial image into HDR",
		 assets::TextureFormat::RGBA8,
		 SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT,
		 true},
	}};
	const core::Name owner("interface.colour-owner"), other("interface.other-owner");
	gui::RegisterGuiClasses();
	for (size_t index = 0; index < samplings.size(); index++) {
		const Sampling &sampling = samplings[index];
		INFO(sampling.Label);
		const core::Name name("interface.orange." + std::to_string(index));
		assets::TextureData image;
		image.Width = image.Height = 1;
		image.Format = sampling.Source;
		image.Pixels = {std::byte{255}, std::byte{64}, std::byte{0}, std::byte{255}};
		REQUIRE(fixture.Render.AddTexture(name, image, owner));
		CHECK(
			fixture.Render.TextureSamplesSRGB(name, owner) ==
			(sampling.Source == assets::TextureFormat::RGBA8)
		);
		// Another owner neither sees the texture nor its encoding.
		CHECK_FALSE(fixture.Render.TextureSamplesSRGB(name, other));
		CHECK(fixture.Render.TextureHandle(name, other) == nullptr);

		InterfacePass interface;
		REQUIRE(
			interface.Initialise(fixture.Render.Backend().Device, static_cast<uint32_t>(sampling.Target))
		);
		interface.SetImageSource([&](const core::Name &requested) {
			CHECK(requested == name);
			InterfaceImage resolved;
			resolved.Texture = fixture.Render.TextureHandle(requested, owner);
			resolved.Width = resolved.Height = 1;
			resolved.SampledSRGB = fixture.Render.TextureSamplesSRGB(requested, owner);
			return resolved;
		});
		ecs::Store world("interface.gamma-fixture");
		gui::DrawCommand picture;
		picture.Kind = gui::DrawKind::Image;
		picture.Bounds = {{0, 0}, {8, 8}};
		picture.Clip = picture.Bounds;
		picture.Image = name;
		if (sampling.Spatial) {
			const auto collector = world.CreateInstance(gui::GuiClass("SurfaceGui"), "Orange");
			gui::SpatialCanvas canvas;
			canvas.Size = {8, 8};
			canvas.Origin = {-1, 1, .5f};
			canvas.AxisX = {2, 0, 0};
			canvas.AxisY = {0, -2, 0};
			canvas.Normal = {0, 0, 1};
			canvas.AlwaysOnTop = true;
			world.Set(collector, canvas);
			picture.Collector = collector;
			picture.Spatial = true;
		}
		gui::DrawList list;
		list.Commands.push_back(picture);
		interface.Submit(list, {8, 8}, {8, 8}, world);
		const auto sampled = InterfacePixel(fixture.Render, interface, sampling.Target, sampling.Spatial);
		CHECK(std::abs(sampled[0] - 1) < .001f);
		// 64 / 255 decoded from sRGB is 0.0513 linear. The UNORM tolerance is half a step.
		CHECK(
			std::abs(sampled[1] - (sampling.Spatial ? .05126946f : 64.0f / 255)) <
			(sampling.Spatial ? .0001f : .5f / 255)
		);
		CHECK(sampled[2] == 0);
		CHECK(std::abs(sampled[3] - 1) < .001f);
		if (sampling.Spatial) {
			// A canvas three times the clip square, drawn into a cell away from
			// the attachment's origin, fills the cell and nothing outside it.
			gui::SpatialCanvas wide = *world.Get<gui::SpatialCanvas>(picture.Collector);
			wide.Origin = {-3, 3, .5f};
			wide.AxisX = {6, 0, 0};
			wide.AxisY = {0, -6, 0};
			world.Set(picture.Collector, wide);
			interface.Submit(list, {8, 8}, {8, 8}, world);
			CHECK(InterfacePixel(fixture.Render, interface, sampling.Target, true, 1, 8)[3] > .999f);
			CHECK(InterfacePixel(fixture.Render, interface, sampling.Target, true, 1, 8, true)[3] == 0);
			// The picture is two metres high with parallel rays, which a lens of 70 degrees
			// sees from 1.43, wherever its camera stands.
			for (const float stand : {1.0f, 2000.0f}) {
				INFO("camera at " << stand);
				for (const float reach : {1.5f, 1.3f}) {
					wide.MaxDistance = reach;
					world.Set(picture.Collector, wide);
					interface.Submit(list, {8, 8}, {8, 8}, world);
					const size_t drawn = reach > 1.43f ? 1 : 0;
					(void)InterfacePixel(
						fixture.Render, interface, sampling.Target, true, drawn, 0, false, stand
					);
				}
			}
			// Four pixels to a metre make this one less than half a pixel wide: too small to
			// draw, unless it is bright enough to glow.
			wide.MaxDistance = 0;
			wide.Origin = {-.05f, .01f, .5f};
			wide.AxisX = {.1f, 0, 0};
			wide.AxisY = {0, -.02f, 0};
			for (const float brightness : {1.0f, 4.0f}) {
				INFO("brightness " << brightness);
				wide.LightInfluence = 0;
				wide.Brightness = brightness;
				world.Set(picture.Collector, wide);
				interface.Submit(list, {8, 8}, {8, 8}, world);
				(void)InterfacePixel(
					fixture.Render, interface, sampling.Target, true, brightness > 1.0f ? 1 : 0
				);
			}
		}
	}

	{
		// Which signs show a camera's picture, by where one looks.
		InterfacePass interface;
		REQUIRE(interface.Initialise(
			fixture.Render.Backend().Device, static_cast<uint32_t>(SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM)
		));
		interface.SetImageSource([](const core::Name &) { return InterfaceImage{}; });
		const std::array<core::Name, 3> images{
			core::Name("render-camera://7"), core::Name("render-camera://8"), core::Name("interface.wood")
		};
		REQUIRE(CameraPictureMark(images[0]) != CameraPictureMark(images[1]));
		ecs::Store world("interface.camera-pictures");
		gui::DrawList list;
		for (size_t at = 0; at < images.size(); ++at) {
			const auto collector = world.CreateInstance(gui::GuiClass("SurfaceGui"), "Screen");
			gui::SpatialCanvas canvas;
			canvas.Size = {8, 8};
			canvas.Origin = {-1.0f + 20.0f * float(at), 1, -5};
			canvas.AxisX = {2, 0, 0};
			canvas.AxisY = {0, -2, 0};
			canvas.Normal = {0, 0, 1};
			world.Set(collector, canvas);
			gui::DrawCommand &picture = list.Commands.emplace_back();
			picture.Kind = gui::DrawKind::Image;
			picture.Bounds = picture.Clip = {{0, 0}, {8, 8}};
			picture.Image = images[at];
			picture.Collector = collector;
			picture.Spatial = true;
		}
		interface.Submit(list, {8, 8}, {8, 8}, world);
		auto &state = RendererAccess::State(fixture.Render);
		SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(state->Device);
		(void)interface.Prepare(command);
		REQUIRE(SDL_SubmitGPUCommandBuffer(command));
		const auto from = [&](const core::Vector3 &eye) {
			const core::CFrame stand(eye);
			const InterfaceSight sight{scene::ResolveCamera(stand, {}, 1.0f).ViewProjection, stand, 64};
			return interface.CameraPictures(&sight);
		};
		CHECK(from({0, 0, 0}) == CameraPictureMark(images[0]));
		CHECK(from({20, 0, 0}) == CameraPictureMark(images[1]));
		CHECK(from({40, 0, 0}) == 0);
		CHECK(from({0, 0, -10}) == 0);
		CHECK(
			interface.CameraPictures(nullptr) == (CameraPictureMark(images[0]) | CameraPictureMark(images[1]))
		);
	}

	{
		// A retained range is painted beneath a direct range that follows it, and the direct
		// range resolves its image live on every submit.
		const core::Name imageName("interface.live-range"), liveOwner("interface.live-range-owner");
		for (const auto &[name, colour] : std::array{
				 std::pair{core::Name("interface.live-blue"), std::array<uint8_t, 4>{0, 0, 255, 255}},
				 std::pair{core::Name("interface.live-green"), std::array<uint8_t, 4>{0, 255, 0, 255}},
			 }) {
			assets::TextureData image;
			image.Width = image.Height = 1;
			image.Format = assets::TextureFormat::RGBA8;
			for (uint8_t channel : colour)
				image.Pixels.push_back(std::byte{channel});
			REQUIRE(fixture.Render.AddTexture(name, image, liveOwner));
		}
		core::Name currentImage("interface.live-blue");
		InterfacePass interface;
		REQUIRE(interface.Initialise(fixture.Render.Backend().Device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM));
		interface.SetImageSource([&](const core::Name &) {
			InterfaceImage resolved;
			resolved.Texture = fixture.Render.TextureHandle(currentImage, liveOwner);
			resolved.Width = resolved.Height = 1;
			resolved.SampledSRGB = true;
			return resolved;
		});
		ecs::Store world("interface.live-range-fixture");
		const ecs::Entity cachedCollector(1), directCollector(2);
		gui::DrawCommand cached;
		cached.Kind = gui::DrawKind::Rectangle;
		cached.Collector = cachedCollector;
		cached.Bounds = cached.Clip = {{0, 0}, {8, 8}};
		cached.Tint = {1, 0, 0};
		gui::DrawCommand direct;
		direct.Kind = gui::DrawKind::Image;
		direct.Collector = directCollector;
		direct.Bounds = direct.Clip = {{0, 0}, {8, 8}};
		direct.Image = imageName;
		gui::DrawList list;
		list.Commands = {cached, direct};
		list.CollectorRanges = {
			{.Collector = cachedCollector, .First = 0, .Count = 1},
			{.Collector = directCollector, .First = 1, .Count = 1},
		};

		interface.Submit(list, {8, 8}, {8, 8}, world, 1, true, {});
		const auto blue =
			InterfacePixel(fixture.Render, interface, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, false, 2);
		CHECK(blue[0] == 0);
		CHECK(blue[1] == 0);
		CHECK(blue[2] == 1);

		currentImage = core::Name("interface.live-green");
		interface.Submit(list, {8, 8}, {8, 8}, world, 1, true, {});
		const auto green =
			InterfacePixel(fixture.Render, interface, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, false, 2);
		CHECK(green[0] == 0);
		CHECK(green[1] == 1);
		CHECK(green[2] == 0);
	}

	{
		// Of a mesh in which one thing changes only that is sent, and the picture is whole. A
		// frame that never reached the device has all of it sent again.
		constexpr size_t TILES = 400;
		InterfacePass interface;
		REQUIRE(interface.Initialise(fixture.Render.Backend().Device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM));
		ecs::Store world("interface.delta-fixture");
		gui::DrawList list;
		for (size_t tile = 0; tile < TILES; ++tile) {
			gui::DrawCommand &command = list.Commands.emplace_back();
			command.Kind = gui::DrawKind::Rectangle;
			// The last one to cover the corner that is read is the one at the front.
			const float away = tile % 2 == 0 ? 0.0f : 4.0f;
			command.Bounds = command.Clip = {{away, away}, {away + 4, away + 4}};
			command.Tint = {0, 0, 1};
		}
		const auto draw = [&] {
			interface.Submit(list, {8, 8}, {8, 8}, world);
			return InterfacePixel(fixture.Render, interface, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, false);
		};
		CHECK(draw()[2] == 1);
		const uint64_t whole = interface.LastUploadedBytes();
		CHECK(whole > TILES * 4 * sizeof(InterfaceVertex));

		for (size_t tile = TILES - 2; tile < TILES; ++tile)
			list.Commands[tile].Tint = {0, 1, 0};
		const auto green = draw();
		CHECK(green[1] == 1);
		CHECK(green[2] == 0);
		CHECK(interface.LastUploadedBytes() > 0);
		CHECK(interface.LastUploadedBytes() * 20 < whole);

		// Two more are only two more, and fewer are nothing new.
		list.Commands.push_back(list.Commands.back());
		list.Commands.push_back(list.Commands[TILES - 2]);
		for (size_t tile = TILES; tile < TILES + 2; ++tile)
			list.Commands[tile].Tint = {1, 0, 0};
		CHECK(draw()[0] == 1);
		CHECK(interface.LastUploadedBytes() > whole); // The buffer had no room and is a new one.
		list.Commands.resize(TILES);
		CHECK(draw()[1] == 1);
		CHECK(interface.LastUploadedBytes() * 20 < whole);

		interface.CompleteFrame(false);
		CHECK(draw()[1] == 1);
		CHECK(interface.LastUploadedBytes() == whole);
	}

	{
		// An emulated phone lays out on its canvas and draws into a smaller panel. The retained
		// target is canvas-sized, so its scissor must be too, or only its top-left corner
		// survives: a 16 x 16 canvas into an 8 x 8 target keeps its bottom-right quadrant, on
		// the frame that fills the target and on the one that reuses it.
		InterfacePass interface;
		REQUIRE(interface.Initialise(fixture.Render.Backend().Device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM));
		ecs::Store world("interface.downscaled-fixture");
		const ecs::Entity collector(1);
		gui::DrawCommand corner;
		corner.Kind = gui::DrawKind::Rectangle;
		corner.Collector = collector;
		corner.Bounds = corner.Clip = {{8, 8}, {16, 16}};
		corner.Tint = {1, 0, 0};
		gui::DrawList list;
		list.Commands = {corner};
		list.CollectorRanges = {{.Collector = collector, .First = 0, .Count = 1}};
		interface.Submit(list, {16, 16}, {8, 8}, world, 1, true, {});
		for (int frame = 0; frame < 2; frame++) {
			INFO("frame " << frame);
			const auto red =
				InterfacePixel(fixture.Render, interface, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, false);
			CHECK(red[0] == 1);
			CHECK(red[3] == 1);
		}
	}
}

TEST_CASE(
	"the interface pass draws particles over a mesh that stays as it is", "[render][gpu][interfacepass][.]"
) {
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	gui::RegisterGuiClasses();
	const core::Name sheet("interface.particle-sheet");
	{
		// Red, green, blue and white, one texel each.
		assets::TextureData image;
		image.Width = image.Height = 2;
		image.Format = assets::TextureFormat::RGBA8;
		for (const int byte : {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255})
			image.Pixels.push_back(static_cast<std::byte>(byte));
		REQUIRE(fixture.Render.AddTexture(sheet, image));
	}

	InterfacePass interface;
	REQUIRE(interface.Initialise(fixture.Render.Backend().Device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM));
	interface.SetImageSource([&](const core::Name &requested) {
		InterfaceImage resolved;
		resolved.Texture = fixture.Render.TextureHandle(requested);
		resolved.Width = resolved.Height = 2;
		resolved.SampledSRGB = true;
		return resolved;
	});

	ecs::Store world("interface.particles-fixture");
	const ecs::Entity collector(1), emitter(2);
	gui::DrawCommand grey;
	grey.Kind = gui::DrawKind::Rectangle;
	grey.Collector = collector;
	grey.Bounds = grey.Clip = {{0, 0}, {8, 8}};
	grey.Tint = {128 / 255.0f, 128 / 255.0f, 128 / 255.0f};
	gui::DrawCommand layer = grey;
	layer.Kind = gui::DrawKind::Particles;
	layer.Source = emitter;
	layer.Tint = {1, 1, 1};
	gui::DrawList list;
	list.Commands = {grey, layer};
	list.CollectorRanges = {{.Collector = collector, .First = 0, .Count = 2}};

	const auto colour = [](uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
		return r | g << 8 | b << 16 | a << 24;
	};
	effects::InterfaceParticleFrame frame;
	const auto one = [&](uint32_t packed, effects::ParticleBlend blend, core::Vector2 at = {4, 4}) {
		frame.Particles = {{.Position = at, .Size = {16, 16}, .Colour = packed}};
		frame.Runs = {{.Emitter = emitter, .First = 0, .Count = 1, .Texture = {}, .Blend = blend}};
	};
	const auto shows = [&](std::array<float, 3> wanted, size_t batches = 2) {
		interface.Submit(list, {8, 8}, {8, 8}, world, 1, true, {});
		interface.SubmitParticles(frame);
		const auto pixel =
			InterfacePixel(fixture.Render, interface, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, false, batches);
		for (size_t channel = 0; channel < 3; channel++) {
			INFO("channel " << channel << " is " << pixel[channel]);
			CHECK(std::abs(pixel[channel] - wanted[channel]) < 1.6f / 255);
		}
		CHECK(pixel[3] == 1);
	};
	using effects::ParticleBlend;
	constexpr float HALF = 128 / 255.0f;

	shows({HALF, HALF, HALF});
	CHECK(interface.LastParticleUploadedBytes() == 0);
	CHECK(interface.UploadCount() == 1);
	one(colour(255, 0, 0, 128), ParticleBlend::Normal);
	shows({.75f, .25f, .25f});
	CHECK(interface.LastParticleUploadedBytes() > 0);
	one(colour(64, 0, 128, 128), ParticleBlend::Additive);
	shows({HALF + .126f, HALF, HALF + .252f});
	one(colour(0, 128, 255, 128), ParticleBlend::Multiply);
	shows({HALF * .5f, HALF * .75f, HALF});
	one(colour(0, 0, 0, 0), ParticleBlend::Multiply);
	shows({HALF, HALF, HALF});
	// A value that names no blend mode covers what is below, and reads past no array.
	one(colour(255, 0, 0, 128), static_cast<ParticleBlend>(200));
	shows({.75f, .25f, .25f});

	// The edge of a square fades over the pixel it goes through, on both its sides.
	one(colour(255, 255, 255, 255), ParticleBlend::Normal, {4.5f - 7.75f, 4.5f});
	shows({HALF + .75f * (1 - HALF), HALF + .75f * (1 - HALF), HALF + .75f * (1 - HALF)});
	one(colour(255, 255, 255, 255), ParticleBlend::Normal, {4.5f, 4.5f + 8.25f});
	shows({HALF + .25f * (1 - HALF), HALF + .25f * (1 - HALF), HALF + .25f * (1 - HALF)});
	// One that is thinner than a pixel is as faint as it is thin.
	one(colour(255, 255, 255, 255), ParticleBlend::Normal, {4.5f, 4.5f});
	frame.Particles[0].Size = {.5f, 16};
	shows({HALF + .5f * (1 - HALF), HALF + .5f * (1 - HALF), HALF + .5f * (1 - HALF)});

	// The dot is solid in the middle, half gone at 0.71 of its radius and gone at the rim.
	one(colour(255, 255, 255, 255), ParticleBlend::Normal);
	frame.Runs[0].Soft = true;
	shows({1, 1, 1});
	frame.Particles[0].Position = {4.5f - 8 * .71f, 4.5f};
	shows({.75f, .75f, .75f});
	frame.Particles[0].Position = {4.5f - 7.9f, 4.5f};
	shows({HALF, HALF, HALF});

	// A cell of the sheet, in the colours it was authored in.
	const std::array<std::array<float, 3>, 4> cells{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, 1}}};
	for (uint32_t cell = 0; cell < cells.size(); cell++) {
		one(colour(255, 255, 255, 255), ParticleBlend::Normal, {4.5f, 4.5f});
		// The middle of a cell lies on its texel's.
		frame.Particles[0].Cell = cell;
		frame.Runs[0].Side = 2;
		frame.Runs[0].Texture = sheet;
		shows(cells[cell]);
	}
	// One that has not loaded waits.
	frame.Runs[0].Texture = core::Name("interface.missing-sheet");
	shows({HALF, HALF, HALF});
	// None of it touched the interface's own geometry.
	CHECK(interface.UploadCount() == 1);
	CHECK(interface.ReuseCount() > 10);

	// The command's clip, tint and opacity are its parent's.
	one(colour(255, 255, 255, 255), ParticleBlend::Normal);
	list.Commands[1].Clip = {{0, 0}, {4, 8}};
	const auto resubmit = [&] {
		interface.Submit(list, {8, 8}, {8, 8}, world);
		interface.SubmitParticles(frame);
		return InterfacePixel(fixture.Render, interface, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, false, 2);
	};
	CHECK(std::abs(resubmit()[0] - HALF) < 1.6f / 255);
	list.Commands[1].Clip = grey.Clip;
	list.Commands[1].Tint = {1, 0, 0};
	list.Commands[1].Transparency = .5f;
	const auto tinted = resubmit();
	CHECK(std::abs(tinted[0] - .75f) < 1.6f / 255);
	CHECK(std::abs(tinted[1] - .25f) < 1.6f / 255);

	// Particles with nothing else in the interface, and then nothing at all.
	list.Commands = {layer};
	list.CollectorRanges = {{.Collector = collector, .First = 0, .Count = 1}};
	interface.Submit(list, {8, 8}, {8, 8}, world);
	interface.SubmitParticles(frame);
	CHECK(InterfacePixel(fixture.Render, interface, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, false, 1)[0] == 1);
	interface.SubmitParticles({});
	auto *command =
		SDL_AcquireGPUCommandBuffer(static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device));
	CHECK_FALSE(interface.Prepare(command));
	CHECK(interface.PreparedEmpty());
	SDL_SubmitGPUCommandBuffer(command);

	// On a canvas in the world, in HDR.
	const auto surface = world.CreateInstance(gui::GuiClass("SurfaceGui"), "Sparks");
	gui::SpatialCanvas canvas;
	canvas.Size = {8, 8};
	canvas.Origin = {-1, 1, .5f};
	canvas.AxisX = {2, 0, 0};
	canvas.AxisY = {0, -2, 0};
	canvas.Normal = {0, 0, 1};
	canvas.AlwaysOnTop = true;
	world.Set(surface, canvas);
	list.Commands[0].Collector = surface;
	list.Commands[0].Spatial = true;
	list.CollectorRanges = {{.Collector = surface, .First = 0, .Count = 1, .Spatial = true}};
	one(colour(255, 0, 255, 128), ParticleBlend::Additive);
	interface.Submit(list, {8, 8}, {8, 8}, world);
	interface.SubmitParticles(frame);
	const auto lit =
		InterfacePixel(fixture.Render, interface, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, true);
	CHECK(std::abs(lit[0] - HALF) < .01f);
	CHECK(lit[1] == 0);
	CHECK(std::abs(lit[2] - HALF) < .01f);

	// A canvas the scene lights, in the dark. Its panel is dim, and a filter over it takes
	// the share it says of that: none for white, half for half.
	canvas.LightInfluence = .7f;
	world.Set(surface, canvas);
	list.Commands = {grey, layer};
	list.Commands[0].Collector = list.Commands[1].Collector = surface;
	list.Commands[0].Spatial = list.Commands[1].Spatial = true;
	list.Commands[1].Tint = {1, 1, 1};
	list.CollectorRanges = {{.Collector = surface, .First = 0, .Count = 2, .Spatial = true}};
	const auto dim = [&](uint32_t packed, size_t draws = 2) {
		one(packed, ParticleBlend::Multiply);
		interface.Submit(list, {8, 8}, {8, 8}, world);
		interface.SubmitParticles(frame);
		return InterfacePixel(
			fixture.Render, interface, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, true, draws
		);
	};
	const auto bare = dim(colour(255, 255, 255, 0), 1), white = dim(colour(255, 255, 255, 255)),
			   half = dim(colour(128, 128, 128, 255));
	CHECK(bare[0] > 0);
	CHECK(bare[0] < HALF * .9f);
	CHECK(std::abs(white[0] - bare[0]) < .002f);
	CHECK(half[0] < bare[0] * .6f);
}

TEST_CASE(
	"canvas group targets are clipped before device sizing and refuse hostile coordinates",
	"[render][interfacepass]"
) {
	const auto target = InterfaceGroupTargetFor(
		{{20.0f, -10.0f}, {180.0f, 70.0f}},
		{{40.0f, 10.0f}, {300.0f, 90.0f}},
		{100.0f, 80.0f},
		{200.0f, 160.0f}
	);
	REQUIRE(target.has_value());
	CHECK(target->Bounds.Min.X == 40.0f);
	CHECK(target->Bounds.Min.Y == 10.0f);
	CHECK(target->Bounds.Max.X == 100.0f);
	CHECK(target->Bounds.Max.Y == 70.0f);
	CHECK(target->Width == 120);
	CHECK(target->Height == 120);

	const core::Rect canvas{{0.0f, 0.0f}, {100.0f, 80.0f}};
	const core::Vector2 targetPixels{200.0f, 160.0f};
	CHECK_FALSE(InterfaceGroupTargetFor(
		{{std::numeric_limits<float>::quiet_NaN(), 0.0f}, {10.0f, 10.0f}}, canvas, canvas.Max, targetPixels
	));
	CHECK_FALSE(InterfaceGroupTargetFor(
		{{0.0f, 0.0f}, {std::numeric_limits<float>::infinity(), 10.0f}}, canvas, canvas.Max, targetPixels
	));
	CHECK_FALSE(
		InterfaceGroupTargetFor({{-20.0f, -20.0f}, {-1.0f, -1.0f}}, canvas, canvas.Max, targetPixels)
	);
	CHECK_FALSE(InterfaceGroupTargetFor(
		{{0.0f, 0.0f}, {10.0f, 10.0f}}, canvas, canvas.Max, {std::numeric_limits<float>::max(), 160.0f}
	));
	CHECK_FALSE(InterfaceGroupTargetFor(
		{{0.0f, 0.0f}, {100.0f, 80.0f}},
		canvas,
		canvas.Max,
		{static_cast<float>(MAXIMUM_INTERFACE_GROUP_TARGET_EDGE + 1),
		 static_cast<float>(MAXIMUM_INTERFACE_GROUP_TARGET_EDGE + 1)}
	));

	const auto clamped =
		InterfaceGroupTargetFor({{-1.0e30f, -1.0e30f}, {1.0e30f, 1.0e30f}}, canvas, canvas.Max, targetPixels);
	REQUIRE(clamped.has_value());
	CHECK(clamped->Bounds == canvas);
	CHECK(clamped->Width == 200);
	CHECK(clamped->Height == 160);
}

TEST_CASE(
	"a video texture draws nothing until filled and keeps its handle when refilled",
	"[render][gpu][interfacepass][.]"
) {
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	gui::RegisterGuiClasses();

	const core::Name name = gui::VideoTextureName(ecs::Entity{7}), owner("interface.video-owner");
	assets::TextureData shape;
	shape.Width = shape.Height = 2;
	shape.Format = assets::TextureFormat::RGBA8;
	const auto fill = [&](uint8_t red, uint8_t green) {
		std::vector<std::byte> pixels(size_t{shape.Width} * shape.Height * 4, std::byte{255});
		for (size_t at = 0; at < pixels.size(); at += 4) {
			pixels[at] = std::byte{red};
			pixels[at + 1] = std::byte{green};
			pixels[at + 2] = std::byte{0};
		}
		return fixture.Render.RefillTexture(name, shape, pixels, owner);
	};

	InterfacePass interface;
	REQUIRE(interface.Initialise(
		fixture.Render.Backend().Device, static_cast<uint32_t>(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM)
	));
	interface.SetImageSource([&](const core::Name &requested) {
		InterfaceImage resolved;
		resolved.Texture = fixture.Render.TextureHandle(requested, owner);
		(void)fixture.Render.TextureSize(requested, resolved.Width, resolved.Height, owner);
		resolved.SampledSRGB = fixture.Render.TextureSamplesSRGB(requested, owner);
		return resolved;
	});
	ecs::Store world("interface.video-fixture");
	gui::DrawCommand picture;
	picture.Kind = gui::DrawKind::Image;
	picture.Bounds = {{0, 0}, {8, 8}};
	picture.Clip = picture.Bounds;
	picture.Image = name;
	gui::DrawList list;
	list.Commands.push_back(picture);
	const auto draw = [&] {
		interface.Submit(list, {8, 8}, {8, 8}, world);
		return InterfacePixel(fixture.Render, interface, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, false);
	};

	// Nothing covers the element's background before there is a picture.
	CHECK(draw()[0] == 0);

	// The first picture makes the texture.
	REQUIRE(fill(255, 0));
	const auto handle = fixture.Render.TextureHandle(name, owner);
	REQUIRE(handle != nullptr);
	CHECK(draw()[0] > .99f);

	REQUIRE(fill(0, 255));
	CHECK(fixture.Render.TextureHandle(name, owner) == handle);
	const auto second = draw();
	CHECK(second[0] < .01f);
	CHECK(second[1] > .99f);

	// A video of another size takes the name over.
	shape.Width = 4;
	REQUIRE(fill(255, 255));
	uint32_t width = 0, height = 0;
	REQUIRE(fixture.Render.TextureSize(name, width, height, owner));
	CHECK(width == 4);
	CHECK(draw()[0] > .99f);
}

TEST_CASE("fine lines on a far sign are a steady grey", "[render][gpu][interfacepass][.]") {
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	gui::RegisterGuiClasses();
	const core::Name name("interface.stripes"), owner("interface.stripes-owner");
	assets::TextureData stripes;
	stripes.Width = stripes.Height = 32;
	stripes.Format = assets::TextureFormat::RGBA8_LINEAR;
	for (uint32_t texel = 0; texel < stripes.Width * stripes.Height; ++texel)
		stripes.Pixels.insert(stripes.Pixels.end(), 4, texel % 2 == 0 ? std::byte{255} : std::byte{0});
	for (size_t alpha = 3; alpha < stripes.Pixels.size(); alpha += 4)
		stripes.Pixels[alpha] = std::byte{255};
	REQUIRE(fixture.Render.AddTexture(name, stripes, owner));
	InterfacePass interface;
	REQUIRE(interface.Initialise(fixture.Render.Backend().Device, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT));
	interface.SetImageSource([&](const core::Name &requested) {
		InterfaceImage resolved;
		resolved.Texture = fixture.Render.TextureHandle(requested, owner);
		resolved.Width = resolved.Height = 32;
		return resolved;
	});
	ecs::Store world("interface.far-sign");
	gui::DrawList list;
	gui::DrawCommand picture;
	picture.Kind = gui::DrawKind::Image;
	picture.Collector = world.CreateInstance(gui::GuiClass("SurfaceGui"), "Stripes");
	picture.Spatial = true;
	picture.Bounds = picture.Clip = {{0, 0}, {32, 32}};
	picture.Image = name;
	list.Commands.push_back(picture);
	// Four texels a pixel. It goes sideways by a quarter of a texel at a time, over two stripes.
	for (int step = 0; step < 8; ++step) {
		INFO("step " << step);
		gui::SpatialCanvas canvas;
		canvas.Size = {32, 32};
		canvas.Origin = {-1.0f + float(step) / 64.0f, 1, .5f};
		canvas.AxisX = {2, 0, 0};
		canvas.AxisY = {0, -2, 0};
		canvas.Normal = {0, 0, 1};
		canvas.AlwaysOnTop = true;
		world.Set(picture.Collector, canvas);
		interface.Submit(list, {8, 8}, {8, 8}, world, uint64_t(step) + 1);
		const auto seen =
			InterfacePixel(fixture.Render, interface, SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT, true);
		CHECK(std::abs(seen[0] - .5f) < .02f);
	}
}

TEST_CASE(
	"passes of one renderer share what they draw with, and a closed renderer leaves them empty",
	"[render][gpu][interfacepass][.]"
) {
	// Before the renderer, so that they are still there when it goes.
	InterfacePass first, second, large;
	render::test::FixtureDevice fixture;
	fixture.Initialise();
	gui::RegisterGuiClasses();
	const auto made = [] {
		const auto counter =
			core::Metrics::Get(render::Describe(render::RenderCounter::InterfacePipelineCreates));
		return counter ? counter->Value : 0.0;
	};
	const auto window = static_cast<SDL_GPUTextureFormat>(fixture.Render.Backend().ColourFormat);

	ecs::Store world("interface.shared");
	const ecs::Entity collector(1), emitter(2);
	gui::DrawCommand red;
	red.Kind = gui::DrawKind::Rectangle;
	red.Collector = collector;
	red.Bounds = red.Clip = {{0, 0}, {8, 8}};
	red.Tint = {1, 0, 0};
	// Raised so that its crossbar is where the pixel is read.
	gui::DrawCommand letter = red;
	letter.Kind = gui::DrawKind::Text;
	letter.Text = "H";
	letter.Bounds = {{0, -5.5f}, {8, 2.5f}};
	letter.TextSize = 32;
	letter.Tint = {1, 1, 1};
	gui::DrawCommand layer = red;
	layer.Kind = gui::DrawKind::Particles;
	layer.Source = emitter;
	layer.Tint = {1, 1, 1};
	effects::InterfaceParticleFrame glow;
	glow.Particles = {{.Position = {4, 4}, .Size = {16, 16}, .Colour = 0xffff0000}};
	glow.Runs = {
		{.Emitter = emitter, .First = 0, .Count = 1, .Texture = {}, .Blend = effects::ParticleBlend::Additive}
	};
	uint64_t lists = 100;
	const auto draw =
		[&](InterfacePass &pass, std::vector<gui::DrawCommand> commands, SDL_GPUTextureFormat format) {
			gui::DrawList list;
			list.CollectorRanges = {{.Collector = collector, .First = 0, .Count = commands.size()}};
			list.Commands = std::move(commands);
			// Each list is another picture to the pass, so it has a signature of its own.
			pass.Submit(list, {8, 8}, {8, 8}, world, ++lists);
			pass.SubmitParticles(glow);
			pass.DrawScreenInto(format);
			return InterfacePixel(fixture.Render, pass, format, false, list.Commands.size());
		};

	// The first pass makes the pipelines. The second makes none, not for what only it
	// has drawn so far either.
	const double start = made();
	REQUIRE(fixture.Render.OpenInterface(first));
	const double one = made() - start;
	CHECK(one >= 3);
	REQUIRE(fixture.Render.OpenInterface(second));
	CHECK(made() - start == one);
	const auto glowing = draw(second, {red, layer}, window);
	CHECK(made() - start == 2 * one);
	CHECK(draw(first, {red, layer}, window) == glowing);
	CHECK(glowing[1] == 0);
	CHECK(glowing[0] + glowing[2] == 2);
	const auto text = draw(first, {letter}, window);
	CHECK(text[0] > .5f);
	CHECK(draw(second, {letter}, window) == text);
	CHECK(made() - start == 2 * one);

	// Each draws into the format its own image has, and the other keeps to its own.
	for (const auto format : {SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM}) {
		const size_t channel = format == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM ? 0 : 2;
		const auto other =
			channel == 0 ? SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
		CHECK(draw(first, {red}, format)[channel] == 1);
		CHECK(draw(second, {red}, other)[2 - channel] == 1);
		CHECK(draw(first, {red}, format)[2 - channel] == 0);
	}

	// Glyphs of another size are another atlas, and the first one stays.
	REQUIRE(fixture.Render.OpenInterface(large, 48.0f));
	CHECK(draw(large, {letter}, window)[0] > .5f);
	CHECK(draw(first, {letter}, window) == text);

	// Fonts given to one are there for all, and a letter one has drawn is not sent again.
	const gui::FontPackage package = gui::BundledFontPackage();
	REQUIRE_FALSE(package.Faces().empty());
	first.SetFontPackage(package);
	for (InterfacePass *pass : {&second, &large}) {
		REQUIRE(pass->FontPackageForCompile() != nullptr);
		CHECK(pass->FontPackageForCompile()->Signature() == package.Signature());
	}
	CHECK(draw(first, {letter}, window) == text);
	const auto shaped = [&](std::string_view word, float size) {
		gui::DrawCommand command = letter;
		command.Text = word;
		command.TextSize = size;
		command.XAlignment = gui::TextXAlignment::Center;
		command.YAlignment = gui::TextYAlignment::Center;
		command.Shaping = gui::ShapeText(package, {.Text = word, .PixelSize = size});
		REQUIRE(command.Shaping.Glyphs.size() == 1);
		return command;
	};
	constexpr uint64_t PAGE = uint64_t(ShapedGlyphAtlas::PAGE_EXTENT) * ShapedGlyphAtlas::PAGE_EXTENT * 4;
	// A black square, which the fixed letters do not have.
	const auto kept = shaped("\u25a0", 64);
	gui::DrawList sign;
	sign.CollectorRanges = {{.Collector = collector, .First = 0, .Count = 1}};
	sign.Commands = {kept};
	const auto drawSign = [&] {
		first.Submit(sign, {8, 8}, {8, 8}, world, 7);
		first.DrawScreenInto(window);
		return InterfacePixel(fixture.Render, first, window, false);
	};
	const auto foreign = drawSign();
	CHECK(foreign[0] > .5f);
	CHECK(first.LastUploadedBytes() >= PAGE);
	CHECK(draw(second, {kept}, window) == foreign);
	CHECK(second.LastUploadedBytes() < PAGE);
	// A letter that is new to a page sent before takes its own rows with it alone.
	CHECK(draw(second, {shaped("\u25a0", 62)}, window)[0] > .5f);
	CHECK(second.LastUploadedBytes() > 0);
	CHECK(second.LastUploadedBytes() < PAGE / 4);

	// What a pass draws in a frame stays for that frame, however much another wants.
	const auto crowd = [&](float smallest) {
		for (int size = 0; size < 60; size++) {
			gui::DrawList list;
			list.CollectorRanges = sign.CollectorRanges;
			list.Commands = {shaped("W", smallest + size)};
			second.Submit(list, {8, 8}, {8, 8}, world);
			SDL_GPUCommandBuffer *command =
				SDL_AcquireGPUCommandBuffer(static_cast<SDL_GPUDevice *>(fixture.Render.Backend().Device));
			(void)second.Prepare(command);
			SDL_SubmitGPUCommandBuffer(command);
		}
	};
	CHECK(drawSign() == foreign);
	CHECK(first.LastUploadedBytes() == 0);
	crowd(600);
	CHECK(drawSign() == foreign);
	CHECK(first.LastUploadedBytes() == 0);
	// Later its page may go to others, and a mesh kept from before finds the letter again.
	OverlayImage overlay;
	(void)fixture.Render.Render(std::span<const View>{}, overlay, nullptr, false);
	crowd(660);
	(void)fixture.Render.Render(std::span<const View>{}, overlay, nullptr, false);
	CHECK(drawSign() == foreign);
	CHECK(first.LastUploadedBytes() > 0);

	// An authored shader is built once for all, and goes with the last that uses it.
	const core::Name shader("interface.shared-shader"), world1("one"), world2("two");
	render::ShaderCompiler compiler;
	const auto compiled = compiler.Compile(
		"#version 450\nlayout(location=0) out vec4 colour;\nvoid main(){colour=vec4(0,1,0,1);}\n",
		render::ShaderStage::Fragment,
		"interface-shared.frag"
	);
	REQUIRE_FALSE(compiled.Failed);
	double before = made();
	REQUIRE(first.AddShaderVariant(shader, compiled.SpirV, world1));
	CHECK(made() - before == one);
	REQUIRE(second.AddShaderVariant(shader, compiled.SpirV, world2));
	CHECK(made() - before == one);
	CHECK(first.DropShaderVariant(shader, world1));
	(void)second.SetContentOwner(world2);
	gui::DrawCommand green = red;
	green.Shader = shader;
	CHECK(draw(second, {green}, window)[1] == 1);
	CHECK(second.DropShaderVariant(shader, world2));
	before = made();
	REQUIRE(second.AddShaderVariant(shader, compiled.SpirV, world2));
	CHECK(made() - before == one);

	// The first pass going takes nothing from the second.
	first.Shutdown();
	CHECK(draw(second, {letter}, window) == text);

	// The device goes with the pass still open, and comes back.
	fixture.Render.Shutdown();
	CHECK_FALSE(second.Prepare(&fixture));
	CHECK_FALSE(second.AddShaderVariant(shader, compiled.SpirV, world2));
	CHECK_FALSE(second.SupportsWorldLayers());
	CHECK_FALSE(fixture.Render.OpenInterface(first));
	REQUIRE(fixture.Render.Initialise(nullptr));
	REQUIRE(fixture.Render.OpenInterface(second));
	CHECK(draw(second, {letter}, window) == text);
}
