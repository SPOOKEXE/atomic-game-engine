// The Escape menu drawn on a device, over a game's own interface, at the sizes people have.
//
// `ENGINE_MENU_PICTURES=folder` also writes each picture there as a PNG, to look at.

#include "EngineMenuFixture.hpp"

#include <engine/core/Clock.hpp>
#include <engine/imagecodec/Image.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/render/interface/StackedInterface.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

TEST_SUITE_ID("client.enginemenu.picture")
TEST_DEPENDS("client.enginemenu")
TEST_DEPENDS("engine.render.interfacepass")

using client::EngineMenu;
using client::tests::MenuHand;
using client::tests::MenuHost;
using engine::scene::KeyCode;

namespace {
	// Owns the device last, so that every pass gives its parts back first.
	struct Device {
		bool Video = SDL_Init(SDL_INIT_VIDEO);
		engine::render::Renderer Render;

		~Device() {
			Render.Shutdown();
			if (Video) SDL_QuitSubSystem(SDL_INIT_VIDEO);
		}
	};

	struct Picture {
		uint32_t Width = 0;
		uint32_t Height = 0;
		std::vector<std::byte> Pixels;

		// Red, green and blue at a spot.
		std::array<int, 3> At(float x, float y) const {
			const size_t at = (size_t(y) * Width + size_t(x)) * 4;
			return {int(Pixels[at]), int(Pixels[at + 1]), int(Pixels[at + 2])};
		}
	};

	// Draws a hook over a flat blue grey, as a frame would stand under it.
	Picture Draw(
		engine::render::Renderer &renderer,
		engine::render::FrameOverlayHook &hook,
		uint32_t width,
		uint32_t height
	) {
		const auto backend = renderer.Backend();
		auto *device = static_cast<SDL_GPUDevice *>(backend.Device);
		SDL_GPUTextureCreateInfo texture{};
		texture.type = SDL_GPU_TEXTURETYPE_2D;
		texture.format = static_cast<SDL_GPUTextureFormat>(backend.ColourFormat);
		texture.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
		texture.width = width;
		texture.height = height;
		texture.layer_count_or_depth = texture.num_levels = 1;
		SDL_GPUTexture *colour = SDL_CreateGPUTexture(device, &texture);
		REQUIRE(colour != nullptr);
		SDL_GPUTransferBufferCreateInfo buffer{};
		buffer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
		buffer.size = width * height * 4;
		SDL_GPUTransferBuffer *transfer = SDL_CreateGPUTransferBuffer(device, &buffer);
		REQUIRE(transfer != nullptr);

		SDL_GPUCommandBuffer *command = SDL_AcquireGPUCommandBuffer(device);
		REQUIRE(command != nullptr);
		const bool ready = hook.Prepare(command);
		SDL_GPUColorTargetInfo attachment{};
		attachment.texture = colour;
		attachment.clear_color = {0.30f, 0.38f, 0.45f, 1.0f};
		attachment.load_op = SDL_GPU_LOADOP_CLEAR;
		attachment.store_op = SDL_GPU_STOREOP_STORE;
		SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(command, &attachment, 1, nullptr);
		if (ready) hook.Record(command, pass);
		SDL_EndGPURenderPass(pass);
		SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(command);
		SDL_GPUTextureRegion region{};
		region.texture = colour;
		region.w = width;
		region.h = height;
		region.d = 1;
		SDL_GPUTextureTransferInfo into{};
		into.transfer_buffer = transfer;
		SDL_DownloadFromGPUTexture(copy, &region, &into);
		SDL_EndGPUCopyPass(copy);
		SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
		hook.CompleteFrame(fence != nullptr);
		REQUIRE(fence != nullptr);
		REQUIRE(SDL_WaitForGPUFences(device, true, &fence, 1));
		SDL_ReleaseGPUFence(device, fence);

		Picture picture{width, height, std::vector<std::byte>(buffer.size)};
		const void *mapped = SDL_MapGPUTransferBuffer(device, transfer, false);
		REQUIRE(mapped != nullptr);
		std::memcpy(picture.Pixels.data(), mapped, buffer.size);
		SDL_UnmapGPUTransferBuffer(device, transfer);
		SDL_ReleaseGPUTransferBuffer(device, transfer);
		SDL_ReleaseGPUTexture(device, colour);
		if (texture.format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM ||
			texture.format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB)
			for (size_t at = 0; at < picture.Pixels.size(); at += 4)
				std::swap(picture.Pixels[at], picture.Pixels[at + 2]);
		return picture;
	}

