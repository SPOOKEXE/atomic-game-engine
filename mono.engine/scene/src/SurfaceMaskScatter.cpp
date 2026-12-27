// Evenly spread places on painted surfaces.
//
// **Candidates first.** For each facing the world has a flat grid of cells, and
// each cell one place in it from the seed. A candidate is where that place meets
// a triangle of that facing. Which triangle, part or box asked for it changes
// nothing, and an edge between two triangles gives it to one of them, so a mesh
// has no seams and neither do two parts side by side.
//
// **Then the spacing.** Every candidate has a random rank. One that outranks all
// the undecided ones in reach stays and strikes the others, and that is repeated
// `ROUNDS` times. A plain walk by rank would pack slightly closer, but there one
// point can hang on another at any distance, and a box would have to look at the
// whole world to agree with its neighbour. Here nothing further than `REACH`
// spacings matters, so a box looks that far past its sides.
//
// **Then the paint.** Weight, slope and box choose among the places that stay.
// Unpainted ground of a painted part takes part in the spacing too, which is why
// painting more adds points and moves none.

#include "SurfaceMaskGrid.hpp"

#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/math/Triangles.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <map>
#include <memory>
#include <numbers>
#include <numeric>
#include <optional>

namespace engine::scene {
	namespace {
		using detail::GridPoint;

		// Rounds of striking out. On flat ground at a spacing of one, with the cell
		// below, 1, 2, 3 and 4 rounds keep 0.33, 0.49, 0.53 and 0.54 points a square
		// metre and any number keeps 0.54. Each round makes a box look further.
		constexpr int ROUNDS = 3;
		// How many spacings away a candidate can still change whether one stays.
		// The first round looks one spacing around, and each later one two further.
		constexpr double REACH = 2.0 * ROUNDS - 1.0;
		// The side of a candidate cell in spacings. At three rounds 0.4 keeps 0.57
		// points for 2.3 times the candidates, and 0.8 keeps 0.49 for 0.57 times.
		constexpr double CANDIDATE_CELL = 0.6;
		// Two places crowd each other when their normals are within 60 degrees, as a
		// cosine. The bare side of a block would otherwise thin out the points along
		// the edge of its painted top, and so would the hidden sides where two
		// blocks touch.
		constexpr float SAME_SIDE = 0.5f;

		// What the hashes of one cell are for. Numbers keep meaning across versions
		// of a saved seed, so none is ever reused.
		enum class Stream : uint64_t { Jitter = 1, Rank = 2, Key = 3, Keep = 4 };

		uint64_t Mix(uint64_t value) {
			value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
			value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
			return value ^ (value >> 31);
		}

		uint64_t Join(uint64_t hash, uint64_t next) {
			return Mix(hash + 0x9E3779B97F4A7C15ull + next);
		}

		// A number from 0 up to 1 made of 32 bits.
		double Share(uint64_t bits) {
			return static_cast<double>(bits & 0xFFFFFFFFull) * 0x1p-32;
		}

		struct Painted;

		// A place a point could stand. Most are struck out, so where it is in the world
		// and what is painted there are worked out for those that stay.
		struct Candidate {
			// In the grid's space.
			GridPoint At;
			uint64_t Rank = 0;
			uint64_t Cell = 0;
			// In the world.
			core::Vector3 Normal;
			// The triangle it lies on, of the part it belongs to.
			uint32_t Triangle = 0;
			const Painted *Part = nullptr;
			ecs::Entity Surface;
		};

		// Whether one candidate stays rather than another. Two parts lying in one
		// plane have the same cell and rank, so depth and then the part decide.
		bool Outranks(const Candidate &one, const Candidate &other) {
			if (one.Rank != other.Rank) return one.Rank > other.Rank;
			if (one.At != other.At) return one.At > other.At;
			return one.Surface.Id < other.Surface.Id;
		}

		struct GridBox {
			GridPoint Low{};
			GridPoint High{};

			bool Meets(const GridBox &other) const {
				for (size_t axis = 0; axis < 3; axis++)
					if (Low[axis] > other.High[axis] || High[axis] < other.Low[axis]) return false;
				return true;
			}
			bool Holds(const GridPoint &point) const {
				for (size_t axis = 0; axis < 3; axis++)
					if (point[axis] < Low[axis] || point[axis] >= High[axis]) return false;
				return true;
			}
			// Whether another box lies in this one.
			bool Around(const GridBox &other) const {
				for (size_t axis = 0; axis < 3; axis++)
					if (other.Low[axis] < Low[axis] || other.High[axis] > High[axis]) return false;
				return true;
			}
			GridBox Grown(double by) const {
				GridBox box = *this;
				for (size_t axis = 0; axis < 3; axis++) {
					box.Low[axis] -= by;
					box.High[axis] += by;
				}
				return box;
			}
		};

		// The scatter grid: the world from its true zero, or a frame's own space.
		struct ScatterSpace {
			std::optional<core::CFrame> Frame;
			GridPoint Origin{};

