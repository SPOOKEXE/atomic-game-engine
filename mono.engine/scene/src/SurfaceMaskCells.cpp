// The painted cells of parts, for an overlay: collected for one box, or kept for
// as long as what they were made from stays the same.

#include "SurfaceMaskGrid.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/math/Triangles.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/SurfaceMasks.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <map>
#include <utility>

namespace engine::scene {
	namespace {
		// Triangles one job cuts into cells.
		constexpr size_t CELL_JOB_TRIANGLES = 256;

		// The most cells one part keeps whole. A part with more is asked again for each box.
		constexpr size_t MAXIMUM_PIECE_CELLS = size_t{1} << 15;
		// The most cells a cache keeps for parts its last box did not reach, about 20 MiB.
		constexpr size_t MAXIMUM_KEPT_CELLS = size_t{1} << 18;

		// Adds the cells of one triangle whose middle is within `bounds`, until `out` holds
		// `maximum`. No bounds are all of them.
		void AppendTriangleCells(
			const detail::PlacedSurface &placed,
			const detail::MaskSpace &space,
			const SurfaceMaskLayer &layer,
			const detail::PaintedColumns &columns,
			const core::math::Triangle &corners,
			const core::AABB *bounds,
			size_t maximum,
			std::vector<MaskCell> &out
		) {
			const core::Vector3 facing = core::math::triangles::Normal(corners);
			if (facing.MagnitudeSquared() == 0.0f) return;
			const detail::GridTriangle triangle = detail::PlaceTriangle(space, corners);
			const detail::FacingPlane &plane = triangle.Plane;
			const size_t axisU = detail::AcrossU(plane.Axis), axisV = detail::AcrossV(plane.Axis);
			const core::Vector3 normal = placed.Frame.VectorToWorldSpace(facing);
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
			constexpr double FAR = 1e30;
			double lowU = -FAR, lowV = -FAR, highU = FAR, highV = FAR;
			if (bounds != nullptr) {
				std::swap(lowU, highU);
				std::swap(lowV, highV);
				const core::AABB asked = detail::LocalBox(placed.Frame, *bounds);
				for (const float x : {asked.Minimum.X, asked.Maximum.X})
					for (const float y : {asked.Minimum.Y, asked.Maximum.Y})
						for (const float z : {asked.Minimum.Z, asked.Maximum.Z}) {
							const detail::GridPoint at = space.ToGrid({x, y, z});
							lowU = std::min(lowU, at[axisU]);
							lowV = std::min(lowV, at[axisV]);
							highU = std::max(highU, at[axisU]);
							highV = std::max(highV, at[axisV]);
						}
			}
			columns.EachCell(
				triangle, space.Cell, lowU, lowV, highU, highV, [&](int64_t, int64_t, double u, double v) {
					if (out.size() >= maximum) return;
					const core::Vector3 middle = corner(u, v);
					if (bounds != nullptr && !bounds->Contains(middle)) return;
					const float weight = detail::ReadWeight(layer, plane, space.Cell, u, v);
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
					cell.Middle = middle;
					cell.Normal = normal;
					cell.Weight = weight / 255.0f;
					out.push_back(cell);
				}
			);
		}

