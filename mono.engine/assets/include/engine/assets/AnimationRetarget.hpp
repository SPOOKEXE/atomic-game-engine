#pragma once

// Playing one rig's clip on another.
//
// What carries over is how each bone turns in the rig's own space, not in its
// parent's: two rigs may rest in different poses and chain different bones, and
// a turn seen from outside means the same on both. Where they rest differently
// a correction first puts the target's bone where the source's lies, worked out
// from the way each bone points and open to being overridden.
//
// Bones keep the target's lengths. Only the root and the hips travel, scaled by
// how tall the target stands on its legs.
//
// @tier L8 · shared

#include <engine/assets/Animation.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/types/CFrame.hpp>

#include <span>
#include <string>
#include <vector>

namespace engine::assets {

	// One bone of the source and the bone that follows it.
	struct RetargetBone {
		std::string Source;
		std::string Target;
		// Turned onto the target after the rest correction, in the rig's space.
		// The identity leaves the correction as worked out.
		core::CFrame Adjust;
	};

	// How one rig's clips are read by another.
	struct RetargetMap {
		std::vector<RetargetBone> Bones;
		// Multiplies travel. Zero works it out from the two rigs' leg lengths.
		float TravelScale = 0.0f;

		static constexpr size_t MAXIMUM_BONES = 256;
	};

	// Pairs bones by what common rigs call them: Roblox R15 and R6, Mixamo,
	// Unreal's mannequin and Blender's `.L` and `.R`. A bone nothing matches is
	// left out.
	std::vector<RetargetBone>
	MatchBones(std::span<const MeshJoint> source, std::span<const MeshJoint> target);

	// The travel scale `RetargetClip` uses for a map that leaves it at zero.
	float TravelScaleOf(
		std::span<const MeshJoint> source, std::span<const MeshJoint> target, const RetargetMap &map
	);

	// Rewrites `clip` for `target`, keyed at every time the source is keyed.
	//
	// @param out   Replaced on success. Markers and curves are carried unchanged.
	// @param error Why it failed, naming the bone.
	bool RetargetClip(
		std::span<const MeshJoint> source,
		std::span<const MeshJoint> target,
		const RetargetMap &map,
		const AnimationData &clip,
		AnimationData &out,
		std::string &error
	);

	// Two rigs and how one's clips are read by the other, kept together so a
	// clip can be moved with neither rig at hand.
	struct RetargetProfileData {
		static constexpr uint32_t MAGIC = 0x31505241; // "ARP1"
		static constexpr uint16_t VERSION = 1;

		// What the rigs are called, for `AnimationClip::Rig`.
		std::string SourceRig;
		std::string TargetRig;
		std::vector<MeshJoint> Source;
		std::vector<MeshJoint> Target;
		RetargetMap Map;

		bool Write(core::ByteWriter &writer) const;
		// Refuses anything malformed and leaves `out` alone when it does.
		static bool Read(core::ByteReader &reader, RetargetProfileData &out);
	};
}
