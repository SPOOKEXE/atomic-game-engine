// Putting paint on surfaces and taking it off.
//
// An edit is gathered into loose tiles first and merged once, so a stroke of a
// thousand stamps costs one merge, and one that would not fit changes nothing.

#include "SurfaceMaskGrid.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/math/Triangles.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/content/Terrain.hpp>

#include <algorithm>
#include <array>
#include <numbers>
#include <span>
#include <string_view>
#include <vector>

namespace engine::scene {
	namespace detail {
		size_t TilesOf(const SurfaceMasks &masks) {
			size_t tiles = 0;
			for (const SurfaceMaskLayer &layer : masks.Layers)
				tiles += layer.Keys.size();
			return tiles;
		}

		void StoreMasks(ecs::Store &store, ecs::Entity holder, SurfaceMasks masks) {
			if (masks.Layers.empty() && masks.CellSize == DEFAULT_MASK_CELL_SIZE) {
				store.Remove<SurfaceMasks>(holder);
				return;
			}
			if (SurfaceMasks *held = store.GetMutable<SurfaceMasks>(holder)) {
				*held = std::move(masks);
			} else {
				store.Set(holder, masks);
			}
		}
	}

	namespace {
		// How far past sideways a triangle still counts as facing the brush, as
		// the cosine: just under a right angle, so the walls of a block whose top
		// is painted stay bare.
		constexpr float FACING_LIMIT = 0.05f;
		// The same for a fill given a side: 60 degrees.
		constexpr float FILL_FACING_LIMIT = 0.5f;
		// Stamps past which a mesh with no tree gets one for the stroke.
		constexpr size_t STAMPS_WORTH_A_TREE = 16;
		// The most cells an instance's tiles hold.
		constexpr double MOST_CELLS =
			static_cast<double>(MAXIMUM_MASK_TILES) * MASK_TILE_CELLS * MASK_TILE_CELLS;

		bool Finite(const core::Vector3 &value) {
			return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
		}

		// The share of a brush's strength at a share of its radius.
		float Falloff(float place, float hardness) {
			if (place >= 1.0f) return 0.0f;
			if (place <= hardness) return 1.0f;
			const float into = (place - hardness) / (1.0f - hardness);
			return 1.0f - into * into * (3.0f - 2.0f * into);
		}

		// What an instance without paint starts from: cells laid over the size it
		// has now.
		SurfaceMasks Unpainted(const ecs::Store &store, ecs::Entity holder) {
			SurfaceMasks masks;
			if (const Bounds *bounds = store.Get<Bounds>(holder))
				masks.PaintedSize = detail::PaintedSizeFor(bounds->HalfExtent * 2.0f);
			return masks;
		}

		// Whether an instance has changed size since its cells were laid.
		bool Resized(const ecs::Store &store, ecs::Entity holder, const SurfaceMasks &masks) {
			const Bounds *bounds = store.Get<Bounds>(holder);
			if (bounds == nullptr || store.Get<Terrain>(holder) != nullptr) return false;
			const core::Vector3 painted = detail::PaintedSizeFor(masks.PaintedSize);
			const core::Vector3 change = (detail::PaintedSizeFor(bounds->HalfExtent * 2.0f) - painted).Abs();
			const core::Vector3 slack = painted * 1e-3f;
			return change.X > slack.X || change.Y > slack.Y || change.Z > slack.Z;
		}

		enum class Merge : uint8_t { Changed, Same, Refused };

