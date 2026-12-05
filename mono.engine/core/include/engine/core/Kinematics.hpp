#pragma once

// Forward and inverse kinematics over bone chains, for `KinematicsService` and
// the IK bone controllers.
//
// A chain is either joint positions (root first) or local frames: `locals[i]`
// is bone i in bone i - 1, and `locals[0]` is the root bone in `base`. The
// solvers are deterministic: no randomness, fixed iteration order.
//
//   Forward   locals -> world frames
//   ToLocal   world frames -> locals
//   TwoBone   analytic three-joint solve with a pole (knees, elbows)
//   Fabrik    any length of joint positions, with per-joint bend limits
//   Ccd       local frames turned in place, so bone twist is kept
//   Aim       solved positions back onto the bones' world frames
//
// @tier L1 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>

#include <optional>
#include <span>
#include <vector>

namespace engine::core::kinematics {

	using core::CFrame;
	using core::Vector3;

	// World frames: world[i] = world[i - 1] * locals[i], world[-1] = base.
	std::vector<CFrame> Forward(const CFrame &base, std::span<const CFrame> locals);

	// The locals `Forward` would turn back into `worlds`.
	std::vector<CFrame> ToLocal(const CFrame &base, std::span<const CFrame> worlds);

	// The solved mid and tip joints of a TwoBone solve.
	struct TwoBoneResult {
		Vector3 Mid;
		Vector3 Tip;
		// Whether the tip lies on the target (it is in reach).
		bool Reached = false;
	};

	// Bends root-mid-tip so the tip meets `target`, keeping both bone lengths.
	// The knee bends toward `pole`; without one it keeps its current side.
	TwoBoneResult TwoBone(
		const Vector3 &root,
		const Vector3 &mid,
		const Vector3 &tip,
		const Vector3 &target,
		const std::optional<Vector3> &pole
	);

	// Iterations, tolerance, pole and bend limits for Fabrik and Ccd.
	struct ChainOptions {
		int Iterations = 16;
		// Stop when the tip is this close to the target.
		float Tolerance = 1e-3f;
		// Interior joints swing toward this point after the solve.
		std::optional<Vector3> Pole;
		// Per joint, the largest angle (radians) between the bone into it and
		// the bone out of it. Missing or negative entries are unlimited.
		std::vector<float> MaxBend;
	};

	// The solved joint positions of a Fabrik solve, how far the tip ended from the
	// target and the iterations it took.
	struct FabrikResult {
		std::vector<Vector3> Joints;
		float Error = 0.0f;
		int Iterations = 0;
	};

	// FABRIK (Aristidou and Lasenby): the root stays put and the tip reaches
	// for `target`, keeping every segment length.
	FabrikResult Fabrik(std::span<const Vector3> joints, const Vector3 &target, const ChainOptions &options);

	// The solved local frames of a Ccd solve, how far the tip ended from the target
	// and the iterations it took.
	struct CcdResult {
		std::vector<CFrame> Locals;
		float Error = 0.0f;
		int Iterations = 0;
	};

	// Cyclic coordinate descent on local frames: each bone turns, tip first,
	// to point the chain's last bone origin at `target`. Positions in `locals`
	// are kept; only rotations change. `MaxBend` limits each local turn away
	// from its starting rotation.
	CcdResult Ccd(
		const CFrame &base, std::span<const CFrame> locals, const Vector3 &target, const ChainOptions &options
	);

	// Bones' world frames moved onto solved joint `positions`, each turned by
	// the least rotation that points it at the next joint. The last bone takes
	// its parent's turn.
	std::vector<CFrame> Aim(std::span<const CFrame> worlds, std::span<const Vector3> positions);
}
