// What an `AssetKind::Texture`'s bytes are.
//
// **The gap was never a missing decoder**, which is worth stating because it
// was diagnosed as one twice. `ImageLabel` drew the missing-texture marker
// because the kind was named and the format was not - so there was nothing for
// a backend to sample even once the bytes arrived. Vendoring a PNG reader would
// have answered how to read somebody else's format, when what was needed was to
// have one.
//
// The refusal cases are most of this file, for `Packet`'s reason: every byte
// here comes off a disk or a wire, and a header field an attacker chooses must
// cost a comparison rather than an allocation.

#include <engine/assets/Texture.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <vector>

TEST_SUITE_ID("engine.assets.texture")
TEST_TIER("fast")

using engine::assets::BytesPerPixel;
using engine::assets::IsSRGB;
using engine::assets::MipExtent;
using engine::assets::MipLevelCount;
using engine::assets::Texture;
using engine::assets::TextureData;
using engine::assets::TextureFormat;
using engine::core::ByteReader;
using engine::core::ByteWriter;

namespace {
	TextureData Made(uint32_t width, uint32_t height, TextureFormat format = TextureFormat::RGBA8) {
		TextureData data;
		data.Width = width;
		data.Height = height;
		data.Format = format;
		data.Pixels.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * BytesPerPixel(format));
		for (size_t index = 0; index < data.Pixels.size(); index++) {
			data.Pixels[index] = static_cast<std::byte>(index * 7u);
		}
		return data;
	}

	// Fills `data` with a full chain of the right shape, without filtering
	// anything - the pixel values are irrelevant to the format's job.
	void GiveChain(TextureData &data) {
		data.Mips.clear();
		for (uint32_t level = 1; level < MipLevelCount(data.Width, data.Height); level++) {
			data.Mips.emplace_back(
				static_cast<size_t>(MipExtent(data.Width, level)) * MipExtent(data.Height, level) *
					BytesPerPixel(data.Format),
				static_cast<std::byte>(level)
			);
		}
	}
}

