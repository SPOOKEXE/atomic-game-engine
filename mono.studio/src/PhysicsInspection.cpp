#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BreakReport.hpp>
#include <engine/physics/Joints.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>

#include <algorithm>
#include <cmath>
#include <studio/PhysicsInspection.hpp>

namespace studio {
	using engine::ecs::Entity;

	namespace {
		// A force cap that does not hold anything back.
		constexpr float UNBOUNDED_FORCE = 1.0e9f;
	}

	std::vector<ContactRow> InspectContacts(const engine::ecs::Store &store, size_t limit, size_t &total) {
		std::vector<ContactRow> rows;
		total = 0;
		const auto *world = store.Resource<engine::physics::PhysicsWorld>();
		if (world == nullptr) return rows;
		const auto manifolds = world->Manifolds();
		total = manifolds.size();
		rows.reserve(std::min(limit, total));
		for (const engine::physics::ContactManifold &manifold : manifolds) {
			if (rows.size() == limit) break;
			ContactRow row{manifold.A, manifold.B, manifold.Normal, manifold.PointCount};
			row.Trigger = manifold.Trigger;
			for (uint8_t at = 0; at < manifold.PointCount; at++)
				row.Depth = std::max(row.Depth, manifold.Points[at].Penetration);
			rows.push_back(row);
		}
		return rows;
	}

	std::vector<JointRow> InspectJoints(engine::ecs::Store &store) {
		std::vector<JointRow> rows;
		store.Each<const engine::scene::Constraint>([&](Entity owner,
														const engine::scene::Constraint &joint) {
			const engine::physics::JointLoad load = engine::physics::JointLoadOf(store, owner);
			rows.push_back(
				{owner,
				 false,
				 joint.Enabled,
				 load.Active,
				 joint.Broken,
				 load.Force,
				 load.Torque,
				 joint.BreakForce,
				 joint.BreakTorque}
			);
		});
		const auto *world = store.Resource<engine::physics::PhysicsWorld>();
		store.Each<const engine::scene::WeldConstraint>([&](Entity owner,
															const engine::scene::WeldConstraint &weld) {
			JointRow row{owner, true, weld.Enabled};
			row.Active = world != nullptr && weld.Enabled && world->RigidlyConnected(weld.Part0, weld.Part1);
			rows.push_back(row);
		});
		std::sort(rows.begin(), rows.end(), [](const JointRow &a, const JointRow &b) {
			return a.Joint.Id < b.Joint.Id;
		});
		return rows;
	}

	DestructionView InspectDestruction(engine::ecs::Store &store) {
		DestructionView view;
		if (const auto *limits = store.Resource<engine::scene::DestructionLimits>()) view.Limits = *limits;
		if (const auto *state = store.Resource<engine::scene::DestructionState>()) view.State = *state;
		view.DroppedReports = engine::physics::DroppedBreakReports(store);
		view.FallenPieces = store.CountMatching<const engine::scene::FallenPiece>();
		store.Each<const engine::scene::BreakGroup>([&](Entity group, const engine::scene::BreakGroup &) {
			BreakGroupRow row{group};
			store.EachDescendant(group, [&](Entity instance) {
				if (store.Has<engine::scene::WeldConstraint>(instance))
					row.Links++;
				else if (store.Has<engine::scene::FallenPiece>(instance))
					row.Fallen++;
				else if (store.Has<engine::scene::Collider>(instance))
					row.Standing++;
			});
			view.Groups.push_back(row);
		});
		std::sort(view.Groups.begin(), view.Groups.end(), [](const BreakGroupRow &a, const BreakGroupRow &b) {
			return a.Group.Id < b.Group.Id;
		});
		return view;
	}

	std::vector<PhysicsProblem> ValidatePhysics(engine::ecs::Store &store) {
		std::vector<PhysicsProblem> problems;
		const auto add = [&](Entity instance, std::string text) {
			problems.push_back({instance, std::move(text)});
		};

		store.Each<const engine::scene::Constraint>([&](Entity owner,
														const engine::scene::Constraint &joint) {
			Entity first, second;
			if (joint.Attachment0 == engine::ecs::NULL_ENTITY)
				add(owner, "has no Attachment0");
			else if (!engine::scene::JointBodies(store, joint, first, second))
				add(owner, "an attachment is not on a part");
			constexpr const char *AXES[] = {"X", "Y", "Z"};
			for (size_t axis = 0; axis < engine::scene::CONSTRAINT_AXES; axis++) {
				if (joint.Linear[axis] == engine::scene::ConstraintMotion::Limited &&
					!(joint.LinearLower[axis] <= joint.LinearUpper[axis]))
					add(owner,
						std::string("linear limit on ") + AXES[axis] + " has its lower end above the upper");
				if (joint.Angular[axis] == engine::scene::ConstraintMotion::Limited &&
					!(joint.AngularLower[axis] <= joint.AngularUpper[axis]))
					add(owner,
						std::string("angular limit on ") + AXES[axis] + " has its lower end above the upper");
			}
			const auto capped = [](float cap) { return std::isfinite(cap) && cap < UNBOUNDED_FORCE; };
			if (joint.LinearActuator != engine::scene::ConstraintActuator::None && !capped(joint.MaxForce))
				add(owner, "linear actuator has no force cap");
			if (joint.AngularActuator != engine::scene::ConstraintActuator::None && !capped(joint.MaxTorque))
				add(owner, "angular actuator has no torque cap");
		});

		store.Each<const engine::scene::WeldConstraint>([&](Entity owner,
															const engine::scene::WeldConstraint &weld) {
			if (weld.Part0 == engine::ecs::NULL_ENTITY || weld.Part1 == engine::ecs::NULL_ENTITY ||
				!store.Alive(weld.Part0) || !store.Alive(weld.Part1))
				add(owner, "weld is missing a part");
			else if (weld.Part0 == weld.Part1)
				add(owner, "weld joins a part to itself");
		});

		store.Each<const engine::scene::BreakLimits>([&](Entity part,
														 const engine::scene::BreakLimits &limits) {
			if (!std::isfinite(limits.Impulse) || !std::isfinite(limits.Stress) ||
				!std::isfinite(limits.StressSeconds) || limits.Impulse < 0.0f || limits.Stress < 0.0f ||
				limits.StressSeconds < 0.0f)
				add(part, "break limits are negative or not finite");
		});

		const DestructionView destruction = InspectDestruction(store);
		for (const BreakGroupRow &group : destruction.Groups) {
			if (group.Standing + group.Fallen > destruction.Limits.GroupPieces)
				add(group.Group,
					"has " + std::to_string(group.Standing + group.Fallen) + " pieces, over the world's " +
						std::to_string(destruction.Limits.GroupPieces) + "; it will not break");
			if (group.Links > destruction.Limits.GroupLinks)
				add(group.Group,
					"has " + std::to_string(group.Links) + " links, over the world's " +
						std::to_string(destruction.Limits.GroupLinks) + "; it will not break");
		}

		if (engine::scene::CollisionGroupsOf(store).Count() >= 32)
			add(engine::ecs::NULL_ENTITY, "all 32 collision groups are taken");

		std::stable_sort(
			problems.begin(), problems.end(), [](const PhysicsProblem &a, const PhysicsProblem &b) {
				return a.Instance.Id < b.Instance.Id;
			}
		);
		return problems;
	}
}
