#include "Fixtures.hpp"
#include "Images.hpp"

#include <engine/imagecodec/Image.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.imagecodec.image")
using namespace engine::imagecodec;
using namespace fixtures;
namespace {
	struct Pixel {
		int R = 0, G = 0, B = 0, A = 0;
		bool operator==(const Pixel &) const = default;
	};
	Pixel At(const Image &image, uint32_t x, uint32_t y) {
		const size_t offset = (static_cast<size_t>(y) * image.Width + x) * 4;
		return {
			static_cast<int>(image.Pixels[offset]),
			static_cast<int>(image.Pixels[offset + 1]),
			static_cast<int>(image.Pixels[offset + 2]),
			static_cast<int>(image.Pixels[offset + 3])
		};
	}
	bool ReadImage(std::span<const std::byte> bytes, Image &out, std::string &failure) {
		return Decode(
			bytes, !bytes.empty() && bytes[0] == std::byte{0x89} ? Format::Png : Format::Jpeg, out, failure
		);
	}
	Image Decoded(std::span<const uint8_t> bytes) {
		Image out;
		std::string failure;
		REQUIRE(ReadImage(Bytes(bytes), out, failure));
		REQUIRE(failure.empty());
		return out;
	}
}

TEST_CASE("every png colour type and bit depth expands to RGBA8", "[imagecodec]") {
	// Plain RGB, read in adapter byte order.
	const Image rgb = Decoded(PNG_RGB);
	CHECK(rgb.Width == 2);
	CHECK(rgb.Height == 2);
	CHECK(At(rgb, 0, 0) == Pixel{255, 0, 0, 255});
	CHECK(At(rgb, 1, 0) == Pixel{0, 255, 0, 255});
	CHECK(At(rgb, 0, 1) == Pixel{0, 0, 255, 255});
	CHECK(At(rgb, 1, 1) == Pixel{255, 255, 0, 255});

	// Sub and Paeth, with the specification's arithmetic done by hand. A Paeth
	// predictor computed in bytes rather than in `int` wraps on the subtraction
	// and produces a picture that decodes cleanly and looks like noise.
	const Image filtered = Decoded(PNG_RGBA_FILTERED);
	CHECK(At(filtered, 0, 0) == Pixel{10, 20, 30, 40});
	CHECK(At(filtered, 1, 0) == Pixel{15, 25, 35, 45});
	CHECK(At(filtered, 0, 1) == Pixel{11, 21, 31, 41});
	CHECK(At(filtered, 1, 1) == Pixel{17, 27, 37, 47});

	// A palette expands through its palette and its transparency.
	const Image palette = Decoded(PNG_PALETTE);
	CHECK(At(palette, 0, 0) == Pixel{9, 8, 7, 255});
	CHECK(At(palette, 1, 0) == Pixel{6, 5, 4, 128});

	// Sub-byte grey and palette samples unpack their bits across byte and row edges.
	const Image oneBit = Decoded(PNG_GREY_ONE_BIT);
	CHECK(At(oneBit, 0, 0) == Pixel{255, 255, 255, 255});
	CHECK(At(oneBit, 1, 0) == Pixel{0, 0, 0, 0});
	CHECK(At(oneBit, 8, 0) == Pixel{255, 255, 255, 255});
	CHECK(At(oneBit, 7, 1) == Pixel{0, 0, 0, 0});
	CHECK(At(oneBit, 8, 1) == Pixel{255, 255, 255, 255});
	const Image twoBit = Decoded(PNG_PALETTE_TWO_BIT);
	CHECK(At(twoBit, 0, 0) == Pixel{70, 80, 90, 255});
	CHECK(At(twoBit, 1, 0) == Pixel{10, 20, 30, 255});
	CHECK(At(twoBit, 2, 0) == Pixel{40, 50, 60, 255});

	// Grey-alpha is widened rather than kept as two channels, so a renderer
	// never has to ask how many channels an arbitrary texture has.
	const Image greyAlpha = Decoded(PNG_GREY_ALPHA);
	CHECK(At(greyAlpha, 0, 0) == Pixel{100, 100, 100, 200});
	CHECK(At(greyAlpha, 1, 0) == Pixel{50, 50, 50, 25});

	// Sixteen-bit samples keep their high byte.
	CHECK(At(Decoded(PNG_SIXTEEN_BIT), 0, 0) == Pixel{0xAA, 0xCC, 0xEE, 255});

	// Colour keys make exact matches transparent, and a 16-bit key compares
	// the low bytes before the sample is reduced to eight bits.
	const Image greyKey = Decoded(PNG_GREY_KEY);
	CHECK(At(greyKey, 0, 0) == Pixel{128, 128, 128, 0});
	CHECK(At(greyKey, 1, 0) == Pixel{127, 127, 127, 255});
	const Image rgbKey = Decoded(PNG_RGB_KEY);
	CHECK(At(rgbKey, 0, 0) == Pixel{128, 10, 20, 0});
	CHECK(At(rgbKey, 1, 0) == Pixel{128, 10, 21, 255});
	const Image grey16Key = Decoded(PNG_GREY16_KEY);
	CHECK(At(grey16Key, 0, 0) == Pixel{128, 128, 128, 0});
	CHECK(At(grey16Key, 1, 0) == Pixel{128, 128, 128, 255});
	const Image rgb16Key = Decoded(PNG_RGB16_KEY);
	CHECK(At(rgb16Key, 0, 0) == Pixel{0x12, 0x56, 0x9a, 0});
	CHECK(At(rgb16Key, 1, 0) == Pixel{0x12, 0x56, 0x9a, 255});
}

