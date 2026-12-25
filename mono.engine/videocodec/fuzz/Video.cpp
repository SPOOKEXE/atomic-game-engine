#include "fixtures/Ramp.hpp"

#include <engine/video/Decoder.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {
	void Require(bool condition) {
		if (!condition) std::abort();
	}
}

extern "C" int LLVMFuzzerInitialize(int *count, char ***arguments) {
	if (*count != 3 || std::string_view((*arguments)[1]) != "--write-seeds") return 0;
	const std::filesystem::path directory((*arguments)[2]);
	std::filesystem::create_directories(directory);
	const auto &seed = engine::video::fixtures::RAMP;
	std::ofstream file(directory / "ramp.mpg", std::ios::binary);
	file.write(reinterpret_cast<const char *>(seed.data()), static_cast<std::streamsize>(seed.size()));
	// `exit` runs no destructors for this frame, so the file is closed by hand.
	file.close();
	Require(file.good());
	std::exit(0);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *input, size_t size) {
	using namespace engine::video;
	std::string failure;
	const auto clip = VideoClip::Open(std::as_bytes(std::span(input, size)), failure);
	if (clip == nullptr) {
		Require(!failure.empty());
		return 0;
	}
	const VideoInfo &info = clip->Info();
	Require(info.FrameCount > 0 && info.Width * info.Height <= MAXIMUM_VIDEO_PIXELS);

	Require(clip->ReadAudio().size() == clip->AudioBytes());

	// A few pictures forwards and one jump back reach both the run and the
	// restart. The picture size is bounded here so a run stays fast.
	if (info.Width * info.Height > 256 * 256) return 0;
	VideoDecoder decoder(clip);
	std::vector<std::byte> image(static_cast<size_t>(info.Width) * info.Height * 4);
	for (uint32_t frame = 0; frame < std::min(info.FrameCount, 16u); ++frame) {
		Require(decoder.Decode(frame, 64) == DecodeStatus::Ready || info.FrameCount > 16);
		(void)decoder.CopyRgba(image);
	}
	(void)decoder.Decode(1, 8);
	(void)decoder.CopyRgba(image);
	return 0;
}
