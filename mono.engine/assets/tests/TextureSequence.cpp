#include <engine/assets/TextureSequence.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/ImageLimits.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

TEST_SUITE_ID("engine.assets.texturesequence")

TEST_CASE("a 257-frame sequence keeps frame order and exact authored durations", "[assets][sequence]") {
	engine::assets::TextureSequenceData source;
	source.Width = 2;
	source.Height = 1;
	for (uint32_t frame = 0; frame < 257; ++frame) {
		source.FrameDurations.push_back((frame & 1) == 0 ? 0.04f : 0.11f);
		for (uint32_t pixel = 0; pixel < 2; ++pixel) {
			source.Pixels.push_back(static_cast<std::byte>(frame & 255));
			source.Pixels.push_back(static_cast<std::byte>(pixel));
			source.Pixels.push_back(std::byte{0});
			source.Pixels.push_back(std::byte{255});
		}
	}
	REQUIRE(source.IsValid());
	engine::core::ByteWriter writer;
	REQUIRE(engine::assets::TextureSequence::Write(writer, source));
	engine::core::ByteReader reader(writer.Bytes());
	engine::assets::TextureSequenceData decoded;
	REQUIRE(engine::assets::TextureSequence::Read(reader, decoded));
	CHECK(reader.AtEnd());
	CHECK(decoded.FrameDurations == source.FrameDurations);
	CHECK(std::ranges::equal(decoded.FramePixels(0), source.FramePixels(0)));
	CHECK(std::ranges::equal(decoded.FramePixels(256), source.FramePixels(256)));
	CHECK(decoded.Pixels == source.Pixels);
}

TEST_CASE("bad sequence payloads leave the destination intact", "[assets][sequence]") {
	engine::assets::TextureSequenceData source;
	source.Width = 1;
	source.Height = 1;
	source.FrameDurations = {0.04f};
	source.Pixels = {std::byte{1}, std::byte{2}, std::byte{3}, std::byte{255}};
	engine::core::ByteWriter writer;
	REQUIRE(engine::assets::TextureSequence::Write(writer, source));
	engine::assets::TextureSequenceData held = source;
	const auto full = writer.Bytes();
	for (size_t length : {size_t(0), size_t(12), full.size() - 1}) {
		engine::core::ByteReader reader(full.first(length));
		CHECK_FALSE(engine::assets::TextureSequence::Read(reader, held));
		CHECK(held.Pixels == source.Pixels);
		CHECK(held.FrameDurations == source.FrameDurations);
	}
	engine::assets::TextureSequenceData invalid = source;
	invalid.FrameDurations = {0.0f};
	engine::core::ByteWriter refused;
	CHECK_FALSE(engine::assets::TextureSequence::Write(refused, invalid));
	CHECK(refused.Size() == 0);
}

TEST_CASE("a packed sequence keeps small frames exact and shrinks large ones", "[assets][texturesequence]") {
	using namespace engine;
	const auto sequence = [](uint32_t width, uint32_t height, size_t frames) {
		assets::TextureSequenceData data;
		data.Width = width;
		data.Height = height;
		data.FrameDurations.assign(frames, 0.1f);
		for (size_t frame = 0; frame < frames; frame++)
			data.Pixels.insert(data.Pixels.end(), size_t(width) * height * 4, std::byte(frame & 255));
		return data;
	};

	assets::TextureData sheet;
	REQUIRE(assets::PackTextureSequence(sequence(2, 1, 300), sheet));
	CHECK(sheet.IsValid());
	CHECK(sheet.Width == 64);
	CHECK(sheet.Height == 32);
	CHECK(sheet.FlipbookFrames == 300);
	// Frame 40 is row one, column eight of a 32-cell grid.
	CHECK(sheet.Pixels[(size_t(1) * 64 + 16) * 4] == std::byte{40});

	// 400 x 100 frames would need a 12800-pixel sheet, so each cell is 128 x 32.
	REQUIRE(assets::PackTextureSequence(sequence(400, 100, 257), sheet));
	CHECK(sheet.IsValid());
	CHECK(sheet.Width == core::MAXIMUM_GAME_IMAGE_SIDE);
	CHECK(sheet.Height == 32 * 32);
	CHECK(sheet.Pixels[(size_t(32) * sheet.Width + 128) * 4] == std::byte{33});

	assets::TextureSequenceData broken = sequence(2, 1, 300);
	broken.Pixels.pop_back();
	CHECK_FALSE(assets::PackTextureSequence(broken, sheet));
	CHECK(sheet.Width == core::MAXIMUM_GAME_IMAGE_SIDE);
}