TEST_CASE("baseline jpegs decode to within the transform's own rounding", "[imagecodec]") {
	// The expected values are libjpeg's, through Pillow, and the tolerance is
	// three levels: what an inverse DCT done in floats differs from one done in
	// fixed point by. Wider would stop catching a chroma plane sampled the wrong
	// way, which is tens of levels out on exactly these quadrant edges.
	const auto near = [](Pixel measured, Pixel expected) {
		CHECK(std::abs(measured.R - expected.R) <= 3);
		CHECK(std::abs(measured.G - expected.G) <= 3);
		CHECK(std::abs(measured.B - expected.B) <= 3);
		CHECK(measured.A == 255);
	};

	const Image full = Decoded(JPEG_444);
	CHECK(full.Width == 16);
	CHECK(full.Height == 16);
	near(At(full, 4, 4), {254, 0, 0, 255});
	near(At(full, 12, 4), {0, 255, 1, 255});
	near(At(full, 4, 12), {0, 0, 254, 255});
	near(At(full, 12, 12), {255, 255, 0, 255});

	// 4:2:0 chroma upsamples the way libjpeg does. Nearest-neighbour chroma
	// passes a flat field and fails here by twenty-eight levels.
	const Image subsampled = Decoded(JPEG_420);
	near(At(subsampled, 4, 4), {251, 2, 0, 255});
	near(At(subsampled, 12, 4), {1, 255, 1, 255});
	near(At(subsampled, 4, 12), {2, 0, 252, 255});
	near(At(subsampled, 12, 12), {255, 254, 0, 255});

	// Greyscale widens to four equal channels: the BT.601 luma of pure red,
	// green, blue and yellow.
	const Image grey = Decoded(JPEG_GREY);
	near(At(grey, 4, 4), {76, 76, 76, 255});
	near(At(grey, 12, 4), {150, 150, 150, 255});
	near(At(grey, 4, 12), {29, 29, 29, 255});
	near(At(grey, 12, 12), {226, 226, 226, 255});
	CHECK(At(grey, 4, 4).R == At(grey, 4, 4).G);
	CHECK(At(grey, 4, 4).G == At(grey, 4, 4).B);
}

