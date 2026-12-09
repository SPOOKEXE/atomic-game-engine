#include "Inertia.hpp"
#include "JointsInternal.hpp"
#include "RootScope.hpp"
#include "WorkBudgetInternal.hpp"
#include "WorldResource.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/Joints.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

namespace engine::physics {

	namespace {
		using core::CFrame;
		using core::Vector3;
		using ecs::Entity;
		using ecs::NULL_ENTITY;

		// Velocity iterations per step. A hinge stop under load needs about this
		// many sweeps for the anchor rows to halt the arm with the turn; fewer
		// let the arm drift past the stop for a few steps.
		constexpr int JOINT_ITERATIONS = 20;

		// Fraction of a hard row's position error removed per step. The contact
		// solver's correction uses the same order of magnitude; higher values
		// make a stiff chain ring.
		constexpr float JOINT_BAUMGARTE = 0.2f;

		// Below this anchor distance a rope has no direction to act along.
		constexpr float MINIMUM_ROPE_LENGTH = 1e-5f;

		// Above this `k h^2 / m` an explicit spring overshoots within a step
		// (the bound for symplectic Euler is 4), so it is solved implicitly.
		constexpr float EXPLICIT_SPRING_LIMIT = 1.0f;

		constexpr float UNBOUNDED = std::numeric_limits<float>::infinity();

		// Joint state carries vectors, so the snapshot writes nothing and a
		// loaded world recaptures its world anchors on the next step, as
		// `WeldConstraint` poses do.
		void WriteJointStates(core::ByteWriter &, const void *, size_t) {}

		void ReadJointStates(core::ByteReader &, void *destination, size_t count) {
			auto *states = static_cast<JointState *>(destination);
			for (size_t index = 0; index < count; index++) {
				states[index] = JointState{};
			}
		}

		// One end of a joint, resolved once per step. Index zero of the body
		// list is the immovable world.
		struct JointBody {
			Entity Part;
			Vector3 Centre{};
			std::array<Vector3, 3> Axes{Vector3::XAxis, Vector3::YAxis, Vector3::ZAxis};
			Vector3 InverseInertia{};
			float InverseMass = 0.0f;
			Vector3 Linear{};
			Vector3 Angular{};
			bool Movable = false;
			bool Awake = false;
		};

		// One scalar row: `J v + Bias + Softness * Impulse = 0`, with the
		// accumulated impulse held inside `[Lower, Upper]`.
		struct JointRow {
			size_t First = 0;
			size_t Second = 0;
			Vector3 LinearFirst;
			Vector3 AngularFirst;
			Vector3 LinearSecond;
			Vector3 AngularSecond;
			float EffectiveMass = 0.0f;
			float Bias = 0.0f;
			float Softness = 0.0f;
			float Lower = -UNBOUNDED;
			float Upper = UNBOUNDED;
			float Impulse = 0.0f;
			// Impulse applied once before the sweeps and excluded from the
			// softness term: an explicit spring's push this step.
			float Fixed = 0.0f;
		};

		// Whether `entity` is an instance in the scope's physics root, read
		// from the membership markers rather than an ancestor walk.
		bool InRoot(ecs::Store &store, const PhysicsScope &scope, Entity entity) {
			ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
			return store.Has<ecs::Hierarchy>(entity) && InScope(store, entity, scope);
		}

		// Whether `entity` is an instance some physics root simulates.
		bool Simulated(const ecs::Store &store, Entity entity) {
			return store.Has<ecs::Hierarchy>(entity) && !scene::PhysicsInert(store, entity);
		}

		float JointComponent(const Vector3 &vector, size_t index) {
			return index == 0 ? vector.X : (index == 1 ? vector.Y : vector.Z);
		}

		std::array<Vector3, 3> AxesOf(const CFrame &frame) {
			return {frame.RightVector(), frame.UpVector(), frame.VectorToWorldSpace(Vector3::ZAxis)};
		}

		// The signed angle of a unit quaternion's twist about local axis `index`.
		float TwistAngle(const glm::quat &rotation, size_t index) {
			const float component = index == 0 ? rotation.x : (index == 1 ? rotation.y : rotation.z);
			return 2.0f * std::atan2(component, rotation.w);
		}

