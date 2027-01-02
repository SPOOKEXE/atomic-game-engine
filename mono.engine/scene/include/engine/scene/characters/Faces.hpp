#pragma once

// Morph target weights, and the face that drives them.
//
// Three things set a target, in this order. A `MorphWeights` row on the part
// holds what somebody authored. A clip's curve named after the target covers
// that by as much as the clip covers the pose. A `FaceController` under the
// part adds its expression, its speech and its blink on top.
//
// **What is said replicates; the weights do not.** An expression's name and a
// line of timed mouth shapes cross once, and every machine that draws the face
// works out the same weights from them and the authority's clock. `MorphPoses`
// is that answer, rebuilt each frame and never saved.
//
// Targets go by name throughout, so nothing here reads a mesh. A name the mesh
// does not have moves nothing.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace engine::ecs {
	class Scheduler;
}

namespace engine::scene {

	// One target and how much of it, 1 being the shape as it was made.
	struct MorphWeight {
		core::Name Target;
		float Weight = 0.0f;

		bool operator==(const MorphWeight &) const = default;
	};

	// The farthest a weight may go either way.
	inline constexpr float MAXIMUM_MORPH_WEIGHT = 4.0f;

	// The weights authored on one part. A target not listed keeps the mesh's
	// own default.
	struct MorphWeights {
		static constexpr size_t MAXIMUM_TARGETS = 256;

		std::vector<MorphWeight> Targets;
	};

	// A face shape by name: an expression, or the mouth shape of a sound.
	struct FacePose {
		static constexpr size_t MAXIMUM_TARGETS = 64;

		core::Name Name;
		std::vector<MorphWeight> Targets;
	};

	// The shapes a `FaceController` adds to, or puts in place of, the built-in
	// ones of the same name.
	struct FacePoses {
		static constexpr size_t MAXIMUM_POSES = 256;

		std::vector<FacePose> Poses;
	};

	// One mouth shape and when it starts, in seconds from the line's start.
	struct FaceCue {
		float Time = 0.0f;
		core::Name Viseme;
		float Weight = 1.0f;

		bool operator==(const FaceCue &) const = default;
	};

	// The line being said.
	struct FaceSpeech {
		static constexpr size_t MAXIMUM_CUES = 4096;
		static constexpr float MAXIMUM_SECONDS = 3600.0f;

		// The authority's tick the line started on, and a tick's length.
		uint64_t StartTick = 0;
		float Step = 0.0f;
		// When the mouth is let go.
		float Duration = 0.0f;
		// In time order. Each holds until the next one starts.
		std::vector<FaceCue> Cues;
	};

	// What a face is doing, on a `FaceController` under the part it moves.
	struct FaceController {
		// The expression held, or none.
		core::Name Expression;
		// A mouth shape held under the script's own timing. A line being said
		// covers it.
		core::Name Viseme;
		// The seed of the blinks, so two faces do not blink together.
		int32_t BlinkSeed = 0;
		float ExpressionWeight = 1.0f;
		float VisemeWeight = 1.0f;
		// Seconds for an expression to cover half of its way in or out.
		float ExpressionTime = 0.08f;
		// The same for a mouth shape.
		float VisemeTime = 0.025f;
		// Blinks a minute; 0 never blinks.
		float BlinkRate = 0.0f;
		bool Enabled = true;
	};

	// The weights each part shows this frame, as a world resource. A target
	// not listed keeps the mesh's own default.
	struct MorphPoses {
		std::unordered_map<ecs::Entity, std::vector<MorphWeight>> Parts;
		// The seconds `UpdateFaces` last ran at.
		double Elapsed = 0.0;

		// One part that may show weights, and what they are worked out from.
		struct Source {
			ecs::Entity Part;
			// The animator whose curves reach it, or none.
			ecs::Entity Animator;
			std::vector<ecs::Entity> Faces{};
			// Whether the weights stay as they are until something is written, a
			// curve reaches the part, or a face speaks or blinks.
			bool Settled = false;
		};
		// Those parts in the order of their entities, kept until the tree moves.
		std::vector<Source> Sources;
		uint64_t Tree = 0;
		uint64_t Rows = 0;
		// How many parts were worked out, and how often the parts were looked for,
		// since the world was made. For tests.
		uint64_t Worked = 0;
		uint64_t Gathered = 0;
	};

	// How far each pose of each face has come in, between frames.
	struct FaceBlends {
		// One pose on its way in or out of a face.
		struct Blend {
			core::Name Pose;
			float Weight = 0.0f;
			// Whether it moves at a mouth's pace rather than an expression's.
			bool Mouth = false;
		};
		std::unordered_map<ecs::Entity, std::vector<Blend>> Faces;
	};

	// Sets one authored weight on a part, adding the row when it is the first,
	// or clears it when `weight` is empty.
	// @return `false` for a dead entity, an invalid name, a weight that is not
	//         a number or too many targets.
	bool SetMorphWeight(ecs::Store &store, ecs::Entity part, core::Name target, std::optional<float> weight);

	// The authored weight, or nothing.
	std::optional<float> MorphWeightOf(const ecs::Store &store, ecs::Entity part, core::Name target);

	// Starts a line on a face from now. Cues are put in time order; the mouth
	// is let go `duration` seconds in, or a tenth of a second after the last
	// cue when `duration` is zero. An empty line stops the one being said.
	// @return `false` when the entity is not a face or a cue is out of range.
	bool SayOnFace(ecs::Store &store, ecs::Entity face, std::span<const FaceCue> cues, float duration);

	// Seconds into the line being said, or nothing when none is.
	std::optional<float> SpeechTimeOf(const ecs::Store &store, ecs::Entity face);

	// Defines a pose on one face, or forgets it when `targets` is empty.
	bool
	SetFacePose(ecs::Store &store, ecs::Entity face, core::Name name, std::span<const MorphWeight> targets);

	// The pose a face shows for a name: its own, else the built-in one, else
	// the single target of that name.
	std::vector<MorphWeight> FacePoseOf(const ecs::Store &store, ecs::Entity face, core::Name name);

	// Every built-in pose: expressions first, then mouth shapes, then blinks.
	std::span<const FacePose> BuiltInFacePoses();

	// How shut the eyes are at `seconds`, 0 to 1. The same on every machine.
	float BlinkAt(int32_t seed, float blinksPerMinute, double seconds);

	// The animator whose curves reach a part: one posing the part's own rig,
	// else the nearest one in a model the part sits in.
	ecs::Entity AnimatorOver(const ecs::Store &store, ecs::Entity part);

	// Rebuilds `MorphPoses`.
	// @return How many parts it answered for.
	size_t UpdateFaces(ecs::Store &store);

	// Adds `UpdateFaces` after the animator in PreRender. Idempotent.
	void RegisterFaceSystem(ecs::Scheduler &scheduler);

	void RegisterFaceComponents();
	void RegisterFaceClasses(ecs::ClassId instance);
}