TEST_CASE("interlaced pngs and progressive jpegs are refused by name", "[imagecodec]") {
	Image image;
	std::string failure;

	// Half-reading an interlaced png produces the right picture wrong
	// everywhere, and a progressive jpeg read as baseline looks like a quality
	// setting rather than a bug. Both are worse than a refusal.
	CHECK_FALSE(ReadImage(Bytes(PNG_INTERLACED), image, failure));
	CHECK(failure.find("interlaced") != std::string::npos);
	CHECK_FALSE(ReadImage(Bytes(JPEG_PROGRESSIVE), image, failure));
	CHECK(failure.find("progressive") != std::string::npos);
	CHECK(image.Pixels.empty());
}

TEST_CASE("every truncation and byte flip of a fixture is refused or whole, never half", "[imagecodec]") {
	const Image original = Decoded(PNG_RGB);

	// A prefix either decodes to the whole picture or refuses and leaves the
	// caller's prior pixels in place.
	const auto truncations = [&](std::span<const std::byte> bytes, Format format) {
		for (size_t length = 0; length < bytes.size(); length++) {
			Image out = original;
			std::string failure;
			CAPTURE(length);
			if (Decode(bytes.first(length), format, out, failure)) {
				REQUIRE(out.Width != 0);
				REQUIRE(out.Height != 0);
				CHECK(out.Pixels.size() == static_cast<size_t>(out.Width) * out.Height * 4);
			} else {
				CHECK(out.Pixels == original.Pixels);
				CHECK_FALSE(failure.empty());
			}
		}
	};
	truncations(Bytes(JPEG_444), Format::Jpeg);
	truncations(Bytes(JPEG_GREY), Format::Jpeg);

	for (Format format : {Format::Png, Format::Jpeg}) {
		const auto bytes = format == Format::Png ? fixtures::GreyPng(16, 16) : fixtures::GreyJpeg(16, 16);
		truncations(bytes, format);
		for (size_t offset = 0; offset < bytes.size(); offset++) {
			auto corrupt = bytes;
			corrupt[offset] ^= std::byte{0xff};
			Image out = original;
			std::string failure;
			if (!Decode(corrupt, format, out, failure)) CHECK(out.Pixels == original.Pixels);
		}
	}
}

TEST_CASE("a corrupt png chunk is refused rather than decoded", "[imagecodec]") {
	std::vector<uint8_t> corrupt(PNG_RGB.begin(), PNG_RGB.end());

	// One flipped byte inside the compressed data. Without the chunk checksum
	// this is a picture of static rather than a refusal, and the file it came
	// from is a truncated download nobody would think to suspect.
	corrupt[50] ^= 0xFF;

	Image image;
	std::string failure;
	CHECK_FALSE(ReadImage(Bytes(corrupt), image, failure));
	CHECK_FALSE(failure.empty());
}

TEST_CASE("png inflation stops at the header size and still rejects short streams", "[imagecodec]") {
	Image image = Decoded(PNG_RGB);
	const Image original = image;
	std::string failure;

	SECTION("excess output is refused by the bounded sink") {
		CHECK_FALSE(ReadImage(Bytes(PNG_EXCESS_INFLATION), image, failure));
		CHECK(failure == "png: inflated data exceeds the header size");
	}
	SECTION("short output still fails the exact size check") {
		CHECK_FALSE(ReadImage(Bytes(PNG_SHORT_INFLATION), image, failure));
		CHECK(failure == "png: inflated size disagrees with the header");
	}

	CHECK(image.Width == original.Width);
	CHECK(image.Height == original.Height);
	CHECK(image.Pixels == original.Pixels);
}