			GridPoint ToGrid(const core::Vector3 &world) const {
				const core::Vector3 at = Frame ? Frame->PointToObjectSpace(world) : world;
				return {at.X + Origin[0], at.Y + Origin[1], at.Z + Origin[2]};
			}
			core::Vector3 ToWorld(const GridPoint &grid) const {
				const core::Vector3 at{
					static_cast<float>(grid[0] - Origin[0]),
					static_cast<float>(grid[1] - Origin[1]),
					static_cast<float>(grid[2] - Origin[2])
				};
				return Frame ? Frame->PointToWorldSpace(at) : at;
			}
			GridBox ToGrid(const core::AABB &world) const {
				const core::AABB box = Frame ? detail::LocalBox(*Frame, world) : world;
				GridBox out;
				out.Low = {box.Minimum.X + Origin[0], box.Minimum.Y + Origin[1], box.Minimum.Z + Origin[2]};
				out.High = {box.Maximum.X + Origin[0], box.Maximum.Y + Origin[1], box.Maximum.Z + Origin[2]};
				return out;
			}
			// The world box around a grid box.
			core::AABB ToWorld(const GridBox &box) const {
				const auto corner = [&](const GridPoint &at) {
					return core::Vector3{
						static_cast<float>(at[0] - Origin[0]),
						static_cast<float>(at[1] - Origin[1]),
						static_cast<float>(at[2] - Origin[2])
					};
				};
				const core::AABB local{corner(box.Low), corner(box.High)};
				if (!Frame) return local;
				return core::OrientedBoxBounds(
					core::CFrame(Frame->PointToWorldSpace(local.Centre()), Frame->Rotation()),
					local.Size() * 0.5f
				);
			}
		};

		// One painted part taking part.
		struct Painted {
			detail::PlacedSurface Placed;
			detail::MaskSpace Space;
			const SurfaceMaskLayer *Layer = nullptr;
			// Where the paint is, in the part's own space.
			std::optional<core::AABB> Box;
			// Where its geometry is and where candidates of it are wanted.
			GridBox Extent;
		};

		// Everything a call looks at, gathered once.
		struct Gathered {
			std::vector<Painted> Parts;
			// The painted boxes within the request, each grown by the reach.
			std::vector<GridBox> Wanted;
			ScatterSpace Space;
			GridBox Asked;
		};

		// Starts a call: the grid it uses and the box it asks for.
		Gathered Begin(const ScatterRequest &request, const world::WorldPoint &zero) {
			Gathered gathered;
			gathered.Space.Frame = request.Frame;
			if (!request.Frame) gathered.Space.Origin = {zero.X, zero.Y, zero.Z};
			const GridPoint &origin = gathered.Space.Origin;
			const core::Vector3 &low = request.Bounds.Minimum, &high = request.Bounds.Maximum;
			gathered.Asked = {
				{low.X + origin[0], low.Y + origin[1], low.Z + origin[2]},
				{high.X + origin[0], high.Y + origin[1], high.Z + origin[2]}
			};
			return gathered;
		}

		// Where a part's geometry is, when it has a say in a call. Far parts are known by
		// their box alone.
		std::optional<GridBox> ExtentNear(
			const Gathered &gathered, const ScatterRequest &request, const detail::PlacedSurface &placed
		) {
			const GridBox extent = gathered.Space.ToGrid(placed.WorldBounds());
			if (!extent.Meets(gathered.Asked.Grown(REACH * request.Spacing))) return std::nullopt;
			return extent;
		}

		// The world box around a part's paint. Only for one that has any.
		core::AABB PaintedBounds(const Painted &part) {
			const core::CFrame &frame = part.Placed.Frame;
			return core::OrientedBoxBounds(
				core::CFrame(frame.PointToWorldSpace(part.Box->Centre()), frame.Rotation()),
				part.Box->Size() * 0.5f
			);
		}

		// Works out where candidates are wanted, once every part is in.
		void FindWanted(Gathered &gathered, const ScatterRequest &request) {
			for (const Painted &part : gathered.Parts) {
				if (!part.Box) continue;
				GridBox wanted = gathered.Space.ToGrid(PaintedBounds(part));
				if (!wanted.Meets(gathered.Asked)) continue;
				for (size_t axis = 0; axis < 3; axis++) {
					wanted.Low[axis] = std::max(wanted.Low[axis], gathered.Asked.Low[axis]);
					wanted.High[axis] = std::min(wanted.High[axis], gathered.Asked.High[axis]);
				}
				const GridBox grown = wanted.Grown(REACH * request.Spacing);
				// A box inside an earlier one asks for nothing more, and parts stacked in
				// one place would each ask for all of them.
				if (std::ranges::none_of(gathered.Wanted, [&](const GridBox &held) {
						return held.Around(grown);
					}))
					gathered.Wanted.push_back(grown);
			}
		}

