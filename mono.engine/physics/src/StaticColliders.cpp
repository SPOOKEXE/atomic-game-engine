#include "StaticColliders.hpp"

#include "ColliderEntry.hpp"
#include "Dispatch.hpp"
#include "PipelineInternals.hpp"
#include "RigidSolverState.hpp"
#include "WorkBudgetInternal.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/spatial/ProxyTree.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <utility>
#include <vector>

namespace engine::physics {

	namespace statics {
		// Loose colliders and skipped grid entries a world may hold before either
		// is weighed against the size of its grid.
		constexpr size_t LOOSE_ALLOWANCE = 1024;

		// A sync that has to put this many slots elsewhere in the index, and at
		// least one for every `BULK_SHARE` in the grid, builds the grid instead. An
		// insert walks and refits a path of the tree, and a grid entry is a few
		// additions, so by then the whole grid is the cheaper of the two. A crater
		// in voxel ground rewrites a fifth of its parts in one tick.
		constexpr size_t BULK_MINIMUM = 256;
		constexpr size_t BULK_SHARE = 8;

		// Rows per worker for a full gather and for filling the grid from it.
		constexpr size_t GATHER_GRAIN = 1024;

		// Held colliders per worker when all are asked whether they still belong, a few
		// lookups in the store each.
		constexpr size_t MEMBER_GRAIN = 256;

		bool ById(ecs::Entity a, ecs::Entity b) {
			return a.Id < b.Id;
		}

		void SortUnique(std::vector<ecs::Entity> &entities) {
			std::sort(entities.begin(), entities.end(), ById);
			entities.erase(std::unique(entities.begin(), entities.end()), entities.end());
		}

		// The colliders of one physics root that cannot move, and one edit of them.
		struct Editor {
			ecs::Store &Store;
			const PhysicsScope &Scope;
			const ColliderAdmission &Admitted;
			const scene::ColliderShapes &Baked;
			// arch-waiver ecs-copy: a view of the root's own state for one sync.
			PhysicsWorld &World;
			std::vector<ColliderRecord> &Records = PipelineInternals::StaticRecords(World);
			std::vector<PlacedCollider> &Shapes = PipelineInternals::StaticShapes(World);
			std::vector<uint32_t> &Places = PipelineInternals::StaticPlaces(World);
			std::vector<uint32_t> &Vacant = PipelineInternals::VacantStatics(World);
			core::IdMap &Slots = PipelineInternals::StaticSlots(World);
			spatial::HashGrid &Grid = PipelineInternals::StaticIndex(World);
			spatial::ProxyTree &Loose = PipelineInternals::LooseStatics(World);
			std::vector<ecs::Entity> &Disturbed = PipelineInternals::Disturbed(World);
			// The slots whose place in the index is owed to `Index`.
			std::vector<uint32_t> &Owed;
			// Whether an edit reached a collider of the set.
			bool Edited = false;
			// How many came, went or are no longer as they were.
			size_t Renewed = 0;

			// Puts one entity right, whatever it was and whatever it is now. Its
			// place in the index waits for `Index`.
			//
			// @return Whether it came or went.
			bool Edit(ecs::Entity entity) {
				// What a destroyed sleeper was asleep with may have been leaning on it.
				if (!Store.Alive(entity)) {
					SleepGroups &sleep = PipelineInternals::Solver(World).Sleep;
					if (const RestingBody *row = sleep.Sleeper(entity)) {
						sleep.Disturb(row->Island);
						sleep.Lift(entity);
					}
				}
				const uint32_t slot = Slots.Find(entity.Id);
				const auto *transform = Store.Get<scene::Transform>(entity);
				const auto *collider = Store.Get<scene::Collider>(entity);
				const bool belongs = transform != nullptr && collider != nullptr &&
									 !Store.Has<scene::Motion>(entity) && InScope(Store, entity, Scope) &&
									 Admitted(entity);
				if (!belongs) {
					if (slot == core::IdMap::NOTHING) return false;
					Edited = true;
					Renewed++;
					Remove(entity, slot);
					return true;
				}
				Edited = true;
				if (slot == core::IdMap::NOTHING) {
					Renewed++;
					Add(entity, *transform, *collider);
					return true;
				}
				Rewrite(entity, slot, *transform, *collider);
				return false;
			}

