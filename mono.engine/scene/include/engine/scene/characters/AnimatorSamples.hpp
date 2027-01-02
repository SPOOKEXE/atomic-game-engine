#pragma once

// What the animator read out of its clips this frame besides bones.
//
// `render::EvaluateAnimations` writes it as it poses a rig, and what runs after
// the pose reads it: feet ask whether the clip has them planted and how fast it
// thinks it is walking, faces take the curves named after their morph targets.
// It exists only where poses do, on a machine that draws, and is never saved.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <unordered_map>
#include <vector>

namespace engine::scene {

	// One named curve, blended across the tracks that carry it.
	struct AnimatorCurve {
		core::Name Name;
		// The blended value.
		float Value = 0.0f;
		// How much of the pose the tracks carrying it make up, 0 to 1. What
		// is left keeps whatever the curve drives as it was.
		float Weight = 0.0f;
		// The value by its weight as the clips say it now, with no transition
		// carried into it: for a fact, such as a planted foot.
		float Now = 0.0f;
	};

	// What one animator's clips said at its last evaluation, past the pose.
	struct AnimatorSample {
		// In the order their names were first met.
		std::vector<AnimatorCurve> Curves;
		// How fast the clips travel over the ground, in the rig's own frame and
		// size, whether or not anything is moved by it.
		core::Vector3 RootVelocity;

		// The curve called `name`, or null.
		const AnimatorCurve *Find(core::Name name) const {
			for (const AnimatorCurve &curve : Curves)
				if (curve.Name == name) return &curve;
			return nullptr;
		}
	};

	// By `Animator` entity, as a world resource.
	struct AnimatorSamples {
		std::unordered_map<ecs::Entity, AnimatorSample> Animators;
	};

	// The animator's sample from this world's last evaluation, or null.
	const AnimatorSample *AnimatorSampleOf(const ecs::Store &store, ecs::Entity animator);
}