		// Joins gathered tiles into a layer, or takes them out of it.
		Merge MergeTiles(
			SurfaceMasks &masks,
			const core::Name &mask,
			detail::TileScratch &scratch,
			MaskBrushMode mode,
			uint64_t revision
		) {
			std::vector<uint64_t> keys;
			std::vector<MaskTile> tiles;
			scratch.Take(keys, tiles);
			const SurfaceMaskLayer *held = masks.Find(mask);
			if (keys.empty() || (held == nullptr && mode == MaskBrushMode::Erase)) return Merge::Same;

			SurfaceMaskLayer merged;
			merged.Mask = mask;
			merged.Revision = revision;
			const size_t before = held != nullptr ? held->Keys.size() : 0;
			merged.Keys.reserve(before + keys.size());
			merged.Tiles.reserve(before + keys.size());
			bool changed = false;
			size_t old = 0, fresh = 0;
			while (old < before || fresh < keys.size()) {
				if (fresh == keys.size() || (old < before && held->Keys[old] < keys[fresh])) {
					merged.Keys.push_back(held->Keys[old]);
					merged.Tiles.push_back(held->Tiles[old++]);
					continue;
				}
				const bool both = old < before && held->Keys[old] == keys[fresh];
				if (!both && mode == MaskBrushMode::Erase) {
					fresh++;
					continue;
				}
				MaskTile tile = both ? held->Tiles[old] : MaskTile{};
				const MaskTile was = tile;
				uint8_t most = 0;
				for (size_t cell = 0; cell < tile.Weights.size(); cell++) {
					uint8_t &weight = tile.Weights[cell];
					const uint8_t pressed = tiles[fresh].Weights[cell];
					weight = mode == MaskBrushMode::Paint
								 ? std::max(weight, pressed)
								 : std::min(weight, static_cast<uint8_t>(255 - pressed));
					most = std::max(most, weight);
				}
				changed = changed || !both || !(tile == was);
				if (most != 0) {
					merged.Keys.push_back(keys[fresh]);
					merged.Tiles.push_back(tile);
				}
				old += both ? 1 : 0;
				fresh++;
			}
			if (!changed) return Merge::Same;
			if (detail::TilesOf(masks) - before + merged.Keys.size() > MAXIMUM_MASK_TILES)
				return Merge::Refused;

			if (merged.Keys.empty()) {
				std::erase_if(masks.Layers, [&](const SurfaceMaskLayer &layer) {
					return layer.Mask == mask;
				});
				return Merge::Changed;
			}
			SurfaceMaskLayer *into = detail::LayerForWriting(masks, mask);
			if (into == nullptr) return Merge::Refused;
			*into = std::move(merged);
			return Merge::Changed;
		}

		// The weight a tile's cell has in paint laid over another size or cell.
		//
		// A new slice can lie over several old ones; the strongest is taken.
		struct OldGrid {
			const SurfaceMaskLayer &Layer;
			double Cell;
			// Old grid coordinates from new ones.
			detail::GridPoint Scale;
			// The slices with paint, by facing and then ascending. A part made much
			// flatter has any number of old slices in one new one.
			std::array<std::vector<int64_t>, 6> Slices;

			OldGrid(const SurfaceMaskLayer &layer, double cell, const detail::GridPoint &growth)
				: Layer(layer), Cell(cell), Scale{1.0 / growth[0], 1.0 / growth[1], 1.0 / growth[2]} {
				// Keys ascend by facing and then slice.
				for (const uint64_t key : layer.Keys) {
					const detail::TilePlace place = detail::PlaceOfTile(key);
					std::vector<int64_t> &slices = Slices[place.Facing];
					if (slices.empty() || slices.back() != place.Slice) slices.push_back(place.Slice);
				}
			}

			// The painted slices between two depths of the new grid.
			std::span<const int64_t> Between(uint32_t facing, double low, double high) const {
				const double slice = detail::SliceDepth(Cell), scale = Scale[facing / 2];
				const int64_t from = detail::PlaceOnGrid(std::floor(low * scale / slice));
				const int64_t to = detail::PlaceOnGrid(std::ceil(high * scale / slice));
				const std::vector<int64_t> &slices = Slices[facing];
				const auto first = std::ranges::lower_bound(slices, from);
				const auto last = std::ranges::lower_bound(slices, std::max(to, from + 1));
				return {first, last};
			}

