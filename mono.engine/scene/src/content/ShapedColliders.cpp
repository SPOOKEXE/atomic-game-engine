#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/content/ShapedColliders.hpp>
#include <engine/scene/editable/EditableMesh.hpp>

#include <algorithm>
#include <array>

namespace engine::scene {

	void ShapedColliders::Use(core::Name compound, bool more) {
		uint32_t &uses = Uses[compound];
		uses += more ? 1 : -1;
		if (uses != (more ? 1u : 0u)) return;
		if (!more) Uses.erase(compound);
		CompoundsMoved = true;
	}

	void ShapedColliders::Look(const ecs::Store &store, ecs::Entity entity) {
		const Collider *collider = store.Alive(entity) ? store.Get<Collider>(entity) : nullptr;
		Row now;
		if (collider != nullptr && collider->Geometry.IsValid() && !store.Has<OutsideWorld>(entity) &&
			(collider->Shape == ShapeKind::Mesh || collider->Shape == ShapeKind::Hull ||
			 collider->Shape == ShapeKind::Compound)) {
			uint64_t instance = 0;
			now.Owner = entity;
			now.Geometry = collider->Geometry;
			now.Editable = EditableMeshInstanceOf(collider->Geometry, instance);
			now.Compound = collider->Shape == ShapeKind::Compound;
		}
		const bool listed = now.Editable || now.Compound;
		const uint32_t place = Places.Find(entity.Id);
		if (place == core::IdMap::NOTHING) {
			if (!listed) return;
			uint32_t fresh = static_cast<uint32_t>(Rows.size());
			if (Vacant.empty()) {
				Rows.push_back(now);
			} else {
				fresh = Vacant.back();
				Vacant.pop_back();
				Rows[fresh] = now;
			}
			Places.Set(entity.Id, fresh);
			EditableMoved = EditableMoved || now.Editable;
			CompoundOwnersMoved = CompoundOwnersMoved || now.Compound;
			if (now.Compound) Use(now.Geometry, true);
			return;
		}
		const Row was = Rows[place];
		EditableMoved = EditableMoved || was.Editable != now.Editable;
		CompoundOwnersMoved = CompoundOwnersMoved || was.Compound != now.Compound;
		if (was.Compound != now.Compound || was.Geometry != now.Geometry) {
			if (now.Compound) Use(now.Geometry, true);
			if (was.Compound) Use(was.Geometry, false);
		}
		Rows[place] = listed ? now : Row{};
		if (listed) return;
		Places.Erase(entity.Id);
		Vacant.push_back(place);
	}

	void ShapedColliders::Relist() {
		const auto list = [this](std::vector<ecs::Entity> &owners, bool Row::*listed) {
			owners.clear();
			for (const Row &row : Rows)
				if (row.*listed) owners.push_back(row.Owner);
			std::ranges::sort(owners, {}, &ecs::Entity::Id);
		};
		if (EditableMoved) list(EditableList, &Row::Editable);
		if (CompoundOwnersMoved) list(CompoundOwnerList, &Row::Compound);
		if (CompoundsMoved) {
			CompoundList.clear();
			for (const auto &[name, uses] : Uses)
				CompoundList.push_back(name);
			// By text: the number behind a name depends on what this process
			// interned first.
			std::ranges::sort(CompoundList, {}, [](core::Name name) { return name.Text(); });
		}
		EditableMoved = CompoundsMoved = CompoundOwnersMoved = false;
	}

	void ShapedColliders::Sync(ecs::Store &store) {
		static const core::Name reader("scene.shaped-colliders");
		const std::array subjects{ecs::Components::Of<Collider>(), ecs::Components::Of<OutsideWorld>()};
		static thread_local std::vector<ecs::Entity> changed;
		const bool listed =
			store.Observed<Collider>() &&
			ecs::TakeMembership(store, reader, subjects, changed, std::span(subjects).first(1));
		const uint64_t version = store.ComponentChangeVersion<Collider>();
		if (listed && Gathered) {
			for (const ecs::Entity entity : changed)
				Look(store, entity);
			if (version != Version)
				store.EachChanged<const Collider>([&](ecs::Entity entity, const Collider &) {
					Look(store, entity);
				});
		} else {
			*this = ShapedColliders{};
			EditableMoved = CompoundsMoved = CompoundOwnersMoved = true;
			store.Query<const Collider>().Without<OutsideWorld>().Each([&](ecs::Entity entity,
																		   const Collider &collider) {
				if (collider.Geometry.IsValid()) Look(store, entity);
			});
			Gathered = true;
		}
		Version = version;
		Relist();
	}

	const ShapedColliders &ShapedCollidersOf(ecs::Store &store) {
		if (!store.HasResource<ShapedColliders>()) store.SetResource(ShapedColliders{});
		// Taken out while it reads the world: the journal may be a new resource,
		// and adding one may move this.
		ShapedColliders lists = std::move(*store.ResourceMutable<ShapedColliders>());
		lists.Sync(store);
		ShapedColliders &held = *store.ResourceMutable<ShapedColliders>();
		held = std::move(lists);
		return held;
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
