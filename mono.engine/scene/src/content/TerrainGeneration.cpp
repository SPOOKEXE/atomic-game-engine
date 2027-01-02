#include "../terrain/IslandGround.hpp"
#include "../terrain/TerrainStreaming.hpp"

#include <engine/core/DeltaProfile.hpp>
#include <engine/core/FrameGraph.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/core/math/Noise.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/planets/PlanetWait.hpp>
#include <engine/scene/streaming/Viewers.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/scene/terrain/TerrainIsles.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <utility>
#include <vector>

namespace engine::scene {

	namespace {
		// Wavelength of the widest octave of the built-in generators, in metres.
		// Chosen so default 64 m chunks show a few hills each without the ground
		// reading as noise.
		constexpr double BASE_WAVELENGTH = 512.0;
		constexpr int OCTAVES = 5;
		// Thinnest box a chunk reports on any axis, so a flat chunk still has a
		// bound a broad phase and a mesh fit can use.
		constexpr float MINIMUM_HALF_EXTENT = 0.01f;
		// How many chunks one viewer enumerates out along an axis. A 41 x 41
		// square already holds more than `MAX_TERRAIN_CHUNKS`, so a longer reach
		// would only enumerate chunks the cap then drops.
		constexpr int64_t MAXIMUM_CHUNK_RADIUS = 20;

		float Rolling(uint64_t seed, double x, double z, bool ridged) {
			return core::math::noise::Fractal(
				seed, x / BASE_WAVELENGTH, z / BASE_WAVELENGTH, OCTAVES, ridged
			);
		}

		float FlatHeight(uint64_t, double, double) {
			return 0.0f;
		}

		float HillsHeight(uint64_t seed, double x, double z) {
			return Rolling(seed, x, z, false);
		}

		float RidgesHeight(uint64_t seed, double x, double z) {
			return Rolling(seed, x, z, true);
		}

		struct GeneratorTable {
			std::mutex Lock;
			std::map<uint32_t, TerrainHeightFunction> Functions;
			std::set<uint32_t> Islands;

			GeneratorTable() {
				Functions[core::Name("Flat").Id()] = FlatHeight;
				Functions[core::Name("Hills").Id()] = HillsHeight;
				Functions[core::Name("Ridges").Id()] = RidgesHeight;
				Functions[core::Name("Island").Id()] = detail::IslandHeight;
				Functions[core::Name("Isles").Id()] = IslesHeight;
				Islands.insert(core::Name("Island").Id());
				Islands.insert(core::Name("Isles").Id());
			}
		};

		GeneratorTable &Generators() {
			static GeneratorTable table;
			return table;
		}

		using ChunkKey = detail::GroundSquare;

		using Wanted = detail::GroundWanted::Square;

		// Horizontal distance squared from a point to a chunk's square.
		//
		// @param at With a Y of zero over squares, whose own is zero as well.
		double DistanceSquared(const std::array<double, 3> &at, ChunkKey key, double extent) {
			const auto [x, y, z] = at;
			const double minimumX = key.X * extent;
			const double minimumY = key.Y * extent;
			const double minimumZ = key.Z * extent;
			const double dx = std::max({minimumX - x, 0.0, x - (minimumX + extent)});
			const double dz = std::max({minimumZ - z, 0.0, z - (minimumZ + extent)});
			const double dy = std::max({minimumY - y, 0.0, y - (minimumY + extent)});
			return dx * dx + dz * dz + dy * dy;
		}

		// The active camera and every player-owned character's root, on the
		// horizontal plane unless they look at cubes, in metres from the world's zero.
		std::vector<std::array<double, 3>> Viewers(ecs::Store &store, bool cubes) {
			std::vector<std::array<double, 3>> viewers;
			const world::WorldOrigin origin = world::WorldOriginOf(store);
			for (const core::Vector3 &viewer : ViewerPositions(store)) {
				const world::WorldPoint at = world::WorldPointOf(origin, viewer);
				viewers.push_back({at.X, cubes ? at.Y : 0.0, at.Z});
			}
			return viewers;
		}

		// What one call builds and takes away for a camera that flies.
		constexpr size_t FLOWN_BUILDS = 2, FLOWN_GONE = 32;

		// Metres from a square within which somebody stands on it.
		constexpr double STOOD_ON = 2.0;

