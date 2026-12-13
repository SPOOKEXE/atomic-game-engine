#include "JointsInternal.hpp"
#include "PairFilterInternal.hpp"
#include "PipelineInternals.hpp"
#include "RigidSolverState.hpp"
#include "RootScope.hpp"
#include "WorkBudgetInternal.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/Joints.hpp>
#include <engine/scene/Constraints.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace engine::physics {

	namespace {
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

	std::span<const JointBreak> JointBreaks(const ecs::Store &store, ecs::Entity root) {
		const PhysicsWorld *world = WorldOfRoot(store, root);
		if (world == nullptr) return {};
		const RigidSolverState &state = PipelineInternals::Solver(*world);
		return state.BreakTick == store.Time().Tick ? std::span<const JointBreak>(state.Breaks)
													: std::span<const JointBreak>{};
	}

	JointLoad JointLoadOf(const ecs::Store &store, ecs::Entity constraint) {
		const PhysicsWorld *world = WorldOfBody(store, constraint);
		if (world == nullptr) return {};
		const std::vector<JointRecord> &records = PipelineInternals::Solver(*world).Records;
		const auto found = std::lower_bound(
			records.begin(), records.end(), constraint, [](const JointRecord &record, ecs::Entity wanted) {
				return record.Owner.Id < wanted.Id;
			}
		);
		if (found == records.end() || found->Owner != constraint) return {};
		return JointLoad{true, found->Force, found->Torque};
	}

	void RefreshJointedPairs(ecs::Store &store, const PhysicsScope &scope) {
		if (scope.World == nullptr) return;
		std::vector<PairExclusion> pairs;
		Scoped(store.Query<const scene::Constraint>(), scope)
			.Each([&](ecs::Entity owner, const scene::Constraint &joint) {
				ecs::Entity part0, part1;
				if (!joint.DisableCollisions || !joint.Enabled || !InScopeRow(store, owner, scope) ||
					!scene::JointBodies(store, joint, part0, part1) || part0 == part1 ||
					part1 == ecs::NULL_ENTITY || !PhysicsJointAdmitted(store, scope, owner))
					return;
				pairs.push_back(OrderedPair(part0, part1));
			});
		std::sort(pairs.begin(), pairs.end());
		pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
		std::vector<PairExclusion> &held = PipelineInternals::JointedPairs(*scope.World);
		if (pairs == held) return;
		pairs.swap(held);
		// A pair that may not meet any more is ended and woken where touches are
		// tracked.
		PipelineInternals::RecheckTouching(*scope.World) = true;
		for (const PairExclusion &pair : pairs) {
			if (std::binary_search(held.begin(), held.end(), pair)) continue;
			for (const ecs::Entity part : {pair.A, pair.B})
				if (store.Alive(part) && scope.World->Sleeping(part)) SetSleeping(store, part, false);
		}
	}

	void ApplyJointBreaks(ecs::Store &store, const PhysicsScope &scope) {
		if (scope.World == nullptr) return;
		RigidSolverState &state = PipelineInternals::Solver(*scope.World);
		for (; state.BreaksApplied < state.Breaks.size(); state.BreaksApplied++) {
			const ecs::Entity owner = state.Breaks[state.BreaksApplied].Constraint;
			const scene::Constraint *joint = store.Get<scene::Constraint>(owner);
			if (joint == nullptr) continue;
			scene::Constraint broken = *joint;
			broken.Enabled = false;
			broken.Broken = true;
			store.Set(owner, broken);
		}
	}

	void RegisterJointComponents() {
		ecs::Components::Register<JointState>("physics.JointState", WriteJointStates, ReadJointStates);
	}
}
