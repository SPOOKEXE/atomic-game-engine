// The small pictures of the assets panel: what is made of a file, and that a frame never waits for one.

#include "Thumbnails.hpp"

#include "EditorState.hpp"

#include <engine/assets/LocalStore.hpp>
#include <engine/imagecodec/Image.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <studio/Editor.hpp>
#include <thread>
#include <vector>

TEST_SUITE_ID("studio.thumbnails")
TEST_DEPENDS("engine.assets.localstore")

using studio::PreviewState;

namespace studio {
	struct ThumbnailProbe {
		static PreviewState Ask(Editor &editor, const std::string &name) {
			PreviewState state = PreviewState::Pending;
			void *const handle = editor.ThumbnailFor(name, state);
			CHECK((handle != nullptr) == (state == PreviewState::Ready));
			return state;
		}
		static void Pump(Editor &editor) {
			editor.PumpThumbnails();
		}
		static size_t Reading(Editor &editor) {
			return editor.State->ThumbnailReadings.size();
		}
	};
}

using studio::ThumbnailProbe;

namespace {
	// A store with a wide green picture, a text and a file past the limit. The names differ from
	// those of the other suites, which share the home folder of this program.
	struct Store {
		engine::assets::LocalPaths Paths = engine::assets::DefaultLocalPaths();
		Store() {
			REQUIRE(engine::assets::EnsureLocalStore(Paths));
			std::vector<std::byte> pixels(8 * 2 * 4), png;
			for (size_t at = 0; at < pixels.size(); at += 4)
				pixels[at + 1] = pixels[at + 3] = std::byte{255};
			std::string failure;
			REQUIRE(engine::imagecodec::EncodePng(8, 2, pixels, png, failure));
			for (const char *name : {"thumb-a.png", "thumb-b.png", "thumb-c.png"})
				Write(name, {reinterpret_cast<const char *>(png.data()), png.size()});
			Write("thumb-words.png", "these are words");
			Write("thumb-large.png", "");
			std::filesystem::resize_file(
				Paths.Raw / "thumb-large.png", studio::PREVIEW_MAXIMUM_SOURCE_BYTES + 1
			);
		}
		~Store() {
			std::error_code ignored;
			for (const char *name :
				 {"thumb-a.png", "thumb-b.png", "thumb-c.png", "thumb-words.png", "thumb-large.png"})
				std::filesystem::remove(Paths.Raw / name, ignored);
		}
		void Write(const char *name, const std::string &bytes) const {
			std::ofstream(Paths.Raw / name, std::ios::binary) << bytes;
		}
	};
}

TEST_CASE("a thumbnail fits its picture into a square, or says why there is none", "[studio][thumbnails]") {
	const Store store;
	const auto wide = studio::ReadThumbnail(store.Paths, "thumb-a.png");
	REQUIRE(wide.State == PreviewState::Ready);
	REQUIRE(wide.Pixels.Width == wide.Pixels.Height);
	const size_t side = wide.Pixels.Width;
	const auto pixel = [&](size_t x, size_t y, size_t channel) {
		return std::to_integer<int>(wide.Pixels.Pixels[(y * side + x) * 4 + channel]);
	};
	CHECK(pixel(side / 2, side / 2, 1) == 255);
	CHECK(pixel(side / 2, side / 2, 3) == 255);
	CHECK(pixel(side / 2, 0, 3) == 0);
	CHECK(pixel(side / 2, side - 1, 3) == 0);
	CHECK(studio::ReadThumbnail(store.Paths, "thumb-words.png").State == PreviewState::Unavailable);
	CHECK(studio::ReadThumbnail(store.Paths, "thumb-nowhere.png").State == PreviewState::Unavailable);
	CHECK(studio::ReadThumbnail(store.Paths, "thumb-large.png").State == PreviewState::TooLarge);
}

TEST_CASE("no frame waits for a thumbnail", "[studio][thumbnails][gpu][.]") {
	const Store store;
	const std::vector<std::string> names{
		"thumb-a.png", "thumb-words.png", "thumb-b.png", "thumb-large.png", "thumb-c.png", "thumb-nowhere.png"
	};
	const auto waiting = [&](studio::Editor &editor) {
		size_t count = 0;
		for (const std::string &name : names)
			count += ThumbnailProbe::Ask(editor, name) == PreviewState::Pending;
		return count;
	};
	// Without workers a task runs in the frame after the one that started it.
	for (const bool workers : {false, true}) {
		INFO("workers " << workers);
		if (workers) engine::parallel::Jobs::Start(2);
		studio::Editor editor;
		studio::Options options;
		options.Headless = true;
		options.StartViewports = 1;
		REQUIRE(editor.Initialise(options));
		CHECK(waiting(editor) == names.size());
		ThumbnailProbe::Pump(editor);
		CHECK(waiting(editor) == names.size());
		// Few are read at once, and none twice though its row asks each frame.
		const size_t readers = ThumbnailProbe::Reading(editor);
		CHECK(readers > 0);
		CHECK(readers < names.size());
		const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		while (waiting(editor) > 0 && std::chrono::steady_clock::now() < end) {
			ThumbnailProbe::Pump(editor);
			CHECK(ThumbnailProbe::Reading(editor) <= readers);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		CHECK(waiting(editor) == 0);
		CHECK(ThumbnailProbe::Ask(editor, "thumb-c.png") == PreviewState::Ready);
		CHECK(ThumbnailProbe::Ask(editor, "thumb-words.png") == PreviewState::Unavailable);
		CHECK(ThumbnailProbe::Ask(editor, "thumb-large.png") == PreviewState::TooLarge);
		CHECK(ThumbnailProbe::Ask(editor, "thumb-nowhere.png") == PreviewState::Unavailable);
		ThumbnailProbe::Pump(editor);
		CHECK(ThumbnailProbe::Reading(editor) == 0);
	}
	engine::parallel::Jobs::Stop();
}