		// Calls `each(part, masks, layer)` for every part painted with a mask.
		void EachPainted(
			const ecs::Store &store,
			const core::Name &mask,
			std::span<const ecs::Entity> holders,
			const auto &each
		) {
			std::vector<ecs::Entity> parts;
			for (const ecs::Entity holder : holders) {
				const SurfaceMasks *masks = store.Get<SurfaceMasks>(holder);
				const SurfaceMaskLayer *layer = masks != nullptr ? masks->Find(mask) : nullptr;
				if (layer == nullptr) continue;
				detail::SurfacesOf(store, holder, parts);
				for (const ecs::Entity part : parts)
					each(part, *masks, *layer);
			}
		}

		Gathered Gather(const ecs::Store &store, const core::Name &mask, const ScatterRequest &request) {
			Gathered gathered = Begin(request, world::WorldPointOf(store, core::Vector3{}));
			std::vector<ecs::Entity> holders;
			if (request.Surface != ecs::NULL_ENTITY) {
				if (store.Alive(request.Surface)) holders.push_back(MaskHolderOf(store, request.Surface));
			} else {
				holders = PaintedSurfaces(store, mask);
			}
			EachPainted(
				store,
				mask,
				holders,
				[&](ecs::Entity part, const SurfaceMasks &masks, const SurfaceMaskLayer &layer) {
					std::optional<detail::PlacedSurface> placed = detail::PlaceSurface(store, part);
					if (!placed) return;
					const std::optional<GridBox> extent = ExtentNear(gathered, request, *placed);
					if (!extent) return;
					Painted painted;
					painted.Placed = std::move(*placed);
					painted.Extent = *extent;
					painted.Space = detail::SpaceOf(store, painted.Placed, masks);
					painted.Layer = &layer;
					painted.Box = detail::PaintedBox(layer, painted.Space, painted.Placed);
					gathered.Parts.push_back(std::move(painted));
				}
			);
			FindWanted(gathered, request);
			return gathered;
		}

		// How many candidates a request would look at, from the area it covers.
		double CandidatesFor(const Gathered &gathered, double spacing) {
			const double cell = spacing * CANDIDATE_CELL;
			double count = 0.0;
			std::vector<uint32_t> triangles;
			for (const GridBox &wanted : gathered.Wanted) {
				const core::AABB world = gathered.Space.ToWorld(wanted);
				for (const Painted &part : gathered.Parts) {
					if (!part.Extent.Meets(wanted)) continue;
					const core::AABB local = detail::LocalBox(part.Placed.Frame, world);
					part.Placed.TrianglesIn(local, triangles);
					for (const uint32_t index : triangles) {
						// The part of a large triangle inside the box, from above.
						const core::math::Triangle corners = part.Placed.TriangleAt(index);
						const core::AABB box = core::AABB{corners.A, corners.A}
												   .Union({corners.B, corners.B})
												   .Union({corners.C, corners.C});
						const core::Vector3 shared =
							core::AABB{local.ClosestPoint(box.Minimum), local.ClosestPoint(box.Maximum)}
								.Size();
						const double across = double{shared.X} * shared.Y + double{shared.Y} * shared.Z +
											  double{shared.Z} * shared.X;
						count +=
							std::min<double>(core::math::triangles::Area(corners), across) / (cell * cell);
					}
				}
			}
			return count;
		}

		bool Acceptable(const ScatterRequest &request) {
			const auto finite = [](const core::Vector3 &at) {
				return std::isfinite(at.X) && std::isfinite(at.Y) && std::isfinite(at.Z);
			};
			return request.Spacing >= MINIMUM_SCATTER_SPACING && std::isfinite(request.Spacing) &&
				   finite(request.Bounds.Minimum) && finite(request.Bounds.Maximum);
		}

