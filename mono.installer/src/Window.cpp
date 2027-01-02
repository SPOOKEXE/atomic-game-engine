#include <engine/core/Log.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <backends/imgui_impl_sdl3.h>
#include <backends/imgui_impl_sdlgpu3.h>
#include <imgui.h>
#include <installer/EmbeddedFont.hpp>
#include <installer/Window.hpp>

namespace installer {
	namespace {

		// Dear ImGui settles over a few frames after input, so those come at once.
		// After them a frame four times a second keeps progress text moving.
		constexpr int SETTLE_FRAMES = 5;
		constexpr int SETTLE_WAIT_MILLISECONDS = 16;
		constexpr int IDLE_WAIT_MILLISECONDS = 250;
		constexpr float TEXT_PIXELS = 15.0f;

		// Every format Dear ImGui's backend carries its own shaders in. SDL picks
		// a driver that reads one of them: Direct3D 12 or Vulkan on Windows,
		// Vulkan on Linux, Metal on macOS.
		constexpr SDL_GPUShaderFormat SHADER_FORMATS = SDL_GPU_SHADERFORMAT_SPIRV |
													   SDL_GPU_SHADERFORMAT_DXBC | SDL_GPU_SHADERFORMAT_MSL |
													   SDL_GPU_SHADERFORMAT_METALLIB;

		ImVec4 Grey(int value) {
			const float level = static_cast<float>(value) / 255.0f;
			return ImVec4(level, level, level, 1.0f);
		}

		// Black, hairline borders, square corners and one accent.
		void ApplyStyle(float scale) {
			ImGuiStyle &style = ImGui::GetStyle();
			style = ImGuiStyle();
			ImGui::StyleColorsDark(&style);
			style.WindowPadding = ImVec2(12.0f, 12.0f);
			style.FramePadding = ImVec2(8.0f, 4.0f);
			style.ItemSpacing = ImVec2(8.0f, 6.0f);
			style.WindowBorderSize = 0.0f;
			style.FrameBorderSize = 1.0f;
			style.FrameRounding = 2.0f;
			style.PopupRounding = 2.0f;
			style.TabRounding = 0.0f;
			style.ScrollbarRounding = 0.0f;
			style.GrabRounding = 2.0f;

			const ImVec4 accent(0.231f, 0.510f, 0.965f, 1.0f);
			ImVec4 *colours = style.Colors;
			colours[ImGuiCol_Text] = Grey(255);
			colours[ImGuiCol_TextDisabled] = Grey(150);
			colours[ImGuiCol_WindowBg] = Grey(0);
			colours[ImGuiCol_PopupBg] = Grey(12);
			colours[ImGuiCol_Border] = Grey(38);
			colours[ImGuiCol_Separator] = Grey(38);
			colours[ImGuiCol_FrameBg] = Grey(12);
			colours[ImGuiCol_FrameBgHovered] = Grey(24);
			colours[ImGuiCol_FrameBgActive] = Grey(32);
			colours[ImGuiCol_Button] = Grey(20);
			colours[ImGuiCol_ButtonHovered] = Grey(36);
			colours[ImGuiCol_ButtonActive] = accent;
			colours[ImGuiCol_Header] = Grey(28);
			colours[ImGuiCol_HeaderHovered] = Grey(36);
			colours[ImGuiCol_HeaderActive] = accent;
			colours[ImGuiCol_Tab] = Grey(0);
			colours[ImGuiCol_TabHovered] = Grey(36);
			colours[ImGuiCol_TabSelected] = Grey(24);
			colours[ImGuiCol_TabSelectedOverline] = accent;
			colours[ImGuiCol_CheckMark] = accent;
			colours[ImGuiCol_PlotHistogram] = accent;
			colours[ImGuiCol_NavCursor] = accent;
			style.ScaleAllSizes(scale);
		}

	} // namespace

	Window::~Window() {
		if (Device != nullptr) SDL_WaitForGPUIdle(Device);
		if (Backends) {
			ImGui_ImplSDLGPU3_Shutdown();
			ImGui_ImplSDL3_Shutdown();
		}
		if (Context) ImGui::DestroyContext();
		if (Claimed) SDL_ReleaseWindowFromGPUDevice(Device, Handle);
		if (Device != nullptr) SDL_DestroyGPUDevice(Device);
		if (Handle != nullptr) SDL_DestroyWindow(Handle);
		SDL_Quit();
	}

