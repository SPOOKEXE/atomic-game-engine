// Block compression, measured against the picture that went in.
//
// `assets::DecodeBlocks` was checked against an independent decoder when it was
// written, so agreeing with it here means a device agrees too. The renderer's own
// `[gpu]` case draws BC blocks through the real path.

#include <engine/assets/TextureBlocks.hpp>
#include <engine/bake/TextureEncode.hpp>
#include <engine/core/Random.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

TEST_SUITE_ID("engine.bake.texture-encode")
TEST_DEPENDS("engine.assets.texture-block")

using engine::assets::DecodeBlocks;
using engine::assets::TextureData;
using engine::assets::TextureFormat;
using engine::bake::BlockFamily;
using engine::bake::BlockFormatFor;
using engine::bake::EncodeBlocks;

namespace {
	// A soft gradient with a hard edge across it and a little noise, which is what
	// painted textures are made of.
	TextureData Picture(TextureFormat format, uint32_t width, uint32_t height, bool alpha) {
		TextureData image;
		image.Width = width;
		image.Height = height;
		image.Format = format;
		const uint32_t channels = engine::assets::BytesPerPixel(format);
		for (uint32_t y = 0; y < height; y++)
			for (uint32_t x = 0; x < width; x++)
				for (uint32_t channel = 0; channel < channels; channel++) {
					float value = 60.0f + 120.0f * static_cast<float>(x) / static_cast<float>(width) +
								  static_cast<float>(channel) * 12.0f;
					if (x + 2 * y > width) value *= 0.6f;
					value += engine::core::Random::Range(y * width + x, 7 + channel, -3.0f, 3.0f);
					if (channel == 3)
						value = alpha ? 255.0f * static_cast<float>(y) / static_cast<float>(height) : 255.0f;
					image.Pixels.push_back(static_cast<std::byte>(static_cast<uint8_t>(value)));
				}
		return image;
	}

	// Decibels over every channel that the format holds.
	double Quality(const TextureData &source, const TextureData &made) {
		REQUIRE(source.Pixels.size() == made.Pixels.size());
		double error = 0.0;
		for (size_t at = 0; at < source.Pixels.size(); at++) {
			const double off =
				std::to_integer<int>(source.Pixels[at]) - std::to_integer<int>(made.Pixels[at]);
			error += off * off;
		}
		error /= static_cast<double>(source.Pixels.size());
		return error == 0.0 ? 99.0 : 10.0 * std::log10(255.0 * 255.0 / error);
	}

	TextureData RoundTrip(const TextureData &source, TextureFormat format) {
		TextureData blocks;
		REQUIRE(EncodeBlocks(source, format, blocks));
		REQUIRE(blocks.IsValid());
		TextureData pixels;
		REQUIRE(DecodeBlocks(blocks, pixels));
		REQUIRE(pixels.Format == source.Format);
		return pixels;
	}
}

TEST_CASE("each block format keeps a picture close to what it was", "[bake][texture]") {
	const TextureData opaque = Picture(TextureFormat::RGBA8, 64, 64, false);
	const TextureData clear = Picture(TextureFormat::RGBA8, 64, 64, true);
	const TextureData data = Picture(TextureFormat::RGBA8_LINEAR, 64, 64, true);
	const TextureData grey = Picture(TextureFormat::R8, 64, 64, false);
	// Floors a little under what the encoders reach on this picture, so a change
	// that loses quality is seen.
	CHECK(Quality(opaque, RoundTrip(opaque, TextureFormat::BC1_SRGB)) > 36.0);
	CHECK(Quality(opaque, RoundTrip(opaque, TextureFormat::BC7_SRGB)) > 40.0);
	CHECK(Quality(opaque, RoundTrip(opaque, TextureFormat::ASTC4X4_SRGB)) > 40.0);
	CHECK(Quality(clear, RoundTrip(clear, TextureFormat::BC7_SRGB)) > 38.0);
	CHECK(Quality(clear, RoundTrip(clear, TextureFormat::ASTC4X4_SRGB)) > 35.0);
	CHECK(Quality(data, RoundTrip(data, TextureFormat::BC7_UNORM)) > 38.0);
	CHECK(Quality(grey, RoundTrip(grey, TextureFormat::BC4_UNORM)) > 44.0);

	// A solid picture stays solid, to the bit, in every format with alpha.
	for (const TextureFormat format :
		 {TextureFormat::BC1_SRGB, TextureFormat::BC7_SRGB, TextureFormat::ASTC4X4_SRGB}) {
		const TextureData made = RoundTrip(opaque, format);
		bool solid = true;
		for (size_t at = 3; at < made.Pixels.size(); at += 4)
			solid = solid && made.Pixels[at] == std::byte{255};
		CHECK(solid);
	}
}