TEST_CASE(
	"every texture format round-trips its pixels, alpha and colour space exactly",
	"[assets][texture][colour-space]"
) {
	// A texture round-trips.
	{
		const TextureData source = Made(4, 3);
		REQUIRE(source.IsValid());

		ByteWriter writer;
		REQUIRE(Texture::Write(writer, source));

		TextureData read;
		ByteReader reader(writer.Bytes());
		REQUIRE(Texture::Read(reader, read));

		CHECK(read.Width == 4);
		CHECK(read.Height == 3);
		CHECK(read.Format == TextureFormat::RGBA8);
		CHECK(read.Pixels == source.Pixels);

		// Every byte consumed. A reader and a writer that disagree about the layout
		// otherwise surface as a bug much later.
		CHECK(reader.AtEnd());
	}

	// Extended numeric texture layouts round-trip without changing bytes.
	{
		constexpr std::array formats{
			TextureFormat::RGBA4_UNORM,
			TextureFormat::RGBA4_SRGB,
			TextureFormat::RGBA16_FLOAT,
			TextureFormat::RGBA32_FLOAT,
			TextureFormat::R16_FLOAT,
			TextureFormat::R32_FLOAT,
		};
		for (const TextureFormat format : formats) {
			TextureData source = Made(3, 2, format);
			GiveChain(source);
			REQUIRE(source.IsValid());
			ByteWriter writer;
			REQUIRE(Texture::Write(writer, source));
			TextureData read;
			ByteReader reader(writer.Bytes());
			REQUIRE(Texture::Read(reader, read));
			CHECK(read.Format == format);
			CHECK(read.Pixels == source.Pixels);
			CHECK(read.Mips == source.Mips);
			CHECK(reader.AtEnd());
		}
		CHECK(BytesPerPixel(TextureFormat::RGBA4_UNORM) == 2);
		CHECK(BytesPerPixel(TextureFormat::RGBA4_SRGB) == 2);
		CHECK(BytesPerPixel(TextureFormat::RGBA16_FLOAT) == 8);
		CHECK(BytesPerPixel(TextureFormat::RGBA32_FLOAT) == 16);
		CHECK(BytesPerPixel(TextureFormat::R16_FLOAT) == 2);
		CHECK(BytesPerPixel(TextureFormat::R32_FLOAT) == 4);
		CHECK(IsSRGB(TextureFormat::RGBA4_SRGB));
		CHECK_FALSE(Made(1, 1, static_cast<TextureFormat>(255)).IsValid());
	}

	// Rgba alpha bytes round-trip exactly.
	{
		TextureData source;
		source.Width = 3;
		source.Height = 1;
		source.Format = TextureFormat::RGBA8;
		source.Pixels = {
			std::byte{9},
			std::byte{8},
			std::byte{7},
			std::byte{0},
			std::byte{6},
			std::byte{5},
			std::byte{4},
			std::byte{127},
			std::byte{3},
			std::byte{2},
			std::byte{1},
			std::byte{255},
		};
		REQUIRE(source.IsValid());

		ByteWriter writer;
		REQUIRE(Texture::Write(writer, source));
		TextureData read;
		ByteReader reader(writer.Bytes());
		REQUIRE(Texture::Read(reader, read));

		// Alpha is a byte lane, not a boolean mask. Keep transparent, partial and
		// opaque texels exact through the on-disk texture that a runtime uploads.
		CHECK(read.Pixels == source.Pixels);
		CHECK(static_cast<uint8_t>(read.Pixels[3]) == 0);
		CHECK(static_cast<uint8_t>(read.Pixels[7]) == 127);
		CHECK(static_cast<uint8_t>(read.Pixels[11]) == 255);
	}

	// The single-channel format round-trips at its own stride.
	{
		// **A stride bug is invisible in a square RGBA image** - the same byte count
		// either way - so the case that catches one is a non-square image in the
		// other format.
		const TextureData source = Made(5, 2, TextureFormat::R8);
		CHECK(source.Pixels.size() == 10);

		ByteWriter writer;
		REQUIRE(Texture::Write(writer, source));

		TextureData read;
		ByteReader reader(writer.Bytes());
		REQUIRE(Texture::Read(reader, read));
		CHECK(read.Format == TextureFormat::R8);
		CHECK(read.Pixels == source.Pixels);
	}

	// Rgba colour space intent round-trips.
	{
		TextureData colour = Made(2, 2, TextureFormat::RGBA8);
		TextureData data = Made(2, 2, TextureFormat::RGBA8_LINEAR);
		CHECK(engine::assets::IsSRGB(colour.Format));
		CHECK_FALSE(engine::assets::IsSRGB(data.Format));

		ByteWriter writer;
		REQUIRE(Texture::Write(writer, data));
		TextureData read;
		ByteReader reader(writer.Bytes());
		REQUIRE(Texture::Read(reader, read));
		CHECK(read.Format == TextureFormat::RGBA8_LINEAR);
		CHECK(read.Pixels == data.Pixels);
	}
}

