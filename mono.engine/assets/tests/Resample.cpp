// The box filter and the mip chain built out of it.
//
// **These cases were `bake`'s until v0.15 and the arithmetic did not change when
// they moved** - only the tier it lives at, so that `assets` may build a chain
// over pixels it generated itself. What did change is the fixtures: `bake`'s
// suite fed the filter a decoded BMP, and a suite one tier down has no decoder
// to reach for, so the images here are written out by hand. That is a fair trade
// for this file - every property below is about what the filter does to bytes,
// not about where the bytes came from.

#include <engine/assets/Resample.hpp>
#include <engine/assets/Texture.hpp>
#include <engine/assets/TexturePixel.hpp>
#include <engine/core/Float16.hpp>
#include <engine/core/ImageLimits.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.assets.resample")

using engine::assets::BuildMipChain;
using engine::assets::LoadTexturePixel;
using engine::assets::MipChainLevels;
using engine::assets::MipExtent;
using engine::assets::MipLevelCount;
using engine::assets::ResizeImage;
using engine::assets::TextureData;
using engine::assets::TextureFormat;
using engine::assets::TexturePixel;

namespace {

	struct Pixel {
		int R = 0;
		int G = 0;
		int B = 0;
		int A = 0;

		bool operator==(const Pixel &) const = default;
	};

	Pixel At(const TextureData &image, uint32_t x, uint32_t y) {
		const size_t offset = (static_cast<size_t>(y) * image.Width + x) * 4;
		return Pixel{
			static_cast<int>(image.Pixels[offset]),
			static_cast<int>(image.Pixels[offset + 1]),
			static_cast<int>(image.Pixels[offset + 2]),
			static_cast<int>(image.Pixels[offset + 3]),
		};
	}

	// Two by two: red and green over blue and yellow.
	//
	// **Four saturated colours no two of which share a channel value**, so an
	// average is a number none of the four holds and a nearest sample is exactly
	// one of them. That is what tells the two apart in one assertion.
	TextureData Quad() {
		constexpr std::array<Pixel, 4> COLOURS{
			Pixel{255, 0, 0, 255},
			Pixel{0, 255, 0, 255},
			Pixel{0, 0, 255, 255},
			Pixel{255, 255, 0, 255},
		};

		TextureData image;
		image.Width = 2;
		image.Height = 2;
		image.Format = TextureFormat::RGBA8;
		image.Pixels.resize(4 * 4);

		for (size_t index = 0; index < COLOURS.size(); index++) {
			const Pixel &colour = COLOURS[index];
			image.Pixels[index * 4] = static_cast<std::byte>(colour.R);
			image.Pixels[index * 4 + 1] = static_cast<std::byte>(colour.G);
			image.Pixels[index * 4 + 2] = static_cast<std::byte>(colour.B);
			image.Pixels[index * 4 + 3] = static_cast<std::byte>(colour.A);
		}
		return image;
	}

	// A sheet of `side * side` cells, each `cell` pixels square, where every cell
	// is one flat colour and the colours differ.
	//
	// **Flat cells with hard borders between them**, which is what makes bleeding
	// visible: a level built across a cell boundary averages two colours and lands
	// somewhere neither cell holds.
	TextureData Sheet(uint8_t side, uint32_t cell, uint8_t frames) {
		TextureData sheet;
		sheet.Width = side * cell;
		sheet.Height = side * cell;
		sheet.Format = TextureFormat::RGBA8;
		sheet.FlipbookSide = side;
		sheet.FlipbookFrames = frames;
		sheet.FlipbookFrameRate = 12.0f;
		sheet.Pixels.resize(static_cast<size_t>(sheet.Width) * sheet.Height * 4);

		for (uint32_t row = 0; row < sheet.Height; row++) {
			for (uint32_t column = 0; column < sheet.Width; column++) {
				const uint32_t cellIndex = (row / cell) * side + (column / cell);
				const size_t offset = (static_cast<size_t>(row) * sheet.Width + column) * 4;
				sheet.Pixels[offset] = static_cast<std::byte>(cellIndex * 40 + 10);
				sheet.Pixels[offset + 1] = std::byte{0};
				sheet.Pixels[offset + 2] = std::byte{0};
				sheet.Pixels[offset + 3] = std::byte{255};
			}
		}
		return sheet;
	}
}

