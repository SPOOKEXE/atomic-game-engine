// Names, questions and changes of painted masks. Painting is in
// SurfaceMaskPaint.cpp and generating points in SurfaceMaskScatter.cpp.

#include "SurfaceMaskCodec.hpp"
#include "SurfaceMaskGrid.hpp"

#include <engine/core/Profiling.hpp>
#include <engine/core/math/Triangles.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>

namespace engine::scene {
	namespace {
		// Where a mask's row or layer is, or would go, in text order.
		template <class Rows> auto PlaceOf(Rows &rows, const core::Name &mask) {
			return std::ranges::lower_bound(rows, mask.Text(), {}, [](const auto &row) {
				return row.Mask.Text();
			});
		}

		// The colour a name gives by itself: FNV-1a of its text as a hue, so the
		// same mask looks the same in every world.
		core::Color3 ColourOfName(const core::Name &mask) {
			uint32_t hash = 2166136261u;
			for (const char letter : mask.Text())
				hash = (hash ^ static_cast<uint8_t>(letter)) * 16777619u;
			hash ^= hash >> 15;
			return core::Color3::FromHSV(static_cast<float>(hash % 360) / 360.0f, 0.75f, 0.95f);
		}

		SurfaceMaskTable &TableOf(ecs::Store &store) {
			if (!store.HasResource<SurfaceMaskTable>()) store.SetResource(SurfaceMaskTable{});
			return *store.ResourceMutable<SurfaceMaskTable>();
		}

		const SurfaceMaskTable::Row *RowOf(const ecs::Store &store, const core::Name &mask) {
			const SurfaceMaskTable *table = store.Resource<SurfaceMaskTable>();
			if (table == nullptr || !mask.IsValid()) return nullptr;
			const auto row = PlaceOf(table->Rows, mask);
			return row != table->Rows.end() && row->Mask == mask ? &*row : nullptr;
		}

		core::Color3 Shown(const core::Color3 &colour) {
			const auto channel = [](float value) { return value >= 0.0f ? std::min(value, 1.0f) : 0.0f; };
			return {channel(colour.R), channel(colour.G), channel(colour.B)};
		}

		// The paint of one mask on an instance, or nothing.
		struct Worn {
			ecs::Entity Holder;
			const SurfaceMasks *Masks = nullptr;
			const SurfaceMaskLayer *Layer = nullptr;
		};
		Worn WornBy(const ecs::Store &store, ecs::Entity surface, const core::Name &mask) {
			Worn worn;
			if (!store.Alive(surface)) return worn;
			worn.Holder = MaskHolderOf(store, surface);
			worn.Masks = store.Get<SurfaceMasks>(worn.Holder);
			if (worn.Masks != nullptr) worn.Layer = worn.Masks->Find(mask);
			return worn;
		}

		// Calls `body(placed, space, corners, triangle)` for the triangles of an
		// instance that can carry some of a layer, within a world box.
		template <class Body>
		void EachPaintedTriangle(
			const ecs::Store &store, const Worn &worn, const core::AABB *bounds, Body &&body
		) {
			std::vector<ecs::Entity> parts;
			detail::SurfacesOf(store, worn.Holder, parts);
			std::vector<uint32_t> triangles;
			for (const ecs::Entity part : parts) {
				const std::optional<detail::PlacedSurface> placed = detail::PlaceSurface(store, part);
				if (!placed || (bounds != nullptr && !placed->WorldBounds().Overlaps(*bounds))) continue;
				const detail::MaskSpace space = detail::SpaceOf(store, *placed, *worn.Masks);
				std::optional<core::AABB> box = detail::PaintedBox(*worn.Layer, space, *placed);
				if (!box) continue;
				if (bounds != nullptr) {
					const core::AABB asked = detail::LocalBox(placed->Frame, *bounds);
					if (!asked.Overlaps(*box)) continue;
					box = core::AABB{asked.ClosestPoint(box->Minimum), asked.ClosestPoint(box->Maximum)};
				}
				placed->TrianglesIn(*box, triangles);
				for (const uint32_t index : triangles) {
					const core::math::Triangle corners = placed->TriangleAt(index);
					if (core::math::triangles::Normal(corners).MagnitudeSquared() == 0.0f) continue;
					if (!body(*placed, space, corners, detail::PlaceTriangle(space, corners))) return;
				}
			}
		}

