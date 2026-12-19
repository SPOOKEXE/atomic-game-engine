#pragma once

// A ClothGroup's `Bounciness` as the material that gives it: the share of its
// speed a 1.6 stud ball thrown at 15 studs a second comes back with
// (cloth-remake.md D9). Where a Fixed lattice is, the `Damping` that gives it
// on ClothBench's catch net (S10); on a Spring lattice, the damping ratio of
// a dashpot on each link that gives it on P14's elastic sheet (S14), since no
// `Damping` stops that sheet's springs throwing the ball back (U19).
//
// The `Damping` tables are `just cloth-bounce-sweep`'s readings at 60 ticks, `WindDrag`
// 1 and the net's other settings, one a solver since VBD comes back about
// 0.1 higher, read backwards. A cell no higher than one at a lower `Damping`
// is the sweep's noise and left out (XPBD at 1e-30 and 0.98, VBD at 0.98), so
// each table rises. Between cells `Damping` is read on its logarithm, since
// the cells span 38 decades of it. Nothing lies between `Damping` 0, which
// stops every particle each substep, and the smallest float the tables hold:
// a bounciness there takes whichever is nearer.
//
// @tier L9 · shared

#include <engine/scene/deform/Cloth.hpp>

#include <cmath>
#include <span>

namespace engine::deform::detail {

	// One sweep cell: the rebound share `Damping` gave.
	struct BounceCell {
		float Rebound;
		float Damping;
	};

	inline constexpr BounceCell XPBD_BOUNCE[] = {
		{0.033f, 0.0f},
		{0.055f, 1.2e-38f},
		{0.058f, 1e-20f},
		{0.071f, 1e-10f},
		{0.097f, 1e-4f},
		{0.136f, 0.01f},
		{0.156f, 0.1f},
		{0.167f, 0.5f},
		{0.171f, 0.9f},
		{0.172f, 1.0f},
	};

	inline constexpr BounceCell VBD_BOUNCE[] = {
		{0.083f, 0.0f},
		{0.123f, 1.2e-38f},
		{0.129f, 1e-30f},
		{0.141f, 1e-20f},
		{0.167f, 1e-10f},
		{0.209f, 1e-4f},
		{0.235f, 0.01f},
		{0.249f, 0.1f},
		{0.262f, 0.5f},
		{0.267f, 0.9f},
		{0.269f, 1.0f},
	};

	// The `Damping` that gives `bounciness` (0 to 1) under `solver`, held to
	// the table's ends. A cell's own rebound gives its `Damping` exactly, so a
	// group set to one steps as one typed with it.
	inline float BouncinessDamping(float bounciness, scene::ClothSolver solver) {
		const std::span<const BounceCell> table =
			solver == scene::ClothSolver::VBD ? std::span<const BounceCell>(VBD_BOUNCE) : XPBD_BOUNCE;
		if (!(bounciness > table.front().Rebound)) return table.front().Damping;
		for (size_t k = 1; k < table.size(); ++k) {
			const BounceCell &low = table[k - 1], &high = table[k];
			if (bounciness > high.Rebound) continue;
			if (bounciness == high.Rebound) return high.Damping;
			const float t = (bounciness - low.Rebound) / (high.Rebound - low.Rebound);
			if (low.Damping == 0.0f) return t < 0.5f ? 0.0f : high.Damping;
			return std::exp(std::lerp(std::log(low.Damping), std::log(high.Damping), t));
		}
		return table.back().Damping;
	}

	// One Spring sheet cell: the rebound share a dashpot of damping ratio
	// `Ratio` on every link gave.
	struct SpringBounceCell {
		float Rebound;
		float Ratio;
	};

	// cloth-remake.md S14's readings: P14's sheet (Spring, StretchStrength 1,
	// as heavy as the ball, held on four sides, nothing else to slow it), a
	// 1.6 stud ball thrown at 15 studs a second, VBD at 1.5 times its substeps;
	// the same at 60 and 30 ticks, since substeps count each 1/60 s. The top
	// cell, no dashpot, is the sheet's own rebound.
	inline constexpr SpringBounceCell XPBD_SPRING_BOUNCE[] = {
		{0.022f, 200.0f},
		{0.038f, 100.0f},
		{0.069f, 50.0f},
		{0.118f, 30.0f},
		{0.170f, 20.0f},
		{0.311f, 10.0f},
		{0.480f, 5.0f},
		{0.591f, 3.0f},
		{0.664f, 2.0f},
		{0.747f, 1.0f},
		{0.814f, 0.3f},
		{0.833f, 0.1f},
		{0.842f, 0.03f},
		{0.843f, 0.0f},
	};

	inline constexpr SpringBounceCell VBD_SPRING_BOUNCE[] = {
		{0.022f, 70.0f},
		{0.033f, 50.0f},
		{0.060f, 30.0f},
		{0.096f, 20.0f},
		{0.194f, 10.0f},
		{0.331f, 5.0f},
		{0.434f, 3.0f},
		{0.504f, 2.0f},
		{0.594f, 1.0f},
		{0.670f, 0.3f},
		{0.697f, 0.1f},
		{0.704f, 0.03f},
		{0.708f, 0.0f},
	};

	// The damping ratio of a Spring lattice's link dashpots that gives
	// `bounciness` (0 to 1) under `solver`, held to the table's ends: 0, no
	// dashpot, from the sheet's own rebound up. Read on the logarithm of the
	// ratio, and to the nearer end between the smallest dashpot and none.
	inline float BouncinessDampingRatio(float bounciness, scene::ClothSolver solver) {
		const std::span<const SpringBounceCell> table =
			solver == scene::ClothSolver::VBD ? std::span<const SpringBounceCell>(VBD_SPRING_BOUNCE)
											  : XPBD_SPRING_BOUNCE;
		if (!(bounciness > table.front().Rebound)) return table.front().Ratio;
		for (size_t k = 1; k < table.size(); ++k) {
			const SpringBounceCell &low = table[k - 1], &high = table[k];
			if (bounciness > high.Rebound) continue;
			if (bounciness == high.Rebound) return high.Ratio;
			const float t = (bounciness - low.Rebound) / (high.Rebound - low.Rebound);
			if (high.Ratio == 0.0f) return t < 0.5f ? low.Ratio : 0.0f;
			return std::exp(std::lerp(std::log(low.Ratio), std::log(high.Ratio), t));
		}
		return 0.0f;
	}
}