TEST_CASE(
	"a resize box-filters, refuses nothing, and keeps the flipbook but not a chain it cannot carry",
	"[assets][resample]"
) {
	// A box filter averages rather than samples.
	{
		const TextureData source = Quad();

		TextureData half;
		REQUIRE(ResizeImage(source, 1, 1, half));
		CHECK(half.Width == 1);
		CHECK(half.Height == 1);

		// The mean of red, green, blue and yellow. A nearest sample would give one
		// of the four corners, which is what aliases into speckle at distance.
		CHECK(
			At(half, 0, 0) ==
			Pixel{(255 + 0 + 0 + 255) / 4, (0 + 255 + 0 + 255) / 4, (0 + 0 + 255 + 0) / 4, 255}
		);
	}

	// Resizing to nothing is refused.
	{
		const TextureData source = Quad();
		TextureData out;

		CHECK_FALSE(ResizeImage(source, 0, 1, out));
		CHECK_FALSE(ResizeImage(source, 1, 0, out));
		CHECK_FALSE(ResizeImage(source, 100000, 1, out));
		CHECK_FALSE(ResizeImage(TextureData{}, 1, 1, out));
	}

	// An upscale duplicates rather than inventing detail.
	{
		const TextureData source = Quad();

		TextureData bigger;
		REQUIRE(ResizeImage(source, 4, 4, bigger));

		CHECK(At(bigger, 0, 0) == Pixel{255, 0, 0, 255});
		CHECK(At(bigger, 1, 0) == Pixel{255, 0, 0, 255});
		CHECK(At(bigger, 3, 3) == Pixel{255, 255, 0, 255});
	}

	// A resize keeps the flipbook it was given.
	{
		// **The failure this pins would have looked like a broken decoder.** A GIF
		// larger than `--max-texture` goes through a resize on its way to disk, and
		// a resize that dropped these three fields would turn every big imported
		// animation back into an anonymous atlas - with the decoder working
		// perfectly the whole time.
		const TextureData source = Sheet(2, 4, 3);

		TextureData smaller;
		REQUIRE(ResizeImage(source, 2, 2, smaller));

		CHECK(smaller.Width == 2);
		CHECK(smaller.FlipbookSide == source.FlipbookSide);
		CHECK(smaller.FlipbookFrames == 3);
		CHECK(smaller.FlipbookFrameRate == source.FlipbookFrameRate);
	}

	// A resize drops the chain it cannot carry.
	{
		// A chain describes one image at one size. Carrying the old levels past a
		// resize would leave level 1 larger than level 0, which `IsValid` refuses and
		// a GPU would read off the end of.
		TextureData source = Quad();
		REQUIRE(BuildMipChain(source));
		REQUIRE(source.LevelCount() == 2);

		TextureData bigger;
		REQUIRE(ResizeImage(source, 4, 4, bigger));
		CHECK(bigger.Mips.empty());
		CHECK(bigger.IsValid());
	}

	// A same-size resize copies the base level without retaining mips.
	{
		TextureData source = Sheet(2, 4, 3);
		source.FlipbookFrameRate = 0.0f;
		source.FlipbookFrameDurations = {0.04f, 0.10f, 0.06f};
		REQUIRE(BuildMipChain(source));
		REQUIRE_FALSE(source.Mips.empty());

		TextureData out;
		REQUIRE(ResizeImage(source, source.Width, source.Height, out));
		CHECK(out.Pixels == source.Pixels);
		CHECK(out.Format == source.Format);
		CHECK(out.FlipbookSide == source.FlipbookSide);
		CHECK(out.FlipbookFrames == source.FlipbookFrames);
		CHECK(out.FlipbookFrameRate == source.FlipbookFrameRate);
		CHECK(out.FlipbookFrameDurations == source.FlipbookFrameDurations);
		CHECK(out.Mips.empty());
		CHECK(out.IsValid());

		REQUIRE(ResizeImage(source, source.Width, source.Height, source));
		CHECK(source.Mips.empty());
		CHECK(source.IsValid());
		CHECK(source.FlipbookFrameDurations == out.FlipbookFrameDurations);
	}

	// A resized flipbook retains variable timing.
	{
		TextureData source = Sheet(2, 4, 3);
		source.FlipbookFrameRate = 0.0f;
		source.FlipbookFrameDurations = {0.04f, 0.10f, 0.06f};
		TextureData resized;
		REQUIRE(ResizeImage(source, 8, 8, resized));
		CHECK(resized.FlipbookFrameDurations == source.FlipbookFrameDurations);
		CHECK(resized.IsValid());
	}
}