		// Builds a row's effective mass from its Jacobian. A row neither end can
		// answer is dropped by leaving its mass at zero.
		void FinishRow(JointRow &row, const std::vector<JointBody> &bodies) {
			const JointBody &first = bodies[row.First];
			const JointBody &second = bodies[row.Second];
			const float stiffness =
				first.InverseMass * row.LinearFirst.MagnitudeSquared() +
				row.AngularFirst.Dot(
					AngularAcceleration(first.Axes, first.InverseInertia, row.AngularFirst)
				) +
				second.InverseMass * row.LinearSecond.MagnitudeSquared() +
				row.AngularSecond.Dot(
					AngularAcceleration(second.Axes, second.InverseInertia, row.AngularSecond)
				);
			const float total = stiffness + row.Softness;
			row.EffectiveMass = total > 0.0f ? 1.0f / total : 0.0f;
		}

		// Everything one joint contributes, as rows appended to `rows`.
		struct JointBuilder {
			std::vector<JointBody> &Bodies;
			std::vector<JointRow> &Rows;
			size_t First;
			size_t Second;
			Vector3 AnchorFirst;
			Vector3 AnchorSecond;
			float StepSeconds;

			// A row along world direction `axis` between the two anchor points.
			JointRow Linear(const Vector3 &axis) const {
				JointRow row;
				row.First = First;
				row.Second = Second;
				row.LinearFirst = -axis;
				row.AngularFirst = -(AnchorSecond - Bodies[First].Centre).Cross(axis);
				row.LinearSecond = axis;
				row.AngularSecond = (AnchorSecond - Bodies[Second].Centre).Cross(axis);
				return row;
			}

			// A row about world direction `axis`.
			JointRow Angular(const Vector3 &axis) const {
				JointRow row;
				row.First = First;
				row.Second = Second;
				row.AngularFirst = -axis;
				row.AngularSecond = axis;
				return row;
			}

			void Push(JointRow row) {
				FinishRow(row, Bodies);
				if (row.EffectiveMass > 0.0f) Rows.push_back(row);
			}

			// Holds `error` at zero.
			void Hard(JointRow row, float error) {
				row.Bias = JOINT_BAUMGARTE / StepSeconds * error;
				Push(row);
			}

			// Keeps `value` inside `[lower, upper]`. A side whose stop is not
			// reached still acts speculatively, so a fast approach stops at the
			// stop rather than one step past it.
			void Limit(const JointRow &row, float value, float lower, float upper, bool useLower) {
				if (useLower) {
					const float error = value - lower;
					JointRow side = row;
					side.Bias = error < 0.0f ? JOINT_BAUMGARTE / StepSeconds * error : error / StepSeconds;
					side.Lower = 0.0f;
					Push(side);
				}
				const float error = value - upper;
				JointRow side = row;
				side.Bias = error > 0.0f ? JOINT_BAUMGARTE / StepSeconds * error : error / StepSeconds;
				side.Upper = 0.0f;
				Push(side);
			}

			// A spring-damper row towards `target`. `maximum` is the most force
			// or torque the row may apply. A spring the step can resolve is
			// explicit, its push fixed from this step's stretch, so it keeps its
			// energy and only `damping` (an implicit soft row) removes any. One
			// too stiff for the step is a soft constraint, which is stable at
			// any stiffness but loses some energy to the step.
			void
			Drive(JointRow row, float value, float target, float stiffness, float damping, float maximum) {
				FinishRow(row, Bodies);
				if (!(row.EffectiveMass > 0.0f)) return;
				const float cap = std::max(maximum, 0.0f) * StepSeconds;
				row.Lower = -cap;
				row.Upper = cap;
				const float error = value - target;
				const float explicitStiffness = stiffness * StepSeconds * StepSeconds / row.EffectiveMass;
				if (explicitStiffness < EXPLICIT_SPRING_LIMIT) {
					row.Fixed = std::clamp(-StepSeconds * stiffness * error, -cap, cap);
					row.Impulse = row.Fixed;
					if (damping > 0.0f) {
						row.Softness = 1.0f / (StepSeconds * damping);
					} else {
						// No damping: the push is all the row does.
						row.Lower = row.Fixed;
						row.Upper = row.Fixed;
					}
					Push(row);
					return;
				}
				const float combined = damping + StepSeconds * stiffness;
				row.Softness = 1.0f / (StepSeconds * combined);
				row.Bias = stiffness / combined * error;
				Push(row);
			}
		};

