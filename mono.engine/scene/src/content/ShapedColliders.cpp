#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/content/FittedShapes.hpp>
#include <engine/scene/content/ShapedColliders.hpp>
#include <engine/scene/editable/EditableMesh.hpp>

#include <algorithm>
#include <array>
#include <span>
#include <unordered_set>
#include <utility>

namespace engine::scene {

	void ShapedColliders::Use(core::Name compound, bool more) {
		uint32_t &uses = Uses[compound];
		uses += more ? 1 : -1;
		if (uses != (more ? 1u : 0u)) return;
		if (!more) Uses.erase(compound);
		CompoundsMoved = true;
	}

	void ShapedColliders::Count(const Row &row, bool more) {
		if (row.Mesh == 0) return;
		const auto step = [more](uint32_t &uses) { uses += more ? 1 : -1; };
		Wish &wish = Wishes[row.Mesh];
		step(wish.Owners);
		if (!row.Rooted) step(wish.Resident);
		if (row.Asks) {
			step(wish.Shapes);
			if (row.Hull) step(wish.Hulls);
			if (row.Compound) step(wish.Compounds);
		}
		CutTouched = CutTouched || wish.Splits || row.Cell;
		Touched.push_back(row.Mesh);
	}

	void ShapedColliders::Look(const ecs::Store &store, ecs::Entity entity) {
		const Collider *collider = store.Alive(entity) ? store.Get<Collider>(entity) : nullptr;
		const uint32_t place = Places.Find(entity.Id);
		const Row was = place != core::IdMap::NOTHING ? Rows[place] : Row{};
		Row now;
		if (collider != nullptr && collider->Geometry.IsValid() && NamesBakedShape(collider->Shape) &&
			!store.Has<OutsideWorld>(entity)) {
			now.Owner = entity;
			now.Geometry = collider->Geometry;
			now.Compound = collider->Shape == ShapeKind::Compound;
			if (EditableMeshInstanceOf(collider->Geometry, now.Mesh)) {
				now.Hull = collider->Shape == ShapeKind::Hull;
				now.Rooted = store.Has<PhysicsRootMember>(entity);
				now.Cell = store.Has<SplitCollisionCell>(entity);
				// Without any of the three nothing can collide with, touch or query it.
				const bool met = !collider->Trigger || !collider->TouchDisabled;
				now.Waits = met && !collider->CanQuery && !store.Has<Motion>(entity);
				// One that waited goes on as it was until `Meet` looks for bodies.
				now.Asks =
					now.Waits ? was.Waits && was.Asks && was.Mesh == now.Mesh : met || collider->CanQuery;
			}
		}
		const bool listed = now.Mesh != 0 || now.Compound;
		if (!listed) now = Row{};
		if (const Wish *wish = WishOf(now.Mesh); wish != nullptr && wish->Splits) CutTouched = true;
		if (now == was) return;

		WaitingMoved = WaitingMoved || was.Waits != now.Waits;
		CompoundOwnersMoved = CompoundOwnersMoved || was.Compound != now.Compound;
		if (was.Compound != now.Compound || was.Geometry != now.Geometry) {
			if (now.Compound) Use(now.Geometry, true);
			if (was.Compound) Use(was.Geometry, false);
		}
		Count(now, true);
		Count(was, false);
		if (place != core::IdMap::NOTHING) {
			Rows[place] = now;
			if (listed) return;
			Places.Erase(entity.Id);
			Vacant.push_back(place);
			return;
		}
		uint32_t fresh = static_cast<uint32_t>(Rows.size());
		if (Vacant.empty()) {
			Rows.push_back(now);
		} else {
			fresh = Vacant.back();
			Vacant.pop_back();
			Rows[fresh] = now;
		}
		Places.Set(entity.Id, fresh);
	}

	// Puts the touched wishes right and lists their meshes to be looked at.
	void ShapedColliders::Reckon(const ecs::Store &store) {
		if (Touched.empty()) return;
		const auto unique = [](std::vector<uint64_t> &meshes) {
			std::ranges::sort(meshes);
			const auto rest = std::ranges::unique(meshes);
			meshes.erase(rest.begin(), rest.end());
		};
		unique(Touched);
		for (const uint64_t id : Touched) {
			const auto found = Wishes.find(id);
			if (found == Wishes.end()) continue;
			Wish &wish = found->second;
			const ecs::Entity instance{id};
			const EditableMesh *mesh =
				wish.Owners != 0 && store.Alive(instance) ? store.Get<EditableMesh>(instance) : nullptr;
			const bool splits = mesh != nullptr && EditableMeshSplitsCollision(store, instance, *mesh);
			// A mesh that splits collides through its cells, which count as theirs.
			const uint64_t elements = mesh != nullptr && !splits && wish.Resident != 0
										  ? mesh->Positions.size() + mesh->Indices.size()
										  : 0;
			CutsRelisted = CutsRelisted || splits || wish.Splits;
			CutTouched = CutTouched || splits || wish.Splits;
			Elements += elements - wish.Elements;
			wish.Elements = elements;
			wish.Splits = splits;
			if (wish.Owners == 0) Wishes.erase(found);
		}
		UnsettledMeshes.insert(UnsettledMeshes.end(), Touched.begin(), Touched.end());
		unique(UnsettledMeshes);
		Touched.clear();
	}