TEST_CASE("typed resampling preserves packed channels and floating HDR values", "[assets][resample]") {
	TextureData packed;
	packed.Width = 2;
	packed.Height = 1;
	packed.Format = TextureFormat::RGBA4_UNORM;
	packed.Pixels = {std::byte{0x21}, std::byte{0x43}, std::byte{0xef}, std::byte{0xdc}};
	TextureData packedMean;
	REQUIRE(ResizeImage(packed, 1, 1, packedMean));
	// Nibbles are R/G/B/A from low to high. Half steps round up explicitly.
	CHECK((packedMean.Pixels == std::vector<std::byte>{std::byte{0x88}, std::byte{0x98}}));

	TextureData half;
	half.Width = 2;
	half.Height = 1;
	half.Format = TextureFormat::RGBA16_FLOAT;
	half.Pixels = {
		std::byte{0x00},
		std::byte{0x3c},
		std::byte{0x00},
		std::byte{0xc2},
		std::byte{0x00},
		std::byte{0x38},
		std::byte{0x00},
		std::byte{0x3c},
		std::byte{0x00},
		std::byte{0x42},
		std::byte{0x00},
		std::byte{0x45},
		std::byte{0x00},
		std::byte{0x3c},
		std::byte{0x00},
		std::byte{0x42}
	};
	TextureData halfMean;
	REQUIRE(ResizeImage(half, 1, 1, halfMean));
	TexturePixel halfValue{};
	REQUIRE(LoadTexturePixel(TextureFormat::RGBA16_FLOAT, halfMean.Pixels, halfValue));
	CHECK((halfValue == TexturePixel{2, 1, .75, 2}));

	TextureData single;
	single.Width = 2;
	single.Height = 1;
	single.Format = TextureFormat::R32_FLOAT;
	single.Pixels.resize(8);
	const std::array<float, 2> rValues{-2.0f, 6.0f};
	for (size_t index = 0; index < rValues.size(); index++) {
		const uint32_t bits = std::bit_cast<uint32_t>(rValues[index]);
		for (size_t byte = 0; byte < 4; byte++)
			single.Pixels[index * 4 + byte] = std::byte((bits >> (byte * 8)) & 0xffu);
	}
	TextureData singleMean;
	REQUIRE(ResizeImage(single, 1, 1, singleMean));
	TexturePixel singleValue{};
	REQUIRE(LoadTexturePixel(TextureFormat::R32_FLOAT, singleMean.Pixels, singleValue));
	CHECK((singleValue == TexturePixel{2, 0, 0, 1}));
}

TEST_CASE("box resampling covers every stored texture format", "[assets][resample]") {
	auto resize = [](TextureFormat format, std::vector<std::byte> input, std::vector<std::byte> expected) {
		TextureData source;
		source.Width = 2;
		source.Height = 1;
		source.Format = format;
		source.Pixels = std::move(input);
		TextureData output;
		REQUIRE(ResizeImage(source, 1, 1, output));
		CHECK(output.Format == format);
		CHECK(output.Pixels == expected);
	};
	const std::vector<std::byte> twoRgba8{
		std::byte{0},
		std::byte{2},
		std::byte{4},
		std::byte{6},
		std::byte{2},
		std::byte{4},
		std::byte{6},
		std::byte{8}
	};
	const std::vector<std::byte> meanRgba8{std::byte{1}, std::byte{3}, std::byte{5}, std::byte{7}};
	resize(TextureFormat::RGBA8, twoRgba8, meanRgba8);
	resize(TextureFormat::RGBA8_LINEAR, twoRgba8, meanRgba8);
	resize(TextureFormat::R8, {std::byte{0}, std::byte{2}}, {std::byte{1}});
	const std::vector<std::byte> twoRgba4{std::byte{0x20}, std::byte{0x64}, std::byte{0x42}, std::byte{0x86}};
	const std::vector<std::byte> meanRgba4{std::byte{0x31}, std::byte{0x75}};
	resize(TextureFormat::RGBA4_UNORM, twoRgba4, meanRgba4);
	resize(TextureFormat::RGBA4_SRGB, twoRgba4, meanRgba4);
	resize(
		TextureFormat::RGBA16_FLOAT,
		{std::byte{0x00},
		 std::byte{0x3c},
		 std::byte{0x00},
		 std::byte{0xc2},
		 std::byte{0x00},
		 std::byte{0x38},
		 std::byte{0x00},
		 std::byte{0x3c},
		 std::byte{0x00},
		 std::byte{0x42},
		 std::byte{0x00},
		 std::byte{0x45},
		 std::byte{0x00},
		 std::byte{0x3c},
		 std::byte{0x00},
		 std::byte{0x42}},
		{std::byte{0x00},
		 std::byte{0x40},
		 std::byte{0x00},
		 std::byte{0x3c},
		 std::byte{0x00},
		 std::byte{0x3a},
		 std::byte{0x00},
		 std::byte{0x40}}
	);
	auto floatBytes = [](std::initializer_list<float> values) {
		std::vector<std::byte> bytes;
		for (float value : values) {
			const uint32_t bits = std::bit_cast<uint32_t>(value);
			for (uint32_t shift = 0; shift < 32; shift += 8)
				bytes.push_back(std::byte((bits >> shift) & 0xffu));
		}
		return bytes;
	};
	resize(TextureFormat::RGBA32_FLOAT, floatBytes({0, -2, 1, -3, 4, 4, 3, 1}), floatBytes({2, 1, 2, -1}));
	resize(
		TextureFormat::R16_FLOAT,
		{std::byte{0x00}, std::byte{0xc0}, std::byte{0x00}, std::byte{0x44}},
		{std::byte{0x00}, std::byte{0x3c}}
	);
	resize(TextureFormat::R32_FLOAT, floatBytes({-4, 6}), floatBytes({1}));
}