			float Read(uint32_t facing, std::span<const int64_t> slices, double u, double v) const {
				const size_t axis = facing / 2;
				const double slice = detail::SliceDepth(Cell);
				float most = 0.0f;
				for (const int64_t at : slices) {
					detail::FacingPlane plane;
					plane.Axis = static_cast<uint8_t>(axis);
					plane.Negative = (facing & 1) != 0;
					plane.Depth = (static_cast<double>(at) + 0.5) * slice;
					most = std::max(
						most,
						detail::ReadWeight(
							Layer,
							plane,
							Cell,
							u * Scale[detail::AcrossU(axis)],
							v * Scale[detail::AcrossV(axis)]
						)
					);
				}
				return most;
			}
		};

		// The most tiles `LaidAnew` reads old paint for, one counted again for each
		// old slice in it. A full instance laid over cells an eighth as deep.
		constexpr size_t MOST_TILES_READ = MAXIMUM_MASK_TILES * 8;

		// The revision of a layer nobody has stored yet. The table's own start at 1.
		constexpr uint64_t UNSTORED = 0;

		void StampUnstored(SurfaceMasks &masks, uint64_t revision) {
			for (SurfaceMaskLayer &layer : masks.Layers)
				if (layer.Revision == UNSTORED) layer.Revision = revision;
		}

		// Lays an instance's paint over new cells: another size, or a part whose
		// size changed. Nothing when it would not fit. Every layer is unstored.
		std::optional<SurfaceMasks>
		LaidAnew(const SurfaceMasks &masks, float cellSize, const core::Vector3 &size) {
			SurfaceMasks next;
			next.CellSize = cellSize;
			next.PaintedSize = size;
			const core::Vector3 grow = size / detail::PaintedSizeFor(masks.PaintedSize);
			const detail::GridPoint growth{grow.X, grow.Y, grow.Z};
			// Zero where a part of no size comes from, and no number where it goes.
			if (!Finite(grow) || !(std::min({grow.X, grow.Y, grow.Z}) > 0.0f)) return std::nullopt;
			const double oldCell = masks.CellSize, cell = cellSize;
			const double oldTile = oldCell * MASK_TILE_CELLS, tile = cell * MASK_TILE_CELLS;
			size_t held = 0, read = 0;
			for (const SurfaceMaskLayer &layer : masks.Layers) {
				const OldGrid old(layer, oldCell, growth);
				// The new tiles any old one reaches.
				std::vector<uint64_t> wanted;
				for (const uint64_t key : layer.Keys) {
					const detail::TilePlace place = detail::PlaceOfTile(key);
					const size_t axis = place.Facing / 2;
					const auto span = [](int64_t at, double from, double scale, double to) {
						const double low = static_cast<double>(at) * from * scale;
						const double high = static_cast<double>(at + 1) * from * scale;
						const int64_t first = detail::PlaceOnGrid(std::floor(low / to));
						return std::pair{
							first, std::max(first, detail::PlaceOnGrid(std::ceil(high / to)) - 1)
						};
					};
					const auto [slice0, slice1] = span(
						place.Slice, detail::SliceDepth(oldCell), growth[axis], detail::SliceDepth(cell)
					);
					const auto [u0, u1] = span(place.U, oldTile, growth[detail::AcrossU(axis)], tile);
					const auto [v0, v1] = span(place.V, oldTile, growth[detail::AcrossV(axis)], tile);
					const double count = static_cast<double>(slice1 - slice0 + 1) *
										 static_cast<double>(u1 - u0 + 1) * static_cast<double>(v1 - v0 + 1);
					if (count + static_cast<double>(wanted.size()) > 4.0 * MAXIMUM_MASK_TILES)
						return std::nullopt;
					for (int64_t slice = slice0; slice <= slice1; slice++)
						for (int64_t u = u0; u <= u1; u++)
							for (int64_t v = v0; v <= v1; v++)
								if (const auto made = detail::TileKey(place.Facing, slice, u, v))
									wanted.push_back(*made);
				}
				std::ranges::sort(wanted);
				wanted.erase(std::ranges::unique(wanted).begin(), wanted.end());

				SurfaceMaskLayer fresh;
				fresh.Mask = layer.Mask;
				fresh.Revision = UNSTORED;
				for (const uint64_t key : wanted) {
					const detail::TilePlace place = detail::PlaceOfTile(key);
					const double low = static_cast<double>(place.Slice) * detail::SliceDepth(cell);
					const std::span<const int64_t> slices =
						old.Between(place.Facing, low, low + detail::SliceDepth(cell));
					read += slices.size();
					if (read > MOST_TILES_READ) return std::nullopt;
					MaskTile made;
					uint8_t most = 0;
					for (int32_t v = 0; v < MASK_TILE_CELLS; v++) {
						for (int32_t u = 0; u < MASK_TILE_CELLS; u++) {
							const float weight = old.Read(
								place.Facing,
								slices,
								(static_cast<double>(place.U * MASK_TILE_CELLS + u) + 0.5) * cell,
								(static_cast<double>(place.V * MASK_TILE_CELLS + v) + 0.5) * cell
							);
							uint8_t &into = made.Weights[static_cast<size_t>(v * MASK_TILE_CELLS + u)];
							into = static_cast<uint8_t>(std::lround(weight));
							most = std::max(most, into);
						}
					}
					if (most == 0) continue;
					if (++held > MAXIMUM_MASK_TILES) return std::nullopt;
					fresh.Keys.push_back(key);
					fresh.Tiles.push_back(made);
				}
				if (!fresh.Keys.empty()) next.Layers.push_back(std::move(fresh));
			}
			return next;
		}