		size_t BodyIndex(const std::vector<JointBody> &bodies, Entity part) {
			if (part == NULL_ENTITY) return 0;
			const auto found = std::lower_bound(
				bodies.begin() + 1, bodies.end(), part, [](const JointBody &body, Entity wanted) {
					return body.Part.Id < wanted.Id;
				}
			);
			return static_cast<size_t>(found - bodies.begin());
		}

		JointBody LoadBody(ecs::Store &store, Entity part, const PhysicsWorkBudget *budget) {
			JointBody body;
			body.Part = part;
			const CFrame &frame = store.Get<scene::Transform>(part)->Frame;
			body.Centre = frame.Position;
			body.Axes = AxesOf(frame);
			const scene::Motion *motion = store.Get<scene::Motion>(part);
			if (motion != nullptr) {
				body.Linear = motion->Linear;
				body.Angular = motion->Angular;
			}

			const scene::RigidBody *rigid = store.Get<scene::RigidBody>(part);
			const scene::Collider *collider = store.Get<scene::Collider>(part);
			if (!store.Has<scene::Simulated>(part) || rigid == nullptr || collider == nullptr ||
				rigid->Kind != scene::BodyKind::Dynamic || PhysicsBodyParked(budget, part)) {
				// Anchored, kinematic or parked: it moves the joint and is not
				// moved by it, and it counts as awake only while it has motion.
				body.Awake = motion != nullptr;
				return body;
			}
			const float mass = scene::MassOf(*collider, *rigid, store.Get<scene::PhysicsProperties>(part));
			if (!(mass > 0.0f)) {
				body.Awake = motion != nullptr;
				return body;
			}
			body.InverseMass = 1.0f / mass;
			body.InverseInertia = InverseInertiaOf(*collider, mass);
			body.Movable = true;
			body.Awake = motion != nullptr;
			return body;
		}

		// The solve-ready description of one constraint.
		struct ActiveJoint {
			Entity Owner;
			scene::Constraint Joint;
			Entity Part0;
			Entity Part1;
			CFrame Frame0;
			CFrame Frame1;
		};

