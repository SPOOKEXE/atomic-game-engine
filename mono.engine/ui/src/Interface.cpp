#include "DrawSignature.hpp"
#include "EncodedImages.hpp"
#include "PlatformWindows.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/render/interface/InterfacePass.hpp>
#include <engine/ui/Fonts.hpp>
#include <engine/ui/GuiPainter.hpp>
#include <engine/ui/Interface.hpp>
#include <engine/ui/Theme.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <backends/imgui_impl_sdl3.h>
#include <backends/imgui_impl_sdlgpu3.h>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <imgui.h>
#include <string>
#include <vector>

// SDL's ImGui backend intentionally exports this mapper for other hosts.
ImGuiKey ImGui_ImplSDL3_KeyEventToImGuiKey(SDL_Keycode keycode, SDL_Scancode scancode);

namespace engine::ui {
	namespace {
		class ScopedContext final {
		  public:
			explicit ScopedContext(ImGuiContext *context) : Previous(ImGui::GetCurrentContext()) {
				ImGui::SetCurrentContext(context);
			}
			~ScopedContext() {
				ImGui::SetCurrentContext(Previous);
			}
			ScopedContext(const ScopedContext &) = delete;
			ScopedContext &operator=(const ScopedContext &) = delete;

		  private:
			ImGuiContext *Previous;
		};

		void ApplyHeadlessEvent(const SDL_Event &event) {
			ImGuiIO &io = ImGui::GetIO();
			switch (event.type) {
			case SDL_EVENT_MOUSE_MOTION:
				io.AddMousePosEvent(event.motion.x, event.motion.y);
				break;
			case SDL_EVENT_MOUSE_BUTTON_DOWN:
			case SDL_EVENT_MOUSE_BUTTON_UP: {
				const int button = event.button.button == SDL_BUTTON_RIGHT	  ? 1
								   : event.button.button == SDL_BUTTON_MIDDLE ? 2
																			  : 0;
				io.AddMouseButtonEvent(button, event.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
				break;
			}
			case SDL_EVENT_MOUSE_WHEEL:
				io.AddMouseWheelEvent(event.wheel.x, event.wheel.y);
				break;
			case SDL_EVENT_TEXT_INPUT:
				io.AddInputCharactersUTF8(event.text.text);
				break;
			case SDL_EVENT_KEY_DOWN:
			case SDL_EVENT_KEY_UP: {
				const bool down = event.type == SDL_EVENT_KEY_DOWN;
				io.AddKeyEvent(ImGuiMod_Shift, down && (event.key.mod & SDL_KMOD_SHIFT) != 0);
				io.AddKeyEvent(ImGuiMod_Ctrl, down && (event.key.mod & SDL_KMOD_CTRL) != 0);
				io.AddKeyEvent(ImGuiMod_Alt, down && (event.key.mod & SDL_KMOD_ALT) != 0);
				io.AddKeyEvent(ImGuiMod_Super, down && (event.key.mod & SDL_KMOD_GUI) != 0);
				const ImGuiKey key = ImGui_ImplSDL3_KeyEventToImGuiKey(event.key.key, event.key.scancode);
				if (key != ImGuiKey_None) io.AddKeyEvent(key, down);
				break;
			}
			default:
				break;
			}
		}

	}

	struct Interface::Impl {
		struct PendingEvent {
			SDL_Event Event{};
			std::string Text;
		};
		std::vector<PendingEvent> HeadlessEvents;
		std::vector<PendingEvent> AutomationEvents;

		render::InterfacePass Spatial;
		bool SpatialReady = false;
		double SpatialSeconds = 0.0;
		ImGuiContext *Context = nullptr;

		// Whether the backends are running. False headless, where the context
		// exists and nothing draws it.
		bool Drawable = false;

		// Whose textures `Encoded` shows in their own colours. Null headless.
		render::Renderer *Host = nullptr;
		encoded_images_detail::EncodedImages Encoded;

