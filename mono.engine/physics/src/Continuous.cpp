#include "Assemblies.hpp"
#include "ContactResponseInternal.hpp"
#include "ContinuousSegments.hpp"
#include "ConvexQuery.hpp"
#include "Dispatch.hpp"
#include "ObservationInternal.hpp"
#include "PairFilterInternal.hpp"
#include "PipelineInternals.hpp"
#include "RigidSolverState.hpp"
#include "RootScope.hpp"
#include "WorkBudgetInternal.hpp"
#include "WorldResource.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Clock.hpp>
#include <engine/physics/Continuous.hpp>
#include <engine/physics/Integrate.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Shapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/GravityController.hpp>
#include <engine/spatial/HashGrid.hpp>
#include <engine/spatial/Query.hpp>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

namespace engine::physics {

	namespace {
		// The calling thread's id buffer for the continuous pass's index queries,
		// at least `width` long so a query never overflows. The gather, overlap
		// and island walks share it: they run one after another and none of their
		// bodies starts a nested dispatch, so a thread never needs two at once.
		// One buffer instead of three holds worker scratch at 25 MiB rather than
		// 60 MiB with 100,000 bodies on 24 threads (StressPhysics, dev).
		// Not cleared, so only the part a query has written is ever in memory.
		std::span<uint64_t> WorkerFoundScratch(size_t width) {
			static thread_local std::unique_ptr<uint64_t[]> found;
			static thread_local size_t held = 0;
			if (held < width) {
				held = std::bit_ceil(width);
				found = std::make_unique_for_overwrite<uint64_t[]>(held);
			}
			return {found.get(), held};
		}

		// Bodies per gather batch: enough to amortise a dispatch, small enough
		// that a clustered corner of the world spreads over several workers.
		constexpr size_t CONTINUOUS_GATHER_BATCH = 256;
		// Rows per worker for the passes that mark and apply a row. Placing one
		// costs more and takes `BodyRowGrain`.
		constexpr size_t CONTINUOUS_ROW_GRAIN = 1024;
		// A row whose body sits out this tick in the moving window.
		constexpr uint32_t PARKED = std::numeric_limits<uint32_t>::max();
		// A body no joint holds to another.
		constexpr uint32_t FREE = std::numeric_limits<uint32_t>::max();

		// Where `body` is in a step's jointed bodies, or `FREE`.
		uint32_t FindJointed(const std::vector<JointedBody> &jointed, ecs::Entity body) {
			const auto found = std::lower_bound(
				jointed.begin(), jointed.end(), body, [](const JointedBody &entry, ecs::Entity wanted) {
					return entry.Body.Id < wanted.Id;
				}
			);
			return found != jointed.end() && found->Body == body
					   ? static_cast<uint32_t>(found - jointed.begin())
					   : FREE;
		}

		// The smallest half-extent a shape actually has, in its own axes.
		//
		// `ShapeHalfExtent` reads `Collider::Extent` according to the shape kind,
		// which is the one place that table lives - so a sphere reports its
		// radius on all three axes rather than whatever its unused components
		// were left at.
		// For a compound it is its thinnest hull: the wall of a bowl, not the bowl.
		float ThinnestHalfExtent(const scene::Collider &collider, const ShapeInstance &shape) {
			if (shape.Compound != nullptr) {
				float thinnest = std::numeric_limits<float>::max();
				for (const collision::ConvexHull &hull : shape.Compound->Hulls) {
					const core::Vector3 size = hull.Bounds.Size();
					thinnest = std::min({thinnest, size.X, size.Y, size.Z});
				}
				return thinnest * 0.5f;
			}
			const core::Vector3 half = ShapeHalfExtent(collider.Shape, collider.Extent);
			return std::min({half.X, half.Y, half.Z});
		}

		// Whether an event stops its bodies at the end of the step, which is
		// where they already stand: running it writes 1 over 1 and schedules
		// nothing, so it is left out of the islands and heaps. The unit its pop
		// would have cost is still charged, so the work a tick reports and the
		// point a budget runs dry are unchanged.
		bool KeepsWholeStep(const ContinuousImpactEvent &event) {
			return std::clamp(event.Fraction + event.BiteFraction, 0.0f, 1.0f) >= 1.0f;
		}

		// How many steps of this tick ran before the one under way.
		int32_t StepsDone(const ecs::Store &store) {
			const PhysicsClock *clock = PhysicsClockOf(store);
			return clock == nullptr ? 0 : std::max(clock->StepInTick - 1, 0);
		}

		// For how much of the tick the bodies carry its gravity ahead of this step.
		float GravitySecondsAhead(const ecs::Store &store) {
			const float spent = static_cast<float>(StepsDone(store)) * PhysicsStepSeconds(store);
			return std::max(store.Time().Delta - spent, 0.0f);
		}

		// Writes what the continuous islands settled on. A body carries its own
		// pose and velocity; an assembly's members follow its root.
		void Place(ecs::Store &store, const PhysicsScope &scope, const std::vector<PlacedBody> &placed) {
			bool assemblies = false;
			for (const PlacedBody &body : placed) {
				store.GetMutable<scene::Transform>(body.Owner)->Frame = body.Frame;
				*store.GetMutable<scene::Motion>(body.Owner) = scene::Motion{body.Linear, body.Angular};
				assemblies = assemblies || scope.World->RigidAssemblyRoot(body.Owner) != ecs::NULL_ENTITY;
			}
			if (assemblies) PlaceAssemblies(store, scope, false);
		}
	}

	void SweepFastBodies(ecs::Store &store) {
		SweepFastBodies(store, PrimaryScope(store));
	}

