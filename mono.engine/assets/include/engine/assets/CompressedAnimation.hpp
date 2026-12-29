#pragma once

// A clip small enough to keep and quick enough to read anywhere.
//
// Every channel is sampled at one rate, moved into the range it uses, and
// stored in as few bits as still keep every joint of the posed rig inside an
// error bound. The bound is on where joints end up, measured on the whole
// chain with a point held off each joint, because a small turn at a hip is a
// large move at a toe.
//
// A frame is a fixed number of bits, so any time is two frames and a blend. No
// frame depends on another.
//
// `Animation::Read` accepts these bytes too and hands back ordinary keys, so
// only a reader that wants to stay small has to know the difference.
//
// @tier L8 · shared

#include <engine/assets/Animation.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace engine::assets {

	// How a clip is compressed.
	struct CompressionSettings {
		// The farthest any joint, or the point held off it, may land from where
		// the source puts it, in the clip's own units.
		float MaximumError = 0.01f;
		// How far off each joint the measured point is held: about the thickness
		// of the skin that follows it.
		float ShellDistance = 0.5f;
		// Samples a second to try first. The rate the source was keyed at and
		// doubles up to 240 follow when the source moves too fast for it.
		float SampleRate = 30.0f;
	};

	// One compressed clip.
	class CompressedAnimation {
	  public:
		static constexpr uint32_t MAGIC = 0x31434141; // "AAC1"
		static constexpr uint16_t VERSION = 1;
		static constexpr uint8_t MAXIMUM_BITS = 19;
		static constexpr uint32_t MAXIMUM_FRAMES = 1u << 20u;

		float Duration() const {
			return Length;
		}
		uint32_t FrameCount() const {
			return Frames;
		}
		size_t ChannelCount() const {
			return Channels.size();
		}
		// Bytes held for every channel's samples and ranges.
		size_t StoredBytes() const {
			return Bits.size() + Channels.size() * sizeof(Channel);
		}

		// The channel driving `joint`, or -1.
		int ChannelOf(uint16_t joint) const;

		// A channel's change from rest at `time`, held at either end.
		core::CFrame Sample(size_t channel, float time) const;

		// The clip as ordinary keys, one for each stored frame.
		AnimationData Expand() const;

		bool Write(core::ByteWriter &writer) const;
		// Reads what follows the magic number. Refuses anything malformed and
		// leaves `out` alone when it does.
		static bool ReadBody(core::ByteReader &reader, CompressedAnimation &out);

		// Points in clip time, as the source has them, and its scalars, less the keys
		// that say nothing: within a thousandth of what each covers.
		std::vector<AnimationMarker> Markers;
		std::vector<AnimationCurve> Curves;

	  private:
		friend struct CompressionPass;

		// A quaternion keeps three of its numbers when one is far enough from zero
		// all along to be worked out from the rest, and all four when none is.
		static constexpr uint8_t KEEPS_ALL = 4;

		struct Channel {
			std::array<float, 4> TurnLow{};
			std::array<float, 4> TurnSpan{};
			std::array<float, 3> MoveLow{};
			std::array<float, 3> MoveSpan{};
			// Where the channel starts in a frame.
			uint32_t Offset = 0;
			uint16_t Joint = 0;
			// Bits for each kept number. Zero holds the middle of the range.
			uint8_t TurnBits = 0;
			uint8_t MoveBits = 0;
			// The quaternion number left out, or `KEEPS_ALL`.
			uint8_t Left = 3;
		};

		// The two frames round a time, the same one twice at either end, and how far
		// the time is from the first to the second.
		struct Between {
			uint32_t Before = 0, After = 0;
			float Alpha = 0.0f;
		};
		Between BetweenAt(float time) const;

		// When a frame was taken. The last sits on the clip's end, however short
		// that leaves the step before it.
		float TimeOf(uint32_t frame) const;
		core::CFrame Decode(const Channel &channel, uint32_t frame) const;
		// Lays channels out in a frame and sizes the store.
		void Arrange();

		float Length = 0.0f;
		// Seconds between frames.
		float Step = 0.0f;
		uint32_t Frames = 0;
		uint32_t FrameBits = 0;
		std::vector<Channel> Channels;
		// Four spare bytes at the end let a value be read with one load.
		std::vector<uint8_t> Bits;
	};

	// Compresses a clip for one rig.
	//
	// @param rig      The joints the clip drives, in palette order.
	// @param clip     The source.
	// @param settings The bound and how it is measured.
	// @param out      Replaced on success.
	// @param error    Why it failed.
	// @param worst    When given, the greatest error measured.
	// @return `false`, with nothing changed, when the bound cannot be met.
	bool CompressAnimation(
		std::span<const MeshJoint> rig,
		const AnimationData &clip,
		const CompressionSettings &settings,
		CompressedAnimation &out,
		std::string &error,
		float *worst = nullptr
	);

	// The greatest distance between where two readings of a clip put any joint,
	// or the points held `shell` off it, at each of `times`.
	float CompressionError(
		std::span<const MeshJoint> rig,
		const AnimationData &clip,
		const CompressedAnimation &packed,
		float shell,
		std::span<const float> times
	);

	// Either form of a clip, read the same way.
	class PlayableClip {
	  public:
		// Accepts the bytes of either form. Leaves `out` alone when refused.
		static bool Read(core::ByteReader &reader, PlayableClip &out);

		PlayableClip() = default;
		explicit PlayableClip(AnimationData data) : Keys(std::move(data)) {}
		explicit PlayableClip(CompressedAnimation packed);

		float Duration() const {
			return Keys.Duration;
		}
		// Markers and curves, and the keys of a clip that is not compressed.
		const AnimationData &Data() const {
			return Keys;
		}
		bool Compressed() const {
			return Packed.FrameCount() != 0;
		}

		// A joint's change from rest at `time`.
		// @return `false` when the clip leaves the joint at rest.
		bool SampleJoint(uint16_t joint, float time, core::CFrame &out) const;

	  private:
		AnimationData Keys;
		CompressedAnimation Packed;
	};
}