TEST_CASE("base64 accepts canonical vectors and roundtrips every byte", "[imagecodec]") {
	for (const auto &[plain, encoded] : std::array<std::pair<std::string_view, std::string_view>, 7>{
			 {{"", ""},
			  {"f", "Zg=="},
			  {"fo", "Zm8="},
			  {"foo", "Zm9v"},
			  {"foob", "Zm9vYg=="},
			  {"fooba", "Zm9vYmE="},
			  {"foobar", "Zm9vYmFy"}}
		 }) {
		std::vector<std::byte> decoded;
		std::string result, failure;
		REQUIRE(DecodeBase64(encoded, decoded, failure));
		CHECK(
			decoded == std::vector<std::byte>(
						   std::as_bytes(std::span(plain)).begin(), std::as_bytes(std::span(plain)).end()
					   )
		);
		REQUIRE(EncodeBase64(decoded, result, failure));
		CHECK(result == encoded);
	}
	std::vector<std::byte> all(256);
	for (size_t i = 0; i < all.size(); i++)
		all[i] = static_cast<std::byte>(i);
	std::string text, failure;
	std::vector<std::byte> restored;
	REQUIRE(EncodeBase64(all, text, failure));
	REQUIRE(DecodeBase64(text, restored, failure));
	CHECK(restored == all);
}

TEST_CASE("noncanonical base64 and excess bytes preserve prior outputs", "[imagecodec]") {
	const std::vector<std::byte> original{std::byte{71}};
	for (std::string_view malformed :
		 {"A",
		  "AAA",
		  "=AAA",
		  "A=AA",
		  "AA=A",
		  "AA==AAAA",
		  "AAA=AAAA",
		  "AB==",
		  "AAB=",
		  "AA-_",
		  "AA\nA",
		  "AA A",
		  "data:image/png;base64,AA=="}) {
		std::vector<std::byte> out = original;
		std::string failure;
		CAPTURE(malformed);
		CHECK_FALSE(DecodeBase64(malformed, out, failure));
		CHECK(out == original);
		CHECK_FALSE(failure.empty());
	}
	std::vector<std::byte> out = original;
	std::string failure;
	CHECK_FALSE(DecodeBase64("AAAA", out, failure, 2));
	CHECK(out == original);
	REQUIRE(DecodeBase64("AAA=", out, failure, 2));
	CHECK(out.size() == 2);
	std::string text = "prior";
	CHECK_FALSE(EncodeBase64(out, text, failure, 1));
	CHECK(text == "prior");
}

TEST_CASE("raw RGBA8 enforces exact dimensions and 1080p budget atomically", "[imagecodec]") {
	const Image original = Decoded(PNG_RGB);
	Image out = original;
	std::string failure;
	std::vector<std::byte> pixels(8294400, std::byte{128});
	REQUIRE(DecodeRaw(1920, 1080, pixels, out, failure));
	CHECK(out.Width == 1920);
	CHECK(out.Height == 1080);
	CHECK(out.Pixels == pixels);
	std::string base64;
	REQUIRE(EncodeBase64(pixels, base64, failure));
	CHECK(base64.size() == 11059200);
	std::vector<std::byte> restored;
	REQUIRE(DecodeBase64(base64, restored, failure));
	CHECK(restored == pixels);
	base64.append("AAAA");
	CHECK_FALSE(DecodeBase64(base64, restored, failure));
	CHECK(restored == pixels);
	out = original;
	for (auto [width, height] : std::array<std::pair<uint32_t, uint32_t>, 5>{
			 {{0, 1}, {1921, 1080}, {1920, 1081}, {UINT32_MAX, UINT32_MAX}, {2, 1}}
		 }) {
		CAPTURE(width, height);
		CHECK_FALSE(DecodeRaw(width, height, pixels, out, failure));
		CHECK(out.Pixels == original.Pixels);
		CHECK(out.Width == original.Width);
	}
	const std::array<std::byte, 8> raw{
		std::byte{0},
		std::byte{100},
		std::byte{255},
		std::byte{0},
		std::byte{20},
		std::byte{30},
		std::byte{40},
		std::byte{128}
	};
	REQUIRE(DecodeRaw(2, 1, raw, out, failure));
	CHECK(At(out, 0, 0) == Pixel{0, 100, 255, 0});
	CHECK(At(out, 1, 0) == Pixel{20, 30, 40, 128});
}

