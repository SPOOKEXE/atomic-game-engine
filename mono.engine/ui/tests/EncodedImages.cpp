#include "../src/EncodedImages.hpp"

#include <engine/assets/Texture.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <backends/imgui_impl_sdlgpu3.h>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <imgui.h>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.ui.encodedimages")

namespace {
	using Colour = std::array<int, 3>;

	constexpr uint32_t SIDE = 64;
	constexpr Colour KNOWN{45, 95, 85};
	constexpr Colour BLACK{};

	// One pixel of the known colour, and a black one beside it when `width` is two.
	engine::assets::TextureData Picture(engine::assets::TextureFormat format, uint32_t width = 1) {
		engine::assets::TextureData picture;
		picture.Width = width;
		picture.Height = 1;
		picture.Format = format;
		for (uint32_t x = 0; x < width; ++x) {
			for (const int channel : x == 0 ? KNOWN : BLACK)
				picture.Pixels.push_back(static_cast<std::byte>(channel));
			picture.Pixels.push_back(std::byte{255});
		}
		return picture;
	}

	// A device without a window and an ImGui context that draws on it into a texture.
	struct Panels {
		bool Video = SDL_Init(SDL_INIT_VIDEO);
		engine::render::Renderer Render;
		engine::ui::encoded_images_detail::EncodedImages Encoded;
		SDL_GPUDevice *Device = nullptr;
		SDL_GPUTextureFormat Format{};
		SDL_GPUTexture *Target = nullptr;
		SDL_GPUTransferBuffer *Transfer = nullptr;

		Panels() {
			REQUIRE(Video);
			REQUIRE(Render.Initialise(nullptr));
			const engine::render::BackendHandles backend = Render.Backend();
			Device = static_cast<SDL_GPUDevice *>(backend.Device);
			Format = static_cast<SDL_GPUTextureFormat>(backend.ColourFormat);
			REQUIRE(Device != nullptr);

			ImGui::CreateContext();
			ImGuiIO &io = ImGui::GetIO();
			io.IniFilename = nullptr;
			io.DisplaySize = ImVec2(float(SIDE) * 4, float(SIDE));
			io.DeltaTime = 1.0f / 60.0f;
			ImGui_ImplSDLGPU3_InitInfo info{};
			info.Device = Device;
			info.ColorTargetFormat = Format;
			info.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
			REQUIRE(ImGui_ImplSDLGPU3_Init(&info));
			Encoded.Initialise(backend);

			SDL_GPUTextureCreateInfo target{};
			target.type = SDL_GPU_TEXTURETYPE_2D;
			target.format = Format;
			target.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
			target.width = SIDE * 4;
			target.height = SIDE;
			target.layer_count_or_depth = target.num_levels = 1;
			Target = SDL_CreateGPUTexture(Device, &target);
			REQUIRE(Target != nullptr);
			SDL_GPUTransferBufferCreateInfo transfer{};
			transfer.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
			transfer.size = SIDE * 4 * SIDE * 4;
			Transfer = SDL_CreateGPUTransferBuffer(Device, &transfer);
			REQUIRE(Transfer != nullptr);
		}

		~Panels() {
			if (ImGui::GetCurrentContext() != nullptr) {
				Encoded.Shutdown();
				if (ImGui::GetIO().BackendRendererUserData != nullptr) ImGui_ImplSDLGPU3_Shutdown();
				ImGui::DestroyContext();
			}
			if (Transfer != nullptr) SDL_ReleaseGPUTransferBuffer(Device, Transfer);
			if (Target != nullptr) SDL_ReleaseGPUTexture(Device, Target);
			Render.Shutdown();
			if (Video) SDL_QuitSubSystem(SDL_INIT_VIDEO);
		}

		ImTextureID Handle(const char *name) const {
			void *const handle = Render.TextureHandle(engine::core::Name(name));
			REQUIRE(handle != nullptr);
			return static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(handle));
		}

		// Draws what `paint` puts into the background list. Answers the colour at a place.
		template <class Paint> auto Draw(bool marked, Paint paint) {
			ImGui_ImplSDLGPU3_NewFrame();
			ImGui::NewFrame();
			paint(*ImGui::GetBackgroundDrawList());
			ImGui::Render();
			if (marked) Encoded.Mark(Render);
			ImDrawData &draw = *ImGui::GetDrawData();

			SDL_GPUCommandBuffer *const command = SDL_AcquireGPUCommandBuffer(Device);
			REQUIRE(command != nullptr);
			ImGui_ImplSDLGPU3_PrepareDrawData(&draw, command);
			SDL_GPUColorTargetInfo target{};
			target.texture = Target;
			target.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 1.0f};
			target.load_op = SDL_GPU_LOADOP_CLEAR;
			target.store_op = SDL_GPU_STOREOP_STORE;
			SDL_GPURenderPass *const pass = SDL_BeginGPURenderPass(command, &target, 1, nullptr);
			engine::ui::encoded_images_detail::RecordDrawData(draw, command, pass);
			SDL_EndGPURenderPass(pass);
			SDL_GPUCopyPass *const copy = SDL_BeginGPUCopyPass(command);
			SDL_GPUTextureRegion from{};
			from.texture = Target;
			from.w = SIDE * 4;
			from.h = SIDE;
			from.d = 1;
			SDL_GPUTextureTransferInfo to{};
			to.transfer_buffer = Transfer;
			to.pixels_per_row = SIDE * 4;
			to.rows_per_layer = SIDE;
			SDL_DownloadFromGPUTexture(copy, &from, &to);
			SDL_EndGPUCopyPass(copy);
			SDL_GPUFence *const fence = SDL_SubmitGPUCommandBufferAndAcquireFence(command);
			REQUIRE(fence != nullptr);
			REQUIRE(SDL_WaitForGPUFences(Device, true, &fence, 1));
			SDL_ReleaseGPUFence(Device, fence);

