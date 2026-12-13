#include "Islands.hpp"

#include "Assemblies.hpp"
#include "PipelineInternals.hpp"
#include "RigidSolverState.hpp"
#include "RootScope.hpp"
#include "WorkBudgetInternal.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/Solver.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>

#include <algorithm>
#include <limits>
#include <numeric>

namespace engine::physics {

	namespace islands {
		using core::Vector3;
		using ecs::Entity;

		// Ids a world may spend before the live ones are renumbered.
		constexpr size_t SPARE_GROUPS = 4096;

		// The step length of a set that has woken.
		constexpr float RETIRED = -1.0f;

		bool Before(const ContactManifold &a, const ContactManifold &b) {
			return a.A.Id != b.A.Id ? a.A.Id < b.A.Id : a.B.Id < b.B.Id;
		}

		// Puts a sleeper back in motion where its last solve left off: carrying
		// what that solve took off it, so the impulses it slept with hold it
		// exactly as they did.
		void Resume(ecs::Store &store, AssemblySet &set, const RestingBody &body, float scale) {
			const scene::Motion motion{body.LastChange * -scale, Vector3{}};
			const auto give = [&](Entity part) {
				const scene::RigidBody *rigid = store.Get<scene::RigidBody>(part);
				if (rigid != nullptr && rigid->Kind == scene::BodyKind::Dynamic &&
					store.Has<scene::Simulated>(part) && !store.Has<scene::Motion>(part))
					store.Set(part, motion);
			};
			give(body.Owner);
			for (RigidAssembly &assembly : set.List) {
				if (assembly.Root != body.Owner || !assembly.Movable) continue;
				assembly.Linear = motion.Linear;
				for (uint32_t at = 1; at < assembly.MemberCount; at++)
					give(set.Members[assembly.FirstMember + at].Part);
			}
		}

		// Takes the contacts of `groups`, sorted, out of the store of them. Their
		// impulses join the cache, and with `solving` they join the manifolds of
		// the step under way.
		void Recall(
			PhysicsWorld &world, RigidSolverState &state, const std::vector<uint32_t> &groups, bool solving
		) {
			SleepGroups &sleep = state.Sleep;
			std::vector<ContactImpulse> &cache = PipelineInternals::ImpulseCache(world);
			const size_t cached = cache.size();
			struct Recalled {
				ContactManifold Manifold;
				ContactResponse Response;
			};
			std::vector<Recalled> woken;
			size_t kept = 0;
			uint32_t keptPoints = 0;
			for (size_t at = 0; at < sleep.Contacts.size(); at++) {
				DormantContact contact = sleep.Contacts[at];
				const uint32_t group = sleep.Find(contact.Group);
				if (!std::binary_search(groups.begin(), groups.end(), group)) {
					std::copy_n(
						sleep.Points.begin() + contact.FirstPoint,
						contact.PointCount,
						sleep.Points.begin() + keptPoints
					);
					contact.FirstPoint = keptPoints;
					keptPoints += contact.PointCount;
					sleep.Contacts[kept++] = contact;
					continue;
				}
				// The cache is read as if the last step had written it.
				const float since = sleep.Delta[group];
				const float scale = since > 0.0f && state.LastDelta > 0.0f ? state.LastDelta / since : 1.0f;
				ContactManifold manifold;
				manifold.A = contact.A;
				manifold.B = contact.B;
				manifold.Normal = contact.Normal;
				manifold.PointCount = static_cast<uint8_t>(contact.PointCount);
				for (uint32_t point = 0; point < contact.PointCount; point++) {
					const DormantPoint &held = sleep.Points[contact.FirstPoint + point];
					manifold.Points[point] = held.Point;
					cache.push_back(
						ContactImpulse{
							contact.A,
							contact.B,
							held.Point.Feature,
							held.Normal * scale,
							{held.Tangent[0] * scale, held.Tangent[1] * scale},
							0.0f,
							held.Point.Position
						}
					);
				}
				woken.push_back(Recalled{manifold, contact.Response});
			}
			sleep.Contacts.resize(kept);
			sleep.Points.resize(keptPoints);
			std::stable_sort(cache.begin() + static_cast<std::ptrdiff_t>(cached), cache.end());
			std::inplace_merge(
				cache.begin(), cache.begin() + static_cast<std::ptrdiff_t>(cached), cache.end()
			);
			if (!solving) return;

			// A pair this step already found, a sleeper on a standing lift, keeps
			// what was found.
			std::vector<ContactManifold> &manifolds = PipelineInternals::Manifolds(world);
			std::vector<ContactResponse> &responses = PipelineInternals::SurfaceState(world).Responses;
			responses.resize(manifolds.size());
			std::erase_if(woken, [&manifolds](const Recalled &entry) {
				return std::binary_search(manifolds.begin(), manifolds.end(), entry.Manifold, Before);
			});
			std::stable_sort(woken.begin(), woken.end(), [](const Recalled &a, const Recalled &b) {
				return Before(a.Manifold, b.Manifold);
			});
			// Merged from the back, in place.
			size_t found = manifolds.size(), added = woken.size();
			manifolds.resize(found + added);
			responses.resize(found + added);
			while (added > 0) {
				const size_t to = found + added - 1;
				if (found > 0 && Before(woken[added - 1].Manifold, manifolds[found - 1])) {
					found--;
					manifolds[to] = manifolds[found];
					responses[to] = responses[found];
				} else {
					added--;
					manifolds[to] = woken[added].Manifold;
					responses[to] = woken[added].Response;
				}
			}
		}