		// Every chunk within `reach` of a viewer, nearest first, at most
		// `most`.
		std::vector<Wanted> WantedChunks(
			const std::vector<std::array<double, 3>> &viewers,
			double extent,
			double reach,
			size_t most,
			const detail::GroundSquares &squares
		) {
			ENGINE_PROFILE_CAT("find ground squares", core::ProfileCategory::Terrain);
			std::vector<Wanted> wanted;
			const double reachSquared = reach * reach;
			// Compared before it is a whole number, which a long reach does not fit in.
			const auto radius = static_cast<int64_t>(
				std::min(std::ceil(reach / extent), static_cast<double>(MAXIMUM_CHUNK_RADIUS))
			);
			struct Looker {
				std::array<double, 3> At;
				// The square it is in.
				int64_t SquareX, SquareZ, SquareY;
			};
			std::vector<Looker> lookers;
			for (const std::array<double, 3> &at : viewers)
				if (std::isfinite(at[0]) && std::isfinite(at[1]) && std::isfinite(at[2]))
					lookers.push_back(
						{at,
						 static_cast<int64_t>(std::floor(at[0] / extent)),
						 static_cast<int64_t>(std::floor(at[2] / extent)),
						 static_cast<int64_t>(std::floor(at[1] / extent))}
					);
			const int64_t over = squares.Cubes ? radius : 0;
			for (size_t at = 0; at < lookers.size(); ++at) {
				const Looker &looker = lookers[at];
				const auto look = [&](int64_t keyX, int64_t keyY, int64_t keyZ) {
					if (std::min({keyX, keyY, keyZ}) < INT32_MIN || std::max({keyX, keyY, keyZ}) > INT32_MAX)
						return;
					const ChunkKey key{
						static_cast<int32_t>(keyX), static_cast<int32_t>(keyZ), static_cast<int32_t>(keyY)
					};
					double distance = DistanceSquared(looker.At, key, extent);
					if (distance > reachSquared) return;
					// Of a square that several see, the nearest of them counts, and the first
					// of them has it in the list.
					bool listed = false;
					for (size_t other = 0; other < lookers.size() && !listed; ++other) {
						const Looker &also = lookers[other];
						if (other == at || std::abs(keyX - also.SquareX) > radius ||
							std::abs(keyZ - also.SquareZ) > radius || std::abs(keyY - also.SquareY) > over)
							continue;
						const double from = DistanceSquared(also.At, key, extent);
						listed = other < at && from <= reachSquared;
						distance = std::min(distance, from);
					}
					if (!listed) wanted.push_back({key, distance});
				};
				for (int64_t offsetY = -over; offsetY <= over; ++offsetY)
					for (int64_t offsetZ = -radius; offsetZ <= radius; ++offsetZ)
						for (int64_t offsetX = -radius; offsetX <= radius; ++offsetX)
							look(
								looker.SquareX + offsetX, looker.SquareY + offsetY, looker.SquareZ + offsetZ
							);
			}
			if (squares.Cubes) {
				std::vector<ChunkKey> keys;
				keys.reserve(wanted.size());
				for (const Wanted &want : wanted)
					keys.push_back(want.Key);
				std::vector<uint8_t> passes(keys.size());
				squares.Passes(keys, passes);
				size_t kept = 0;
				for (size_t index = 0; index < wanted.size(); ++index)
					if (passes[index] != 0) wanted[kept++] = wanted[index];
				wanted.resize(kept);
			}
			// Distance then coordinates, so ties break the same way everywhere. Those too far
			// away need no order.
			const auto nearer = [](const Wanted &left, const Wanted &right) {
				if (left.DistanceSquared != right.DistanceSquared)
					return left.DistanceSquared < right.DistanceSquared;
				return left.Key < right.Key;
			};
			if (wanted.size() > most) {
				std::ranges::nth_element(wanted, wanted.begin() + static_cast<std::ptrdiff_t>(most), nearer);
				wanted.resize(most);
			}
			std::ranges::sort(wanted, nearer);
			return wanted;
		}

