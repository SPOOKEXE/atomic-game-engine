#include "../tests/Images.hpp"

#include <engine/imagecodec/Image.hpp>
#include <engine/testing/Bench.hpp>

#include <span>
#include <stdexcept>
#include <vector>

TEST_SUITE_ID("engine.imagecodec.bench.image")

namespace {
	std::string Base64(bool jpeg) {
		const auto bytes = jpeg ? fixtures::GreyJpeg(1920, 1080) : fixtures::GreyPng(1920, 1080);
		std::string encoded, failure;
		if (!engine::imagecodec::EncodeBase64(bytes, encoded, failure)) throw std::runtime_error(failure);
		return encoded;
	}
	void Import(std::string_view encoded, engine::imagecodec::Format format) {
		std::vector<std::byte> bytes;
		engine::imagecodec::Image image;
		std::string failure;
		if (!engine::imagecodec::DecodeBase64(encoded, bytes, failure) ||
			!engine::imagecodec::Decode(bytes, format, image, failure))
			throw std::runtime_error(failure);
		engine::testing::Consume(image.Pixels.data());
	}
	// Smooth shading with a little grain, so every row filter and the matcher
	// have work to do, as they have on a rendered frame.
	std::vector<std::byte> Shaded(uint32_t width, uint32_t height) {
		std::vector<std::byte> pixels(static_cast<size_t>(width) * height * 4);
		uint32_t seed = 1;
		for (uint32_t y = 0; y < height; y++) {
			for (uint32_t x = 0; x < width; x++) {
				seed = seed * 1664525u + 1013904223u;
				const uint32_t grain = (x / 64 + y / 64) % 3 == 0 ? seed >> 30 : 0;
				std::byte *pixel = pixels.data() + (static_cast<size_t>(y) * width + x) * 4;
				pixel[0] = static_cast<std::byte>(x / 8 + grain);
				pixel[1] = static_cast<std::byte>(y / 8 + grain);
				pixel[2] = static_cast<std::byte>((x + y) / 16 + grain);
				pixel[3] = std::byte{255};
			}
		}
		return pixels;
	}
	std::vector<std::byte> Encoded(std::span<const std::byte> pixels) {
		std::vector<std::byte> encoded;
		std::string failure;
		if (!engine::imagecodec::EncodePng(1920, 1080, pixels, encoded, failure))
			throw std::runtime_error(failure);
		return encoded;
	}
}

BENCH("encode PNG, 1920x1080 shaded RGBA8", 1) {
	static const std::vector<std::byte> pixels = Shaded(1920, 1080);
	engine::testing::Consume(Encoded(pixels).data());
}
BENCH("decode PNG, 1920x1080 shaded RGBA8", 1) {
	static const std::vector<std::byte> encoded = Encoded(Shaded(1920, 1080));
	engine::imagecodec::Image image;
	std::string failure;
	if (!engine::imagecodec::Decode(encoded, engine::imagecodec::Format::Png, image, failure))
		throw std::runtime_error(failure);
	engine::testing::Consume(image.Pixels.data());
}

BENCH("base64 + PNG, 1920x1080 flat grey, encoded sRGB RGBA8", 1) {
	static const std::string encoded = Base64(false);
	Import(encoded, engine::imagecodec::Format::Png);
}
BENCH("base64 + JPEG, 1920x1080 flat grey, encoded sRGB RGBA8", 1) {
	static const std::string encoded = Base64(true);
	Import(encoded, engine::imagecodec::Format::Jpeg);
}
BENCH("base64 + raw RGBA8, 1920x1080", 1) {
	static const std::string encoded = [] {
		std::vector<std::byte> pixels(8294400, std::byte{128});
		std::string text, failure;
		if (!engine::imagecodec::EncodeBase64(pixels, text, failure)) throw std::runtime_error(failure);
		return text;
	}();
	std::vector<std::byte> bytes;
	engine::imagecodec::Image image;
	std::string failure;
	if (!engine::imagecodec::DecodeBase64(encoded, bytes, failure) ||
		!engine::imagecodec::DecodeRaw(1920, 1080, bytes, image, failure))
		throw std::runtime_error(failure);
	engine::testing::Consume(image.Pixels.data());
}