TEST_CASE("encoded imports check byte and RGBA8 ceilings and explicit format", "[imagecodec]") {
	Image out = Decoded(PNG_RGB);
	const Image original = out;
	std::string failure;
	Limits limits;
	limits.MaximumEncodedBytes = PNG_RGB.size() - 1;
	CHECK_FALSE(Decode(Bytes(PNG_RGB), Format::Png, out, failure, limits));
	limits = Limits{};
	limits.MaximumPixelBytes = 15;
	CHECK_FALSE(Decode(Bytes(PNG_RGB), Format::Png, out, failure, limits));
	limits = Limits{};
	limits.MaximumWidth = 1;
	CHECK_FALSE(Decode(Bytes(PNG_RGB), Format::Png, out, failure, limits));
	CHECK_FALSE(Decode(Bytes(PNG_RGB), Format::Jpeg, out, failure));
	CHECK_FALSE(Decode(Bytes(JPEG_GREY), Format::Png, out, failure));
	CHECK_FALSE(Decode(Bytes(PNG_RGB), static_cast<Format>(255), out, failure));
	CHECK(out.Pixels == original.Pixels);
	CHECK(out.Width == original.Width);
}

TEST_CASE("PNG and JPEG accept exact 1080p and refuse oversized headers", "[imagecodec]") {
	for (Format format : {Format::Png, Format::Jpeg}) {
		const auto pixels =
			format == Format::Png ? fixtures::GreyPng(1920, 1080) : fixtures::GreyJpeg(1920, 1080);
		Image out;
		std::string failure;
		REQUIRE(Decode(pixels, format, out, failure));
		CHECK(out.Width == 1920);
		CHECK(out.Height == 1080);
		CHECK(out.Pixels.size() == 8294400);
		CHECK(At(out, 0, 0) == Pixel{128, 128, 128, 255});
		CHECK(At(out, 1919, 1079) == Pixel{128, 128, 128, 255});
		const auto original = out.Pixels;
		for (auto [width, height] :
			 std::array<std::pair<uint16_t, uint16_t>, 2>{{{1921, 1080}, {1920, 1081}}}) {
			const auto oversized =
				format == Format::Png ? fixtures::GreyPng(width, height) : fixtures::GreyJpeg(width, height);
			CHECK_FALSE(Decode(oversized, format, out, failure));
			CHECK(out.Pixels == original);
		}
	}
}

TEST_CASE(
	"JPEG entropy ending before declared blocks refuses instead of synthesizing zeroes", "[imagecodec]"
) {
	auto bytes = fixtures::GreyJpeg(16, 16);
	// Four blocks need one entropy byte; drop it and keep the real EOI.
	bytes.erase(bytes.end() - 3);
	Image out = Decoded(PNG_RGB);
	const Image original = out;
	std::string failure;
	CHECK_FALSE(Decode(bytes, Format::Jpeg, out, failure));
	CHECK(failure == "jpeg: malformed entropy-coded data");
	CHECK(out.Pixels == original.Pixels);
}

TEST_CASE("JPEG overflowing DC coefficient is refused before transform", "[imagecodec]") {
	auto bytes = fixtures::GreyJpeg(8, 8);
	// The maximum 16-bit DC times the quantizer exceeds int32.
	std::vector<std::byte> quant(129, std::byte{0});
	quant[0] = std::byte{0x10};
	for (size_t index = 0; index < 64; index++)
		quant[2 + index * 2] = std::byte{1};
	quant[1] = quant[2] = std::byte{0xff};
	std::vector<std::byte> replacement;
	fixtures::Segment(replacement, 0xdb, quant);
	bytes.erase(bytes.begin() + 2, bytes.begin() + 71);
	bytes.insert(bytes.begin() + 2, replacement.begin(), replacement.end());
	for (size_t offset = 0; offset + 22 < bytes.size(); offset++) {
		if (bytes[offset] == std::byte{0xff} && bytes[offset + 1] == std::byte{0xc4}) {
			bytes[offset + 21] = std::byte{16};
			break;
		}
	}
	bytes.erase(bytes.end() - 3);
	bytes.insert(bytes.end() - 2, {std::byte{0x7f}, std::byte{0xff}, std::byte{0}, std::byte{0xbf}});
	Image out = Decoded(PNG_RGB);
	const Image original = out;
	std::string failure;
	CHECK_FALSE(Decode(bytes, Format::Jpeg, out, failure));
	CHECK(failure == "jpeg: malformed entropy-coded data");
	CHECK(out.Pixels == original.Pixels);
}

