#include "fixtures/Ramp.hpp"

#include <engine/testing/Suite.hpp>
#include <engine/video/Clip.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <initializer_list>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.video.clip")

using Catch::Matchers::WithinAbs;
using engine::video::VideoClip;
using engine::video::VideoInfo;
using engine::video::fixtures::RAMP;

namespace {
	std::vector<uint8_t> Ramp() {
		return {RAMP.begin(), RAMP.end()};
	}

	std::shared_ptr<const VideoClip> Open(const std::vector<uint8_t> &bytes, std::string &failure) {
		return VideoClip::Open(std::as_bytes(std::span(bytes)), failure);
	}

	// Where a run of bytes first sits, which every case below needs to exist.
	size_t Find(const std::vector<uint8_t> &bytes, std::initializer_list<uint8_t> wanted) {
		const auto found = std::search(bytes.begin(), bytes.end(), wanted.begin(), wanted.end());
		REQUIRE(found != bytes.end());
		return static_cast<size_t>(found - bytes.begin());
	}
}

TEST_CASE("a program stream opens with the facts its own header states", "[video]") {
	std::string failure = "untouched";
	const auto clip = Open(Ramp(), failure);
	REQUIRE(clip != nullptr);
	CHECK(failure == "untouched");

	const VideoInfo &info = clip->Info();
	CHECK(info.Width == 48);
	CHECK(info.Height == 32);
	CHECK(info.FrameCount == 12);
	CHECK(info.FramesPerSecond == 25.0);
	// 12 / 25, rounded once.
	CHECK_THAT(info.DurationSeconds, WithinAbs(0.48, 1.0e-12));
	// ffprobe reads 0.540000 and 0.524967 off the same file.
	CHECK_THAT(info.AudioStartSeconds, WithinAbs(0.524967 - 0.54, 1.0e-5));

	// An MPEG audio frame opens with eleven set bits.
	const std::vector<std::byte> track = clip->ReadAudio();
	REQUIRE(track.size() > 2);
	CHECK(track.size() == clip->AudioBytes());
	CHECK(track[0] == std::byte{0xFF});

	CHECK(clip->FrameAt(-1.0) == 0);
	CHECK(clip->FrameAt(0.039) == 0);
	CHECK(clip->FrameAt(9) == 11);
	for (uint32_t frame = 0; frame < info.FrameCount; ++frame)
		CHECK(clip->FrameAt(frame / info.FramesPerSecond) == frame);
}

TEST_CASE("a video this engine cannot decode is refused with the reason", "[video]") {
	std::string failure;

	CHECK(Open({}, failure) == nullptr);
	CHECK(failure == "not an MPEG program stream");

	// An MP4 opens with a box length and a name.
	CHECK(Open({0, 0, 0, 24, 'f', 't', 'y', 'p', 'i', 's', 'o', 'm', 0, 0, 2, 0}, failure) == nullptr);
	CHECK(failure == "not an MPEG program stream");

	auto second = Ramp();
	second[4] = 0x44; // the marker bits an MPEG-2 pack carries
	CHECK(Open(second, failure) == nullptr);
	CHECK(failure == "MPEG-2 streams are not supported");

	const size_t header = Find(Ramp(), {0, 0, 1, 0xB3});
	auto huge = Ramp();
	huge[header + 4] = 0xFF;
	huge[header + 5] = 0xFF;
	huge[header + 6] = 0xFF;
	CHECK(Open(huge, failure) == nullptr);
	CHECK(failure == "the picture is larger than this engine decodes");

	auto empty = Ramp();
	empty[header + 4] = empty[header + 5] = empty[header + 6] = 0;
	CHECK(Open(empty, failure) == nullptr);
	CHECK(failure == "the video has no picture size");

	auto timeless = Ramp();
	timeless[header + 7] = 0x10;
	CHECK(Open(timeless, failure) == nullptr);
	CHECK(failure == "the video states no usable frame rate");

	// The second header of the file, which must agree with the first.
	auto changing = Ramp();
	const auto again = std::search(
		changing.begin() + static_cast<ptrdiff_t>(header) + 4,
		changing.end(),
		changing.begin() + static_cast<ptrdiff_t>(header),
		changing.begin() + static_cast<ptrdiff_t>(header) + 8
	);
	REQUIRE(again != changing.end());
	*(again + 4) = 0x02;
	CHECK(Open(changing, failure) == nullptr);
	CHECK(failure == "the video changes size or frame rate part way through");

	// Audio alone: the video packets renamed to padding.
	auto silent = Ramp();
	for (size_t at = 0; at + 4 <= silent.size(); ++at) {
		if (silent[at] == 0 && silent[at + 1] == 0 && silent[at + 2] == 1 && silent[at + 3] == 0xE0)
			silent[at + 3] = 0xBE;
	}
	CHECK(Open(silent, failure) == nullptr);
	CHECK(failure == "the file holds no video stream");
}

TEST_CASE("a file cut at any byte opens with whole pictures or not at all", "[video]") {
	const auto whole = Ramp();
	std::string failure;
	uint32_t most = 0;
	for (size_t size = 0; size <= whole.size(); size += 7) {
		const std::vector<uint8_t> part(whole.begin(), whole.begin() + static_cast<ptrdiff_t>(size));
		const auto clip = Open(part, failure);
		if (clip == nullptr) continue;
		CHECK(clip->Info().FrameCount >= most);
		most = clip->Info().FrameCount;
	}
	CHECK(most == 12);
}
