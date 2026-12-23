#pragma once

// Reading a clip as a pose: one channel at a time, one curve at a time, or a
// whole rig at once.
//
// A channel holds each joint's change from its rest frame, and the clip does
// not say what that rest is. Everything here that needs a placed joint
// therefore also takes the rig, as the `MeshJoint` list a mesh asset carries.
//
// @tier L8 · shared

#include <engine/assets/Animation.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/core/types/CFrame.hpp>

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace engine::assets {

	// The channel driving `joint`, or null when the clip leaves it at rest.
	const AnimationChannel *ChannelOf(const AnimationData &clip, uint16_t joint);

	// The curve called `name`, or null.
	const AnimationCurve *CurveOf(const AnimationData &clip, std::string_view name);

	// A channel's value at `time`, held at either end and interpolated between keys.
	core::CFrame SampleChannel(const AnimationChannel &channel, float time);

	// A curve's value at `time`, held at either end and linear between keys.
	float SampleCurve(const AnimationCurve &curve, float time);

	// The slot of the joint called `name`, or `MeshJoint::NO_PARENT`.
	uint16_t JointNamed(std::span<const MeshJoint> rig, std::string_view name);

	// Whether every joint names an earlier parent or none, and the list fits a clip.
	bool ValidRig(std::span<const MeshJoint> rig);

	// Every joint's change from rest at `time`, the identity where the clip has
	// no channel. `offsets` holds one entry per joint.
	void SampleOffsets(const AnimationData &clip, float time, std::span<core::CFrame> offsets);

	// Joints placed in rig space from their offsets: parent, then rest, then
	// offset, exactly as `scene::ResolveBones` composes them.
	void PlaceJoints(
		std::span<const MeshJoint> rig, std::span<const core::CFrame> offsets, std::span<core::CFrame> placed
	);

	// The part of a frame that travels over the ground: X, Z and the turn about Y.
	core::CFrame PlanarFrame(const core::CFrame &frame);
}