	void SweepFastBodies(ecs::Store &store, const PhysicsScope &scope) {
		ChargePhysicsWork(scope, PhysicsWorkStage::Continuous, 0);
		ENGINE_PROFILE_CAT("physics.continuous", core::ProfileCategory::Physics);
		StageRecord observed(store, scope, PhysicsObservationBoundary::Continuous);

		PhysicsWorld *world = scope.World;
		if (world == nullptr) {
			return;
		}

		RefreshPairExclusions(store, scope);
		RefreshContactRules(store, scope);
		const bool rulesPass = PipelineInternals::SurfaceState(*world).Rules.CanPass;
		PipelineInternals::ContinuousStopped(*world).clear();
		PipelineInternals::ContinuousPlaced(*world).clear();
		PipelineInternals::ContinuousContacts(*world).clear();
		const uint64_t tick = store.Time().Tick;
		if (PipelineInternals::PathTurnTick(*world) != tick || StepsDone(store) == 0) {
			PipelineInternals::PathTurnTick(*world) = tick;
			PipelineInternals::PathTurns(*world).clear();
		}
		const float delta = PhysicsStepSeconds(store);
		if (!(delta > 0.0f)) {
			return;
		}

		const scene::ColliderShapes baked(store);
		std::vector<spatial::Proxy> &proxies = PipelineInternals::ContinuousProxies(*world);
		std::vector<ColliderRecord> &records = PipelineInternals::ContinuousRecords(*world);
		std::vector<PlacedCollider> &shapes = PipelineInternals::ContinuousShapes(*world);
		std::vector<float> &fractions = PipelineInternals::ContinuousFractions(*world);
		std::vector<core::Vector3> &stopNormals = PipelineInternals::ContinuousStopNormals(*world);
		std::vector<float> &thresholds = PipelineInternals::ContinuousThresholds(*world);
		std::vector<float> &reaches = PipelineInternals::ContinuousReaches(*world);
		std::vector<float> &angularLinearSpeeds = PipelineInternals::ContinuousAngularLinearSpeeds(*world);
		// A parked body (see `PhysicsWorkBudget::WindowTurn`) did not move this
		// tick, so it has nothing to sweep and is left out; the narrow phase
		// still resolves an active body that reaches it. A character root
		// (`scene::CharacterRoot`) was swept by its own step and is left out
		// too: rewinding it here would undo a move this pass never made.
		// A ViewportFrame root's walk also visits other such roots' rows,
		// which are parked here like a windowed tick's.
		const PhysicsWorkBudget *budget = scope.Budget;
		const bool windowed = budget != nullptr && budget->InProgress && budget->Windowed;
		const bool sharedRows = !scope.Primary;
		const size_t rowCount =
			Scoped(
				store.Query<const scene::Transform, const scene::Motion, const scene::Collider>()
					.With<scene::Simulated>()
					.Without<scene::CharacterRoot>(),
				scope
			)
				.Count();

		// Each row's packed slot, or `PARKED`. Bodies keep row order, so the
		// packed arrays are the ones a serial walk would build. Marking runs on
		// workers, the prefix over it is one cheap serial pass.
		static thread_local std::vector<uint32_t> ownerSlots;
		std::vector<uint32_t> &slots = ownerSlots;
		slots.resize(rowCount);
		if (windowed || sharedRows) {
			Scoped(
				store.Query<const scene::Transform, const scene::Motion, const scene::Collider>()
					.With<scene::Simulated>()
					.Without<scene::CharacterRoot>(),
				scope
			)
				.EachBatchEntitiesParallel(
					[&](size_t first,
						size_t rows,
						const ecs::Entity *entities,
						const scene::Transform *,
						const scene::Motion *,
						const scene::Collider *) {
						for (size_t row = 0; row < rows; row++)
							slots[first + row] = PhysicsBodyParked(budget, entities[row]) ||
														 !InScopeRow(store, entities[row], scope)
													 ? PARKED
													 : 0;
					},
					CONTINUOUS_ROW_GRAIN
				);
		} else {
			std::fill(slots.begin(), slots.end(), 0u);
		}
		size_t bodyCount = 0;
		for (uint32_t &slot : slots) {
			if (slot != PARKED) slot = static_cast<uint32_t>(bodyCount++);
		}
		// The bodies this pass may move come first, and the characters they may meet after.
		const size_t movingCount = bodyCount;
		ChargePhysicsWork(scope, PhysicsWorkStage::Continuous, bodyCount);
		// Exact reserves first: `resize` alone may double the capacity, and the
		// world reports what it retains.
		records.reserve(bodyCount);
		shapes.reserve(bodyCount);
		proxies.resize(bodyCount);
		records.resize(bodyCount);
		shapes.resize(bodyCount);
		fractions.assign(bodyCount, 1.0f);
		stopNormals.assign(bodyCount, core::Vector3{});
		thresholds.resize(bodyCount);
		reaches.resize(bodyCount);
		angularLinearSpeeds.resize(bodyCount);

		{
			ENGINE_PROFILE_CAT("physics.continuous.rows", core::ProfileCategory::Physics);
			if (bodyCount != 0) ENGINE_DELTA("physics.sweeps.gather");
			Scoped(
				store.Query<const scene::Transform, const scene::Motion, const scene::Collider>()
					.With<scene::Simulated>()
					.Without<scene::CharacterRoot>(),
				scope
			)
				.EachBatchEntitiesParallel(
					[&](size_t first,
						size_t rows,
						const ecs::Entity *entities,
						const scene::Transform *transforms,
						const scene::Motion *motions,
						const scene::Collider *colliders) {
						for (size_t row = 0; row < rows; row++) {
							const uint32_t written = slots[first + row];
							if (written == PARKED) continue;
							const scene::Transform &transform = transforms[row];
							const scene::Motion &motion = motions[row];
							const scene::Collider &collider = colliders[row];
							const core::CFrame from =
								Advanced(transform.Frame, -motion.Linear, -motion.Angular, delta);
							const scene::ColliderGeometry geometry = baked.Of(entities[row], collider);
							const collision::ConvexHull *movingHull = geometry.Hull;
							const collision::CompoundHull *movingCompound = geometry.Compound;
							const ShapeInstance moving{
								from, collider.Extent, collider.Shape, movingHull, nullptr, movingCompound
							};
							const core::AABB startBounds = ShapeReach(moving);
							const ShapeInstance ended{
								transform.Frame,
								collider.Extent,
								collider.Shape,
								movingHull,
								nullptr,
								movingCompound,
							};
							const core::AABB endBounds = ShapeReach(ended);
							const core::Vector3 low = startBounds.Minimum - from.Position;
							const core::Vector3 high = startBounds.Maximum - from.Position;
							const float radius = std::max(low.Magnitude(), high.Magnitude());
							const float angularLinearSpeed = motion.Angular.Magnitude() * radius;
							const float angularReach = angularLinearSpeed * delta;
							const core::Vector3 margin{angularReach, angularReach, angularReach};
							const core::AABB envelope = startBounds.Union(endBounds);
							proxies[written] = spatial::Proxy{
								static_cast<uint64_t>(written),
								core::AABB{envelope.Minimum - margin, envelope.Maximum + margin},
								collider.Layer,
							};
							records[written] = ColliderRecord{entities[row], collider.Layer, collider.Mask};
							shapes[written] = PlacedCollider{
								moving,
								collider.Trigger,
								motion.Linear,
								motion.Angular,
								radius,
								collider.TouchDisabled
							};
							thresholds[written] =
								ThinnestHalfExtent(collider, moving) * CONTINUOUS_MOTION_RATIO;
							reaches[written] = (motion.Linear.Magnitude() + angularLinearSpeed) * delta;
							angularLinearSpeeds[written] = angularLinearSpeed;
						}
					},
					BodyRowGrain(rowCount)
				);
		}

		// Per body, the set joints hold it in, as the place of the set's least
		// body.
		const std::vector<JointedBody> &jointed = PipelineInternals::Solver(*world).Jointed;
		static thread_local std::vector<uint32_t> ownerSets;
		std::vector<uint32_t> &sets = ownerSets;
		sets.assign(bodyCount, FREE);
		if (!jointed.empty()) {
			ENGINE_PROFILE_CAT("physics.continuous.sets", core::ProfileCategory::Physics);
			parallel::Jobs::For(bodyCount, BodyRowGrain(bodyCount), [&](size_t begin, size_t end) {
				for (size_t body = begin; body < end; body++) {
					const uint32_t at = FindJointed(jointed, LeadOf(*world, records[body].Owner));
					if (at != FREE) sets[body] = FindJointed(jointed, jointed[at].Set);
				}
			});
		}

		// Empty while every body is `Swept`, and then nothing below looks at it.
		static thread_local std::vector<SweepMode> ownerModes;
		std::vector<SweepMode> &modes = ownerModes;
		ReadSweepModes(store, scope, records, sets, modes);
		const bool chosen = !modes.empty();
		if (std::find(modes.begin(), modes.end(), SweepMode::Continuous) != modes.end()) {
			// What a continuous body may meet includes the characters, which
			// stand where their own step put them.
			Scoped(
				store.Query<const scene::Transform, const scene::Collider>()
					.With<scene::Simulated>()
					.With<scene::CharacterRoot>(),
				scope
			)
				.Each([&](ecs::Entity entity,
						  const scene::Transform &transform,
						  const scene::Collider &collider) {
					if ((windowed || sharedRows) &&
						(PhysicsBodyParked(budget, entity) || !InScopeRow(store, entity, scope)))
						return;
					const scene::ColliderGeometry geometry = baked.Of(entity, collider);
					const ShapeInstance standing{
						transform.Frame,
						collider.Extent,
						collider.Shape,
						geometry.Hull,
						nullptr,
						geometry.Compound,
					};
					const core::AABB bounds = ShapeReach(standing);
					const float radius = std::max(
						(bounds.Minimum - transform.Frame.Position).Magnitude(),
						(bounds.Maximum - transform.Frame.Position).Magnitude()
					);
					proxies.push_back(spatial::Proxy{bodyCount, bounds, collider.Layer});
					records.push_back(ColliderRecord{entity, collider.Layer, collider.Mask});
					shapes.push_back(
						PlacedCollider{standing, collider.Trigger, {}, {}, radius, collider.TouchDisabled}
					);
					thresholds.push_back(ThinnestHalfExtent(collider, standing) * CONTINUOUS_MOTION_RATIO);
					reaches.push_back(0.0f);
					angularLinearSpeeds.push_back(0.0f);
					fractions.push_back(1.0f);
					stopNormals.push_back(core::Vector3{});
					sets.push_back(FREE);
					modes.push_back(SweepMode::Character);
					bodyCount++;
				});
		}

		float widestReach = 0.0f;
		float nextReach = 0.0f;
		float narrowestThreshold = bodyCount == 0 ? 0.0f : thresholds[0];
		bool staticSweep = false;
		for (size_t body = 0; body < bodyCount; body++) {
			if (reaches[body] > widestReach) {
				nextReach = widestReach;
				widestReach = reaches[body];
			} else if (reaches[body] > nextReach) {
				nextReach = reaches[body];
			}
			narrowestThreshold = std::min(narrowestThreshold, thresholds[body]);
			staticSweep = staticSweep || reaches[body] > thresholds[body] ||
						  (chosen && modes[body] == SweepMode::Continuous &&
						   reaches[body] > std::min(thresholds[body], CONTINUOUS_PAIR_REACH));
		}
		const bool dynamicSweep =
			bodyCount > 1 && widestReach + nextReach > std::min(narrowestThreshold, CONTINUOUS_PAIR_REACH);
		const std::vector<ColliderRecord> &staticRecords = PipelineInternals::StaticRecords(*world);
		const std::vector<PlacedCollider> &staticShapes = PipelineInternals::StaticShapes(*world);
		staticSweep = staticSweep && !staticRecords.empty() && staticShapes.size() == staticRecords.size();
		if (!staticSweep && !dynamicSweep) {
			return;
		}

		// A budgeted step charges every query, sweep and pop. The shortcuts
		// below skip work whose answer is known and charge what it would have
		// cost, so they apply either way.
		const bool limited = PhysicsWorkActive(scope);
		spatial::HashGrid &movingIndex = PipelineInternals::ContinuousIndex(*world);
		// A continuous body may turn back or be struck onward, so it is indexed
		// by everything it could reach: its own motion, and twice the fastest
		// body's, which is the most one blow from a heavier body gives.
		for (size_t body = 0; chosen && body < bodyCount; body++) {
			if (modes[body] != SweepMode::Continuous) continue;
			const float margin = reaches[body] + 2.0f * widestReach + CONTINUOUS_PAIR_REACH;
			const core::Vector3 by{margin, margin, margin};
			proxies[body].Bounds =
				core::AABB{proxies[body].Bounds.Minimum - by, proxies[body].Bounds.Maximum + by};
		}
		const scene::WorldGravity pulls = chosen ? scene::WorldGravityOf(store) : scene::WorldGravity{};
		const bool uneven = pulls.Round() || (chosen && store.Query<const scene::OwnGravity>().Count() != 0);
		const float secondsAhead = GravitySecondsAhead(store);
		const SweepTables tables{
			store,
			*world,
			shapes,
			records,
			proxies,
			thresholds,
			modes,
			sets,
			dynamicSweep ? &movingIndex : nullptr,
			delta,
			rulesPass,
			pulls.Flat * secondsAhead,
			pulls.Flat,
			uneven ? &pulls : nullptr,
			secondsAhead,
		};
		if (dynamicSweep) {
			ENGINE_PROFILE_CAT("physics.continuous.index", core::ProfileCategory::Physics);
			RebuildPhysicsGridParallel(scope, movingIndex, proxies, GRID_DISPATCHER);
		}
		// Every proxy of one index, so no query can overflow.
		const size_t candidateWidth = std::max(bodyCount, staticRecords.size());

		std::vector<ContinuousImpactEvent> &events = PipelineInternals::ContinuousEvents(*world);
		events.clear();
		events.reserve(bodyCount);
		static thread_local std::vector<SegmentImpact> ownerImpacts;
		std::vector<SegmentImpact> &impacts = ownerImpacts;
		impacts.clear();
		uint64_t segmentFallbacks = 0;
		uint64_t advanceFallbacks = 0;
		uint64_t resweeps = 0;

		// Search, then apply. Every body's queries and sweeps read only the
		// indexes and the gathered arrays, so batches of bodies run on workers,
		// each writing its own events and counters. Work is drawn from one shared
		// reservoir and charged once afterwards. Batches are merged in body order
		// with static events first, which is the order the serial walk produced,
		// so the event heap and every trajectory are unchanged.
		uint64_t dynamicCandidates = 0;
		uint64_t wholeStepEvents = 0;
		{
			ENGINE_PROFILE_CAT("physics.continuous.gather", core::ProfileCategory::Physics);
			struct GatherBatch {
				std::vector<ContinuousImpactEvent> Static;
				std::vector<ContinuousImpactEvent> Dynamic;
				std::vector<SegmentImpact> Impacts;
				uint64_t Unsolved = 0;
				uint64_t Fallbacks = 0;
				uint64_t Candidates = 0;
				uint64_t WholeStep = 0;
				bool Exhausted = false;
			};
			// Owner-thread scratch. Workers reach it through this reference; naming
			// the thread_local inside a worker would find that worker's own copy.
			static thread_local std::vector<GatherBatch> ownerBatches;
			std::vector<GatherBatch> &batches = ownerBatches;
			const size_t batchCount = (bodyCount + CONTINUOUS_GATHER_BATCH - 1) / CONTINUOUS_GATHER_BATCH;
			if (batches.size() < batchCount) batches.resize(batchCount);

			const PhysicsWorkBudget *status = scope.Budget;
			std::atomic<size_t> reservoir{
				limited ? static_cast<size_t>(status->Limits.WorkPerTick - status->Used) : 0
			};
			const size_t leasedInitial = reservoir.load(std::memory_order_relaxed);
			const auto lease = [](void *context, size_t requested) -> size_t {
				auto &remaining = *static_cast<std::atomic<size_t> *>(context);
				size_t observed = remaining.load(std::memory_order_relaxed);
				while (observed >= requested) {
					if (remaining.compare_exchange_weak(
							observed, observed - requested, std::memory_order_relaxed
						))
						return requested;
				}
				return 0;
			};

			const auto gather = [&](size_t batch, std::span<uint64_t> found) {
				GatherBatch &out = batches[batch];
				out.Static.clear();
				out.Dynamic.clear();
				out.Impacts.clear();
				out.Unsolved = 0;
				out.Fallbacks = 0;
				out.Candidates = 0;
				out.WholeStep = 0;
				out.Exhausted = false;
				spatial::TraversalBudget budget;
				budget.Context = &reservoir;
				budget.Lease = lease;
				const auto charge = [&](uint64_t units) {
					if (!limited) return true;
					if (units > std::numeric_limits<size_t>::max() ||
						!budget.Consume(static_cast<size_t>(units))) {
						out.Exhausted = true;
						return false;
					}
					return true;
				};
				SegmentMeter meter{budget, limited};
				const auto is = [&](size_t body, SweepMode mode) { return chosen && modes[body] == mode; };
				const auto cast = [&](const spatial::HashGrid &index,
									  const core::AABB &box,
									  const core::Vector3 &motion,
									  spatial::LayerMask mask) {
					return limited ? spatial::ShapeCast(index, box, motion, mask, found, budget)
								   : spatial::ShapeCast(index, box, motion, mask, found);
				};
				// Records a hit; false once the reservoir is dry.
				const auto record = [&](std::vector<ContinuousImpactEvent> &events,
										const ConvexSweep &hit,
										size_t first,
										size_t second,
										bool dynamic) {
					out.Fallbacks += hit.ConservativeFallback ? 1 : 0;
					if (!hit.Hit) return true;
					if (!charge(1)) return false;
					out.Unsolved +=
						is(first, SweepMode::Jointed) || (dynamic && is(second, SweepMode::Jointed)) ? 1 : 0;
					const ContinuousImpactEvent event{
						hit.Fraction,
						SweepBite(hit, delta),
						static_cast<uint32_t>(first),
						static_cast<uint32_t>(second),
						dynamic,
						false,
						hit.Normal
					};
					if (KeepsWholeStep(event)) {
						out.WholeStep++;
						return true;
					}
					events.push_back(event);
					return true;
				};

				const size_t begin = batch * CONTINUOUS_GATHER_BATCH;
				const size_t end = std::min(begin + CONTINUOUS_GATHER_BATCH, bodyCount);
				for (size_t first = begin; first < end; first++) {
					const PlacedCollider &moving = shapes[first];
					const bool continuous = is(first, SweepMode::Continuous);
					const ImpactPath path =
						continuous ? WholePath(tables, static_cast<uint32_t>(first)) : ImpactPath{};
					if (continuous && staticSweep) {
						SegmentImpact impact;
						if (!FindStaticImpact(
								tables, static_cast<uint32_t>(first), path, 0.0f, found, meter, impact
							)) {
							out.Exhausted = true;
							return;
						}
						if (impact.Impact.Hit || impact.Stops) out.Impacts.push_back(impact);
					}
					if (staticSweep && !continuous && !is(first, SweepMode::Discrete) &&
						reaches[first] > thresholds[first]) {
						const spatial::QueryResult hits =
							QueryStatic(*world, found, [&](const auto &grid, std::span<uint64_t> into) {
								return limited ? spatial::OverlapBox(
													 grid,
													 proxies[first].Bounds,
													 records[first].Mask,
													 into,
													 budget
												 )
											   : spatial::OverlapBox(
													 grid, proxies[first].Bounds, records[first].Mask, into
												 );
							});
						if (hits.BudgetExhausted) {
							out.Exhausted = true;
							return;
						}
						for (size_t at = 0; at < hits.Written; at++) {
							const size_t fixedIndex = static_cast<size_t>(found[at]);
							const PlacedCollider &fixed = staticShapes[fixedIndex];
							if (fixed.Trigger ||
								!PairMeets(*world, records[first], staticRecords[fixedIndex]) ||
								(rulesPass &&
								 SweepPasses(
									 store, *world, records[first], moving, staticRecords[fixedIndex], fixed
								 ))) {
								continue;
							}
							if (!charge(PhysicsPairWork(moving.Shape, fixed.Shape, reaches[first]))) return;
							const ConvexSweep hit = SweepConvexMotion(
								moving.Shape,
								moving.LinearVelocity,
								moving.AngularVelocity,
								fixed.Shape,
								core::Vector3::Zero,
								core::Vector3::Zero,
								delta
							);
							if (!record(out.Static, hit, first, fixedIndex, false)) return;
						}
					}
					// Only bodies that move query. A still body never needs to: every
					// pair it forms names a moving partner, and that partner's own
					// query reports the pair - which is also what keeps a still lower
					// id covered against a fast higher one, without walking every
					// settled body in the scene to get there.
					if (!dynamicSweep || reaches[first] <= 0.0f) continue;
					const float angularReach = angularLinearSpeeds[first] * delta;
					const core::Vector3 angularMargin{angularReach, angularReach, angularReach};
					const core::AABB startBounds = ShapeReach(moving.Shape);
					const spatial::QueryResult hits = cast(
						movingIndex,
						core::AABB{startBounds.Minimum - angularMargin, startBounds.Maximum + angularMargin},
						moving.LinearVelocity * delta,
						records[first].Mask
					);
					if (hits.BudgetExhausted) {
						out.Exhausted = true;
						return;
					}
					for (size_t at = 0; at < hits.Written; at++) {
						const size_t second = static_cast<size_t>(found[at]);
						if (second == first) continue;
						out.Candidates++;
						// A lower body that moves reports this pair from its own query.
						if (second < first && !(reaches[second] <= 0.0f)) continue;
						if (is(second, SweepMode::Character) && !continuous) continue;
						// What joints hold together never stops itself. The links of a
						// chain all overlap, so this comes before the look-ups below.
						const bool held = sets[first] != FREE || sets[second] != FREE;
						if (held && sets[first] == sets[second]) continue;
						if (moving.Trigger || shapes[second].Trigger ||
							!PairMeets(*world, records[first], records[second]) ||
							(rulesPass &&
							 SweepPasses(
								 store, *world, records[first], moving, records[second], shapes[second]
							 ))) {
							continue;
						}
						// Canonical pair order, so the sweep sees the same argument
						// order whoever reported it.
						const size_t low = first < second ? first : second;
						const size_t high = first < second ? second : first;
						const PlacedCollider &other = shapes[second];
						const float relativeReach =
							((moving.LinearVelocity - other.LinearVelocity).Magnitude() +
							 angularLinearSpeeds[first] + angularLinearSpeeds[second]) *
							delta;
						const float thinnest = std::min(thresholds[first], thresholds[second]);
						if (relativeReach <= (held ? thinnest : std::min(thinnest, CONTINUOUS_PAIR_REACH)))
							continue;
						if (continuous || is(second, SweepMode::Continuous)) {
							SegmentImpact impact;
							if (!FindBodyImpact(
									tables,
									static_cast<uint32_t>(first),
									continuous ? path : WholePath(tables, static_cast<uint32_t>(first)),
									static_cast<uint32_t>(second),
									WholePath(tables, static_cast<uint32_t>(second)),
									0.0f,
									meter,
									impact
								)) {
								out.Exhausted = true;
								return;
							}
							if (impact.Impact.Hit || impact.Stops) out.Impacts.push_back(impact);
							continue;
						}
						if (is(first, SweepMode::Discrete) && is(second, SweepMode::Discrete)) continue;
						if (!charge(PhysicsPairWork(shapes[low].Shape, shapes[high].Shape, relativeReach)))
							return;
						const ConvexSweep hit = SweepConvexMotion(
							shapes[low].Shape,
							shapes[low].LinearVelocity,
							shapes[low].AngularVelocity,
							shapes[high].Shape,
							shapes[high].LinearVelocity,
							shapes[high].AngularVelocity,
							delta
						);
						if (!record(out.Dynamic, hit, low, high, true)) return;
					}
				}
			};
			parallel::Jobs::For(
				batchCount,
				1,
				[&](size_t firstBatch, size_t lastBatch) {
					const std::span<uint64_t> found = WorkerFoundScratch(candidateWidth);
					for (size_t batch = firstBatch; batch < lastBatch; batch++)
						gather(batch, found);
				},
				2
			);

			ChargePhysicsWork(
				scope, PhysicsWorkStage::Continuous, leasedInitial - reservoir.load(std::memory_order_relaxed)
			);
			for (size_t batch = 0; batch < batchCount; batch++) {
				if (batches[batch].Exhausted) FailPhysicsWork(scope, PhysicsWorkStage::Continuous);
			}
			for (size_t batch = 0; batch < batchCount; batch++) {
				events.insert(events.end(), batches[batch].Static.begin(), batches[batch].Static.end());
				advanceFallbacks += batches[batch].Fallbacks;
				dynamicCandidates += batches[batch].Candidates;
				wholeStepEvents += batches[batch].WholeStep;
				segmentFallbacks += batches[batch].Unsolved;
				impacts.insert(impacts.end(), batches[batch].Impacts.begin(), batches[batch].Impacts.end());
			}
			for (size_t batch = 0; batch < batchCount; batch++) {
				events.insert(events.end(), batches[batch].Dynamic.begin(), batches[batch].Dynamic.end());
			}
		}

		const auto beforeEvent = [&](const ContinuousImpactEvent &first,
									 const ContinuousImpactEvent &second) {
			if (first.Fraction != second.Fraction) {
				return first.Fraction < second.Fraction;
			}
			const uint64_t firstA = records[first.First].Owner.Id;
			const uint64_t firstB =
				first.Dynamic ? records[first.Second].Owner.Id : staticRecords[first.Second].Owner.Id;
			const uint64_t secondA = records[second.First].Owner.Id;
			const uint64_t secondB =
				second.Dynamic ? records[second.Second].Owner.Id : staticRecords[second.Second].Owner.Id;
			const auto firstPair = std::pair{std::min(firstA, firstB), std::max(firstA, firstB)};
			const auto secondPair = std::pair{std::min(secondA, secondB), std::max(secondA, secondB)};
			if (firstPair != secondPair) return firstPair < secondPair;
			// A total order, so an island's own heap pops its events in the
			// order one heap over every event would.
			return std::tuple{first.BiteFraction, first.Dynamic, first.Reswept, first.First, first.Second} <
				   std::tuple{
					   second.BiteFraction, second.Dynamic, second.Reswept, second.First, second.Second
				   };
		};
		const auto laterEvent = [&](const ContinuousImpactEvent &first, const ContinuousImpactEvent &second) {
			return beforeEvent(second, first);
		};
		const size_t initialEvents = events.size() + wholeStepEvents;

		// --- islands -----------------------------------------------------------
		//
		// Processing an event only ever reads and writes the fractions of bodies
		// it can reach: its own pair, and through a freeze the moving bodies
		// whose envelopes overlap the frozen one. So bodies are joined when
		// their envelopes overlap and at least one moves, and a still body is
		// joined only when an initial event names it (a resweep only ever pairs
		// with a moving body). Layers are ignored here, which only joins more.
		// Each island then runs its events through its own heap on a worker,
		// in the order one heap over all of them would, because the event order
		// is total.
		//
		// The walk a moving body makes here is also the one a freeze of that
		// body makes, over the same index and bounds. So its moving hits are
		// kept, in walk order, with what the walk charges, and a freeze reads
		// them and charges the walk instead of walking again.
		static thread_local std::vector<uint32_t> ownerParents;
		static thread_local std::vector<uint8_t> ownerNamed;
		static thread_local std::vector<uint32_t> ownerListStart;
		static thread_local std::vector<uint32_t> ownerListCount;
		static thread_local std::vector<uint64_t> ownerWalkCost;
		std::vector<uint32_t> &parents = ownerParents;
		std::vector<uint8_t> &named = ownerNamed;
		std::vector<uint32_t> &listStart = ownerListStart;
		std::vector<uint32_t> &listCount = ownerListCount;
		std::vector<uint64_t> &walkCost = ownerWalkCost;
		// Per batch, each walked body's moving hits, from `listStart` for `listCount`.
		static thread_local std::vector<std::vector<uint32_t>> ownerOverlaps;
		std::vector<std::vector<uint32_t>> &overlaps = ownerOverlaps;
		bool listedNeighbours = false;
		parents.resize(bodyCount);
		for (size_t body = 0; body < bodyCount; body++)
			parents[body] = static_cast<uint32_t>(body);
		// Both may run on any number of workers at once. A parent is never above its
		// body and only ever replaced by a lower one, so whoever reads an old value
		// still climbs to the root.
		const auto rootOf = [&](uint32_t body) {
			const auto at = [&](uint32_t of) { return std::atomic_ref<uint32_t>(parents[of]); };
			for (;;) {
				const uint32_t parent = at(body).load(std::memory_order_relaxed);
				if (parent == body) return body;
				const uint32_t above = at(parent).load(std::memory_order_relaxed);
				if (above != parent) at(body).store(above, std::memory_order_relaxed);
				body = above;
			}
		};
		const auto join = [&](uint32_t first, uint32_t second) {
			for (;;) {
				first = rootOf(first);
				second = rootOf(second);
				if (first == second) return;
				// The lower root wins, so the root of a set is its lowest body
				// whatever order it was joined in.
				if (first > second) std::swap(first, second);
				uint32_t expected = second;
				if (std::atomic_ref<uint32_t>(parents[second])
						.compare_exchange_strong(expected, first, std::memory_order_relaxed))
					return;
			}
		};
		// A continuous body may meet anything in its reach, so it is joined with
		// all of it, and so are the members of one assembly.
		const auto roams = [&](size_t body) { return chosen && modes[body] == SweepMode::Continuous; };
		if (dynamicSweep && !(events.empty() && impacts.empty())) {
			ENGINE_PROFILE_CAT("physics.continuous.islands", core::ProfileCategory::Physics);
			named.assign(bodyCount, 0);
			for (size_t body = 0; chosen && body < bodyCount; body++)
				named[body] = roams(body) ? 1 : 0;
			for (const SegmentImpact &impact : impacts) {
				if (!impact.Dynamic) continue;
				named[impact.First] = 1;
				named[impact.Second] = 1;
				join(impact.First, impact.Second);
			}
			if (chosen) JoinAssemblies(*world, records, join);
			for (const ContinuousImpactEvent &event : events) {
				if (!event.Dynamic) continue;
				named[event.First] = 1;
				named[event.Second] = 1;
				join(event.First, event.Second);
			}
			const size_t overlapBatches = (bodyCount + CONTINUOUS_GATHER_BATCH - 1) / CONTINUOUS_GATHER_BATCH;
			if (overlaps.size() < overlapBatches) overlaps.resize(overlapBatches);
			walkCost.resize(bodyCount);
			listStart.resize(bodyCount);
			listCount.resize(bodyCount);
			parallel::Jobs::For(
				overlapBatches,
				1,
				[&](size_t firstBatch, size_t lastBatch) {
					const std::span<uint64_t> found = WorkerFoundScratch(candidateWidth);
					for (size_t batch = firstBatch; batch < lastBatch; batch++) {
						std::vector<uint32_t> &moving = overlaps[batch];
						moving.clear();
						const size_t begin = batch * CONTINUOUS_GATHER_BATCH;
						const size_t end = std::min(begin + CONTINUOUS_GATHER_BATCH, bodyCount);
						for (size_t body = begin; body < end; body++) {
							if (!(reaches[body] > 0.0f) && !roams(body)) continue;
							// The bounded walk with a budget that cannot run dry
							// finds what the plain one does and counts what it
							// charges. A walk charges the same under any mask.
							spatial::TraversalBudget counted;
							counted.Remaining = std::numeric_limits<size_t>::max();
							const spatial::QueryResult hits = spatial::OverlapBox(
								movingIndex, proxies[body].Bounds, spatial::LayerMask::All(), found, counted
							);
							walkCost[body] = std::numeric_limits<size_t>::max() - counted.Remaining;
							listStart[body] = static_cast<uint32_t>(moving.size());
							for (size_t at = 0; at < hits.Written; at++) {
								const size_t other = static_cast<size_t>(found[at]);
								if (other != body && reaches[other] > 0.0f)
									moving.push_back(static_cast<uint32_t>(other));
								if (other == body || (other < body && reaches[other] > 0.0f)) continue;
								if (reaches[other] > 0.0f || named[other] != 0 || roams(body))
									join(static_cast<uint32_t>(body), static_cast<uint32_t>(other));
							}
							listCount[body] = static_cast<uint32_t>(moving.size()) - listStart[body];
						}
					}
				},
				2
			);
			listedNeighbours = true;
		}

		// Events grouped by island, keeping their gathered order inside each.
		struct Island {
			uint32_t Root = 0;
			std::vector<ContinuousImpactEvent> Events;
			uint64_t Fallbacks = 0;
			uint64_t Resweeps = 0;
			bool Exhausted = false;

			// Whether a continuous body is in it, so `RunSegments` runs it.
			bool Segmented = false;
			std::vector<uint32_t> Members;
			std::vector<SegmentImpact> Impacts;
			SegmentResult Result;
		};
		static thread_local std::vector<Island> ownerIslands;
		static thread_local std::vector<uint32_t> ownerIslandOf;
		std::vector<Island> &islands = ownerIslands;
		std::vector<uint32_t> &islandOf = ownerIslandOf;
		size_t islandCount = 0;
		{
			constexpr uint32_t NO_ISLAND = std::numeric_limits<uint32_t>::max();
			islandOf.assign(bodyCount, NO_ISLAND);
			const auto islandAt = [&](uint32_t body) -> Island & {
				const uint32_t root = rootOf(body);
				if (islandOf[root] == NO_ISLAND) {
					islandOf[root] = static_cast<uint32_t>(islandCount);
					if (islands.size() <= islandCount) islands.emplace_back();
					Island &island = islands[islandCount];
					island.Root = root;
					island.Events.clear();
					island.Segmented = false;
					island.Members.clear();
					island.Impacts.clear();
					island.Result.Clear();
					islandCount++;
				}
				return islands[islandOf[root]];
			};
			for (const ContinuousImpactEvent &event : events)
				islandAt(event.First).Events.push_back(event);
			for (const SegmentImpact &impact : impacts)
				islandAt(impact.First).Impacts.push_back(impact);
			if (chosen) {
				const auto islandOfBody = [&](size_t body) {
					return islandOf[rootOf(static_cast<uint32_t>(body))];
				};
				for (size_t body = 0; body < bodyCount; body++)
					if (roams(body) && islandOfBody(body) != NO_ISLAND)
						islands[islandOfBody(body)].Segmented = true;
				for (size_t body = 0; body < bodyCount; body++) {
					const uint32_t island = islandOfBody(body);
					if (island != NO_ISLAND && islands[island].Segmented)
						islands[island].Members.push_back(static_cast<uint32_t>(body));
				}
			}
		}

		{
			ENGINE_PROFILE_CAT("physics.continuous.events", core::ProfileCategory::Physics);
			const PhysicsWorkBudget *status = scope.Budget;
			std::atomic<size_t> reservoir{
				limited ? static_cast<size_t>(status->Limits.WorkPerTick - status->Used) : 0
			};
			const size_t leasedInitial = reservoir.load(std::memory_order_relaxed);
			const auto lease = [](void *context, size_t requested) -> size_t {
				auto &remaining = *static_cast<std::atomic<size_t> *>(context);
				size_t observed = remaining.load(std::memory_order_relaxed);
				while (observed >= requested) {
					if (remaining.compare_exchange_weak(
							observed, observed - requested, std::memory_order_relaxed
						))
						return requested;
				}
				return 0;
			};

			const auto runIsland = [&](Island &island,
									   std::span<uint64_t> found,
									   spatial::TraversalBudget &budget) {
				island.Fallbacks = 0;
				island.Resweeps = 0;
				island.Exhausted = false;
				std::vector<ContinuousImpactEvent> &heap = island.Events;
				// False once the shared reservoir is dry; the island stops there.
				const auto charge = [&](uint64_t units) {
					if (!limited) return true;
					if (units > std::numeric_limits<size_t>::max() ||
						!budget.Consume(static_cast<size_t>(units))) {
						island.Exhausted = true;
						return false;
					}
					return true;
				};
				const auto scheduleAgainstFrozen = [&](size_t fixedIndex) {
					if (!dynamicSweep || fractions[fixedIndex] >= 1.0f) return true;
					const float start = fractions[fixedIndex];
					const PlacedCollider &fixed = shapes[fixedIndex];
					const ShapeInstance fixedAt{
						Advanced(
							fixed.Shape.Frame, fixed.LinearVelocity, fixed.AngularVelocity, delta * start
						),
						fixed.Shape.Extent,
						fixed.Shape.Shape,
						fixed.Shape.Hull,
						fixed.Shape.Mesh,
						fixed.Shape.Compound,
					};
					// Resweeps one moving body against the frozen one; false once
					// the reservoir is dry.
					const auto resweep = [&](size_t movingIndexValue) {
						// Reach first: only a moving candidate shares this island, so
						// only its fraction may be read here.
						if (movingIndexValue == fixedIndex || !(reaches[movingIndexValue] > 0.0f) ||
							fractions[movingIndexValue] < 1.0f || shapes[movingIndexValue].Trigger ||
							(sets[fixedIndex] != FREE && sets[movingIndexValue] == sets[fixedIndex]) ||
							!PairMeets(*world, records[movingIndexValue], records[fixedIndex]) ||
							(rulesPass && SweepPasses(
											  store,
											  *world,
											  records[movingIndexValue],
											  shapes[movingIndexValue],
											  records[fixedIndex],
											  fixed
										  ))) {
							return true;
						}

						const PlacedCollider &moving = shapes[movingIndexValue];
						const ShapeInstance movingAt{
							Advanced(
								moving.Shape.Frame,
								moving.LinearVelocity,
								moving.AngularVelocity,
								delta * start
							),
							moving.Shape.Extent,
							moving.Shape.Shape,
							moving.Shape.Hull,
							moving.Shape.Mesh,
							moving.Shape.Compound,
						};
						if (limited && !charge(PhysicsPairWork(movingAt, fixedAt, reaches[movingIndexValue])))
							return false;
						const ConvexSweep hit = SweepConvexMotion(
							movingAt,
							moving.LinearVelocity,
							moving.AngularVelocity,
							fixedAt,
							core::Vector3::Zero,
							core::Vector3::Zero,
							delta * (1.0f - start)
						);
						island.Resweeps++;
						island.Fallbacks += hit.ConservativeFallback ? 1 : 0;
						if (!hit.Hit) return true;
						if (!charge(1)) return false;
						const ContinuousImpactEvent event{
							start + hit.Fraction * (1.0f - start),
							SweepBite(hit, delta),
							static_cast<uint32_t>(movingIndexValue),
							static_cast<uint32_t>(fixedIndex),
							true,
							true,
							hit.Normal
						};
						if (KeepsWholeStep(event)) return charge(1);
						heap.push_back(event);
						std::push_heap(heap.begin(), heap.end(), laterEvent);
						return true;
					};

					// A moving body was walked and its hits kept; a still one an
					// event names was not, so it walks.
					if (listedNeighbours && reaches[fixedIndex] > 0.0f) {
						if (!charge(walkCost[fixedIndex])) return false;
						// The walk below filters by the frozen body's mask before
						// anything else; the kept hits carry every layer.
						const spatial::LayerMask mask = records[fixedIndex].Mask;
						const uint32_t *list =
							overlaps[fixedIndex / CONTINUOUS_GATHER_BATCH].data() + listStart[fixedIndex];
						for (uint32_t at = 0; at < listCount[fixedIndex]; at++) {
							const uint32_t movingIndexValue = list[at];
							if (proxies[movingIndexValue].Layers.Overlaps(mask) && !resweep(movingIndexValue))
								return false;
						}
						return true;
					}
					const spatial::QueryResult hits =
						limited ? spatial::OverlapBox(
									  movingIndex,
									  proxies[fixedIndex].Bounds,
									  records[fixedIndex].Mask,
									  found,
									  budget
								  )
								: spatial::OverlapBox(
									  movingIndex, proxies[fixedIndex].Bounds, records[fixedIndex].Mask, found
								  );
					if (hits.BudgetExhausted || budget.Exhausted) {
						island.Exhausted = true;
						return false;
					}
					for (size_t at = 0; at < hits.Written; at++) {
						if (!resweep(static_cast<size_t>(found[at]))) return false;
					}
					return true;
				};

				std::make_heap(heap.begin(), heap.end(), laterEvent);
				while (!heap.empty()) {
					if (!charge(1)) return;
					std::pop_heap(heap.begin(), heap.end(), laterEvent);
					const ContinuousImpactEvent event = heap.back();
					heap.pop_back();

					const size_t first = event.First;
					if (!event.Dynamic) {
						if (fractions[first] >= 1.0f) {
							fractions[first] = std::clamp(event.Fraction + event.BiteFraction, 0.0f, 1.0f);
							stopNormals[first] = event.Normal;
							if (!scheduleAgainstFrozen(first)) return;
						}
						continue;
					}

					const size_t second = event.Second;
					const bool firstMoving = fractions[first] >= 1.0f;
					const bool secondMoving = fractions[second] >= 1.0f;
					if (!firstMoving && !secondMoving) {
						continue;
					}
					if (firstMoving && secondMoving) {
						const float stop = std::clamp(event.Fraction + event.BiteFraction, 0.0f, 1.0f);
						fractions[first] = stop;
						fractions[second] = stop;
						if (!scheduleAgainstFrozen(first) || !scheduleAgainstFrozen(second)) return;
						continue;
					}

					if (!event.Reswept) {
						// A fraction transition always schedules a fresh event against every
						// moving neighbour. This initial event was made from two moving paths
						// and is now stale.
						continue;
					}
					const size_t movingIndexValue = firstMoving ? first : second;
					fractions[movingIndexValue] = std::clamp(event.Fraction + event.BiteFraction, 0.0f, 1.0f);
					if (!scheduleAgainstFrozen(movingIndexValue)) return;
				}
			};
			// The pops of the initial events left out as whole-step ones.
			bool owedExhausted = false;
			if (limited && wholeStepEvents != 0) {
				spatial::TraversalBudget owed;
				owed.Context = &reservoir;
				owed.Lease = lease;
				owedExhausted = wholeStepEvents > std::numeric_limits<size_t>::max() ||
								!owed.Consume(static_cast<size_t>(wholeStepEvents));
				reservoir.fetch_add(owed.Remaining, std::memory_order_relaxed);
			}
			// Which actor of its island each body is part of.
			static thread_local std::vector<uint32_t> ownerActors;
			std::vector<uint32_t> &actorOf = ownerActors;
			if (chosen) actorOf.assign(bodyCount, std::numeric_limits<uint32_t>::max());
			parallel::Jobs::For(islandCount, 1, [&](size_t begin, size_t end) {
				const std::span<uint64_t> found = WorkerFoundScratch(candidateWidth);
				for (size_t index = begin; index < end; index++) {
					spatial::TraversalBudget budget;
					budget.Context = &reservoir;
					budget.Lease = lease;
					if (islands[index].Segmented) {
						Island &island = islands[index];
						SegmentMeter meter{budget, limited};
						island.Fallbacks = 0;
						island.Resweeps = 0;
						RunSegments(
							tables,
							island.Members,
							island.Impacts,
							island.Events,
							actorOf,
							fractions,
							found,
							meter,
							island.Result
						);
						island.Exhausted = meter.Exhausted;
					} else {
						runIsland(islands[index], found, budget);
					}
					// Unspent lease goes back, so the charge below is what was used.
					if (limited) reservoir.fetch_add(budget.Remaining, std::memory_order_relaxed);
				}
			});

			ChargePhysicsWork(
				scope, PhysicsWorkStage::Continuous, leasedInitial - reservoir.load(std::memory_order_relaxed)
			);
			if (owedExhausted) FailPhysicsWork(scope, PhysicsWorkStage::Continuous);
			for (size_t index = 0; index < islandCount; index++) {
				if (islands[index].Exhausted) FailPhysicsWork(scope, PhysicsWorkStage::Continuous);
				advanceFallbacks += islands[index].Fallbacks;
				resweeps += islands[index].Resweeps;
			}
		}
		// What joints hold together stops together, at the first of its impacts.
		// Others were swept past the rest of it as if it had gone on, which the
		// narrow phase makes good.
		if (!jointed.empty()) {
			static thread_local std::vector<float> ownerFirst;
			std::vector<float> &first = ownerFirst;
			first.assign(jointed.size(), 1.0f);
			for (size_t body = 0; body < bodyCount; body++)
				if (sets[body] != FREE) first[sets[body]] = std::min(first[sets[body]], fractions[body]);
			for (size_t body = 0; body < bodyCount; body++) {
				if (sets[body] == FREE || !(reaches[body] > 0.0f)) continue;
				if (fractions[body] != first[sets[body]]) stopNormals[body] = core::Vector3{};
				fractions[body] = first[sets[body]];
			}
		}

		std::vector<PlacedBody> &placed = PipelineInternals::ContinuousPlaced(*world);
		std::vector<SweptContact> &solved = PipelineInternals::ContinuousContacts(*world);
		std::vector<PathTurn> &turns = PipelineInternals::PathTurns(*world);
		const size_t turnsBefore = turns.size();
		uint64_t segments = 0;
		uint64_t clamped = 0;
		for (size_t index = 0; index < islandCount; index++) {
			if (!islands[index].Segmented) continue;
			const SegmentResult &result = islands[index].Result;
			placed.insert(placed.end(), result.Placed.begin(), result.Placed.end());
			solved.insert(solved.end(), result.Contacts.begin(), result.Contacts.end());
			turns.insert(turns.end(), result.Turns.begin(), result.Turns.end());
			segments += result.Segments;
			clamped += result.Clamped;
			segmentFallbacks += result.Fallbacks;
		}

		// Apply. Rows are found again through their packed slot, so each row
		// writes only its own Transform. The pass runs even when nothing was
		// swept: visiting the column mutably escapes it, as the serial walk did,
		// and replication reads that escape.
		static thread_local std::vector<uint32_t> ownerHalted;
		std::vector<uint32_t> &halted = ownerHalted;
		halted.clear();
		for (size_t body = 0; body < bodyCount; body++)
			if (fractions[body] < 1.0f) halted.push_back(static_cast<uint32_t>(body));
		const uint64_t swept = halted.size();
		Scoped(
			store.Query<scene::Transform, const scene::Motion, const scene::Collider>()
				.With<scene::Simulated>()
				.Without<scene::CharacterRoot>(),
			scope
		)
			.EachBatchEntitiesParallel(
				[&](size_t first,
					size_t rows,
					const ecs::Entity *,
					scene::Transform *transforms,
					const scene::Motion *,
					const scene::Collider *) {
					for (size_t row = 0; row < rows; row++) {
						const uint32_t body = slots[first + row];
						if (body == PARKED || fractions[body] >= 1.0f) continue;
						transforms[row].Frame = Advanced(
							shapes[body].Shape.Frame,
							shapes[body].LinearVelocity,
							shapes[body].AngularVelocity,
							delta * fractions[body]
						);
					}
				},
				CONTINUOUS_ROW_GRAIN
			);

		std::vector<StoppedBody> &stopped = PipelineInternals::ContinuousStopped(*world);
		for (const uint32_t body : halted)
			if (body < movingCount)
				stopped.push_back(StoppedBody{records[body].Owner, fractions[body], stopNormals[body]});
		std::sort(stopped.begin(), stopped.end(), [](const StoppedBody &a, const StoppedBody &b) {
			return a.Owner.Id < b.Owner.Id;
		});

		if (!placed.empty()) {
			std::sort(placed.begin(), placed.end(), [](const PlacedBody &a, const PlacedBody &b) {
				return a.Owner.Id < b.Owner.Id;
			});
			MergeSweptContacts(solved);
			Place(store, scope, placed);
		}
		// A stopped body turns too: the solver takes its speed before the tick
		// is over.
		for (const uint32_t body : halted) {
			const PlacedCollider &shape = shapes[body];
			const float moved = delta * fractions[body];
			turns.push_back(
				{records[body].Owner,
				 Advanced(shape.Shape.Frame, shape.LinearVelocity, shape.AngularVelocity, moved).Position,
				 shape.LinearVelocity,
				 moved}
			);
		}
		if (turns.size() > turnsBefore) {
			const float before = static_cast<float>(StepsDone(store)) * delta;
			for (size_t turn = turnsBefore; turn < turns.size(); turn++)
				turns[turn].Seconds += before;
			// Stable, so each body's turns stay in the order they happened.
			std::stable_sort(turns.begin(), turns.end(), [](const PathTurn &a, const PathTurn &b) {
				return a.Owner.Id < b.Owner.Id;
			});
		}

		PipelineInternals::SweptBodyCount(*world) += swept;
		PipelineInternals::SegmentCount(*world) += segments;
		PipelineInternals::SegmentClampCount(*world) += clamped;
		PipelineInternals::SegmentFallbackCount(*world) += segmentFallbacks;
		observed.Set(PhysicsField::AdvanceFallbacks, advanceFallbacks);
		observed.Set(PhysicsField::DynamicCandidates, dynamicCandidates);
		observed.Set(PhysicsField::InitialEvents, initialEvents);
		observed.Set(PhysicsField::Resweeps, resweeps);
		observed.Set(PhysicsField::ImpactSegments, segments);
		observed.Set(PhysicsField::ImpactClamps, clamped);
		observed.Set(PhysicsField::ImpactFallbacks, segmentFallbacks);
		observed.Set(PhysicsField::SweptBodies, swept);
	}
}
