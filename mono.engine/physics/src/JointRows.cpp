#include "JointRows.hpp"

#include "JointsInternal.hpp"
#include "VehiclesInternal.hpp"
#include "WorkBudgetInternal.hpp"

#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Solver.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/WorldMembership.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <limits>
#include <numbers>

namespace engine::physics {

	namespace rows {
		using core::CFrame;
		using core::Vector3;
		using ecs::Entity;
		using ecs::NULL_ENTITY;
		using scene::ConstraintMotion;

		constexpr float UNBOUNDED = std::numeric_limits<float>::infinity();

		// Below this anchor distance a rope has no direction to act along.
		constexpr float MINIMUM_ROPE_LENGTH = 1e-5f;

		// Stops closer together than this, in metres or radians, are one place.
		constexpr float CLOSED_RANGE = 1e-4f;

		// How near a stop has to be for its row to exist, beyond what the joint
		// covers in one step. An idle row still stiffens both bodies, so a stop
		// out of reach is left out.
		constexpr float STOP_REACH = 0.1f;

		// How far an actuator has to have left to go for the joint to stay awake, in
		// metres or radians.
		constexpr float WORKING_REACH = 1e-5f;

		// `k h^2 / m` above which a spring is solved implicitly. Below it the
		// spring's push is fixed from where the step began, which neither adds
		// nor removes energy; a stiffer one would overshoot within the step.
		constexpr float EXPLICIT_SPRING_LIMIT = 1.0f;

		float Component(const Vector3 &vector, size_t index) {
			return index == 0 ? vector.X : (index == 1 ? vector.Y : vector.Z);
		}

		std::array<Vector3, 3> AxesOf(const CFrame &frame) {
			return {frame.RightVector(), frame.UpVector(), frame.VectorToWorldSpace(Vector3::ZAxis)};
		}

		// The signed angle of a unit quaternion's twist about local axis `index`.
		float Twist(const glm::quat &rotation, size_t index) {
			const float component = index == 0 ? rotation.x : (index == 1 ? rotation.y : rotation.z);
			return 2.0f * std::atan2(component, rotation.w);
		}

		glm::quat ShortWay(const glm::quat &rotation) {
			return rotation.w < 0.0f ? -rotation : rotation;
		}

		// How near half a turn about another axis an angle is still followed
		// exactly, as the squared half-angle cosine left. There it has no
		// direction at all.
		constexpr float TWIST_FLOOR = 1e-3f;

		// The turn, in the first frame, along which `Twist(rotation, index)` grows
		// fastest, as long as it grows. Bent far about one axis this is nowhere
		// near local axis `index`, and a stop pushed about that axis instead would
		// do work on the joint.
		Vector3 TwistDirection(const glm::quat &rotation, size_t index) {
			const Vector3 axis = index == 0 ? Vector3::XAxis : index == 1 ? Vector3::YAxis : Vector3::ZAxis;
			const Vector3 bent{rotation.x, rotation.y, rotation.z};
			const float along = bent.Dot(axis);
			const float left = std::max(rotation.w * rotation.w + along * along, TWIST_FLOOR);
			return (axis * rotation.w + bent.Cross(axis)) * (rotation.w / left) + bent * (along / left);
		}

		float Wrapped(float angle) {
			constexpr float TURN = 2.0f * std::numbers::pi_v<float>;
			return angle - TURN * std::round(angle / TURN);
		}

		// Where a frame rigid with `end` was when the step began, undoing exactly
		// what `IntegrateOne` did.
		CFrame Began(const CFrame &frame, const JointEnd &end, float delta) {
			const Vector3 half = end.Angular * (-0.5f * delta);
			const glm::quat back = glm::normalize(glm::quat(1.0f, half.X, half.Y, half.Z));
			const Vector3 lever = frame.Position - end.Centre;
			const glm::vec3 turned = back * glm::vec3(lever.X, lever.Y, lever.Z);
			const Vector3 centre = end.Centre - end.Linear * delta;
			return CFrame(
				Vector3{centre.X + turned.x, centre.Y + turned.y, centre.Z + turned.z},
				glm::normalize(back * frame.Rotation())
			);
		}

