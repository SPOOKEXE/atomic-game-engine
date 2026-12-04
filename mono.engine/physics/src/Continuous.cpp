#include "ConvexQuery.hpp"
#include "PipelineInternals.hpp"
#include "WorkBudgetInternal.hpp"
#include "WorldResource.hpp"

#include <engine/core/Metrics.hpp>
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
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/spatial/HashGrid.hpp>
#include <engine/spatial/Query.hpp>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace engine::physics {

	namespace {
		void DispatchGridRanges(
			void *, size_t count, spatial::HashGrid::RangeDispatcher::Body body, void *bodyContext
		) {
			parallel::Jobs::For(
				count, 1, [body, bodyContext](size_t begin, size_t end) { body(bodyContext, begin, end); }, 1
			);
		}

		const spatial::HashGrid::RangeDispatcher GRID_DISPATCHER{nullptr, &DispatchGridRanges};

		// Bodies per gather batch: enough to amortise a dispatch, small enough
		// that a clustered corner of the world spreads over several workers.
		constexpr size_t CONTINUOUS_GATHER_BATCH = 256;
		// Rows per worker for the per-row gather and apply passes.
		constexpr size_t CONTINUOUS_ROW_GRAIN = 1024;
		// A row whose body sits out this tick in the moving window.
		constexpr uint32_t PARKED = std::numeric_limits<uint32_t>::max();

		// The smallest half-extent a shape actually has, in its own axes.
		//
		// `ShapeHalfExtent` reads `Collider::Extent` according to the shape kind,
		// which is the one place that table lives - so a sphere reports its
		// radius on all three axes rather than whatever its unused components
		// were left at.
		float ThinnestHalfExtent(const scene::Collider &collider) {
			const core::Vector3 half = ShapeHalfExtent(collider.Shape, collider.Extent);
			return std::min({half.X, half.Y, half.Z});
		}

		// How much of the rest of the step a body keeps after `hit`: the bite
		// into a surface it reaches, or the depth allowed into one it already
		// touches, as a fraction of the closing motion.
		float BiteFraction(const ConvexSweep &hit, float delta) {
			if (hit.ConservativeFallback) return 0.0f;
			const float allowed = hit.StartedOverlapping ? CONTINUOUS_TOUCHING_DEPTH : CONTINUOUS_BITE;
			return allowed / std::max(hit.ClosingSpeed * delta, allowed);
		}
	}

	void SweepFastBodies(ecs::Store &store) {
		ChargePhysicsWork(store, PhysicsWorkStage::Continuous, 0);
		ENGINE_PROFILE_CAT("physics.continuous", core::ProfileCategory::Physics);

		PhysicsWorld *world = PreparedWorldMutable(store);
		if (world == nullptr) {
			return;
		}

		const auto sweep = [&](const ShapeInstance &first,
							   const core::Vector3 &firstLinear,
							   const core::Vector3 &firstAngular,
							   const ShapeInstance &second,
							   const core::Vector3 &secondLinear,
							   const core::Vector3 &secondAngular,
							   float seconds) {
			ChargePhysicsPairWork(store, PhysicsWorkStage::Continuous, first, second);
			return SweepConvexMotion(
				first, firstLinear, firstAngular, second, secondLinear, secondAngular, seconds
			);
		};
		const float delta = PhysicsStepSeconds(store);
		if (!(delta > 0.0f)) {
			return;
		}

		const scene::CollisionShapes *baked = scene::CollisionShapesOf(store);
		std::vector<spatial::Proxy> &proxies = PipelineInternals::ContinuousProxies(*world);
		std::vector<ColliderRecord> &records = PipelineInternals::ContinuousRecords(*world);
		std::vector<PlacedCollider> &shapes = PipelineInternals::ContinuousShapes(*world);
		std::vector<float> &fractions = PipelineInternals::ContinuousFractions(*world);
		std::vector<float> &thresholds = PipelineInternals::ContinuousThresholds(*world);
		std::vector<float> &reaches = PipelineInternals::ContinuousReaches(*world);
		std::vector<float> &angularLinearSpeeds = PipelineInternals::ContinuousAngularLinearSpeeds(*world);
		// A parked body (see `PhysicsWorkBudget::WindowTurn`) did not move this
		// tick, so it has nothing to sweep and is left out; the narrow phase
		// still resolves an active body that reaches it.
		const PhysicsWorkBudget *budget = PhysicsWorkBudgetOf(store);
		const bool windowed = budget != nullptr && budget->InProgress && budget->Windowed;
		const size_t rowCount =
			store.Query<const scene::Transform, const scene::Motion, const scene::Collider>()
				.With<scene::Simulated>()
				.Without<scene::OutsideWorld>()
				.Count();

		// Each row's packed slot, or `PARKED`. Bodies keep row order, so the
		// packed arrays are the ones a serial walk would build. Marking runs on
		// workers, the prefix over it is one cheap serial pass.
		static thread_local std::vector<uint32_t> ownerSlots;
		std::vector<uint32_t> &slots = ownerSlots;
		slots.resize(rowCount);
		if (windowed) {
			store.Query<const scene::Transform, const scene::Motion, const scene::Collider>()
				.With<scene::Simulated>()
				.Without<scene::OutsideWorld>()
				.EachBatchEntitiesParallel(
					[&](size_t first,
						size_t rows,
						const ecs::Entity *entities,
						const scene::Transform *,
						const scene::Motion *,
						const scene::Collider *) {
						for (size_t row = 0; row < rows; row++)
							slots[first + row] = PhysicsBodyParked(budget, entities[row]) ? PARKED : 0;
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
		ChargePhysicsWork(store, PhysicsWorkStage::Continuous, bodyCount);
		// Exact reserves first: `resize` alone may double the capacity, and the
		// world reports what it retains.
		records.reserve(bodyCount);
		shapes.reserve(bodyCount);
		proxies.resize(bodyCount);
		records.resize(bodyCount);
		shapes.resize(bodyCount);
		fractions.assign(bodyCount, 1.0f);
		thresholds.resize(bodyCount);
		reaches.resize(bodyCount);
		angularLinearSpeeds.resize(bodyCount);

		store.Query<const scene::Transform, const scene::Motion, const scene::Collider>()
			.With<scene::Simulated>()
			.Without<scene::OutsideWorld>()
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
						const collision::ConvexHull *movingHull =
							baked != nullptr && collider.Shape == scene::ShapeKind::Hull
								? baked->FindHull(collider.Geometry)
								: nullptr;
						const ShapeInstance moving{
							from, collider.Extent, collider.Shape, movingHull, nullptr
						};
						const core::AABB startBounds = ShapeReach(moving);
						const ShapeInstance ended{
							transform.Frame, collider.Extent, collider.Shape, movingHull, nullptr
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
						thresholds[written] = ThinnestHalfExtent(collider) * CONTINUOUS_MOTION_RATIO;
						reaches[written] = (motion.Linear.Magnitude() + angularLinearSpeed) * delta;
						angularLinearSpeeds[written] = angularLinearSpeed;
					}
				},
				CONTINUOUS_ROW_GRAIN
			);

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
			staticSweep = staticSweep || reaches[body] > thresholds[body];
		}
		const bool dynamicSweep =
			bodyCount > 1 && widestReach + nextReach > std::min(narrowestThreshold, CONTINUOUS_PAIR_REACH);
		const std::vector<ColliderRecord> &staticRecords = PipelineInternals::StaticRecords(*world);
		const std::vector<PlacedCollider> &staticShapes = PipelineInternals::StaticShapes(*world);
		staticSweep = staticSweep && !staticRecords.empty() && staticShapes.size() == staticRecords.size();
		if (!staticSweep && !dynamicSweep) {
			return;
		}

		spatial::HashGrid &movingIndex = PipelineInternals::ContinuousIndex(*world);
		if (dynamicSweep) {
			RebuildPhysicsGridParallel(store, movingIndex, proxies, GRID_DISPATCHER);
		}
		std::vector<uint64_t> &candidates = PipelineInternals::CandidateBuffer(*world);
		const size_t widest = std::max(bodyCount, staticRecords.size());
		if (candidates.size() < widest) {
			candidates.resize(widest);
		}

		std::vector<ContinuousImpactEvent> &events = PipelineInternals::ContinuousEvents(*world);
		events.clear();
		events.reserve(bodyCount);
		uint64_t advanceFallbacks = 0;
		uint64_t resweeps = 0;

		const auto addEvent = [&](const ConvexSweep &hit,
								  float fraction,
								  size_t first,
								  size_t second,
								  bool dynamic,
								  bool reswept = false) {
			advanceFallbacks += hit.ConservativeFallback ? 1 : 0;
			if (!hit.Hit) {
				return;
			}
			const float bite = BiteFraction(hit, delta);
			ChargePhysicsWork(store, PhysicsWorkStage::Continuous, 1);
			events.push_back(
				ContinuousImpactEvent{
					fraction,
					bite,
					static_cast<uint32_t>(first),
					static_cast<uint32_t>(second),
					dynamic,
					reswept,
				}
			);
		};

		// Search, then apply. Every body's queries and sweeps read only the
		// indexes and the gathered arrays, so batches of bodies run on workers,
		// each writing its own events and counters. Work is drawn from one shared
		// reservoir and charged once afterwards. Batches are merged in body order
		// with static events first, which is the order the serial walk produced,
		// so the event heap and every trajectory are unchanged.
		uint64_t dynamicCandidates = 0;
		{
			ENGINE_PROFILE_CAT("physics.continuous.gather", core::ProfileCategory::Physics);
			struct GatherBatch {
				std::vector<ContinuousImpactEvent> Static;
				std::vector<ContinuousImpactEvent> Dynamic;
				uint64_t Fallbacks = 0;
				uint64_t Candidates = 0;
				bool Exhausted = false;
			};
			// Owner-thread scratch. Workers reach it through this reference; naming
			// the thread_local inside a worker would find that worker's own copy.
			static thread_local std::vector<GatherBatch> ownerBatches;
			std::vector<GatherBatch> &batches = ownerBatches;
			const size_t batchCount = (bodyCount + CONTINUOUS_GATHER_BATCH - 1) / CONTINUOUS_GATHER_BATCH;
			if (batches.size() < batchCount) batches.resize(batchCount);

			const bool limited = PhysicsWorkActive(store);
			const PhysicsWorkBudget *status = PhysicsWorkBudgetOf(store);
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
				out.Fallbacks = 0;
				out.Candidates = 0;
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
				const auto overlap =
					[&](const spatial::HashGrid &index, const core::AABB &box, spatial::LayerMask mask) {
						return limited ? spatial::OverlapBox(index, box, mask, found, budget)
									   : spatial::OverlapBox(index, box, mask, found);
					};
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
					const float bite = BiteFraction(hit, delta);
					events.push_back(
						ContinuousImpactEvent{
							hit.Fraction,
							bite,
							static_cast<uint32_t>(first),
							static_cast<uint32_t>(second),
							dynamic,
							false
						}
					);
					return true;
				};

				const size_t begin = batch * CONTINUOUS_GATHER_BATCH;
				const size_t end = std::min(begin + CONTINUOUS_GATHER_BATCH, bodyCount);
				for (size_t first = begin; first < end; first++) {
					const PlacedCollider &moving = shapes[first];
					if (staticSweep && reaches[first] > thresholds[first]) {
						const spatial::QueryResult hits = QueryStatic(
							*world, found, [&](const spatial::HashGrid &grid, std::span<uint64_t> into) {
								return limited ? spatial::OverlapBox(grid, proxies[first].Bounds, records[first].Mask, into, budget)
											   : spatial::OverlapBox(grid, proxies[first].Bounds, records[first].Mask, into);
							}
						);
						if (hits.BudgetExhausted) {
							out.Exhausted = true;
							return;
						}
						for (size_t at = 0; at < hits.Written; at++) {
							const size_t fixedIndex = static_cast<size_t>(found[at]);
							const PlacedCollider &fixed = staticShapes[fixedIndex];
							if (fixed.Trigger || !PairAdmitted(records[first], staticRecords[fixedIndex])) {
								continue;
							}
							if (!charge(PhysicsPairWork(moving.Shape, fixed.Shape))) return;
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
						if (moving.Trigger || shapes[second].Trigger ||
							!PairAdmitted(records[first], records[second]) ||
							world->RigidlyConnected(records[first].Owner, records[second].Owner)) {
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
						if (relativeReach <=
							std::min({thresholds[first], thresholds[second], CONTINUOUS_PAIR_REACH}))
							continue;
						if (!charge(PhysicsPairWork(shapes[low].Shape, shapes[high].Shape))) return;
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
			const size_t candidateWidth = candidates.size();
			parallel::Jobs::For(
				batchCount,
				1,
				[&](size_t firstBatch, size_t lastBatch) {
					static thread_local std::vector<uint64_t> found;
					if (found.size() < candidateWidth) found.resize(candidateWidth);
					for (size_t batch = firstBatch; batch < lastBatch; batch++)
						gather(batch, found);
				},
				2
			);

			ChargePhysicsWork(
				store, PhysicsWorkStage::Continuous, leasedInitial - reservoir.load(std::memory_order_relaxed)
			);
			for (size_t batch = 0; batch < batchCount; batch++) {
				if (batches[batch].Exhausted) FailPhysicsWork(store, PhysicsWorkStage::Continuous);
			}
			for (size_t batch = 0; batch < batchCount; batch++) {
				events.insert(events.end(), batches[batch].Static.begin(), batches[batch].Static.end());
				advanceFallbacks += batches[batch].Fallbacks;
				dynamicCandidates += batches[batch].Candidates;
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
			return std::pair{std::min(firstA, firstB), std::max(firstA, firstB)} <
				   std::pair{std::min(secondA, secondB), std::max(secondA, secondB)};
		};
		const auto laterEvent = [&](const ContinuousImpactEvent &first, const ContinuousImpactEvent &second) {
			return beforeEvent(second, first);
		};
		const size_t initialEvents = events.size();
		std::make_heap(events.begin(), events.end(), laterEvent);
		const auto scheduleAgainstFrozen = [&](size_t fixedIndex) {
			if (!dynamicSweep || fractions[fixedIndex] >= 1.0f) {
				return;
			}
			const spatial::QueryResult found = QueryPhysicsOverlap(
				store, movingIndex, proxies[fixedIndex].Bounds, records[fixedIndex].Mask, candidates
			);
			for (size_t at = 0; at < found.Written; at++) {
				const size_t movingIndexValue = static_cast<size_t>(candidates[at]);
				if (movingIndexValue == fixedIndex || fractions[movingIndexValue] < 1.0f ||
					!(reaches[movingIndexValue] > 0.0f) || shapes[movingIndexValue].Trigger ||
					!PairAdmitted(records[movingIndexValue], records[fixedIndex]) ||
					world->RigidlyConnected(records[movingIndexValue].Owner, records[fixedIndex].Owner)) {
					continue;
				}

				const float start = fractions[fixedIndex];
				const PlacedCollider &moving = shapes[movingIndexValue];
				const PlacedCollider &fixed = shapes[fixedIndex];
				const ShapeInstance movingAt{
					Advanced(
						moving.Shape.Frame, moving.LinearVelocity, moving.AngularVelocity, delta * start
					),
					moving.Shape.Extent,
					moving.Shape.Shape,
					moving.Shape.Hull,
					moving.Shape.Mesh,
				};
				const ShapeInstance fixedAt{
					Advanced(fixed.Shape.Frame, fixed.LinearVelocity, fixed.AngularVelocity, delta * start),
					fixed.Shape.Extent,
					fixed.Shape.Shape,
					fixed.Shape.Hull,
					fixed.Shape.Mesh,
				};
				const float remaining = delta * (1.0f - start);
				const ConvexSweep hit = sweep(
					movingAt,
					moving.LinearVelocity,
					moving.AngularVelocity,
					fixedAt,
					core::Vector3::Zero,
					core::Vector3::Zero,
					remaining
				);
				resweeps++;
				const size_t oldSize = events.size();
				addEvent(
					hit, start + hit.Fraction * (1.0f - start), movingIndexValue, fixedIndex, true, true
				);
				if (events.size() != oldSize) {
					std::push_heap(events.begin(), events.end(), laterEvent);
				}
			}
		};

		{
			ENGINE_PROFILE_CAT("physics.continuous.events", core::ProfileCategory::Physics);
			while (!events.empty()) {
				ChargePhysicsWork(store, PhysicsWorkStage::Continuous, 1);
				std::pop_heap(events.begin(), events.end(), laterEvent);
				const ContinuousImpactEvent event = events.back();
				events.pop_back();

				const size_t first = event.First;
				if (!event.Dynamic) {
					if (fractions[first] >= 1.0f) {
						fractions[first] = std::clamp(event.Fraction + event.BiteFraction, 0.0f, 1.0f);
						scheduleAgainstFrozen(first);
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
					scheduleAgainstFrozen(first);
					scheduleAgainstFrozen(second);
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
				scheduleAgainstFrozen(movingIndexValue);
			}
		}
		// Apply. Rows are found again through their packed slot, so each row
		// writes only its own Transform. The pass runs even when nothing was
		// swept: visiting the column mutably escapes it, as the serial walk did,
		// and replication reads that escape.
		uint64_t swept = 0;
		for (size_t body = 0; body < bodyCount; body++)
			swept += fractions[body] < 1.0f ? 1 : 0;
		store.Query<scene::Transform, const scene::Motion, const scene::Collider>()
			.With<scene::Simulated>()
			.Without<scene::OutsideWorld>()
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

		PipelineInternals::SweptBodyCount(*world) += swept;
		core::Metrics::Count("physics.continuous.advance-fallback", static_cast<double>(advanceFallbacks));
		core::Metrics::Count("physics.continuous.dynamic-candidates", static_cast<double>(dynamicCandidates));
		core::Metrics::Count("physics.continuous.initial-events", static_cast<double>(initialEvents));
		core::Metrics::Count("physics.continuous.resweeps", static_cast<double>(resweeps));
		core::Metrics::Count("physics.continuous.swept-bodies", static_cast<double>(swept));
	}
}