TEST_CASE("JPEG oversubscribed Huffman and nonsequential scan refuse", "[imagecodec]") {
	const auto original = Decoded(PNG_RGB);
	for (bool corruptTable : {false, true}) {
		auto bytes = fixtures::GreyJpeg(8, 8);
		for (size_t offset = 0; offset + 10 < bytes.size(); offset++) {
			if (bytes[offset] != std::byte{0xff}) continue;
			if (corruptTable && bytes[offset + 1] == std::byte{0xc4}) {
				bytes[offset + 5] = std::byte{3};
				break;
			}
			if (!corruptTable && bytes[offset + 1] == std::byte{0xda}) {
				bytes[offset + 7] = std::byte{1};
				break;
			}
		}
		Image out = original;
		std::string failure;
		CHECK_FALSE(Decode(bytes, Format::Jpeg, out, failure));
		CHECK(out.Pixels == original.Pixels);
	}
}

TEST_CASE("PNG and JPEG need complete end markers before replacing output", "[imagecodec]") {
	const Image original = Decoded(PNG_RGB);
	for (Format format : {Format::Png, Format::Jpeg}) {
		const auto bytes = format == Format::Png ? fixtures::GreyPng(8, 8) : fixtures::GreyJpeg(8, 8);
		const size_t endBytes = format == Format::Png ? 12 : 2;
		for (size_t missing = 1; missing <= endBytes; missing++) {
			Image out = original;
			std::string failure;
			CHECK_FALSE(Decode(std::span(bytes).first(bytes.size() - missing), format, out, failure));
			CHECK(out.Pixels == original.Pixels);
			CHECK(out.Width == original.Width);
		}
	}
}

TEST_CASE("PNG malformed transparency refuses complete CRC-valid chunks", "[imagecodec]") {
	const Image original = Decoded(PNG_RGB);
	const auto altered =
		[](std::span<const uint8_t> raw, std::span<const std::byte> transparency, bool replace = true) {
			const auto bytes = Bytes(raw);
			std::vector<std::byte> out(bytes.begin(), bytes.begin() + 33);
			const std::byte kind[]{std::byte{'t'}, std::byte{'R'}, std::byte{'N'}, std::byte{'S'}};
			if (!replace) fixtures::Chunk(out, kind, transparency);
			size_t offset = 33;
			if (replace)
				while (offset + 12 <= bytes.size()) {
					const uint32_t count = (static_cast<uint32_t>(bytes[offset]) << 24) |
										   (static_cast<uint32_t>(bytes[offset + 1]) << 16) |
										   (static_cast<uint32_t>(bytes[offset + 2]) << 8) |
										   static_cast<uint32_t>(bytes[offset + 3]);
					if (bytes[offset + 4] == std::byte{'t'} && bytes[offset + 5] == std::byte{'R'}) {
						fixtures::Chunk(out, kind, transparency);
						offset += count + 12;
						break;
					}
					out.insert(out.end(), bytes.begin() + offset, bytes.begin() + offset + count + 12);
					offset += count + 12;
				}
			out.insert(out.end(), bytes.begin() + offset, bytes.end());
			return out;
		};
	const std::array<std::byte, 6> tooLarge{
		std::byte{1}, std::byte{128}, std::byte{0}, std::byte{10}, std::byte{0}, std::byte{20}
	};
	const std::array<std::byte, 3> tooLongPalette{std::byte{255}, std::byte{128}, std::byte{0}};
	const std::array<std::byte, 2> key{std::byte{0}, std::byte{128}};
	const std::vector<std::vector<std::byte>> cases{
		altered(PNG_GREY_KEY, {}),
		altered(PNG_GREY_KEY, std::span(key).first(1)),
		altered(PNG_RGB_KEY, key),
		altered(PNG_RGB_KEY, tooLarge),
		altered(PNG_RGBA_FILTERED, key, false),
		altered(PNG_GREY_ALPHA, key, false),
		altered(PNG_GREY_KEY, key, false),
		altered(PNG_PALETTE, tooLongPalette)
	};
	for (const auto &bytes : cases) {
		Image out = original;
		std::string failure;
		CHECK_FALSE(Decode(bytes, Format::Png, out, failure));
		CHECK(out.Pixels == original.Pixels);
		CHECK_FALSE(failure.empty());
	}
}

