#pragma once

// A video file, checked and indexed, with nothing decoded yet.
//
// One format is read: an MPEG-1 program stream, which is what `.mpg` and
// `.mpeg` hold when they are not MPEG-2. MPEG-2, MP4 and everything else are
// refused with a reason rather than guessed at.
//
// **The index is the security boundary.** A video arrives from an origin, and
// every length, dimension and count in it is a claim. `VideoClip::Open` walks
// the container, checks each claim and writes down which picture sits where.
// The decoder then reads that index and never the container, so no length field
// from the file reaches the code that writes pixels.
//
// **The index is what stays in memory and the file is not.** A clip reads its
// pictures through a `VideoFile`, one at a time as they are decoded, so a long
// video costs its index and one coded picture however large the file is.
//
// @tier L8 · shared

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace engine::video {

	// The largest file `VideoClip::Open` looks at.
	constexpr size_t MAXIMUM_VIDEO_BYTES = 256u * 1024u * 1024u;

	// The longest side of a picture, in pixels.
	constexpr uint32_t MAXIMUM_VIDEO_SIDE = 2048;

	// The most pixels in one picture, which is 1080p rounded up to whole
	// 16-pixel blocks.
	constexpr uint32_t MAXIMUM_VIDEO_PIXELS = 1920u * 1088u;

	// The most pictures in one file. Four hours at 60 frames per second.
	constexpr uint32_t MAXIMUM_VIDEO_PICTURES = 1u << 20;

	// The largest coded picture. A real 1080p intra picture is well under this.
	constexpr size_t MAXIMUM_PICTURE_BYTES = 4u * 1024u * 1024u;

	// The most packets of picture and sound in one file. Muxers write about 2 KiB
	// a packet, which is an eighth of this at the largest file.
	constexpr size_t MAXIMUM_VIDEO_PACKETS = 1u << 20;

	// Where a clip reads its file from.
	struct VideoFile {
		// The file's length.
		uint64_t Bytes = 0;

		// Copies `into.size()` bytes from `offset`, or answers false. Called for
		// as long as the clip lives, from any thread that decodes it.
		std::function<bool(uint64_t offset, std::span<std::byte> into)> Read;
	};

	// What a video is, as its own header states it.
	struct VideoInfo {
		// Picture size in pixels.
		//@{
		uint32_t Width = 0;
		uint32_t Height = 0;
		//@}

		// How many pictures are shown each second.
		double FramesPerSecond = 0.0;

		// How many pictures can be shown.
		uint32_t FrameCount = 0;

		// `FrameCount` at `FramesPerSecond`.
		double DurationSeconds = 0.0;

		// Where the first audio sample sits on the picture clock. Negative when
		// the audio starts before the first picture.
		double AudioStartSeconds = 0.0;
	};

	// An opened video. Immutable, so any number of decoders on any threads may
	// share one.
	//
	// @threadsafe
	class VideoClip {
	  public:
		// Checks and indexes a file.
		//
		// The file is walked once, a window at a time, and the clip keeps
		// `file.Read` for its pictures. A file that ends inside a packet keeps
		// the pictures that arrived whole.
		//
		// @param[in]  file The file, as delivered.
		// @param[out] failure Why the file was refused. Untouched on success.
		// @return The clip, or null for a file this engine does not decode.
		static std::shared_ptr<const VideoClip> Open(VideoFile file, std::string &failure);

		// The same for a file already in memory, which the clip then holds a
		// copy of.
		static std::shared_ptr<const VideoClip> Open(std::span<const std::byte> bytes, std::string &failure);

		// What the video is.
		const VideoInfo &Info() const {
			return Facts;
		}

		// The length of the first audio track, zero when there is none.
		size_t AudioBytes() const {
			return Audio.Bytes;
		}

		// Reads the first audio track as an MPEG audio stream, which
		// `engine::audio::DecodeMp3` decodes. Empty when there is none or the
		// file no longer answers.
		std::vector<std::byte> ReadAudio() const;

		// Which picture is on screen at a time, clamped to the video.
		//
		// @param seconds Time from the first picture.
		// @return An index below `VideoInfo::FrameCount`.
		uint32_t FrameAt(double seconds) const;

	  private:
		friend class VideoDecoder;
		friend struct ClipBuilder;

		// One elementary stream, as the runs of the file that hold it.
		struct Track {
			// A packet's payload: where it sits in the file and in the stream.
			struct Run {
				uint32_t File = 0;
				uint32_t Stream = 0;
			};

			std::vector<Run> Runs;
			uint32_t Bytes = 0;
		};

		// Copies part of a track, crossing packets as needed.
		//
		// @return False when the range is outside the track or the file does not
		//         answer.
		bool Read(const Track &track, size_t offset, std::span<std::byte> into) const;

		// One picture that later pictures are predicted from.
		struct Reference {
			// Where its payload sits in `Video`, start code excluded and the
			// following start code included.
			//@{
			uint32_t Begin = 0;
			uint32_t Bytes = 0;
			//@}

			// The index of the intra picture decoding must start from.
			uint32_t Intra = 0;
		};

		// One picture in the order it is shown.
		struct Shown {
			// The latest reference this picture needs. The picture itself when
			// `Bytes` is zero.
			uint32_t Reference = 0;

			// The payload of a bidirectional picture, as in `Reference`.
			//@{
			uint32_t Begin = 0;
			uint32_t Bytes = 0;
			//@}
		};

		VideoInfo Facts;
		VideoFile File;
		Track Video;
		Track Audio;

		// Where the first sequence header's start code sits in `Video`.
		uint32_t Sequence = 0;
		std::vector<Reference> References;
		std::vector<Shown> Frames;
	};
}