	// Lists the meshes whose baked shape somebody else wrote.
	void ShapedColliders::ListReshaped(const CollisionShapes *shapes) {
		const uint64_t edition = shapes != nullptr ? shapes->Edition() : 0;
		if (edition == ShapesEdition) return;
		static thread_local std::vector<core::Name> names;
		names.clear();
		if (shapes != nullptr && ShapesEdition != 0 && shapes->ChangedSince(ShapesEdition, names)) {
			for (const core::Name name : names) {
				uint64_t mesh = 0;
				if (EditableMeshInstanceOf(name, mesh) && Wishes.contains(mesh)) Touched.push_back(mesh);
			}
		} else {
			for (const auto &[mesh, wish] : Wishes)
				Touched.push_back(mesh);
		}
		ShapesEdition = edition;
	}

	void ShapedColliders::Relist() {
		const auto list = [this](std::vector<ecs::Entity> &owners, const auto &listed) {
			owners.clear();
			for (const Row &row : Rows)
				if (listed(row)) owners.push_back(row.Owner);
			std::ranges::sort(owners, {}, &ecs::Entity::Id);
		};
		if (CutsRelisted)
			list(CutList, [this](const Row &row) { return row.Mesh != 0 && Wishes.at(row.Mesh).Splits; });
		if (WaitingMoved) list(WaitingList, [](const Row &row) { return row.Waits; });
		if (CompoundOwnersMoved) list(CompoundOwnerList, [](const Row &row) { return row.Compound; });
		if (CompoundsMoved) {
			CompoundsMadeAt = 0;
			CompoundList.clear();
			for (const auto &[name, uses] : Uses)
				CompoundList.push_back(name);
			// By text: the number behind a name depends on what this process
			// interned first.
			std::ranges::sort(CompoundList, {}, [](core::Name name) { return name.Text(); });
		}
		CutsRelisted = WaitingMoved = CompoundsMoved = CompoundOwnersMoved = false;
	}

	void ShapedColliders::Sync(ecs::Store &store) {
		static const core::Name reader("scene.shaped-colliders");
		const std::array subjects{
			ecs::Components::Of<Collider>(),
			ecs::Components::Of<EditableMesh>(),
			ecs::Components::Of<OutsideWorld>(),
			ecs::Components::Of<Motion>(),
			ecs::Components::Of<PhysicsRootMember>(),
			ecs::Components::Of<SplitCollisionCell>(),
		};
		const std::span written = std::span(subjects).first(Versions.size());
		static thread_local std::vector<ecs::Entity> changed;
		const bool observed = store.Observed<Collider>() && store.Observed<EditableMesh>();
		const bool listed = observed && ecs::TakeMembership(store, reader, subjects, changed, written);
		if (listed && Gathered) {
			const auto look = [&](std::span<const ecs::Entity> entities) {
				for (const ecs::Entity entity : entities) {
					Look(store, entity);
					if (Wishes.contains(entity.Id)) Touched.push_back(entity.Id);
				}
			};
			look(changed);
			if (store.ComponentChangeVersion<Collider>() != Versions[0])
				look(store.ChangedEntitiesOf<Collider>());
			if (store.ComponentChangeVersion<EditableMesh>() != Versions[1])
				look(store.ChangedEntitiesOf<EditableMesh>());
		} else {
			*this = ShapedColliders{};
			CutsRelisted = WaitingMoved = CompoundsMoved = CompoundOwnersMoved = true;
			store.Query<const Collider>().Without<OutsideWorld>().Each([&](ecs::Entity entity,
																		   const Collider &collider) {
				if (collider.Geometry.IsValid()) Look(store, entity);
			});
			// Shapes baked for a world that was put in the place of another are let go.
			if (const auto *ledger = store.Resource<EditableMeshCollision>())
				for (const EditableMeshCollision::Baked &row : ledger->Rows)
					UnsettledMeshes.push_back(row.Instance);
			Gathered = true;
		}
		Versions = {store.ComponentChangeVersion<Collider>(), store.ComponentChangeVersion<EditableMesh>()};
		ListReshaped(CollisionShapesOf(store));
		Reckon(store);
		Relist();
	}

