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

	namespace {
		// Sorts the bodies of `links` into the sets they connect.
		void ConnectJointed(const std::vector<PairExclusion> &links, std::vector<JointedBody> &out) {
			out.clear();
			for (const PairExclusion &link : links) {
				out.push_back({link.A, link.A});
				out.push_back({link.B, link.B});
			}
			const auto before = [](const JointedBody &a, const JointedBody &b) {
				return a.Body.Id < b.Body.Id;
			};
			std::sort(out.begin(), out.end(), before);
			out.erase(
				std::unique(
					out.begin(),
					out.end(),
					[](const JointedBody &a, const JointedBody &b) { return a.Body == b.Body; }
				),
				out.end()
			);
			const auto find = [&](ecs::Entity body) {
				return std::lower_bound(out.begin(), out.end(), JointedBody{body, {}}, before);
			};
			const auto rootOf = [&](ecs::Entity body) {
				auto at = find(body);
				while (at->Set != at->Body) {
					const auto above = find(at->Set);
					at->Set = above->Set;
					at = above;
				}
				return at;
			};
			for (const PairExclusion &link : links) {
				const auto a = rootOf(link.A), b = rootOf(link.B);
				if (a->Body.Id < b->Body.Id)
					b->Set = a->Body;
				else
					a->Set = b->Body;
			}
			for (JointedBody &body : out)
				body.Set = rootOf(body.Body)->Body;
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
		const std::span<const JointBreak> latest = LatestJointBreaks(store, root);
		return !latest.empty() && latest.front().Tick == store.Time().Tick ? latest
																		   : std::span<const JointBreak>{};
	}

	std::span<const JointBreak> LatestJointBreaks(const ecs::Store &store, ecs::Entity root) {
		const PhysicsWorld *world = WorldOfRoot(store, root);
		if (world == nullptr) return {};
		return PipelineInternals::Solver(*world).Breaks;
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
		std::vector<PairExclusion> links;
		const auto moves = [&](ecs::Entity part) {
			const scene::RigidBody *body = store.Get<scene::RigidBody>(part);
			return body != nullptr && body->Kind == scene::BodyKind::Dynamic &&
				   store.Has<scene::Simulated>(part);
		};
		Scoped(store.Query<const scene::Constraint>(), scope)
			.Each([&](ecs::Entity owner, const scene::Constraint &joint) {
				ecs::Entity part0, part1;
				if (!joint.Enabled || !InScopeRow(store, owner, scope) ||
					!scene::JointBodies(store, joint, part0, part1) || part0 == part1 ||
					part1 == ecs::NULL_ENTITY || !PhysicsJointAdmitted(store, scope, owner))
					return;
				if (joint.DisableCollisions) pairs.push_back(OrderedPair(part0, part1));
				const PairExclusion link =
					OrderedPair(LeadOf(*scope.World, part0), LeadOf(*scope.World, part1));
				if (link.A != link.B && moves(link.A) && moves(link.B)) links.push_back(link);
			});
		ConnectJointed(links, PipelineInternals::Solver(*scope.World).Jointed);
		std::sort(pairs.begin(), pairs.end());
		pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
		std::vector<PairExclusion> &held = PipelineInternals::JointedPairs(*scope.World);
		if (pairs == held) return;
		pairs.swap(held);
		// A pair that may not meet any more is ended and woken where touches are
		// tracked.
		PipelineInternals::RecheckTouching(*scope.World) = true;
		const std::vector<PairExclusion> &now = held, &before = pairs;
		std::vector<ecs::Entity> &released = PipelineInternals::Solver(*scope.World).Rest.Released;
		for (const PairExclusion &pair : now)
			if (!std::binary_search(before.begin(), before.end(), pair)) released.push_back(pair.A);
		for (const PairExclusion &pair : before) {
			if (std::binary_search(now.begin(), now.end(), pair)) continue;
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
