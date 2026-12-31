#include "PaintWatch.hpp"

#include "Seeds.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/editable/EditableMesh.hpp>

#include <algorithm>
#include <cstring>
#include <optional>
#include <set>

namespace engine::vegetation {

	namespace {
		// Ticks between two looks at where painted surfaces are.
		constexpr uint64_t SHAPE_TICKS = 16;
		// Ticks a surface that moved must be still to count as resting.
		constexpr uint32_t REST_TICKS = 12;
		// Ticks with a move in them, without a rest between, that make it a motion
		// and not a step.
		constexpr uint32_t STEADY_MOVES = 2;

		uint64_t HashTile(const scene::MaskTile &tile) {
			uint64_t hash = 0;
			for (size_t at = 0; at < tile.Weights.size(); at += sizeof(uint64_t)) {
				uint64_t word = 0;
				std::memcpy(&word, tile.Weights.data() + at, sizeof(word));
				hash = Combine(hash, word);
			}
			return hash;
		}

		void Widen(std::optional<core::AABB> &box, const core::AABB &by) {
			box = box ? box->Union(by) : by;
		}

		// A rotation and its negative are one, so only the quaternions that differ are
		// turned into directions.
		bool SamePlace(const core::CFrame &left, const core::CFrame &right) {
			if (left.Position != right.Position) return false;
			return (left.QuaternionX == right.QuaternionX && left.QuaternionY == right.QuaternionY &&
					left.QuaternionZ == right.QuaternionZ && left.QuaternionW == right.QuaternionW) ||
				   (left.RightVector() == right.RightVector() && left.UpVector() == right.UpVector());
		}
	}

	std::vector<core::AABB> PaintWatch::Changes(ecs::Store &store, const core::Name &mask) {
		std::vector<core::AABB> out;
		const bool first = !Cursor.Read;
		const std::vector<scene::MaskChange> changes = scene::TakeMaskChanges(store, Cursor);
		if (first || std::ranges::any_of(changes, [&](const scene::MaskChange &change) {
				return change.Mask == mask;
			}))
			ReadPaint(store, mask, out);
		if (Surfaces.empty()) {
			InMotion.clear();
			return out;
		}
		ReadMotion(store, out);
		ReadTerrain(store, out);
		return out;
	}

	void PaintWatch::Shift(const core::Vector3 &delta) {
		for (auto &[id, surface] : Surfaces) {
			surface.Bounds = {surface.Bounds.Minimum + delta, surface.Bounds.Maximum + delta};
			surface.Frame.Position = surface.Frame.Position + delta;
		}
	}

	void PaintWatch::ReadPaint(ecs::Store &store, const core::Name &mask, std::vector<core::AABB> &out) {
		ENGINE_PROFILE_CAT("vegetation.read-paint", core::ProfileCategory::Terrain);
		ENGINE_DELTA("vegetation.paint.read");
		std::set<uint64_t> painted;
		for (const ecs::Entity entity : scene::PaintedSurfaces(store, mask)) {
			const auto *masks = store.Get<scene::SurfaceMasks>(entity);
			const scene::SurfaceMaskLayer *layer = masks != nullptr ? masks->Find(mask) : nullptr;
			if (layer == nullptr) continue;
			painted.insert(entity.Id);
			const bool fresh = !Surfaces.contains(entity.Id);
			Surface &known = Surfaces[entity.Id];
			if (known.Revision == layer->Revision) continue;
			Surface next = known;
			next.Revision = layer->Revision;
			next.Grid.CellSize = masks->CellSize;
			next.Grid.PaintedSize = masks->PaintedSize;
			next.Keys = layer->Keys;
			next.Hashes.clear();
			next.Hashes.reserve(layer->Tiles.size());
			for (const scene::MaskTile &tile : layer->Tiles)
				next.Hashes.push_back(HashTile(tile));
			if (fresh) {
				if (const auto *transform = store.Get<scene::Transform>(entity))
					next.Frame = transform->Frame;
				next.Look = LookOf(store, entity);
				next.Bounds =
					scene::MaskTileBounds(store, entity, next.Grid, next.Keys).value_or(core::AABB{});
				out.push_back(next.Bounds);
				known = std::move(next);
				continue;
			}
			std::optional<core::AABB> changed;
			if (known.Grid.CellSize != next.Grid.CellSize ||
				known.Grid.PaintedSize != next.Grid.PaintedSize) {
				// Laid over the surface anew: no key means the place it did.
				changed = scene::MaskTileBounds(store, entity, known.Grid, known.Keys);
				if (const auto now = scene::MaskTileBounds(store, entity, next.Grid, next.Keys))
					Widen(changed, *now);
			} else {
				std::vector<uint64_t> touched;
				const auto touch = [&](uint64_t key) { touched.push_back(key); };
				// Both lists are sorted, so one walk finds every tile that differs.
				size_t old = 0;
				for (size_t now = 0; now < next.Keys.size(); ++now) {
					for (; old < known.Keys.size() && known.Keys[old] < next.Keys[now]; ++old)
						touch(known.Keys[old]);
					const bool same = old < known.Keys.size() && known.Keys[old] == next.Keys[now];
					if (!same || known.Hashes[old] != next.Hashes[now]) touch(next.Keys[now]);
					if (same) ++old;
				}
				for (; old < known.Keys.size(); ++old)
					touch(known.Keys[old]);
				changed = scene::MaskTileBounds(store, entity, next.Grid, touched);
			}
			if (changed) {
				next.Bounds = known.Bounds.Union(*changed);
				out.push_back(*changed);
			}
			known = std::move(next);
		}
		std::erase_if(Surfaces, [&](const auto &entry) {
			if (painted.contains(entry.first)) return false;
			out.push_back(entry.second.Bounds);
			return true;
		});
	}