		Vector3 Times(const float (&m)[6], const Vector3 &v) {
			return Vector3{
				m[0] * v.X + m[3] * v.Y + m[4] * v.Z,
				m[3] * v.X + m[1] * v.Y + m[5] * v.Z,
				m[4] * v.X + m[5] * v.Y + m[2] * v.Z,
			};
		}

		// The six errors of a joint at one pose, and the directions they are read
		// along.
		struct Errors {
			std::array<Vector3, 3> Axes;
			// The directions of the linear rows, if not `Axes`.
			std::array<Vector3, 3> Along;
			// The directions of the angular rows.
			std::array<Vector3, 3> Turns;
			Vector3 Separation;
			float Linear[3] = {};
			float Angular[3] = {};
		};

		// A hinge's locked axes are held by keeping the two frames' open axes
		// parallel; read off the relative turn they would mix in the hinge's own
		// once that is large.
		Errors Measure(
			const JointShape &shape,
			const glm::quat &first,
			const glm::quat &second,
			const Vector3 &separation
		) {
			Errors at;
			at.Axes = AxesOf(CFrame({}, first));
			at.Along = at.Axes;
			if (!shape.Follows) at.Along = {Vector3::XAxis, Vector3::YAxis, Vector3::ZAxis};
			at.Turns = at.Axes;
			at.Separation = separation;
			const size_t hinge = shape.Hinge;
			const glm::quat relative = ShortWay(glm::conjugate(first) * second);
			if (shape.Bends)
				for (size_t axis = 0; axis < 3; axis++) {
					const Vector3 local = TwistDirection(relative, axis);
					at.Turns[axis] = at.Axes[0] * local.X + at.Axes[1] * local.Y + at.Axes[2] * local.Z;
				}
			const Vector3 tilt =
				hinge < 3 ? at.Axes[hinge].Cross(AxesOf(CFrame({}, second))[hinge]) : Vector3{};
			for (size_t axis = 0; axis < 3; axis++) {
				at.Linear[axis] = separation.Dot(at.Along[axis]);
				at.Angular[axis] =
					hinge < 3 && axis != hinge ? tilt.Dot(at.Axes[axis]) : Twist(relative, axis);
			}
			return at;
		}

		// The shortest turn that takes direction `from` to `to`.
		glm::quat Between(const Vector3 &from, const Vector3 &to) {
			const Vector3 axis = from.Cross(to);
			const float real = 1.0f + from.Dot(to);
			if (real > 1e-6f) return glm::normalize(glm::quat(real, axis.X, axis.Y, axis.Z));
			// Opposite: half a turn about anything across them.
			const Vector3 side = std::abs(from.X) < 0.9f ? Vector3::XAxis : Vector3::YAxis;
			const Vector3 across = from.Cross(side).Unit();
			return glm::quat(0.0f, across.X, across.Y, across.Z);
		}

		// A turn as its axis times its angle.
		Vector3 Spun(const glm::quat &turn) {
			const glm::quat near = ShortWay(turn);
			const Vector3 axis{near.x, near.y, near.z};
			const float sine = axis.Magnitude();
			return axis * (sine > 1e-6f ? 2.0f * std::atan2(sine, near.w) / sine : 2.0f);
		}

		// What a body's orientation is turned by after `seconds`, as `Advanced`
		// turns it.
		inline glm::quat Turned(const Vector3 &angular, float seconds) {
			const Vector3 half = angular * (0.5f * seconds);
			return glm::normalize(glm::quat(1.0f, half.X, half.Y, half.Z));
		}

		// The angle `Turned` turns a body by at `speed` radians per second, which
		// is less than their product where a step turns far. A motor that asked for
		// the product would spin its wheel up until the angle came out.
		inline float TurnOf(float speed, float seconds) {
			return 2.0f * std::atan(0.5f * speed * seconds);
		}

		inline Vector3 Rotate(const glm::quat &turn, const Vector3 &v) {
			const Vector3 axis{turn.x, turn.y, turn.z};
			const Vector3 across = axis.Cross(v);
			return v + (across * turn.w + axis.Cross(across)) * 2.0f;
		}