		constexpr double EVERYWHERE = 1e30;

		// A holder's grid, and where the space it is laid out in stands.
		struct HeldGrid {
			detail::MaskSpace Space;
			core::CFrame Frame;
		};
		std::optional<HeldGrid>
		GridOf(const ecs::Store &store, ecs::Entity holder, const SurfaceMasks &masks) {
			HeldGrid grid;
			// The terrain's grid is the world, so no chunk has to be found for it.
			if (store.Get<Terrain>(holder) != nullptr) {
				const world::WorldPoint zero = world::WorldPointOf(store, core::Vector3{});
				grid.Space.Cell = masks.CellSize;
				grid.Space.World = true;
				grid.Space.Origin = {zero.X, zero.Y, zero.Z};
				return grid;
			}
			const std::optional<detail::PlacedSurface> placed = detail::PlaceSurface(store, holder);
			if (!placed) return std::nullopt;
			grid.Space = detail::SpaceOf(store, *placed, masks);
			grid.Frame = placed->Frame;
			return grid;
		}
	}

	const SurfaceMaskLayer *SurfaceMasks::Find(const core::Name &mask) const {
		const auto layer = std::ranges::find(Layers, mask, &SurfaceMaskLayer::Mask);
		return mask.IsValid() && layer != Layers.end() ? &*layer : nullptr;
	}

	namespace detail {
		SurfaceMaskLayer *LayerForWriting(SurfaceMasks &masks, const core::Name &mask) {
			const auto place = PlaceOf(masks.Layers, mask);
			if (place != masks.Layers.end() && place->Mask == mask) return &*place;
			if (masks.Layers.size() >= MAXIMUM_SURFACE_MASKS) return nullptr;
			SurfaceMaskLayer layer;
			layer.Mask = mask;
			return &*masks.Layers.insert(place, std::move(layer));
		}

		uint64_t TakeMaskRevision(ecs::Store &store) {
			return TableOf(store).NextRevision++;
		}

		std::optional<core::AABB>
		PaintedBox(const SurfaceMaskLayer &layer, const MaskSpace &space, const PlacedSurface &placed) {
			// The part's own box over the grid, which for terrain is one chunk of all
			// the paint there is.
			const core::Vector3 half = placed.Size * 0.5f;
			GridPoint low{EVERYWHERE, EVERYWHERE, EVERYWHERE}, high{-EVERYWHERE, -EVERYWHERE, -EVERYWHERE};
			const auto grow = [](GridPoint &least, GridPoint &most, const GridPoint &at) {
				for (size_t axis = 0; axis < 3; axis++) {
					least[axis] = std::min(least[axis], at[axis]);
					most[axis] = std::max(most[axis], at[axis]);
				}
			};
			for (int corner = 0; corner < 8; corner++)
				grow(
					low,
					high,
					space.ToGrid(
						{(corner & 1) != 0 ? half.X : -half.X,
						 (corner & 2) != 0 ? half.Y : -half.Y,
						 (corner & 4) != 0 ? half.Z : -half.Z}
					)
				);

			const double tile = space.Cell * MASK_TILE_CELLS, slice = SliceDepth(space.Cell);
			GridPoint least{EVERYWHERE, EVERYWHERE, EVERYWHERE}, most{-EVERYWHERE, -EVERYWHERE, -EVERYWHERE};
			bool any = false;
			for (const uint64_t key : layer.Keys) {
				const TilePlace place = PlaceOfTile(key);
				const size_t axis = place.Facing / 2, axisU = AcrossU(axis), axisV = AcrossV(axis);
				// Half a cell further across, which a reading blends over, and a slice
				// further in depth, which it may look into.
				GridPoint from, to;
				from[axis] = static_cast<double>(place.Slice - 1) * slice;
				to[axis] = static_cast<double>(place.Slice + 2) * slice;
				from[axisU] = static_cast<double>(place.U) * tile - space.Cell * 0.5;
				to[axisU] = static_cast<double>(place.U + 1) * tile + space.Cell * 0.5;
				from[axisV] = static_cast<double>(place.V) * tile - space.Cell * 0.5;
				to[axisV] = static_cast<double>(place.V + 1) * tile + space.Cell * 0.5;
				bool meets = true;
				for (size_t at = 0; at < 3; at++) {
					from[at] = std::max(from[at], low[at] - space.Cell);
					to[at] = std::min(to[at], high[at] + space.Cell);
					meets = meets && from[at] <= to[at];
				}
				if (!meets) continue;
				any = true;
				grow(least, most, from);
				grow(least, most, to);
			}
			if (!any) return std::nullopt;
			std::optional<core::AABB> box;
			for (int corner = 0; corner < 8; corner++) {
				const core::Vector3 at = space.ToLocal(
					{(corner & 1) != 0 ? most[0] : least[0],
					 (corner & 2) != 0 ? most[1] : least[1],
					 (corner & 4) != 0 ? most[2] : least[2]}
				);
				box = box ? box->Union({at, at}) : core::AABB{at, at};
			}
			return box;
		}
	}