TEST_CASE(
	"a texture header that lies about its size, format or version is refused before reading",
	"[assets][texture]"
) {
	// An image whose pixels disagree with its dimensions is invalid.
	{
		TextureData data = Made(4, 4);
		data.Pixels.pop_back();

		CHECK_FALSE(data.IsValid());

		ByteWriter writer;
		CHECK_FALSE(Texture::Write(writer, data));
		CHECK(writer.Empty());
	}

	// A header claiming more than the file holds is refused.
	{
		// **The decompression bomb, and the whole reason the size is checked against
		// what is present before a byte is allocated.** A header claiming a gigabyte
		// over a forty-byte file must cost a comparison.
		ByteWriter writer;
		writer.WriteUInt32(Texture::MAGIC);
		writer.WriteUInt16(Texture::VERSION);
		writer.WriteUInt8(static_cast<uint8_t>(TextureFormat::RGBA8));
		writer.WriteUInt32(4096);
		writer.WriteUInt32(4096);
		// And no pixels at all.

		TextureData read;
		ByteReader reader(writer.Bytes());
		CHECK_FALSE(Texture::Read(reader, read));

		// Untouched, so a caller reusing one across a load loop cannot act on a
		// mixture of the last good image and a bad one.
		CHECK(read.Width == 0);
		CHECK(read.Pixels.empty());
	}

	// A dimension past the bound is refused.
	{
		ByteWriter writer;
		writer.WriteUInt32(Texture::MAGIC);
		writer.WriteUInt16(Texture::VERSION);
		writer.WriteUInt8(static_cast<uint8_t>(TextureFormat::RGBA8));
		writer.WriteUInt32(Texture::MAXIMUM_DIMENSION + 1);
		writer.WriteUInt32(1);

		TextureData read;
		ByteReader reader(writer.Bytes());
		CHECK_FALSE(Texture::Read(reader, read));
	}

	// A zero dimension is refused rather than read as empty.
	{
		// An image of no width is not a small image, it is a corrupt header - and
		// accepting one would put a zero-sized texture into a backend that has to
		// special-case it forever after.
		ByteWriter writer;
		writer.WriteUInt32(Texture::MAGIC);
		writer.WriteUInt16(Texture::VERSION);
		writer.WriteUInt8(static_cast<uint8_t>(TextureFormat::RGBA8));
		writer.WriteUInt32(0);
		writer.WriteUInt32(16);

		TextureData read;
		ByteReader reader(writer.Bytes());
		CHECK_FALSE(Texture::Read(reader, read));
	}

	// A format outside the enum is refused before the cast.
	{
		// **Range-checked before the cast**, for `ReadMessage`'s reason: casting an
		// out-of-range byte produces a value no switch handles, and every consumer
		// downstream then reads something the type says cannot exist.
		ByteWriter writer;
		writer.WriteUInt32(Texture::MAGIC);
		writer.WriteUInt16(Texture::VERSION);
		writer.WriteUInt8(200);
		writer.WriteUInt32(2);
		writer.WriteUInt32(2);

		TextureData read;
		ByteReader reader(writer.Bytes());
		CHECK_FALSE(Texture::Read(reader, read));
	}

	// A wrong magic and a wrong version are both refused.
	{
		// A file that is not this format has to fail as "not this format" rather
		// than as a plausible width of nine hundred million.
		const TextureData source = Made(2, 2);

		{
			ByteWriter writer;
			REQUIRE(Texture::Write(writer, source));
			std::vector<std::byte> bytes(writer.Bytes().begin(), writer.Bytes().end());
			bytes[0] = static_cast<std::byte>(0x00);

			TextureData read;
			ByteReader reader(bytes);
			CHECK_FALSE(Texture::Read(reader, read));
		}

		{
			ByteWriter writer;
			writer.WriteUInt32(Texture::MAGIC);
			writer.WriteUInt16(Texture::VERSION + 1);
			writer.WriteUInt8(0);
			writer.WriteUInt32(2);
			writer.WriteUInt32(2);

			TextureData read;
			ByteReader reader(writer.Bytes());
			CHECK_FALSE(Texture::Read(reader, read));
		}
	}

	// A truncated file is refused rather than half read.
	{
		const TextureData source = Made(8, 8);

		ByteWriter writer;
		REQUIRE(Texture::Write(writer, source));

		const std::span<const std::byte> whole = writer.Bytes();
		const std::vector<std::byte> cut(whole.begin(), whole.begin() + whole.size() / 2);

		TextureData read;
		ByteReader reader(cut);
		CHECK_FALSE(Texture::Read(reader, read));
		CHECK(read.Pixels.empty());
	}

	// A late texture truncation leaves the destination alone.
	{
		TextureData held = Made(2, 2, TextureFormat::R8);
		held.Pixels[0] = std::byte{0x5A};

		ByteWriter writer;
		REQUIRE(Texture::Write(writer, Made(8, 8)));
		const std::span<const std::byte> complete = writer.Bytes();
		const std::span<const std::byte> truncated(complete.data(), complete.size() - 1);
		ByteReader reader(truncated);
		CHECK_FALSE(Texture::Read(reader, held));

		CHECK(held.Width == 2);
		CHECK(held.Height == 2);
		CHECK(held.Format == TextureFormat::R8);
		CHECK(held.Pixels[0] == std::byte{0x5A});
	}
}

// --- flipbook layout ---------------------------------------------------------