			// Finds the slots the edits moved a place in the index: one by one in
			// the tree, or in a new grid when there are many.
			void Index() {
				const size_t entering = static_cast<size_t>(
					std::count_if(Owed.begin(), Owed.end(), [this](uint32_t slot) { return !IsLoose(slot); })
				);
				const size_t loose = Loose.ProxyCount() + entering;
				// Entries of the grid that no longer stand for anything.
				const size_t skipped = Grid.ProxyCount() - (Records.size() - Vacant.size() - loose);
				const size_t allowed = std::max(LOOSE_ALLOWANCE, Grid.ProxyCount() / 2);
				const bool many =
					Owed.size() >= BULK_MINIMUM && Owed.size() * BULK_SHARE >= Grid.ProxyCount();
				if (many || loose > allowed || skipped > allowed) {
					ENGINE_DELTA_ROWS("physics.broadphase.still.grid", Records.size(), Owed.size());
					Settle();
					return;
				}
				if (Owed.empty()) return;
				ENGINE_PROFILE_CAT("physics.statics-loose", core::ProfileCategory::Physics);
				for (const uint32_t slot : Owed) {
					const spatial::Proxy proxy = ProxyOf(slot);
					if (IsLoose(slot))
						Loose.Move(Places[slot], proxy);
					else
						Places[slot] = Loose.Insert(proxy);
				}
			}

			// Builds the grid over every collider held, with no slot vacant and
			// none loose.
			void Settle() {
				ENGINE_PROFILE_CAT("physics.index-static", core::ProfileCategory::Physics);
				CloseGaps();
				// Sized by what it holds and not by the moving half, because walls
				// and floors are not the size of crates.
				RebuildResidentGrid(
					Scope,
					Grid,
					Records.size(),
					[this](std::span<spatial::Proxy> proxies) {
						parallel::Jobs::For(proxies.size(), GATHER_GRAIN, [&](size_t begin, size_t end) {
							for (size_t slot = begin; slot < end; slot++)
								proxies[slot] = ProxyOf(slot);
						});
					},
					parallel::Jobs::WorkerCount() != 0 ? GRID_DISPATCHER
													   : spatial::HashGrid::RangeDispatcher{},
					World.CellSizeMeasured()
				);
				// A parallel build's scratch is as large as the grid and seldom used here.
				if (Records.size() >= spatial::HashGrid::PARALLEL_MINIMUM_PROXIES) Grid.ReleaseSpare();
				Places.assign(Records.size(), STATIC_IN_GRID);
				Loose.Clear();
				PipelineInternals::StaticRebuildCount(World)++;
			}

		  private:
			spatial::Proxy ProxyOf(size_t slot) const {
				return spatial::Proxy{slot, ShapeReach(Shapes[slot].Shape), Records[slot].Layer};
			}

			// Whether a slot is a leaf of the tree.
			bool IsLoose(uint32_t slot) const {
				return Places[slot] != STATIC_IN_GRID && Places[slot] != STATIC_VACANT;
			}

			void Add(ecs::Entity entity, const scene::Transform &transform, const scene::Collider &collider) {
				uint32_t slot = static_cast<uint32_t>(Records.size());
				if (!Vacant.empty()) {
					slot = Vacant.back();
					Vacant.pop_back();
				} else {
					Places.push_back(STATIC_VACANT);
				}
				spatial::Proxy proxy;
				(void)WriteEntry(
					proxy, slot, Records, Shapes, Baked, entity, transform, collider, nullptr, 0.0f
				);
				Slots.Set(entity.Id, slot);
				Owed.push_back(slot);
			}