	bool RegisterSurfaceMask(ecs::Store &store, const core::Name &mask) {
		if (!detail::IsMaskName(mask)) return false;
		if (RowOf(store, mask) != nullptr) return true;
		SurfaceMaskTable &table = TableOf(store);
		if (table.Rows.size() >= MAXIMUM_NAMED_MASKS) return false;
		table.Rows.insert(PlaceOf(table.Rows, mask), {mask, ColourOfName(mask)});
		return true;
	}

	bool SetSurfaceMaskColour(ecs::Store &store, const core::Name &mask, const core::Color3 &colour) {
		if (!RegisterSurfaceMask(store, mask)) return false;
		if (RowOf(store, mask)->Colour != Shown(colour))
			PlaceOf(TableOf(store).Rows, mask)->Colour = Shown(colour);
		return true;
	}

	core::Color3 SurfaceMaskColour(const ecs::Store &store, const core::Name &mask) {
		const SurfaceMaskTable::Row *row = RowOf(store, mask);
		return row != nullptr ? row->Colour : ColourOfName(mask);
	}

	std::vector<core::Name> NamedSurfaceMasks(const ecs::Store &store) {
		std::vector<core::Name> names;
		if (const SurfaceMaskTable *table = store.Resource<SurfaceMaskTable>())
			for (const SurfaceMaskTable::Row &row : table->Rows)
				names.push_back(row.Mask);
		return names;
	}

	size_t ForgetSurfaceMask(ecs::Store &store, const core::Name &mask) {
		std::vector<ecs::Entity> wearing;
		store.Each<const SurfaceMasks>([&](ecs::Entity holder, const SurfaceMasks &masks) {
			if (masks.Find(mask) != nullptr) wearing.push_back(holder);
		});
		for (const ecs::Entity holder : wearing)
			ClearSurface(store, holder, mask);
		if (RowOf(store, mask) != nullptr) {
			SurfaceMaskTable &table = TableOf(store);
			table.Rows.erase(PlaceOf(table.Rows, mask));
		}
		return wearing.size();
	}

	float SampleSurfaceMask(
		const ecs::Store &store,
		ecs::Entity surface,
		const core::Name &mask,
		const core::Vector3 &position,
		const core::Vector3 &normal
	) {
		return SampleSurfaceMask(store, surface, mask, std::span(&position, 1), normal).front();
	}