	PaintWatch::Shape PaintWatch::LookOf(const ecs::Store &store, ecs::Entity surface) {
		Shape look;
		if (const auto *bounds = store.Get<scene::Bounds>(surface)) look.HalfExtent = bounds->HalfExtent;
		if (const auto *visual = store.Get<scene::Visual>(surface)) look.Mesh = visual->Mesh;
		if (const auto *mesh = store.Get<scene::EditableMesh>(surface)) look.Revision = mesh->Revision;
		uint64_t made = 0;
		// A mesh that a script made is read from its own arrays.
		const scene::CollisionShapes *shapes = scene::CollisionShapesOf(store);
		if (shapes != nullptr && look.Mesh.IsValid() && !scene::EditableMeshInstanceOf(look.Mesh, made))
			if (const auto *row = shapes->MeshRowOf(look.Mesh)) look.Edition = row->Edition;
		return look;
	}

	// Takes over where a surface is and what it looks like. Returns whether that is
	// different from before.
	bool PaintWatch::Follow(const ecs::Store &store, ecs::Entity entity, Surface &surface) {
		const auto *transform = store.Get<scene::Transform>(entity);
		// `Workspace.Terrain` has no place of its own.
		if (transform == nullptr) return false;
		const Shape look = LookOf(store, entity);
		if (look == surface.Look && SamePlace(transform->Frame, surface.Frame)) return false;
		surface.Frame = transform->Frame;
		surface.Look = look;
		return true;
	}

	const std::vector<ecs::Entity> &PaintWatch::FindMoving(const ecs::Store &store) {
		for (auto &[id, surface] : Surfaces) {
			if (surface.Moving || !Follow(store, ecs::Entity{id}, surface)) continue;
			surface.Moving = true;
			surface.Moves = surface.Still = 0;
			InMotion.push_back(ecs::Entity{id});
		}
		return InMotion;
	}

	void PaintWatch::ReadMotion(ecs::Store &store, std::vector<core::AABB> &out) {
		// The ones known to move are looked at every tick: a rocking raft may be in
		// the same place at two looks further apart.
		std::erase_if(InMotion, [&](ecs::Entity entity) {
			const auto found = Surfaces.find(entity.Id);
			if (found == Surfaces.end()) return true;
			Surface &surface = found->second;
			if (Follow(store, entity, surface)) {
				surface.Still = 0;
				if (++surface.Moves < STEADY_MOVES || surface.Bare) return false;
				surface.Bare = true;
				out.push_back(surface.Bounds);
				return false;
			}
			if (++surface.Still < REST_TICKS) return false;
			if (!surface.Bare) out.push_back(surface.Bounds);
			surface.Moving = surface.Bare = false;
			surface.Bounds =
				scene::MaskTileBounds(store, entity, surface.Grid, surface.Keys).value_or(core::AABB{});
			out.push_back(surface.Bounds);
			return true;
		});
		if (store.Time().Tick % SHAPE_TICKS == 0) (void)FindMoving(store);
	}

	void PaintWatch::ReadTerrain(ecs::Store &store, std::vector<core::AABB> &out) {
		store.Observe<scene::TerrainChunk>();
		const uint64_t version = store.ComponentMembershipVersion<scene::TerrainChunk>();
		if (version == TerrainVersion) return;
		TerrainVersion = version;
		std::map<uint64_t, uint64_t> now;
		store.Each<const scene::TerrainChunk>([&](ecs::Entity entity, const scene::TerrainChunk &chunk) {
			now.emplace(entity.Id, chunk.Signature);
			const auto known = Ground.find(entity.Id);
			if (known != Ground.end() && known->second == chunk.Signature) return;
			const auto *transform = store.Get<scene::Transform>(entity);
			const auto *bounds = store.Get<scene::Bounds>(entity);
			if (transform == nullptr || bounds == nullptr) return;
			out.push_back(
				{transform->Frame.Position - bounds->HalfExtent,
				 transform->Frame.Position + bounds->HalfExtent}
			);
		});
		Ground = std::move(now);
	}
}