			std::vector<uint8_t> pixels(SIDE * 4 * SIDE * 4);
			const void *const mapped = SDL_MapGPUTransferBuffer(Device, Transfer, false);
			REQUIRE(mapped != nullptr);
			std::memcpy(pixels.data(), mapped, pixels.size());
			SDL_UnmapGPUTransferBuffer(Device, Transfer);
			const bool blueFirst = Format == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
			return [pixels = std::move(pixels), blueFirst](uint32_t x) {
				const uint8_t *const pixel = pixels.data() + (size_t(SIDE) / 2 * SIDE * 4 + x) * 4;
				Colour colour{pixel[0], pixel[1], pixel[2]};
				if (blueFirst) std::swap(colour[0], colour[2]);
				return colour;
			};
		}
	};

	// The n-th square of the target from the left.
	void Square(ImDrawList &list, int place, ImTextureID image) {
		const float left = float(place) * float(SIDE);
		list.AddImage(ImTextureRef(image), ImVec2(left, 0), ImVec2(left + float(SIDE), float(SIDE)));
	}

	void CheckColour(const Colour &shown, const Colour &expected) {
		INFO("shown " << shown[0] << " " << shown[1] << " " << shown[2]);
		for (size_t channel = 0; channel < shown.size(); ++channel)
			CHECK(std::abs(shown[channel] - expected[channel]) <= 1);
	}
}

TEST_CASE("a panel shows a picture in the colours it was uploaded with", "[ui][encodedimages]") {
	using engine::assets::TextureFormat;
	using engine::core::Name;
	Panels panels;
	REQUIRE(panels.Render.AddTexture(Name("colour"), Picture(TextureFormat::RGBA8)));
	REQUIRE(panels.Render.AddTexture(Name("ready"), Picture(TextureFormat::RGBA8_LINEAR)));
	REQUIRE(panels.Render.AddTexture(Name("edge"), Picture(TextureFormat::RGBA8, 2)));

	const auto pictures = [&](ImDrawList &list) {
		Square(list, 0, panels.Handle("colour"));
		Square(list, 1, panels.Handle("ready"));
		Square(list, 2, panels.Handle("colour"));
		list.AddRectFilled(
			ImVec2(float(SIDE) * 3, 0),
			ImVec2(float(SIDE) * 4, float(SIDE)),
			IM_COL32(KNOWN[0], KNOWN[1], KNOWN[2], 255)
		);
	};

	// What the marking is for: the device decodes the first and the third.
	const auto unmarked = panels.Draw(false, pictures);
	CHECK(unmarked(SIDE / 2)[0] < 15);
	CHECK(unmarked(SIDE / 2)[1] < 40);
	CheckColour(unmarked(SIDE * 3 / 2), KNOWN);

	const auto marked = panels.Draw(true, pictures);
	for (uint32_t place = 0; place < 4; ++place) {
		INFO("square " << place);
		CheckColour(marked(place * SIDE + SIDE / 2), KNOWN);
	}

	// The sampler a panel chose holds for a decoded picture and past it.
	const auto edges = panels.Draw(true, [&](ImDrawList &list) {
		const ImGuiPlatformIO &platform = ImGui::GetPlatformIO();
		Square(list, 0, panels.Handle("edge"));
		list.AddCallback(platform.DrawCallback_SetSamplerNearest, nullptr);
		Square(list, 1, panels.Handle("edge"));
		Square(list, 2, panels.Handle("ready"));
		Square(list, 3, panels.Handle("edge"));
		list.AddCallback(platform.DrawCallback_SetSamplerLinear, nullptr);
	});
	CHECK(edges(SIDE / 2 - 2)[1] < KNOWN[1] - 10);
	CheckColour(edges(SIDE + SIDE / 2 - 2), KNOWN);
	CheckColour(edges(SIDE * 2 + SIDE / 2), KNOWN);
	CheckColour(edges(SIDE * 3 + SIDE / 2 - 2), KNOWN);
	CheckColour(edges(SIDE * 3 + SIDE / 2 + 2), BLACK);

	// A picture that is replaced is a new texture, and the marking follows it.
	REQUIRE(panels.Render.DropTexture(Name("colour")));
	REQUIRE(panels.Render.AddTexture(Name("colour"), Picture(TextureFormat::RGBA8)));
	CheckColour(panels.Draw(true, pictures)(SIDE / 2), KNOWN);
}
