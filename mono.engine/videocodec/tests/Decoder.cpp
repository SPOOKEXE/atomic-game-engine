#include "fixtures/Ramp.hpp"

#include <engine/testing/Suite.hpp>
#include <engine/video/Decoder.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdlib>
#include <random>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.video.decoder")
TEST_DEPENDS("engine.video.clip")

using engine::video::DecodeStatus;
using engine::video::VideoClip;
using engine::video::VideoDecoder;
using engine::video::fixtures::RAMP;

namespace {
	constexpr uint32_t WIDTH = 48;
	constexpr uint32_t HEIGHT = 32;

	// The green of each picture's grey area, as ffmpeg decodes the same file.
	constexpr std::array<int, 12> GREY = {15, 33, 52, 71, 89, 108, 127, 145, 164, 182, 201, 220};

	std::shared_ptr<const VideoClip> Clip() {
		std::string failure;
		auto clip = VideoClip::Open(std::as_bytes(std::span(RAMP)), failure);
		REQUIRE(clip != nullptr);
		return clip;
	}

	std::array<int, 4> Pixel(const std::vector<std::byte> &image, uint32_t column, uint32_t row) {
		const size_t at = (static_cast<size_t>(row) * WIDTH + column) * 4;
		return {
			static_cast<int>(image[at]),
			static_cast<int>(image[at + 1]),
			static_cast<int>(image[at + 2]),
			static_cast<int>(image[at + 3])
		};
	}

	// Whether the current picture is the one numbered `frame`. Pictures step by
	// 18 levels, and two correct decoders differ by rounding alone.
	bool Shows(const VideoDecoder &decoder, uint32_t frame) {
		std::vector<std::byte> image(static_cast<size_t>(WIDTH) * HEIGHT * 4);
		if (!decoder.CopyRgba(image)) return false;
		const auto grey = Pixel(image, 30, 16);
		const auto red = Pixel(image, 4, 16);
		return std::abs(grey[1] - GREY[frame]) <= 3 && std::abs(grey[0] - grey[2]) <= 3 && grey[3] == 255 &&
			   red[0] > grey[0] + 30 && red[1] < grey[1];
	}

	bool Reach(VideoDecoder &decoder, uint32_t frame) {
		return decoder.Decode(frame, 1000) == DecodeStatus::Ready && Shows(decoder, frame);
	}
}

TEST_CASE("every picture is reached forwards, backwards and at random", "[video]") {
	VideoDecoder decoder(Clip());
	std::vector<std::byte> image(static_cast<size_t>(WIDTH) * HEIGHT * 4);
	CHECK_FALSE(decoder.CopyRgba(image));

	for (uint32_t frame = 0; frame < GREY.size(); ++frame) {
		INFO("forwards to " << frame);
		CHECK(Reach(decoder, frame));
	}
	// Playing through decodes each picture once and no more.
	CHECK(decoder.PicturesDecoded() == GREY.size());

	for (uint32_t frame = GREY.size(); frame-- > 0;) {
		INFO("backwards to " << frame);
		CHECK(Reach(decoder, frame));
	}

	std::mt19937 random(7);
	for (int step = 0; step < 100; ++step) {
		const auto frame = static_cast<uint32_t>(random() % GREY.size());
		INFO("step " << step << " to " << frame);
		CHECK(Reach(decoder, frame));
	}

	// Past the end is the last picture.
	CHECK(decoder.Decode(500, 1000) == DecodeStatus::Ready);
	CHECK(Shows(decoder, 11));

	std::vector<std::byte> wrong(image.size() - 4);
	CHECK_FALSE(decoder.CopyRgba(wrong));
}

TEST_CASE("a budget spreads a long seek, and catching up skips pictures nobody sees", "[video]") {
	VideoDecoder decoder(Clip());

	// Picture 5 is bidirectional behind references 0, 3 and 6, so it costs fewer
	// than the six pictures shown up to it.
	uint32_t calls = 1;
	while (decoder.Decode(5, 1) == DecodeStatus::Partial) {
		std::vector<std::byte> image(static_cast<size_t>(WIDTH) * HEIGHT * 4);
		CHECK_FALSE(decoder.CopyRgba(image));
		REQUIRE(++calls < 10);
	}
	CHECK(Shows(decoder, 5));
	CHECK(decoder.PicturesDecoded() == calls);
	CHECK(calls == 4);

	// A budget of nothing still moves, so a caller cannot wait for ever.
	CHECK(decoder.Decode(6, 0) == DecodeStatus::Ready);
	CHECK(Shows(decoder, 6));
}

TEST_CASE("corrupt pictures decode to some picture and never out of bounds", "[video]") {
	// The address sanitizer build and the fuzz target are what make this a bounds
	// check. Here it pins that damage is not a crash or an endless loop.
	std::mt19937 random(11);
	std::vector<std::byte> image(static_cast<size_t>(WIDTH) * HEIGHT * 4);
	uint32_t opened = 0;
	for (int round = 0; round < 300; ++round) {
		std::vector<uint8_t> bytes(RAMP.begin(), RAMP.end());
		for (int hit = 0; hit < 12; ++hit) {
			const auto at = 60 + random() % (bytes.size() - 60);
			bytes[at] = static_cast<uint8_t>(random());
		}
		std::string failure;
		const auto clip = VideoClip::Open(std::as_bytes(std::span(bytes)), failure);
		if (clip == nullptr) continue;
		++opened;
		VideoDecoder decoder(clip);
		for (uint32_t frame = 0; frame < clip->Info().FrameCount; ++frame)
			CHECK(decoder.Decode(frame, 100) == DecodeStatus::Ready);
		CHECK(decoder.CopyRgba(image));
	}
	CHECK(opened > 100);
}