		// Lists the touching and the predicted manifolds in pair order again.
		void Reorder(PhysicsWorld &world) {
			const std::vector<ContactManifold> &touching = PipelineInternals::Manifolds(world);
			const std::vector<ContactManifold> &predicted = PipelineInternals::SpeculativeManifolds(world);
			std::vector<SolverManifoldIndex> &order = PipelineInternals::SolverManifoldOrder(world);
			order.clear();
			size_t real = 0, speculative = 0;
			while (real < touching.size() || speculative < predicted.size()) {
				if (real == touching.size() ||
					(speculative < predicted.size() && Before(predicted[speculative], touching[real])))
					order.push_back(SolverManifoldIndex{speculative++, true});
				else
					order.push_back(SolverManifoldIndex{real++, false});
			}
		}

		// Wakes every body of `groups`, sorted, and every one in `alone`, sorted.
		void Wake(
			ecs::Store &store,
			const PhysicsScope &scope,
			const std::vector<uint32_t> &groups,
			std::span<const Entity> alone,
			std::vector<Entity> *roused
		) {
			PhysicsWorld &world = *scope.World;
			RigidSolverState &state = PipelineInternals::Solver(world);
			SleepGroups &sleep = state.Sleep;
			std::vector<RestingBody> &resting = PipelineInternals::Resting(world);
			ChargePhysicsWork(scope, PhysicsWorkStage::Solver, resting.size());
			const float delta = PhysicsStepSeconds(store);
			size_t next = 0;
			for (RestingBody &body : resting) {
				while (next < alone.size() && alone[next].Id < body.Owner.Id)
					next++;
				if (!body.Asleep) continue;
				const uint32_t group = body.Island == 0 ? 0 : sleep.Find(body.Island);
				const bool named = next < alone.size() && alone[next] == body.Owner;
				if (!named && (group == 0 || !std::binary_search(groups.begin(), groups.end(), group)))
					continue;
				const float since = sleep.Delta[group];
				body.Asleep = false;
				body.Island = 0;
				body.RestingSeconds = 0.0f;
				if (!store.Alive(body.Owner)) continue;
				Resume(store, state.Assemblies, body, since > 0.0f ? delta / since : 1.0f);
				if (roused != nullptr) roused->push_back(body.Owner);
			}
			for (const uint32_t group : groups)
				sleep.Delta[group] = RETIRED;
			sleep.Live -= groups.size();
		}
	}

	uint32_t SleepGroups::Open(float delta) {
		const uint32_t id = static_cast<uint32_t>(Merged.size());
		Merged.push_back(id);
		Delta.push_back(delta);
		Live++;
		return id;
	}

	uint32_t SleepGroups::Find(uint32_t group) const {
		while (Merged[group] != group)
			group = Merged[group];
		return group;
	}

	uint32_t SleepGroups::Join(uint32_t first, uint32_t second) {
		first = Find(first);
		second = Find(second);
		if (first == second) return first;
		// The older into the newer, whose step length is the present one.
		const uint32_t newer = std::max(first, second);
		Merged[std::min(first, second)] = newer;
		Live--;
		return newer;
	}

	void SleepGroups::Disturb(uint32_t group) {
		if (group != 0) Waking.push_back(Find(group));
	}

	void RouseIslands(ecs::Store &store, const PhysicsScope &scope) {
		if (scope.World == nullptr) return;
		RigidSolverState &state = PipelineInternals::Solver(*scope.World);
		state.Roused.clear();
		if (state.Sleep.Waking.empty()) return;
		std::vector<uint32_t> groups;
		groups.swap(state.Sleep.Waking);
		for (uint32_t &group : groups)
			group = state.Sleep.Find(group);
		std::sort(groups.begin(), groups.end());
		groups.erase(std::unique(groups.begin(), groups.end()), groups.end());
		// The step that disturbed one may have woken it since.
		std::erase_if(groups, [&state](uint32_t group) {
			return state.Sleep.Delta[group] == islands::RETIRED;
		});
		if (groups.empty()) return;
		islands::Recall(*scope.World, state, groups, false);
		islands::Wake(store, scope, groups, {}, nullptr);
	}

