#include "PlatformWindows.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <imgui.h>
#include <map>
#include <set>
#include <vector>

TEST_SUITE_ID("engine.ui.platformwindows")

namespace {
	// Stand-ins for the SDL3 platform backend and the SDL GPU renderer backend,
	// reduced to what decides window lifetime. Windows are ids. The platform
	// side parents a viewport's window to its parent viewport's window and,
	// like `SDL_DestroyWindow`, destroying a window destroys its children. The
	// renderer side claims a window on create and releases it on destroy only
	// if the window still exists, as the GPU backend's id lookup does: a claim
	// on a window that is already gone stays behind.
	struct FakeBackends {
		std::map<uintptr_t, uintptr_t> Parents; // live window -> parent window, 0 for none
		std::set<uintptr_t> Claimed;
		uintptr_t NextWindow = 100;
		int FailedReleases = 0;

		void Destroy(uintptr_t window) {
			std::vector<uintptr_t> children;
			for (const auto &[child, parent] : Parents)
				if (parent == window) children.push_back(child);
			for (const uintptr_t child : children)
				Destroy(child);
			Parents.erase(window);
		}
	};
	FakeBackends *Backends = nullptr;

	uintptr_t WindowOf(const ImGuiViewport *viewport) {
		return viewport == nullptr ? 0 : reinterpret_cast<uintptr_t>(viewport->PlatformHandle);
	}

	void CreatePlatformWindow(ImGuiViewport *viewport) {
		const uintptr_t window = Backends->NextWindow++;
		Backends->Parents[window] = WindowOf(viewport->ParentViewport);
		viewport->PlatformHandle = reinterpret_cast<void *>(window);
		viewport->PlatformUserData = viewport->PlatformHandle;
	}

	void UpdatePlatformWindow(ImGuiViewport *viewport) {
		if (const auto live = Backends->Parents.find(WindowOf(viewport)); live != Backends->Parents.end())
			live->second = WindowOf(viewport->ParentViewport);
	}

	void DestroyPlatformWindow(ImGuiViewport *viewport) {
		Backends->Destroy(WindowOf(viewport));
		viewport->PlatformUserData = viewport->PlatformHandle = nullptr;
	}

	void CreateRendererWindow(ImGuiViewport *viewport) {
		Backends->Claimed.insert(WindowOf(viewport));
		viewport->RendererUserData = reinterpret_cast<void *>(1);
	}

	void DestroyRendererWindow(ImGuiViewport *viewport) {
		if (viewport->RendererUserData != nullptr) {
			if (Backends->Parents.contains(WindowOf(viewport))) {
				Backends->Claimed.erase(WindowOf(viewport));
			} else {
				Backends->FailedReleases++;
			}
		}
		viewport->RendererUserData = nullptr;
	}

	void ShowWindow(ImGuiViewport *) {}
	void SetWindowTitle(ImGuiViewport *, const char *) {}
	void SetWindowPos(ImGuiViewport *, ImVec2) {}
	ImVec2 GetWindowPos(ImGuiViewport *viewport) {
		return viewport->Pos;
	}
	void SetWindowSize(ImGuiViewport *, ImVec2) {}
	ImVec2 GetWindowSize(ImGuiViewport *viewport) {
		return viewport->Size;
	}
}

TEST_CASE(
	"closing a detached menu with its tooltip open releases both windows' claims", "[ui][headless][viewports]"
) {
	FakeBackends backends;
	Backends = &backends;
	ImGuiContext *previous = ImGui::GetCurrentContext();
	ImGuiContext *context = ImGui::CreateContext();
	ImGui::SetCurrentContext(context);
	ImGuiIO &io = ImGui::GetIO();
	io.IniFilename = nullptr;
	io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
	io.BackendFlags |= ImGuiBackendFlags_PlatformHasViewports | ImGuiBackendFlags_RendererHasViewports |
					   ImGuiBackendFlags_HasParentViewport;
	io.DisplaySize = ImVec2(640, 480);
	io.Fonts->Build();

	ImGuiPlatformIO &platform = ImGui::GetPlatformIO();
	platform.Platform_CreateWindow = CreatePlatformWindow;
	platform.Platform_UpdateWindow = UpdatePlatformWindow;
	platform.Platform_DestroyWindow = DestroyPlatformWindow;
	platform.Platform_ShowWindow = ShowWindow;
	platform.Platform_SetWindowTitle = SetWindowTitle;
	platform.Platform_SetWindowPos = SetWindowPos;
	platform.Platform_GetWindowPos = GetWindowPos;
	platform.Platform_SetWindowSize = SetWindowSize;
	platform.Platform_GetWindowSize = GetWindowSize;
	platform.Renderer_CreateWindow = CreateRendererWindow;
	platform.Renderer_DestroyWindow = DestroyRendererWindow;
	ImGuiPlatformMonitor monitor;
	monitor.MainSize = monitor.WorkSize = ImVec2(1920, 1080);
	platform.Monitors.push_back(monitor);
	backends.Parents[1] = 0;
	ImGui::GetMainViewport()->PlatformHandle = reinterpret_cast<void *>(uintptr_t{1});
	engine::ui::platform_windows_detail::GuardPlatformWindowDestruction();

	// One frame of Studio's View menu. Open, it is a detached window over a
	// small Studio window with the hovered item's tooltip detached from it,
	// parented to the menu the way imgui parents a tooltip to its menu.
	const auto frame = [&](bool menuOpen) {
		ImGui::NewFrame();
		if (menuOpen) {
			ImGuiWindowClass detached;
			detached.ViewportFlagsOverrideSet = ImGuiViewportFlags_NoAutoMerge;
			ImGui::SetNextWindowClass(&detached);
			ImGui::SetNextWindowPos(ImVec2(500, 20));
			ImGui::SetNextWindowSize(ImVec2(240, 900));
			ImGui::Begin("View");
			const ImGuiID menu = ImGui::GetWindowViewport()->ID;
			ImGui::TextUnformatted("Lock Virtual Camera");
			ImGui::TextUnformatted("Show Active LOD");
			ImGui::End();

			ImGuiWindowClass tooltip = detached;
			tooltip.ParentViewportId = menu;
			ImGui::SetNextWindowClass(&tooltip);
			ImGui::SetNextWindowPos(ImVec2(520, 940));
			ImGui::SetNextWindowSize(ImVec2(300, 60));
			ImGui::Begin("Tooltip");
			ImGui::TextUnformatted("Freezes a virtual camera where the view is now.");
			ImGui::End();
		}
		ImGui::Render();
		ImGui::UpdatePlatformWindows();
	};

	// Lock Virtual Camera, then Show Active LOD on, off and on: each is the
	// menu opened, an item clicked with a tooltip up, and the menu closed.
	for (const char *step : {"lock virtual camera", "active lod on", "active lod off", "active lod on"}) {
		INFO(step);
		frame(true);
		frame(true);
		REQUIRE(backends.Claimed.size() == 2);
		REQUIRE(backends.Parents.size() == 3);

		frame(false);
		CHECK(backends.FailedReleases == 0);
		CHECK(backends.Claimed.empty());
		CHECK(backends.Parents.size() == 1);
	}

	ImGui::DestroyPlatformWindows();
	ImGui::DestroyContext(context);
	ImGui::SetCurrentContext(previous);
	Backends = nullptr;
}