		// What the display size is, when there is no window to ask.
		ImVec2 Display{0.0f, 0.0f};

		// Held for the lifetime of the context. imgui stores the pointer rather
		// than the string and writes the file from its own timer, so a
		// temporary here is a use-after-free that only fires once the layout
		// has been idle for the auto-save interval.
		std::string LayoutPath;

		// This frame's draw data, produced by `End` and consumed by the two
		// hook calls. Null between frames, which is what makes a renderer that
		// calls the hook without a frame having been built a no-op rather than
		// a crash.
		ImDrawData *Draw = nullptr;
		uint64_t DrawSignature = 0;
		uint64_t UploadedSignature = 0;
		bool UploadedSignatureValid = false;

		bool Ready = false;
	};

	Interface::Interface() : State(std::make_unique<Impl>()) {}

	Interface::~Interface() {
		Shutdown();
	}

	bool
	Interface::Initialise(render::Renderer &renderer, SDL_Window *window, const InterfaceSettings &settings) {
		if (State->Ready) {
			ImGui::SetCurrentContext(State->Context);
			return true;
		}

		// A window decides whether anything is *drawn*. Everything else - the
		// context, the fonts, the theme, every panel's code - happens either way.
		const bool drawable = window != nullptr;

		const render::BackendHandles backend = renderer.Backend();
		if (drawable && backend.Device == nullptr) {
			ENGINE_ERROR("ui::Interface needs an initialised renderer with a window");
			return false;
		}

		IMGUI_CHECKVERSION();
		ImGuiContext *previous = ImGui::GetCurrentContext();
		State->Context = ImGui::CreateContext();
		if (State->Context == nullptr) {
			return false;
		}

		// CreateContext preserves a foreign current context. Configure only ours.
		ImGui::SetCurrentContext(State->Context);
		const auto discardContext = [&] {
			ImGui::DestroyContext(State->Context);
			State->Context = nullptr;
			ImGui::SetCurrentContext(previous);
			State->LayoutPath.clear();
		};
		ImGuiIO &io = ImGui::GetIO();

		// **Keyboard navigation on, gamepad navigation off.** An editor is
		// driven by a keyboard and a mouse, and the gamepad mapping steals the
		// arrow keys from a text field the moment a controller is plugged in -
		// which reads as the script editor being broken by unrelated hardware.
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

		if (settings.Docking) {
			io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
		}
		if (drawable && settings.PlatformWindows) {
			io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
		}

		// **A panel takes focus from a click, not from the window manager.** By
		// default imgui focuses a detached panel whenever the desktop focuses
		// its window, and a focus-follows-mouse desktop does that on hover. The
		// panel under the pointer would then take the keyboard and, in Studio,
		// the inspectors.
		io.ConfigViewportsPlatformFocusSetsImGuiFocus = false;

		if (settings.LayoutPath.empty()) {
			// Null rather than the default "imgui.ini", so a program that said
			// nothing writes nothing rather than dropping a file wherever it
			// was started from.
			io.IniFilename = nullptr;
		} else {
			State->LayoutPath = settings.LayoutPath;
			io.IniFilename = State->LayoutPath.c_str();
		}

		// **Before the first frame, which is the whole requirement.** imgui
		// loads the ini lazily on the first `NewFrame`, so a settings handler
		// registered any later has already had its lines skipped as belonging
		// to nobody - and the chosen palette would then silently reset on
		// every start.
		InstallThemeSettings();

		// **Real faces, rasterised at the scale rather than stretched.** imgui's
		// built-in font is a 13px bitmap: proportional, unhinted, and with no
		// monospace companion - fine for a debug overlay and wrong for something
		// somebody reads all day. `ui::LoadFonts` is the table of what is
		// vendored; a missing file leaves the built-in in place and says so
		// once, because an editor that refused to open over a font would be
		// worse than one that opens ugly.
		const float scale = settings.Scale > 0.0f ? settings.Scale : 1.0f;
		io.FontGlobalScale = 1.0f;

		if (!LoadFonts(scale)) {
			ImFontConfig font;
			font.SizePixels = 13.0f * scale;
			io.Fonts->AddFontDefault(&font);
		}

		ApplyEditorTheme(scale);

		if (drawable && !renderer.OpenInterface(State->Spatial, 16.0f * scale)) {
			ENGINE_ERROR("ui::Interface could not initialise the spatial GUI pass");
			discardContext();
			return false;
		}
		State->Spatial.SetImageSource([this, &renderer](const core::Name &name) {
			render::InterfaceImage image;
			image.Texture = renderer.TextureHandle(name);
			image.SampledSRGB = renderer.TextureSamplesSRGB(name);
			if (image.Texture == nullptr) {
				return image;
			}
			image.Cell = renderer.TextureCell(name, State->SpatialSeconds);
			(void)renderer.TextureSize(name, image.Width, image.Height);
			return image;
		});

		State->Display = ImVec2(
			static_cast<float>(std::max(settings.DisplayWidth, 1)),
			static_cast<float>(std::max(settings.DisplayHeight, 1))
		);

		if (!drawable) {
			// The context is live and nothing will draw it. The display size the
			// platform backend would have reported is supplied here and in
			// `Begin`, because a zero-sized display clips every panel to nothing
			// - which looks exactly like the panels not running.
			io.DisplaySize = State->Display;
			io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);

			// The atlas is normally built by the renderer backend. Nothing will,
			// and `NewFrame` asserts on an atlas that has not been.
			io.Fonts->Build();

			// The windowed SDL GPU backend honours `ImDrawCmd::VtxOffset`, so a
			// panel may build more than 65,536 vertices there. Declaring the same
			// here keeps a headless run from aborting on lists a window draws.
			io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;

			State->Ready = true;
			State->Drawable = false;
			return true;
		}