TEST_CASE("typed mip levels use the same numeric filter without clamping", "[assets][resample]") {
	TextureData source;
	source.Width = 4;
	source.Height = 1;
	source.Format = TextureFormat::R16_FLOAT;
	for (float value : {-2.0f, 0.0f, 2.0f, 4.0f}) {
		const uint16_t bits = engine::core::EncodeFloat16(value);
		source.Pixels.push_back(std::byte(bits & 0xffu));
		source.Pixels.push_back(std::byte(bits >> 8));
	}
	TextureData chained = source;
	REQUIRE(BuildMipChain(chained));
	REQUIRE(chained.Mips.size() == 2);
	TexturePixel first{}, second{}, final{};
	REQUIRE(LoadTexturePixel(
		TextureFormat::R16_FLOAT, std::span<const std::byte>(chained.Mips[0]).first(2), first
	));
	CHECK(first[0] == -1.0);
	REQUIRE(LoadTexturePixel(
		TextureFormat::R16_FLOAT, std::span<const std::byte>(chained.Mips[0]).subspan(2, 2), second
	));
	CHECK(second[0] == 3.0);
	REQUIRE(LoadTexturePixel(
		TextureFormat::R16_FLOAT, std::span<const std::byte>(chained.Mips[1]).first(2), final
	));
	CHECK(final[0] == 1.0);
	CHECK(chained.Format == TextureFormat::R16_FLOAT);
}

