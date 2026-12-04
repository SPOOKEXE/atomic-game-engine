// The rune tablet demo's graph uses every image graph node kind, fed by a
// script EditableImage and EditableMesh. Draw it on a device, check the rune
// glows and that the bound inputs move it.

#include <engine/core/Paths.hpp>
#include <engine/testing/Suite.hpp>

#include <SDL3/SDL.h>
#include <catch2/catch_test_macros.hpp>

#include <client/Client.hpp>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>

TEST_SUITE_ID("client.runetablet.render")
TEST_DEPENDS("client.scene.tick")
TEST_DEPENDS("engine.examples.scene")

namespace {

	using namespace engine;
	using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;

	constexpr int WIDTH = 320;
	constexpr int HEIGHT = 240;
	constexpr int FRAMES = 150;

	Surface Load(const std::filesystem::path &path) {
		return Surface(SDL_LoadBMP(path.string().c_str()), SDL_DestroySurface);
	}

	// Warm rune pixels in the middle of the frame: strong red, less blue.
	size_t GlowPixels(SDL_Surface *image) {
		size_t count = 0;
		for (int y = image->h / 4; y < image->h * 3 / 4; ++y)
			for (int x = image->w / 3; x < image->w * 2 / 3; ++x) {
				Uint8 red = 0, green = 0, blue = 0, alpha = 0;
				if (!SDL_ReadSurfacePixel(image, x, y, &red, &green, &blue, &alpha)) continue;
				count += red > 170 && red > blue + 60;
			}
		return count;
	}

	size_t Changed(SDL_Surface *first, SDL_Surface *second) {
		size_t count = 0;
		for (int y = first->h / 4; y < first->h * 3 / 4; ++y)
			for (int x = first->w / 3; x < first->w * 2 / 3; ++x) {
				Uint8 a[4]{}, b[4]{};
				SDL_ReadSurfacePixel(first, x, y, &a[0], &a[1], &a[2], &a[3]);
				SDL_ReadSurfacePixel(second, x, y, &b[0], &b[1], &b[2], &b[3]);
				count += std::abs(int(a[0]) - int(b[0])) > 12 || std::abs(int(a[2]) - int(b[2])) > 12;
			}
		return count;
	}
}

TEST_CASE("the rune tablet draws its every-node graph and moves it", "[client][gpu][imagegraph][.]") {
	const std::filesystem::path root = core::Paths::Base() / "rune-tablet-render";
	std::filesystem::remove_all(root);
	std::filesystem::create_directories(root / "frames");

	client::Options options;
	options.Headless = true;
	options.Width = WIDTH;
	options.Height = HEIGHT;
	options.MaximumFrames = FRAMES;
	options.MaximumFrameRate = 60;
	options.Uncapped = true;
	options.ScriptPath =
		(core::Paths::Base().parent_path() / "assets/examples/scripts/RuneTablet.luau").string();
	options.CaptureSequence = root / "frames";
	options.ContentSources.clear();
	client::Client client;
	REQUIRE(client.Initialise(options));
	CHECK(client.Run() == 0);

	const Surface early = Load(root / "frames" / (std::to_string(FRAMES / 2) + ".bmp"));
	const Surface late = Load(root / "frames" / (std::to_string(FRAMES - 1) + ".bmp"));
	REQUIRE(early);
	REQUIRE(late);
	const size_t glow = GlowPixels(late.get());
	CAPTURE(glow);
	CHECK(glow > 800);
	const size_t changed = Changed(early.get(), late.get());
	CAPTURE(changed);
	CHECK(changed > 300);
}
