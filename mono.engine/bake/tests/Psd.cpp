// Reading Photoshop's flattened picture in every mode this claims.

#include "Decoders.hpp"
#include "PsdBytes.hpp"
#include "Sweep.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstring>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.bake.psd")
TEST_DEPENDS("engine.assets.texture")

using engine::assets::TextureData;
using engine::bake::ReadPsd;
using namespace engine::bake::testing;

namespace {
	std::array<uint8_t, 4> Pixel(const TextureData &image, size_t at) {
		std::array<uint8_t, 4> out{};
		std::memcpy(out.data(), image.Pixels.data() + at * 4, 4);
		return out;
	}
}

TEST_CASE("a Photoshop file reads the same however it is stored", "[bake][psd]") {
	const auto planes = Planes(3);
	std::string failure;
	for (const PsdShape shape : std::initializer_list<PsdShape>{
			 {3, 8, false, false, false, true},
			 {3, 8, true, false, false, true},
			 {3, 8, true, true, false, true},
			 {3, 16, false, false, false, true},
			 {3, 16, true, false, false, true},
		 }) {
		INFO("depth " << shape.Depth << " packed " << shape.Packed << " large " << shape.Large);
		TextureData image;
		const bool read = ReadPsd(WritePsd(shape, planes), image, failure);
		INFO(failure);
		REQUIRE(read);
		REQUIRE(image.Width == PSD_WIDTH);
		REQUIRE(image.Height == PSD_HEIGHT);
		for (size_t at = 0; at < PSD_WIDTH * PSD_HEIGHT; at++)
			REQUIRE(
				Pixel(image, at) == std::array<uint8_t, 4>{planes[0][at], planes[1][at], planes[2][at], 255}
			);
	}

	TextureData image;
	REQUIRE(ReadPsd(WritePsd({1, 8, true, false, false, true}, Planes(1)), image, failure));
	CHECK(Pixel(image, 3) == std::array<uint8_t, 4>{51, 51, 51, 255});
	REQUIRE(ReadPsd(WritePsd({2, 8, false, false, false, true}, Planes(1)), image, failure));
	CHECK(Pixel(image, 3) == std::array<uint8_t, 4>{51, 204, 7, 255});
	// No ink is stored as 255, so full key leaves the other three as they are.
	auto ink = Planes(4);
	ink[3].assign(PSD_WIDTH * PSD_HEIGHT, 255);
	ink[3][1] = 0;
	REQUIRE(ReadPsd(WritePsd({4, 8, false, false, false, true}, ink), image, failure));
	CHECK(Pixel(image, 0) == std::array<uint8_t, 4>{0, 40, 80, 255});
	CHECK(Pixel(image, 1) == std::array<uint8_t, 4>{0, 0, 0, 255});
	// 32 bits a channel is linear light: the middle of the range is 188 encoded.
	auto linear = Planes(3);
	linear[0].assign(PSD_WIDTH * PSD_HEIGHT, 128);
	linear[1].assign(PSD_WIDTH * PSD_HEIGHT, 0);
	linear[2].assign(PSD_WIDTH * PSD_HEIGHT, 255);
	REQUIRE(ReadPsd(WritePsd({3, 32, false, false, false, true}, linear), image, failure));
	CHECK(Pixel(image, 0) == std::array<uint8_t, 4>{188, 0, 255, 255});
}

TEST_CASE(
	"Photoshop transparency gives straight colour, and a saved mask is not transparency", "[bake][psd]"
) {
	std::vector<std::vector<uint8_t>> planes(4, std::vector<uint8_t>(PSD_WIDTH * PSD_HEIGHT, 255));
	// Pure red at half cover, as the flattened picture holds it over white.
	planes[1].assign(PSD_WIDTH * PSD_HEIGHT, 127);
	planes[2].assign(PSD_WIDTH * PSD_HEIGHT, 127);
	planes[3].assign(PSD_WIDTH * PSD_HEIGHT, 128);
	planes[3][1] = 0;
	std::string failure;
	TextureData image;
	REQUIRE(ReadPsd(WritePsd({3, 8, false, false, true, true}, planes), image, failure));
	CHECK(Pixel(image, 0) == std::array<uint8_t, 4>{255, 0, 0, 128});
	CHECK(Pixel(image, 1) == std::array<uint8_t, 4>{0, 0, 0, 0});
	REQUIRE(ReadPsd(WritePsd({3, 8, false, false, false, true}, planes), image, failure));
	CHECK(Pixel(image, 0) == std::array<uint8_t, 4>{255, 127, 127, 255});
}

TEST_CASE("damaged and unflattened Photoshop files are refused with a reason", "[bake][psd]") {
	std::string failure;
	TextureData image;
	CHECK_FALSE(ReadPsd(WritePsd({3, 8, false, false, false, false}, Planes(3)), image, failure));
	CHECK(failure.find("Maximize Compatibility") != std::string::npos);
	CHECK_FALSE(ReadPsd(WritePsd({9, 8, false, false, false, true}, Planes(3)), image, failure));
	CHECK(failure.find("convert it to RGB") != std::string::npos);

	const auto read = [](std::span<const std::byte> bytes) {
		TextureData out;
		std::string reason;
		if (ReadPsd(bytes, out, reason)) return true;
		CHECK_FALSE(reason.empty());
		return false;
	};
	for (const bool packed : {false, true}) {
		const std::vector<std::byte> whole = WritePsd({3, 16, packed, false, true, true}, Planes(4));
		for (size_t size = 0; size < whole.size(); size++)
			REQUIRE_FALSE(read(std::span(whole).first(size)));
		Corrupt(whole, 20'000, read);
	}
	// A canvas far past its bytes is refused before it is allocated.
	std::vector<std::byte> huge = WritePsd({3, 8, true, false, false, true}, Planes(3));
	huge[16] = huge[20] = std::byte{0x40};
	CHECK_FALSE(read(huge));
}
