// Reading block compressed textures, from blocks written out by hand.

#include <engine/assets/TextureBlocks.hpp>
#include <engine/core/Random.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <vector>

TEST_SUITE_ID("engine.assets.texture-block")
TEST_DEPENDS("engine.assets.texture")

using engine::assets::DecodeBlocks;
using engine::assets::DecodeLevel;
using engine::assets::LevelBytes;
using engine::assets::TextureData;
using engine::assets::TextureFormat;

namespace {
	std::vector<std::byte> Bytes(std::initializer_list<int> values) {
		std::vector<std::byte> out;
		for (const int value : values)
			out.push_back(static_cast<std::byte>(value));
		return out;
	}

	std::vector<int> Decoded(TextureFormat format, const std::vector<std::byte> &block) {
		std::vector<std::byte> pixels(
			static_cast<size_t>(LevelBytes(engine::assets::DecodedFormat(format), 4, 4))
		);
		REQUIRE(DecodeLevel(format, 4, 4, block, pixels));
		std::vector<int> out;
		for (const std::byte value : pixels)
			out.push_back(std::to_integer<int>(value));
		return out;
	}

	constexpr std::array BLOCK_FORMATS = {
		TextureFormat::BC1_SRGB,
		TextureFormat::BC1_UNORM,
		TextureFormat::BC4_UNORM,
		TextureFormat::BC7_SRGB,
		TextureFormat::BC7_UNORM,
		TextureFormat::ASTC4X4_SRGB,
		TextureFormat::ASTC4X4_UNORM,
	};
}

TEST_CASE("blocks written by hand decode to the colours they spell", "[assets][texture]") {
	// Red and blue ends, and one row for each of the four indices.
	const auto bc1 =
		Decoded(TextureFormat::BC1_SRGB, Bytes({0x00, 0xF8, 0x1F, 0x00, 0x00, 0x55, 0xAA, 0xFF}));
	CHECK(std::vector(bc1.begin(), bc1.begin() + 4) == std::vector{255, 0, 0, 255});
	CHECK(std::vector(bc1.begin() + 16, bc1.begin() + 20) == std::vector{0, 0, 255, 255});
	CHECK(std::vector(bc1.begin() + 32, bc1.begin() + 36) == std::vector{170, 0, 85, 255});
	CHECK(std::vector(bc1.begin() + 48, bc1.begin() + 52) == std::vector{85, 0, 170, 255});
	// The other order holds three colours and a hole.
	const auto hole =
		Decoded(TextureFormat::BC1_SRGB, Bytes({0x1F, 0x00, 0x00, 0xF8, 0x00, 0x55, 0xAA, 0xFF}));
	CHECK(std::vector(hole.begin() + 32, hole.begin() + 36) == std::vector{128, 0, 128, 255});
	CHECK(std::vector(hole.begin() + 48, hole.begin() + 52) == std::vector{0, 0, 0, 0});

	// 70 and 0, then a pixel of each index from zero up.
	const auto bc4 = Decoded(TextureFormat::BC4_UNORM, Bytes({70, 0, 0x88, 0xC6, 0xFA, 0x88, 0xC6, 0xFA}));
	CHECK(std::vector(bc4.begin(), bc4.begin() + 8) == std::vector{70, 0, 60, 50, 40, 30, 20, 10});
}

TEST_CASE("a texture of blocks is sized in blocks and is never read past its end", "[assets][texture]") {
	CHECK(LevelBytes(TextureFormat::BC1_SRGB, 4, 4) == 8);
	CHECK(LevelBytes(TextureFormat::BC7_SRGB, 5, 1) == 32);
	CHECK(LevelBytes(TextureFormat::RGBA8, 5, 3) == 60);
	CHECK(LevelBytes(TextureFormat::ASTC4X4_UNORM, 16384, 16384) == uint64_t{16384} * 16384);

	uint32_t drawn = 0;
	const auto next = [&drawn] { return engine::core::Random::Bits(drawn++, 0xB10C); };
	size_t read = 0;
	for (int round = 0; round < 4000; round++) {
		TextureData noise;
		noise.Format = BLOCK_FORMATS[next() % BLOCK_FORMATS.size()];
		noise.Width = 1 + next() % 13;
		noise.Height = 1 + next() % 13;
		noise.Pixels.resize(static_cast<size_t>(LevelBytes(noise.Format, noise.Width, noise.Height)));
		for (std::byte &value : noise.Pixels)
			value = static_cast<std::byte>(next());
		REQUIRE(noise.IsValid());
		TextureData out;
		if (DecodeBlocks(noise, out)) {
			read++;
			REQUIRE(out.IsValid());
		}
		noise.Pixels.pop_back();
		CHECK_FALSE(noise.IsValid());
		CHECK_FALSE(DecodeBlocks(noise, out));
	}
	// Noise is always a readable BC1 or BC4 block and seldom one of the others.
	CHECK(read > 1000);

	TextureData pixels;
	pixels.Width = pixels.Height = 2;
	pixels.Pixels.assign(16, std::byte{7});
	TextureData same;
	REQUIRE(DecodeBlocks(pixels, same));
	CHECK(same.Pixels == pixels.Pixels);
}
