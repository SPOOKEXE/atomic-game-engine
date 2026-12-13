#pragma once

// The rigid solver's working set and its block descent.
//
// An augmented vertex block descent over bodies: every iteration visits each
// movable body, sums the stiffness and force of everything touching it into one
// six by six system, and solves that exactly. Between iterations every
// constraint turns what it failed to hold into its multiplier, so a hard
// constraint converges to a force rather than to a stiff spring.
//
// The unknown is a body's velocity at the end of the step and constraints are
// measured in metres per second, so a multiplier is an impulse in newton
// seconds and a penalty is a mass in kilograms. Nothing here reads the store.
//
// @tier L8 · shared

#include <engine/core/types/Vector3.hpp>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace engine::physics {

	// What a neighbour reads of a body, and what the descent writes.
	struct alignas(32) BlockVelocity {
		core::Vector3 Linear;
		float LinearPad = 0.0f;
		core::Vector3 Angular;
		float AngularPad = 0.0f;
	};

	// What only a body's own solve reads.
	struct alignas(64) BlockInertia {
		// Where the body is heading with no constraint acting on it.
		core::Vector3 TargetLinear;
		float Mass = 0.0f;
		core::Vector3 TargetAngular;
		// Whether the body may turn. False leaves its angular velocity alone.
		bool Turns = false;
		// World inertia tensor: xx, yy, zz, xy, xz, yz.
		float Inertia[6] = {};
	};

	// One contact manifold: up to four points sharing a normal.
	//
	// Points are lanes so four of them are one pass. An unused lane has no
	// penalty and no multiplier and contributes zero.
	struct alignas(64) ContactBlock {
		static constexpr size_t LANES = 4;

		// Slots in `RigidBlocks::Velocities`. The normal points from A to B.
		uint32_t A = 0;
		uint32_t B = 0;
		core::Vector3 Normal;
		core::Vector3 Tangent[2];
		float StaticFriction = 0.0f;
		float DynamicFriction = 0.0f;
		// The mass the pair presents, which every penalty starts from.
		float Mass = 0.0f;
		// Lever arms from each body's centre to each point.
		//@{
		float LeverA[3][LANES] = {};
		float LeverB[3][LANES] = {};
		//@}
		// What each row adds to the measured relative speed. Zero total is the
		// target: the gap closes exactly, or the surfaces do not slide.
		//@{
		float NormalBias[LANES] = {};
		float TangentBias[2] = {};
		//@}
		// Parting speed the settling sweeps ask for on top, to take up an
		// overlap that was there before the step began.
		float Recover[LANES] = {};
		// Accumulated impulses, newton seconds.
		//@{
		float NormalImpulse[LANES] = {};
		float TangentImpulse[2][LANES] = {};
		//@}
		// Penalties, kilograms.
		float Penalty[LANES] = {};
		// How fast each point was parting when the step began.
		float Lead[LANES] = {};
		// The speed a load is measured against here, metres per second. See
		// `SOLVER_LOAD_SPEED`.
		float LoadSpeed = 0.0f;
		// Resistance to the pair turning against each other: the most angular
		// impulse per newton second of normal impulse, the impulse so far, its
		// penalty in kilogram square metres, and the squared length that turns
		// the points' penalties into it.
		//@{
		float Rolling = 0.0f;
		core::Vector3 RollingImpulse;
		float RollingPenalty = 0.0f;
		float RollingArm = 0.0f;
		//@}
		uint32_t Points = 0;
		// The manifold this came from.
		uint32_t Source = 0;
	};

	// Up to four scalar rows of one joint.
	//
	// A row measures `Linear . (vB - vA) + AngularB . wB - AngularA . wA + Bias`
	// and holds it at zero with an impulse inside `[Lower, Upper]`. An angular
	// row has no linear part.
	struct alignas(64) JointBlock {
		static constexpr size_t LANES = 4;

		uint32_t A = 0;
		uint32_t B = 0;
		uint32_t Rows = 0;
		// The joint this came from.
		uint32_t Source = 0;
		float Linear[3][LANES] = {};
		float AngularA[3][LANES] = {};
		float AngularB[3][LANES] = {};
		float Bias[LANES] = {};
		// Added to `Bias` for the settling sweeps, which take up the error that
		// was there before the step began.
		float Recover[LANES] = {};
		float Lower[LANES] = {};
		float Upper[LANES] = {};
		float Impulse[LANES] = {};
		float Penalty[LANES] = {};
		// The mass, or the moment of inertia, the pair presents along the row.
		float Mass[LANES] = {};
		// One for a hard row, whose multiplier follows its impulse. Zero for a
		// spring or a damper: `Impulse` is then a fixed push and `Penalty` a
		// fixed resistance, and neither changes during the solve.
		float Hard[LANES] = {};
		// Which of the joint's rows each lane is.
		uint8_t Row[LANES] = {};
		// As `ContactBlock::LoadSpeed`.
		float LoadSpeed = 0.0f;
	};

	// A run of movable bodies no two of which share a constraint.
	struct BlockWave {
		uint32_t First = 0;
		uint32_t Count = 0;
	};

	// One connected set of movable bodies, as ranges of the arrays below.
	struct BlockIsland {
		uint32_t FirstBody = 0;
		uint32_t BodyCount = 0;
		uint32_t FirstContact = 0;
		uint32_t ContactCount = 0;
		uint32_t FirstJoint = 0;
		uint32_t JointCount = 0;
		uint32_t FirstWave = 0;
		uint32_t WaveCount = 0;

		uint32_t Constraints() const {
			return ContactCount + JointCount;
		}
	};

	// Where the time of one `SolveBlocks` went. Never read by the simulation.
	struct BlockTimes {
		// Seconds of solving, summed over every thread that took part.
		double Work = 0.0;
		// Seconds the calling thread spent inside the call.
		double Span = 0.0;
		// Constraints solved without handing anything to another thread.
		uint32_t SerialConstraints = 0;
	};

	// One body's constraint in `RigidBlocks::Touching`: an index, whether it is
	// a joint, and whether the body is its B side.
	struct BlockTouch {
		static constexpr uint32_t SECOND = 1;
		static constexpr uint32_t JOINT = 2;
		uint32_t Code = 0;

		uint32_t Index() const {
			return Code >> 2;
		}
	};

	// The problem one solve works on. Movable bodies come first, ordered by
	// island then wave; immovable ones follow and are only read.
	struct RigidBlocks {
		// Set by the caller to where each body starts the descent.
		std::vector<BlockVelocity> Velocities;
		std::vector<BlockInertia> Inertias;
		// The movable bodies' velocities after the iterations and before the
		// settling sweeps. These are what the bodies keep; `Velocities` then
		// says where they are put.
		std::vector<BlockVelocity> Kept;
		// Per movable body, the highest load speed of anything touching it.
		std::vector<float> Struck;
		std::vector<ContactBlock> Contacts;
		std::vector<JointBlock> Joints;
		// Constraints of body slot `i`: `Touching[TouchStart[i] ..
		// TouchStart[i + 1])`.
		//@{
		std::vector<uint32_t> TouchStart;
		std::vector<BlockTouch> Touching;
		//@}
		std::vector<BlockWave> Waves;
		std::vector<BlockIsland> Islands;
		BlockTimes Times;
	};

	// Runs the descent. The result is the same for any worker count.
	void SolveBlocks(RigidBlocks &blocks);

	// The impulse each lane of `joint` applies at the given velocities.
	void JointImpulses(
		const JointBlock &joint,
		const BlockVelocity &a,
		const BlockVelocity &b,
		float (&out)[JointBlock::LANES]
	);
}