		// Adds the cells of one part, by triangle, until `out` holds `maximum`. The triangles are
		// shared out over the workers and joined in their order.
		void AppendPartCells(
			const detail::PlacedSurface &placed,
			const detail::MaskSpace &space,
			const SurfaceMaskLayer &layer,
			const detail::PaintedColumns &columns,
			const core::AABB *bounds,
			size_t maximum,
			std::vector<MaskCell> &out
		) {
			if (out.size() >= maximum) return;
			if (bounds != nullptr && !placed.WorldBounds().Overlaps(*bounds)) return;
			std::optional<core::AABB> box = detail::PaintedBox(layer, space, placed);
			if (!box) return;
			if (bounds != nullptr) {
				const core::AABB asked = detail::LocalBox(placed.Frame, *bounds);
				if (!asked.Overlaps(*box)) return;
				box = core::AABB{asked.ClosestPoint(box->Minimum), asked.ClosestPoint(box->Maximum)};
			}
			std::vector<uint32_t> triangles;
			placed.TrianglesIn(*box, triangles);
			const size_t jobs = (triangles.size() + CELL_JOB_TRIANGLES - 1) / CELL_JOB_TRIANGLES;
			if (jobs <= 1) {
				for (const uint32_t index : triangles)
					AppendTriangleCells(
						placed, space, layer, columns, placed.TriangleAt(index), bounds, maximum, out
					);
				return;
			}
			const size_t room = maximum - out.size();
			std::vector<std::vector<MaskCell>> found(jobs);
			parallel::Jobs::For(
				jobs,
				1,
				[&](size_t first, size_t last) {
					for (size_t job = first; job < last; job++) {
						const size_t end = std::min((job + 1) * CELL_JOB_TRIANGLES, triangles.size());
						for (size_t at = job * CELL_JOB_TRIANGLES; at < end; at++)
							AppendTriangleCells(
								placed,
								space,
								layer,
								columns,
								placed.TriangleAt(triangles[at]),
								bounds,
								room,
								found[job]
							);
					}
				},
				2
			);
			for (const std::vector<MaskCell> &cells : found) {
				const size_t taken = std::min(cells.size(), maximum - out.size());
				out.insert(out.end(), cells.begin(), cells.begin() + static_cast<std::ptrdiff_t>(taken));
			}
		}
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
		if (!store.Alive(surface) || maximum == 0) return;
		const ecs::Entity holder = MaskHolderOf(store, surface);
		const SurfaceMasks *masks = store.Get<SurfaceMasks>(holder);
		const SurfaceMaskLayer *layer = masks != nullptr ? masks->Find(mask) : nullptr;
		if (layer == nullptr) return;
		const detail::PaintedColumns columns(*layer);
		std::vector<ecs::Entity> parts;
		detail::SurfacesOf(store, holder, parts);
		for (const ecs::Entity part : parts)
			if (const std::optional<detail::PlacedSurface> placed = detail::PlaceSurface(store, part))
				AppendPartCells(
					*placed, detail::SpaceOf(store, *placed, *masks), *layer, columns, &bounds, maximum, out
				);
	}

	struct MaskCellCache::State {
		// One part wearing one mask.
		struct Piece {
			enum class Holds : uint8_t {
				// Nobody asked for its cells yet.
				Nothing,
				Whole,
				// It has more cells than a part keeps.
				TooMany,
			};
			core::Name Mask;
			ecs::Entity Holder;
			ecs::Entity Surface;
			detail::SurfaceLook Look;
			Holds Has = Holds::Nothing;
			// The part's box, once it was asked for.
			std::optional<core::AABB> Bounds;
			std::vector<MaskCell> Cells;
			// The box round the middles of `Cells`.
			std::optional<core::AABB> Middles;
			// What the last box took of a part that does not lie wholly in it.
			std::vector<MaskCell> Near;
			uint64_t AskedAt = 0;
		};

		uint64_t Store = 0;
		world::WorldPoint Zero;
		// By the order of the masks asked for, then by holder and part.
		std::vector<Piece> Pieces;
		uint64_t Asked = 0;
	};

	MaskCellCache::MaskCellCache() : Held(std::make_unique<State>()) {}
	MaskCellCache::~MaskCellCache() = default;
	MaskCellCache::MaskCellCache(MaskCellCache &&) noexcept = default;
	MaskCellCache &MaskCellCache::operator=(MaskCellCache &&) noexcept = default;

	bool MaskCellCache::Refresh(const ecs::Store &store, std::span<const core::Name> masks) {
		ENGINE_PROFILE("refresh mask cells");
		ENGINE_DELTA("scene.masks.cells.refresh");
		State &state = *Held;
		const world::WorldPoint zero = world::WorldPointOf(store, core::Vector3{});
		bool same = true;
		// Terrain's paint lies by the place in the world, so a moved zero moves all of it.
		if (state.Store != store.Identity() || state.Zero.X != zero.X || state.Zero.Y != zero.Y ||
			state.Zero.Z != zero.Z) {
			same = state.Pieces.empty();
			state.Pieces.clear();
		}
		state.Store = store.Identity();
		state.Zero = zero;

		std::vector<State::Piece> before = std::move(state.Pieces);
		state.Pieces.clear();
		state.Pieces.reserve(before.size());
		// Both walks go the same way, so a piece is nearly always the next one. The rest are found
		// by this, made when the first is not.
		std::map<std::pair<uint32_t, uint64_t>, size_t> places;
		size_t next = 0;
		const auto known = [&](const core::Name &mask, ecs::Entity surface) -> State::Piece * {
			const auto is = [&](size_t at) {
				return at < before.size() && before[at].Surface == surface && before[at].Mask == mask;
			};
			if (is(next)) return &before[next++];
			same = false;
			if (places.empty())
				for (size_t at = 0; at < before.size(); at++)
					places.emplace(std::pair{before[at].Mask.Id(), before[at].Surface.Id}, at);
			const auto found = places.find({mask.Id(), surface.Id});
			if (found == places.end() || found->second < next) return nullptr;
			next = found->second + 1;
			return &before[found->second];
		};

		std::vector<ecs::Entity> parts;
		for (const core::Name &mask : masks)
			for (const ecs::Entity holder : PaintedSurfaces(store, mask)) {
				const SurfaceMasks &worn = *store.Get<SurfaceMasks>(holder);
				const SurfaceMaskLayer &layer = *worn.Find(mask);
				detail::SurfacesOf(store, holder, parts);
				for (const ecs::Entity part : parts) {
					const detail::SurfaceLook look = detail::LookOf(store, part, worn, layer);
					State::Piece *old = known(mask, part);
					if (old != nullptr && old->Look == look) {
						state.Pieces.push_back(std::move(*old));
						continue;
					}
					same = false;
					State::Piece &piece = state.Pieces.emplace_back();
					piece.Mask = mask;
					piece.Holder = holder;
					piece.Surface = part;
					piece.Look = look;
				}
			}
		return !same || state.Pieces.size() != before.size();
	}

