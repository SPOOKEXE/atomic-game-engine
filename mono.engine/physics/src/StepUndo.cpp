#include "StepUndo.hpp"

#include "Islands.hpp"
#include "OnWorkers.hpp"
#include "PipelineInternals.hpp"
#include "RigidSolverState.hpp"
#include "RootScope.hpp"
#include "WorkBudgetInternal.hpp"
#include "WorldResource.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/scene/environment/Gravity.hpp>

#include <algorithm>
#include <utility>

namespace engine::physics {
	namespace {
		// Rows a worker copies at a time.
		constexpr size_t START_GRAIN = 4096;

		StepStart &StartOf(const PhysicsScope &scope) {
			return PipelineInternals::Solver(*scope.World).Began;
		}

		size_t MovingRows(ecs::Store &store, const PhysicsScope &scope) {
			return Scoped(store.Query<const scene::Transform, const scene::Motion>(), scope).Count();
		}

		PhysicsRootWorlds *RootsOf(ecs::Store &store) {
			if (!ecs::Components::Find(core::Name{PHYSICS_ROOT_WORLDS_COMPONENT}).IsValid()) return nullptr;
			return store.ResourceMutable<PhysicsRootWorlds>();
		}

		// Takes this tick's weight back from the bodies that were given it. One the
		// step woke was asleep then.
		void TakeBack(ecs::Store &store, const std::vector<uint64_t> &weighed) {
			std::vector<std::pair<ecs::Entity, scene::Motion>> others;
			store.Query<const scene::Motion>().Each([&](ecs::Entity body, const scene::Motion &motion) {
				if (!std::binary_search(weighed.begin(), weighed.end(), body.Id))
					others.emplace_back(body, motion);
			});
			scene::TakeBackWeight(store);
			for (const auto &[body, motion] : others)
				*store.GetMutable<scene::Motion>(body) = motion;
		}
	}

	void OpenStep(ecs::Store &store, const PhysicsScope &scope) {
		if (scope.World == nullptr) return;
		StepStart &start = StartOf(scope);
		start.Open = PhysicsWorkActive(scope);
		if (!start.Open) return;
		ENGINE_PROFILE_CAT("physics.step-start", core::ProfileCategory::Physics);
		start.Targets = PipelineInternals::Solver(*scope.World).Targets;
		start.Bodies.resize(MovingRows(store, scope));
		start.Awake = start.Bodies.size();
		Scoped(store.Query<const scene::Transform, const scene::Motion>(), scope)
			.EachBatchEntitiesParallel(
				[&start](
					size_t first,
					size_t rows,
					const ecs::Entity *bodies,
					const scene::Transform *transforms,
					const scene::Motion *motions
				) {
					for (size_t row = 0; row < rows; row++)
						start.Bodies[first + row] = {bodies[row], motions[row], transforms[row].Frame};
				},
				START_GRAIN
			);
	}

	void NoteWoken(ecs::Store &store, const PhysicsScope &scope) {
		if (scope.World == nullptr) return;
		StepStart &start = StartOf(scope);
		// A step wakes bodies and puts none to sleep before it is published.
		if (!start.Open || MovingRows(store, scope) == start.Bodies.size()) return;
		std::vector<uint64_t> known;
		known.reserve(start.Bodies.size());
		for (const BodyStart &body : start.Bodies)
			known.push_back(body.Body.Id);
		std::sort(known.begin(), known.end());
		Scoped(store.Query<const scene::Transform, const scene::Motion>(), scope)
			.Each([&](ecs::Entity body, const scene::Transform &transform, const scene::Motion &motion) {
				if (!std::binary_search(known.begin(), known.end(), body.Id))
					start.Bodies.push_back({body, motion, transform.Frame});
			});
	}

	void CloseStep(const PhysicsScope &scope) {
		if (scope.World != nullptr) StartOf(scope).Open = false;
	}

	bool UndoStep(ecs::Store &store, const PhysicsScope &scope) {
		if (scope.World == nullptr || !StartOf(scope).Open) return false;
		PhysicsWorld &world = *scope.World;
		RigidSolverState &state = PipelineInternals::Solver(world);
		StepStart &start = state.Began;
		start.Open = false;
		state.Targets = start.Targets;
		for (const BodyStart &body : start.Bodies) {
			if (scene::Transform *transform = store.GetMutable<scene::Transform>(body.Body))
				transform->Frame = body.Frame;
			scene::Motion *motion = store.GetMutable<scene::Motion>(body.Body);
			if (motion == nullptr) continue;
			*motion = body.Motion;
			// The solver lays a set to sleep, and only a published step stops it.
			if (world.Sleeping(body.Body)) (void)world.Wake(body.Body);
		}

		PipelineInternals::Pairs(world).clear();
		PipelineInternals::PairSources(world).clear();
		PipelineInternals::Manifolds(world).clear();
		PipelineInternals::SpeculativeManifolds(world).clear();
		PipelineInternals::SolverManifoldOrder(world).clear();
		PipelineInternals::PersistentManifolds(world).clear();
		PipelineInternals::PersistentCandidates(world).clear();
		PipelineInternals::Events(world).clear();
		PipelineInternals::Bodies(world).clear();
		PipelineInternals::BodyOwners(world).clear();
		PipelineInternals::ManifoldBodies(world).clear();
		PipelineInternals::ContinuousStopped(world).clear();
		PipelineInternals::ContinuousPlaced(world).clear();
		PipelineInternals::ContinuousContacts(world).clear();
		PipelineInternals::PathTurns(world).clear();
		return true;
	}

