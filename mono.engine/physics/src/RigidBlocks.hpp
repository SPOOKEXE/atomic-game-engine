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

#include <glm/gtc/quaternion.hpp>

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
		// A touch only predicted, not made: as stiff every way, since nothing
		// yet says what holds it across its surface.
		bool Predicted = false;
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
		// How fast each point was sliding when the step began.
		float Slid[LANES] = {};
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

	// How the share of the step that gives a joint's rows their directions. Taken
	// halfway, a held joint does no work on a body that swings or spins; taken
	// at the end it brakes it, and at the start it speeds it up. Slightly past
	// halfway, because a chain pulled taut would ring at that neutral point.
	inline constexpr float JOINT_AIM = 0.55f;

	// Where the two ends of a joint were when the step began. Its rows are read
	// off this and the velocities, so they follow the bodies as they turn.
	struct JointShape {
		// The two attachments' world orientations.
		//@{
		glm::quat TurnA{1.0f, 0.0f, 0.0f, 0.0f};
		glm::quat TurnB{1.0f, 0.0f, 0.0f, 0.0f};
		//@}
		// From each body's centre to its attachment.
		//@{
		core::Vector3 LeverA;
		core::Vector3 LeverB;
		//@}
		// From A's centre to B's.
		core::Vector3 Apart;
		// How far apart the ends already were, for a joint whose linear rows lie
		// along the world's axes. They hold it still rather than swing it round
		// with A, so it is no part of A's lever: taken for one, a joint torn a
		// metre open would do work at every turn.
		core::Vector3 Gap;
		// The three turning errors, radians.
		float Angular[3] = {};
		float Delta = 0.0f;
		// The one open turning axis, or 3 for any other joint.
		uint8_t Hinge = 3;
		// Whether two or three turning axes are open and something acts on them:
		// bending about one also changes the angle read about another.
		bool Bends = false;
		// Whether the linear rows follow A's axes. A joint that holds all three
		// uses the world's, where its pull keeps its direction as A spins.
		bool Follows = false;
		// Whether its one linear row lies along the line between the ends.
		bool Rope = false;
		// Whether an actuator has somewhere to go this step, so the joint may not
		// fall asleep.
		bool Working = false;
	};

	// Up to four scalar rows of one joint.
	//
	// A row measures `Linear . (vB - vA) + AngularB . wB - AngularA . wA + Bias`
	// and holds it at zero with an impulse inside `[Lower, Upper]`. An angular
	// row has no linear part. `AimJoint` sets the directions and the bias so that
	// this reads `(error at the end of the step - Goal) / step`.
	struct alignas(64) JointBlock {
		static constexpr size_t LANES = 4;

		uint32_t A = 0;
		uint32_t B = 0;
		uint32_t Rows = 0;
		// The joint this came from.
		uint32_t Source = 0;
		// Its entry of `RigidBlocks::Shapes`.
		uint32_t Shape = 0;
		float Linear[3][LANES] = {};
		float AngularA[3][LANES] = {};
		float AngularB[3][LANES] = {};
		float Bias[LANES] = {};
		// The error each row ends the step at, metres or radians.
		float Goal[LANES] = {};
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
		// How much harder each body is to turn because the push on it turns with
		// it: xx, yy, zz, for A and B.
		float Swing[2][6] = {};
		// Whether its bodies are solved together, so that a stiffer row is a
		// better held one.
		bool Direct = false;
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
		// Its range of `RigidBlocks::ClusterWaves`.
		uint32_t FirstClusterWave = 0;
		uint32_t ClusterWaveCount = 0;
		// Whether all that holds it are joints that never let go, each solved
		// with its cluster.
		bool Direct = false;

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

	// One body of a joint cluster, in the order they are eliminated.
	struct ClusterBody {
		uint32_t Body = 0;
		// The later bodies it is coupled to, in `RigidBlocks::ClusterLinks`.
		uint32_t FirstLink = 0;
		uint32_t LinkCount = 0;
		// The block of each pair of those, first by the earlier of the two, in
		// `RigidBlocks::ClusterFills`.
		uint32_t FirstFill = 0;
	};

	struct ClusterLink {
		// Where in the cluster the later body is, and which block couples them.
		uint32_t Place = 0;
		uint32_t Block = 0;
	};

	// Bodies joints connect, solved as one system: a range of
	// `RigidBlocks::ClusterBodies`, and one of `RigidBlocks::Couplings`.
	struct JointCluster {
		uint32_t First = 0;
		uint32_t Count = 0;
		uint32_t FirstBlock = 0;
		uint32_t Blocks = 0;
	};

	// The unknowns of one body: its linear and its angular velocity.
	inline constexpr size_t CLUSTER_UNKNOWNS = 6;

	// What holds one body of a cluster, or couples two by the earlier one's rows.
	struct ClusterMatrix {
		double At[CLUSTER_UNKNOWNS][CLUSTER_UNKNOWNS];
	};

	// What else a body's equations had in them when its cluster was last
	// factored: all that may stiffen between two sweeps, in kilograms and in
	// kilogram square metres.
	struct ClusterHold {
		float Linear = 0.0f;
		float Angular = 0.0f;
	};

	// A joint's rows when its cluster was last factored.
	struct ClusterRows {
		float Linear[3][JointBlock::LANES];
		float AngularA[3][JointBlock::LANES];
		float AngularB[3][JointBlock::LANES];
	};

	// What a joint's rows answer at the velocities a sweep of its cluster starts from. Both of
	// its bodies read it.
	struct ClusterAnswer {
		float Impulse[JointBlock::LANES];
		float Stiffness[JointBlock::LANES];
	};

	// Which cluster a body is in, counted from one, or zero, and where.
	struct ClusterPlace {
		uint32_t Cluster = 0;
		uint32_t Place = 0;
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
		std::vector<JointShape> Shapes;
		// Constraints of body slot `i`: `Touching[TouchStart[i] ..
		// TouchStart[i + 1])`.
		//@{
		std::vector<uint32_t> TouchStart;
		std::vector<BlockTouch> Touching;
		//@}
		std::vector<BlockWave> Waves;
		std::vector<BlockIsland> Islands;
		// What `ClusterJoints` finds.
		//@{
		std::vector<ClusterBody> ClusterBodies;
		std::vector<ClusterLink> ClusterLinks;
		std::vector<uint32_t> ClusterFills;
		std::vector<JointCluster> Clusters;
		// Per movable body.
		std::vector<ClusterPlace> Clustered;
		// Ranges of `Clusters` no two of which touch.
		std::vector<BlockWave> ClusterWaves;
		//@}
		// Each cluster's factor, kept from one sweep to the next while it still
		// stands for the bodies' equations, and what it was made from.
		//@{
		// Per cluster, whether there is one.
		std::vector<uint8_t> Factored;
		// Per entry of `ClusterBodies`.
		std::vector<ClusterMatrix> Owns;
		std::vector<ClusterHold> Holds;
		std::vector<ClusterMatrix> Couplings;
		// Per joint.
		std::vector<ClusterRows> Rows;
		std::vector<ClusterAnswer> Answers;
		//@}
		BlockTimes Times;
	};

	// Inverts a symmetric positive three by three: xx, yy, zz, xy, xz, yz. A
	// matrix with no inverse gives zero.
	void InvertSymmetric(const float (&given)[6], float (&out)[6]);

	// Points a block's rows at where the two velocities put the bodies.
	void AimJoint(const JointShape &shape, const BlockVelocity &a, const BlockVelocity &b, JointBlock &block);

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
