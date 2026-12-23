#include "PaintWatch.hpp"

#include "Seeds.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/editable/EditableMesh.hpp>

#include <algorithm>
#include <bit>
#include <cstring>
#include <optional>
#include <set>

namespace engine::vegetation {

	namespace {
		// Ticks between two looks at where painted surfaces are.
		constexpr uint64_t SHAPE_TICKS = 8;

		uint64_t HashTile(const scene::MaskTile &tile) {
			uint64_t hash = 0;
			for (size_t at = 0; at < tile.Weights.size(); at += sizeof(uint64_t)) {
				uint64_t word = 0;
				std::memcpy(&word, tile.Weights.data() + at, sizeof(word));
				hash = Combine(hash, word);
			}
			return hash;
		}

		// Everything besides its place that shapes a surface.
		uint64_t ShapeOf(const ecs::Store &store, ecs::Entity surface) {
			uint64_t hash = 1;
			if (const auto *bounds = store.Get<scene::Bounds>(surface))
				for (const float side : {bounds->HalfExtent.X, bounds->HalfExtent.Y, bounds->HalfExtent.Z})
					hash = Combine(hash, std::bit_cast<uint32_t>(side));
			if (const auto *visual = store.Get<scene::Visual>(surface))
				hash = Combine(hash, visual->Mesh.Id());
			if (const auto *mesh = store.Get<scene::EditableMesh>(surface))
				hash = Combine(hash, mesh->Revision);
			return hash;
		}

		void Widen(std::optional<core::AABB> &box, const core::AABB &by) {
			box = box ? box->Union(by) : by;
		}

		std::optional<core::AABB> BoundsOf(
			const ecs::Store &store,
			ecs::Entity surface,
			const scene::SurfaceMasks &grid,
			const std::vector<uint64_t> &keys
		) {
			std::optional<core::AABB> bounds;
			for (const uint64_t key : keys)
				if (const auto box = scene::MaskTileBounds(store, surface, grid, key)) Widen(bounds, *box);
			return bounds;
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
		if (Surfaces.empty()) return out;
		if (store.Time().Tick % SHAPE_TICKS == 0) ReadShapes(store, out);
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
		ENGINE_PROFILE("vegetation.read-paint");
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
				next.Shape = ShapeOf(store, entity);
				next.Bounds = BoundsOf(store, entity, next.Grid, next.Keys).value_or(core::AABB{});
				out.push_back(next.Bounds);
				known = std::move(next);
				continue;
			}
			std::optional<core::AABB> changed;
			if (known.Grid.CellSize != next.Grid.CellSize ||
				known.Grid.PaintedSize != next.Grid.PaintedSize) {
				// Laid over the surface anew: no key means the place it did.
				changed = BoundsOf(store, entity, known.Grid, known.Keys);
				if (const auto now = BoundsOf(store, entity, next.Grid, next.Keys)) Widen(changed, *now);
			} else {
				const auto touch = [&](uint64_t key) {
					if (const auto box = scene::MaskTileBounds(store, entity, next.Grid, key))
						Widen(changed, *box);
				};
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

	void PaintWatch::ReadShapes(ecs::Store &store, std::vector<core::AABB> &out) {
		for (auto &[id, surface] : Surfaces) {
			const ecs::Entity entity{id};
			const auto *transform = store.Get<scene::Transform>(entity);
			// `Workspace.Terrain` has no place of its own.
			if (transform == nullptr) continue;
			const uint64_t shape = ShapeOf(store, entity);
			const core::CFrame &now = transform->Frame;
			const bool stayed = now.Position == surface.Frame.Position &&
								now.RightVector() == surface.Frame.RightVector() &&
								now.UpVector() == surface.Frame.UpVector();
			if (!stayed || shape != surface.Shape) {
				surface.Frame = now;
				surface.Shape = shape;
				surface.Moving = true;
				continue;
			}
			if (!surface.Moving) continue;
			surface.Moving = false;
			out.push_back(surface.Bounds);
			surface.Bounds = BoundsOf(store, entity, surface.Grid, surface.Keys).value_or(core::AABB{});
			out.push_back(surface.Bounds);
		}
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