		if (!ImGui_ImplSDL3_InitForSDLGPU(window)) {
			ENGINE_ERROR("ImGui_ImplSDL3_InitForSDLGPU failed");
			State->Spatial.Shutdown();
			discardContext();
			return false;
		}
		// A closing menu must not take its tooltip's window with it while the
		// GPU backend still holds that window. See `PlatformWindows.hpp`.
		platform_windows_detail::GuardPlatformWindowDestruction();

		ImGui_ImplSDLGPU3_InitInfo info{};
		info.Device = static_cast<SDL_GPUDevice *>(backend.Device);
		info.ColorTargetFormat = static_cast<SDL_GPUTextureFormat>(backend.ColourFormat);
		info.MSAASamples = SDL_GPU_SAMPLECOUNT_1;
		// The host paces the interface. A vblank wait for every detached panel
		// would add another display deadline while dragging between windows.
		if (SDL_WindowSupportsGPUPresentMode(info.Device, window, SDL_GPU_PRESENTMODE_IMMEDIATE)) {
			info.PresentMode = SDL_GPU_PRESENTMODE_IMMEDIATE;
		}

		if (!ImGui_ImplSDLGPU3_Init(&info)) {
			ENGINE_ERROR("ImGui_ImplSDLGPU3_Init failed");
			ImGui_ImplSDL3_Shutdown();
			State->Spatial.Shutdown();
			discardContext();
			return false;
		}
		State->Host = &renderer;
		State->Encoded.Initialise(backend);

		State->Ready = true;
		State->Drawable = true;
		if (settings.PlatformWindows && (io.BackendFlags & ImGuiBackendFlags_PlatformHasViewports) == 0) {
			io.ConfigFlags &= ~ImGuiConfigFlags_ViewportsEnable;
			ENGINE_WARN("this display backend cannot place detached interface windows on other screens");
		}
		return true;
	}