	void LeaveTick(ecs::Store &store, const char *failure) {
		PhysicsWorkBudget &budget = *PreparedWorkBudgetMutable(store);
		const PhysicsWorkStage stage = budget.ExhaustedStage;
		const PhysicsScope primary = PrimaryScope(store);
		PhysicsRootWorlds *roots = RootsOf(store);

		std::vector<uint64_t> weighed;
		const auto undo = [&](const PhysicsScope &scope) {
			if (!UndoStep(store, scope)) return false;
			const StepStart &start = StartOf(scope);
			for (size_t at = 0; at < start.Awake; at++)
				weighed.push_back(start.Bodies[at].Body.Id);
			return true;
		};
		const bool moved = undo(primary);
		if (roots != nullptr)
			for (auto &[id, root] : roots->Roots) {
				(void)undo(RootScope(ecs::Entity(id), root));
				root.Budget.InProgress = false;
			}
		// A tick with a whole step behind it has used its weight.
		PhysicsClock *clock = PreparedClockMutable(store);
		if (clock == nullptr || clock->StepInTick <= 1) {
			std::sort(weighed.begin(), weighed.end());
			TakeBack(store, weighed);
		}
		if (clock != nullptr) {
			clock->Owed = 0;
			clock->Stepping = false;
		}

		budget.Blocked = false;
		budget.InProgress = false;
		budget.RegionQuota =
			std::max<uint64_t>(1, std::min(budget.RegionQuota, budget.Limits.MovingBodies) / 4);
		const uint64_t wait = std::min(MAXIMUM_RETRY_TICKS, uint64_t{1} << std::min(budget.Failures, 32u));
		budget.RetryTick = store.Time().Tick + wait;
		if (budget.Failures++ == 0)
			ENGINE_ERROR("physics left out tick {} and tries again: {}", store.Time().Tick, failure);

		// Characters ask the index while the world waits, and it holds the undone
		// poses. An index that is itself too large is left as it is.
		if (moved && stage != PhysicsWorkStage::BroadphaseSync && stage != PhysicsWorkStage::Admission) {
			PhysicsWorld &world = *primary.World;
			std::vector<ecs::Entity> disturbed = PipelineInternals::Disturbed(world);
			SyncQueryIndex(store);
			// The solver would have woken what rested on these.
			const std::vector<ecs::Entity> &more = PipelineInternals::Disturbed(world);
			disturbed.insert(disturbed.end(), more.begin(), more.end());
			SleepGroups &sleep = PipelineInternals::Solver(world).Sleep;
			std::vector<ecs::Entity> &released = PipelineInternals::Solver(world).Rest.Released;
			released.insert(released.end(), disturbed.begin(), disturbed.end());
			for (const ecs::Entity part : disturbed)
				sleep.Pairs.Each(part, [&sleep](uint32_t slot) {
					sleep.Disturb(sleep.Contacts[slot].Group);
				});
		}
		ParkEveryBody(store);
	}

	bool PhysicsHeld(const ecs::Store &store) {
		const PhysicsWorkBudget *budget = PhysicsWorkBudgetOf(store);
		const uint64_t tick = store.Time().Tick;
		return budget != nullptr && budget->RetryTick > tick &&
			   budget->RetryTick - tick <= MAXIMUM_RETRY_TICKS;
	}

	void ParkEveryBody(ecs::Store &store) {
		if (!store.HasResource<scene::ParkedMotion>()) store.SetResource(scene::ParkedMotion{});
		auto &parked = *store.ResourceMutable<scene::ParkedMotion>();
		parked.Any = true;
		parked.Active.clear();
		parked.ActiveBits.clear();
	}

	void TickSolved(ecs::Store &store) {
		PhysicsWorkBudget *budget = PreparedWorkBudgetMutable(store);
		if (budget == nullptr || budget->Failures == 0) return;
		ENGINE_INFO("physics runs again at tick {}", store.Time().Tick);
		budget->ExhaustedStage = PhysicsWorkStage::None;
		budget->Failures = 0;
		budget->RetryTick = 0;
	}
}