TEST_CASE("flat and two-colour blocks survive exactly where the format can hold them", "[bake][texture]") {
	for (const uint8_t level : {uint8_t{0}, uint8_t{255}, uint8_t{128}, uint8_t{1}}) {
		TextureData flat;
		flat.Width = flat.Height = 4;
		flat.Pixels.assign(64, static_cast<std::byte>(level));
		for (const TextureFormat format : {TextureFormat::BC7_SRGB, TextureFormat::ASTC4X4_SRGB})
			CHECK(Quality(flat, RoundTrip(flat, format)) > 47.0);
		flat.Format = TextureFormat::R8;
		flat.Pixels.assign(16, static_cast<std::byte>(level));
		CHECK(RoundTrip(flat, TextureFormat::BC4_UNORM).Pixels == flat.Pixels);
	}
	TextureData checker;
	checker.Width = checker.Height = 4;
	for (int pixel = 0; pixel < 16; pixel++)
		for (int channel = 0; channel < 4; channel++)
			checker.Pixels.push_back(
				std::byte{static_cast<uint8_t>(channel == 3 || (pixel ^ pixel >> 2) & 1 ? 255 : 0)}
			);
	for (const TextureFormat format :
		 {TextureFormat::BC1_SRGB, TextureFormat::BC7_SRGB, TextureFormat::ASTC4X4_SRGB})
		CHECK(Quality(checker, RoundTrip(checker, format)) > 45.0);
}

TEST_CASE("a chain, a partly used block and a flipbook are carried through", "[bake][texture]") {
	TextureData image = Picture(TextureFormat::RGBA8, 12, 20, false);
	image.FlipbookSide = 2;
	image.FlipbookFrames = 3;
	image.FlipbookFrameRate = 12.0f;
	image.Mips.emplace_back(6 * 10 * 4, std::byte{90});
	image.Mips.emplace_back(3 * 5 * 4, std::byte{40});
	REQUIRE(image.IsValid());
	TextureData blocks;
	REQUIRE(EncodeBlocks(image, TextureFormat::BC1_SRGB, blocks));
	CHECK(blocks.Pixels.size() == 3 * 5 * 8);
	REQUIRE(blocks.Mips.size() == 2);
	CHECK(blocks.Mips[0].size() == 2 * 3 * 8);
	CHECK(blocks.Mips[1].size() == 1 * 2 * 8);
	CHECK(blocks.FlipbookFrames == 3);

	// The same picture gives the same bytes, and a file of them reads back.
	TextureData again;
	REQUIRE(EncodeBlocks(image, TextureFormat::BC1_SRGB, again));
	CHECK(again.Pixels == blocks.Pixels);
	engine::core::ByteWriter writer;
	REQUIRE(engine::assets::Texture::Write(writer, blocks));
	engine::core::ByteReader reader(writer.Bytes());
	TextureData read;
	REQUIRE(engine::assets::Texture::Read(reader, read));
	CHECK(read.Format == TextureFormat::BC1_SRGB);
	CHECK(read.Pixels == blocks.Pixels);
	CHECK(read.Mips == blocks.Mips);
}

TEST_CASE("the block format follows what the picture holds", "[bake][texture]") {
	const TextureData opaque = Picture(TextureFormat::RGBA8, 8, 8, false);
	const TextureData clear = Picture(TextureFormat::RGBA8, 8, 8, true);
	const TextureData data = Picture(TextureFormat::RGBA8_LINEAR, 8, 8, false);
	const TextureData grey = Picture(TextureFormat::R8, 8, 8, false);
	CHECK(BlockFormatFor(opaque, BlockFamily::Bc) == TextureFormat::BC1_SRGB);
	CHECK(BlockFormatFor(clear, BlockFamily::Bc) == TextureFormat::BC7_SRGB);
	CHECK(BlockFormatFor(data, BlockFamily::Bc) == TextureFormat::BC7_UNORM);
	CHECK(BlockFormatFor(grey, BlockFamily::Bc) == TextureFormat::BC4_UNORM);
	CHECK(BlockFormatFor(opaque, BlockFamily::Astc) == TextureFormat::ASTC4X4_SRGB);
	CHECK(BlockFormatFor(data, BlockFamily::Astc) == TextureFormat::ASTC4X4_UNORM);
	CHECK(BlockFormatFor(grey, BlockFamily::Astc) == TextureFormat::R8);
	// Direct3D wants whole blocks at the top level.
	CHECK(
		BlockFormatFor(Picture(TextureFormat::RGBA8, 9, 8, false), BlockFamily::Bc) == TextureFormat::RGBA8
	);

	TextureData out;
	CHECK_FALSE(EncodeBlocks(grey, TextureFormat::BC7_SRGB, out));
	CHECK_FALSE(EncodeBlocks(opaque, TextureFormat::RGBA8, out));
	CHECK_FALSE(EncodeBlocks(TextureData{}, TextureFormat::BC1_SRGB, out));
}