	void Interface::Shutdown() {
		if (!State->Ready) {
			return;
		}

		ImGuiContext *previous = ImGui::GetCurrentContext();
		ImGui::SetCurrentContext(State->Context);

		if (State->Drawable) {
			// Only what was started. Shutting down a backend that never
			// initialised is an assertion inside imgui rather than a no-op.
			ShutdownBackends();
		}
		State->Spatial.Shutdown();
		ShutdownGuiPainter();

		ImGui::DestroyContext(State->Context);
		ImGui::SetCurrentContext(previous == State->Context ? nullptr : previous);
		State->LayoutPath.clear();

		State->Context = nullptr;
		State->Draw = nullptr;
		State->DrawSignature = 0;
		State->UploadedSignature = 0;
		State->UploadedSignatureValid = false;
		State->HeadlessEvents.clear();
		State->AutomationEvents.clear();
		State->Ready = false;
		State->Drawable = false;
	}

	void Interface::ShutdownBackends() {
		// Renderer backend first, platform backend second, context last. The
		// reverse of construction, and it matters: the renderer backend
		// releases GPU objects it registered with the context, so destroying
		// the context first leaves them to be freed by a device that has been
		// told nothing about them.
		State->Encoded.Shutdown();
		State->Host = nullptr;
		ImGui_ImplSDLGPU3_Shutdown();
		ImGui_ImplSDL3_Shutdown();
	}

	bool Interface::IsDrawable() const {
		return State->Drawable;
	}

	void Interface::ProcessEvent(const SDL_Event &event) {
		if (!State->Ready) {
			return;
		}
		const ScopedContext context(State->Context);
		if (State->Drawable) {
			ImGui_ImplSDL3_ProcessEvent(&event);
			return;
		}
		switch (event.type) {
		case SDL_EVENT_MOUSE_MOTION:
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
		case SDL_EVENT_MOUSE_BUTTON_UP:
		case SDL_EVENT_MOUSE_WHEEL:
		case SDL_EVENT_TEXT_INPUT:
		case SDL_EVENT_KEY_DOWN:
		case SDL_EVENT_KEY_UP:
			break;
		default:
			return;
		}
		auto &pending = State->HeadlessEvents.emplace_back();
		pending.Event = event;
		if (event.type == SDL_EVENT_TEXT_INPUT) {
			pending.Text = event.text.text == nullptr ? "" : event.text.text;
			pending.Event.text.text = nullptr;
		}
	}

	void Interface::QueueAutomationEvent(const SDL_Event &event) {
		if (!State->Ready) return;
		const ScopedContext context(State->Context);
		auto &pending = State->AutomationEvents.emplace_back();
		pending.Event = event;
		if (State->Drawable && event.type == SDL_EVENT_MOUSE_MOTION &&
			(ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) != 0) {
			if (SDL_Window *window = SDL_GetWindowFromID(event.motion.windowID); window != nullptr) {
				int x = 0;
				int y = 0;
				SDL_GetWindowPosition(window, &x, &y);
				pending.Event.motion.x += static_cast<float>(x);
				pending.Event.motion.y += static_cast<float>(y);
			}
		}
		if (event.type == SDL_EVENT_TEXT_INPUT) {
			pending.Text = event.text.text == nullptr ? "" : event.text.text;
			pending.Event.text.text = nullptr;
		}
	}