		// The joint after `seconds` at the two velocities. `turned` is whether any
		// row reads the two frames' orientations: one that does not, like a ball
		// socket's, needs only where the two ends are.
		struct Pose {
			Vector3 LeverA;
			Vector3 LeverB;
			Vector3 Apart;
			Errors At;

			Pose(
				const JointShape &shape,
				const BlockVelocity &a,
				const BlockVelocity &b,
				float seconds,
				bool turned
			) {
				const glm::quat turnA = Turned(a.Angular, seconds), turnB = Turned(b.Angular, seconds);
				LeverA = Rotate(turnA, shape.LeverA);
				LeverB = Rotate(turnB, shape.LeverB);
				Apart = shape.Apart + (b.Linear - a.Linear) * seconds;
				const Vector3 separation = Apart + LeverB - LeverA;
				if (turned) {
					At = Measure(
						shape,
						glm::normalize(turnA * shape.TurnA),
						glm::normalize(turnB * shape.TurnB),
						separation
					);
					return;
				}
				At.Along = {Vector3::XAxis, Vector3::YAxis, Vector3::ZAxis};
				At.Separation = separation;
				for (size_t axis = 0; axis < 3; axis++)
					At.Linear[axis] = Component(separation, axis);
			}
		};

		// A direction, and the error along it at the start and end of the step.
		struct Row {
			Vector3 Linear;
			Vector3 TurnFirst;
			Vector3 TurnSecond;
			float Started = 0.0f;
			float Ended = 0.0f;
			float Mass = 0.0f;
		};

		// Appends finished rows to the caller's blocks.
		struct Builder {
			const JointEnd &First;
			const JointEnd &Second;
			const float (&Last)[JOINT_ROWS];
			float Delta;
			JointBlock (&Out)[JOINT_BLOCKS];
			size_t Count = 0;
			// Whether an actuator moves its axis this step.
			bool Working = false;

			void Finish(Row &row) const {
				const float give = (First.InverseMass + Second.InverseMass) * row.Linear.MagnitudeSquared() +
								   row.TurnFirst.Dot(Times(First.InverseInertia, row.TurnFirst)) +
								   row.TurnSecond.Dot(Times(Second.InverseInertia, row.TurnSecond));
				row.Mass = give > 0.0f ? 1.0f / give : 0.0f;
			}

			struct Terms {
				float Goal = 0.0f;
				float Recover = 0.0f;
				float Lower = -UNBOUNDED;
				float Upper = UNBOUNDED;
				float Impulse = 0.0f;
				float Penalty = 0.0f;
				bool Hard = true;
			};

			void Push(const Row &row, const Terms &terms, size_t slot) {
				if (!(row.Mass > 0.0f)) return;
				JointBlock &block = Out[Count / JointBlock::LANES];
				const size_t lane = Count % JointBlock::LANES;
				if (lane == 0) block = JointBlock{};
				Count++;
				block.Rows = static_cast<uint32_t>(lane + 1);
				block.Goal[lane] = terms.Goal;
				block.Recover[lane] = terms.Recover;
				block.Lower[lane] = terms.Lower;
				block.Upper[lane] = terms.Upper;
				block.Impulse[lane] = std::clamp(terms.Impulse, terms.Lower, terms.Upper);
				block.Penalty[lane] = terms.Penalty;
				block.Mass[lane] = row.Mass;
				block.Hard[lane] = terms.Hard ? 1.0f : 0.0f;
				block.Row[lane] = static_cast<uint8_t>(slot);
			}

			// Ends the step with the error where the step began: only the settling
			// sweeps move the bodies back, by a share of `excess`.
			Terms Held(const Row &row, float excess) const {
				Terms terms;
				terms.Goal = row.Started;
				terms.Recover = std::clamp(
					excess * POSITION_CORRECTION / Delta, -MAXIMUM_CORRECTION_SPEED, MAXIMUM_CORRECTION_SPEED
				);
				return terms;
			}

			void Lock(const Row &row, float excess, size_t slot) {
				Terms terms = Held(row, excess);
				terms.Impulse = Last[slot];
				Push(row, terms, slot);
			}