		// Appends the rows of one joint.
		void BuildRows(
			std::vector<JointBody> &bodies,
			std::vector<JointRow> &rows,
			const ActiveJoint &active,
			float stepSeconds
		) {
			const scene::Constraint &joint = active.Joint;
			JointBuilder builder{
				bodies,
				rows,
				BodyIndex(bodies, active.Part0),
				BodyIndex(bodies, active.Part1),
				active.Frame0.Position,
				active.Frame1.Position,
				stepSeconds
			};
			const std::array<Vector3, 3> axes = AxesOf(active.Frame0);
			const Vector3 separation = active.Frame1.Position - active.Frame0.Position;

			bool linearOpen = false;
			bool rope = true;
			for (size_t axis = 0; axis < scene::CONSTRAINT_AXES; axis++) {
				linearOpen = linearOpen || joint.Linear[axis] != scene::ConstraintMotion::Locked;
				rope = rope && joint.Linear[axis] == scene::ConstraintMotion::Limited;
			}
			const bool driven = joint.Stiffness > 0.0f || joint.Damping > 0.0f;

			// Stiffness and damping drive the linear axes when any is open, and
			// the angular axes only of a joint whose linear axes are all locked:
			// a spring is not also a servo on how its ends are turned.
			const bool driveLinear = driven && linearOpen;
			const bool driveAngular = driven && !linearOpen;

			if (rope) {
				const float length = separation.Magnitude();
				if (length > MINIMUM_ROPE_LENGTH) {
					const Vector3 direction = separation / length;
					const JointRow row = builder.Linear(direction);
					const float lower = joint.LinearLower[0];
					const float upper = joint.LinearUpper[0];
					if (!driveLinear || upper > lower) {
						builder.Limit(row, length, lower, upper, lower > 0.0f);
					}
					if (driveLinear) {
						builder.Drive(
							row,
							length,
							joint.Target.Position.Magnitude(),
							joint.Stiffness,
							joint.Damping,
							joint.MaxForce
						);
					}
				}
			} else {
				for (size_t axis = 0; axis < scene::CONSTRAINT_AXES; axis++) {
					const JointRow row = builder.Linear(axes[axis]);
					const float offset = separation.Dot(axes[axis]);
					const float lower = joint.LinearLower[axis];
					const float upper = joint.LinearUpper[axis];
					switch (joint.Linear[axis]) {
					case scene::ConstraintMotion::Locked:
						builder.Hard(row, offset);
						continue;
					case scene::ConstraintMotion::Limited:
						// A driven axis with equal stops has none: a stop at
						// the target would leave the drive nothing to do.
						if (!driveLinear || upper > lower) builder.Limit(row, offset, lower, upper, true);
						break;
					case scene::ConstraintMotion::Free:
						break;
					}
					if (driveLinear) {
						builder.Drive(
							row,
							offset,
							JointComponent(joint.Target.Position, axis),
							joint.Stiffness,
							joint.Damping,
							joint.MaxForce
						);
					}
				}
			}

			// The rotation of the second frame in the first's, with the short
			// way round chosen so angles stay inside a half turn.
			glm::quat relative = glm::conjugate(active.Frame0.Rotation()) * active.Frame1.Rotation();
			if (relative.w < 0.0f) relative = -relative;
			glm::quat target = joint.Target.Rotation();
			if (target.w < 0.0f) target = -target;

			size_t open = 0;
			size_t openAxis = 0;
			for (size_t axis = 0; axis < scene::CONSTRAINT_AXES; axis++) {
				if (joint.Angular[axis] != scene::ConstraintMotion::Locked) {
					open++;
					openAxis = axis;
				}
			}
			// With one open axis (a hinge), the locked axes are held by keeping
			// the two frames' open axes parallel; reading them off the relative
			// quaternion instead would mix in the hinge's own turn once it is
			// large.
			const Vector3 secondOpen = AxesOf(active.Frame1)[openAxis];
			const Vector3 misalignment = axes[openAxis].Cross(secondOpen);
			for (size_t axis = 0; axis < scene::CONSTRAINT_AXES; axis++) {
				const JointRow row = builder.Angular(axes[axis]);
				const float angle = TwistAngle(relative, axis);
				switch (joint.Angular[axis]) {
				case scene::ConstraintMotion::Locked:
					builder.Hard(row, open == 1 ? misalignment.Dot(axes[axis]) : angle);
					continue;
				case scene::ConstraintMotion::Limited: {
					const float lower = joint.AngularLower[axis];
					const float upper = joint.AngularUpper[axis];
					if (!driveAngular || upper > lower) builder.Limit(row, angle, lower, upper, true);
					break;
				}
				case scene::ConstraintMotion::Free:
					break;
				}
				if (driveAngular) {
					builder.Drive(
						row, angle, TwistAngle(target, axis), joint.Stiffness, joint.Damping, joint.MaxTorque
					);
				}
			}
		}

		void Impart(std::vector<JointBody> &bodies, const JointRow &row, float delta);

		// One sweep of one row: the impulse that meets the row's equation,
		// clamped to its accumulated bounds.
		void ApplyRow(std::vector<JointBody> &bodies, JointRow &row) {
			JointBody &first = bodies[row.First];
			JointBody &second = bodies[row.Second];
			const float velocity = row.LinearFirst.Dot(first.Linear) + row.AngularFirst.Dot(first.Angular) +
								   row.LinearSecond.Dot(second.Linear) +
								   row.AngularSecond.Dot(second.Angular);
			const float wanted =
				-row.EffectiveMass * (velocity + row.Bias + row.Softness * (row.Impulse - row.Fixed));
			const float accumulated = std::clamp(row.Impulse + wanted, row.Lower, row.Upper);
			const float delta = accumulated - row.Impulse;
			row.Impulse = accumulated;
			Impart(bodies, row, delta);
		}