	void Interface::Begin(float frameSeconds) {
		// Four spans over one frame of imgui rather than one, because the
		// four cost different things: `Begin` and `End` are layout and
		// vertex generation on the CPU, `Prepare` uploads them, and
		// `Record` binds. The editor's `build interface` span covered all
		// of it and could not tell a heavy panel from a heavy upload.
		ENGINE_PROFILE_CAT("ui.begin", core::ProfileCategory::Render);

		if (!State->Ready) {
			return;
		}
		ImGui::SetCurrentContext(State->Context);

		if (State->Drawable) {
			ImGui_ImplSDLGPU3_NewFrame();
			ImGui_ImplSDL3_NewFrame();
		} else {
			// What the platform backend would have supplied. Held rather than
			// recomputed, so a headless run's layout is the same every frame and
			// therefore the same on two runs.
			ImGuiIO &headless = ImGui::GetIO();
			headless.DisplaySize = State->Display;
			headless.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
			for (auto &pending : State->HeadlessEvents) {
				if (pending.Event.type == SDL_EVENT_TEXT_INPUT)
					pending.Event.text.text = pending.Text.c_str();
				ApplyHeadlessEvent(pending.Event);
			}
			State->HeadlessEvents.clear();
		}
		for (auto &pending : State->AutomationEvents) {
			if (pending.Event.type == SDL_EVENT_TEXT_INPUT) pending.Event.text.text = pending.Text.c_str();
			ApplyHeadlessEvent(pending.Event);
		}
		State->AutomationEvents.clear();

		// **The delta is overwritten after `NewFrame`, not before it.** The
		// SDL3 backend reads a wall clock and assigns `io.DeltaTime` itself, so
		// setting it first is a value that is thrown away. Passing it in is
		// what makes a fixed-step or headless driver produce the same frames
		// every run - the same rule `world::Driver` and `net` already hold.
		ImGui::NewFrame();
		ImGui::GetIO().DeltaTime = frameSeconds > 0.0f ? frameSeconds : 1.0f / 60.0f;
	}

	void Interface::End() {
		// Where imgui turns a frame of widgets into vertices, so this is
		// the span that scales with how much is on screen.
		ENGINE_PROFILE_CAT("ui.end", core::ProfileCategory::Render);

		if (!State->Ready) {
			return;
		}
		ImGui::SetCurrentContext(State->Context);

		ImGui::Render();
		State->Draw = ImGui::GetDrawData();
		if (State->Host != nullptr) {
			ENGINE_PROFILE_CAT("ui.encoded images", core::ProfileCategory::Render);
			State->Encoded.Mark(*State->Host);
		}
		{
			ENGINE_PROFILE_CAT("ui.signature", core::ProfileCategory::Render);
			ENGINE_DELTA("ui.draws.sign");
			State->DrawSignature = draw_signature_detail::DrawGeometrySignature(State->Draw);
		}
	}

	uint64_t Interface::Signature() const {
		return State->DrawSignature;
	}

	void Interface::PresentPlatformWindows() {
		if (!State->Drawable) return;
		const ScopedContext context(State->Context);
		if ((ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) == 0) {
			return;
		}
		ENGINE_PROFILE_CAT("ui.platform windows", core::ProfileCategory::Render);
		ImGui::UpdatePlatformWindows();
		if (!HasPlatformWindows()) return;
		ImGui::RenderPlatformWindowsDefault(nullptr, State->Host->Backend().Device);
		// Secondary windows upload into the backend's shared geometry buffers.
		// The main overlay must restore its vertices even if its chrome stayed still.
		State->UploadedSignatureValid = false;
	}

	bool Interface::HasPlatformWindows() const {
		if (!State->Drawable) return false;
		const ScopedContext context(State->Context);
		return (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) != 0 &&
			   ImGui::GetPlatformIO().Viewports.Size > 1;
	}

	bool Interface::HasFocus() const {
		if (!State->Drawable) return true;
		SDL_Window *focused = SDL_GetKeyboardFocus();
		if (focused == nullptr) return false;
		const ScopedContext context(State->Context);
		const auto id = reinterpret_cast<void *>(static_cast<intptr_t>(SDL_GetWindowID(focused)));
		return ImGui::FindViewportByPlatformHandle(id) != nullptr;
	}

	bool Interface::WantsMouse() const {
		if (!State->Ready) return false;
		const ScopedContext context(State->Context);
		return ImGui::GetIO().WantCaptureMouse;
	}