			// Keeps the error inside `[lower, upper]` with a row at whichever stop
			// is nearer.
			void Limit(const Row &row, float lower, float upper, size_t slot) {
				if (upper - lower <= CLOSED_RANGE) {
					Lock(row, row.Started - 0.5f * (lower + upper), slot);
					return;
				}
				const bool high = row.Ended - lower > upper - row.Ended;
				const float stop = high ? upper : lower;
				const float sign = high ? 1.0f : -1.0f;
				const float room = (stop - row.Ended) * sign;
				if (room > STOP_REACH + std::abs(row.Ended - row.Started)) return;
				Terms terms;
				if ((row.Started - stop) * sign > 0.0f) {
					terms = Held(row, row.Started - stop);
				} else {
					terms.Goal = stop;
				}
				(high ? terms.Upper : terms.Lower) = 0.0f;
				terms.Impulse = Last[slot];
				Push(row, terms, slot);
			}

			// A spring and damper towards `target`, with at most `most` newtons or
			// newton metres.
			void
			Spring(const Row &row, float target, float stiffness, float damping, float most, size_t slot) {
				const float cap = std::max(most, 0.0f) * Delta;
				Terms terms;
				terms.Hard = false;
				terms.Lower = -cap;
				terms.Upper = cap;
				const float stretch = stiffness * Delta * Delta;
				if (stretch < EXPLICIT_SPRING_LIMIT * row.Mass) {
					terms.Impulse = -Delta * stiffness * (row.Started - target);
					terms.Penalty = damping * Delta;
					terms.Goal = row.Started;
				} else {
					// The spring pulls from where the step ends and the damper
					// from where it began.
					terms.Penalty = stretch + damping * Delta;
					terms.Goal = (stretch * target + damping * Delta * row.Started) / terms.Penalty;
				}
				Push(row, terms, slot);
			}

			// Runs a motor, or a servo towards `target`, with at most `most`
			// newtons or newton metres. It asks for nothing past a stop, so the
			// two never fight. `travel` is how far its speed takes it in this step.
			void Drive(
				const Row &row,
				scene::ConstraintActuator actuator,
				float travel,
				float target,
				float lower,
				float upper,
				float most,
				size_t slot
			) {
				const float cap = std::max(most, 0.0f) * Delta;
				if (!(cap > 0.0f)) return;
				if (actuator == scene::ConstraintActuator::Servo)
					travel = std::clamp(target - row.Started, -std::abs(travel), std::abs(travel));
				Terms terms;
				terms.Goal = std::clamp(
					row.Started + travel, std::min(lower, row.Started), std::max(upper, row.Started)
				);
				terms.Lower = -cap;
				terms.Upper = cap;
				terms.Impulse = Last[slot];
				Working = Working || std::abs(terms.Goal - row.Started) > WORKING_REACH;
				Push(row, terms, slot);
			}

			size_t Blocks() const {
				return (Count + JointBlock::LANES - 1) / JointBlock::LANES;
			}
		};

		struct Hash {
			uint64_t Value = 0xcbf29ce484222325ull;

			void Mix(uint64_t word) {
				Value = (Value ^ word) * 0x100000001b3ull;
				Value ^= Value >> 29;
			}
			void Mix(float number) {
				Mix(static_cast<uint64_t>(std::bit_cast<uint32_t>(number)));
			}
			void Mix(const CFrame &frame) {
				const glm::quat turn = frame.Rotation();
				for (const float number :
					 {frame.Position.X, frame.Position.Y, frame.Position.Z, turn.x, turn.y, turn.z, turn.w})
					Mix(number);
			}
		};

		// Whether every number in the row is one the solver can use. A limit or a
		// cap may be infinite, which is none.
		bool Sound(const scene::Constraint &joint) {
			const glm::quat turn = joint.Target.Rotation();
			for (const float value :
				 {joint.Target.Position.X,
				  joint.Target.Position.Y,
				  joint.Target.Position.Z,
				  turn.x,
				  turn.y,
				  turn.z,
				  turn.w,
				  joint.Stiffness,
				  joint.Damping,
				  joint.LinearVelocity,
				  joint.AngularVelocity})
				if (!std::isfinite(value)) return false;
			for (size_t axis = 0; axis < scene::CONSTRAINT_AXES; axis++)
				for (const float value :
					 {joint.LinearLower[axis],
					  joint.LinearUpper[axis],
					  joint.AngularLower[axis],
					  joint.AngularUpper[axis]})
					if (std::isnan(value)) return false;
			return !std::isnan(joint.MaxForce) && !std::isnan(joint.MaxTorque);
		}

