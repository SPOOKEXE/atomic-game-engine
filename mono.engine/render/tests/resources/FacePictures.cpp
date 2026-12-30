// Which face images have a picture, asked once for each name in a view.

#include "resources/FacePictures.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.render.facepictures")

using namespace engine;

TEST_CASE(
	"a face image is drawn once its picture is there, and each name is asked once", "[render][ribbon]"
) {
	constexpr size_t CHUNK = effects::FACE_IMAGE_CHUNK, IMAGES = CHUNK * 2 + 10;
	std::vector<effects::RibbonRun> images(IMAGES);
	for (size_t image = 0; image < IMAGES; ++image) {
		// The middle chunk has pictures of its own.
		images[image].Texture =
			core::Name((image / CHUNK == 1 ? "far " : "near ") + std::to_string(image % 3));
		images[image].EyePull = 0.01f;
	}
	effects::FaceImageStretch faces;
	faces.Runs = uint32_t(IMAGES);
	faces.RunChunks = {{.Revision = 1, .Box = {}}, {.Revision = 2, .Box = {}}, {.Revision = 3, .Box = {}}};

	std::map<std::string, int> asked;
	std::vector<std::string> there;
	const auto pictured = [&](core::Name name) {
		++asked[std::string(name.Text())];
		return std::ranges::find(there, name.Text()) != there.end();
	};
	render::FacePictures pictures;
	const auto check = [&] {
		asked.clear();
		pictures.Keep(images, faces);
		for (size_t chunk = 0; chunk < faces.RunChunks.size(); ++chunk) {
			bool any = false;
			for (size_t image = chunk * CHUNK; image < std::min(images.size(), (chunk + 1) * CHUNK);
				 ++image) {
				const bool plain = !images[image].Texture.IsValid() || images[image].EyePull <= 0.0f;
				const bool has =
					plain || std::ranges::find(there, images[image].Texture.Text()) != there.end();
				if (pictures.Of(image, pictured) != has) FAIL("image " << image);
				any = any || has;
			}
			CHECK(pictures.AnyOf(chunk, pictured) == any);
		}
		for (const auto &[name, times] : asked)
			CHECK(times == 1);
	};
	check();
	CHECK(asked.size() == 6);

	// One that has come is asked for again in the next view, and not only once for all.
	there = {"far 1"};
	check();
	CHECK_FALSE(pictures.AnyOf(0, pictured));
	CHECK(pictures.AnyOf(1, pictured));

	// Only a chunk with a new revision is read again: one image without a picture of its own.
	images[4].Texture = {};
	faces.RunChunks[0].Revision = 9;
	check();
	CHECK(pictures.Of(4, pictured));
	CHECK(pictures.AnyOf(0, pictured));

	// Fewer and more images than before.
	images.resize(CHUNK);
	faces.RunChunks.resize(1);
	check();
	images.resize(CHUNK + 5, images.front());
	faces.RunChunks.push_back({.Revision = 12, .Box = {}});
	check();
}