		// The candidates of one part within the wanted boxes.
		void AddCandidates(
			const Gathered &gathered,
			const Painted &part,
			const ScatterRequest &request,
			std::vector<Candidate> &out
		) {
			const double cell = static_cast<double>(request.Spacing) * CANDIDATE_CELL;
			std::vector<const GridBox *> boxes;
			for (const GridBox &wanted : gathered.Wanted)
				if (part.Extent.Meets(wanted)) boxes.push_back(&wanted);
			std::vector<uint32_t> triangles;
			for (size_t at = 0; at < boxes.size(); at++) {
				const GridBox &wanted = *boxes[at];
				part.Placed.TrianglesIn(
					detail::LocalBox(part.Placed.Frame, gathered.Space.ToWorld(wanted)), triangles
				);
				for (const uint32_t index : triangles) {
					const core::math::Triangle local = part.Placed.TriangleAt(index);
					const auto place = [&](const core::Vector3 &corner) {
						return gathered.Space.ToGrid(part.Placed.Frame.PointToWorldSpace(corner));
					};
					const detail::GridTriangle triangle =
						detail::GridTriangle::Of({place(local.A), place(local.B), place(local.C)});
					const core::Vector3 flat = core::math::triangles::Normal(local);
					if (flat.MagnitudeSquared() == 0.0f) continue;
					const detail::FacingPlane &plane = triangle.Plane;
					const size_t axisU = detail::AcrossU(plane.Axis), axisV = detail::AcrossV(plane.Axis);
					const core::Vector3 normal = part.Placed.Frame.VectorToWorldSpace(flat);
					const auto &c = triangle.Corners;
					const auto [leastU, mostU] = std::minmax({c[0][axisU], c[1][axisU], c[2][axisU]});
					const auto [leastV, mostV] = std::minmax({c[0][axisV], c[1][axisV], c[2][axisV]});
					const int64_t firstU = detail::CellOf(std::max(leastU, wanted.Low[axisU]), cell);
					const int64_t lastU = detail::CellOf(std::min(mostU, wanted.High[axisU]), cell);
					const int64_t firstV = detail::CellOf(std::max(leastV, wanted.Low[axisV]), cell);
					const int64_t lastV = detail::CellOf(std::min(mostV, wanted.High[axisV]), cell);
					const uint64_t facing = Join(request.Seed, plane.Facing());
					for (int64_t cellV = firstV; cellV <= lastV; cellV++) {
						const uint64_t row = Join(facing, static_cast<uint64_t>(cellV));
						for (int64_t cellU = firstU; cellU <= lastU; cellU++) {
							const uint64_t hash = Join(row, static_cast<uint64_t>(cellU));
							const uint64_t jitter = Join(hash, static_cast<uint64_t>(Stream::Jitter));
							const double u = (static_cast<double>(cellU) + Share(jitter)) * cell;
							const double v = (static_cast<double>(cellV) + Share(jitter >> 32)) * cell;
							if (!detail::Covers(triangle, u, v)) continue;
							Candidate candidate;
							candidate.At[axisU] = u;
							candidate.At[axisV] = v;
							candidate.At[plane.Axis] = plane.DepthAt(u, v);
							if (!wanted.Holds(candidate.At)) continue;
							// A place in two wanted boxes is taken from the first.
							const bool taken = std::any_of(
								boxes.begin(),
								boxes.begin() + static_cast<std::ptrdiff_t>(at),
								[&](const GridBox *earlier) { return earlier->Holds(candidate.At); }
							);
							if (taken) continue;
							candidate.Rank = Join(hash, static_cast<uint64_t>(Stream::Rank));
							candidate.Cell = hash;
							candidate.Normal = normal;
							candidate.Triangle = index;
							candidate.Part = &part;
							candidate.Surface = part.Placed.Surface;
							out.push_back(candidate);
						}
					}
				}
			}
		}

		// The paint at a place on a candidate's triangle, 0 to 255.
		float WeightAt(const Candidate &at, const core::Vector3 &world) {
			const Painted &part = *at.Part;
			// The paint's own grid over the triangle.
			const detail::FacingPlane plane =
				detail::PlaceTriangle(part.Space, part.Placed.TriangleAt(at.Triangle)).Plane;
			const GridPoint paint = part.Space.ToGrid(part.Placed.Frame.PointToObjectSpace(world));
			return detail::ReadWeight(
				*part.Layer,
				plane,
				part.Space.Cell,
				paint[detail::AcrossU(plane.Axis)],
				paint[detail::AcrossV(plane.Axis)]
			);
		}

		// Whether two candidates have one cell of the grid between them, as those of
		// storeys and of parts on each other do.
		bool AnyCellShared(const std::vector<Candidate> &candidates) {
			constexpr uint32_t FREE = ~uint32_t{0};
			const size_t slots = std::bit_ceil(candidates.size() * 2 + 1);
			std::vector<uint32_t> table(slots, FREE);
			for (uint32_t index = 0; index < candidates.size(); index++) {
				const uint64_t cell = candidates[index].Cell;
				size_t slot = static_cast<size_t>(cell) & (slots - 1);
				for (; table[slot] != FREE; slot = (slot + 1) & (slots - 1))
					if (candidates[table[slot]].Cell == cell) return true;
				table[slot] = index;
			}
			return false;
		}

		// Leaves one of the candidates that share a place and a normal, which is what
		// parts lying on each other give. The one left outranks the rest and crowds
		// whatever they do, so none of them could stay or change what does.
		void DropTwins(std::vector<Candidate> &candidates) {
			if (!AnyCellShared(candidates)) return;
			const auto normalOf = [](const Candidate &at) {
				return std::array{at.Normal.X, at.Normal.Y, at.Normal.Z};
			};
			const auto twins = [&](const Candidate &one, const Candidate &other) {
				return one.Cell == other.Cell && one.At == other.At && one.Normal == other.Normal;
			};
			std::vector<uint32_t> order(candidates.size());
			std::iota(order.begin(), order.end(), 0u);
			std::ranges::sort(order, [&](uint32_t left, uint32_t right) {
				const Candidate &one = candidates[left], &other = candidates[right];
				if (one.Cell != other.Cell) return one.Cell < other.Cell;
				if (one.At != other.At) return one.At < other.At;
				if (!(one.Normal == other.Normal)) return normalOf(one) < normalOf(other);
				if (one.Surface != other.Surface) return one.Surface.Id < other.Surface.Id;
				return left > right;
			});
			std::vector<bool> twin(candidates.size());
			bool any = false;
			for (size_t at = 1; at < order.size(); at++)
				if (twins(candidates[order[at - 1]], candidates[order[at]])) any = twin[order[at]] = true;
			if (!any) return;
			size_t kept = 0;
			for (size_t index = 0; index < candidates.size(); index++)
				if (!twin[index]) candidates[kept++] = candidates[index];
			candidates.resize(kept);
		}

