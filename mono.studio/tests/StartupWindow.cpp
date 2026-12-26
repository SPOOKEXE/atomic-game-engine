#include "StartupWindow.hpp"

#include <engine/testing/Suite.hpp>

#include <SDL3/SDL.h>
#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <string>

TEST_SUITE_ID("studio.startup_window")

namespace {
	// One SDL video driver for the length of a section, then the previous choice.
	struct ScopedVideo {
		std::string PreviousDriver;
		bool HadDriver = false;
		bool Ready = false;

		explicit ScopedVideo(const char *driver) {
			const char *previous = SDL_GetHint(SDL_HINT_VIDEO_DRIVER);
			HadDriver = previous != nullptr;
			if (previous != nullptr) PreviousDriver = previous;
			SDL_SetHint(SDL_HINT_VIDEO_DRIVER, driver);
			Ready = SDL_InitSubSystem(SDL_INIT_VIDEO);
		}

		~ScopedVideo() {
			if (Ready) SDL_QuitSubSystem(SDL_INIT_VIDEO);
			if (HadDriver)
				SDL_SetHint(SDL_HINT_VIDEO_DRIVER, PreviousDriver.c_str());
			else
				SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
		}
	};
}

TEST_CASE("the startup window draws without a GPU and keeps its status and quit", "[studio][startup]") {
	SECTION("startup status keeps counts and bounds shader names") {
		CHECK(studio::StartupStatus(2, 10, "mesh.vert", 44) == "2 / 10 - mesh.vert");
		CHECK(studio::StartupStatus(20, 10, "mesh.vert", 44) == "10 / 10 - mesh.vert");
		CHECK(studio::StartupStatus(0, 0, "Preparing renderer", 44) == "Preparing renderer");
		CHECK(studio::StartupStatus(1, 2, "bad\nname", 44) == "1 / 2 - bad?name");
		CHECK(
			studio::StartupStatus(1, 2, std::string(4000, 'x'), 44) ==
			"1 / 2 - " + std::string(33, 'x') + "..."
		);
		CHECK(studio::StartupStatus(1, 2, "mesh", 0).empty());
		CHECK(studio::StartupStatus(1, 2, "mesh", 2) == "1 ");
		CHECK(
			studio::StartupStatus(
				std::numeric_limits<size_t>::max(), std::numeric_limits<size_t>::max(), "mesh", 44
			)
				.size() == 44
		);
	}

	SECTION("startup surface draws without GPU and preserves editor events") {
		ScopedVideo video("dummy");
		REQUIRE(video.Ready);
		studio::StartupWindow popup;
		REQUIRE(popup.Open("missing-startup-test-icon.png"));
		int windowCount = 0;
		SDL_Window **windows = SDL_GetWindows(&windowCount);
		REQUIRE(windows != nullptr);
		REQUIRE(windowCount == 1);
		SDL_Window *window = windows[0];
		SDL_free(windows);
		CHECK(SDL_GetRenderer(window) == nullptr);
		CHECK(popup.Update(1, 2, "test shader"));
		SDL_Surface *pixels = SDL_GetWindowSurface(window);
		REQUIRE(pixels != nullptr);
		Uint8 red = 0, green = 0, blue = 0, alpha = 0;
		REQUIRE(SDL_ReadSurfacePixel(pixels, 1, 1, &red, &green, &blue, &alpha));
		CHECK(red == 0);
		CHECK(green == 0);
		CHECK(blue == 0);
		REQUIRE(SDL_ReadSurfacePixel(pixels, 50, 303, &red, &green, &blue, &alpha));
		CHECK(red == 255);

		SDL_Event unrelated{};
		unrelated.type = SDL_EVENT_USER;
		REQUIRE(SDL_PushEvent(&unrelated));
		SDL_Event close{};
		close.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
		close.window.windowID = SDL_GetWindowID(window);
		REQUIRE(SDL_PushEvent(&close));
		CHECK_FALSE(popup.Update(2, 2, "test shader"));
		CHECK(SDL_HasEvent(SDL_EVENT_USER));
		SDL_FlushEvent(SDL_EVENT_USER);
		popup.Close();
		CHECK(SDL_GetWindowFromID(close.window.windowID) == nullptr);
	}

	SECTION("startup quit is sticky and an unopened popup is harmless") {
		studio::StartupWindow unopened;
		CHECK(unopened.Update(0, 0, ""));
		ScopedVideo video("dummy");
		REQUIRE(video.Ready);
		studio::StartupWindow popup;
		REQUIRE(popup.Open("missing-startup-test-icon.png"));
		SDL_Event quit{};
		quit.type = SDL_EVENT_QUIT;
		REQUIRE(SDL_PushEvent(&quit));
		CHECK_FALSE(popup.Update(0, 0, "Preparing renderer"));
		CHECK_FALSE(popup.Update(1, 1, "shader"));
		popup.Close();
		REQUIRE(popup.Open("missing-startup-test-icon.png"));
		CHECK(popup.Update(0, 0, "Preparing renderer"));
	}
}

// Stays hidden, so it puts nothing on the desktop it runs on.
TEST_CASE("the Wayland driver gives a window a framebuffer without a renderer", "[studio][startup]") {
	ScopedVideo video("wayland");
	if (!video.Ready) SKIP("no Wayland compositor to connect to");
	const std::string previousHint = [] {
		const char *hint = SDL_GetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION);
		return std::string(hint != nullptr ? hint : "");
	}();
	SDL_SetHintWithPriority(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0", SDL_HINT_OVERRIDE);
	SDL_Window *window = SDL_CreateWindow("startup framebuffer", 64, 32, SDL_WINDOW_HIDDEN);
	REQUIRE(window != nullptr);
	SDL_Surface *surface = SDL_GetWindowSurface(window);
	INFO(SDL_GetError());
	CHECK(surface != nullptr);
	if (surface != nullptr) {
		CHECK(surface->w >= 64);
		CHECK(surface->h >= 32);
		CHECK(SDL_FillSurfaceRect(surface, nullptr, SDL_MapSurfaceRGB(surface, 255, 255, 255)));
		CHECK(SDL_UpdateWindowSurface(window));
		CHECK(SDL_UpdateWindowSurface(window));
	}
	SDL_DestroyWindow(window);
	SDL_ResetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION);
	if (!previousHint.empty()) SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, previousHint.c_str());
}
