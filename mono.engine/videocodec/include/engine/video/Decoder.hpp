#pragma once

// One reader of a `VideoClip`: asks for a picture, gets pixels.
//
// Going forward costs the pictures in between, minus the bidirectional ones
// nobody will see. Going back costs a restart from the intra picture before the
// target. `Decode` takes a budget, so a caller with a deadline can spread a
// long seek over several calls.
//
// @tier L8 · shared

#include <engine/video/Clip.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace engine::video {

	// How far a `VideoDecoder::Decode` call got.
	enum class DecodeStatus : uint8_t {
		// The picture asked for is the current one.
		Ready,

		// The budget ran out first. Call again with the same picture.
		Partial,
	};

	// Decodes the pictures of one clip. One thread at a time.
	class VideoDecoder {
	  public:
		// @param clip The video to read. Must not be null.
		explicit VideoDecoder(std::shared_ptr<const VideoClip> clip);
		~VideoDecoder();

		VideoDecoder(const VideoDecoder &) = delete;
		VideoDecoder &operator=(const VideoDecoder &) = delete;

		// Makes one picture current.
		//
		// @param frame The picture in display order, clamped to the last one.
		// @param pictureBudget The most pictures to decode in this call. At
		//        least one is decoded when any is needed.
		// @return Whether the picture is ready or more calls are needed.
		DecodeStatus Decode(uint32_t frame, uint32_t pictureBudget);

		// Converts the current picture to RGBA8, top row first, alpha 255.
		//
		// @param[out] pixels Exactly `Width * Height * 4` bytes.
		// @return False when no picture is current or the size is wrong, and
		//         then `pixels` is untouched.
		bool CopyRgba(std::span<std::byte> pixels) const;

		// How many pictures this decoder has decoded over its life.
		uint64_t PicturesDecoded() const;

	  private:
		struct State;
		std::unique_ptr<State> Data;
	};
}
