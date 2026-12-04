#pragma once

// Root motion: the part of a clip's root channel that moves the rig instead of
// its root joint.
//
// An `Animator` with `RootMotion` on hands the planar part of joint 0's channel
// (X/Z translation and yaw about the rig's Y axis) to the body, scaled by
// `RootMotionWeight`. The simulation applies the per-tick delta to the
// character or model (`game::ApplyRootMotion`), and the pose evaluator removes
// the same fraction from the root joint (`render::EvaluateAnimations`), so the
// rig's root lands where the clip put it and nothing is counted twice.
//
// Joint 0 is the root because `Bone::ParentJoint` must be less than `Joint`, so
// slot 0 can never have a parent.
//
// The curves are stored here rather than as `assets::AnimationData` because
// this module may not link `assets`. Whoever loads clip content records the
// root channel: `render::RecordAnimation` on a client, the content store on a
// server through `game::AddRootMotionClipsFrom`.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// One key of a root channel, in the rig entity's space.
	struct RootMotionKey {
		float Time = 0.0f;
		core::CFrame Transform;
	};

	// Joint 0's channel of one clip, with the clip's length.
	struct RootMotionCurve {
		float Duration = 0.0f;
		std::vector<RootMotionKey> Keys;
	};

	// One named marker of a clip, as the track clock reads it.
	struct ClipMarker {
		core::Name Name;
		// Clip time in seconds, within [0, Duration].
		float Time = 0.0f;
	};

	// The part of a clip the track clock needs: its length and its markers in
	// time order. Recorded beside the root curve by whoever holds the content.
	struct ClipTimeline {
		float Duration = 0.0f;
		std::vector<ClipMarker> Markers;
	};

	// Clip content the simulation reads without linking `assets`: root channels
	// and timelines, per world. Not saved: hosts record them again from the
	// content they hold.
	struct RootMotionClips {
		// A curve and timeline decoded from a world-owned `AnimationBuffer`, and
		// the revision they were decoded from.
		struct BufferedCurve {
			uint32_t Revision = 0;
			bool Loaded = false;
			std::optional<RootMotionCurve> Curve;
			std::optional<ClipTimeline> Timeline;
		};

		// Published clips by interned name. A clip with no joint 0 channel is
		// absent, which is the same as no root motion.
		std::unordered_map<uint32_t, RootMotionCurve> Clips;
		// Buffered clips by `AnimationBuffer` entity.
		std::unordered_map<ecs::Entity, BufferedCurve> Buffers;
		// Published clip timelines by interned name, every clip with a length.
		std::unordered_map<uint32_t, ClipTimeline> Timelines;
	};

	// Root motion handed to a humanoid's body for this tick, as velocities the
	// character controller adds to its walk.
	struct RootMotionDrive {
		// World-space horizontal velocity, studs per second. Y is always zero.
		core::Vector3 Linear;
		// Turn rate about world Y, radians per second.
		float YawRadiansPerSecond = 0.0f;
	};

	// This tick's drives by body entity. Rebuilt every tick by
	// `game::ApplyRootMotion`, read by `StepCharacters` and the character wake.
	struct RootMotionDrives {
		std::unordered_map<ecs::Entity, RootMotionDrive> Bodies;
	};

	// Builds a curve from any key range whose elements have `Time` and
	// `Transform`, such as an `assets::AnimationChannel`'s keys.
	template <class Keys> RootMotionCurve RootMotionCurveOf(float duration, const Keys &keys) {
		RootMotionCurve curve;
		curve.Duration = duration;
		curve.Keys.reserve(keys.size());
		for (const auto &key : keys) {
			curve.Keys.push_back(RootMotionKey{key.Time, key.Transform});
		}
		return curve;
	}

	// Records a published clip's root curve under its name, replacing any
	// earlier one. A curve with no keys or no length removes the entry.
	void RecordRootMotion(ecs::Store &store, const core::Name &name, RootMotionCurve curve);

	// Builds a timeline from any marker range whose elements have `Name` (text)
	// and `Time`, such as an `assets::AnimationData`'s markers.
	template <class Markers> ClipTimeline ClipTimelineFromMarkers(float duration, const Markers &markers) {
		ClipTimeline timeline;
		timeline.Duration = duration;
		timeline.Markers.reserve(markers.size());
		for (const auto &marker : markers) {
			timeline.Markers.push_back(ClipMarker{core::Name(marker.Name), marker.Time});
		}
		return timeline;
	}

	// Records a published clip's timeline under its name, replacing any earlier
	// one. A timeline with no length removes the entry.
	void RecordClipTimeline(ecs::Store &store, const core::Name &name, ClipTimeline timeline);

	// The curve's transform at `time`, interpolated between keys exactly as the
	// pose evaluator samples a channel. `time` is clamped to the keys.
	core::CFrame SampleRootMotion(const RootMotionCurve &curve, float time);

	// The planar part of a frame: X/Z translation and the yaw about Y.
	core::CFrame RootMotionPlanar(const core::CFrame &frame);

	// A frame's yaw about Y in radians, zero when it looks straight up or down.
	float RootMotionYaw(const core::CFrame &frame);

	// A planar frame with its translation and yaw both multiplied by `scale`.
	core::CFrame ScaleRootMotion(const core::CFrame &planar, float scale);

	// The planar movement of the root between two track times, expressed in the
	// root's planar frame at `from`. A looped track counts every wrap between
	// the two, and `to` before `from` is the reverse movement.
	core::CFrame RootMotionBetween(const RootMotionCurve &curve, bool looped, float from, float to);

	// A root joint sample with `weight` of its planar movement since `start`
	// taken out, so at weight 1 its planar part stays at `start`'s.
	core::CFrame RemoveRootMotion(const core::CFrame &sample, const core::CFrame &start, float weight);
}