	bool Window::Open(
		const std::string &title, int width, int height, float scale, bool headless, std::string &error
	) {
		if (scale <= 0.0f) scale = 1.0f;
		IMGUI_CHECKVERSION();
		ImGui::CreateContext();
		Context = true;
		ImGuiIO &io = ImGui::GetIO();
		io.IniFilename = nullptr;
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
		ImFontConfig font;
		font.FontDataOwnedByAtlas = false;
		// Dear ImGui takes a mutable pointer and leaves the bytes alone when it
		// does not own them.
		io.Fonts->AddFontFromMemoryTTF(
			const_cast<unsigned char *>(INTERFACE_FONT),
			static_cast<int>(INTERFACE_FONT_SIZE),
			TEXT_PIXELS * scale,
			&font
		);
		ApplyStyle(scale);

		if (headless) {
			io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
			// A renderer backend normally builds the atlas, and `NewFrame`
			// asserts on one that nobody built.
			io.Fonts->Build();
			return true;
		}

		const auto failed = [&error](const char *call) {
			error = std::string(call) + ": " + SDL_GetError();
			return false;
		};
		if (!SDL_Init(SDL_INIT_VIDEO)) return failed("SDL_Init");
		Handle = SDL_CreateWindow(
			title.c_str(), width, height, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY
		);
		if (Handle == nullptr) return failed("SDL_CreateWindow");
		Device = SDL_CreateGPUDevice(SHADER_FORMATS, false, nullptr);
		if (Device == nullptr) return failed("SDL_CreateGPUDevice");
		Claimed = SDL_ClaimWindowForGPUDevice(Device, Handle);
		if (!Claimed) return failed("SDL_ClaimWindowForGPUDevice");

		if (!ImGui_ImplSDL3_InitForSDLGPU(Handle)) return failed("ImGui_ImplSDL3_InitForSDLGPU");
		ImGui_ImplSDLGPU3_InitInfo info{};
		info.Device = Device;
		info.ColorTargetFormat = SDL_GetGPUSwapchainTextureFormat(Device, Handle);
		info.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
		if (!ImGui_ImplSDLGPU3_Init(&info)) {
			ImGui_ImplSDL3_Shutdown();
			return failed("ImGui_ImplSDLGPU3_Init");
		}
		Backends = true;
		ENGINE_INFO("installer: drawing with {}", SDL_GetGPUDeviceDriver(Device));
		return true;
	}

	bool Window::Begin(float frameSeconds) {
		bool open = true;
		if (Backends) {
			SDL_Event event;
			bool pending = SDL_WaitEventTimeout(
				&event, Settling > 0 ? SETTLE_WAIT_MILLISECONDS : IDLE_WAIT_MILLISECONDS
			);
			Settling = pending ? SETTLE_FRAMES : std::max(Settling - 1, 0);
			while (pending) {
				ImGui_ImplSDL3_ProcessEvent(&event);
				if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
					open = false;
				pending = SDL_PollEvent(&event);
			}
			ImGui_ImplSDLGPU3_NewFrame();
			ImGui_ImplSDL3_NewFrame();
		} else if (frameSeconds > 0.0f) {
			ImGui::GetIO().DeltaTime = frameSeconds;
		}
		ImGui::NewFrame();
		return open;
	}

	void Window::End() {
		ImGui::Render();
		if (!Backends) return;
		SDL_GPUCommandBuffer *commands = SDL_AcquireGPUCommandBuffer(Device);
		if (commands == nullptr) {
			ENGINE_WARN("SDL_AcquireGPUCommandBuffer: {}", SDL_GetError());
			return;
		}
		// No texture is a minimised window, not a fault.
		SDL_GPUTexture *swapchain = nullptr;
		if (!SDL_WaitAndAcquireGPUSwapchainTexture(commands, Handle, &swapchain, nullptr, nullptr)) {
			ENGINE_WARN("SDL_WaitAndAcquireGPUSwapchainTexture: {}", SDL_GetError());
		}
		if (swapchain != nullptr) {
			ImDrawData *draw = ImGui::GetDrawData();
			ImGui_ImplSDLGPU3_PrepareDrawData(draw, commands);
			SDL_GPUColorTargetInfo target{};
			target.texture = swapchain;
			target.clear_color = SDL_FColor{0.0f, 0.0f, 0.0f, 1.0f};
			target.load_op = SDL_GPU_LOADOP_CLEAR;
			target.store_op = SDL_GPU_STOREOP_STORE;
			SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(commands, &target, 1, nullptr);
			ImGui_ImplSDLGPU3_RenderDrawData(draw, commands, pass);
			SDL_EndGPURenderPass(pass);
		}
		if (!SDL_SubmitGPUCommandBuffer(commands)) {
			ENGINE_WARN("SDL_SubmitGPUCommandBuffer: {}", SDL_GetError());
		}
	}

	void ShowStartupError(const std::string &message) {
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Atomic installer", message.c_str(), nullptr);
	}
}