	bool Interface::WantsKeyboard() const {
		if (!State->Ready) return false;
		const ScopedContext context(State->Context);
		return ImGui::GetIO().WantCaptureKeyboard;
	}

	bool Interface::WantsText() const {
		if (!State->Ready) return false;
		const ScopedContext context(State->Context);
		return ImGui::GetIO().WantTextInput;
	}

	render::OverlayRecordStatus Interface::LayerAvailability(render::OverlayLayer layer) const {
		return layer == render::OverlayLayer::Spatial ? State->Spatial.LayerAvailability(layer)
													  : render::OverlayRecordStatus::Unknown;
	}

	render::OverlayLayerContent Interface::LayerContent(render::OverlayLayer layer) const {
		return layer == render::OverlayLayer::Spatial ? State->Spatial.LayerContent(layer)
													  : render::OverlayLayerContent::Unknown;
	}

	bool Interface::Prepare(void *commandBuffer) {
		ENGINE_PROFILE_CAT("ui.prepare", core::ProfileCategory::Render);
		State->SpatialReady = false;

		if (!State->Ready || commandBuffer == nullptr) {
			return false;
		}
		const ScopedContext context(State->Context);
		const bool spatial = State->Spatial.Prepare(commandBuffer);
		State->SpatialReady = spatial;
		if (!State->Drawable) {
			return spatial;
		}
		if (State->Draw == nullptr) {
			return spatial;
		}

		// A minimised window produces a frame with no area, and the backend
		// asserts on one rather than skipping it.
		if (State->Draw->DisplaySize.x <= 0.0f || State->Draw->DisplaySize.y <= 0.0f) {
			return spatial;
		}

		bool texturesChanged = false;
		if (State->Draw->Textures != nullptr) {
			for (const ImTextureData *texture : *State->Draw->Textures) {
				texturesChanged = texturesChanged || texture->Status != ImTextureStatus_OK;
			}
		}
		if (!State->UploadedSignatureValid || State->UploadedSignature != State->DrawSignature ||
			texturesChanged) {
			ENGINE_DELTA("ui.draws.upload");
			ImGui_ImplSDLGPU3_PrepareDrawData(
				State->Draw, static_cast<SDL_GPUCommandBuffer *>(commandBuffer)
			);
			State->UploadedSignature = State->DrawSignature;
			State->UploadedSignatureValid = true;
		}
		return true;
	}

	uint32_t Interface::RecordWorld(
		const render::WorldInterfaceCapture &capture, bool alwaysOnTop, render::WorldColourTarget target
	) {
		return State->Spatial.RecordWorld(capture, alwaysOnTop, target);
	}

	std::optional<uint64_t> Interface::WorldContent(const render::InterfaceSight *sight) {
		return State->Spatial.WorldContent(sight);
	}

	uint64_t Interface::CameraPictures(const render::InterfaceSight *sight) {
		return State->Spatial.CameraPictures(sight);
	}

	render::OverlayRecordStatus Interface::RecordWorldChecked(
		const render::WorldInterfaceCapture &capture,
		bool alwaysOnTop,
		render::WorldColourTarget target,
		uint32_t &draws
	) {
		if (!State->SpatialReady) {
			draws = RecordWorld(capture, alwaysOnTop, target);
			return render::OverlayRecordStatus::Failed;
		}
		return State->Spatial.RecordWorldChecked(capture, alwaysOnTop, target, draws);
	}

	void Interface::Record(void *commandBuffer, void *renderPass) {
		ENGINE_PROFILE_CAT("ui.record", core::ProfileCategory::Render);

		if (!State->Ready || !State->Drawable || State->Draw == nullptr) {
			return;
		}
		const ScopedContext context(State->Context);

		encoded_images_detail::RecordDrawData(
			*State->Draw,
			static_cast<SDL_GPUCommandBuffer *>(commandBuffer),
			static_cast<SDL_GPURenderPass *>(renderPass)
		);
	}
}