		// Adds `delta` of `row`'s impulse to the movable ends' velocities.
		void Impart(std::vector<JointBody> &bodies, const JointRow &row, float delta) {
			JointBody &first = bodies[row.First];
			JointBody &second = bodies[row.Second];
			if (first.Movable) {
				first.Linear = first.Linear + row.LinearFirst * (first.InverseMass * delta);
				first.Angular =
					first.Angular +
					AngularAcceleration(first.Axes, first.InverseInertia, row.AngularFirst * delta);
			}
			if (second.Movable) {
				second.Linear = second.Linear + row.LinearSecond * (second.InverseMass * delta);
				second.Angular =
					second.Angular +
					AngularAcceleration(second.Axes, second.InverseInertia, row.AngularSecond * delta);
			}
		}

	}

	JointState *PreparedJointStateMutable(ecs::Store &store) {
		static const core::Name name{"physics.JointState"};
		if (!ecs::Components::Find(name).IsValid()) return nullptr;
		if (JointState *state = store.ResourceMutable<JointState>()) return state;
		store.SetResource(JointState{});
		return store.ResourceMutable<JointState>();
	}

	void ReportCrossRootJoint(JointState *state, ecs::Entity joint, const char *kind) {
		if (state != nullptr) {
			auto &reported = state->CrossRootReported;
			const auto at = std::lower_bound(reported.begin(), reported.end(), joint.Id);
			if (at != reported.end() && *at == joint.Id) return;
			reported.insert(at, joint.Id);
		}
		ENGINE_WARN(
			"{} {} joins parts in different physics roots (Workspace and a ViewportFrame with "
			"PhysicsEnabled, or two such frames); it is refused and does nothing",
			kind,
			joint.Id
		);
	}

	void RegisterJointComponents() {
		ecs::Components::Register<JointState>("physics.JointState", WriteJointStates, ReadJointStates);
	}

	void SolveConstraintJoints(ecs::Store &store) {
		SolveConstraintJoints(store, PrimaryScope(store));
	}

	void SolveConstraintJoints(ecs::Store &store, const PhysicsScope &scope) {
		ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 0);
		ENGINE_PROFILE_CAT("physics.joints", core::ProfileCategory::Physics);

		PhysicsWorld *world = scope.World;
		const float stepSeconds = PhysicsStepSeconds(store);
		if (world == nullptr || scope.Joints == nullptr || !(stepSeconds > 0.0f)) {
			return;
		}
		// The primary root solves joints only in a world with a Workspace.
		if (scope.Root == NULL_ENTITY) {
			return;
		}

		JointState &state = *scope.Joints;
		state.AnchorsNext.clear();

		std::vector<ActiveJoint> joints;
		// Only this root's constraints; see `scene/WorldMembership.hpp`.
		Scoped(store.Query<const scene::Constraint>(), scope)
			.Each([&](Entity owner, const scene::Constraint &joint) {
				if (!InScopeRow(store, owner, scope)) return;
				ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
				Entity part0;
				Entity part1;
				if (!joint.Enabled || !PhysicsJointAdmitted(store, scope, owner) ||
					!scene::JointBodies(store, joint, part0, part1) || part0 == part1 ||
					!InRoot(store, scope, owner)) {
					return;
				}
				const bool inRoot =
					InRoot(store, scope, part0) && (part1 == NULL_ENTITY || InRoot(store, scope, part1));
				if (!inRoot) {
					// A part another root simulates: the joint crosses roots.
					if (Simulated(store, part0) && (part1 == NULL_ENTITY || Simulated(store, part1)))
						ReportCrossRootJoint(scope.Joints, owner, "constraint");
					return;
				}
				const scene::Attachment *attachment0 = store.Get<scene::Attachment>(joint.Attachment0);
				const scene::Attachment *attachment1 =
					part1 == NULL_ENTITY ? nullptr : store.Get<scene::Attachment>(joint.Attachment1);
				if (attachment0 == nullptr || (part1 != NULL_ENTITY && attachment1 == nullptr)) {
					return;
				}
				ActiveJoint active{owner, joint, part0, part1, {}, {}};
				active.Frame0 = store.Get<scene::Transform>(part0)->Frame * attachment0->Frame;
				if (part1 != NULL_ENTITY) {
					active.Frame1 = store.Get<scene::Transform>(part1)->Frame * attachment1->Frame;
				}
				joints.push_back(active);
			});
		std::sort(joints.begin(), joints.end(), [](const ActiveJoint &a, const ActiveJoint &b) {
			return a.Owner.Id < b.Owner.Id;
		});