		// The most pairs of candidates one call compares, to a candidate and in all, and
		// the most it finds within a spacing. The largest request over open ground has
		// 43 and 9 to a candidate, and each part lying almost on another adds as many
		// again: six deep are thinned and more are refused. What `ALWAYS_COMPARED` pairs
		// cost is not worth a refusal, however few candidates they are between.
		constexpr size_t COMPARED_TO_EACH = 256;
		constexpr size_t ALWAYS_COMPARED = size_t{1} << 24;
		constexpr size_t MAXIMUM_COMPARED = size_t{1} << 29;
		constexpr size_t MAXIMUM_CROWDED = size_t{1} << 27;
		// One candidate in this many is counted before any is compared, so what will be
		// refused is refused before the work and not after it.
		constexpr size_t COUNTED_FIRST = 61;

		// Two candidates within a spacing of each other.
		struct Crowding {
			uint32_t Winner = 0;
			uint32_t Loser = 0;
		};

		// The candidates by the bucket they are in, and every pair that crowds.
		struct Crowds {
			// Which candidate is at each place of the buckets.
			std::vector<uint32_t> Order;
			// By place in `Order`.
			std::vector<Crowding> Pairs;
		};

		// @return Nothing when there are too many pairs.
		std::optional<Crowds> FindCrowds(const std::vector<Candidate> &candidates, double spacing) {
			const auto count = static_cast<uint32_t>(candidates.size());
			// Buckets of one spacing a side, so what is in reach is in the 27 around.
			const size_t buckets = std::bit_ceil(candidates.size() + 1);
			struct Cell {
				int64_t X = 0, Y = 0, Z = 0;
				bool operator==(const Cell &) const = default;
			};
			const auto bucketOf = [&](int64_t x, int64_t y, int64_t z) {
				return static_cast<size_t>(Join(
						   Join(static_cast<uint64_t>(x), static_cast<uint64_t>(y)), static_cast<uint64_t>(z)
					   )) &
					   (buckets - 1);
			};
			std::vector<Cell> cells(count);
			std::vector<uint32_t> starts(buckets + 1, 0), bucket(count);
			for (uint32_t index = 0; index < count; index++) {
				const GridPoint &at = candidates[index].At;
				cells[index] = {
					detail::CellOf(at[0], spacing),
					detail::CellOf(at[1], spacing),
					detail::CellOf(at[2], spacing)
				};
				bucket[index] =
					static_cast<uint32_t>(bucketOf(cells[index].X, cells[index].Y, cells[index].Z));
				starts[bucket[index] + 1]++;
			}
			for (size_t index = 1; index < starts.size(); index++)
				starts[index] += starts[index - 1];
			std::vector<uint32_t> next(starts.begin(), starts.end() - 1);
			Crowds crowds;
			crowds.Order.resize(count);
			// What a comparison reads, side by side for those of one bucket.
			struct Spot {
				double X, Y, Z;
				core::Vector3 Normal;
			};
			std::vector<Spot> spots(count);
			for (uint32_t index = 0; index < count; index++) {
				const uint32_t place = next[bucket[index]]++;
				const Candidate &from = candidates[index];
				crowds.Order[place] = index;
				spots[place] = {from.At[0], from.At[1], from.At[2], from.Normal};
			}

			// The places of the candidates near one, as starts and ends. Two cells can
			// share a bucket, which is then looked at once.
			struct Around {
				std::array<size_t, 27> Buckets;
				std::array<uint32_t, 27> From, To;
				size_t Count = 0;
				size_t Held = 0;
			};
			const auto look = [&](const Cell &cell, Around &around) {
				around.Count = around.Held = 0;
				for (int64_t step = 0; step < 27; step++) {
					const size_t near =
						bucketOf(cell.X + step % 3 - 1, cell.Y + step / 3 % 3 - 1, cell.Z + step / 9 - 1);
					const uint32_t from = starts[near], to = starts[near + 1];
					if (from == to) continue;
					bool known = false;
					for (size_t seen = 0; seen < around.Count && !known; seen++)
						known = around.Buckets[seen] == near;
					if (known) continue;
					around.Buckets[around.Count] = near;
					around.From[around.Count] = from;
					around.To[around.Count++] = to;
					around.Held += to - from;
				}
			};
			const size_t most =
				std::min(std::max(candidates.size() * COMPARED_TO_EACH, ALWAYS_COMPARED), MAXIMUM_COMPARED);
			Around around;
			size_t expected = 0;
			for (size_t index = 0; index < candidates.size(); index += COUNTED_FIRST) {
				look(cells[index], around);
				expected += around.Held;
			}
			if (expected * COUNTED_FIRST > most) return std::nullopt;

			crowds.Pairs.reserve(candidates.size() * 4);
			const double reach = spacing * spacing;
			size_t compared = 0;
			Cell last;
			for (uint32_t place = 0; place < count; place++) {
				if (compared > most || crowds.Pairs.size() > MAXIMUM_CROWDED / 2) return std::nullopt;
				const Cell &cell = cells[crowds.Order[place]];
				// Those of one cell lie together and look at the same places.
				if (place == 0 || !(cell == last)) look(cell, around);
				last = cell;
				compared += around.Held;
				const Spot one = spots[place];
				for (size_t near = 0; near < around.Count; near++) {
					// A pair is found from the later of its two places.
					const uint32_t end = std::min(around.To[near], place);
					for (uint32_t other = around.From[near]; other < end; other++) {
						const Spot &to = spots[other];
						const double dx = one.X - to.X, dy = one.Y - to.Y, dz = one.Z - to.Z;
						if (dx * dx + dy * dy + dz * dz >= reach) continue;
						if (one.Normal.Dot(to.Normal) <= SAME_SIDE) continue;
						const bool wins =
							Outranks(candidates[crowds.Order[place]], candidates[crowds.Order[other]]);
						crowds.Pairs.push_back(wins ? Crowding{place, other} : Crowding{other, place});
					}
				}
			}
			return crowds;
		}