		// Says that an instance keeps the paint it has, because it could not be laid
		// over new cells. Its author sees no other reason.
		void WarnKept(const ecs::Store &store, ecs::Entity holder, std::string_view change) {
			ENGINE_WARN(
				"the paint of '{}' stays as it was: it cannot be laid out for {} within what one instance "
				"holds",
				store.GetFullName(holder),
				change
			);
		}

		// The paint an edit starts from, laid anew when the part changed size.
		// Nothing, with a warning, when it would not fit. Writes nothing, because its callers hold a
		// placed surface.
		std::optional<SurfaceMasks> MasksToEdit(const ecs::Store &store, ecs::Entity holder) {
			const SurfaceMasks *held = store.Get<SurfaceMasks>(holder);
			if (held == nullptr) return Unpainted(store, holder);
			if (!Resized(store, holder, *held)) return *held;
			const core::Vector3 size = detail::PaintedSizeFor(store.Get<Bounds>(holder)->HalfExtent * 2.0f);
			std::optional<SurfaceMasks> next = LaidAnew(*held, held->CellSize, size);
			if (!next) WarnKept(store, holder, "the part's new size");
			return next;
		}

		// Merges what was gathered for one instance and writes it.
		void Commit(
			ecs::Store &store,
			ecs::Entity holder,
			SurfaceMasks masks,
			const core::Name &mask,
			detail::TileScratch &scratch,
			MaskBrushMode mode,
			MaskEdit &edit
		) {
			if (scratch.Empty()) return;
			const uint64_t revision = detail::TakeMaskRevision(store);
			StampUnstored(masks, revision);
			switch (MergeTiles(masks, mask, scratch, mode, revision)) {
			case Merge::Same:
				return;
			case Merge::Refused:
				edit.Refused++;
				return;
			case Merge::Changed:
				detail::StoreMasks(store, holder, std::move(masks));
				edit.Surfaces++;
				return;
			}
		}

		// A stamp in one part's own space.
		struct LocalStamp {
			core::Vector3 Position;
			core::Vector3 Normal;
		};