			void Remove(ecs::Entity entity, uint32_t slot) {
				// An anchored part that was let go holds nothing up any more. A
				// sleeper leaves by waking, which disturbs nobody by itself.
				if (Store.Has<scene::Motion>(entity) && !std::binary_search(
															PipelineInternals::Woken(World).begin(),
															PipelineInternals::Woken(World).end(),
															PipelineInternals::RestingOwner(World, entity),
															ById
														))
					Disturbed.push_back(entity);
				if (IsLoose(slot)) Loose.Remove(Places[slot]);
				Places[slot] = STATIC_VACANT;
				Records[slot] = ColliderRecord{};
				Shapes[slot] = PlacedCollider{};
				Slots.Erase(entity.Id);
				Vacant.push_back(slot);
			}

			void Rewrite(
				ecs::Entity entity,
				uint32_t slot,
				const scene::Transform &transform,
				const scene::Collider &collider
			) {
				const ColliderRecord wasRecord = Records[slot];
				const PlacedCollider was = Shapes[slot];
				spatial::Proxy proxy;
				(void)WriteEntry(
					proxy, slot, Records, Shapes, Baked, entity, transform, collider, nullptr, 0.0f
				);
				if (was.TouchDisabled != Shapes[slot].TouchDisabled)
					PipelineInternals::Solver(World).Rest.Released.push_back(entity);
				if (!SameEntry(wasRecord, was, Records[slot], Shapes[slot])) {
					Disturbed.push_back(entity);
					Renewed++;
				}
				if (!IsLoose(slot)) {
					if (wasRecord.Layer != Records[slot].Layer || !Grid.Refit(slot, proxy.Bounds))
						Owed.push_back(slot);
					return;
				}
				// One that stays near where the tree has it costs a copy. One that
				// leaves is linked anew, which is an insert.
				constexpr float ROOM = spatial::ProxyTree::FAT_MARGIN;
				const core::Vector3 room{ROOM, ROOM, ROOM};
				const core::AABB &held = Loose.At(Places[slot]).Bounds;
				const core::AABB reach{held.Minimum - room, held.Maximum + room};
				if (reach.Contains(proxy.Bounds.Minimum) && reach.Contains(proxy.Bounds.Maximum))
					Loose.Move(Places[slot], proxy);
				else
					Owed.push_back(slot);
			}

			// Moves the last colliders into the vacant slots, so the grid's rows
			// and the slots are one numbering.
			void CloseGaps() {
				std::sort(Vacant.begin(), Vacant.end());
				size_t last = Records.size(), left = Vacant.size();
				for (size_t at = 0; at < left; at++) {
					// The gaps at the very end only need cutting off.
					while (left > at && Vacant[left - 1] + 1 == last) {
						left--;
						last--;
					}
					if (at == left) break;
					const uint32_t slot = Vacant[at];
					last--;
					Records[slot] = Records[last];
					Shapes[slot] = Shapes[last];
					Slots.Set(Records[slot].Owner.Id, slot);
				}
				Records.resize(last);
				Shapes.resize(last);
				Vacant.clear();
			}
		};

		// The old entries of the colliders a fresh gather has to compare: the
		// sleepers, and whatever touches one.
		struct WatchedEntry {
			ecs::Entity Owner;
			ColliderRecord Record;
			PlacedCollider Placed;
		};

		void WatchSleepers(PhysicsWorld &world, std::vector<WatchedEntry> &watched) {
			watched.clear();
			if (world.SleepingBodies() == 0) return;
			std::vector<ecs::Entity> owners;
			for (const RestingBody &body : world.Sleepers())
				if (body.Owner != ecs::NULL_ENTITY) owners.push_back(body.Owner);
			for (const CandidatePair &pair : PipelineInternals::TouchingLast(world)) {
				owners.push_back(pair.A);
				owners.push_back(pair.B);
			}
			const PairLinks &still = PipelineInternals::Solver(world).Rest.Pairs;
			for (uint32_t slot = 0; slot < still.Slots(); slot++) {
				if (still.A(slot) == ecs::NULL_ENTITY) continue;
				owners.push_back(still.A(slot));
				owners.push_back(still.B(slot));
			}
			SortUnique(owners);
			for (const ecs::Entity owner : owners) {
				const uint32_t slot = PipelineInternals::StaticSlots(world).Find(owner.Id);
				if (slot == core::IdMap::NOTHING) continue;
				watched.push_back(
					WatchedEntry{
						owner,
						PipelineInternals::StaticRecords(world)[slot],
						PipelineInternals::StaticShapes(world)[slot],
					}
				);
			}
		}

