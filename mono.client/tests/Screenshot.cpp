#include <engine/imagecodec/Image.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <client/Screenshot.hpp>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

TEST_SUITE_ID("client.screenshot")

namespace {
	std::filesystem::path FreshDirectory() {
		const auto directory = std::filesystem::temp_directory_path() / "atomic-screenshot-test";
		std::filesystem::remove_all(directory);
		return directory;
	}
}

TEST_CASE("screenshots live beside the content store", "[client][screenshot]") {
	const auto directory = client::ScreenshotDirectory();
	CHECK(directory.filename() == "screenshots");
	CHECK(directory.parent_path().filename() == "atomic-game-engine");
	CHECK(directory.parent_path().parent_path().filename() == "Documents");
}

TEST_CASE("a taken screenshot name gets a suffix", "[client][screenshot]") {
	const auto directory = FreshDirectory();
	std::filesystem::create_directories(directory);
	const auto now = std::chrono::system_clock::now();
	const auto first = client::NextScreenshotPath(directory, now);
	CHECK(first.extension() == ".png");
	CHECK(first.filename().string().starts_with("screenshot-"));
	std::ofstream(first) << "taken";
	const auto second = client::NextScreenshotPath(directory, now);
	CHECK(second != first);
	CHECK(second.stem().string() == first.stem().string() + "-1");
	std::filesystem::remove_all(directory);
}

TEST_CASE("a screenshot is an opaque PNG of the captured pixels", "[client][screenshot]") {
	const auto directory = FreshDirectory();
	engine::render::SceneCaptureResult shot;
	shot.Status = engine::render::SceneCaptureStatus::Ready;
	shot.Format = engine::render::ResourceImageFormat::RGBA8_UNorm;
	shot.Width = 2;
	shot.Height = 1;
	shot.RowStride = 8;
	shot.Pixels = {10, 20, 30, 0, 200, 100, 50, 128};

	// The folder does not exist yet; writing makes it.
	const auto path = directory / "nested" / "shot.png";
	std::string failure;
	REQUIRE(client::WriteScreenshotPng(path, shot, failure));

	std::ifstream file(path, std::ios::binary);
	const std::vector<char> raw{std::istreambuf_iterator<char>(file), {}};
	std::vector<std::byte> bytes(raw.size());
	for (size_t index = 0; index < raw.size(); ++index)
		bytes[index] = static_cast<std::byte>(raw[index]);
	engine::imagecodec::Image image;
	REQUIRE(engine::imagecodec::Decode(bytes, engine::imagecodec::Format::Png, image, failure));
	CHECK(image.Width == 2);
	CHECK(image.Height == 1);
	const std::vector<std::byte> expected{
		std::byte{10},
		std::byte{20},
		std::byte{30},
		std::byte{255},
		std::byte{200},
		std::byte{100},
		std::byte{50},
		std::byte{255},
	};
	CHECK(image.Pixels == expected);
	std::filesystem::remove_all(directory);
}

TEST_CASE("a screenshot refuses what it cannot encode", "[client][screenshot]") {
	engine::render::SceneCaptureResult shot;
	shot.Status = engine::render::SceneCaptureStatus::Ready;
	shot.Format = engine::render::ResourceImageFormat::RGBA16_Float;
	shot.Width = 1;
	shot.Height = 1;
	shot.Pixels.resize(8);
	std::string failure;
	CHECK_FALSE(client::WriteScreenshotPng(FreshDirectory() / "bad.png", shot, failure));
	CHECK_FALSE(failure.empty());

	shot.Status = engine::render::SceneCaptureStatus::Failed;
	failure.clear();
	CHECK_FALSE(client::SaveScreenshot(shot, failure));
	CHECK_FALSE(failure.empty());
}