		// How far every viewer may go before a square comes within the reach of one or
		// leaves what is kept of `standing`.
		//
		// @param most How many there may be at once. With that many none comes.
		double SlackOf(
			const std::vector<std::array<double, 3>> &viewers,
			const std::vector<ChunkKey> &standing,
			double extent,
			double reach,
			double keep,
			size_t most,
			bool cubes
		) {
			double slack = extent;
			for (const ChunkKey &key : standing) {
				double least = -1.0;
				for (const std::array<double, 3> &at : viewers)
					least = std::max(least, keep - std::sqrt(DistanceSquared(at, key, extent)));
				slack = std::min(slack, least);
			}
			if (standing.size() >= most) return slack;
			// Past the enumerated square a viewer sees no further by standing nearer.
			if (reach / extent > static_cast<double>(MAXIMUM_CHUNK_RADIUS)) return 0.0;
			// One ring more than `WantedChunks` looks at: what is past it is further away
			// than a square is wide.
			const auto radius = static_cast<int64_t>(std::ceil(reach / extent)) + 1;
			const int64_t over = cubes ? radius : 0;
			for (const std::array<double, 3> &at : viewers) {
				std::array<double, 3> corner{};
				for (size_t axis = 0; axis < 3; ++axis) {
					if (!std::isfinite(at[axis])) return 0.0;
					corner[axis] = at[axis] - std::floor(at[axis] / extent) * extent;
				}
				for (int64_t offsetY = -over; offsetY <= over; ++offsetY)
					for (int64_t offsetZ = -radius; offsetZ <= radius; ++offsetZ)
						for (int64_t offsetX = -radius; offsetX <= radius; ++offsetX) {
							const ChunkKey key{
								static_cast<int32_t>(offsetX),
								static_cast<int32_t>(offsetZ),
								static_cast<int32_t>(offsetY)
							};
							const double past = std::sqrt(DistanceSquared(corner, key, extent)) - reach;
							if (past > 0.0) slack = std::min(slack, past);
						}
			}
			return slack;
		}

		// Whether `settled` still holds for what a call is asked now.
		bool Holds(const detail::GroundSettled &settled, const detail::GroundSettled &now) {
			if (settled.Terrain == 0 || settled.Terrain != now.Terrain || settled.Chunks != now.Chunks ||
				settled.Parents != now.Parents || settled.Extent != now.Extent ||
				settled.Reach != now.Reach || settled.Recipe != now.Recipe || settled.Source != now.Source ||
				settled.Viewers.size() != now.Viewers.size())
				return false;
			// Far more than the distances above are rounded by.
			constexpr double ROUNDING = 1e-3;
			for (size_t at = 0; at < now.Viewers.size(); ++at) {
				const auto &was = settled.Viewers[at], &is = now.Viewers[at];
				const double along = std::hypot(is[0] - was[0], is[2] - was[2]);
				if (was != is && !(std::hypot(along, is[1] - was[1]) + ROUNDING < settled.Slack))
					return false;
			}
			return true;
		}

		ecs::ClassId ChunkClass() {
			return ecs::Classes::Find(core::Name("TerrainChunk"));
		}
	}

	void RegisterTerrainGenerator(core::Name name, TerrainHeightFunction function, bool island) {
		if (!name.IsValid()) return;
		GeneratorTable &table = Generators();
		std::lock_guard lock(table.Lock);
		if (function == nullptr)
			table.Functions.erase(name.Id());
		else
			table.Functions[name.Id()] = function;
		if (function != nullptr && island)
			table.Islands.insert(name.Id());
		else
			table.Islands.erase(name.Id());
	}

	TerrainHeightFunction FindTerrainGenerator(core::Name name) {
		if (!name.IsValid()) return nullptr;
		GeneratorTable &table = Generators();
		std::lock_guard lock(table.Lock);
		const auto found = table.Functions.find(name.Id());
		return found == table.Functions.end() ? nullptr : found->second;
	}

	bool IsIslandGenerator(core::Name name) {
		if (!name.IsValid()) return false;
		GeneratorTable &table = Generators();
		std::lock_guard lock(table.Lock);
		return table.Islands.contains(name.Id());
	}

	uint64_t TerrainRecipeSignature(const Terrain &terrain) {
		using core::math::noise::Mix;
		uint64_t signature = Mix(terrain.Seed);
		signature = Mix(signature ^ terrain.Generator.Id());
		signature = Mix(signature ^ std::bit_cast<uint32_t>(terrain.ChunkExtent));
		signature = Mix(signature ^ std::bit_cast<uint32_t>(terrain.VerticalExtent));
		signature = Mix(signature ^ terrain.ChunkResolution);
		return signature | 1u;
	}

	TerrainChunkMesh
	BuildTerrainChunk(const Terrain &terrain, TerrainHeightFunction height, int32_t x, int32_t z) {
		ENGINE_PROFILE_CAT("BuildTerrainChunk", core::ProfileCategory::Terrain);
		TerrainChunkMesh out;
		const uint32_t resolution = std::max<uint32_t>(terrain.ChunkResolution, 1);
		const uint32_t side = resolution + 1;
		const double extent = terrain.ChunkExtent;
		const double spacing = extent / resolution;
		const double originX = static_cast<double>(x) * extent;
		const double originZ = static_cast<double>(z) * extent;
		const float vertical = terrain.VerticalExtent;
		const auto sample = [&](double worldX, double worldZ) {
			const float value = height(terrain.Seed, worldX, worldZ);
			return std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) * vertical : 0.0f;
		};