		// Reads every static collider of the root again, for a world that was just
		// loaded, shifted or had its shapes baked anew.
		void GatherAll(Editor &editor, size_t expected) {
			ecs::Store &store = editor.Store;
			std::vector<WatchedEntry> watched;
			WatchSleepers(editor.World, watched);

			ENGINE_PROFILE_CAT("physics.statics-gather", core::ProfileCategory::Physics);
			ENGINE_DELTA("physics.broadphase.still.gather");
			editor.Records.clear();
			editor.Shapes.clear();
			editor.Vacant.clear();
			editor.Slots.Clear();
			editor.Records.reserve(expected);
			editor.Shapes.reserve(expected);
			editor.Slots.Reserve(expected);
			const auto rows = [&] {
				return store.Query<const scene::Transform, const scene::Collider>().Without<scene::Motion>();
			};
			const auto write = [&](size_t slot,
								   ecs::Entity entity,
								   const scene::Transform &transform,
								   const scene::Collider &collider) {
				spatial::Proxy proxy;
				(void)WriteEntry(
					proxy,
					slot,
					editor.Records,
					editor.Shapes,
					editor.Baked,
					entity,
					transform,
					collider,
					nullptr,
					0.0f
				);
			};
			if (editor.Scope.Primary && editor.Admitted.Local == 0) {
				// Every row the walk visits belongs, so its place in the walk is its
				// slot and workers write the arrays the walk below would.
				const size_t count = Scoped(rows(), editor.Scope).Count();
				editor.Records.resize(count);
				editor.Shapes.resize(count);
				Scoped(rows(), editor.Scope)
					.EachBatchEntitiesParallel(
						[&](size_t first,
							size_t run,
							const ecs::Entity *entities,
							const scene::Transform *transforms,
							const scene::Collider *colliders) {
							for (size_t row = 0; row < run; row++)
								write(first + row, entities[row], transforms[row], colliders[row]);
						},
						GATHER_GRAIN
					);
			} else {
				Scoped(rows(), editor.Scope)
					.Each([&](ecs::Entity entity,
							  const scene::Transform &transform,
							  const scene::Collider &collider) {
						if (editor.Admitted(entity))
							write(editor.Records.size(), entity, transform, collider);
					});
			}
			for (size_t slot = 0; slot < editor.Records.size(); slot++)
				editor.Slots.Set(editor.Records[slot].Owner.Id, static_cast<uint32_t>(slot));
			editor.Settle();

			const std::vector<ecs::Entity> &woken = PipelineInternals::Woken(editor.World);
			for (const WatchedEntry &was : watched) {
				const uint32_t slot = editor.Slots.Find(was.Owner.Id);
				const bool changed =
					slot == core::IdMap::NOTHING
						? store.Has<scene::Motion>(was.Owner) &&
							  !std::binary_search(
								  woken.begin(),
								  woken.end(),
								  PipelineInternals::RestingOwner(editor.World, was.Owner),
								  ById
							  )
						: !SameEntry(was.Record, was.Placed, editor.Records[slot], editor.Shapes[slot]);
				if (changed) editor.Disturbed.push_back(was.Owner);
			}
		}

		// Whether an entity is a standing collider of the root, whoever may own it.
		bool StandsHere(const Editor &editor, ecs::Entity entity) {
			const ecs::Store &store = editor.Store;
			return store.Has<scene::Transform>(entity) && store.Has<scene::Collider>(entity) &&
				   !store.Has<scene::Motion>(entity) && InScope(store, entity, editor.Scope);
		}