TEST_CASE("JPEG restart intervals require the next ordered marker without scanning ahead", "[imagecodec]") {
	auto jpeg = fixtures::GreyJpeg(16, 8);
	size_t scan = 0;
	for (size_t offset = 0; offset + 1 < jpeg.size(); offset++)
		if (jpeg[offset] == std::byte{0xff} && jpeg[offset + 1] == std::byte{0xda}) {
			scan = offset;
			break;
		}
	REQUIRE(scan != 0);
	const std::byte interval[]{std::byte{0}, std::byte{1}};
	std::vector<std::byte> restart;
	fixtures::Segment(restart, 0xdd, interval);
	jpeg.insert(jpeg.begin() + scan, restart.begin(), restart.end());
	jpeg.erase(jpeg.end() - 3);
	jpeg.insert(jpeg.end() - 2, {std::byte{0x3f}, std::byte{0xff}, std::byte{0xd0}, std::byte{0x3f}});
	Image valid;
	std::string failure;
	REQUIRE(Decode(jpeg, Format::Jpeg, valid, failure));
	CHECK(At(valid, 0, 0) == Pixel{128, 128, 128, 255});
	CHECK(At(valid, 15, 7) == Pixel{128, 128, 128, 255});
	const Image original = Decoded(PNG_RGB);
	for (bool wrongSequence : {false, true}) {
		auto corrupt = jpeg;
		if (wrongSequence)
			corrupt[corrupt.size() - 4] = std::byte{0xd1};
		else
			corrupt.erase(corrupt.end() - 5, corrupt.end() - 3);
		Image out = original;
		CHECK_FALSE(Decode(corrupt, Format::Jpeg, out, failure));
		CHECK(failure == "jpeg: missing or out-of-sequence restart marker");
		CHECK(out.Pixels == original.Pixels);
	}
}

TEST_CASE("every PNG row filter is undone, on the first row and below it", "[imagecodec][png]") {
	using namespace engine::imagecodec;
	// Two rows of two RGB pixels, all filtered the same way. The expected
	// bytes are Pillow's reading of the same files.
	const std::array<std::array<uint8_t, 12>, 5> expected{{
		{10, 20, 250, 1, 2, 3, 5, 6, 7, 8, 9, 250},
		{10, 20, 250, 11, 22, 253, 5, 6, 7, 13, 15, 1},
		{10, 20, 250, 1, 2, 3, 15, 26, 1, 9, 11, 253},
		{10, 20, 250, 6, 12, 128, 10, 16, 132, 16, 23, 124},
		{10, 20, 250, 11, 22, 253, 15, 26, 1, 23, 35, 251},
	}};
	const std::array<uint8_t, 12> residuals{10, 20, 250, 1, 2, 3, 5, 6, 7, 8, 9, 250};
	for (uint8_t filter = 0; filter < 5; filter++) {
		std::vector<std::byte> raw;
		for (size_t row = 0; row < 2; row++) {
			raw.push_back(std::byte{filter});
			for (size_t index = 0; index < 6; index++)
				raw.push_back(std::byte{residuals[row * 6 + index]});
		}
		Image image;
		std::string failure;
		REQUIRE(Decode(fixtures::StoredPng(2, 2, 2, raw), Format::Png, image, failure));
		for (size_t pixel = 0; pixel < 4; pixel++) {
			for (size_t channel = 0; channel < 3; channel++) {
				INFO("filter " << int(filter) << " pixel " << pixel << " channel " << channel);
				CHECK(uint8_t(image.Pixels[pixel * 4 + channel]) == expected[filter][pixel * 3 + channel]);
			}
			CHECK(image.Pixels[pixel * 4 + 3] == std::byte{255});
		}
	}
	const std::vector<std::byte> unknown(14, std::byte{5});
	Image image;
	std::string failure;
	CHECK_FALSE(Decode(fixtures::StoredPng(2, 2, 2, unknown), Format::Png, image, failure));
	CHECK(failure == "png: unknown scanline filter");
}

