#include "ObservationInternal.hpp"
#include "PipelineInternals.hpp"
#include "RootScope.hpp"
#include "ShapeSupport.hpp"
#include "WorkBudgetInternal.hpp"
#include "WorldResource.hpp"

#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/NarrowPhase.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Shapes.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/spatial/HashGrid.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::physics {

	namespace {
		struct LocalColliderCounts {
			size_t Total = 0;
			size_t Dynamic = 0;
		};

		bool ClientLocalForPhysics(ecs::Store &store, const PhysicsScope &scope, ecs::Entity entity) {
			// ECS already caps this locality kernel's ancestry depth. Preserve its
			// marker and RuntimeLocal rules rather than copying them here.
			ChargePhysicsWork(scope, PhysicsWorkStage::BroadphaseSync, 1);
			// A terrain chunk is runtime-local, but every host builds the same one
			// from the replicated recipe, so it collides as world geometry.
			if (store.Has<scene::TerrainChunk>(entity)) return false;
			return ecs::IsClientLocalInstance(store, entity);
		}

		LocalColliderCounts CountLocalColliders(ecs::Store &store, const PhysicsScope &scope) {
			LocalColliderCounts counts;
			if (store.AdoptOnly()) return counts;
			const auto count = [&](ecs::Entity entity) {
				ChargePhysicsWork(scope, PhysicsWorkStage::BroadphaseSync, 1);
				if (!store.Has<scene::Transform>(entity) || !store.Has<scene::Collider>(entity) ||
					!InScope(store, entity, scope) || store.Has<scene::TerrainChunk>(entity))
					return;
				counts.Total++;
				counts.Dynamic += store.Has<scene::Motion>(entity);
			};
			store.Each<const ecs::ClientLocal>([&](ecs::Entity root, const ecs::ClientLocal &) {
				if (ClientLocalForPhysics(store, scope, store.ParentOf(root))) return;
				count(root);
				if (!PhysicsWorkActive(scope)) {
					store.EachDescendant(root, count);
					return;
				}
				// Charge children before pushing. EachDescendant gathers a whole
				// sibling list before invoking its visitor, which is too late here.
				std::vector<ecs::Entity> pending;
				const auto descend = [&](ecs::Entity parent) {
					store.EachChild(parent, [&](ecs::Entity child) {
						ChargePhysicsWork(scope, PhysicsWorkStage::BroadphaseSync, 1);
						pending.push_back(child);
					});
				};
				descend(root);
				while (!pending.empty()) {
					const auto child = pending.back();
					pending.pop_back();
					count(child);
					descend(child);
				}
			});
			return counts;
		}
		// A world that had to fall back to the grid re-enters the tree after
		// several low-motion gathers. One frame is often the pause between two
		// bursts; three keeps the recovery deterministic without rebuilding both
		// indexes on every grid frame.
		// A fallback grid probes after at most 32 ticks, about half a second at
		// the usual 60 Hz. The interval keeps high-motion fallback shaped like
		// the pre-tree generated rebuild path rather than paying a second copy.
		constexpr size_t DYNAMIC_TREE_SETTLED_FRAMES = 32;
		void DispatchGridRanges(
			void *, size_t count, spatial::HashGrid::RangeDispatcher::Body body, void *bodyContext
		) {
			parallel::Jobs::For(
				count, 1, [body, bodyContext](size_t begin, size_t end) { body(bodyContext, begin, end); }, 1
			);
		}

		const spatial::HashGrid::RangeDispatcher GRID_DISPATCHER{nullptr, &DispatchGridRanges};
		// Rows per worker when the dynamic grid fills in parallel. `WriteEntry`
		// places a shape and measures its reach, far more than the three adds
		// the `EachParallel` crossover was measured against.
		constexpr size_t DYNAMIC_FILL_GRAIN = 1024;

		// Syncs an anchored mover must stay still before it may return to the
		// static grid. A second at 60 Hz: a door or a lift that pauses briefly
		// stays kinematic, while geometry that has settled returns.
		constexpr uint64_t KINEMATIC_QUIET_SYNCS = 60;

		// `PhysicsWorld::KinematicAt` for a slot with no kinematic entry.
		constexpr uint32_t KINEMATIC_NOWHERE = UINT32_MAX;

		// Writes one collider's proxy and its record: in place when the tables
		// already hold `index`, appended otherwise.
		//
		// `Proxy::Id` is the index the two arrays share, not the entity - see
		// `PhysicsWorld`, which explains why. The entity is on the record, so
		// resolving a candidate is a subscript and never a store lookup.
		core::AABB WriteEntry(
			spatial::Proxy &proxy,
			uint64_t index,
			std::vector<ColliderRecord> &records,
			std::vector<PlacedCollider> &shapes,
			const scene::CollisionShapes *baked,
			ecs::Entity entity,
			const scene::Transform &transform,
			const scene::Collider &collider,
			const scene::Motion *motion,
			float deltaSeconds
		) {
			// A caller filling rows in parallel sizes both tables first and each
			// worker writes only its own index; a serial caller appends.
			const bool positional = index < records.size();
			if (positional) {
				records[index] = ColliderRecord{entity, collider.Layer, collider.Mask};
			} else {
				records.push_back(ColliderRecord{entity, collider.Layer, collider.Mask});
			}

			// **The placed shape, resolved here because this is where the two
			// components are already in hand.** The narrow phase used to do this
			// once per *pair* - twenty-five thousand times for ten thousand
			// colliders - and every one of those was a re-read of the
			// `Transform` this loop has just read. See `PlacedCollider`, which
			// carries the measurement.
			//
			// The table is looked up only for the kinds that name one, so a
			// world of boxes pays nothing for a feature it does not use.
			const collision::ConvexHull *hull = nullptr;
			const collision::TriangleMesh *mesh = nullptr;
			const collision::CompoundHull *compound = nullptr;
			if (baked != nullptr) {
				if (collider.Shape == scene::ShapeKind::Hull) {
					hull = baked->FindHull(collider.Geometry);
				} else if (collider.Shape == scene::ShapeKind::Mesh) {
					mesh = baked->FindMesh(collider.Geometry);
				} else if (collider.Shape == scene::ShapeKind::Compound) {
					compound = baked->FindCompound(collider.Geometry);
				}
			}

			PlacedCollider placed{
				ShapeInstance{transform.Frame, collider.Extent, collider.Shape, hull, mesh, compound},
				collider.Trigger,
				core::Vector3::Zero,
				core::Vector3::Zero,
			};
			placed.TouchDisabled = collider.TouchDisabled;
			const core::AABB bounds = ShapeReach(placed.Shape);
			core::AABB queryBounds = bounds;
			placed.MaximumRadius = bounds.Size().Magnitude() * 0.5f;
			if (motion != nullptr && deltaSeconds > 0.0f) {
				placed.LinearVelocity = motion->Linear;
				placed.AngularVelocity = motion->Angular;

				if (motion->Linear.MagnitudeSquared() > 0.0f || motion->Angular.MagnitudeSquared() > 0.0f) {
					const core::Vector3 margin{
						SPECULATIVE_DISTANCE, SPECULATIVE_DISTANCE, SPECULATIVE_DISTANCE
					};
					queryBounds = core::AABB{queryBounds.Minimum - margin, queryBounds.Maximum + margin};
				}
			}

			proxy = spatial::Proxy{index, bounds, collider.Layer};
			if (positional) {
				shapes[index] = placed;
			} else {
				shapes.push_back(placed);
			}
			return queryBounds;
		}

		// Whether a rewritten static entry differs in anything a contact reads.
		bool SameEntry(
			const ColliderRecord &wasRecord,
			const PlacedCollider &was,
			const ColliderRecord &record,
			const PlacedCollider &now
		) {
			return wasRecord.Layer == record.Layer && wasRecord.Mask == record.Mask &&
				   was.Trigger == now.Trigger && was.Shape.Frame.Position == now.Shape.Frame.Position &&
				   was.Shape.Frame.Rotation() == now.Shape.Frame.Rotation() &&
				   was.Shape.Extent == now.Shape.Extent && was.Shape.Shape == now.Shape.Shape &&
				   was.Shape.Hull == now.Shape.Hull && was.Shape.Mesh == now.Shape.Mesh &&
				   was.Shape.Compound == now.Shape.Compound;
		}

		// The old entries of the colliders a rebuild has to compare: the sleepers,
		// and whatever touches one.
		struct WatchedEntry {
			ecs::Entity Owner;
			ColliderRecord Record;
			PlacedCollider Placed;
		};

		void WatchSleepers(PhysicsWorld &world, std::vector<WatchedEntry> &watched) {
			watched.clear();
			const std::vector<RestingBody> &resting = PipelineInternals::Resting(world);
			const bool asleep = std::any_of(resting.begin(), resting.end(), [](const RestingBody &body) {
				return body.Asleep;
			});
			if (!asleep) return;
			static thread_local std::vector<ecs::Entity> owners;
			owners.clear();
			for (const RestingBody &body : resting)
				if (body.Asleep) owners.push_back(body.Owner);
			for (const CandidatePair &pair : PipelineInternals::TouchingLast(world)) {
				owners.push_back(pair.A);
				owners.push_back(pair.B);
			}
			std::sort(owners.begin(), owners.end(), [](ecs::Entity a, ecs::Entity b) { return a.Id < b.Id; });
			owners.erase(std::unique(owners.begin(), owners.end()), owners.end());
			const auto &slots = PipelineInternals::StaticSlots(world);
			for (const ecs::Entity owner : owners) {
				const auto slot = slots.find(owner.Id);
				if (slot == slots.end()) continue;
				watched.push_back(
					WatchedEntry{
						owner,
						PipelineInternals::StaticRecords(world)[slot->second],
						PipelineInternals::StaticShapes(world)[slot->second],
					}
				);
			}
		}

		// Whether every collider the static index was built from still belongs
		// in it. With the count unchanged, all old members present means the set
		// is the same set, however the tree around them was relinked.
		template <class Admitted>
		bool StaticMembersHold(
			const ecs::Store &store, const PhysicsScope &scope, PhysicsWorld &world, const Admitted &admitted
		) {
			for (const ColliderRecord &record : PipelineInternals::StaticRecords(world)) {
				const ecs::Entity entity = record.Owner;
				if (!store.Alive(entity) || !store.Has<scene::Transform>(entity) ||
					!store.Has<scene::Collider>(entity) || store.Has<scene::Motion>(entity) ||
					!InScope(store, entity, scope) || !admitted(entity)) {
					return false;
				}
			}
			return true;
		}

		// Whether a collider that cannot move has been created, destroyed or
		// written since the static index was last built.
		//
		// Two gates, and the outer one is what makes this cheap. `Changes` only
		// moves for a write through `Set` to an observed component, so an
		// unchanged counter means nothing authored has happened and there is
		// nothing to walk. The inner gate is the walk itself, which asks which
		// of the changed rows were static ones.
		//
		// **A consumer calling `Store::MarkAllChanged<Transform>` every tick
		// defeats the outer gate**, because that claim covers the anchored rows
		// too. The static index then rebuilds every tick: correct, and the cost
		// the second index exists to avoid. It is why `IntegrateMotion` does not
		// make that claim.
		// What changed in the static set since the index was built. `Moved`
		// means only existing static colliders were moved or reshaped, listed
		// in `moved`, which the caller may patch in place.
		enum class StaticChange : uint8_t { None, Moved, Rebuild };

		template <class Admitted>
		StaticChange StaticSetChanged(
			ecs::Store &store,
			const PhysicsScope &scope,
			PhysicsWorld &world,
			size_t staticCount,
			const Admitted &admitted,
			std::vector<ecs::Entity> &moved
		) {
			moved.clear();
			if (PipelineInternals::StaticStale(world)) {
				return StaticChange::Rebuild;
			}
			if (staticCount != PipelineInternals::StaticRecords(world).size()) {
				return StaticChange::Rebuild;
			}
			const uint64_t version = store.ChangeVersion();
			if (version == PipelineInternals::StaticChangeVersion(world)) {
				return StaticChange::None;
			}
			PipelineInternals::StaticChangeVersion(world) = version;
			bool ownershipChanged = false;
			const bool limited = PhysicsWorkActive(scope);
			if (limited)
				ChargePhysicsWork(
					scope, PhysicsWorkStage::BroadphaseSync, store.Query<const ecs::Hierarchy>().Count()
				);
			store.EachChanged<const ecs::Hierarchy>([&](ecs::Entity, const ecs::Hierarchy &) {
				ownershipChanged = true;
			});
			if (limited)
				ChargePhysicsWork(
					scope, PhysicsWorkStage::BroadphaseSync, store.Query<const ecs::ClientLocal>().Count()
				);
			store.EachChanged<const ecs::ClientLocal>([&](ecs::Entity, const ecs::ClientLocal &) {
				ownershipChanged = true;
			});
			// Parenting anything relinks its new siblings and parent, so a changed
			// tree row says nothing about which static colliders moved owner.
			if (ownershipChanged) {
				if (limited)
					ChargePhysicsWork(
						scope,
						PhysicsWorkStage::BroadphaseSync,
						PipelineInternals::StaticRecords(world).size()
					);
				if (!StaticMembersHold(store, scope, world, admitted)) return StaticChange::Rebuild;
			}

			// A row with a `Motion` is in the other index and its change is
			// nothing to do with this one. Neither is a row with no `Collider`:
			// a camera orbiting every tick is not in either index, and counting
			// it rebuilt every static collider each tick.
			if (limited)
				ChargePhysicsWork(
					scope, PhysicsWorkStage::BroadphaseSync, store.Query<const scene::Transform>().Count()
				);
			store.EachChanged<const scene::Transform>([&](ecs::Entity entity, const scene::Transform &) {
				if (!store.Has<scene::Motion>(entity) && store.Has<scene::Collider>(entity) &&
					InScope(store, entity, scope))
					moved.push_back(entity);
			});

			if (limited)
				ChargePhysicsWork(
					scope, PhysicsWorkStage::BroadphaseSync, store.Query<const scene::Collider>().Count()
				);
			store.EachChanged<const scene::Collider>([&](ecs::Entity entity, const scene::Collider &) {
				if (!store.Has<scene::Motion>(entity) && InScope(store, entity, scope))
					moved.push_back(entity);
			});
			return moved.empty() ? StaticChange::None : StaticChange::Moved;
		}
	}

	void SyncBroadphase(ecs::Store &store) {
		SyncBroadphase(store, PrimaryScope(store));
	}

	void SyncBroadphase(ecs::Store &store, const PhysicsScope &scope) {
		ChargePhysicsWork(scope, PhysicsWorkStage::BroadphaseSync, 0);
		ENGINE_PROFILE_CAT("physics.sync-broadphase", core::ProfileCategory::Physics);
		StageRecord observed(store, scope, PhysicsObservationBoundary::BroadPhaseIndex);

		PhysicsWorld *world = scope.World;
		if (world == nullptr) return;
		// The collider cap is counted once, for the world, by the primary root.
		if (const auto *budget = scope.Budget; scope.Primary && budget != nullptr && budget->InProgress)
			AdmitPhysicsCount(
				store,
				PhysicsWorkStage::BroadphaseSync,
				store.Query<const scene::Collider>().Count(),
				budget->Limits.Colliders
			);
		const float deltaSeconds = PhysicsStepSeconds(store);
		store.Observe<ecs::ClientLocal>();
		store.Observe<ecs::Hierarchy>();

		// Gather once into retained rows, then choose exactly one dynamic index.
		// The grid remains rebuild-only; a tree may synchronise a stable row order
		// by reinserting only leaves that escaped their fat bounds.
		std::vector<core::AABB> &dynamicBounds = PipelineInternals::DynamicBounds(*world);
		std::vector<core::AABB> &speculativeBounds = PipelineInternals::SpeculativeBounds(*world);
		std::vector<spatial::Proxy> &dynamicProxies = PipelineInternals::DynamicProxies(*world);
		std::vector<ColliderRecord> &dynamicRecords = PipelineInternals::DynamicRecords(*world);
		std::vector<PlacedCollider> &dynamicShapes = PipelineInternals::DynamicShapes(*world);
		std::vector<core::AABB> &previous = PipelineInternals::PreviousDynamicBounds(*world);
		std::vector<ecs::Entity> &previousOwners = PipelineInternals::PreviousDynamicOwners(*world);
		const bool treeWasActive = PipelineInternals::DynamicTreeActive(*world);
		dynamicBounds.clear();
		speculativeBounds.clear();
		dynamicProxies.clear();
		dynamicRecords.clear();
		dynamicShapes.clear();

		// Resolved once for the walk rather than per collider, which is the same
		// decision the solver makes about `scene::SurfaceTable`.
		const scene::CollisionShapes *baked = scene::CollisionShapesOf(store);
		const LocalColliderCounts localCounts = CountLocalColliders(store, scope);
		// A ViewportFrame root's walks also visit other such roots' rows, so it
		// admits row by row and never takes the positional parallel fill.
		const bool exactRows = scope.Primary;
		const auto admitted = [&](ecs::Entity entity) {
			return InScopeRow(store, entity, scope) &&
				   (localCounts.Total == 0 || !ClientLocalForPhysics(store, scope, entity));
		};

		{
			// Gathering has one deterministic stream. That keeps the records, tight
			// bounds and either index on the same positional identity.
			ENGINE_PROFILE_CAT("physics.index-dynamic", core::ProfileCategory::Physics);

			// **The grid is sized from the scene rather than left at the
			// default**, which is what `HashGrid::DEFAULT_CELL_SIZE` invites in
			// as many words: that number is twice the median extent of *this
			// repository's* demo colliders, and a world of bullets or a world of
			// buildings gets a grid tuned for something else.
			//
			// The swing is measured and it is large:
			// `engine.physics.bench.broadphase` puts four thousand colliders at
			// 499 us with 2 m cells and 184 us with 8 m, for the same scene and
			// the same answer. Nothing about the pair list changes - the walk is
			// exhaustive at any spacing - so this is speed and not behaviour.
			//
			// **Free when the answer is the same**, which it is on almost every
			// tick: `SuggestCellSize` quantises to a power of two and
			// `SetCellSize` returns without touching anything when the size did
			// not move. A scene has to change scale by a factor of two before
			// this costs a rebuild that was not already happening.
			spatial::DynamicBvh &tree = PipelineInternals::DynamicTree(*world);
			const size_t dynamicCount =
				CountScoped(
					store,
					scope,
					[&] {
						return store
							.Query<const scene::Transform, const scene::Collider, const scene::Motion>();
					}
				) -
				localCounts.Dynamic;
			const bool recoveryProbe =
				!treeWasActive && PipelineInternals::DynamicTreeSettledFrames(*world) <= 1;
			const bool gatherProxies = treeWasActive || tree.ProxyCount() == 0;
			dynamicBounds.resize(dynamicCount);
			speculativeBounds.resize(dynamicCount);
			dynamicProxies.resize(gatherProxies ? dynamicCount : 0);
			const bool compareRecovery = treeWasActive || recoveryProbe;
			const bool previousCompatible = compareRecovery && previous.size() == dynamicCount;
			const bool previousOwnersCompatible = compareRecovery && previousOwners.size() == dynamicCount;
			size_t recoveryChanges = previousCompatible ? 0 : dynamicCount;
			bool topologyChanged = compareRecovery && !previousOwnersCompatible;
			if (compareRecovery) {
				previousOwners.resize(dynamicCount);
			}
			const bool directGridGather = !gatherProxies && !recoveryProbe && dynamicCount != 0;
			if (directGridGather) {
				spatial::HashGrid &grid = PipelineInternals::DynamicIndex(*world);
				const auto fillGrid = [&](std::span<spatial::Proxy> proxies) {
					ENGINE_PROFILE_CAT("physics.fill-dynamic", core::ProfileCategory::Physics);
					// With no client-local collider every row is admitted, so a row's
					// place in the iteration is its proxy index and rows fill on
					// workers. The result is the same arrays the serial walk writes.
					if (localCounts.Total == 0 && exactRows) {
						dynamicRecords.reserve(dynamicCount);
						dynamicShapes.reserve(dynamicCount);
						dynamicRecords.resize(dynamicCount);
						dynamicShapes.resize(dynamicCount);
						Scoped(
							store.Query<const scene::Transform, const scene::Collider, const scene::Motion>(),
							scope
						)
							.EachBatchEntitiesParallel(
								[&](size_t first,
									size_t rows,
									const ecs::Entity *entities,
									const scene::Transform *transforms,
									const scene::Collider *colliders,
									const scene::Motion *motions) {
									for (size_t row = 0; row < rows; row++) {
										const size_t at = first + row;
										speculativeBounds[at] = WriteEntry(
											proxies[at],
											static_cast<uint64_t>(at),
											dynamicRecords,
											dynamicShapes,
											baked,
											entities[row],
											transforms[row],
											colliders[row],
											&motions[row],
											deltaSeconds
										);
										dynamicBounds[at] = proxies[at].Bounds;
									}
								},
								DYNAMIC_FILL_GRAIN
							);
						return;
					}
					size_t written = 0;
					Scoped(
						store.Query<const scene::Transform, const scene::Collider, const scene::Motion>(),
						scope
					)
						.Each([&](ecs::Entity entity,
								  const scene::Transform &transform,
								  const scene::Collider &collider,
								  const scene::Motion &motion) {
							if (!admitted(entity)) return;
							speculativeBounds[written] = WriteEntry(
								proxies[written],
								static_cast<uint64_t>(written),
								dynamicRecords,
								dynamicShapes,
								baked,
								entity,
								transform,
								collider,
								&motion,
								deltaSeconds
							);
							dynamicBounds[written] = proxies[written].Bounds;
							written++;
						});
				};
				if (parallel::Jobs::WorkerCount() != 0) {
					RebuildPhysicsGridGeneratedParallel(
						scope, grid, dynamicCount, fillGrid, GRID_DISPATCHER, world->CellSizeMeasured()
					);
				} else {
					RebuildPhysicsGridGenerated(
						scope, grid, dynamicCount, fillGrid, world->CellSizeMeasured()
					);
				}
			}
			const auto gather = [&](auto &&writeProxy) {
				ENGINE_PROFILE_CAT("physics.gather-dynamic", core::ProfileCategory::Physics);
				size_t written = 0;
				Scoped(
					store.Query<const scene::Transform, const scene::Collider, const scene::Motion>(), scope
				)
					.Each([&](ecs::Entity entity,
							  const scene::Transform &transform,
							  const scene::Collider &collider,
							  const scene::Motion &motion) {
						if (!admitted(entity)) return;
						if (compareRecovery) {
							topologyChanged = topologyChanged ||
											  (previousOwnersCompatible && previousOwners[written] != entity);
							previousOwners[written] = entity;
						}
						spatial::Proxy proxy;
						speculativeBounds[written] = WriteEntry(
							proxy,
							static_cast<uint64_t>(written),
							dynamicRecords,
							dynamicShapes,
							baked,
							entity,
							transform,
							collider,
							&motion,
							deltaSeconds
						);
						dynamicBounds[written] = proxy.Bounds;
						if (recoveryProbe && previousCompatible) {
							const core::AABB &before = previous[written];
							const core::AABB &current = dynamicBounds[written];
							const float margin = spatial::DynamicBvh::FAT_MARGIN;
							recoveryChanges +=
								std::abs(current.Minimum.X - before.Minimum.X) <= margin &&
										std::abs(current.Minimum.Y - before.Minimum.Y) <= margin &&
										std::abs(current.Minimum.Z - before.Minimum.Z) <= margin &&
										std::abs(current.Maximum.X - before.Maximum.X) <= margin &&
										std::abs(current.Maximum.Y - before.Maximum.Y) <= margin &&
										std::abs(current.Maximum.Z - before.Maximum.Z) <= margin
									? 0
									: 1;
						}
						writeProxy(proxy, written++);
					});
			};
			if (directGridGather) {
			} else if (gatherProxies) {
				gather([&dynamicProxies](const spatial::Proxy &proxy, size_t index) {
					dynamicProxies[index] = proxy;
				});
			} else {
				spatial::HashGrid &grid = PipelineInternals::DynamicIndex(*world);
				bool recovered = false;
				std::span<const spatial::Proxy> recoveredProxies;
				RebuildPhysicsGridGenerated(
					scope,
					grid,
					dynamicCount,
					[&](std::span<spatial::Proxy> proxies) {
						gather([proxies](const spatial::Proxy &proxy, size_t index) {
							proxies[index] = proxy;
						});
						if (recoveryProbe && !topologyChanged &&
							recoveryChanges * spatial::DynamicBvh::MAXIMUM_INCREMENTAL_DENOMINATOR <=
								dynamicBounds.size()) {
							recoveredProxies = proxies;
							recovered = true;
						}
					},
					world->CellSizeMeasured()
				);
				if (recovered) {
					RebuildPhysicsTree(scope, tree, recoveredProxies);
					PipelineInternals::DynamicTreeActive(*world) = true;
					PipelineInternals::DynamicTreeSettledFrames(*world) = 0;
				}
			}

			spatial::DynamicBvhPreflight preflight{};
			bool preflightSampled = false;
			bool useTree = PipelineInternals::DynamicTreeActive(*world) && !treeWasActive;
			if (directGridGather) {
				PipelineInternals::DynamicTreeSettledFrames(*world)--;
			} else if (!gatherProxies) {
				if (!useTree && recoveryProbe) {
					PipelineInternals::DynamicTreeSettledFrames(*world) = DYNAMIC_TREE_SETTLED_FRAMES;
				} else if (!useTree) {
					PipelineInternals::DynamicTreeSettledFrames(*world)--;
				}
			} else if (dynamicProxies.empty()) {
				if (tree.ProxyCount() != 0) {
					tree.Clear();
				}
				if (PipelineInternals::DynamicIndex(*world).ProxyCount() != 0) {
					PipelineInternals::DynamicIndex(*world).Clear();
				}
				PipelineInternals::DynamicTreeSettledFrames(*world) = 0;
			} else if (tree.ProxyCount() == 0) {
				RebuildPhysicsTree(scope, tree, dynamicProxies);
				useTree = true;
			} else if (treeWasActive && !topologyChanged) {
				preflight = tree.Preflight(dynamicProxies);
				preflightSampled = true;
				const bool incremental =
					preflight.Compatible &&
					preflight.EscapedLeaves * spatial::DynamicBvh::MAXIMUM_INCREMENTAL_DENOMINATOR <
						dynamicProxies.size();
				if (incremental) {
					useTree = SyncPhysicsTree(scope, tree, dynamicProxies, preflight);
				}
				if (!useTree) {
					PipelineInternals::DynamicTreeSettledFrames(*world) = DYNAMIC_TREE_SETTLED_FRAMES;
				}
			} else if (treeWasActive) {
				PipelineInternals::DynamicTreeSettledFrames(*world) = DYNAMIC_TREE_SETTLED_FRAMES;
			} else if (!topologyChanged &&
					   recoveryChanges * spatial::DynamicBvh::MAXIMUM_INCREMENTAL_DENOMINATOR <=
						   dynamicBounds.size()) {
				RebuildPhysicsTree(scope, tree, dynamicProxies);
				useTree = true;
				PipelineInternals::DynamicTreeSettledFrames(*world) = 0;
			} else {
				PipelineInternals::DynamicTreeSettledFrames(*world) = DYNAMIC_TREE_SETTLED_FRAMES;
			}
			if (useTree && !tree.Stats().PairCacheAvailable) {
				useTree = false;
				PipelineInternals::DynamicTreeSettledFrames(*world) = DYNAMIC_TREE_SETTLED_FRAMES;
			}

			if (!useTree && !dynamicProxies.empty()) {
				if (world->CellSizeMeasured()) {
					PipelineInternals::DynamicIndex(*world).SetCellSize(
						spatial::SuggestCellSize(dynamicProxies)
					);
				}
				spatial::HashGrid &grid = PipelineInternals::DynamicIndex(*world);
				if (parallel::Jobs::WorkerCount() != 0) {
					RebuildPhysicsGridParallel(scope, grid, dynamicProxies, GRID_DISPATCHER);
				} else {
					RebuildPhysicsGrid(scope, grid, dynamicProxies);
				}
			}
			PipelineInternals::DynamicTreeActive(*world) = useTree;
			if (compareRecovery) {
				previous = dynamicBounds;
			}
			if (observed && preflightSampled) {
				const spatial::DynamicBvhStats treeStats = tree.Stats();
				observed.Set(PhysicsField::EscapedLeaves, preflight.EscapedLeaves);
				if (useTree) {
					observed.Set(PhysicsField::RefittedLeaves, treeStats.RefittedLeaves);
					observed.Set(PhysicsField::ReinsertedLeaves, treeStats.ReinsertedLeaves);
				}
			}
		}
		PipelineInternals::DynamicRebuildCount(*world)++;

		// Every collider, minus the ones that just went into the dynamic index.
		// `ecs::Store` has no "without this component" query term, so the count
		// is a subtraction and the pass below asks per row - which is affordable
		// exactly because it is not a per-tick pass.
		size_t colliders = 0;
		{
			ENGINE_PROFILE_CAT("physics.count-colliders", core::ProfileCategory::Physics);
			colliders =
				CountScoped(
					store, scope, [&] { return store.Query<const scene::Transform, const scene::Collider>(); }
				) -
				localCounts.Total;
		}
		const size_t staticCount = colliders - dynamicRecords.size();

		static thread_local std::vector<ecs::Entity> moved;
		StaticChange change = StaticSetChanged(store, scope, *world, staticCount, admitted, moved);

		std::vector<ColliderRecord> &staticRecords = PipelineInternals::StaticRecords(*world);
		std::vector<PlacedCollider> &staticShapes = PipelineInternals::StaticShapes(*world);
		std::unordered_map<uint64_t, uint32_t> &staticSlots = PipelineInternals::StaticSlots(*world);
		spatial::HashGrid &staticIndex = PipelineInternals::StaticIndex(*world);
		spatial::HashGrid &kinematicIndex = PipelineInternals::KinematicIndex(*world);
		std::vector<uint8_t> &staticMoving = PipelineInternals::StaticMoving(*world);
		std::vector<spatial::Proxy> &kinematic = PipelineInternals::KinematicProxies(*world);
		std::vector<uint32_t> &kinematicAt = PipelineInternals::KinematicAt(*world);
		std::vector<uint64_t> &movedAt = PipelineInternals::StaticMovedAt(*world);
		const uint64_t sync = ++PipelineInternals::StaticSyncs(*world);
		std::vector<ecs::Entity> &disturbed = PipelineInternals::Disturbed(*world);
		disturbed.clear();
		const auto sortDisturbed = [&] {
			std::sort(disturbed.begin(), disturbed.end(), [](ecs::Entity a, ecs::Entity b) {
				return a.Id < b.Id;
			});
		};

		// **Movers that have gone still return to the static grid**, by the
		// rebuild below, once a quarter of the kinematic grid has been still for
		// `KINEMATIC_QUIET_SYNCS`. One rebuild returns the whole quiet batch.
		if (change != StaticChange::Rebuild && !kinematic.empty()) {
			size_t quiet = 0;
			for (const spatial::Proxy &proxy : kinematic)
				if (sync - movedAt[proxy.Id] > KINEMATIC_QUIET_SYNCS) quiet++;
			if (quiet * 4 >= kinematic.size()) change = StaticChange::Rebuild;
		}
		std::vector<ecs::Entity> &woken = PipelineInternals::Woken(*world);
		if (change == StaticChange::None) {
			woken.clear();
			return;
		}

		// **Moved anchored parts: patch or move to the kinematic grid, never
		// rebuild every static collider.** Each moved row is rewritten in its
		// own slot. Within the cells the static grid holds it in, it is refitted
		// there; otherwise it moves to the kinematic grid, which is small and
		// refitted or rebuilt alone. The static grid keeps the slot's old entry,
		// which `StaticMoving` hides from queries.
		if (change == StaticChange::Moved) {
			ENGINE_PROFILE_CAT("physics.patch-static", core::ProfileCategory::Physics);
			static thread_local std::vector<ColliderRecord> record;
			static thread_local std::vector<PlacedCollider> shape;
			staticMoving.resize(staticRecords.size(), 0);
			kinematicAt.resize(staticRecords.size(), KINEMATIC_NOWHERE);
			movedAt.resize(staticRecords.size(), 0);
			bool patched = true;
			bool kinematicChanged = false;
			bool kinematicRefits = true;
			for (const ecs::Entity entity : moved) {
				const auto slot = staticSlots.find(entity.Id);
				const auto *transform = store.Get<scene::Transform>(entity);
				const auto *collider = store.Get<scene::Collider>(entity);
				if (slot == staticSlots.end() || transform == nullptr || collider == nullptr) {
					patched = false;
					break;
				}
				const uint32_t at = slot->second;
				const bool firstWrite = movedAt[at] != sync;
				record.clear();
				shape.clear();
				spatial::Proxy proxy;
				(void)WriteEntry(
					proxy, at, record, shape, baked, entity, *transform, *collider, nullptr, 0.0f
				);
				if (staticShapes[at].TouchDisabled != shape.front().TouchDisabled)
					PipelineInternals::ReportState(*world).RestingHolds = false;
				if (firstWrite &&
					!SameEntry(staticRecords[at], staticShapes[at], record.front(), shape.front()))
					disturbed.push_back(entity);
				staticRecords[at] = record.front();
				staticShapes[at] = shape.front();
				movedAt[at] = sync;
				if (staticMoving[at] != 0) {
					kinematic[kinematicAt[at]] = proxy;
					kinematicRefits = kinematicRefits && kinematicIndex.Refit(kinematicAt[at], proxy.Bounds);
					kinematicChanged = true;
				} else if (!staticIndex.Refit(at, proxy.Bounds)) {
					staticMoving[at] = 1;
					kinematicAt[at] = static_cast<uint32_t>(kinematic.size());
					kinematic.push_back(proxy);
					kinematicChanged = true;
					kinematicRefits = false;
				}
			}
			if (patched) {
				if (kinematicChanged && !kinematicRefits) {
					ENGINE_PROFILE_CAT("physics.index-kinematic", core::ProfileCategory::Physics);
					if (world->CellSizeMeasured())
						kinematicIndex.SetCellSize(spatial::SuggestCellSize(kinematic));
					RebuildPhysicsGrid(scope, kinematicIndex, std::span<const spatial::Proxy>(kinematic));
					PipelineInternals::KinematicRebuildCount(*world)++;
				}
				sortDisturbed();
				PipelineInternals::StaticPatchCount(*world)++;
				PipelineInternals::StaticChangeVersion(*world) = store.ChangeVersion();
				return;
			}
		}

		static thread_local std::vector<WatchedEntry> watched;
		WatchSleepers(*world, watched);

		// A rebuild returns every mover to the static grid.
		staticMoving.clear();
		kinematic.clear();
		kinematicAt.clear();
		movedAt.clear();
		kinematicIndex.Clear();

		staticRecords.clear();
		staticShapes.clear();
		staticSlots.clear();

		{
			// Only on a tick where the static set actually changed, which is what
			// makes it worth its own row: a span that is absent from most frames
			// and 4 ms on one of them is exactly what the RMAX column is for.
			ENGINE_PROFILE_CAT("physics.index-static", core::ProfileCategory::Physics);

			// **Sized independently of the dynamic half, because the two hold
			// different things.** A scene's static geometry is walls and floors
			// and its dynamic set is crates and characters; one spacing chosen
			// for the union of them is chosen for neither. Both are queried by
			// the same dynamic proxies, and a query costs what the *index* it
			// walks costs rather than what the querying box is.
			RebuildPhysicsGridGenerated(
				scope,
				staticIndex,
				staticCount,
				[&store, &scope, &staticRecords, &staticShapes, &staticSlots, &admitted, baked](
					std::span<spatial::Proxy> proxies
				) {
					size_t written = 0;
					Scoped(store.Query<const scene::Transform, const scene::Collider>(), scope)
						.Each([&](ecs::Entity entity,
								  const scene::Transform &transform,
								  const scene::Collider &collider) {
							// The per-row question the ECS cannot express as a query term.
							// It costs a sparse-set lookup per collider, and it is paid when
							// the static set changes rather than once a tick.
							if (store.Has<scene::Motion>(entity) || !admitted(entity)) {
								return;
							}
							(void)WriteEntry(
								proxies[written],
								static_cast<uint64_t>(written),
								staticRecords,
								staticShapes,
								baked,
								entity,
								transform,
								collider,
								nullptr,
								0.0f
							);
							staticSlots[entity.Id] = static_cast<uint32_t>(written);
							written++;
						});
				},
				world->CellSizeMeasured()
			);
		}
		const auto byId = [](ecs::Entity a, ecs::Entity b) { return a.Id < b.Id; };
		std::sort(woken.begin(), woken.end(), byId);
		for (const WatchedEntry &was : watched) {
			const auto slot = staticSlots.find(was.Owner.Id);
			// An anchored part that was let go holds nothing up any more, while a
			// sleeper leaves the static set by waking.
			const bool changed =
				slot == staticSlots.end()
					? store.Alive(was.Owner) && store.Has<scene::Motion>(was.Owner) &&
						  !std::binary_search(
							  woken.begin(),
							  woken.end(),
							  PipelineInternals::RestingOwner(*world, was.Owner),
							  byId
						  )
					: !SameEntry(
						  was.Record, was.Placed, staticRecords[slot->second], staticShapes[slot->second]
					  );
			if (changed) disturbed.push_back(was.Owner);
		}
		woken.clear();
		sortDisturbed();
		disturbed.erase(std::unique(disturbed.begin(), disturbed.end()), disturbed.end());
		PipelineInternals::RecheckTouching(*world) = true;
		PipelineInternals::ReportState(*world).RestingHolds = false;
		PipelineInternals::StaticRebuildCount(*world)++;
		PipelineInternals::StaticStale(*world) = false;
		PipelineInternals::StaticChangeVersion(*world) = store.ChangeVersion();
	}
}