		// Heights on a grid one sample wider on every side, so normals at the
		// edge use the neighbour chunk's samples and match across the seam.
		const uint32_t padded = side + 2;
		std::vector<float> heights(static_cast<size_t>(padded) * padded);
		float lowest = sample(originX, originZ);
		float highest = lowest;
		for (uint32_t row = 0; row < padded; ++row) {
			for (uint32_t column = 0; column < padded; ++column) {
				const float value = sample(
					originX + (static_cast<double>(column) - 1.0) * spacing,
					originZ + (static_cast<double>(row) - 1.0) * spacing
				);
				heights[static_cast<size_t>(row) * padded + column] = value;
				if (row >= 1 && row <= side && column >= 1 && column <= side) {
					lowest = std::min(lowest, value);
					highest = std::max(highest, value);
				}
			}
		}
		// Grid coordinates, where -1 and `side` are the borrowed border.
		const auto at = [&](int64_t column, int64_t row) {
			return heights[static_cast<size_t>((row + 1) * padded + column + 1)];
		};

		const float halfExtent = static_cast<float>(extent * 0.5);
		const float centreY = (lowest + highest) * 0.5f;
		out.Centre = {
			static_cast<float>(originX + extent * 0.5), centreY, static_cast<float>(originZ + extent * 0.5)
		};
		out.HalfExtent = {
			std::max(halfExtent, MINIMUM_HALF_EXTENT),
			std::max((highest - lowest) * 0.5f, MINIMUM_HALF_EXTENT),
			std::max(halfExtent, MINIMUM_HALF_EXTENT),
		};

		EditableMeshGeometry &geometry = out.Geometry;
		const size_t vertices = static_cast<size_t>(side) * side;
		geometry.Positions.reserve(vertices);
		geometry.Normals.reserve(vertices);
		geometry.UVs.reserve(vertices);
		geometry.Colours.reserve(vertices);
		geometry.Alphas.assign(vertices, 0.0f);
		const float twoSpacing = static_cast<float>(spacing * 2.0);
		for (uint32_t row = 0; row < side; ++row) {
			for (uint32_t column = 0; column < side; ++column) {
				const float value = at(column, row);
				geometry.Positions.push_back({
					static_cast<float>(column * spacing - extent * 0.5),
					value - centreY,
					static_cast<float>(row * spacing - extent * 0.5),
				});
				const int64_t gridX = column;
				const int64_t gridZ = row;
				const float slopeX = (at(gridX + 1, gridZ) - at(gridX - 1, gridZ)) / twoSpacing;
				const float slopeZ = (at(gridX, gridZ + 1) - at(gridX, gridZ - 1)) / twoSpacing;
				geometry.Normals.push_back(core::Vector3{-slopeX, 1.0f, -slopeZ}.Unit());
				geometry.UVs.push_back({
					static_cast<float>(static_cast<double>(column) / resolution),
					static_cast<float>(static_cast<double>(row) / resolution),
				});
				// Grass low, rock high, by where the sample sits in the range.
				const float t =
					vertical > 0.0f ? std::clamp(value / vertical * 0.5f + 0.5f, 0.0f, 1.0f) : 0.5f;
				geometry.Colours.push_back({0.22f + 0.38f * t, 0.42f + 0.16f * t, 0.16f + 0.42f * t});
			}
		}