TEST_CASE(
	"a mip chain halves from the level above, rebuilds rather than appends, and stops before flipbook frames "
	"bleed",
	"[assets][resample]"
) {
	// A chain halves all the way down and every level is the right size.
	{
		const TextureData source = Quad();

		TextureData chained = source;
		REQUIRE(BuildMipChain(chained));

		// 2x2 gives two levels, and the smallest is the mean of the four corners -
		// the same number `ResizeImage` produces directly, because the chain is that
		// filter run repeatedly rather than a second one.
		REQUIRE(chained.LevelCount() == 2);
		REQUIRE(chained.IsValid());
		CHECK(chained.Pixels == source.Pixels);

		TextureData direct;
		REQUIRE(ResizeImage(source, 1, 1, direct));
		CHECK(chained.Mips[0] == direct.Pixels);
	}

	// A chain is built from the level above, not from the base.
	{
		// **Successive halving, which is what a sampler interpolating between two
		// levels expects.** Filtering every level from the base instead would make
		// each one a different reconstruction of the image, and the seam between two
		// of them is what a trilinear fetch shows.
		// **An odd width, which is the only shape that tells the two apart.** Over
		// power-of-two dimensions both orders average the same source pixels and
		// agree to the byte; five columns halve to two unequal groups, and the level
		// below then weights them equally where the base would not.
		TextureData wide;
		wide.Width = 5;
		wide.Height = 1;
		wide.Format = TextureFormat::R8;
		wide.Pixels = {std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{100}};
		REQUIRE(BuildMipChain(wide));

		REQUIRE(wide.LevelCount() == 3);
		REQUIRE(wide.Mips[0].size() == 2);
		CHECK(static_cast<int>(wide.Mips[0][0]) == 0);
		CHECK(static_cast<int>(wide.Mips[0][1]) == 33);

		// 16 is (0 + 33) / 2. Filtering the base directly would give 20.
		REQUIRE(wide.Mips[1].size() == 1);
		CHECK(static_cast<int>(wide.Mips[1][0]) == 16);
	}

	// A flipbook's chain stops before frames bleed into each other.
	{
		// **The decision this case exists for.** Halving a grid of frames is only
		// safe while every destination pixel sits inside one cell, which holds
		// exactly while the cell size is still an even halving. One level further and
		// a pixel averages two frames - a ghost of the next frame, at distance, that
		// looks like the flipbook's cell arithmetic is wrong rather than like the
		// chain being one level too long.
		TextureData sheet = Sheet(2, 4, 4);
		REQUIRE(MipChainLevels(sheet) == 3);
		REQUIRE(BuildMipChain(sheet));
		REQUIRE(sheet.LevelCount() == 3);

		// The last level is one pixel a frame, and each is still its own colour
		// rather than a blend of its neighbours.
		const std::vector<std::byte> &last = sheet.Mips.back();
		REQUIRE(last.size() == 2 * 2 * 4);
		CHECK(static_cast<int>(last[0]) == 10);
		CHECK(static_cast<int>(last[4]) == 50);
		CHECK(static_cast<int>(last[8]) == 90);
		CHECK(static_cast<int>(last[12]) == 130);

		// A still image of the same size runs two levels further, to a single pixel.
		TextureData still = sheet;
		still.FlipbookSide = 0;
		still.FlipbookFrames = 0;
		still.Mips.clear();
		CHECK(MipChainLevels(still) == 4);

		// **And so does a one-cell sheet**, which is what every still GIF decodes to
		// - there is no neighbouring frame for it to bleed into. `bake::ReadGif`
		// gives a single frame a 1x1 grid, so without this case every imported still
		// would lose its levels to a neighbour that does not exist.
		TextureData single = Sheet(1, 2, 1);
		REQUIRE(single.FlipbookSide == 1);
		CHECK(MipChainLevels(single) == MipLevelCount(2, 2));
	}

	// A sheet whose cells cannot be halved gets no chain at all.
	{
		// **Refusing the chain rather than padding the cells.** A gutter would be a
		// change to what a flipbook *is* - every sampler divides the sheet by
		// `FlipbookSide` - so the honest answer for a sheet of odd cells is the
		// texture it already was.
		TextureData odd = Sheet(2, 3, 4);
		CHECK(MipChainLevels(odd) == 1);
		REQUIRE(BuildMipChain(odd));
		CHECK(odd.LevelCount() == 1);
		CHECK(odd.Mips.empty());

		// A grid the dimensions do not divide evenly is the same event: there is no
		// smaller sheet that still holds the same cells.
		TextureData ragged = Sheet(2, 3, 4);
		ragged.FlipbookSide = 4;
		CHECK(MipChainLevels(ragged) == 1);
	}

	// A built chain matches repeated resize bytes and keeps image metadata.
	{
		const TextureData source = Sheet(2, 8, 3);
		TextureData chained = source;
		std::vector<std::vector<std::byte>> expected;
		TextureData previous = source;

		for (uint32_t level = 1; level < MipChainLevels(source); level++) {
			TextureData next;
			REQUIRE(
				ResizeImage(previous, MipExtent(source.Width, level), MipExtent(source.Height, level), next)
			);
			expected.push_back(next.Pixels);
			previous = std::move(next);
		}

		REQUIRE(BuildMipChain(chained));
		CHECK(chained.Mips == expected);
		CHECK(chained.Width == source.Width);
		CHECK(chained.Height == source.Height);
		CHECK(chained.Format == source.Format);
		CHECK(chained.Pixels == source.Pixels);
		CHECK(chained.FlipbookSide == source.FlipbookSide);
		CHECK(chained.FlipbookFrames == source.FlipbookFrames);
		CHECK(chained.FlipbookFrameRate == source.FlipbookFrameRate);
		CHECK(chained.LevelCount() == MipChainLevels(source));
		CHECK(chained.IsValid());

		for (size_t index = 0; index < chained.Mips.size(); index++) {
			const uint32_t level = static_cast<uint32_t>(index) + 1;
			const size_t expectedBytes = static_cast<size_t>(MipExtent(source.Width, level)) *
										 MipExtent(source.Height, level) *
										 engine::assets::BytesPerPixel(source.Format);
			CHECK(chained.Mips[index].size() == expectedBytes);
		}
	}

	// Building a chain twice gives the same chain.
	{
		// **Rebuilt rather than appended to**, because a graph may be run twice and
		// a pipeline that added levels each time would produce a different file every
		// bake.
		TextureData once = Quad();
		REQUIRE(BuildMipChain(once));

		TextureData twice = once;
		REQUIRE(BuildMipChain(twice));
		CHECK(twice.Mips == once.Mips);
	}

	// A failed chain build leaves the input levels alone.
	{
		TextureData invalid;
		invalid.Width = 2;
		invalid.Height = 2;
		invalid.Pixels = {std::byte{7}};
		invalid.Mips = {{std::byte{19}}};
		const auto priorMips = invalid.Mips;

		CHECK_FALSE(BuildMipChain(invalid));
		CHECK(invalid.Mips == priorMips);
		CHECK_FALSE(invalid.IsValid());
	}
}

