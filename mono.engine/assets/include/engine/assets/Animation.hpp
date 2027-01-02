#pragma once

// Baked joint animation data. Runtime handlers sample this format; foreign
// animation containers are converted before they reach a running game.
// @tier L8 · shared

#include <engine/core/Bytes.hpp>
#include <engine/core/types/CFrame.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace engine::assets {

	// Animation Keyframe declaration.
	struct AnimationKeyframe {
		// Keyframe time in seconds.
		float Time = 0.0f;
		// Coordinate frame for transform.
		core::CFrame Transform;
	};

	// Animation Channel declaration.
	struct AnimationChannel {
		// Skeleton joint index driven by this channel.
		uint16_t Joint = 0;
		// Keyframes in increasing animation time order.
		std::vector<AnimationKeyframe> Keys;
	};

	// A named point in clip time. The clock reports each crossing of one as a
	// marker event on the track playing the clip.
	struct AnimationMarker {
		// Non-empty marker name, at most `Animation::MAXIMUM_NAME_BYTES` bytes.
		std::string Name;
		// Clip time in seconds, within [0, Duration].
		float Time = 0.0f;
	};

	// One key of a named scalar curve.
	struct AnimationCurveKey {
		// Clip time in seconds, strictly increasing within a curve.
		float Time = 0.0f;
		// Finite value at that time; sampled linearly between keys.
		float Value = 0.0f;
	};

	// A named scalar sampled over clip time, such as a foot-plant weight.
	struct AnimationCurve {
		// Non-empty curve name, unique within a clip.
		std::string Name;
		// Keys in increasing time order.
		std::vector<AnimationCurveKey> Keys;
	};

	// Why `Animation::ReadChecked` refused a payload. `None` is success.
	enum class AnimationReadError : uint8_t {
		None,
		BadMagic,
		UnsupportedVersion,
		Truncated,
		ChannelCount,
		KeyCount,
		MarkerCount,
		MarkerName,
		CurveCount,
		CurveName,
		InvalidClip,
	};

	// The stable name a script or log reports for a read error.
	const char *Describe(AnimationReadError error);

	// Animation Data declaration.
	struct AnimationData {
		// Animation duration in seconds.
		float Duration = 0.0f;
		// Joint channels in increasing joint order.
		std::vector<AnimationChannel> Channels;
		// Markers in non-decreasing time order. Several may share a time.
		std::vector<AnimationMarker> Markers;
		// Named scalar curves, absent in a version 1 payload.
		std::vector<AnimationCurve> Curves;

		// Verifies channel times, values, and interpolation data form a usable clip.
		bool IsValid() const;
	};

	// Animation declaration.
	class Animation {
	  public:
		static constexpr uint32_t MAGIC = 0x314E4141; // "AAN1"
		// The version `Write` emits. Version 2 appends markers and curves to the
		// version 1 layout; `Read` accepts both and gives a version 1 clip none.
		static constexpr uint16_t VERSION = 2;
		// The oldest version `Read` accepts.
		static constexpr uint16_t MINIMUM_VERSION = 1;
		// Markers per clip.
		static constexpr uint32_t MAXIMUM_MARKERS = 1024;
		// Curves per clip, and keys per curve.
		static constexpr uint32_t MAXIMUM_CURVES = 64;
		static constexpr uint32_t MAXIMUM_CURVE_KEYS = 1u << 16u;
		// Bytes in one marker or curve name.
		static constexpr uint32_t MAXIMUM_NAME_BYTES = 64;
		// Configured limit for maximumjoints.
		static constexpr uint16_t MAXIMUM_JOINTS = 256;
		// Configured limit for maximumchannels.
		static constexpr uint32_t MAXIMUM_CHANNELS = 256;
		// Configured limit for maximumkeysperchannel.
		static constexpr uint32_t MAXIMUM_KEYS_PER_CHANNEL = 1u << 20u;
		// Configured limit for maximumkeys.
		static constexpr uint32_t MAXIMUM_KEYS = 4u << 20u;

		// Writes a bounded animation payload in the asset binary format.
		static bool Write(core::ByteWriter &writer, const AnimationData &data);
		// Reads and validates one bounded animation payload from the asset binary format. A
		// compressed clip (`CompressedAnimation`) is read too, and comes back as ordinary keys.
		static bool Read(core::ByteReader &reader, AnimationData &out);
		// `Read`, naming why a payload was refused. `out` is untouched on failure.
		static AnimationReadError ReadChecked(core::ByteReader &reader, AnimationData &out);
	};
}