		geometry.Indices.reserve(static_cast<size_t>(resolution) * resolution * 6);
		for (uint32_t row = 0; row < resolution; ++row) {
			for (uint32_t column = 0; column < resolution; ++column) {
				const uint32_t a = row * side + column;
				const uint32_t b = a + 1;
				const uint32_t c = a + side;
				const uint32_t d = c + 1;
				// Counter-clockwise seen from above.
				geometry.Indices.insert(geometry.Indices.end(), {a, c, b, b, c, d});
			}
		}
		return out;
	}

	bool detail::MakeGroundChunk(
		ecs::Store &store,
		ecs::Entity terrain,
		const TerrainChunk &chunk,
		const std::array<double, 3> &centre,
		const core::Vector3 &halfExtent,
		const PreparedEditableMesh &mesh,
		bool drawn
	) {
		PartDesc desc;
		desc.Class = ChunkClass();
		desc.Frame = core::CFrame(world::LocalPositionOf(store, {centre[0], centre[1], centre[2]}));
		const core::Vector3 half{
			std::max(halfExtent.X, MINIMUM_HALF_EXTENT),
			std::max(halfExtent.Y, MINIMUM_HALF_EXTENT),
			std::max(halfExtent.Z, MINIMUM_HALF_EXTENT)
		};
		desc.Size = half * 2.0f;
		desc.Shape = ShapeKind::Mesh;
		const ecs::Entity made = MakePart(store, desc);
		if (made == ecs::NULL_ENTITY) return false;
		store.Set(made, chunk);
		if (mesh.Geometry.Indices.empty()) {
			// A hole that reaches through: nothing to meet, and no shape to bake.
			if (auto *collider = store.GetMutableImmediate<Collider>(made)) {
				collider->Trigger = true;
				collider->CanQuery = false;
				collider->TouchDisabled = true;
			}
		} else {
			// The mesh is already centred, so the fit is its own box and the
			// renderer draws it unscaled.
			store.Set(made, EditableMeshFit{half * -1.0f, half});
			const EditableMesh *const held = store.Get<EditableMesh>(made);
			if (held != nullptr &&
				CommitEditableMesh(store, made, mesh, held->Revision) == EditableMeshCommit::Invalid) {
				store.DestroyInstance(made);
				return false;
			}
			const core::Name content = EditableMeshContentName(store, made);
			if (Visual *visual = store.GetMutableImmediate<Visual>(made)) visual->Mesh = content;
			if (Collider *collider = store.GetMutableImmediate<Collider>(made)) collider->Geometry = content;
		}
		if (!drawn)
			if (Visual *visual = store.GetMutableImmediate<Visual>(made)) visual->Visible = false;
		store.SetParent(made, terrain);
		return true;
	}

	size_t detail::StreamGround(
		ecs::Store &store, ecs::Entity terrain, const GroundSquares &squares, size_t budget
	) {
		// Nothing to make, and nothing left of a ground that is gone.
		if (terrain == ecs::NULL_ENTITY && store.CountMatching<TerrainChunk>() == 0) return 0;
		std::vector<std::array<double, 3>> viewers;
		std::shared_ptr<const GroundWanted> nearest;
		// Some cubes that ground may pass through turn out empty and stand for none.
		const size_t most = squares.Cubes ? squares.Most * 2 : squares.Most;
		const uint64_t passes = squares.Cubes ? squares.Recipe : 0;
		const std::shared_ptr<const void> edits = squares.Cubes ? squares.Source : nullptr;
		const double keep = squares.Reach + squares.Extent * 0.5;
		const double keepSquared = keep * keep;
		if (terrain != ecs::NULL_ENTITY) {
			viewers = Viewers(store, squares.Cubes);
		}
		// Those whose ground is there when the call returns. A camera is one of them unless it
		// flies. One beside somebody sees their ground and needs none of its own.
		std::vector<std::array<double, 3>> standers = viewers;
		std::shared_ptr<const GroundWanted> flown;
		const auto *const camera = store.Resource<ActiveCamera>();
		const bool looks = squares.Flown && !viewers.empty() && camera != nullptr &&
						   store.Alive(camera->Entity) && store.Has<Transform>(camera->Entity);
		bool flies = false, unsure = false;
		if (looks) {
			// `ViewerPositions` has it first.
			const std::array<double, 3> eye = viewers.front();
			standers.erase(standers.begin());
			flies = std::ranges::none_of(standers, [&](const auto &at) {
				return std::hypot(at[0] - eye[0], at[1] - eye[1], at[2] - eye[2]) < squares.Extent;
			});
			if (!flies) viewers = standers;
		}
		const auto isKept = [&](const ChunkKey &key) {
			return std::ranges::any_of(viewers, [&](const auto &viewer) {
				return DistanceSquared(viewer, key, squares.Extent) <= keepSquared;
			});
		};
		// What must stand when the call returns, as far as chunks are kept at all: whether a
		// body falls there may not hang on how far other threads are.
		std::vector<ChunkKey> needed;
		if (looks) {
			needed = squares.Loose(false);
			std::erase_if(needed, [&](const ChunkKey &key) { return !isKept(key); });
			std::vector<uint8_t> passed(needed.size());
			if (!needed.empty()) squares.Passes(needed, passed);
			size_t kept = 0;
			for (size_t index = 0; index < needed.size(); ++index)
				if (passed[index] != 0) needed[kept++] = needed[index];
			needed.resize(kept);
		}
		// Without a request to observe, which would move every row under whoever holds one.
		const ecs::ComponentId rows = ecs::Components::Of<TerrainChunk>();
		const auto standsOn = [&] {
			const uint64_t parents = store.ComponentChangeVersion<ecs::Hierarchy>();
			return GroundSettled{
				.Terrain = terrain.Id,
				.Chunks = store.ComponentMutationVersion(rows),
				.Parents = parents != 0 ? parents : store.LayoutRevision(),
				.Extent = squares.Extent,
				.Reach = squares.Reach,
				.Recipe = squares.Recipe,
				.Source = squares.Source,
				.Viewers = viewers,
			};
		};
		if (terrain != ecs::NULL_ENTITY) {
			if (const auto *held = store.Resource<TerrainHeightsHeld>();
				held != nullptr && Holds(held->Settled, standsOn()) &&
				std::ranges::includes(held->Settled.Squares, needed)) {
				core::FrameGraph::Count(
					"terrain chunks",
					core::ProfileCategory::Terrain,
					static_cast<double>(held->Settled.Standing)
				);
				return 0;
			}
			if (flies) flown = squares.Flown(viewers.front(), unsure);
			if (const auto *held = store.Resource<TerrainHeightsHeld>()) nearest = held->Wanted;
			if (nearest == nullptr || nearest->Viewers != standers || nearest->Extent != squares.Extent ||
				nearest->Reach != squares.Reach || nearest->Most != most || nearest->Recipe != passes ||
				nearest->Source != edits) {
				nearest = std::make_shared<const GroundWanted>(GroundWanted{
					.Viewers = standers,
					.Extent = squares.Extent,
					.Reach = squares.Reach,
					.Most = most,
					.Recipe = passes,
					.Source = edits,
					.Squares = WantedChunks(standers, squares.Extent, squares.Reach, most, squares)
				});
				if (!store.HasResource<TerrainHeightsHeld>()) store.SetResource(TerrainHeightsHeld{});
				store.ResourceMutable<TerrainHeightsHeld>()->Wanted = nearest;
			}
		}

		// Present chunks: kept while they are near a viewer, else gone. An old one is
		// kept until its new one is there and solid, so nothing falls in between.
		struct Standing {
			ecs::Entity Chunk = ecs::NULL_ENTITY;
			ecs::Entity Old = ecs::NULL_ENTITY;
		};
		size_t changed = 0;
		std::map<ChunkKey, Standing> present;
		std::vector<ecs::Entity> doomed;
		std::vector<ChunkKey> doomedAt;
		const auto sort = [&](ecs::Entity entity, const TerrainChunk &chunk) {
			const ChunkKey key{chunk.X, chunk.Z, chunk.Y};
			const bool keep = terrain != ecs::NULL_ENTITY && chunk.Signature != 0 &&
							  store.ParentOf(entity) == terrain && isKept(key);
			const uint64_t signature = keep ? squares.Signature(key) : 0;
			if (signature == 0) {
				doomed.push_back(entity);
				doomedAt.push_back(key);
				return;
			}
			Standing &standing = present[key];
			ecs::Entity &place = chunk.Signature == signature ? standing.Chunk : standing.Old;
			if (place == ecs::NULL_ENTITY) {
				place = entity;
			} else if (&place == &standing.Old && squares.Solid && !squares.Solid(place)) {
				// Of two old ones the solid one is what is stood on.
				doomed.push_back(std::exchange(place, entity));
			} else {
				doomed.push_back(entity);
			}
		};
		{
			ENGINE_PROFILE_CAT("compare standing ground", core::ProfileCategory::Terrain);
			store.Each<const TerrainChunk>(sort);
		}
		std::vector<ChunkKey> replaced;
		for (auto &[key, standing] : present) {
			if (standing.Chunk == ecs::NULL_ENTITY || standing.Old == ecs::NULL_ENTITY) continue;
			if (squares.Solid && !squares.Solid(standing.Chunk)) continue;
			doomed.push_back(std::exchange(standing.Old, ecs::NULL_ENTITY));
			replaced.push_back(key);
		}
		// What a flight has left behind is in nobody's way, and all of it at once takes long.
		// What a body lies on goes at once, or the tick it falls in would hang on the others.
		if (flies && replaced.empty() && doomed.size() == doomedAt.size() && doomed.size() > FLOWN_GONE) {
			const std::vector<ChunkKey> under = squares.Loose(true);
			size_t gone = 0, others = 0;
			for (size_t index = 0; index < doomed.size(); ++index)
				if (std::ranges::binary_search(under, doomedAt[index]) || others++ < FLOWN_GONE)
					doomed[gone++] = doomed[index];
			doomed.resize(gone);
		}
		if (!doomed.empty()) {
			ENGINE_PROFILE_CAT("let ground squares go", core::ProfileCategory::Terrain);
			for (const ecs::Entity entity : doomed)
				store.DestroyInstance(entity);
		}
		changed += doomed.size() - replaced.size();
		if (terrain == ecs::NULL_ENTITY) return changed;
		if (squares.Replaced)
			for (const ChunkKey &key : replaced)
				squares.Replaced(key);

		const std::vector<Wanted> &wanted = nearest->Squares;
		std::vector<ChunkKey> missing, later;
		std::vector<uint64_t> signatures, laterSignatures;
		// Those that nobody stands near are a flight's, and take no room from the others.
		size_t held = present.size(), spent = 0;
		if (flies)
			held = size_t(std::ranges::count_if(present, [&](const auto &row) {
				return std::ranges::any_of(standers, [&](const auto &at) {
					return DistanceSquared(at, row.first, squares.Extent) <= keepSquared;
				});
			}));
		size_t putOff = 0;
		const auto isPutOff = [&](const ChunkKey &key, uint64_t signature) {
			if (!squares.PutOff || !squares.PutOff(key)) return false;
			later.push_back(key);
			laterSignatures.push_back(signature);
			++putOff;
			return true;
		};
		std::vector<ChunkKey> asked;
		for (const ChunkKey &key : needed) {
			const auto standing = present.find(key);
			const bool replaces = standing != present.end();
			if (replaces && standing->second.Chunk != ecs::NULL_ENTITY) continue;
			asked.push_back(key);
			const uint64_t signature = squares.Signature(key);
			if (replaces && isPutOff(key, signature)) continue;
			missing.push_back(key);
			signatures.push_back(signature);
		}
		const auto isAsked = [&](const ChunkKey &key) { return std::ranges::binary_search(asked, key); };
		bool isSpent = false;
		for (const Wanted &want : wanted) {
			if (isSpent && (!squares.Ahead || later.size() >= GROUND_SQUARES_AHEAD)) break;
			const auto standing = present.find(want.Key);
			const bool replaces = standing != present.end();
			if (replaces ? standing->second.Chunk != ecs::NULL_ENTITY : held >= squares.Most) continue;
			if (isAsked(want.Key)) continue;
			const uint64_t signature = squares.Signature(want.Key);
			if (signature == 0) continue;
			const size_t cost = squares.Cost ? squares.Cost(want.Key) : 1;
			// Somebody who appears where there is no ground yet does not wait for it.
			const bool stoodOn = squares.Solid && !replaces && want.DistanceSquared <= STOOD_ON * STOOD_ON;
			isSpent = isSpent || (!stoodOn && spent != 0 && spent + cost > budget);
			if (isSpent) {
				later.push_back(want.Key);
				laterSignatures.push_back(signature);
				continue;
			}
			spent += cost;
			if (replaces && isPutOff(want.Key, signature)) continue;
			missing.push_back(want.Key);
			signatures.push_back(signature);
			held += replaces ? 0 : 1;
		}
		size_t waits = 0;
		if (flown != nullptr) {
			const double near = squares.Reach * squares.Reach;
			size_t builds = 0;
			held = std::max(held, present.size() + missing.size());
			for (const Wanted &want : flown->Squares) {
				if (builds >= FLOWN_BUILDS || waits >= GROUND_SQUARES_AHEAD) break;
				const auto standing = present.find(want.Key);
				const bool replaces = standing != present.end();
				if (replaces ? standing->second.Chunk != ecs::NULL_ENTITY : held >= squares.Most) continue;
				if (std::ranges::any_of(
						standers,
						[&](const auto &at) { return DistanceSquared(at, want.Key, squares.Extent) <= near; }
					) ||
					isAsked(want.Key))
					continue;
				const uint64_t signature = squares.Signature(want.Key);
				if (signature == 0) continue;
				if (!squares.Made(want.Key, signature)) {
					later.push_back(want.Key);
					laterSignatures.push_back(signature);
					++waits;
					continue;
				}
				++builds;
				missing.push_back(want.Key);
				signatures.push_back(signature);
				held += replaces ? 0 : 1;
			}
		}
		if (squares.Prepare && !missing.empty()) squares.Prepare(missing, signatures);
		size_t built = 0;
		{
			ENGINE_PROFILE_CAT("place ground squares", core::ProfileCategory::Terrain);
			for (; built < missing.size(); ++built) {
				if (!squares.Build(missing[built], signatures[built])) break;
				const auto standing = present.find(missing[built]);
				if (standing == present.end())
					present.emplace(missing[built], Standing{});
				else if (!squares.Solid)
					store.DestroyInstance(standing->second.Old);
			}
		}
		if (squares.Ahead && !later.empty()) squares.Ahead(later, laterSignatures);
		core::FrameGraph::Count(
			"terrain chunks", core::ProfileCategory::Terrain, static_cast<double>(present.size())
		);
		core::FrameGraph::Count(
			"terrain chunks built", core::ProfileCategory::Terrain, static_cast<double>(built)
		);
		ENGINE_DELTA_ROWS(
			"scene.terrain.chunks.stream", present.size() + wanted.size(), built + doomed.size()
		);
		// An old chunk waits for nothing while its square is out of reach. One beside its
		// new chunk waits for that to be solid.
		size_t old = 0, waiting = 0;
		for (const auto &[key, row] : present) {
			if (row.Old == ecs::NULL_ENTITY) continue;
			(row.Chunk == ecs::NULL_ENTITY ? old : waiting)++;
		}
		if (changed + built + missing.size() + doomed.size() + waiting + waits + putOff == 0 && !unsure &&
			!store.ComponentMutationEscaped(rows)) {
			std::vector<ChunkKey> standing;
			for (const auto &[key, row] : present)
				standing.push_back(key);
			GroundSettled settled = standsOn();
			// Squares that want no chunk, or a newer one, are among the nearest ones too,
			// and which those are changes with every step.
			const size_t full = old != 0 ? SIZE_MAX : squares.Most;
			// What a flight wants stays as it is for so far, and is no matter of the others.
			settled.Slack = squares.Extent * 0.25;
			if (flies)
				std::erase_if(standing, [&](const ChunkKey &key) {
					return std::ranges::none_of(standers, [&](const auto &at) {
						return DistanceSquared(at, key, squares.Extent) <= keepSquared;
					});
				});
			if (!flies || !standers.empty()) {
				const double slack =
					wanted.size() >= most && standing.size() < full
						? 0.0
						: SlackOf(
							  standers, standing, squares.Extent, squares.Reach, keep, full, squares.Cubes
						  );
				settled.Slack = flies ? std::min(settled.Slack, slack) : slack;
			}
			settled.Standing = present.size();
			if (looks)
				for (const auto &[key, row] : present)
					if (row.Chunk != ecs::NULL_ENTITY) settled.Squares.push_back(key);
			if (!store.HasResource<TerrainHeightsHeld>()) store.SetResource(TerrainHeightsHeld{});
			store.ResourceMutable<TerrainHeightsHeld>()->Settled = std::move(settled);
		}
		return changed + built + putOff;
	}

	size_t StreamTerrain(ecs::Store &store, size_t maxBuilds) {
		ENGINE_PROFILE_CAT("StreamTerrain", core::ProfileCategory::Terrain);
		const ecs::Entity terrain = ChunkClass().IsValid() ? TerrainInstanceOf(store) : ecs::NULL_ENTITY;
		if (terrain != ecs::NULL_ENTITY && HasSmoothTerrain(store))
			return detail::StreamSmoothTerrain(store, terrain, maxBuilds);
		const Terrain recipe = TerrainSettings(store);

		const TerrainHeightFunction height =
			GeneratesGround(recipe) ? FindTerrainGenerator(recipe.Generator) : nullptr;
		const uint64_t signature = height != nullptr ? TerrainRecipeSignature(recipe) : 0;
		const detail::GroundSquares squares{
			.Extent = recipe.ChunkExtent,
			.Reach = recipe.ViewDistance,
			.Recipe = signature,
			.Signature = [&](const ChunkKey &) { return signature; },
			.Build =
				[&](const ChunkKey &key, uint64_t made) {
					TerrainChunkMesh built = BuildTerrainChunk(recipe, height, key.X, key.Z);
					const double extent = recipe.ChunkExtent;
					return detail::MakeGroundChunk(
						store,
						terrain,
						{key.X, key.Z, made},
						{(key.X + 0.5) * extent, built.Centre.Y, (key.Z + 0.5) * extent},
						built.HalfExtent,
						PrepareEditableMesh(std::move(built.Geometry)),
						true
					);
				},
		};
		return detail::StreamGround(
			store, height != nullptr ? terrain : ecs::NULL_ENTITY, squares, maxBuilds
		);
	}

	void RegisterTerrainSystem(ecs::Scheduler &scheduler, std::shared_ptr<world::CellSpill> spill) {
		RegisterPlanetWaitSystem(scheduler);
		scheduler.Add(
			"scene.terrain",
			ecs::Phase::PreSimulation,
			[spill = std::move(spill)](ecs::Store &store) {
				StepLateTerrainEdits(store);
				PageTerrainEdits(store, spill.get());
				(void)StreamTerrain(store);
			},
			ecs::SystemOrder{{}, {}, {"physics.editable-mesh"}}
		);
		scheduler.SetCategory("scene.terrain", core::ProfileCategory::Terrain);
	}
}
