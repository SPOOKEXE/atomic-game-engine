#pragma once

// A ClothGroup's `Bounciness` as the `Damping` that gives it: the share of its
// speed a 1.6 stud ball thrown at 15 studs a second into ClothBench's catch
// net comes back with (cloth-remake.md D9, S10).
//
// The tables are `just cloth-bounce-sweep`'s readings at 60 ticks, `WindDrag`
// 1 and the net's other settings, one a solver since VBD comes back about
// 0.1 higher, read backwards. A cell no higher than one at a lower `Damping`
// is the sweep's noise and left out (XPBD at 1e-30 and 0.98, VBD at 0.98), so
// each table rises. Between cells `Damping` is read on its logarithm, since
// the cells span 38 decades of it. Nothing lies between `Damping` 0, which
// stops every particle each substep, and the smallest float the tables hold:
// a bounciness there takes whichever is nearer.
//
// @tier L9 · shared

// Port: takes the solver as `SolverKind`; the engine reads `scene::ClothSolver`,
// which this lab has no scene for. The tables are unchanged.
#include <engine/deform/ParticleSystem.hpp>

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
	inline float BouncinessDamping(float bounciness, SolverKind solver) {
		const std::span<const BounceCell> table =
			solver == SolverKind::VBD ? std::span<const BounceCell>(VBD_BOUNCE) : XPBD_BOUNCE;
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
}