TEST_CASE("an image past the game side cap is shrunk, stripped to a mip or refused", "[assets][resample]") {
	using engine::assets::DropOversizedMips;
	using engine::assets::FitGameImage;
	using engine::assets::FitsGameImage;
	constexpr uint32_t CAP = engine::core::MAXIMUM_GAME_IMAGE_SIDE;

	const auto solid = [](uint32_t width, uint32_t height) {
		TextureData image;
		image.Width = width;
		image.Height = height;
		image.Format = TextureFormat::R8;
		image.Pixels.assign(size_t(width) * height, std::byte{90});
		return image;
	};

	// At the cap nothing changes, and one pixel past it on either side shrinks with
	// the aspect kept.
	{
		TextureData fits = solid(CAP, 2);
		CHECK(FitsGameImage(fits));
		CHECK(DropOversizedMips(fits));
		CHECK(fits.Width == CAP);

		TextureData out;
		REQUIRE(FitGameImage(solid(CAP * 2, 512), out));
		CHECK(out.Width == CAP);
		CHECK(out.Height == 256);
		CHECK(out.Pixels.front() == std::byte{90});
		CHECK(out.IsValid());
		REQUIRE(FitGameImage(solid(3, CAP + 1), out));
		CHECK(out.Width == 2);
		CHECK(out.Height == CAP);
		REQUIRE(FitGameImage(solid(1, CAP * 4), out));
		CHECK(out.Width == 1);
		CHECK(out.Height == CAP);
	}

	// A baked chain gives up its top levels and keeps the rest, by either path.
	{
		TextureData baked = solid(CAP * 4, 8);
		REQUIRE(BuildMipChain(baked));
		const uint32_t levels = baked.LevelCount();
		TextureData copied;
		REQUIRE(FitGameImage(baked, copied));
		REQUIRE(DropOversizedMips(baked));
		CHECK(baked.Width == CAP);
		CHECK(baked.Height == 2);
		CHECK(baked.LevelCount() == levels - 2);
		CHECK(baked.IsValid());
		CHECK(copied.Width == baked.Width);
		CHECK(copied.Pixels == baked.Pixels);
		CHECK(copied.Mips == baked.Mips);
	}

	// With no level that fits a container is refused and left alone.
	{
		TextureData bare = solid(CAP + 1, 4);
		CHECK_FALSE(DropOversizedMips(bare));
		CHECK(bare.Width == CAP + 1);
		CHECK(bare.IsValid());
		TextureData out = solid(1, 1);
		CHECK_FALSE(FitGameImage(TextureData{}, out));
		CHECK(out.Width == 1);
	}

	// A flipbook sheet keeps a whole number of pixels in every cell.
	{
		TextureData sheet = solid(4 * 1500, 4 * 700);
		sheet.FlipbookSide = 4;
		sheet.FlipbookFrames = 7;
		sheet.FlipbookFrameRate = 12.0f;
		TextureData out;
		REQUIRE(FitGameImage(sheet, out));
		CHECK(FitsGameImage(out));
		CHECK(out.Width == 4 * 1024);
		CHECK(out.Height == 4 * 477);
		CHECK(out.FlipbookFrames == 7);
		CHECK(out.FlipbookFrameRate == 12.0f);
	}
}