	std::vector<float> SampleSurfaceMask(
		const ecs::Store &store,
		ecs::Entity surface,
		const core::Name &mask,
		std::span<const core::Vector3> positions,
		const core::Vector3 &normal
	) {
		std::vector<float> weights(positions.size(), 0.0f);
		const Worn worn = WornBy(store, surface, mask);
		if (worn.Layer == nullptr || positions.empty()) return weights;
		const std::optional<HeldGrid> grid = GridOf(store, worn.Holder, *worn.Masks);
		if (!grid) return weights;
		const detail::MaskSpace &space = grid->Space;
		const bool nearest = normal.MagnitudeSquared() == 0.0f;
		std::vector<detail::PlacedSurface> placed;
		if (nearest) placed = detail::PlaceSurfaces(store, surface);

		for (size_t index = 0; index < positions.size(); ++index) {
			core::Vector3 at = positions[index], facing = normal;
			if (nearest) {
				const std::optional<SurfaceHit> hit = detail::ClosestOf(placed, at);
				if (!hit) continue;
				at = hit->Position;
				facing = hit->Normal;
			}
			at = grid->Frame.PointToObjectSpace(at);
			facing = grid->Frame.VectorToObjectSpace(facing);
			const detail::GridPoint place = space.ToGrid(at);
			const detail::FacingPlane plane = detail::FacingPlane::Through(place, space.NormalToGrid(facing));
			weights[index] = detail::ReadWeight(
								 *worn.Layer,
								 plane,
								 space.Cell,
								 place[detail::AcrossU(plane.Axis)],
								 place[detail::AcrossV(plane.Axis)]
							 ) /
							 255.0f;
		}
		return weights;
	}

	std::vector<ecs::Entity> PaintedSurfaces(const ecs::Store &store, const core::Name &mask) {
		std::vector<ecs::Entity> found;
		// The walk hands out const rows only.
		const_cast<ecs::Store &>(store).Each<const SurfaceMasks>([&](ecs::Entity holder,
																	 const SurfaceMasks &masks) {
			if (masks.Find(mask) != nullptr && detail::InWorkspace(store, holder)) found.push_back(holder);
		});
		std::ranges::sort(found, {}, &ecs::Entity::Id);
		return found;
	}

	MaskMeasure MeasureSurfaceMask(const ecs::Store &store, ecs::Entity surface, const core::Name &mask) {
		ENGINE_PROFILE("measure surface mask");
		MaskMeasure measure;
		const Worn worn = WornBy(store, surface, mask);
		if (worn.Layer == nullptr) return measure;
		double area = 0.0;
		const detail::PaintedColumns columns(*worn.Layer);
		EachPaintedTriangle(
			store,
			worn,
			nullptr,
			[&](const detail::PlacedSurface &placed,
				const detail::MaskSpace &space,
				const core::math::Triangle &corners,
				const detail::GridTriangle &triangle) {
				const detail::FacingPlane &plane = triangle.Plane;
				// Twice the triangle's area across its facing, so a cell stands for
				// its share of the real one whatever the slope and the stretch.
				const double across = std::abs(triangle.Normal[plane.Axis]);
				const double metres =
					2.0 * core::math::triangles::Area(corners) / across * space.Cell * space.Cell;
				columns.EachCell(
					triangle,
					space.Cell,
					-EVERYWHERE,
					-EVERYWHERE,
					EVERYWHERE,
					EVERYWHERE,
					[&](int64_t, int64_t, double u, double v) {
						const float weight = detail::ReadWeight(*worn.Layer, plane, space.Cell, u, v);
						if (!(weight > 0.0f)) return;
						area += metres * weight / 255.0;
						detail::GridPoint at;
						at[detail::AcrossU(plane.Axis)] = u;
						at[detail::AcrossV(plane.Axis)] = v;
						at[plane.Axis] = plane.DepthAt(u, v);
						const core::Vector3 world = placed.Frame.PointToWorldSpace(space.ToLocal(at));
						const core::AABB point{world, world};
						measure.Bounds = measure.Bounds ? measure.Bounds->Union(point) : point;
					}
				);
				return true;
			}
		);
		measure.Area = static_cast<float>(area);
		return measure;
	}

	std::optional<core::AABB>
	MaskTileBounds(const ecs::Store &store, ecs::Entity surface, const SurfaceMasks &masks, uint64_t key) {
		return MaskTileBounds(store, surface, masks, std::span(&key, 1));
	}

