#include "PlatformWindows.hpp"

#include <imgui.h>
#include <imgui_internal.h>

namespace engine::ui::platform_windows_detail {
	namespace {
		// The backend's own destroy step. One per process: every context uses
		// the same SDL3 backend function.
		void (*BackendDestroyWindow)(ImGuiViewport *) = nullptr;

		void DestroyWindowKeepingChildren(ImGuiViewport *viewport) {
			// Every viewport, not `PlatformIO::Viewports`: that list holds only
			// this frame's active ones, and a child retiring in the same frame
			// as its parent is exactly the one that must move.
			ImGuiPlatformIO &platform = ImGui::GetPlatformIO();
			for (ImGuiViewportP *child : GImGui->Viewports) {
				if (child == viewport || child->ParentViewport != viewport || !child->PlatformWindowCreated) {
					continue;
				}
				// The backend applies a parent change in its update step, the
				// same way it follows a window that changes parent between frames.
				child->ParentViewport = viewport->ParentViewport;
				child->ParentViewportId = viewport->ParentViewportId;
				if (platform.Platform_UpdateWindow != nullptr) platform.Platform_UpdateWindow(child);
			}
			if (BackendDestroyWindow != nullptr) BackendDestroyWindow(viewport);
		}
	}

	void GuardPlatformWindowDestruction() {
		ImGuiPlatformIO &platform = ImGui::GetPlatformIO();
		if (platform.Platform_DestroyWindow == nullptr ||
			platform.Platform_DestroyWindow == DestroyWindowKeepingChildren) {
			return;
		}
		BackendDestroyWindow = platform.Platform_DestroyWindow;
		platform.Platform_DestroyWindow = DestroyWindowKeepingChildren;
	}
}