TEST_CASE("a flipbook's grid, frames and timing round-trip across every version", "[assets][texture]") {
	// A flipbook's grid, frame count and rate round-trip.
	{
		// Without these three a 4x4 animation sheet and a 4x4 tile atlas are the
		// same file, and everything downstream has to be told the numbers by hand.
		TextureData source = Made(8, 8);
		source.FlipbookSide = 4;
		source.FlipbookFrames = 13;
		source.FlipbookFrameRate = 24.0f;
		REQUIRE(source.IsFlipbook());

		ByteWriter writer;
		REQUIRE(Texture::Write(writer, source));

		TextureData read;
		ByteReader reader(writer.Bytes());
		REQUIRE(Texture::Read(reader, read));

		CHECK(read.FlipbookSide == 4);
		CHECK(read.FlipbookFrames == 13);
		CHECK(read.FlipbookFrameRate == 24.0f);
		CHECK(read.Pixels == source.Pixels);

		// **The three fields are before the pixels**, and this is what pins it: the
		// pixels have no length of their own, so anything written after them would
		// be unreachable.
		CHECK(reader.AtEnd());
	}

	// Version 4 preserves a 256-cell atlas and version 3 still reads.
	{
		TextureData large = Made(16, 16);
		large.FlipbookSide = 16;
		large.FlipbookFrames = 256;
		large.FlipbookFrameRate = 20.0f;
		ByteWriter writer;
		REQUIRE(Texture::Write(writer, large));
		TextureData restored;
		ByteReader reader(writer.Bytes());
		REQUIRE(Texture::Read(reader, restored));
		CHECK(restored.FlipbookSide == 16);
		CHECK(restored.FlipbookFrames == 256);
		CHECK(restored.FlipbookFrameRate == 20.0f);
		CHECK(reader.AtEnd());
		large.FlipbookFrames = 257;
		ByteWriter refused;
		CHECK_FALSE(Texture::Write(refused, large));
		CHECK(refused.Empty());

		ByteWriter old;
		old.WriteUInt32(Texture::MAGIC);
		old.WriteUInt16(3);
		old.WriteUInt8(static_cast<uint8_t>(TextureFormat::RGBA8));
		old.WriteUInt32(2);
		old.WriteUInt32(2);
		old.WriteUInt8(2);
		old.WriteUInt8(4);
		old.WriteFloat(24.0f);
		old.WriteUInt8(1);
		for (size_t index = 0; index < 16; index++)
			old.WriteUInt8(0);
		ByteReader oldReader(old.Bytes());
		TextureData oldRestored;
		REQUIRE(Texture::Read(oldReader, oldRestored));
		CHECK(oldRestored.FlipbookFrames == 4);
		CHECK(oldReader.AtEnd());
	}

	// Fixed-rate textures retain the version 4 byte layout.
	{
		TextureData source = Made(2, 2);
		source.FlipbookSide = 2;
		source.FlipbookFrames = 3;
		source.FlipbookFrameRate = 24.0f;
		ByteWriter actual;
		REQUIRE(Texture::Write(actual, source));

		ByteWriter expected;
		expected.WriteUInt32(Texture::MAGIC);
		expected.WriteUInt16(4);
		expected.WriteUInt8(static_cast<uint8_t>(source.Format));
		expected.WriteUInt32(source.Width);
		expected.WriteUInt32(source.Height);
		expected.WriteUInt8(source.FlipbookSide);
		expected.WriteUInt16(source.FlipbookFrames);
		expected.WriteFloat(source.FlipbookFrameRate);
		expected.WriteUInt8(1);
		expected.WriteRaw(source.Pixels.data(), source.Pixels.size());
		REQUIRE(actual.Bytes().size() == expected.Bytes().size());
		CHECK(std::equal(actual.Bytes().begin(), actual.Bytes().end(), expected.Bytes().begin()));
	}

	// Variable frame durations round-trip in version 5.
	{
		TextureData source = Made(2, 2);
		source.FlipbookSide = 2;
		source.FlipbookFrames = 3;
		source.FlipbookFrameDurations = {0.04f, 0.10f, 0.06f};
		REQUIRE(source.IsValid());
		ByteWriter writer;
		REQUIRE(Texture::Write(writer, source));
		ByteReader header(writer.Bytes());
		CHECK(header.ReadUInt32() == Texture::MAGIC);
		CHECK(header.ReadUInt16() == 5);
		TextureData read;
		ByteReader reader(writer.Bytes());
		REQUIRE(Texture::Read(reader, read));
		CHECK(read.FlipbookFrameRate == 0.0f);
		CHECK(read.FlipbookFrameDurations == source.FlipbookFrameDurations);
		CHECK(read.Pixels == source.Pixels);
		CHECK(reader.AtEnd());
	}

	// A still image writes zeroes and reads back a still.
	{
		const TextureData source = Made(4, 4);
		CHECK_FALSE(source.IsFlipbook());

		ByteWriter writer;
		REQUIRE(Texture::Write(writer, source));

		TextureData read;
		ByteReader reader(writer.Bytes());
		REQUIRE(Texture::Read(reader, read));

		CHECK(read.FlipbookSide == 0);
		CHECK(read.FlipbookFrames == 0);
		CHECK_FALSE(read.IsFlipbook());
	}

	// A version 1 file still reads, as a still image.
	{
		// **Not compatibility for its own sake** - this is pre-release and a format
		// break is acceptable. The absent case has an obviously right answer: a v1
		// file is a still image, which is what zeroes already mean, so refusing one
		// would make every baked texture on disk unreadable to buy nothing.
		ByteWriter writer;
		writer.WriteUInt32(Texture::MAGIC);
		writer.WriteUInt16(1);
		writer.WriteUInt8(static_cast<uint8_t>(TextureFormat::RGBA8));
		writer.WriteUInt32(2);
		writer.WriteUInt32(1);
		for (size_t index = 0; index < 2 * 1 * 4; index++) {
			writer.WriteUInt8(static_cast<uint8_t>(index));
		}

		TextureData read;
		ByteReader reader(writer.Bytes());
		REQUIRE(Texture::Read(reader, read));

		CHECK(read.Width == 2);
		CHECK(read.Height == 1);
		CHECK(read.FlipbookSide == 0);
		CHECK(read.FlipbookFrameRate == 0.0f);
		CHECK(reader.AtEnd());
	}

	// Version 5 preserves a 4096-cell variable-duration atlas.
	{
		TextureData large = Made(64, 64);
		large.FlipbookSide = 64;
		large.FlipbookFrames = 4096;
		large.FlipbookFrameDurations.assign(4096, .125f);
		ByteWriter writer;
		REQUIRE(Texture::Write(writer, large));
		TextureData restored;
		ByteReader reader(writer.Bytes());
		REQUIRE(Texture::Read(reader, restored));
		CHECK(restored.FlipbookSide == 64);
		CHECK(restored.FlipbookFrames == 4096);
		CHECK(restored.FlipbookFrameDurations == large.FlipbookFrameDurations);
		CHECK(reader.AtEnd());
	}
}