	size_t MaskCellCache::Collect(
		const ecs::Store &store, const core::AABB &bounds, size_t maximum, std::vector<Run> &out
	) {
		ENGINE_PROFILE("collect mask cells");
		out.clear();
		State &state = *Held;
		state.Asked++;
		// The pieces of one terrain follow each other and wear one layer.
		const SurfaceMaskLayer *worn = nullptr;
		std::optional<detail::PaintedColumns> columns;
		size_t total = 0;
		for (State::Piece &piece : state.Pieces) {
			if (total >= maximum) break;
			if (piece.Bounds && !piece.Bounds->Overlaps(bounds)) continue;
			if (piece.Has != State::Piece::Holds::Whole) {
				const SurfaceMasks *masks =
					store.Alive(piece.Holder) ? store.Get<SurfaceMasks>(piece.Holder) : nullptr;
				const SurfaceMaskLayer *layer = masks != nullptr ? masks->Find(piece.Mask) : nullptr;
				std::optional<detail::PlacedSurface> placed;
				if (layer != nullptr) placed = detail::PlaceSurface(store, piece.Surface);
				if (!placed) continue;
				piece.Bounds = placed->WorldBounds();
				if (!piece.Bounds->Overlaps(bounds)) continue;
				if (layer != worn) columns.emplace(*layer);
				worn = layer;
				const detail::MaskSpace space = detail::SpaceOf(store, *placed, *masks);
				if (piece.Has == State::Piece::Holds::Nothing) {
					AppendPartCells(
						*placed, space, *layer, *columns, nullptr, MAXIMUM_PIECE_CELLS, piece.Cells
					);
					if (piece.Cells.size() < MAXIMUM_PIECE_CELLS) {
						piece.Has = State::Piece::Holds::Whole;
						piece.Cells.shrink_to_fit();
						for (const MaskCell &cell : piece.Cells) {
							const core::AABB middle{cell.Middle, cell.Middle};
							piece.Middles = piece.Middles ? piece.Middles->Union(middle) : middle;
						}
					} else {
						piece.Has = State::Piece::Holds::TooMany;
						piece.Cells = {};
					}
				}
				if (piece.Has == State::Piece::Holds::TooMany) {
					piece.Near.clear();
					AppendPartCells(*placed, space, *layer, *columns, &bounds, maximum - total, piece.Near);
				}
			}
			piece.AskedAt = state.Asked;
			std::span<const MaskCell> taken = piece.Near;
			if (piece.Has == State::Piece::Holds::Whole) {
				if (!piece.Middles || !piece.Middles->Overlaps(bounds)) continue;
				if (bounds.Contains(piece.Middles->Minimum) && bounds.Contains(piece.Middles->Maximum)) {
					taken = piece.Cells;
				} else {
					piece.Near.clear();
					for (const MaskCell &cell : piece.Cells)
						if (bounds.Contains(cell.Middle)) piece.Near.push_back(cell);
					taken = piece.Near;
				}
				taken = taken.first(std::min(taken.size(), maximum - total));
			}
			if (taken.empty()) continue;
			out.push_back({piece.Mask, taken});
			total += taken.size();
		}

		size_t kept = 0;
		for (const State::Piece &piece : state.Pieces)
			kept += piece.Cells.size() + piece.Near.size();
		if (kept > MAXIMUM_KEPT_CELLS)
			for (State::Piece &piece : state.Pieces) {
				if (piece.AskedAt == state.Asked) continue;
				if (piece.Has == State::Piece::Holds::Whole) piece.Has = State::Piece::Holds::Nothing;
				piece.Cells = {};
				piece.Near = {};
				piece.Middles.reset();
			}
		return total;
	}
}