		// Whether `entity` is an instance some physics root simulates.
		bool Simulated(const ecs::Store &store, Entity entity) {
			return store.Has<ecs::Hierarchy>(entity) && !scene::PhysicsInert(store, entity);
		}
	}

	void GatherJoints(ecs::Store &store, const PhysicsScope &scope, std::vector<ActiveJoint> &joints) {
		joints.clear();
		// The primary root solves joints only in a world with a Workspace.
		if (scope.Joints == nullptr || scope.Root == ecs::NULL_ENTITY) return;
		const auto inRoot = [&](ecs::Entity entity) {
			ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
			return store.Has<ecs::Hierarchy>(entity) && InScope(store, entity, scope);
		};
		Scoped(store.Query<const scene::Constraint>(), scope)
			.Each([&](ecs::Entity owner, const scene::Constraint &joint) {
				if (!InScopeRow(store, owner, scope)) return;
				ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
				ecs::Entity part0;
				ecs::Entity part1;
				if (!joint.Enabled || !rows::Sound(joint) || !PhysicsJointAdmitted(store, scope, owner) ||
					!scene::JointBodies(store, joint, part0, part1) || part0 == part1 || !inRoot(owner))
					return;
				if (!inRoot(part0) || (part1 != ecs::NULL_ENTITY && !inRoot(part1))) {
					// A part another root simulates: the joint crosses roots.
					if (rows::Simulated(store, part0) &&
						(part1 == ecs::NULL_ENTITY || rows::Simulated(store, part1)))
						ReportCrossRootJoint(scope.Joints, owner, "constraint");
					return;
				}
				const scene::Attachment *attachment0 = store.Get<scene::Attachment>(joint.Attachment0);
				const scene::Attachment *attachment1 =
					part1 == ecs::NULL_ENTITY ? nullptr : store.Get<scene::Attachment>(joint.Attachment1);
				if (attachment0 == nullptr || (part1 != ecs::NULL_ENTITY && attachment1 == nullptr)) return;
				ActiveJoint active{owner, &joint, part0, part1, {}, {}};
				active.Frame0 = store.Get<scene::Transform>(part0)->Frame * attachment0->Frame;
				if (part1 != ecs::NULL_ENTITY)
					active.Frame1 = store.Get<scene::Transform>(part1)->Frame * attachment1->Frame;
				active.Signature = JointSignature(active);
				rows::Hash placement;
				placement.Mix(attachment0->Frame);
				if (attachment1 != nullptr) placement.Mix(attachment1->Frame);
				active.Placement = placement.Value;
				joints.push_back(active);
			});
		std::sort(joints.begin(), joints.end(), [](const ActiveJoint &a, const ActiveJoint &b) {
			return a.Owner.Id < b.Owner.Id;
		});

		AimWheels(store, scope, joints);

		// World frames are carried for joints still pinned to the world and
		// captured for new ones, from where `Attachment0` is now.
		JointState &state = *scope.Joints;
		state.AnchorsNext.clear();
		size_t cursor = 0;
		for (ActiveJoint &active : joints) {
			if (active.Part1 != ecs::NULL_ENTITY) continue;
			while (cursor < state.Anchors.size() && state.Anchors[cursor].Owner.Id < active.Owner.Id)
				cursor++;
			JointAnchor anchor{active.Owner, active.Joint->Attachment0, active.Frame0};
			if (cursor < state.Anchors.size() && state.Anchors[cursor].Owner == active.Owner &&
				state.Anchors[cursor].Attachment0 == active.Joint->Attachment0)
				anchor = state.Anchors[cursor];
			active.Frame1 = anchor.World;
			state.AnchorsNext.push_back(anchor);
		}
		state.Anchors.swap(state.AnchorsNext);
	}