		// Presses every stamp on one part. The stamps are in ascending X, so a
		// triangle finds the ones in reach without looking at the rest.
		void PressStamps(
			const detail::PlacedSurface &placed,
			const detail::MaskSpace &space,
			const MaskBrush &brush,
			std::span<const LocalStamp> stamps,
			detail::TileScratch &scratch
		) {
			const core::Vector3 around{brush.Radius, brush.Radius, brush.Radius};
			core::AABB reach{stamps.front().Position, stamps.front().Position};
			for (const LocalStamp &stamp : stamps)
				reach = reach.Union({stamp.Position, stamp.Position});
			reach = {reach.Minimum - around, reach.Maximum + around};
			std::vector<uint32_t> triangles;
			placed.TrianglesIn(reach, triangles);

			const float hardness = std::clamp(brush.Hardness, 0.0f, 1.0f);
			const float strength = std::clamp(brush.Strength, 0.0f, 1.0f) * 255.0f;
			for (const uint32_t index : triangles) {
				const core::math::Triangle corners = placed.TriangleAt(index);
				const core::Vector3 normal = core::math::triangles::Normal(corners);
				if (normal.MagnitudeSquared() == 0.0f) continue;
				const core::AABB box = core::AABB{corners.A, corners.A}
										   .Union({corners.B, corners.B})
										   .Union({corners.C, corners.C});
				const detail::GridTriangle triangle = detail::PlaceTriangle(space, corners);
				const detail::FacingPlane &plane = triangle.Plane;
				const size_t axisU = detail::AcrossU(plane.Axis), axisV = detail::AcrossV(plane.Axis);
				const double slice = detail::SliceDepth(space.Cell);

				auto stamp = std::ranges::lower_bound(
					stamps, box.Minimum.X - brush.Radius, {}, [](const LocalStamp &at) {
						return at.Position.X;
					}
				);
				for (; stamp != stamps.end() && stamp->Position.X <= box.Maximum.X + brush.Radius; ++stamp) {
					if (!brush.AllSides && normal.Dot(stamp->Normal) <= FACING_LIMIT) continue;
					const core::Vector3 nearest =
						core::math::triangles::ClosestPoint(stamp->Position, corners);
					if ((nearest - stamp->Position).MagnitudeSquared() > brush.Radius * brush.Radius)
						continue;

					// The brush's box across the facing. The grid can be stretched and,
					// for terrain, turned against the part.
					const detail::GridPoint middle = space.ToGrid(stamp->Position);
					const auto reachAlong = [&](size_t axis) {
						const float scale = axis == 0	? space.Scale.X
											: axis == 1 ? space.Scale.Y
														: space.Scale.Z;
						return static_cast<double>(brush.Radius) * scale;
					};
					const double reachU = reachAlong(axisU), reachV = reachAlong(axisV);
					detail::EachReadCell(
						triangle,
						space.Cell,
						middle[axisU] - reachU,
						middle[axisV] - reachV,
						middle[axisU] + reachU,
						middle[axisV] + reachV,
						[&](int64_t cellU, int64_t cellV) {
							detail::GridPoint cell;
							cell[axisU] = (static_cast<double>(cellU) + 0.5) * space.Cell;
							cell[axisV] = (static_cast<double>(cellV) + 0.5) * space.Cell;
							cell[plane.Axis] = plane.DepthAt(cell[axisU], cell[axisV]);
							const float distance = (space.ToLocal(cell) - stamp->Position).Magnitude();
							const float weight = strength * Falloff(distance / brush.Radius, hardness);
							scratch.Raise(
								plane.Facing(),
								static_cast<int64_t>(std::floor(cell[plane.Axis] / slice)),
								cellU,
								cellV,
								static_cast<uint8_t>(std::lround(weight))
							);
						}
					);
				}
			}
		}

		// The stamps that reach one part, in its own space and by ascending X.
		std::vector<LocalStamp> StampsOn(
			const detail::PlacedSurface &placed, const MaskBrush &brush, std::span<const MaskStamp> stamps
		) {
			const core::Vector3 half = placed.Size * 0.5f;
			const core::AABB box{half * -1.0f, half};
			std::vector<LocalStamp> found;
			for (const MaskStamp &stamp : stamps) {
				if (!Finite(stamp.Position) || !Finite(stamp.Normal)) continue;
				const core::Vector3 local = placed.Frame.PointToObjectSpace(stamp.Position);
				if ((box.ClosestPoint(local) - local).MagnitudeSquared() > brush.Radius * brush.Radius)
					continue;
				found.push_back({local, placed.Frame.VectorToObjectSpace(stamp.Normal)});
			}
			return found;
		}

