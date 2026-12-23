// Reading Photoshop's flattened picture in every mode this claims.
//
// The files are written here from Adobe's published layout. Layers are not
// written, because the reader takes only the sign of their count.

#include "Decoders.hpp"
#include "Sweep.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <bit>
#include <cstring>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.bake.psd")
TEST_DEPENDS("engine.assets.texture")

using engine::assets::TextureData;
using engine::bake::ReadPsd;

namespace {
	struct Shape {
		uint16_t Mode = 3;
		uint16_t Depth = 8;
		bool Packed = false;
		bool Large = false;
		bool Transparent = false;
		bool Flattened = true;
	};

	constexpr uint32_t WIDTH = 5;
	constexpr uint32_t HEIGHT = 3;

	void Big(std::vector<std::byte> &out, uint64_t value, size_t width) {
		for (size_t byte = width; byte-- > 0;)
			out.push_back(static_cast<std::byte>(value >> (byte * 8)));
	}

	// `planes` holds one byte a pixel for every channel.
	std::vector<std::byte> Write(const Shape &shape, const std::vector<std::vector<uint8_t>> &planes) {
		std::vector<std::byte> out;
		Big(out, 0x38425053, 4);
		Big(out, shape.Large ? 2 : 1, 2);
		Big(out, 0, 6);
		Big(out, planes.size(), 2);
		Big(out, HEIGHT, 4);
		Big(out, WIDTH, 4);
		Big(out, shape.Depth, 2);
		Big(out, shape.Mode, 2);
		if (shape.Mode == 2) {
			// Index i is (i, 255 - i, 7).
			Big(out, 768, 4);
			for (uint32_t index = 0; index < 256; index++)
				Big(out, index, 1);
			for (uint32_t index = 0; index < 256; index++)
				Big(out, 255 - index, 1);
			for (uint32_t index = 0; index < 256; index++)
				Big(out, 7, 1);
		} else {
			Big(out, 0, 4);
		}
		// One resource with an odd name and an odd size before the one read.
		Big(out, 4 + 2 + 4 + 4 + 4 + 4 + 2 + 2 + 4 + 6, 4);
		Big(out, 0x3842494D, 4);
		Big(out, 1005, 2);
		Big(out, 0x03414243, 4);
		Big(out, 3, 4);
		Big(out, 0x01020300, 4);
		Big(out, 0x3842494D, 4);
		Big(out, 1057, 2);
		Big(out, 0, 2);
		Big(out, 5, 4);
		Big(out, 1, 4);
		Big(out, shape.Flattened ? 1 : 0, 1);
		Big(out, 0, 1);
		if (shape.Transparent) {
			Big(out, (shape.Large ? 8 : 4) + 2, shape.Large ? 8 : 4);
			Big(out, 2, shape.Large ? 8 : 4);
			Big(out, 0xFFFF, 2);
		} else {
			Big(out, 0, shape.Large ? 8 : 4);
		}
		Big(out, shape.Packed ? 1 : 0, 2);
		std::vector<std::vector<std::byte>> rows;
		for (const auto &plane : planes)
			for (uint32_t y = 0; y < HEIGHT; y++) {
				std::vector<std::byte> row;
				for (uint32_t x = 0; x < WIDTH; x++) {
					const uint8_t value = plane[y * WIDTH + x];
					if (shape.Depth == 8)
						Big(row, value, 1);
					else if (shape.Depth == 16)
						Big(row, value * 257u, 2);
					else
						Big(row, std::bit_cast<uint32_t>(value / 255.0f), 4);
				}
				rows.push_back(std::move(row));
			}
		if (shape.Packed) {
			for (std::vector<std::byte> &row : rows) {
				// Literals, a no-op byte, then a run of the last byte twice.
				std::vector<std::byte> packed;
				Big(packed, row.size() - 3, 1);
				packed.insert(packed.end(), row.begin(), row.end() - 2);
				Big(packed, 0x80, 1);
				if (row[row.size() - 1] == row[row.size() - 2]) {
					Big(packed, 0xFF, 1);
					packed.push_back(row.back());
				} else {
					Big(packed, 1, 1);
					packed.insert(packed.end(), row.end() - 2, row.end());
				}
				row = std::move(packed);
			}
			for (const auto &row : rows)
				Big(out, row.size(), shape.Large ? 4 : 2);
		}
		for (const auto &row : rows)
			out.insert(out.end(), row.begin(), row.end());
		return out;
	}

	std::vector<std::vector<uint8_t>> Planes(size_t count) {
		std::vector<std::vector<uint8_t>> out(count);
		for (size_t plane = 0; plane < count; plane++)
			for (uint32_t at = 0; at < WIDTH * HEIGHT; at++)
				out[plane].push_back(static_cast<uint8_t>(at * 17 + plane * 40));
		return out;
	}

	std::array<uint8_t, 4> Pixel(const TextureData &image, size_t at) {
		std::array<uint8_t, 4> out{};
		std::memcpy(out.data(), image.Pixels.data() + at * 4, 4);
		return out;
	}
}