TEST_CASE("malformed flipbook timing or frame counts cannot replace a valid texture", "[assets][texture]") {
	// Malformed variable durations cannot replace a valid texture.
	{
		TextureData source = Made(2, 2);
		source.FlipbookSide = 2;
		source.FlipbookFrames = 3;
		source.FlipbookFrameDurations = {0.04f, 0.10f, 0.06f};
		const auto refusedWriter = [&](const TextureData &bad) {
			ByteWriter writer;
			CHECK_FALSE(Texture::Write(writer, bad));
			CHECK(writer.Empty());
		};
		TextureData bad = source;
		bad.FlipbookFrameDurations.pop_back();
		refusedWriter(bad);
		bad = source;
		bad.FlipbookFrameDurations[1] = 0.0f;
		refusedWriter(bad);
		bad = source;
		bad.FlipbookFrameDurations[1] = std::numeric_limits<float>::infinity();
		refusedWriter(bad);
		bad = source;
		bad.FlipbookFrameRate = 12.0f;
		refusedWriter(bad);

		ByteWriter malformed;
		malformed.WriteUInt32(Texture::MAGIC);
		malformed.WriteUInt16(5);
		malformed.WriteUInt8(static_cast<uint8_t>(TextureFormat::RGBA8));
		malformed.WriteUInt32(2);
		malformed.WriteUInt32(2);
		malformed.WriteUInt8(2);
		malformed.WriteUInt16(3);
		malformed.WriteFloat(0.0f);
		malformed.WriteUInt16(2); // A count that would drop the third frame.
		TextureData held = Made(1, 1);
		held.Pixels[0] = std::byte{0x5A};
		ByteReader reader(malformed.Bytes());
		CHECK_FALSE(Texture::Read(reader, held));
		CHECK(held.Width == 1);
		CHECK(held.Pixels[0] == std::byte{0x5A});
	}

	// Legacy frame count is clamped but version 4 refuses one past the grid.
	{
		// Older files retain their reader contract; a new file must not silently
		// change an authored frame count when it crosses the content boundary.
		ByteWriter writer;
		writer.WriteUInt32(Texture::MAGIC);
		writer.WriteUInt16(3);
		writer.WriteUInt8(static_cast<uint8_t>(TextureFormat::RGBA8));
		writer.WriteUInt32(2);
		writer.WriteUInt32(2);
		writer.WriteUInt8(2);	// A 2x2 grid: four cells.
		writer.WriteUInt8(200); // Claiming two hundred frames.
		writer.WriteFloat(24.0f);
		writer.WriteUInt8(1); // One level: no chain.
		for (size_t index = 0; index < 2 * 2 * 4; index++) {
			writer.WriteUInt8(0);
		}

		TextureData read;
		ByteReader reader(writer.Bytes());
		REQUIRE(Texture::Read(reader, read));
		CHECK(read.FlipbookFrames == 4);

		// A grid no version had is refused in every version, or the reader
		// returns a texture that is not valid.
		std::vector<std::byte> askew(writer.Bytes().begin(), writer.Bytes().end());
		constexpr size_t SIDE = 15;
		for (const uint8_t side : {uint8_t{3}, uint8_t{88}, uint8_t{128}}) {
			askew[SIDE] = std::byte{side};
			ByteReader again(askew);
			CHECK_FALSE(Texture::Read(again, read));
		}

		ByteWriter current;
		current.WriteUInt32(Texture::MAGIC);
		current.WriteUInt16(4);
		current.WriteUInt8(static_cast<uint8_t>(TextureFormat::RGBA8));
		current.WriteUInt32(2);
		current.WriteUInt32(2);
		current.WriteUInt8(2);
		current.WriteUInt16(200);
		current.WriteFloat(24.0f);
		current.WriteUInt8(1);
		for (size_t index = 0; index < 16; index++)
			current.WriteUInt8(0);
		TextureData refused;
		ByteReader currentReader(current.Bytes());
		CHECK_FALSE(Texture::Read(currentReader, refused));
		CHECK(refused.Pixels.empty());

		// A rate that is not a rate reads as "unknown" rather than being refused,
		// because every consumer already has to handle zero.
		{
			ByteWriter bad;
			bad.WriteUInt32(Texture::MAGIC);
			bad.WriteUInt16(4);
			bad.WriteUInt8(static_cast<uint8_t>(TextureFormat::RGBA8));
			bad.WriteUInt32(1);
			bad.WriteUInt32(1);
			bad.WriteUInt8(1);
			bad.WriteUInt16(1);
			bad.WriteFloat(-5.0f);
			bad.WriteUInt8(1);
			for (size_t index = 0; index < 4; index++) {
				bad.WriteUInt8(0);
			}

			TextureData negative;
			ByteReader again(bad.Bytes());
			REQUIRE(Texture::Read(again, negative));
			CHECK(negative.FlipbookFrameRate == 0.0f);
		}
	}
}