TEST_CASE("an encoded PNG decodes back to the same pixels", "[imagecodec][png]") {
	using namespace engine::imagecodec;
	const uint32_t width = 37, height = 23;
	std::vector<std::byte> pixels(size_t(width) * height * 4);
	for (size_t i = 0; i < pixels.size(); ++i)
		pixels[i] = std::byte((i * 7 + (i / 148) * 13) & 0xFF);
	for (const int level : {0, 1, 3, 6, 9}) {
		std::vector<std::byte> encoded;
		std::string failure;
		REQUIRE(EncodePng(width, height, pixels, encoded, failure, level));
		Image image;
		REQUIRE(Decode(encoded, Format::Png, image, failure));
		CHECK(image.Width == width);
		CHECK(image.Height == height);
		CHECK(image.Pixels == pixels);
	}
	std::vector<std::byte> untouched{std::byte{1}};
	std::string failure;
	CHECK_FALSE(EncodePng(width, height, std::span(pixels).first(10), untouched, failure));
	CHECK(untouched.size() == 1);
	CHECK_FALSE(EncodePng(0, height, pixels, untouched, failure));
}

TEST_CASE("a small file that claims a huge image is refused before it is allocated", "[imagecodec]") {
	const Limits large{16384, 16384, size_t(1) << 20, size_t(8192) * 8192 * 4};
	const Image original = Decoded(PNG_RGB);
	Image out = original;
	std::string failure;

	// A scan needs two bits a block at least. The frame header is all that differs
	// from a valid eight-pixel file.
	auto jpeg = fixtures::GreyJpeg(8, 8);
	for (size_t offset = 0; offset + 8 < jpeg.size(); offset++)
		if (jpeg[offset] == std::byte{0xff} && jpeg[offset + 1] == std::byte{0xc0}) {
			jpeg[offset + 5] = jpeg[offset + 7] = std::byte{0x20};
			jpeg[offset + 6] = jpeg[offset + 8] = std::byte{0};
			break;
		}
	CHECK_FALSE(Decode(jpeg, Format::Jpeg, out, failure, large));
	CHECK(failure == "jpeg: scan is too short for the frame size");

	// Deflate expands by about a thousand at most, so 57 bytes are not 192 MiB.
	const auto rows = std::vector<std::byte>(8 * 9, std::byte{0});
	std::vector<std::byte> png = fixtures::StoredPng(8, 8, 0, rows);
	png[18] = png[22] = std::byte{0x20};
	png[19] = png[23] = std::byte{0};
	const uint32_t crc = fixtures::Crc(std::span(png).subspan(12, 17));
	for (int index = 0; index < 4; index++)
		png[29 + index] = static_cast<std::byte>(crc >> (24 - index * 8));
	CHECK_FALSE(Decode(png, Format::Png, out, failure, large));
	CHECK(failure == "png: inflated size disagrees with the header");
	CHECK(out.Pixels == original.Pixels);

	// The pixel limit is the area, whatever the sides allow.
	png[18] = png[22] = std::byte{0x40};
	const uint32_t wider = fixtures::Crc(std::span(png).subspan(12, 17));
	for (int index = 0; index < 4; index++)
		png[29 + index] = static_cast<std::byte>(wider >> (24 - index * 8));
	CHECK_FALSE(Decode(png, Format::Png, out, failure, large));
	CHECK(failure == "image: dimensions or pixel bytes exceed the limit");
}