		// Tells which colliders are a viewer's own. Without a mark of its own a part is
		// one by its class or by its parent, so it is what the sibling before it was, and
		// nearly none takes the lock of the class table.
		struct SiblingLocality {
			const ecs::Store &Store;
			ecs::ClassId Class = {};
			ecs::Entity Parent = ecs::NULL_ENTITY;
			bool Known = false;
			bool Own = false;

			bool IsOwn(ecs::Entity entity) {
				if (Store.Has<scene::HostDerived>(entity)) return false;
				if (Store.Has<ecs::ClientLocal>(entity)) return true;
				const ecs::ClassId kind = Store.ClassOf(entity);
				const ecs::Entity parent = Store.ParentOf(entity);
				if (!Known || kind != Class || parent != Parent) {
					Class = kind;
					Parent = parent;
					Known = true;
					Own = ecs::IsClientLocalInstance(Store, entity);
				}
				return Own;
			}
		};

		// Lists the colliders held that no longer belong. With those gone and the count
		// right, the set is the same set, however the tree of instances around it was
		// relinked.
		void ListStrays(const Editor &editor, std::vector<ecs::Entity> &changed) {
			// Few at a time, and the caller sorts what is listed, so the order is free.
			std::mutex guard;
			parallel::Jobs::For(editor.Records.size(), MEMBER_GRAIN, [&](size_t begin, size_t end) {
				SiblingLocality locality{.Store = editor.Store};
				for (size_t slot = begin; slot < end; slot++) {
					const ecs::Entity owner = editor.Records[slot].Owner;
					if (owner == ecs::NULL_ENTITY) continue;
					if (StandsHere(editor, owner) && (editor.Admitted.Local == 0 || !locality.IsOwn(owner)))
						continue;
					const std::lock_guard<std::mutex> held(guard);
					changed.push_back(owner);
				}
			});
		}

		// Adds the still colliders that were given another friction, density or material to
		// `Disturbed`: what is asleep on them may slide now, or tip. Nothing of that is in the
		// index, so none of them is edited.
		void ListRegripped(Editor &editor) {
			static const core::Name reader("physics.statics.surfaces");
			const std::array subjects{
				ecs::Components::Of<scene::PhysicsProperties>(),
				ecs::Components::Of<scene::Surface>(),
			};
			const auto list = [&](ecs::Entity entity, const auto &...) {
				if (editor.Slots.Contains(entity.Id)) editor.Disturbed.push_back(entity);
			};
			static thread_local std::vector<ecs::Entity> cleared;
			// The first look of a world has nothing to compare with.
			if (editor.Scope.Primary &&
				ecs::TakeMembership(
					editor.Store, reader, subjects, cleared, subjects, ecs::Components::Of<scene::Motion>()
				))
				for (const ecs::Entity entity : cleared)
					list(entity);
			// A host that never clears its marks shows every row it ever wrote.
			const uint64_t version = editor.Store.ComponentChangeVersion<scene::PhysicsProperties>() +
									 editor.Store.ComponentChangeVersion<scene::Surface>();
			if (version == std::exchange(PipelineInternals::StaticSurfaceVersion(editor.World), version))
				return;
			editor.Store.EachChanged<const scene::PhysicsProperties>(list);
			editor.Store.EachChanged<const scene::Surface>(list);
		}