		// Gives each stamp without a normal the one of the nearest triangle, and
		// drops a stamp that reaches none.
		void
		FaceStamps(detail::PlacedSurface &placed, const MaskBrush &brush, std::vector<LocalStamp> &stamps) {
			if (brush.AllSides) return;
			std::vector<uint32_t> triangles;
			const core::Vector3 around{brush.Radius, brush.Radius, brush.Radius};
			std::erase_if(stamps, [&](LocalStamp &stamp) {
				if (stamp.Normal.MagnitudeSquared() > 0.0f) return false;
				placed.TrianglesIn({stamp.Position - around, stamp.Position + around}, triangles);
				float nearest = brush.Radius * brush.Radius;
				bool reached = false;
				for (const uint32_t index : triangles) {
					const core::math::Triangle corners = placed.TriangleAt(index);
					const float distance =
						(core::math::triangles::ClosestPoint(stamp.Position, corners) - stamp.Position)
							.MagnitudeSquared();
					if (distance > nearest || (reached && distance == nearest)) continue;
					nearest = distance;
					reached = true;
					stamp.Normal = core::math::triangles::Normal(corners);
				}
				return !reached;
			});
		}

		// Every part in Workspace a stroke's box touches, by entity id.
		std::vector<ecs::Entity>
		SurfacesInReach(ecs::Store &store, const MaskBrush &brush, std::span<const MaskStamp> stamps) {
			std::optional<core::AABB> reach;
			for (const MaskStamp &stamp : stamps) {
				if (!Finite(stamp.Position)) continue;
				const core::AABB at{stamp.Position, stamp.Position};
				reach = reach ? reach->Union(at) : at;
			}
			std::vector<ecs::Entity> found;
			if (!reach) return found;
			const core::Vector3 around{brush.Radius, brush.Radius, brush.Radius};
			const core::AABB box{reach->Minimum - around, reach->Maximum + around};
			store.Each<const Transform, const Bounds, const Visual>(
				[&](ecs::Entity part, const Transform &transform, const Bounds &bounds, const Visual &) {
					if (core::OrientedBoxBounds(transform.Frame, bounds.HalfExtent).Overlaps(box))
						found.push_back(part);
				}
			);
			std::erase_if(found, [&](ecs::Entity part) { return !detail::InWorkspace(store, part); });
			std::ranges::sort(found, {}, &ecs::Entity::Id);
			return found;
		}
	}

	void MaskHistory::Keep(const ecs::Store &store, ecs::Entity holder) {
		if (std::ranges::find(Rows, holder, &Row::Holder) != Rows.end()) return;
		const SurfaceMasks *held = store.Get<SurfaceMasks>(holder);
		Rows.push_back({holder, held != nullptr ? std::optional(*held) : std::nullopt});
	}

