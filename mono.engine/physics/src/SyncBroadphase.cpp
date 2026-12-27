#include "ColliderEntry.hpp"
#include "ObservationInternal.hpp"
#include "PipelineInternals.hpp"
#include "RootScope.hpp"
#include "StaticColliders.hpp"
#include "WorkBudgetInternal.hpp"
#include "WorldResource.hpp"

#include <engine/core/FrameGraph.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/NarrowPhase.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Shapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/spatial/HashGrid.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::physics {

	namespace {
		using LocalColliderCounts = PipelineInternals::LocalColliderCounts;

		LocalColliderCounts WalkLocalColliders(ecs::Store &store, const PhysicsScope &scope) {
			LocalColliderCounts counts;
			size_t walked = 0;
			const auto count = [&](ecs::Entity entity) {
				walked++;
				ChargePhysicsWork(scope, PhysicsWorkStage::BroadphaseSync, 1);
				if (!store.Has<scene::Transform>(entity) || !store.Has<scene::Collider>(entity) ||
					!InScope(store, entity, scope) || store.Has<scene::HostDerived>(entity))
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
			core::FrameGraph::Count(
				"local colliders walked", core::ProfileCategory::Physics, static_cast<double>(walked)
			);
			return counts;
		}

		// The same without the walk while nobody came, went, moved in the tree or
		// changed class. It is charged as the walk was, so a loaded world and the one
		// it was saved from spend alike.
		LocalColliderCounts CountLocalColliders(ecs::Store &store, const PhysicsScope &scope) {
			if (store.AdoptOnly()) return {};
			const ecs::ComponentId classes = ecs::Components::Of<ecs::InstanceClass>();
			const ecs::ComponentId parents = ecs::Components::Of<ecs::Hierarchy>();
			const std::array<uint64_t, 5> key{
				store.Identity(),
				store.LayoutRevision(),
				store.ComponentMutationVersion(classes),
				store.ComponentMutationVersion(parents),
				ecs::Classes::Revision(),
			};
			LocalColliderCounts &kept = PipelineInternals::LocalColliders(*scope.World);
			const bool known = PhysicsWorkActive(scope) && !store.ComponentMutationEscaped(classes) &&
							   !store.ComponentMutationEscaped(parents);
			if (known && kept.Key == key) {
				ChargePhysicsWork(scope, PhysicsWorkStage::BroadphaseSync, kept.Work);
				return kept;
			}
			// A walk nobody charges does not say what one would cost.
			if (!known) return WalkLocalColliders(store, scope);
			const uint64_t before = scope.Budget->Used;
			LocalColliderCounts counts = WalkLocalColliders(store, scope);
			counts.Work = scope.Budget->Used - before;
			counts.Key = key;
			return kept = counts;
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
	}

	// @param pairs Whether `BroadPhase` may be asked for pairs. Without, the
	//              moving colliders always go into the grid: the tree keeps the
	//              pairs of a heap, which costs many grids to find.
	static void IndexColliders(ecs::Store &store, const PhysicsScope &scope, bool pairs) {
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
		if (!pairs) PipelineInternals::DynamicTreeActive(*world) = false;
		const bool treeWasActive = PipelineInternals::DynamicTreeActive(*world);

		// Resolved once for the walk rather than per collider, which is the same
		// decision the solver makes about `scene::SurfaceTable`.
		const scene::ColliderShapes baked(store);
		const LocalColliderCounts localCounts = CountLocalColliders(store, scope);
		// A ViewportFrame root's walks also visit other such roots' rows, so it
		// admits row by row and never takes the positional parallel fill.
		const bool exactRows = scope.Primary;
		const ColliderAdmission admitted{&store, &scope, localCounts.Total};
		// A parked body keeps its velocity and does not move by it, so it closes
		// on nothing this tick.
		const PhysicsWorkBudget *window = scope.Budget;
		const auto moves =
			[window](ecs::Entity entity, const scene::Motion &motion) -> const scene::Motion & {
			static constexpr scene::Motion STILL{};
			return PhysicsBodyParked(window, entity) ? STILL : motion;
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
				pairs && !treeWasActive && PipelineInternals::DynamicTreeSettledFrames(*world) <= 1;
			const bool gatherProxies = pairs ? treeWasActive || tree.ProxyCount() == 0 : dynamicCount == 0;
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
						// The last tick's rows stay until they are written over. Making
						// empty ones first is serial work as large as the fill.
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
											&moves(entities[row], motions[row]),
											deltaSeconds
										);
										dynamicBounds[at] = proxies[at].Bounds;
									}
								},
								DYNAMIC_FILL_GRAIN
							);
						return;
					}
					dynamicRecords.clear();
					dynamicShapes.clear();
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
								&moves(entity, motion),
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
				dynamicRecords.clear();
				dynamicShapes.clear();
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
							&moves(entity, motion),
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
				if (pairs) PipelineInternals::DynamicTreeSettledFrames(*world)--;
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
		// is a subtraction.
		size_t colliders = 0;
		{
			ENGINE_PROFILE_CAT("physics.count-colliders", core::ProfileCategory::Physics);
			colliders =
				CountScoped(
					store, scope, [&] { return store.Query<const scene::Transform, const scene::Collider>(); }
				) -
				localCounts.Total;
		}
		SyncStaticColliders(store, scope, admitted, colliders - dynamicRecords.size(), baked);
	}

	void SyncBroadphase(ecs::Store &store) {
		SyncBroadphase(store, PrimaryScope(store));
	}

	void SyncBroadphase(ecs::Store &store, const PhysicsScope &scope) {
		IndexColliders(store, scope, true);
	}

	void SyncQueryIndex(ecs::Store &store) {
		IndexColliders(store, PrimaryScope(store), false);
	}
}