		// World anchors are carried for joints still pinned to the world and
		// captured for new ones, from where `Attachment0` is now.
		for (ActiveJoint &active : joints) {
			if (active.Part1 != NULL_ENTITY) continue;
			const auto found = std::lower_bound(
				state.Anchors.begin(),
				state.Anchors.end(),
				active.Owner,
				[](const JointAnchor &anchor, Entity wanted) { return anchor.Owner.Id < wanted.Id; }
			);
			JointAnchor anchor{active.Owner, active.Joint.Attachment0, active.Frame0};
			if (found != state.Anchors.end() && found->Owner == active.Owner &&
				found->Attachment0 == active.Joint.Attachment0) {
				anchor = *found;
			}
			active.Frame1 = anchor.World;
			state.AnchorsNext.push_back(anchor);
		}
		state.Anchors.swap(state.AnchorsNext);

		std::vector<JointBody> bodies(1);
		for (const ActiveJoint &active : joints) {
			bodies.push_back(JointBody{active.Part0});
			if (active.Part1 != NULL_ENTITY) bodies.push_back(JointBody{active.Part1});
		}
		std::sort(bodies.begin() + 1, bodies.end(), [](const JointBody &a, const JointBody &b) {
			return a.Part.Id < b.Part.Id;
		});
		bodies.erase(
			std::unique(
				bodies.begin() + 1,
				bodies.end(),
				[](const JointBody &a, const JointBody &b) { return a.Part == b.Part; }
			),
			bodies.end()
		);
		const PhysicsWorkBudget *budget = scope.Budget;
		for (size_t index = 1; index < bodies.size(); index++) {
			ChargePhysicsWork(scope, PhysicsWorkStage::Welds, 1);
			bodies[index] = LoadBody(store, bodies[index].Part, budget);
		}

		// A joint whose ends are all at rest stays asleep. One with an awake
		// end wakes the sleeping ones, which is how a pushed door wakes its
		// leaf.
		std::vector<JointRow> rows;
		std::vector<bool> touched(bodies.size(), false);
		for (const ActiveJoint &active : joints) {
			const size_t first = BodyIndex(bodies, active.Part0);
			const size_t second = BodyIndex(bodies, active.Part1);
			if (!bodies[first].Movable && !bodies[second].Movable) continue;
			if (!bodies[first].Awake && !bodies[second].Awake) continue;
			touched[first] = true;
			touched[second] = true;
			BuildRows(bodies, rows, active, stepSeconds);
		}

		for (const JointRow &row : rows) {
			if (row.Fixed != 0.0f) Impart(bodies, row, row.Fixed);
		}
		for (int iteration = 0; iteration < JOINT_ITERATIONS; iteration++) {
			ChargePhysicsWork(scope, PhysicsWorkStage::Welds, rows.size());
			for (JointRow &row : rows) {
				ApplyRow(bodies, row);
			}
		}

		for (size_t index = 1; index < bodies.size(); index++) {
			const JointBody &body = bodies[index];
			if (!touched[index] || !body.Movable) continue;
			if (!body.Awake) world->Wake(body.Part);
			store.Set(body.Part, scene::Motion{body.Linear, body.Angular});
		}
	}
}