// --- the mip chain -----------------------------------------------------------

TEST_CASE(
	"a mip chain halves to one and round-trips, and a version 2 file is one level", "[assets][texture]"
) {
	// A level's extent halves and stops at one.
	{
		// The rule every graphics API uses, and the reason a level's dimensions are
		// derived rather than stored: a stored pair is the one field of a level a
		// corrupt file gets to choose.
		CHECK(MipExtent(8, 0) == 8);
		CHECK(MipExtent(8, 3) == 1);
		CHECK(MipExtent(8, 9) == 1);
		CHECK(MipExtent(5, 1) == 2);

		// A non-square image runs until *both* axes are one, which is what makes a
		// 64x1 texture keep six levels rather than one.
		CHECK(MipLevelCount(1, 1) == 1);
		CHECK(MipLevelCount(8, 8) == 4);
		CHECK(MipLevelCount(64, 1) == 7);
		CHECK(MipLevelCount(Texture::MAXIMUM_DIMENSION, Texture::MAXIMUM_DIMENSION) == 15);
	}

	// A mip chain round-trips.
	{
		TextureData source = Made(4, 2);
		GiveChain(source);
		REQUIRE(source.LevelCount() == 3);
		REQUIRE(source.IsValid());

		ByteWriter writer;
		REQUIRE(Texture::Write(writer, source));

		TextureData read;
		ByteReader reader(writer.Bytes());
		REQUIRE(Texture::Read(reader, read));

		CHECK(read.LevelCount() == 3);
		CHECK(read.Pixels == source.Pixels);
		CHECK(read.Mips == source.Mips);

		// **The levels are the tail of the payload and have no length of their
		// own**, so anything written after them would be unreachable - the same
		// property the flipbook triple is placed before the pixels to preserve.
		CHECK(reader.AtEnd());
	}

	// A version 2 file reads as a single level.
	{
		// The v1 argument, one version on: the absent case has an obviously right
		// answer, and a file with no chain is a texture with one level - which is
		// what every texture baked before v0.14 is.
		ByteWriter writer;
		writer.WriteUInt32(Texture::MAGIC);
		writer.WriteUInt16(2);
		writer.WriteUInt8(static_cast<uint8_t>(TextureFormat::RGBA8));
		writer.WriteUInt32(2);
		writer.WriteUInt32(2);
		writer.WriteUInt8(2);
		writer.WriteUInt8(3);
		writer.WriteFloat(12.0f);
		for (size_t index = 0; index < 2 * 2 * 4; index++) {
			writer.WriteUInt8(static_cast<uint8_t>(index));
		}

		TextureData read;
		ByteReader reader(writer.Bytes());
		REQUIRE(Texture::Read(reader, read));

		CHECK(read.LevelCount() == 1);
		CHECK(read.Mips.empty());
		CHECK(read.FlipbookSide == 2);
		CHECK(read.FlipbookFrames == 3);
		CHECK(reader.AtEnd());
	}
}

