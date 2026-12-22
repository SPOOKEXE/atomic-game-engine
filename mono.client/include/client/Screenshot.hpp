#pragma once

// arch-waiver public-header: forward client API. Studio shares the F2
// screenshot file layout and the toast timing with the client.

// F2 screenshots: where they go, what size they are, and writing one.
//
// A screenshot is the world only. Hosts render one extra 1920x1080 view with
// a copy of the shown camera and read it back with `render::RequestSceneCapture`,
// so host chrome, debug panels and the "Screenshot Taken" toast never land in
// the file even when they are on screen.
//
//     const uint64_t token = render::RequestSceneCapture(renderer, {.ViewSlot = slot});
//     // ...after the Render that drew that slot...
//     if (auto shot = render::TakeSceneCapture(renderer, token))
//         client::SaveScreenshot(std::move(*shot));
//
// @tier L13 · client

#include <engine/render/capture/SceneCapture.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace client {

	// The size every screenshot is rendered at, whatever the window or panel is.
	inline constexpr uint32_t SCREENSHOT_WIDTH = 1920;
	inline constexpr uint32_t SCREENSHOT_HEIGHT = 1080;

	// How long the "Screenshot Taken" toast stays up.
	inline constexpr double SCREENSHOT_TOAST_SECONDS = 2.0;

	// The toast's text, shared so client and studio say the same thing.
	inline constexpr std::string_view SCREENSHOT_TOAST_TEXT = "Screenshot Taken";

	// `~/Documents/atomic-game-engine/screenshots`, beside the local content
	// store's `cdn` folder. Nothing is created.
	std::filesystem::path ScreenshotDirectory();

	// A fresh `screenshot-YYYYMMDD-HHMMSS-mmm.png` under `directory`, with a
	// `-N` suffix when that name is already taken.
	std::filesystem::path
	NextScreenshotPath(const std::filesystem::path &directory, std::chrono::system_clock::time_point now);

	// Encodes an RGBA8 capture as an opaque PNG at `path`, creating the folder.
	//
	// @return `false` with `failure` set when the capture is not RGBA8, the
	//         folder cannot be made, or the file cannot be written.
	bool WriteScreenshotPng(
		const std::filesystem::path &path,
		const engine::render::SceneCaptureResult &shot,
		std::string &failure
	);

	// Checks a completed capture and writes it to the next free path on a
	// worker, so a 1080p deflate does not hitch the frame. With no workers it
	// is written before this returns. The outcome is logged.
	//
	// @return `false` with `failure` set when the capture did not succeed.
	bool SaveScreenshot(engine::render::SceneCaptureResult shot, std::string &failure);

	// Waits until every screenshot saved so far is on disk. A program calls it
	// before it stops the job pool.
	void FinishScreenshots();
}