	uint64_t JointSignature(const ActiveJoint &active) {
		const scene::Constraint &joint = *active.Joint;
		rows::Hash hash;
		const auto mix = [&hash](uint64_t value) { hash.Mix(value); };
		const auto mixFloat = [&hash](float value) { hash.Mix(value); };
		mix(joint.Attachment0.Id);
		mix(joint.Attachment1.Id);
		mix(active.Part0.Id);
		mix(active.Part1.Id);
		hash.Mix(joint.Target);
		for (size_t axis = 0; axis < scene::CONSTRAINT_AXES; axis++) {
			mix(static_cast<uint64_t>(joint.Linear[axis]) << 8 | static_cast<uint64_t>(joint.Angular[axis]));
			mixFloat(joint.LinearLower[axis]);
			mixFloat(joint.LinearUpper[axis]);
			mixFloat(joint.AngularLower[axis]);
			mixFloat(joint.AngularUpper[axis]);
		}
		mix(static_cast<uint64_t>(joint.LinearActuator) << 8 | static_cast<uint64_t>(joint.AngularActuator));
		for (const float value :
			 {joint.Stiffness,
			  joint.Damping,
			  joint.MaxForce,
			  joint.MaxTorque,
			  joint.LinearVelocity,
			  joint.AngularVelocity})
			mixFloat(value);
		return hash.Value;
	}

	void
	AimJoint(const JointShape &shape, const BlockVelocity &a, const BlockVelocity &b, JointBlock &block) {
		using core::Vector3;
		const auto turns = [&block](size_t lane) { return block.Row[lane] / 3 % 2 != 0; };
		bool turned = shape.Follows;
		for (size_t lane = 0; lane < block.Rows; lane++)
			turned = turned || turns(lane);
		const rows::Pose end(shape, a, b, shape.Delta, turned);
		const rows::Pose aim(shape, a, b, shape.Delta * JOINT_AIM, turned);
		// Both levers reach the second anchor, so the pair's push on each other
		// passes through one point and turns nothing as a whole.
		const Vector3 reach = aim.LeverA + aim.At.Separation - shape.Gap;
		for (size_t lane = 0; lane < block.Rows; lane++) {
			const size_t axis = block.Row[lane] % 3;
			Vector3 along, turnA, turnB;
			float error = 0.0f;
			if (turns(lane)) {
				turnA = turnB = aim.At.Turns[axis];
				// Measured from where the step began, so an angle passing the half
				// turn does not read as a whole one back.
				error = shape.Angular[axis] + rows::Wrapped(end.At.Angular[axis] - shape.Angular[axis]);
			} else {
				along = aim.At.Along[axis];
				error = end.At.Linear[axis];
				if (shape.Rope) {
					const float length = aim.At.Separation.Magnitude();
					if (length > rows::MINIMUM_ROPE_LENGTH) along = aim.At.Separation / length;
					error = end.At.Separation.Magnitude();
				}
				turnA = reach.Cross(along);
				turnB = aim.LeverB.Cross(along);
			}
			for (size_t at = 0; at < 3; at++) {
				block.Linear[at][lane] = rows::Component(along, at);
				block.AngularA[at][lane] = rows::Component(turnA, at);
				block.AngularB[at][lane] = rows::Component(turnB, at);
			}
			const float rate = along.Dot(b.Linear - a.Linear) + turnB.Dot(b.Angular) - turnA.Dot(a.Angular);
			block.Bias[lane] = (error - block.Goal[lane]) / shape.Delta - rate;
		}
	}

