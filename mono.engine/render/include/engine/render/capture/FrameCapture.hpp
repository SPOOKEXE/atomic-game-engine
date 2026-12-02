#pragma once

// Writing a renderer's frames out: the offscreen world or the whole window to
// a BMP file, or the world into an owned pixel buffer behind a token.
//
//     render::RequestSceneCapture(renderer, "shot.bmp", slot);
//     const uint64_t token = render::RequestSceneCapture(renderer, SceneCaptureRequest{});
//     // ...after the next Render...
//     if (auto result = render::TakeSceneCapture(renderer, token)) Use(*result);
//
// @tier L12 · client

#include <engine/render/capture/SceneCapture.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>

namespace engine::render {

	class Renderer;

	// Writes the next offscreen frame's world to a file, once.
	//
	// **What makes an editor checkable without a screen.** Driving a window
	// and photographing a display is a test that depends on nobody else
	// using the machine and on the compositor cooperating; this reads the
	// texture the frame was actually drawn into. It costs a fence wait, so
	// it happens on the frames a caller asks for and no others.
	//
	// Only the world, and deliberately: the chrome is drawn onto the window
	// and the window is the swapchain, which SDL does not promise is
	// readable. What this answers is "did the scene render", which is the
	// question a renderer is asked.
	//
	// **Which viewport, because a host with two draws them in turn.** The
	// request is made after one panel's `Render` returns and consumed by the
	// *next* one, so a caller that asked while panel A was showing got
	// panel B's picture - and with a scene per panel that is a photograph of
	// a world nobody named. Naming the slot makes the request wait for that
	// panel's turn instead of taking whichever came next.
	//
	// @param path Where to write a BMP. Empty cancels a pending request.
	// @param slot Which viewport's scene to photograph, or
	//             `Renderer::ANY_VIEWPORT` (the default) for whichever draws
	//             next, which is right for a host with one panel.
	void RequestSceneCapture(
		Renderer &renderer, std::filesystem::path path, size_t slot = static_cast<size_t>(-1)
	);

	// Owning-thread API. Zero refuses a request without a device, a zero byte
	// budget, while recording a batch, or when all four slots are occupied. Pixels across all
	// slots are bounded to 64 MiB of pixel payload. Copied world and snapshot
	// identities are each capped at 4096 bytes. Tokens are process unique and never reused.
	// Requests complete during the next Render batch. Take transfers ownership
	// and releases its slot; Cancel releases pending or completed work. A transfer
	// already recording cannot be cancelled during a frame hook. Shutdown
	// invalidates every ticket and releases all retained storage.
	uint64_t RequestSceneCapture(Renderer &renderer, const SceneCaptureRequest &request);

	// Takes a completed result on the owner thread and consumes its ticket.
	// Returns empty for pending, unknown or zero tokens.
	std::optional<SceneCaptureResult> TakeSceneCapture(Renderer &renderer, uint64_t token);

	// Releases pending or completed capture storage on the owner thread.
	// Returns false for zero, unknown or already-recording transfer tickets.
	bool CancelSceneCapture(Renderer &renderer, uint64_t token);

	// Writes the next complete host overlay to a file, once.
	//
	// The swapchain is write-only, so a requested frame records the host
	// overlay into a readable target and blits that target to the window. The
	// extra image and blit exist only on a requested frame.
	//
	// This is asynchronous with respect to the caller: `Render` consumes the
	// request and performs the GPU wait needed to write the BMP.
	//
	// @param path Where to write a BMP. Empty cancels a pending request.
	void RequestWindowCapture(Renderer &renderer, std::filesystem::path path);

	// Whether either kind of file capture is waiting for a frame.
	//
	// @return `true` until the renderer has completed the requested readback.
	bool CapturePending(const Renderer &renderer);
}