	const ShapedColliders::Wish *ShapedColliders::WishOf(uint64_t mesh) const {
		const auto found = Wishes.find(mesh);
		return found != Wishes.end() ? &found->second : nullptr;
	}

	void
	ShapedColliders::OwnersOf(std::span<const core::Name> geometry, std::vector<ecs::Entity> &owners) const {
		const std::unordered_set<core::Name> asked(geometry.begin(), geometry.end());
		for (const Row &row : Rows)
			if (row.Owner != ecs::NULL_ENTITY && asked.contains(row.Geometry)) owners.push_back(row.Owner);
	}

	void ShapedColliders::Settle(std::vector<uint64_t> still, uint64_t shapes) {
		UnsettledMeshes = std::move(still);
		ShapesEdition = shapes;
	}

	void ShapedColliders::Meet(ecs::Store &store) {
		if (WaitingList.empty()) return;
		// The margin covers more than a tick of travel at walking and falling speeds,
		// so a shape exists before the first contact it could take part in.
		constexpr float MOVER_MARGIN = 4.0f;
		constexpr float MOVER_LOOKAHEAD_SECONDS = 0.25f;
		// Past this many movers the pairwise test would cost more than the
		// bakes it avoids, so contact-only colliders are baked up front.
		constexpr size_t MOVER_LIMIT = 256;
		const auto boundsOf = [&](ecs::Entity entity, const Transform &at, const Collider &collider) {
			const Bounds *bounds = store.Get<Bounds>(entity);
			return core::OrientedBoxBounds(
				at.Frame, bounds != nullptr ? bounds->HalfExtent : collider.Extent * 0.5f
			);
		};
		static thread_local std::vector<core::AABB> movers;
		movers.clear();
		bool many = false;
		// A body in storage is never moved, so it is never a mover.
		store.Query<const Collider, const Transform, const Motion>().Without<OutsideWorld>().Each(
			[&](
				ecs::Entity entity, const Collider &collider, const Transform &transform, const Motion &motion
			) {
				if (many) return;
				if (movers.size() == MOVER_LIMIT) {
					many = true;
					return;
				}
				const core::AABB box = boundsOf(entity, transform, collider);
				const float reach = MOVER_MARGIN + motion.Linear.Magnitude() * MOVER_LOOKAHEAD_SECONDS;
				const core::Vector3 margin{reach, reach, reach};
				movers.push_back(core::AABB{box.Minimum - margin, box.Maximum + margin});
			}
		);
		for (const ecs::Entity entity : WaitingList) {
			Row &row = Rows[Places.Find(entity.Id)];
			const Transform *transform = store.Get<Transform>(entity);
			bool asks = transform != nullptr && many;
			if (transform != nullptr && !many && !movers.empty()) {
				const core::AABB box = boundsOf(entity, *transform, *store.Get<Collider>(entity));
				asks =
					std::ranges::any_of(movers, [&](const core::AABB &mover) { return mover.Overlaps(box); });
			}
			if (asks == row.Asks) continue;
			const Row was = row;
			row.Asks = asks;
			Count(row, true);
			Count(was, false);
		}
		Reckon(store);
	}

	namespace {
		ShapedColliders &Synced(ecs::Store &store, bool met) {
			if (!store.HasResource<ShapedColliders>()) store.SetResource(ShapedColliders{});
			// Taken out while it reads the world: the journal may be a new resource,
			// and adding one may move this.
			ShapedColliders lists = std::move(*store.ResourceMutable<ShapedColliders>());
			lists.Sync(store);
			if (met) lists.Meet(store);
			ShapedColliders &held = *store.ResourceMutable<ShapedColliders>();
			held = std::move(lists);
			return held;
		}
	}

	const ShapedColliders &ShapedCollidersOf(ecs::Store &store) {
		return Synced(store, false);
	}

	ShapedColliders &ShapedCollidersMet(ecs::Store &store) {
		return Synced(store, true);
	}

	void RegisterShapedColliders() {
		ecs::Components::Register<ShapedColliders>(
			"scene.ShapedColliders",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				for (size_t at = 0; at < count; at++)
					static_cast<ShapedColliders *>(destination)[at] = ShapedColliders{};
			}
		);
	}
}