TEST_CASE("a mip chain whose levels disagree with the image or the file is refused", "[assets][texture]") {
	// A level whose size disagrees with its extent is invalid.
	{
		// The check that makes a chain either right or refused. A level one byte
		// short is a texture that samples off the end of its own buffer on upload,
		// and nothing downstream can tell.
		TextureData data = Made(4, 4);
		GiveChain(data);
		REQUIRE(data.IsValid());

		data.Mips[0].pop_back();
		CHECK_FALSE(data.IsValid());

		ByteWriter writer;
		CHECK_FALSE(Texture::Write(writer, data));
		CHECK(writer.Empty());
	}

	// More levels than the dimensions allow is refused.
	{
		// **Bounded by what the dimensions imply rather than by a constant**, so a
		// count is refused at the point it stops describing an image rather than at
		// some larger number that happens to be safe to allocate.
		ByteWriter writer;
		writer.WriteUInt32(Texture::MAGIC);
		writer.WriteUInt16(4);
		writer.WriteUInt8(static_cast<uint8_t>(TextureFormat::RGBA8));
		writer.WriteUInt32(4);
		writer.WriteUInt32(4);
		writer.WriteUInt8(0);
		writer.WriteUInt16(0);
		writer.WriteFloat(0.0f);
		writer.WriteUInt8(9); // A 4x4 image has three levels.
		for (size_t index = 0; index < 4 * 4 * 4; index++) {
			writer.WriteUInt8(0);
		}

		TextureData read;
		ByteReader reader(writer.Bytes());
		CHECK_FALSE(Texture::Read(reader, read));
		CHECK(read.Pixels.empty());
	}

	// A chain claiming more bytes than the file holds is refused.
	{
		// The decompression-bomb check again, now over the whole chain: the levels
		// are summed and compared against what is present before a byte is
		// allocated, so a header claiming three levels over a one-level file costs a
		// comparison.
		ByteWriter writer;
		writer.WriteUInt32(Texture::MAGIC);
		writer.WriteUInt16(4);
		writer.WriteUInt8(static_cast<uint8_t>(TextureFormat::RGBA8));
		writer.WriteUInt32(4);
		writer.WriteUInt32(4);
		writer.WriteUInt8(0);
		writer.WriteUInt16(0);
		writer.WriteFloat(0.0f);
		writer.WriteUInt8(3);
		for (size_t index = 0; index < 4 * 4 * 4; index++) {
			writer.WriteUInt8(0);
		}

		TextureData read;
		ByteReader reader(writer.Bytes());
		CHECK_FALSE(Texture::Read(reader, read));
		CHECK(read.Pixels.empty());
	}
}