	void WakeIslands(ecs::Store &store, const PhysicsScope &scope, std::span<const ecs::Entity> bodies) {
		RigidSolverState &state = PipelineInternals::Solver(*scope.World);
		std::vector<ecs::Entity> named(bodies.begin(), bodies.end());
		std::sort(named.begin(), named.end(), [](ecs::Entity a, ecs::Entity b) { return a.Id < b.Id; });
		named.erase(std::unique(named.begin(), named.end()), named.end());
		std::vector<uint32_t> groups;
		const std::vector<RestingBody> &resting = PipelineInternals::Resting(*scope.World);
		for (const ecs::Entity body : named) {
			const auto found = std::lower_bound(resting.begin(), resting.end(), RestingBody{body});
			if (found != resting.end() && found->Owner == body && found->Asleep && found->Island != 0)
				groups.push_back(state.Sleep.Find(found->Island));
		}
		std::sort(groups.begin(), groups.end());
		groups.erase(std::unique(groups.begin(), groups.end()), groups.end());
		if (!groups.empty()) {
			ChargePhysicsWork(scope, PhysicsWorkStage::Solver, state.Sleep.Contacts.size());
			islands::Recall(*scope.World, state, groups, true);
			islands::Reorder(*scope.World);
		}
		islands::Wake(store, scope, groups, named, &state.Roused);
	}

	void SettleIslands(
		PhysicsWorld &world,
		RigidSolverState &state,
		std::span<const float> rest,
		std::span<const uint32_t> sleeping,
		float delta,
		std::vector<uint32_t> &groups
	) {
		groups.assign(rest.size(), 0);
		const RigidBlocks &blocks = state.Blocks;
		const std::vector<ContactManifold> &touching = PipelineInternals::Manifolds(world);
		const std::vector<SolverManifoldIndex> &order = PipelineInternals::SolverManifoldOrder(world);
		const std::vector<ContactResponse> &responses = PipelineInternals::SurfaceState(world).Responses;
		for (size_t island = 0; island < rest.size(); island++) {
			if (!(rest[island] >= SLEEP_SETTLE_SECONDS)) continue;
			uint32_t group = state.Sleep.Open(delta);
			const BlockIsland &range = blocks.Islands[island];
			for (uint32_t at = range.FirstContact; at < range.FirstContact + range.ContactCount; at++) {
				const ContactBlock &contact = blocks.Contacts[at];
				const size_t source = state.Solid[contact.Source];
				if (!order.empty() && order[source].Speculative) continue;
				const size_t index = order.empty() ? source : order[source].Index;
				const ContactManifold &manifold = touching[index];
				// It may have come to rest on a set already asleep, which then
				// carries it.
				for (const uint32_t side :
					 {state.ContactEdges[contact.Source].A, state.ContactEdges[contact.Source].B})
					if (sleeping[side] != 0) group = state.Sleep.Join(group, sleeping[side]);
				state.Sleep.Contacts.push_back(
					DormantContact{
						manifold.A,
						manifold.B,
						manifold.Normal,
						static_cast<uint32_t>(state.Sleep.Points.size()),
						contact.Points,
						group,
						responses.size() == touching.size() ? responses[index] : ContactResponse{}
					}
				);
				for (uint32_t point = 0; point < contact.Points; point++)
					state.Sleep.Points.push_back(
						DormantPoint{
							manifold.Points[point],
							contact.NormalImpulse[point],
							{contact.TangentImpulse[0][point], contact.TangentImpulse[1][point]}
						}
					);
			}
			groups[island] = group;
		}
	}

	void CompactIslands(PhysicsWorld &world, RigidSolverState &state) {
		SleepGroups &sleep = state.Sleep;
		if (sleep.Merged.size() < islands::SPARE_GROUPS + 2 * sleep.Live) return;
		std::vector<uint32_t> renamed(sleep.Merged.size(), 0);
		SleepGroups next;
		const auto rename = [&](uint32_t group) {
			const uint32_t stands = sleep.Find(group);
			if (renamed[stands] == 0) renamed[stands] = next.Open(sleep.Delta[stands]);
			return renamed[stands];
		};
		for (RestingBody &body : PipelineInternals::Resting(world))
			if (body.Asleep && body.Island != 0) body.Island = rename(body.Island);
		for (DormantContact &contact : sleep.Contacts)
			contact.Group = rename(contact.Group);
		std::erase_if(sleep.Waking, [&sleep](uint32_t group) {
			return sleep.Delta[sleep.Find(group)] == islands::RETIRED;
		});
		for (uint32_t &group : sleep.Waking)
			group = rename(group);
		sleep.Merged = std::move(next.Merged);
		sleep.Delta = std::move(next.Delta);
		sleep.Live = next.Live;
	}
}