		// Decides which candidates stay. Nothing when there are too many pairs.
		std::optional<std::vector<bool>> Thin(const std::vector<Candidate> &candidates, double spacing) {
			enum class State : uint8_t { Undecided, Outranked, Kept, Struck };
			std::optional<Crowds> crowds = FindCrowds(candidates, spacing);
			if (!crowds) return std::nullopt;
			std::vector<State> states(candidates.size(), State::Undecided);
			for (int round = 0; round < ROUNDS; round++) {
				for (const Crowding &pair : crowds->Pairs)
					states[pair.Loser] = State::Outranked;
				for (State &state : states)
					if (state == State::Undecided) state = State::Kept;
				for (const Crowding &pair : crowds->Pairs)
					if (states[pair.Winner] == State::Kept) states[pair.Loser] = State::Struck;
				for (State &state : states)
					if (state == State::Outranked) state = State::Undecided;
				// Only pairs of two undecided ones say anything about the next round.
				std::erase_if(crowds->Pairs, [&](const Crowding &pair) {
					return states[pair.Winner] != State::Undecided || states[pair.Loser] != State::Undecided;
				});
			}
			std::vector<bool> stays(candidates.size());
			for (size_t place = 0; place < states.size(); place++)
				stays[crowds->Order[place]] = states[place] == State::Kept;
			return stays;
		}

		// What a call gives, once it knows what it looks at.
		size_t Spread(
			const Gathered &gathered,
			const core::Name &mask,
			const ScatterRequest &request,
			std::vector<SurfacePoint> &out
		) {
			if (gathered.Wanted.empty()) return 0;
			const auto refuse = [&]() -> size_t {
				ENGINE_WARN(
					"scattering over '{}' was asked for too much at once and gave nothing", mask.Text()
				);
				return 0;
			};
			if (CandidatesFor(gathered, request.Spacing) > MAXIMUM_SCATTER_CANDIDATES) return refuse();

			std::vector<Candidate> candidates;
			for (const Painted &part : gathered.Parts)
				AddCandidates(gathered, part, request, candidates);
			DropTwins(candidates);
			const std::optional<std::vector<bool>> thinned = Thin(candidates, request.Spacing);
			if (!thinned) return refuse();
			const std::vector<bool> &stays = *thinned;

			// Steepness as the height of the unit normal.
			constexpr float RADIANS = std::numbers::pi_v<float> / 180.0f;
			const float highest = std::cos(std::clamp(request.MinimumSlopeDegrees, 0.0f, 180.0f) * RADIANS);
			const float lowest = std::cos(std::clamp(request.MaximumSlopeDegrees, 0.0f, 180.0f) * RADIANS);
			// Where the depth steps in a key start, in steps. Level ground mostly lies a
			// whole number or a simple fraction of a spacing up, and a step edge right
			// there would let a rounding error rename every point on it.
			constexpr double STEP_OFFSET = 0.381966;
			// What a normal's rounding can put past a limit of 0, 90 or 180 degrees.
			constexpr float SLACK = 1e-5f;
			for (size_t index = 0; index < candidates.size(); index++) {
				const Candidate &at = candidates[index];
				if (!stays[index] || !gathered.Asked.Holds(at.At)) continue;
				if (at.Normal.Y > highest + SLACK || at.Normal.Y < lowest - SLACK) continue;
				const core::Vector3 position = gathered.Space.ToWorld(at.At);
				const float weight = WeightAt(at, position);
				if (!(weight > 0.0f) ||
					Share(Join(at.Cell, static_cast<uint64_t>(Stream::Keep))) * 255.0 >= weight)
					continue;
				// Two points of one column are at least a spacing apart, so the step they
				// are on tells them apart.
				const size_t axis = detail::MainAxis({at.Normal.X, at.Normal.Y, at.Normal.Z});
				const auto step = static_cast<uint64_t>(
					static_cast<int64_t>(std::floor(at.At[axis] / request.Spacing + STEP_OFFSET))
				);
				SurfacePoint point;
				point.Position = position;
				point.Normal = at.Normal;
				point.Weight = std::min(weight / 255.0f, 1.0f);
				point.Key = Join(Join(at.Cell, static_cast<uint64_t>(Stream::Key)), step);
				point.Surface = at.Surface;
				out.push_back(point);
			}
			std::ranges::sort(out, {}, &SurfacePoint::Key);
			if (out.size() > request.MaximumPoints) out.resize(request.MaximumPoints);
			return out.size();
		}
	}