	size_t BuildJoint(
		const ActiveJoint &active,
		const JointEnd &first,
		const JointEnd &second,
		const float (&last)[JOINT_ROWS],
		float delta,
		JointShape &shape,
		JointBlock (&out)[JOINT_BLOCKS]
	) {
		using rows::ConstraintMotion;
		using rows::Row;
		const scene::Constraint &joint = *active.Joint;

		size_t openTurns = 0, openTurn = 0;
		bool linearOpen = false, rope = true;
		// Whether any row reads how the ends are turned.
		bool turnRows = joint.Stiffness > 0.0f || joint.Damping > 0.0f ||
						joint.AngularActuator != scene::ConstraintActuator::None;
		for (size_t axis = 0; axis < scene::CONSTRAINT_AXES; axis++) {
			if (joint.Angular[axis] != ConstraintMotion::Locked) {
				openTurns++;
				openTurn = axis;
			}
			turnRows = turnRows || joint.Angular[axis] != ConstraintMotion::Free;
			linearOpen = linearOpen || joint.Linear[axis] != ConstraintMotion::Locked;
			rope = rope && joint.Linear[axis] == ConstraintMotion::Limited;
		}
		const core::CFrame began0 = rows::Began(active.Frame0, first, delta);
		const core::CFrame began1 = rows::Began(active.Frame1, second, delta);
		const core::Vector3 centre0 = first.Centre - first.Linear * delta;
		const core::Vector3 centre1 = second.Centre - second.Linear * delta;
		shape.TurnA = began0.Rotation();
		shape.TurnB = began1.Rotation();
		shape.LeverA = began0.Position - centre0;
		shape.LeverB = began1.Position - centre1;
		shape.Apart = centre1 - centre0;
		shape.Delta = delta;
		shape.Hinge = static_cast<uint8_t>(openTurns == 1 ? openTurn : 3);
		shape.Bends = openTurns > 1 && turnRows;
		shape.Rope = rope;
		shape.Follows = linearOpen;
		// How far the locked axes already stood apart. The rows hold B's frame
		// with that taken out: read through it, a joint bent open would do work
		// at every turn.
		const bool tilted = openTurns <= 1;
		core::Vector3 tilt;
		glm::quat ended1 = active.Frame1.Rotation();
		if (tilted) {
			const glm::quat righted = openTurns == 0
										  ? shape.TurnA * glm::conjugate(shape.TurnB)
										  : rows::Between(
												rows::AxesOf(core::CFrame({}, shape.TurnB))[openTurn],
												rows::AxesOf(core::CFrame({}, shape.TurnA))[openTurn]
											);
			tilt = rows::Spun(righted) * -1.0f;
			const glm::quat before = shape.TurnB;
			shape.TurnB = glm::normalize(righted * before);
			ended1 = glm::normalize(ended1 * glm::conjugate(before) * shape.TurnB);
		}
		const rows::Errors started =
			rows::Measure(shape, shape.TurnA, shape.TurnB, began1.Position - began0.Position);
		for (size_t axis = 0; axis < 3; axis++)
			shape.Angular[axis] = started.Angular[axis];
		const rows::Errors ended = rows::Measure(
			shape, active.Frame0.Rotation(), ended1, active.Frame1.Position - active.Frame0.Position
		);

		if (!linearOpen) shape.Gap = started.Separation;
		const core::Vector3 reach = shape.LeverA + started.Separation - shape.Gap;
		rows::Builder builder{first, second, last, delta, out};
		const auto along = [&](const core::Vector3 &axis, float from, float to) {
			Row row{axis, reach.Cross(axis), shape.LeverB.Cross(axis), from, to};
			builder.Finish(row);
			return row;
		};

		// Stiffness and damping drive the linear axes when any is open, and the
		// angular axes only of a joint whose linear axes are all locked: a spring
		// is not also a servo on how its ends are turned.
		const bool driven = joint.Stiffness > 0.0f || joint.Damping > 0.0f;
		// An actuator takes the X axis over from them.
		using scene::ConstraintActuator;
		const bool slides =
			joint.LinearActuator != ConstraintActuator::None && joint.Linear[0] != ConstraintMotion::Locked;
		const bool turns =
			joint.AngularActuator != ConstraintActuator::None && joint.Angular[0] != ConstraintMotion::Locked;
		const bool driveLinear = driven && linearOpen;
		const bool driveAngular = driven && !linearOpen;
		// A driven axis with equal stops has none: a stop at the target would
		// leave the drive nothing to do.
		const auto stopped = [](bool drives, float lower, float upper) { return !drives || upper > lower; };

		if (rope) {
			const float from = started.Separation.Magnitude(), to = ended.Separation.Magnitude();
			if (from > rows::MINIMUM_ROPE_LENGTH) {
				const Row row = along(started.Separation / from, from, to);
				const float lower = joint.LinearLower[0], upper = joint.LinearUpper[0];
				if (stopped(driveLinear && !slides, lower, upper))
					builder.Limit(row, lower > 0.0f ? lower : -rows::UNBOUNDED, upper, JOINT_HOLD_LINEAR);
				if (slides)
					builder.Drive(
						row,
						joint.LinearActuator,
						joint.LinearVelocity * delta,
						joint.Target.Position.Magnitude(),
						std::max(lower, 0.0f),
						upper,
						joint.MaxForce,
						JOINT_DRIVE_LINEAR
					);
				else if (driveLinear)
					builder.Spring(
						row,
						joint.Target.Position.Magnitude(),
						joint.Stiffness,
						joint.Damping,
						joint.MaxForce,
						JOINT_DRIVE_LINEAR
					);
			}
		} else {
			for (size_t axis = 0; axis < scene::CONSTRAINT_AXES; axis++) {
				const Row row = along(started.Along[axis], started.Linear[axis], ended.Linear[axis]);
				const float lower = joint.LinearLower[axis], upper = joint.LinearUpper[axis];
				if (joint.Linear[axis] == ConstraintMotion::Locked) {
					builder.Lock(row, row.Started, JOINT_HOLD_LINEAR + axis);
					continue;
				}
				const bool limited = joint.Linear[axis] == ConstraintMotion::Limited;
				const bool acts = slides && axis == 0;
				if (limited && stopped(driveLinear && !acts, lower, upper))
					builder.Limit(row, lower, upper, JOINT_HOLD_LINEAR + axis);
				if (acts)
					builder.Drive(
						row,
						joint.LinearActuator,
						joint.LinearVelocity * delta,
						joint.Target.Position.X,
						limited ? lower : -rows::UNBOUNDED,
						limited ? upper : rows::UNBOUNDED,
						joint.MaxForce,
						JOINT_DRIVE_LINEAR
					);
				else if (driveLinear)
					builder.Spring(
						row,
						rows::Component(joint.Target.Position, axis),
						joint.Stiffness,
						joint.Damping,
						joint.MaxForce,
						JOINT_DRIVE_LINEAR + axis
					);
			}
		}

		const glm::quat target = rows::ShortWay(joint.Target.Rotation());
		for (size_t axis = 0; axis < scene::CONSTRAINT_AXES; axis++) {
			// Measured from where the step began, so an angle passing the half
			// turn does not read as a whole one back.
			const float from = started.Angular[axis];
			const float to = from + rows::Wrapped(ended.Angular[axis] - from);
			Row row{{}, started.Turns[axis], started.Turns[axis], from, to};
			builder.Finish(row);
			const float lower = joint.AngularLower[axis], upper = joint.AngularUpper[axis];
			if (joint.Angular[axis] == ConstraintMotion::Locked) {
				builder.Lock(row, tilted ? tilt.Dot(row.TurnFirst) : row.Started, JOINT_HOLD_ANGULAR + axis);
				continue;
			}
			const bool limited = joint.Angular[axis] == ConstraintMotion::Limited;
			const bool acts = turns && axis == 0;
			if (limited && stopped(driveAngular && !acts, lower, upper))
				builder.Limit(row, lower, upper, JOINT_HOLD_ANGULAR + axis);
			if (acts) {
				// With no stops in the way a servo turns the shorter way round.
				float wanted = rows::Twist(target, axis);
				if (!limited) wanted = from + rows::Wrapped(wanted - from);
				builder.Drive(
					row,
					joint.AngularActuator,
					rows::TurnOf(joint.AngularVelocity, delta),
					wanted,
					limited ? lower : -rows::UNBOUNDED,
					limited ? upper : rows::UNBOUNDED,
					joint.MaxTorque,
					JOINT_DRIVE_ANGULAR
				);
			} else if (driveAngular)
				builder.Spring(
					row,
					rows::Twist(target, axis),
					joint.Stiffness,
					joint.Damping,
					joint.MaxTorque,
					JOINT_DRIVE_ANGULAR + axis
				);
		}
		shape.Working = builder.Working;
		return builder.Blocks();
	}
}
