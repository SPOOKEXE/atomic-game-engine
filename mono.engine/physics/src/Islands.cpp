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
			const auto found = std::lower_bound(
				set.List.begin(), set.List.end(), body.Owner, [](const RigidAssembly &entry, Entity root) {
					return entry.Root.Id < root.Id;
				}
			);
			if (found == set.List.end() || found->Root != body.Owner || !found->Movable) return;
			found->Linear = motion.Linear;
			for (uint32_t at = 1; at < found->MemberCount; at++)
				give(set.Members[found->FirstMember + at].Part);
		}

		// Takes the contacts of `groups`, sorted, out of the sets. Their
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
			for (const uint32_t group : groups) {
				// The cache is read as if the last step had written it.
				const float since = sleep.Delta[group];
				const float scale = since > 0.0f && state.LastDelta > 0.0f ? state.LastDelta / since : 1.0f;
				sleep.Release(group, [&](uint32_t slot) {
					const DormantContact &contact = sleep.Contacts[slot];
					ContactManifold manifold;
					manifold.A = sleep.Pairs.A(slot);
					manifold.B = sleep.Pairs.B(slot);
					manifold.Normal = contact.Normal;
					manifold.PointCount = static_cast<uint8_t>(contact.PointCount);
					for (uint32_t point = 0; point < contact.PointCount; point++) {
						const DormantPoint &held = sleep.Points[contact.FirstPoint + point];
						manifold.Points[point] = held.Point;
						cache.push_back(
							ContactImpulse{
								manifold.A,
								manifold.B,
								held.Point.Feature,
								held.Normal * scale,
								{held.Tangent[0] * scale, held.Tangent[1] * scale},
								0.0f,
								held.Point.Position
							}
						);
					}
					if (solving) woken.push_back(Recalled{manifold, contact.Response});
				});
			}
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

		// Puts a list at the end of another through the links `next` gives.
		template <class Next>
		void Append(SleepGroups::List &list, Next &&next, const SleepGroups::List &added) {
			if (added.First == SleepGroups::NONE) return;
			if (list.First == SleepGroups::NONE)
				list.First = added.First;
			else
				next(list.Last) = added.First;
			list.Last = added.Last;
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
			std::vector<RestingBody> waking;
			for (const uint32_t group : groups)
				sleep.LiftAll(group, waking);
			for (const Entity body : alone) {
				const RestingBody *row = sleep.Sleeper(body);
				if (row == nullptr) continue;
				waking.push_back(*row);
				sleep.Lift(body);
			}
			std::sort(waking.begin(), waking.end());
			// The rows of two sets end up among each other, and each body's step
			// length is its set's.
			const float delta = PhysicsStepSeconds(store);
			std::erase_if(waking, [&store](const RestingBody &body) { return !store.Alive(body.Owner); });
			for (RestingBody &body : waking) {
				const float since = sleep.Delta[sleep.Find(body.Island)];
				body.Asleep = false;
				body.Island = 0;
				body.RestingSeconds = 0.0f;
				Resume(store, state.Assemblies, body, since > 0.0f ? delta / since : 1.0f);
				if (roused != nullptr) roused->push_back(body.Owner);
			}
			std::vector<RestingBody> &resting = PipelineInternals::Resting(world);
			const auto held = static_cast<std::ptrdiff_t>(resting.size());
			resting.insert(resting.end(), waking.begin(), waking.end());
			std::inplace_merge(resting.begin(), resting.begin() + held, resting.end());
			for (const uint32_t group : groups)
				sleep.Delta[group] = RETIRED;
			sleep.Live -= groups.size();
		}
	}

	uint32_t SleepGroups::Open(float delta) {
		const uint32_t id = static_cast<uint32_t>(Merged.size());
		Merged.push_back(id);
		Delta.push_back(delta);
		BodiesOf.emplace_back();
		ContactsOf.emplace_back();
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
		const uint32_t newer = std::max(first, second), older = std::min(first, second);
		Merged[older] = newer;
		islands::Append(
			BodiesOf[newer], [this](uint32_t slot) -> uint32_t & { return NextBody[slot]; }, BodiesOf[older]
		);
		islands::Append(
			ContactsOf[newer],
			[this](uint32_t slot) -> uint32_t & { return Contacts[slot].Next; },
			ContactsOf[older]
		);
		BodiesOf[older] = ContactsOf[older] = List{};
		Live--;
		return newer;
	}

	void SleepGroups::Disturb(uint32_t group) {
		if (group != 0) Waking.push_back(Find(group));
	}

	const RestingBody *SleepGroups::Sleeper(ecs::Entity body) const {
		const uint32_t slot = Slots.Find(body.Id);
		return slot == NONE ? nullptr : &Bodies[slot];
	}

	void SleepGroups::Lay(const RestingBody &body) {
		uint32_t slot = static_cast<uint32_t>(Bodies.size());
		if (VacantBodies.empty()) {
			Bodies.emplace_back();
			NextBody.push_back(NONE);
		} else {
			slot = VacantBodies.back();
			VacantBodies.pop_back();
		}
		Bodies[slot] = body;
		Bodies[slot].Asleep = true;
		Bodies[slot].Island = Find(body.Island);
		NextBody[slot] = NONE;
		Slots.Set(body.Owner.Id, slot);
		if (body.Island != 0)
			islands::Append(
				BodiesOf[Bodies[slot].Island],
				[this](uint32_t at) -> uint32_t & { return NextBody[at]; },
				List{slot, slot}
			);
	}

	bool SleepGroups::Lift(ecs::Entity body) {
		const uint32_t slot = Slots.Find(body.Id);
		if (slot == NONE) return false;
		Slots.Erase(body.Id);
		// One with a set is still in its list.
		if (Bodies[slot].Island == 0) VacantBodies.push_back(slot);
		Bodies[slot] = RestingBody{};
		return true;
	}

	void SleepGroups::LiftAll(uint32_t group, std::vector<RestingBody> &bodies) {
		for (uint32_t slot = BodiesOf[group].First; slot != NONE; slot = NextBody[slot]) {
			if (Bodies[slot].Owner != ecs::NULL_ENTITY) {
				bodies.push_back(Bodies[slot]);
				Slots.Erase(Bodies[slot].Owner.Id);
				Bodies[slot] = RestingBody{};
			}
			VacantBodies.push_back(slot);
		}
		BodiesOf[group] = List{};
	}

	std::span<DormantPoint> SleepGroups::Keep(
		uint32_t group, const ContactManifold &manifold, uint32_t points, const ContactResponse &response
	) {
		uint32_t first = static_cast<uint32_t>(Points.size());
		if (points != 0 && !VacantPoints[points].empty()) {
			first = VacantPoints[points].back();
			VacantPoints[points].pop_back();
		} else {
			Points.resize(Points.size() + points);
		}
		const uint32_t slot = Pairs.Add(manifold.A, manifold.B);
		if (slot >= Contacts.size()) Contacts.resize(slot + size_t{1});
		Contacts[slot] = DormantContact{manifold.Normal, first, points, group, NONE, response};
		islands::Append(
			ContactsOf[group],
			[this](uint32_t at) -> uint32_t & { return Contacts[at].Next; },
			List{slot, slot}
		);
		return {Points.data() + first, points};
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
		for (const ecs::Entity body : named) {
			const RestingBody *row = state.Sleep.Sleeper(body);
			if (row != nullptr && row->Island != 0) groups.push_back(state.Sleep.Find(row->Island));
		}
		std::sort(groups.begin(), groups.end());
		groups.erase(std::unique(groups.begin(), groups.end()), groups.end());
		if (!groups.empty()) {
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
				const std::span<DormantPoint> kept = state.Sleep.Keep(
					group,
					manifold,
					static_cast<uint32_t>(contact.Points),
					responses.size() == touching.size() ? responses[index] : ContactResponse{}
				);
				for (uint32_t point = 0; point < contact.Points; point++)
					kept[point] = DormantPoint{
						manifold.Points[point],
						contact.NormalImpulse[point],
						{contact.TangentImpulse[0][point], contact.TangentImpulse[1][point]}
					};
			}
			groups[island] = group;
		}
	}

	void SettlePartsOfIslands(
		PhysicsWorld &world,
		RigidSolverState &state,
		std::span<const float> rest,
		std::span<const float> islands,
		std::span<const uint32_t> sleeping,
		float delta,
		std::vector<uint32_t> &groups
	) {
		groups.assign(rest.size(), 0);
		const RigidBlocks &blocks = state.Blocks;
		const BlockOrder &order = state.Order;
		const uint32_t movable = order.MovableSlots;
		const std::vector<SolverBody> &bodies = PipelineInternals::Bodies(world);
		const std::vector<ContactManifold> &touching = PipelineInternals::Manifolds(world);
		const std::vector<SolverManifoldIndex> &solved = PipelineInternals::SolverManifoldOrder(world);
		const std::vector<ContactResponse> &responses = PipelineInternals::SurfaceState(world).Responses;
		std::vector<uint32_t> &root = state.PartRoot;
		std::vector<uint8_t> &edge = state.PartEdge;
		root.resize(movable);
		edge.resize(movable);
		const auto rested = [&](uint32_t slot) {
			return slot < movable && rest[order.Body[slot]] >= SLEEP_SETTLE_SECONDS;
		};
		// A rested body touching a mover stays awake as the part's edge: a mover
		// touching a sleeper wakes its whole set, so a part that bordered the
		// moving bodies would be woken the step after it lay down.
		const auto still = [&](uint32_t slot) { return rested(slot) && edge[slot] == 0; };
		const auto find = [&root](uint32_t slot) {
			while (root[slot] != slot) {
				root[slot] = root[root[slot]];
				slot = root[slot];
			}
			return slot;
		};
		for (size_t island = 0; island < islands.size(); island++) {
			// A whole island at rest is `SettleIslands`'. Joints keep their
			// bodies solved together.
			if (islands[island] >= SLEEP_SETTLE_SECONDS) continue;
			const BlockIsland &range = blocks.Islands[island];
			if (range.JointCount != 0 || range.ClusterWaveCount != 0) continue;
			const uint32_t first = range.FirstBody, last = range.FirstBody + range.BodyCount;
			bool any = false;
			for (uint32_t slot = first; slot < last; slot++) {
				root[slot] = slot;
				edge[slot] = 0;
				any = any || rested(slot);
			}
			if (!any) continue;
			const uint32_t contactsEnd = range.FirstContact + range.ContactCount;
			for (uint32_t at = range.FirstContact; at < contactsEnd; at++) {
				const ContactBlock &contact = blocks.Contacts[at];
				const bool a = rested(contact.A), b = rested(contact.B);
				if (a && !b && contact.B < movable) edge[contact.A] = 1;
				if (b && !a && contact.A < movable) edge[contact.B] = 1;
			}
			for (uint32_t at = range.FirstContact; at < contactsEnd; at++) {
				const ContactBlock &contact = blocks.Contacts[at];
				if (!still(contact.A) || !still(contact.B)) continue;
				const uint32_t a = find(contact.A), b = find(contact.B);
				if (a != b) root[std::max(a, b)] = std::min(a, b);
			}
			// Each part's set, kept at its lowest slot.
			const auto groupOf = [&](uint32_t slot) -> uint32_t & {
				return state.PartGroup[order.Body[find(slot)]];
			};
			state.PartGroup.resize(rest.size());
			for (uint32_t slot = first; slot < last; slot++)
				if (still(slot)) state.PartGroup[order.Body[slot]] = 0;
			for (uint32_t slot = first; slot < last; slot++)
				if (still(slot) && find(slot) == slot) groupOf(slot) = state.Sleep.Open(delta);
			for (uint32_t at = range.FirstContact; at < contactsEnd; at++) {
				const ContactBlock &contact = blocks.Contacts[at];
				const bool a = still(contact.A), b = still(contact.B);
				// Two still bodies are one part; a still one and one that cannot
				// move keep the contact with the part; a still one and an edge
				// leave it to the edge, which wakes the part by moving.
				if (a != b && contact.A < movable && contact.B < movable) {
					const uint32_t sleeper = a ? contact.A : contact.B, neighbour = a ? contact.B : contact.A;
					state.PartWatches.push_back(
						PartWatch{bodies[order.Body[sleeper]].Owner, bodies[order.Body[neighbour]].Owner}
					);
				}
				if (!(a && b) && !(a && contact.B >= movable) && !(b && contact.A >= movable)) continue;
				const size_t source = state.Solid[contact.Source];
				if (!solved.empty() && solved[source].Speculative) continue;
				const size_t index = solved.empty() ? source : solved[source].Index;
				const ContactManifold &manifold = touching[index];
				uint32_t &group = groupOf(a ? contact.A : contact.B);
				for (const uint32_t side :
					 {state.ContactEdges[contact.Source].A, state.ContactEdges[contact.Source].B})
					if (sleeping[side] != 0) group = state.Sleep.Join(group, sleeping[side]);
				const std::span<DormantPoint> kept = state.Sleep.Keep(
					group,
					manifold,
					static_cast<uint32_t>(contact.Points),
					responses.size() == touching.size() ? responses[index] : ContactResponse{}
				);
				for (uint32_t point = 0; point < contact.Points; point++)
					kept[point] = DormantPoint{
						manifold.Points[point],
						contact.NormalImpulse[point],
						{contact.TangentImpulse[0][point], contact.TangentImpulse[1][point]}
					};
			}
			for (uint32_t slot = first; slot < last; slot++)
				if (still(slot)) groups[order.Body[slot]] = groupOf(slot);
		}
	}

	void CompactIslands(RigidSolverState &state) {
		SleepGroups &sleep = state.Sleep;
		if (sleep.Merged.size() < islands::SPARE_GROUPS + 2 * sleep.Live) return;
		std::erase_if(sleep.Waking, [&sleep](uint32_t group) {
			return sleep.Delta[sleep.Find(group)] == islands::RETIRED;
		});
		for (uint32_t &group : sleep.Waking)
			group = sleep.Find(group);
		// In id order, so the newer of two stays the newer.
		std::vector<uint32_t> renamed(sleep.Merged.size(), 0);
		uint32_t next = 1;
		for (uint32_t group = 1; group < sleep.Merged.size(); group++) {
			if (sleep.Merged[group] != group || sleep.Delta[group] == islands::RETIRED) continue;
			renamed[group] = next;
			sleep.Merged[next] = next;
			sleep.Delta[next] = sleep.Delta[group];
			sleep.BodiesOf[next] = sleep.BodiesOf[group];
			sleep.ContactsOf[next] = sleep.ContactsOf[group];
			for (uint32_t slot = sleep.BodiesOf[next].First; slot != SleepGroups::NONE;
				 slot = sleep.NextBody[slot])
				sleep.Bodies[slot].Island = next;
			for (uint32_t slot = sleep.ContactsOf[next].First; slot != SleepGroups::NONE;
				 slot = sleep.Contacts[slot].Next)
				sleep.Contacts[slot].Group = next;
			next++;
		}
		sleep.Merged.resize(next);
		sleep.Delta.resize(next);
		sleep.BodiesOf.resize(next);
		sleep.ContactsOf.resize(next);
		for (uint32_t &group : sleep.Waking)
			group = renamed[group];
		sleep.Live = next - 1;
	}

	void SweepSleepers(const ecs::Store &store, RigidSolverState &state) {
		SleepGroups &sleep = state.Sleep;
		if (sleep.Slots.Size() == 0) return;
		for (const RestingBody &body : sleep.Bodies) {
			const ecs::Entity owner = body.Owner;
			if (owner == ecs::NULL_ENTITY || store.Alive(owner)) continue;
			sleep.Disturb(body.Island);
			sleep.Lift(owner);
		}
	}
}