	std::optional<core::AABB> MaskTileBounds(
		const ecs::Store &store,
		ecs::Entity surface,
		const SurfaceMasks &masks,
		std::span<const uint64_t> keys
	) {
		if (keys.empty() || !store.Alive(surface) || !(masks.CellSize > 0.0f) ||
			!(masks.PaintedSize.X > 0.0f) || !(masks.PaintedSize.Y > 0.0f) || !(masks.PaintedSize.Z > 0.0f))
			return std::nullopt;
		const ecs::Entity holder = MaskHolderOf(store, surface);
		if (!CanWearMasks(store, holder)) return std::nullopt;
		const std::optional<HeldGrid> grid = GridOf(store, holder, masks);
		if (!grid) return std::nullopt;

		std::optional<core::AABB> box;
		for (const uint64_t key : keys) {
			if (!detail::IsTileKey(key)) continue;
			// A sample blends the cells around it, so a tile reaches half a cell past
			// its sides. In depth a sloped triangle asks at the depth of each cell's
			// middle, up to a cell across from the sample on both axes, and a facing is
			// at most as steep as its axis: two cells, and the slice reading tolerates.
			const detail::TilePlace place = detail::PlaceOfTile(key);
			const size_t axis = place.Facing / 2;
			const double cell = masks.CellSize, tile = cell * MASK_TILE_CELLS,
						 slice = detail::SliceDepth(cell);
			detail::GridPoint low, high;
			low[axis] = static_cast<double>(place.Slice) * slice - 2.25 * cell - 0.25 * slice;
			high[axis] = static_cast<double>(place.Slice + 1) * slice + 2.25 * cell + 0.25 * slice;
			for (const auto &[across, at] :
				 {std::pair{detail::AcrossU(axis), place.U}, std::pair{detail::AcrossV(axis), place.V}}) {
				low[across] = static_cast<double>(at) * tile - 0.5 * cell;
				high[across] = static_cast<double>(at + 1) * tile + 0.5 * cell;
			}
			for (int corner = 0; corner < 8; corner++) {
				const core::Vector3 world = grid->Frame.PointToWorldSpace(grid->Space.ToLocal(
					{(corner & 1) != 0 ? high[0] : low[0],
					 (corner & 2) != 0 ? high[1] : low[1],
					 (corner & 4) != 0 ? high[2] : low[2]}
				));
				const core::AABB point{world, world};
				box = box ? box->Union(point) : point;
			}
		}
		return box;
	}

	void CollectMaskCells(
		const ecs::Store &store,
		ecs::Entity surface,
		const core::Name &mask,
		const core::AABB &bounds,
		size_t maximum,
		std::vector<MaskCell> &out
	) {
		ENGINE_PROFILE("collect mask cells");
		out.clear();
		const Worn worn = WornBy(store, surface, mask);
		if (worn.Layer == nullptr || maximum == 0) return;
		const detail::PaintedColumns columns(*worn.Layer);
		EachPaintedTriangle(
			store,
			worn,
			&bounds,
			[&](const detail::PlacedSurface &placed,
				const detail::MaskSpace &space,
				const core::math::Triangle &corners,
				const detail::GridTriangle &triangle) {
				const detail::FacingPlane &plane = triangle.Plane;
				const size_t axisU = detail::AcrossU(plane.Axis), axisV = detail::AcrossV(plane.Axis);
				const core::Vector3 normal =
					placed.Frame.VectorToWorldSpace(core::math::triangles::Normal(corners));
				const auto corner = [&](double u, double v) {
					detail::GridPoint at;
					at[axisU] = u;
					at[axisV] = v;
					at[plane.Axis] = plane.DepthAt(u, v);
					return placed.Frame.PointToWorldSpace(space.ToLocal(at));
				};
				const double half = space.Cell * 0.5;
				// The asked box across this facing, so a floor of two triangles does
				// not walk every cell it has.
				const core::AABB asked = detail::LocalBox(placed.Frame, bounds);
				double lowU = EVERYWHERE, lowV = EVERYWHERE, highU = -EVERYWHERE, highV = -EVERYWHERE;
				for (const float x : {asked.Minimum.X, asked.Maximum.X})
					for (const float y : {asked.Minimum.Y, asked.Maximum.Y})
						for (const float z : {asked.Minimum.Z, asked.Maximum.Z}) {
							const detail::GridPoint at = space.ToGrid({x, y, z});
							lowU = std::min(lowU, at[axisU]);
							lowV = std::min(lowV, at[axisV]);
							highU = std::max(highU, at[axisU]);
							highV = std::max(highV, at[axisV]);
						}
				columns.EachCell(
					triangle,
					space.Cell,
					lowU,
					lowV,
					highU,
					highV,
					[&](int64_t, int64_t, double u, double v) {
						if (out.size() >= maximum || !bounds.Contains(corner(u, v))) return;
						const float weight = detail::ReadWeight(*worn.Layer, plane, space.Cell, u, v);
						if (!(weight > 0.0f)) return;
						MaskCell cell;
						cell.Corners = {
							corner(u - half, v - half),
							corner(u + half, v - half),
							corner(u + half, v + half),
							corner(u - half, v + half)
						};
						// Across and then up is counter-clockwise seen from the positive
						// side of the facing.
						if (plane.Negative) std::swap(cell.Corners[1], cell.Corners[3]);
						cell.Normal = normal;
						cell.Weight = weight / 255.0f;
						out.push_back(cell);
					}
				);
				return out.size() < maximum;
			}
		);
	}