TEST_CASE("a Photoshop file reads the same however it is stored", "[bake][psd]") {
	const auto planes = Planes(3);
	std::string failure;
	for (const Shape shape : std::initializer_list<Shape>{
			 {3, 8, false, false, false, true},
			 {3, 8, true, false, false, true},
			 {3, 8, true, true, false, true},
			 {3, 16, false, false, false, true},
			 {3, 16, true, false, false, true},
		 }) {
		INFO("depth " << shape.Depth << " packed " << shape.Packed << " large " << shape.Large);
		TextureData image;
		const bool read = ReadPsd(Write(shape, planes), image, failure);
		INFO(failure);
		REQUIRE(read);
		REQUIRE(image.Width == WIDTH);
		REQUIRE(image.Height == HEIGHT);
		for (size_t at = 0; at < WIDTH * HEIGHT; at++)
			REQUIRE(
				Pixel(image, at) == std::array<uint8_t, 4>{planes[0][at], planes[1][at], planes[2][at], 255}
			);
	}

	TextureData image;
	REQUIRE(ReadPsd(Write({1, 8, true, false, false, true}, Planes(1)), image, failure));
	CHECK(Pixel(image, 3) == std::array<uint8_t, 4>{51, 51, 51, 255});
	REQUIRE(ReadPsd(Write({2, 8, false, false, false, true}, Planes(1)), image, failure));
	CHECK(Pixel(image, 3) == std::array<uint8_t, 4>{51, 204, 7, 255});
	// No ink is stored as 255, so full key leaves the other three as they are.
	auto ink = Planes(4);
	ink[3].assign(WIDTH * HEIGHT, 255);
	ink[3][1] = 0;
	REQUIRE(ReadPsd(Write({4, 8, false, false, false, true}, ink), image, failure));
	CHECK(Pixel(image, 0) == std::array<uint8_t, 4>{0, 40, 80, 255});
	CHECK(Pixel(image, 1) == std::array<uint8_t, 4>{0, 0, 0, 255});
	// 32 bits a channel is linear light: the middle of the range is 188 encoded.
	auto linear = Planes(3);
	linear[0].assign(WIDTH * HEIGHT, 128);
	linear[1].assign(WIDTH * HEIGHT, 0);
	linear[2].assign(WIDTH * HEIGHT, 255);
	REQUIRE(ReadPsd(Write({3, 32, false, false, false, true}, linear), image, failure));
	CHECK(Pixel(image, 0) == std::array<uint8_t, 4>{188, 0, 255, 255});
}

TEST_CASE(
	"Photoshop transparency gives straight colour, and a saved mask is not transparency", "[bake][psd]"
) {
	std::vector<std::vector<uint8_t>> planes(4, std::vector<uint8_t>(WIDTH * HEIGHT, 255));
	// Pure red at half cover, as the flattened picture holds it over white.
	planes[1].assign(WIDTH * HEIGHT, 127);
	planes[2].assign(WIDTH * HEIGHT, 127);
	planes[3].assign(WIDTH * HEIGHT, 128);
	planes[3][1] = 0;
	std::string failure;
	TextureData image;
	REQUIRE(ReadPsd(Write({3, 8, false, false, true, true}, planes), image, failure));
	CHECK(Pixel(image, 0) == std::array<uint8_t, 4>{255, 0, 0, 128});
	CHECK(Pixel(image, 1) == std::array<uint8_t, 4>{0, 0, 0, 0});
	REQUIRE(ReadPsd(Write({3, 8, false, false, false, true}, planes), image, failure));
	CHECK(Pixel(image, 0) == std::array<uint8_t, 4>{255, 127, 127, 255});
}

TEST_CASE("damaged and unflattened Photoshop files are refused with a reason", "[bake][psd]") {
	std::string failure;
	TextureData image;
	CHECK_FALSE(ReadPsd(Write({3, 8, false, false, false, false}, Planes(3)), image, failure));
	CHECK(failure.find("Maximize Compatibility") != std::string::npos);
	CHECK_FALSE(ReadPsd(Write({9, 8, false, false, false, true}, Planes(3)), image, failure));
	CHECK(failure.find("convert it to RGB") != std::string::npos);

	const auto read = [](std::span<const std::byte> bytes) {
		TextureData out;
		std::string reason;
		if (ReadPsd(bytes, out, reason)) return true;
		CHECK_FALSE(reason.empty());
		return false;
	};
	for (const bool packed : {false, true}) {
		const std::vector<std::byte> whole = Write({3, 16, packed, false, true, true}, Planes(4));
		for (size_t size = 0; size < whole.size(); size++)
			REQUIRE_FALSE(read(std::span(whole).first(size)));
		engine::bake::testing::Corrupt(whole, 20'000, read);
	}
	// A canvas far past its bytes is refused before it is allocated.
	std::vector<std::byte> huge = Write({3, 8, true, false, false, true}, Planes(3));
	huge[16] = huge[20] = std::byte{0x40};
	CHECK_FALSE(read(huge));
}