	MaskEdit PaintSurfaces(
		ecs::Store &store,
		const MaskBrush &brush,
		std::span<const MaskStamp> stamps,
		std::span<const ecs::Entity> surfaces,
		MaskHistory *history
	) {
		ENGINE_PROFILE("paint surfaces");
		MaskEdit edit;
		if (stamps.empty() || !(brush.Radius > 0.0f) || !std::isfinite(brush.Radius) ||
			!(brush.Strength > 0.0f) || !brush.Mask.IsValid())
			return edit;

		ENGINE_DELTA("scene.masks.surfaces.paint");
		// Paint is kept by holder, and a terrain's chunks share one.
		std::vector<std::pair<ecs::Entity, ecs::Entity>> parts;
		std::vector<ecs::Entity> inReach;
		if (surfaces.empty()) {
			inReach = SurfacesInReach(store, brush, stamps);
			surfaces = inReach;
		}
		std::vector<ecs::Entity> laid;
		for (const ecs::Entity surface : surfaces) {
			if (!store.Alive(surface)) continue;
			const ecs::Entity holder = MaskHolderOf(store, surface);
			if (!CanWearMasks(store, holder)) continue;
			if (surface == holder) {
				detail::SurfacesOf(store, holder, laid);
				for (const ecs::Entity part : laid)
					parts.emplace_back(holder, part);
			} else {
				parts.emplace_back(holder, surface);
			}
		}
		const auto order = [](const auto &one, const auto &other) {
			return one.first.Id != other.first.Id ? one.first.Id < other.first.Id
												  : one.second.Id < other.second.Id;
		};
		std::ranges::sort(parts, order);
		parts.erase(std::ranges::unique(parts).begin(), parts.end());

		// Whether the mask can have a row is known before any part is changed.
		if (brush.Mode == MaskBrushMode::Paint && !parts.empty() && !RegisterSurfaceMask(store, brush.Mask))
			return {0, parts.size()};

		for (size_t at = 0; at < parts.size();) {
			const ecs::Entity holder = parts[at].first;
			size_t end = at;
			while (end < parts.size() && parts[end].first == holder)
				end++;

			std::optional<SurfaceMasks> masks;
			detail::TileScratch scratch;
			bool refused = false;
			for (; at < end; at++) {
				if (refused) continue;
				std::optional<detail::PlacedSurface> placed = detail::PlaceSurface(store, parts[at].second);
				if (!placed) continue;
				std::vector<LocalStamp> local = StampsOn(*placed, brush, stamps);
				if (local.empty()) continue;
				if (local.size() > STAMPS_WORTH_A_TREE) placed->IndexTriangles();
				FaceStamps(*placed, brush, local);
				if (local.empty()) continue;
				std::ranges::stable_sort(local, {}, [](const LocalStamp &stamp) { return stamp.Position.X; });
				if (!masks) {
					masks = MasksToEdit(store, holder);
					const double across = masks ? brush.Radius / masks->CellSize : 0.0;
					// One press wider than the instance can hold would be gathered in
					// full only to be refused.
					refused = !masks || std::numbers::pi * across * across > MOST_CELLS;
					if (refused) continue;
				}
				PressStamps(*placed, detail::SpaceOf(store, *placed, *masks), brush, local, scratch);
			}
			if (refused) {
				edit.Refused++;
			} else if (masks) {
				if (history != nullptr) history->Keep(store, holder);
				Commit(store, holder, std::move(*masks), brush.Mask, scratch, brush.Mode, edit);
			}
		}
		return edit;
	}