	bool ScatterTooLarge(const ecs::Store &store, const core::Name &mask, const ScatterRequest &request) {
		return Acceptable(request) &&
			   CandidatesFor(Gather(store, mask, request), request.Spacing) > MAXIMUM_SCATTER_CANDIDATES;
	}

	size_t ScatterMask(
		const ecs::Store &store,
		const core::Name &mask,
		const ScatterRequest &request,
		std::vector<SurfacePoint> &out
	) {
		ENGINE_PROFILE("scatter mask");
		out.clear();
		if (!mask.IsValid() || !Acceptable(request) || request.MaximumPoints == 0) return 0;
		return Spread(Gather(store, mask, request), mask, request, out);
	}

	// One painted part, kept with everything it was made from. Two grounds share it
	// while that stays the same.
	class ScatterGround {
	  public:
		// What a part looked like. The paint and the shape go by their revisions.
		struct Look {
			core::Vector3 Position;
			std::array<float, 4> Turn{};
			core::Vector3 HalfExtent;
			core::Name Mesh;
			// The bake of a named mesh, or the revision of a script's own.
			uint64_t Edition = 0;
			std::array<core::Vector3, 2> Fit;
			uint64_t Paint = 0;
			float Cell = 0.0f;
			core::Vector3 PaintedSize;

			bool operator==(const Look &) const = default;
		};
		struct Part {
			Look Of;
			// What `Kept.Layer` points at.
			// arch-waiver ecs-copy: workers read the paint while the world goes on.
			std::shared_ptr<const SurfaceMaskLayer> Layer;
			// Without a layer when there is nothing to scatter on.
			Painted Kept;
		};

		core::Name Mask;
		world::WorldPoint Zero;
		// By entity id.
		std::vector<std::shared_ptr<const Part>> Parts;

		static Look LookOf(
			const ecs::Store &store,
			ecs::Entity surface,
			const SurfaceMasks &masks,
			const SurfaceMaskLayer &layer
		) {
			Look look;
			if (const auto *transform = store.Get<Transform>(surface)) {
				const core::CFrame &frame = transform->Frame;
				look.Position = frame.Position;
				look.Turn = {frame.QuaternionX, frame.QuaternionY, frame.QuaternionZ, frame.QuaternionW};
			}
			if (const auto *bounds = store.Get<Bounds>(surface)) look.HalfExtent = bounds->HalfExtent;
			if (const auto *visual = store.Get<Visual>(surface)) look.Mesh = visual->Mesh;
			uint64_t instance = 0;
			const EditableMesh *own = nullptr;
			if (look.Mesh.IsValid() && EditableMeshInstanceOf(look.Mesh, instance) &&
				store.Alive(ecs::Entity{instance}))
				own = store.Get<EditableMesh>(ecs::Entity{instance});
			if (own != nullptr) {
				look.Edition = own->Revision;
				if (const auto *fit = store.Get<EditableMeshFit>(ecs::Entity{instance}))
					look.Fit = {fit->Minimum, fit->Maximum};
			} else if (const CollisionShapes *shapes = CollisionShapesOf(store);
					   shapes != nullptr && look.Mesh.IsValid()) {
				const auto row =
					std::ranges::find(shapes->Meshes, look.Mesh, &CollisionShapes::MeshRow::Name);
				if (row != shapes->Meshes.end()) look.Edition = row->Edition;
			}
			look.Paint = layer.Revision;
			look.Cell = masks.CellSize;
			look.PaintedSize = masks.PaintedSize;
			return look;
		}
	};