	void Save(const Picture &picture, const std::string &name) {
		const char *folder = std::getenv("ENGINE_MENU_PICTURES");
		if (folder == nullptr) return;
		std::vector<std::byte> png;
		std::string failure;
		const engine::imagecodec::Limits limits{
			.MaximumWidth = picture.Width,
			.MaximumHeight = picture.Height,
			.MaximumEncodedBytes = picture.Pixels.size(),
			.MaximumPixelBytes = picture.Pixels.size(),
		};
		REQUIRE(
			engine::imagecodec::EncodePng(
				picture.Width, picture.Height, picture.Pixels, png, failure, 3, limits
			)
		);
		std::ofstream file(std::filesystem::path(folder) / (name + ".png"), std::ios::binary);
		file.write(reinterpret_cast<const char *>(png.data()), static_cast<std::streamsize>(png.size()));
	}
}

TEST_CASE("the engine menu is drawn over a game and then sends nothing", "[client][menu][gpu]") {
	Device device;
	REQUIRE(device.Video);
	INFO(SDL_GetError());
	REQUIRE(device.Render.Initialise(nullptr));

	struct Size {
		std::string Name;
		uint32_t Width, Height;
		float Scale;
		bool Touch;
	};
	for (const Size &size : {
			 Size{"1280x720", 1280, 720, 1.0f, false},
			 Size{"1920x1080", 1920, 1080, 1.0f, false},
			 Size{"3840x2160", 3840, 2160, 2.0f, false},
			 Size{"390x844", 390, 844, 1.0f, true},
			 Size{"844x390", 844, 390, 1.0f, true},
		 }) {
		CAPTURE(size.Name);
		MenuHost host;
		EngineMenu menu;
		REQUIRE(menu.Initialise(host, &device.Render));
		CHECK(menu.Hook() == nullptr);
		const double began = engine::core::Clock::Seconds();
		menu.Warm();
		const double warmed = engine::core::Clock::Seconds();
		menu.Open();
		MenuHand hand(menu, static_cast<float>(size.Width), static_cast<float>(size.Height), size.Scale);
		hand.Frame.Touch = size.Touch;
		hand.Step();
		const double drawn = engine::core::Clock::Seconds();
		WARN(
			size.Name << ": start " << (warmed - began) * 1000.0 << " ms, first frame "
					  << (drawn - warmed) * 1000.0 << " ms"
		);
		hand.Settle();
		REQUIRE(menu.Hook() != nullptr);

		engine::render::StackedInterface stacked(nullptr, *menu.Hook());
		const Picture first = Draw(device.Render, stacked, size.Width, size.Height);
		Save(first, size.Name + "-graphics");
		CHECK(menu.Pass()->LastUploadedBytes() > 0);
		// The panel is near black, and the shade leaves the game to be seen.
		const engine::core::Rect rows = hand.Find({"Rows"});
		const auto panel = first.At(rows.Min.X + 4.0f * size.Scale, rows.Max.Y - 3.0f);
		CHECK(panel[0] < 24);
		CHECK(panel[2] < 24);
		if (hand.Find({}).Min.X > 8.0f) {
			const auto beside = first.At(4.0f, 4.0f);
			CHECK(beside[2] > 24);
			CHECK(beside[2] < 110);
		}

		// An open menu nobody touches.
		for (int frame = 0; frame < 30; ++frame) {
			REQUIRE_FALSE(hand.Step());
			(void)Draw(device.Render, stacked, size.Width, size.Height);
			CHECK(menu.Pass()->LastUploadedBytes() == 0);
			CHECK(menu.Pass()->LastParticleUploadedBytes() == 0);
		}

		hand.Key(KeyCode::Down);
		hand.Key(KeyCode::Return);
		hand.Settle();
		Save(Draw(device.Render, stacked, size.Width, size.Height), size.Name + "-list");
		hand.Key(KeyCode::E);
		hand.Key(KeyCode::E);
		hand.Settle();
		Save(Draw(device.Render, stacked, size.Width, size.Height), size.Name + "-sound");
		hand.Key(KeyCode::E);
		hand.Key(KeyCode::E);
		hand.Settle();
		Save(Draw(device.Render, stacked, size.Width, size.Height), size.Name + "-game");
		menu.Shutdown();
	}
}
