#pragma once

// Lifetime guard for imgui's detached platform windows.
//
// The SDL3 platform backend parents a popup or tooltip viewport's window to
// the window of the viewport that opened it, and `SDL_DestroyWindow` destroys
// every child with its parent. imgui retires a closed menu and its open
// tooltip in the same frame, parent first, so the tooltip's window died while
// the SDL GPU backend still held its claim. The release that followed found no
// window, and SDL kept a resize watch on the freed address that crashed the
// next window created there.

namespace engine::ui::platform_windows_detail {
	// Puts a step in front of the current context's `Platform_DestroyWindow`
	// that moves every child viewport's window to the destroyed viewport's own
	// parent, so each child is released and destroyed by its own viewport.
	// Call once after the platform backend is initialised; calling again does
	// not stack the step.
	void GuardPlatformWindowDestruction();
}