		// Adds the still colliders written since the last sync to `changed`.
		//
		// `Store::ChangeVersion` moves only for a write through `Set` to an
		// observed component, so an unchanged counter is nothing to look at.
		// **A consumer calling `Store::MarkAllChanged<Transform>` every tick
		// defeats that**, because the claim covers the anchored rows too. It is
		// why `IntegrateMotion` does not make it.
		void ListWritten(Editor &editor, std::vector<ecs::Entity> &changed) {
			ecs::Store &store = editor.Store;
			const uint64_t version = store.ChangeVersion();
			if (version == PipelineInternals::StaticChangeVersion(editor.World)) return;
			PipelineInternals::StaticChangeVersion(editor.World) = version;
			const size_t before = changed.size();
			// A row with a `Motion` is in the other index, and one with no
			// `Collider`, a camera in orbit, is in neither.
			const auto list = [&](ecs::Entity entity, const auto &) {
				if (store.Has<scene::Collider>(entity) && !store.Has<scene::Motion>(entity) &&
					InScope(store, entity, editor.Scope))
					changed.push_back(entity);
			};
			store.EachChanged<const scene::Transform>(list);
			store.EachChanged<const scene::Collider>(list);
			ChargePhysicsWork(editor.Scope, PhysicsWorkStage::BroadphaseSync, changed.size() - before);
		}

		// Lists what a write to the tree of instances may have put out of the set. None
		// is out of Workspace's while no collider is a viewer's own. What came into the
		// set by such a write shows in the count.
		void ListDisowned(Editor &editor, size_t local, std::vector<ecs::Entity> &changed) {
			size_t &before = PipelineInternals::StaticLocals(editor.World);
			const bool asks = !editor.Scope.Primary || local != 0 || before != 0;
			const bool counted = before != local;
			before = local;
			if (!asks) return;
			bool moved = counted;
			editor.Store.EachChanged<const ecs::Hierarchy>([&](ecs::Entity, const ecs::Hierarchy &) {
				moved = true;
			});
			editor.Store.EachChanged<const ecs::ClientLocal>([&](ecs::Entity, const ecs::ClientLocal &) {
				moved = true;
			});
			if (!moved) return;
			// One a row, and one more where it is asked whose the row is.
			const size_t rows = editor.Records.size() - editor.Vacant.size();
			ChargePhysicsWork(
				editor.Scope,
				PhysicsWorkStage::BroadphaseSync,
				editor.Records.size() + (local != 0 ? rows : 0)
			);
			ENGINE_PROFILE_CAT("physics.statics-members", core::ProfileCategory::Physics);
			ENGINE_DELTA_ROWS("physics.broadphase.still.members", editor.Records.size(), counted ? 1 : 0);
			ListStrays(editor, changed);
		}

		// The names the journal knows Workspace and all of the frames by.
		const core::Name &WorkspaceReader() {
			static const core::Name name("physics.statics");
			return name;
		}
		const core::Name &RootsReader() {
			static const core::Name name("physics.roots.statics");
			return name;
		}

		// Writes made since the last step and cleared by the host before this
		// one, a script's or a listener's, are in the list too.
		bool TakeListed(ecs::Store &store, const core::Name &reader, std::vector<ecs::Entity> &changed) {
			const std::array subjects{
				ecs::Components::Of<scene::Transform>(),
				ecs::Components::Of<scene::Collider>(),
				ecs::Components::Of<scene::Motion>(),
				ecs::Components::Of<scene::OutsideWorld>(),
				ecs::Components::Of<scene::PhysicsRootMember>(),
			};
			return ecs::TakeMembership(
				store, reader, subjects, changed, std::span(subjects).first(2), subjects[2]
			);
		}

		// Whether `changed` holds all that happened to this root's colliders.
		bool TakeChanges(Editor &editor, std::vector<ecs::Entity> &changed) {
			changed.clear();
			if (editor.Scope.Primary) return TakeListed(editor.Store, WorkspaceReader(), changed);
			if (editor.Scope.Changed == nullptr) return false;
			// Most of the list is Workspace's or another frame's.
			for (const ecs::Entity entity : *editor.Scope.Changed)
				if (editor.Slots.Contains(entity.Id) || InScope(editor.Store, entity, editor.Scope))
					changed.push_back(entity);
			return true;
		}
	}

	void TakeRootStatics(ecs::Store &store, PhysicsRootWorlds &roots) {
		if (statics::TakeListed(store, statics::RootsReader(), roots.Changed)) {
			statics::SortUnique(roots.Changed);
			return;
		}
		for (auto &[id, state] : roots.Roots)
			PipelineInternals::StaticStale(state.World) = true;
	}