	std::shared_ptr<const ScatterGround> HoldScatterGround(
		const ecs::Store &store, const core::Name &mask, const std::shared_ptr<const ScatterGround> &before
	) {
		ENGINE_PROFILE("hold scatter ground");
		auto ground = std::make_shared<ScatterGround>();
		ground->Mask = mask;
		ground->Zero = world::WorldPointOf(store, core::Vector3{});
		// Terrain's paint lies by the place in the world, so a moved zero moves all of it.
		const bool follows = before != nullptr && before->Mask == mask && before->Zero.X == ground->Zero.X &&
							 before->Zero.Y == ground->Zero.Y && before->Zero.Z == ground->Zero.Z;
		// Parts of one shape, and chunks of one terrain, share one copy.
		std::map<std::pair<uint32_t, uint64_t>, std::shared_ptr<const collision::TriangleMesh>> shapes;
		std::map<const SurfaceMaskLayer *, std::shared_ptr<const SurfaceMaskLayer>> layers;
		if (follows)
			for (const auto &part : before->Parts)
				if (part->Kept.Placed.Built != nullptr)
					shapes.emplace(std::pair{part->Of.Mesh.Id(), part->Of.Edition}, part->Kept.Placed.Built);
		bool same = follows;
		size_t at = 0;
		EachPainted(
			store,
			mask,
			PaintedSurfaces(store, mask),
			[&](ecs::Entity surface, const SurfaceMasks &masks, const SurfaceMaskLayer &layer) {
				const ScatterGround::Look look = ScatterGround::LookOf(store, surface, masks, layer);
				if (follows) {
					// Both walks go by holder and then by surface, so a part that stayed is
					// at or after the last one found.
					for (size_t seen = at; seen < before->Parts.size(); seen++) {
						const auto &known = before->Parts[seen];
						if (known->Kept.Placed.Surface != surface) continue;
						same = same && seen == ground->Parts.size() && known->Of == look;
						at = seen + 1;
						if (known->Of == look) {
							ground->Parts.push_back(known);
							return;
						}
						break;
					}
				}
				same = false;
				auto part = std::make_shared<ScatterGround::Part>();
				part->Of = look;
				Painted &kept = part->Kept;
				std::optional<detail::PlacedSurface> placed = detail::PlaceSurface(store, surface);
				if (!placed) {
					kept.Placed.Surface = surface;
					ground->Parts.push_back(std::move(part));
					return;
				}
				kept.Placed = std::move(*placed);
				auto &shape = shapes[{look.Mesh.Id(), look.Edition}];
				if (shape == nullptr) {
					kept.Placed.IndexTriangles();
					shape = kept.Placed.Built;
					if (shape == nullptr)
						shape = std::make_shared<const collision::TriangleMesh>(*kept.Placed.Shape);
				}
				kept.Placed.Mesh = nullptr;
				kept.Placed.Built = shape;
				kept.Placed.Shape = shape.get();
				auto &paint = layers[&layer];
				if (paint == nullptr) paint = std::make_shared<const SurfaceMaskLayer>(layer);
				part->Layer = paint;
				kept.Layer = paint.get();
				kept.Space = detail::SpaceOf(store, kept.Placed, masks);
				kept.Box = detail::PaintedBox(*kept.Layer, kept.Space, kept.Placed);
				ground->Parts.push_back(std::move(part));
			}
		);
		if (same && ground->Parts.size() == before->Parts.size()) return before;
		return ground;
	}

	bool ScatterReaches(const ScatterGround &ground, const core::AABB &box) {
		return std::ranges::any_of(ground.Parts, [&](const auto &part) {
			const Painted &kept = part->Kept;
			if (kept.Layer == nullptr || !kept.Box) return false;
			const core::AABB painted = PaintedBounds(kept);
			return painted.Minimum.X <= box.Maximum.X && painted.Maximum.X >= box.Minimum.X &&
				   painted.Minimum.Y <= box.Maximum.Y && painted.Maximum.Y >= box.Minimum.Y &&
				   painted.Minimum.Z <= box.Maximum.Z && painted.Maximum.Z >= box.Minimum.Z;
		});
	}

	size_t
	ScatterMask(const ScatterGround &ground, const ScatterRequest &request, std::vector<SurfacePoint> &out) {
		ENGINE_PROFILE("scatter mask");
		out.clear();
		if (!ground.Mask.IsValid() || !Acceptable(request) || request.MaximumPoints == 0) return 0;
		Gathered gathered = Begin(request, ground.Zero);
		// A chunk asks for the whole terrain, whose paint it wears.
		ecs::Entity holder = request.Surface;
		for (const auto &part : ground.Parts)
			if (part->Kept.Placed.Surface == request.Surface) holder = part->Kept.Placed.Holder;
		for (const auto &part : ground.Parts) {
			const Painted &kept = part->Kept;
			if (kept.Layer == nullptr) continue;
			if (holder != ecs::NULL_ENTITY && kept.Placed.Holder != holder) continue;
			const std::optional<GridBox> extent = ExtentNear(gathered, request, kept.Placed);
			if (!extent) continue;
			gathered.Parts.push_back(kept);
			gathered.Parts.back().Extent = *extent;
		}
		FindWanted(gathered, request);
		return Spread(gathered, ground.Mask, request, out);
	}
}
