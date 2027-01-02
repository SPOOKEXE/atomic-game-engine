#pragma once

// A ClothGroup's `Bounciness` as the material that gives it: the share of its speed
// a 1.6 stud ball thrown at 15 studs a second comes back with
// (docs/engine/CLOTH.md, "Bounciness"). Where a Fixed lattice is, the `Damping`
// that gives it on ClothBench's catch net; on a Spring lattice under VBD, the
// damping ratio of a dashpot on each link that gives it on the elastic sheet
// (`FlingSheet` in the deform suite), since no `Damping` stops that sheet's springs
// throwing the ball back. Under XPBD a Spring lattice takes no dashpot: one strong
// enough to change its rebound slows XPBD's links taking back their stretch, so
// bricks pass through a stiff sheet and a heap walks on it. Its contact loss
// (`Collider::Bounce`) gives a part it pushes back at most `Bounciness` of the
// speed it came in at instead. Under VBD that loss threw cups off the Spring
// tablecloth, so VBD keeps the dashpot and its floor.
//
// The `Damping` tables are `just cloth-bounce-sweep`'s readings at `WindDrag` 1
// and the net's other settings, read backwards: one a solver, since VBD comes
// back about 0.1 higher, and one a tick rate, since the same `Damping` comes
// back lower at 30 ticks than at 60 (up to 0.034 under XPBD). The step's
// length picks the rate's table: one longer than 1/40 s reads the 30 tick
// one. A cell no higher than one at a lower `Damping` is the sweep's noise
// and left out (at 60 ticks XPBD at 1e-30 and 0.98, VBD at 0.98; at 30 VBD at
// 0.98), so each table rises. Between cells `Damping` is read on its logarithm, since
// the cells span 38 decades of it. Nothing lies between `Damping` 0, which
// stops every particle each substep, and the smallest float the tables hold:
// a bounciness there takes whichever is nearer.
//
// @tier L9 · shared

#include <engine/scene/deform/Cloth.hpp>

#include <algorithm>
#include <cmath>
#include <span>

namespace engine::deform::detail {

	// One sweep cell: the rebound share `Damping` gave.
	struct BounceCell {
		float Rebound;
		float Damping;
	};

	inline constexpr BounceCell XPBD_BOUNCE_60[] = {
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

	inline constexpr BounceCell VBD_BOUNCE_60[] = {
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

	inline constexpr BounceCell XPBD_BOUNCE_30[] = {
		{0.026f, 0.0f},
		{0.044f, 1.2e-38f},
		{0.047f, 1e-30f},
		{0.053f, 1e-20f},
		{0.067f, 1e-10f},
		{0.089f, 1e-4f},
		{0.111f, 0.01f},
		{0.119f, 0.1f},
		{0.140f, 0.5f},
		{0.145f, 0.9f},
		{0.147f, 0.98f},
		{0.149f, 1.0f},
	};

	inline constexpr BounceCell VBD_BOUNCE_30[] = {
		{0.075f, 0.0f},
		{0.128f, 1.2e-38f},
		{0.132f, 1e-30f},
		{0.142f, 1e-20f},
		{0.157f, 1e-10f},
		{0.186f, 1e-4f},
		{0.200f, 0.01f},
		{0.206f, 0.1f},
		{0.216f, 0.5f},
		{0.217f, 0.9f},
		{0.220f, 1.0f},
	};

	// The table a step of `dt` seconds under `solver` reads: 60 ticks' up to
	// halfway to 30 ticks' step, 30 ticks' past it.
	inline std::span<const BounceCell> BounceTable(scene::ClothSolver solver, float dt) {
		const bool vbd = solver == scene::ClothSolver::VBD;
		if (dt > 1.0f / 40.0f) return vbd ? std::span<const BounceCell>(VBD_BOUNCE_30) : XPBD_BOUNCE_30;
		return vbd ? std::span<const BounceCell>(VBD_BOUNCE_60) : XPBD_BOUNCE_60;
	}

	// The `Damping` that gives `bounciness` (0 to 1) under `solver` at a step
	// of `dt` seconds, held to the table's ends. A cell's own rebound gives
	// its `Damping` exactly, so a group set to one steps as one typed with it.
	inline float BouncinessDamping(float bounciness, scene::ClothSolver solver, float dt) {
		const std::span<const BounceCell> table = BounceTable(solver, dt);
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

	// Readings on the elastic sheet (Spring, StretchStrength 1, as heavy as the
	// ball, held on four sides, nothing else to slow it) under
	// VBD at 1.5 times its substeps, a 1.6 stud ball thrown at 15 studs a
	// second; the same at 60 and 30 ticks, since substeps count each 1/60 s.
	// The top cell, no dashpot, is the sheet's own rebound. Lower cells reach
	// 0.022 (ratio 70), but past ratio 2 cups on a stiff Spring tablecloth
	// rest high, slip and are thrown, so `SPRING_FLOOR` holds the table there.
	inline constexpr SpringBounceCell VBD_SPRING_BOUNCE[] = {
		{0.434f, 3.0f},
		{0.504f, 2.0f},
		{0.594f, 1.0f},
		{0.670f, 0.3f},
		{0.697f, 0.1f},
		{0.704f, 0.03f},
		{0.708f, 0.0f},
	};

	// The lowest `Bounciness` a Spring lattice takes under VBD: any lower is
	// held to it.
	inline constexpr float SPRING_FLOOR = 0.5f;

	// The damping ratio of a VBD Spring lattice's link dashpots that gives
	// `bounciness` (0 to 1), held to `SPRING_FLOOR` and the sheet's own
	// rebound: 0, no dashpot, from there up. Read on the logarithm of the
	// ratio, and to the nearer end between the smallest dashpot and none.
	inline float BouncinessDampingRatio(float bounciness) {
		const std::span<const SpringBounceCell> table = VBD_SPRING_BOUNCE;
		bounciness = std::max(bounciness, SPRING_FLOOR);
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