	namespace {
		// Every mask on every instance in Workspace, by instance and then text.
		std::vector<MaskCursor::Seen> SeenNow(ecs::Store &store) {
			std::vector<MaskCursor::Seen> rows;
			store.Each<const SurfaceMasks>([&](ecs::Entity holder, const SurfaceMasks &masks) {
				if (masks.Layers.empty() || !detail::InWorkspace(store, holder)) return;
				for (const SurfaceMaskLayer &layer : masks.Layers)
					rows.push_back({holder.Id, layer.Mask, layer.Revision});
			});
			// A holder's layers are in text order already.
			std::ranges::stable_sort(rows, {}, &MaskCursor::Seen::Surface);
			return rows;
		}
	}

	std::vector<MaskChange> TakeMaskChanges(ecs::Store &store, MaskCursor &cursor) {
		std::vector<MaskChange> changes;
		store.Observe<SurfaceMasks>();
		store.Observe<ecs::Hierarchy>();
		const uint64_t version = store.ComponentChangeVersion<SurfaceMasks>();
		const uint64_t membership = store.ComponentMembershipVersion<SurfaceMasks>();
		const uint64_t treeVersion = store.ComponentChangeVersion<ecs::Hierarchy>();
		const uint64_t treeMembership = store.ComponentMembershipVersion<ecs::Hierarchy>();
		const bool painted = !cursor.Read || cursor.Version != version || cursor.Membership != membership;
		const bool moved = cursor.TreeVersion != treeVersion || cursor.TreeMembership != treeMembership;
		cursor.Version = version;
		cursor.Membership = membership;
		cursor.TreeVersion = treeVersion;
		cursor.TreeMembership = treeMembership;
		// A tree that moves in a world without paint costs four compares.
		if (!painted && (!moved || store.CountMatching<SurfaceMasks>() == 0)) return changes;

		std::vector<MaskCursor::Seen> now = SeenNow(store);
		const auto before = [](const MaskCursor::Seen &one, const MaskCursor::Seen &other) {
			return one.Surface != other.Surface ? one.Surface < other.Surface
												: one.Mask.Text() < other.Mask.Text();
		};
		const auto gone = [&](const MaskCursor::Seen &row) {
			const ecs::Entity surface{row.Surface};
			const bool there = store.Alive(surface) && detail::InWorkspace(store, surface);
			changes.push_back({row.Mask, there ? surface : ecs::NULL_ENTITY});
		};
		auto old = cursor.Rows.begin();
		for (const MaskCursor::Seen &row : now) {
			for (; old != cursor.Rows.end() && before(*old, row); ++old)
				gone(*old);
			const bool known = old != cursor.Rows.end() && !before(row, *old);
			if (!known || old->Revision != row.Revision)
				changes.push_back({row.Mask, ecs::Entity{row.Surface}});
			if (known) ++old;
		}
		for (; old != cursor.Rows.end(); ++old)
			gone(*old);
		cursor.Rows = std::move(now);
		cursor.Read = true;
		return changes;
	}

	MaskCursor FirstMaskChange(ecs::Store &store) {
		MaskCursor cursor;
		(void)TakeMaskChanges(store, cursor);
		return cursor;
	}
}