	void ForgetRootStatics(ecs::Store &store) {
		if (auto *journal = store.ResourceMutable<ecs::MembershipJournal>())
			std::erase_if(journal->Readers, [](const ecs::MembershipJournal::Reader &reader) {
				return reader.Name == statics::RootsReader();
			});
	}

	bool ClientLocalForPhysics(ecs::Store &store, const PhysicsScope &scope, ecs::Entity entity) {
		// ECS already caps this locality kernel's ancestry depth. Preserve its
		// marker and RuntimeLocal rules rather than copying them here.
		ChargePhysicsWork(scope, PhysicsWorkStage::BroadphaseSync, 1);
		if (store.Has<scene::HostDerived>(entity)) return false;
		return ecs::IsClientLocalInstance(store, entity);
	}

	void SyncStaticColliders(
		ecs::Store &store,
		const PhysicsScope &scope,
		const ColliderAdmission &admitted,
		size_t expected,
		const scene::ColliderShapes &baked
	) {
		ENGINE_PROFILE_CAT("physics.sync-statics", core::ProfileCategory::Physics);
		PhysicsWorld &world = *scope.World;
		static thread_local std::vector<uint32_t> owed;
		owed.clear();
		statics::Editor editor{
			.Store = store, .Scope = scope, .Admitted = admitted, .Baked = baked, .World = world, .Owed = owed
		};
		editor.Disturbed.clear();
		std::vector<ecs::Entity> &woken = PipelineInternals::Woken(world);
		statics::SortUnique(woken);

		// Fitted anew and not written, so no change record lists them. One that is
		// not this root's is left alone below.
		const std::vector<ecs::Entity> reshaped = std::exchange(PipelineInternals::Reshaped(world), {});

		static thread_local std::vector<ecs::Entity> changed;
		statics::ListRegripped(editor);
		bool whole = !statics::TakeChanges(editor, changed) || PipelineInternals::StaticStale(world);
		// What was taken is lost if a work limit ends this step half way, and the
		// next one then has to look at everything.
		PipelineInternals::StaticStale(world) = true;
		statics::ListDisowned(editor, admitted.Local, changed);
		bool membership = whole;
		if (!whole) {
			const size_t moved = changed.size();
			ChargePhysicsWork(scope, PhysicsWorkStage::BroadphaseSync, moved);
			{
				ENGINE_PROFILE_CAT("physics.statics-list", core::ProfileCategory::Physics);
				statics::ListWritten(editor, changed);
				changed.insert(changed.end(), reshaped.begin(), reshaped.end());
				statics::SortUnique(changed);
			}
			{
				ENGINE_PROFILE_CAT("physics.statics-edit", core::ProfileCategory::Physics);
				for (const ecs::Entity entity : changed)
					membership = editor.Edit(entity) || membership;
			}
			core::FrameGraph::Count(
				"still colliders looked at",
				core::ProfileCategory::Physics,
				static_cast<double>(changed.size())
			);
			whole = world.StaticColliders() != expected;
			if (!whole) {
				if (editor.Edited) PipelineInternals::StaticPatchCount(world)++;
				if (!changed.empty())
					ENGINE_DELTA_ROWS("physics.broadphase.still.edit", changed.size(), editor.Renewed);
				editor.Index();
			}
		}
		if (whole) {
			SweepSleepers(store, PipelineInternals::Solver(world));
			statics::GatherAll(editor, expected);
			PipelineInternals::StaticChangeVersion(world) = store.ChangeVersion();
			PipelineInternals::Solver(world).Rest.ReleasedAll = true;
			membership = true;
		}
		woken.clear();
		statics::SortUnique(editor.Disturbed);
		if (membership) PipelineInternals::RecheckTouching(world) = true;
		PipelineInternals::StaticStale(world) = false;
	}
}