	MaskEdit FillSurface(
		ecs::Store &store,
		ecs::Entity surface,
		const core::Name &mask,
		float weight,
		const core::Vector3 &normal
	) {
		ENGINE_PROFILE("fill surface");
		MaskEdit edit;
		const ecs::Entity holder = store.Alive(surface) ? MaskHolderOf(store, surface) : ecs::NULL_ENTITY;
		if (holder == ecs::NULL_ENTITY || !CanWearMasks(store, holder) || !mask.IsValid() ||
			!(weight > 0.0f) || !Finite(normal))
			return edit;
		std::optional<SurfaceMasks> masks = MasksToEdit(store, holder);
		std::vector<ecs::Entity> parts;
		detail::SurfacesOf(store, holder, parts);
		const auto value = static_cast<uint8_t>(std::lround(std::clamp(weight, 0.0f, 1.0f) * 255.0f));
		const core::Vector3 side = normal.Unit();

		// The area is known before a cell is written, so a part far too large is
		// refused at once.
		double cells = 0.0;
		std::vector<std::pair<detail::PlacedSurface, std::vector<uint32_t>>> filled;
		for (const ecs::Entity part : parts) {
			const std::optional<detail::PlacedSurface> placed = detail::PlaceSurface(store, part);
			if (!placed || !masks) continue;
			const core::Vector3 local = placed->Frame.VectorToObjectSpace(side);
			std::vector<uint32_t> &triangles = filled.emplace_back(*placed, std::vector<uint32_t>{}).second;
			for (size_t index = 0; index < placed->TriangleCount(); index++) {
				const core::math::Triangle corners = placed->TriangleAt(index);
				const core::Vector3 facing = core::math::triangles::Normal(corners);
				if (facing.MagnitudeSquared() == 0.0f) continue;
				if (side.MagnitudeSquared() > 0.0f && facing.Dot(local) < FILL_FACING_LIMIT) continue;
				triangles.push_back(static_cast<uint32_t>(index));
				cells += core::math::triangles::Area(corners) / (masks->CellSize * masks->CellSize);
			}
		}
		if (!masks || cells > MOST_CELLS * 2.0) {
			edit.Refused++;
			return edit;
		}

		detail::TileScratch scratch;
		constexpr double EVERYWHERE = 1e30;
		for (const auto &[placed, triangles] : filled) {
			const detail::MaskSpace space = detail::SpaceOf(store, placed, *masks);
			const double slice = detail::SliceDepth(space.Cell);
			for (const uint32_t index : triangles) {
				const detail::GridTriangle triangle = detail::PlaceTriangle(space, placed.TriangleAt(index));
				detail::EachReadCell(
					triangle,
					space.Cell,
					-EVERYWHERE,
					-EVERYWHERE,
					EVERYWHERE,
					EVERYWHERE,
					[&](int64_t cellU, int64_t cellV) {
						const double depth = triangle.Plane.DepthAt(
							(static_cast<double>(cellU) + 0.5) * space.Cell,
							(static_cast<double>(cellV) + 0.5) * space.Cell
						);
						scratch.Raise(
							triangle.Plane.Facing(),
							static_cast<int64_t>(std::floor(depth / slice)),
							cellU,
							cellV,
							value
						);
					}
				);
			}
		}
		// The first write, after the last look at a borrowed mesh.
		if (!RegisterSurfaceMask(store, mask)) {
			edit.Refused++;
			return edit;
		}
		Commit(store, holder, std::move(*masks), mask, scratch, MaskBrushMode::Paint, edit);
		return edit;
	}

	bool ClearSurface(ecs::Store &store, ecs::Entity surface, const core::Name &mask) {
		const ecs::Entity holder = store.Alive(surface) ? MaskHolderOf(store, surface) : ecs::NULL_ENTITY;
		const SurfaceMasks *held = holder != ecs::NULL_ENTITY ? store.Get<SurfaceMasks>(holder) : nullptr;
		if (held == nullptr || held->Layers.empty() || (mask.IsValid() && held->Find(mask) == nullptr))
			return false;
		SurfaceMasks masks = *held;
		std::erase_if(masks.Layers, [&](const SurfaceMaskLayer &layer) {
			return !mask.IsValid() || layer.Mask == mask;
		});
		detail::StoreMasks(store, holder, std::move(masks));
		return true;
	}

	bool SetMaskCellSize(ecs::Store &store, ecs::Entity surface, float cellSize) {
		const ecs::Entity holder = store.Alive(surface) ? MaskHolderOf(store, surface) : ecs::NULL_ENTITY;
		if (holder == ecs::NULL_ENTITY || !CanWearMasks(store, holder) ||
			!(cellSize >= MINIMUM_MASK_CELL_SIZE) || !(cellSize <= MAXIMUM_MASK_CELL_SIZE))
			return false;
		const SurfaceMasks *held = store.Get<SurfaceMasks>(holder);
		if (held == nullptr || held->Layers.empty()) {
			SurfaceMasks masks = Unpainted(store, holder);
			masks.CellSize = cellSize;
			if (held != nullptr ? held->CellSize != cellSize || held->PaintedSize != masks.PaintedSize
								: cellSize != DEFAULT_MASK_CELL_SIZE)
				detail::StoreMasks(store, holder, std::move(masks));
			return true;
		}
		if (held->CellSize == cellSize) return true;
		const core::Vector3 size = Unpainted(store, holder).PaintedSize;
		std::optional<SurfaceMasks> next = LaidAnew(*held, cellSize, size);
		if (!next) {
			WarnKept(store, holder, "the new cell size");
			return false;
		}
		StampUnstored(*next, detail::TakeMaskRevision(store));
		detail::StoreMasks(store, holder, std::move(*next));
		return true;
	}
}
