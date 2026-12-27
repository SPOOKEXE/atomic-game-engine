// Compiled without fused multiply-adds, see CMakeLists.txt: `SeaOf` and `Fit` give
// numbers a server and its clients must agree on to the last bit.

#include "WaterRegions.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/streaming/Viewers.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/water/Shores.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <utility>

namespace engine::water {
	namespace {
		using core::Vector3;

		constexpr std::string_view SHORES_COMPONENT = "water.Shores";

		// What one tick does for a shore. While it has no map yet, the sea is wrong and
		// everybody waits for it, so a look may cost 4 to 8 ms, spread over the workers.
		struct ShoreBudget {
			// Cells whose ground is looked for.
			uint32_t Cells;
			size_t Tiles;
			// Rows a worker is given time for, see `ShoreBake::Rows`. An idle core bakes about
			// 8,000 in a sixtieth of a second.
			size_t Rows;
			// Seconds a map takes to fade in.
			float Fade;
		};
		constexpr ShoreBudget FIRST{4096, 16, 5120, 1.0f};
		// A bake of the widest grid takes three seconds, so that ground which keeps changing
		// is looked at more seldom than it is baked.
		constexpr ShoreBudget LATER{512, 4, 2048, 4.0f};
		// For a box that moves along with somebody. Between two places of a box the waves on a
		// beach are not in step, so the slower the one takes over the less they seem to hurry.
		constexpr ShoreBudget MOVED{256, 0, 2048, 8.0f};
		// Cells of a look a worker takes at a time, about a quarter of a millisecond over land.
		constexpr size_t LOOK_GRAIN = 256;
		// Rows a worker bakes before it lets other work in.
		constexpr size_t ROWS_AT_ONCE = 512;

		// Seconds between two looks at ground that keeps changing.
		constexpr float LOOK_PAUSE = 5.0f;
		// A change of the ground worth a new map, in steps of a tile. Less is a ray that
		// was rounded another way.
		constexpr int LEAST_CHANGE = 3;
		// The highest and the lowest ground a tile has steps for, in metres.
		//@{
		constexpr float MOST_FLOOR = 200.0f;
		constexpr float MOST_CEILING = 100.0f;
		//@}
		// Metres of `Level` that are worth a new map.
		constexpr float LEVEL_CHANGE = 0.05f;
		// Waves lower than this, in metres, have no shore to speak of.
		constexpr float LEAST_WAVE = 0.02f;
		// Degrees either side of its direction up to which a swell comes from one.
		constexpr float ONE_HEADING_SPREAD = 45.0f;
		constexpr float SEA_GRAVITY = 9.81f;

		// The places a box that follows somebody stands at are this share of its width apart.
		// All who look at one beach have it at the same place then, or nearly always.
		constexpr int32_t PLACES_ACROSS = 8;
		// It moves once somebody is that many such steps off its middle: over a half, so that
		// nobody who walks to and fro on a line keeps it moving.
		constexpr double MOVES_AT = 0.75;
		// And at once, whatever is still under way, from this share of half its width on. Past
		// that the map fades into the open sea.
		constexpr double LEFT_BEHIND_AT = 1.0 - 2.0 * static_cast<double>(SHORE_EDGE_SHARE);
		// Ground that high over the still water, in waves and metres, and that deep under it,
		// says that no wave comes near a shore.
		constexpr float BEACH_WAVES = 3.0f, BEACH_METRES = 1.0f;
		// The furthest tile there is, which leaves room to work with.
		constexpr int64_t MOST_PLACE = int64_t{1} << 48;

		// Where a box that follows somebody stands: the tile of its low corner on a grid of
		// tiles laid over the world. No move of the zero that positions count from changes it.
		struct ShorePlace {
			int64_t X = 0;
			int64_t Z = 0;

			bool operator==(const ShorePlace &) const = default;
		};

		// A map, or one being made, and what it is made from.
		struct ShoreMade {
			uint64_t Signature = 0;
			ShorePlace Place;
			ShoreGround Ground;
			ShoreSea Sea;
			std::shared_ptr<const ShoreMap> Map;

			bool IsFor(uint64_t signature, const ShorePlace &place, float floor, const ShoreSea &sea) const {
				return Signature == signature && Place == place && Ground.Floor == floor && Sea == sea;
			}
		};

		// The box of a shore, the same on every machine.
		struct ShoreBox {
			int32_t CellsX = 0;
			int32_t CellsZ = 0;
			float CellMetres = 1.0f;
			// Metres looked for ground below and above the body's position.
			//@{
			float Floor = 0.0f;
			float Ceiling = 0.0f;
			//@}
			// Whether it goes along with whoever looks, and so is another one on every machine.
			bool Follows = false;

			bool operator==(const ShoreBox &) const = default;

			size_t Count() const {
				return static_cast<size_t>(CellsX) * static_cast<size_t>(CellsZ);
			}
			int32_t TilesX() const {
				return (CellsX + scene::WATER_TILE_CELLS - 1) / scene::WATER_TILE_CELLS;
			}
			int32_t TilesZ() const {
				return (CellsZ + scene::WATER_TILE_CELLS - 1) / scene::WATER_TILE_CELLS;
			}
			// Metres along the side of a tile, the grid of a `ShorePlace`.
			double TileMetres() const {
				return static_cast<double>(CellMetres) * scene::WATER_TILE_CELLS;
			}
		};

		// A map baked beside the ticks. Its owner takes it after a number of ticks that only
		// the size of the grid decides, so that every machine has it at the same tick.
		class ShoreBaking {
		  public:
			ShoreBaking(const ShoreGround &ground, const ShoreSea &sea) {
				auto whole = std::make_unique<ShoreBake>(ground, sea);
				Total = whole->Rows();
				const unsigned workers = parallel::ForceSerialCompute() ? 0 : parallel::Jobs::WorkerCount();
				IsShared = workers > 0;
				if (sea.Headings > 1 && workers >= WORKERS_TO_SPLIT)
					for (int32_t heading = 0; heading < sea.Headings; heading++)
						Parts.push_back(std::make_unique<ShoreBake>(ground, sea, heading));
				else
					Parts.push_back(std::move(whole));
				if (!IsShared) return;
				for (const std::unique_ptr<ShoreBake> &part : Parts)
					(void)Work.Start("water.shore-bake", [&bake = *part]() -> parallel::Task<void> {
						while (!bake.Step(ROWS_AT_ONCE))
							co_await parallel::Yield();
					});
			}

			// The map once `rows` are over, and nothing before that. Waits for workers that are
			// late, and lends them a hand.
			std::shared_ptr<const ShoreMap> After(uint64_t rows) {
				const bool isDue = rows >= Total;
				if (!IsShared) {
					// Each tick its share, or the last one would stand still for all of it.
					(void)Parts.front()->Step(isDue ? static_cast<size_t>(-1) : rows - Baked);
					Baked = rows;
				}
				if (!isDue) return nullptr;
				if (Work.Outstanding() > 0) {
					const auto begun = std::chrono::steady_clock::now();
					Work.Join();
					const std::chrono::duration<double, std::milli> waited =
						std::chrono::steady_clock::now() - begun;
					core::Metrics::Count("water.shore_waits", 1.0);
					ENGINE_INFO("a tick waited {:.1f} ms for the bake of a shore", waited.count());
				}
				// Also hands on what a bake may have thrown.
				Work.Join();
				return ShoreBake::Join(Parts);
			}

			// The map as soon as it is there, and nothing before that. Never waits.
			std::shared_ptr<const ShoreMap> WhenDone(uint64_t rows) {
				if (!IsShared) return After(rows);
				Work.Poll();
				return Work.Outstanding() > 0 ? nullptr : After(Total);
			}

		  private:
			// A third of the workers take work that lasts longer than a tick. One alone would be
			// slower with parts, as each bakes the ground again.
			static constexpr unsigned WORKERS_TO_SPLIT = 6;

			// Only the tasks touch these until they are joined.
			std::vector<std::unique_ptr<ShoreBake>> Parts;
			uint64_t Total = 0;
			uint64_t Baked = 0;
			bool IsShared = false;
			parallel::TaskScope Work{
				"water shores", parallel::TaskLane::Background, core::ProfileCategory::Physics
			};
		};

		struct ShoreState {
			ecs::Entity Body;
			ShoreBox Box;
			Vector3 Corner;
			// The ground being found, as it was last found whole, and as the tiles have it,
			// in steps over the floor of the box.
			//@{
			std::vector<uint16_t> Looked, Known, Sent;
			//@}
			// For a box that follows somebody: the places of `Known` and of `Looked`. Its `Corner`
			// is that of `Known`.
			//@{
			ShorePlace Place, Looking;
			// Whether the look keeps what `Known` has of the ground, and only looks at the rest.
			bool Keeps = false;
			// Whether any ground in `Known` is near enough to the waves, and what that was found for.
			bool HasBeach = true;
			uint64_t BeachKey = 0;
			//@}
			// Of `Known`. Zero before the ground was ever found.
			uint64_t Signature = 0;
			// The next cell to look under. At the end, all are known.
			uint32_t Cursor = 0;
			// Seconds since somebody last asked whether to look again, and what the last look
			// was against.
			//@{
			float Age = 0.0f;
			uint64_t Key = 0;
			//@}
			std::vector<ecs::Entity> Tiles;

			ShoreMade Now, Before, Next;
			float Share = 1.0f;
			std::unique_ptr<ShoreBaking> Bake;
			// Rows the bake had time for so far, so that a loaded world has its map at the same
			// tick.
			uint64_t Rows = 0;
			// Whether the bake before this one was dropped for it. Then this one runs to its
			// end whatever changes, or a sea that always changes would never have a map.
			bool Restarted = false;

			// Whether somebody left the box behind, and the next one is waited for.
			bool Hurries = false;

			const ShoreBudget &Budget() const {
				return Now.Map == nullptr || Hurries ? FIRST : Box.Follows ? MOVED : LATER;
			}
		};

		// Resource. Saved with the ground and without the maps, which the first step after
		// a load makes again. Never sent.
		struct WaterShores {
			std::vector<std::shared_ptr<ShoreState>> Shores;
			// Of `SetShoreOnlookers`. Not saved.
			std::vector<Vector3> Onlookers;
		};

		bool IsRegistered() {
			// Asking for a type nobody registered would register it.
			return ecs::Components::Find(core::Name(SHORES_COMPONENT)).IsValid();
		}

		uint64_t Join(uint64_t hash, uint64_t part) {
			return (hash ^ part) * 1099511628211ull;
		}
		constexpr uint64_t HASH_START = 14695981039346656037ull;

		uint64_t SignatureOf(const ShoreBox &box, const std::vector<uint16_t> &steps) {
			uint64_t hash = Join(HASH_START, static_cast<uint64_t>(box.CellsX));
			hash = Join(hash, static_cast<uint64_t>(box.CellsZ));
			for (const uint16_t step : steps)
				hash = Join(hash, static_cast<uint64_t>(step));
			return hash == 0 ? 1 : hash;
		}

		ShoreBox Fit(const scene::WaterBody &body, const scene::WaterCells *cells) {
			const float sizeX = std::clamp(body.Size.X, 1.0f, 1.0e5f);
			const float sizeZ = std::clamp(body.Size.Z, 1.0f, 1.0e5f);
			const float wanted = cells != nullptr && std::isfinite(cells->CellSize) ? cells->CellSize : 0.5f;
			const float headroom =
				cells != nullptr && std::isfinite(cells->Headroom) ? cells->Headroom : 8.0f;
			ShoreBox box;
			box.CellMetres = std::max(
				{std::min(wanted, 1.0e3f),
				 0.05f,
				 std::max(sizeX, sizeZ) / static_cast<float>(MAX_SHORE_CELLS)}
			);
			const auto across = [&](float metres) {
				return std::clamp(static_cast<int32_t>(metres / box.CellMetres + 0.5f), 3, MAX_SHORE_CELLS);
			};
			box.CellsX = across(sizeX);
			box.CellsZ = across(sizeZ);
			box.Floor = std::clamp(body.Size.Y, 0.0f, MOST_FLOOR);
			box.Ceiling = std::clamp(headroom, 0.0f, MOST_CEILING);
			box.Follows = body.ShoreFollowsViewer;
			// Whole tiles, which is what it moves by.
			if (box.Follows)
				for (int32_t *cells : {&box.CellsX, &box.CellsZ})
					*cells = std::max(*cells / scene::WATER_TILE_CELLS, 1) * scene::WATER_TILE_CELLS;
			return box;
		}

		// The sea a map is made for, or nothing where it has no waves.
		std::optional<ShoreSea> SeaOf(const scene::WaterWaves &waves, float depth) {
			if (!std::isfinite(waves.Length + waves.Height + waves.Direction + waves.Spread) ||
				!std::isfinite(waves.WindSpeed + waves.Fetch) || !(depth > 0.0f))
				return std::nullopt;
			ShoreSea sea{waves.Length, waves.Height, depth, waves.Direction, waves.Spread, 1};
			if (waves.Model == scene::WaterWaveModel::WindSea) {
				// The weather turns and raises this sea all the time, and no map can follow it.
				// So there is one for each quarter of the compass, made for the waves the
				// authored wind raises: the growth with fetch of the JONSWAP sea in `Waves.cpp`,
				// up to a sea that is fully grown.
				const float speed = std::max(waves.WindSpeed, 0.0f), square = speed * speed / SEA_GRAVITY;
				const float fetch = std::max(waves.Fetch, 0.01f) * 1000.0f;
				sea.Height = std::min(0.0016f * std::sqrt(fetch * square), 0.24f * square);
				// Such a sea is about a twenty-fifth as high as its main waves are long.
				sea.Length = std::min(sea.Height * 25.0f, waves.Length);
				sea.Direction = 0.0f;
				sea.Headings = SHORE_HEADINGS;
			} else if (waves.Spread > ONE_HEADING_SPREAD) {
				// A swell from many sides at once reaches the coasts of an island on all of them.
				sea.Direction = 0.0f;
				sea.Headings = SHORE_HEADINGS;
			}
			if (waves.Model == scene::WaterWaveModel::Calm || !(sea.Height > LEAST_WAVE)) return std::nullopt;
			return sea;
		}

		// Ground is what stands still for good, without the pieces of the terrain: those
		// are only near a viewer, and the terrain itself is asked instead.
		bool IsShoreGround(const ecs::Store &store, ecs::Entity collider) {
			if (store.Has<scene::Simulated>(collider) || store.Has<scene::Motion>(collider)) return false;
			return !store.Has<scene::TerrainChunk>(scene::CollisionPartOf(store, collider));
		}

		// Runs `cell(cell index, tile index)` for the cells of a tile that the box has.
		template <typename Each>
		void EachCellOf(const ShoreBox &box, int32_t tileX, int32_t tileZ, const Each &each) {
			constexpr int32_t SIDE = scene::WATER_TILE_CELLS;
			for (int32_t z = 0; z < SIDE && tileZ * SIDE + z < box.CellsZ; z++)
				for (int32_t x = 0; x < SIDE && tileX * SIDE + x < box.CellsX; x++)
					each(
						static_cast<size_t>(tileZ * SIDE + z) * static_cast<size_t>(box.CellsX) +
							static_cast<size_t>(tileX * SIDE + x),
						static_cast<size_t>(z * SIDE + x)
					);
		}

		// Reads the heights the tiles of a body have. Where there is no tile the ground is
		// at the floor of the box.
		//
		// @param tiles Gets the rows by place, null where there is none.
		// @param spare Gets the rows that are of no place in this box.
		void ReadTiles(
			const ecs::Store &store,
			const ShoreState &shore,
			std::vector<uint16_t> &steps,
			std::vector<ecs::Entity> &tiles,
			std::vector<ecs::Entity> &spare
		) {
			const ShoreBox &box = shore.Box;
			steps.assign(box.Count(), 0);
			tiles.assign(static_cast<size_t>(box.TilesX() * box.TilesZ()), ecs::NULL_ENTITY);
			store.EachChild(shore.Body, [&](ecs::Entity child) {
				const auto *row = store.Get<scene::WaterTile>(child);
				if (row == nullptr) return;
				const int32_t x = row->TileX, z = row->TileZ;
				if (x >= box.TilesX() || z >= box.TilesZ() ||
					tiles[static_cast<size_t>(z * box.TilesX() + x)] != ecs::NULL_ENTITY) {
					spare.push_back(child);
					return;
				}
				tiles[static_cast<size_t>(z * box.TilesX() + x)] = child;
				EachCellOf(box, x, z, [&](size_t cell, size_t place) { steps[cell] = row->Depth[place]; });
			});
		}

		// The low corner of the box at a place, as high as `level`.
		Vector3 CornerAt(
			const world::WorldOrigin &origin, const ShoreBox &box, const ShorePlace &place, float level
		) {
			const double tile = box.TileMetres();
			Vector3 corner = world::LocalPositionOf(
				origin, {static_cast<double>(place.X) * tile, 0.0, static_cast<double>(place.Z) * tile}
			);
			corner.Y = level;
			return corner;
		}

		uint64_t JoinMetres(uint64_t hash, double metres) {
			return Join(hash, std::bit_cast<uint64_t>(std::round(metres * 1000.0)));
		}
		uint64_t JoinPlace(uint64_t hash, const Vector3 &place) {
			for (const float metres : {place.X, place.Y, place.Z})
				hash = JoinMetres(hash, static_cast<double>(metres));
			return hash;
		}

		// Everything besides the terrain that stands in the box. A world that streams has parts
		// come and go somewhere all the time, and to look at the ground again for each would
		// never end.
		uint64_t StandsIn(const ecs::Store &store, const ShoreBox &box, const Vector3 &corner) {
			if (!store.HasResource<physics::PhysicsWorld>()) return 0;
			const core::AABB inside{
				corner - Vector3{0.0f, box.Floor, 0.0f},
				corner + Vector3{
							 static_cast<float>(box.CellsX) * box.CellMetres,
							 box.Ceiling,
							 static_cast<float>(box.CellsZ) * box.CellMetres
						 }
			};
			constexpr float ANY = std::numeric_limits<float>::max();
			const core::AABB nowhere{{ANY, ANY, ANY}, {ANY, ANY, ANY}};
			std::vector<ecs::Entity> found(256);
			spatial::QueryResult result = physics::CollidersInBox(store, inside, nowhere, found);
			while (result.Overflowed) {
				found.resize(found.size() * 2);
				result = physics::CollidersInBox(store, inside, nowhere, found);
			}
			const auto *shapes = store.Resource<scene::CollisionShapes>();
			uint64_t hash = HASH_START;
			for (const ecs::Entity entity : std::span(found).first(result.Written)) {
				const auto *collider = store.Get<scene::Collider>(entity);
				const auto *placed = store.Get<scene::Transform>(entity);
				if (collider == nullptr || placed == nullptr || !collider->CanQuery || collider->Trigger ||
					!IsShoreGround(store, entity))
					continue;
				hash = Join(hash, entity.Id);
				hash = Join(hash, static_cast<uint64_t>(collider->Shape));
				hash = JoinPlace(hash, collider->Extent);
				hash = JoinPlace(hash, placed->Frame.Position - corner);
				hash = JoinPlace(hash, placed->Frame.RightVector());
				hash = JoinPlace(hash, placed->Frame.UpVector());
				if (!collider->Geometry.IsValid()) continue;
				hash = Join(hash, collider->Geometry.Id());
				if (shapes == nullptr) continue;
				// A mesh that a script changes keeps its name, but its points are laid out anew.
				const auto join = [&](const core::AABB &bounds, const void *points) {
					hash = JoinPlace(JoinPlace(hash, bounds.Minimum), bounds.Maximum);
					hash = Join(hash, std::bit_cast<uintptr_t>(points));
				};
				if (const auto *mesh = shapes->FindMesh(collider->Geometry))
					join(mesh->Bounds, mesh->Vertices.data());
				if (const auto *hull = shapes->FindHull(collider->Geometry))
					join(hull->Bounds, hull->Points.data());
				if (const auto *compound = shapes->FindCompound(collider->Geometry))
					join(compound->Bounds, compound->Hulls.data());
			}
			return hash;
		}

		// What the ground in the box depends on when its low corner is at `corner`.
		uint64_t KeyOf(
			const ecs::Store &store,
			const ShoreBox &box,
			const Vector3 &corner,
			const scene::TerrainSnapshot &ground
		) {
			uint64_t key = Join(Join(HASH_START, StandsIn(store, box, corner)), ground.Recipe);
			const world::WorldPoint low = world::WorldPointOf(store, corner);
			const double acrossX = static_cast<double>(box.CellMetres) * box.CellsX;
			const double acrossZ = static_cast<double>(box.CellMetres) * box.CellsZ;
			key = Join(
				key, scene::TerrainEditSignature(ground, {low.X, low.Z}, {low.X + acrossX, low.Z + acrossZ})
			);
			for (const double metres : {low.X, low.Y, low.Z})
				key = JoinMetres(key, metres);
			return key == 0 ? 1 : key;
		}

		// Looks for the ground under the next cells, `most` at the most, and for a box that has
		// moved only where it was not before.
		void Look(
			const ecs::Store &store, ShoreState &shore, const scene::TerrainSnapshot &ground, uint32_t most
		) {
			const ShoreBox &box = shore.Box;
			const auto across = static_cast<uint32_t>(box.CellsX);
			const auto count = static_cast<uint32_t>(box.Count());
			const world::WorldOrigin origin = world::WorldOriginOf(store);
			const Vector3 corner =
				box.Follows ? CornerAt(origin, box, shore.Looking, shore.Corner.Y) : shore.Corner;
			static thread_local std::vector<uint32_t> cells;
			static thread_local std::vector<physics::RaycastRequest> rays;
			static thread_local std::vector<std::optional<physics::ColliderHit>> hits;
			cells.clear();
			// Copies go by a budget as well: most of a box that has moved is copied.
			const uint32_t end =
				shore.Cursor + std::min(count - shore.Cursor, shore.Keeps ? most * 16 : most);
			const int64_t movedX = (shore.Looking.X - shore.Place.X) * scene::WATER_TILE_CELLS;
			const int64_t movedZ = (shore.Looking.Z - shore.Place.Z) * scene::WATER_TILE_CELLS;
			for (; shore.Cursor < end && cells.size() < most; shore.Cursor++) {
				const int64_t x = shore.Cursor % across + movedX, z = shore.Cursor / across + movedZ;
				if (shore.Keeps && x >= 0 && z >= 0 && x < box.CellsX && z < box.CellsZ)
					shore.Looked[shore.Cursor] = shore.Known[static_cast<size_t>(z * box.CellsX + x)];
				else
					cells.push_back(shore.Cursor);
			}
			rays.resize(cells.size());
			hits.assign(cells.size(), std::nullopt);
			for (size_t index = 0; index < cells.size(); index++) {
				rays[index].Ray.Origin =
					corner + Vector3{
								 (static_cast<float>(cells[index] % across) + 0.5f) * box.CellMetres,
								 box.Ceiling,
								 (static_cast<float>(cells[index] / across) + 0.5f) * box.CellMetres
							 };
				rays[index].Ray.Direction = {0.0f, -1.0f, 0.0f};
				rays[index].MaxDistance = box.Ceiling + box.Floor;
			}
			physics::PhysicsQueryParams params;
			params.Triggers = physics::QueryTriggers::Exclude;
			params.Accept = IsShoreGround;
			if (store.HasResource<physics::PhysicsWorld>()) physics::RaycastBatch(store, rays, params, hits);

			const bool hasTerrain = ground.Height != nullptr || ground.Volume != nullptr;
			// Not the thread's own vectors in there: a worker has others by the same names.
			const auto lift = [&, &found = hits, &asked = rays, &places = cells](size_t begin, size_t last) {
				for (size_t index = begin; index < last; index++) {
					float height = found[index] ? box.Ceiling - found[index]->Distance : -box.Floor;
					const world::WorldPoint at = world::WorldPointOf(origin, asked[index].Ray.Origin);
					scene::TerrainFooting footing;
					if (hasTerrain && scene::TerrainFootingAt(ground, at.X, at.Z, footing))
						height = std::max(height, static_cast<float>(footing.Height - at.Y) + box.Ceiling);
					const float over = std::clamp(height, -box.Floor, box.Ceiling) + box.Floor;
					shore.Looked[places[index]] =
						static_cast<uint16_t>(std::min(over / scene::WATER_TILE_STEP + 0.5f, 65535.0f));
				}
			};
			parallel::Jobs::For(cells.size(), LOOK_GRAIN, lift);
		}

		// Takes the ground that was found, where it is any different.
		void TakeLooked(ShoreState &shore) {
			if (!(shore.Looking == shore.Place)) {
				shore.Place = shore.Looking;
				shore.Known = shore.Looked;
				shore.Signature = SignatureOf(shore.Box, shore.Known);
				return;
			}
			bool changed = shore.Signature == 0;
			for (size_t cell = 0; cell < shore.Known.size(); cell++) {
				const int change = std::abs(int{shore.Looked[cell]} - int{shore.Known[cell]});
				if (change < (shore.Signature == 0 ? 1 : LEAST_CHANGE)) continue;
				shore.Known[cell] = shore.Looked[cell];
				changed = true;
			}
			if (changed) shore.Signature = SignatureOf(shore.Box, shore.Known);
		}

		// Finds out whether any ground is as low as waves come and no deeper than they feel.
		void FindBeach(ShoreState &shore, const ShoreSea &sea, float level) {
			const float low = shore.Box.Floor + level - SHORE_FELT_DEPTH;
			const float high = shore.Box.Floor + level + BEACH_WAVES * sea.Height + BEACH_METRES;
			const uint64_t key =
				Join(Join(shore.Signature, std::bit_cast<uint32_t>(low)), std::bit_cast<uint32_t>(high));
			if (std::exchange(shore.BeachKey, key) == key) return;
			shore.HasBeach = std::ranges::any_of(shore.Known, [&](uint16_t step) {
				const float ground = static_cast<float>(step) * scene::WATER_TILE_STEP;
				return ground > low && ground < high;
			});
		}

		// Who a box goes along with: the one it went along with before, by where they are now, or
		// whoever looks first. Nothing in a world nobody looks at.
		std::optional<Vector3>
		LeaderOf(const ecs::Store &store, const std::vector<Vector3> &onlookers, const Vector3 *middle) {
			const auto nearest = [&](const std::vector<Vector3> &eyes) -> std::optional<Vector3> {
				if (eyes.empty()) return std::nullopt;
				if (middle == nullptr) return eyes.front();
				return *std::ranges::min_element(eyes, {}, [&](const Vector3 &eye) {
					const float x = eye.X - middle->X, z = eye.Z - middle->Z;
					return x * x + z * z;
				});
			};
			if (!onlookers.empty()) return nearest(onlookers);
			if (const auto *camera = store.Resource<scene::ActiveCamera>();
				camera != nullptr && store.Alive(camera->Entity))
				if (const auto *placed = store.Get<scene::Transform>(camera->Entity))
					return placed->Frame.Position;
			return nearest(scene::ViewerPositions(store));
		}

		// Moves a box that follows somebody on, and starts to look at the ground it gets to.
		void Follow(const ecs::Store &store, ShoreState &shore, const std::vector<Vector3> &onlookers) {
			const ShoreBox &box = shore.Box;
			const world::WorldOrigin origin = world::WorldOriginOf(store);
			const double tile = box.TileMetres();
			const double halfX = 0.5 * tile * box.TilesX(), halfZ = 0.5 * tile * box.TilesZ();
			const bool isNew = shore.Signature == 0 && shore.Cursor == 0;
			const Vector3 middle = CornerAt(origin, box, shore.Looking, 0.0f) +
								   Vector3{static_cast<float>(halfX), 0.0f, static_cast<float>(halfZ)};
			const auto leader = LeaderOf(store, onlookers, isNew ? nullptr : &middle);
			if (!leader || !std::isfinite(leader->X + leader->Y + leader->Z)) return;
			const world::WorldPoint at = world::WorldPointOf(origin, *leader);
			const auto stepOf = [](int32_t tiles) { return std::max(tiles / PLACES_ACROSS, 1); };
			const int32_t stepX = stepOf(box.TilesX()), stepZ = stepOf(box.TilesZ());
			const auto nearest = [&](double metres, double half, int32_t step) {
				const double steps = std::round((metres - half) / (tile * step));
				const double most = static_cast<double>(MOST_PLACE) / step;
				return static_cast<int64_t>(std::clamp(steps, -most, most)) * step;
			};
			const ShorePlace wanted{nearest(at.X, halfX, stepX), nearest(at.Z, halfZ, stepZ)};
			const auto start = [&] {
				shore.Looking = wanted;
				shore.Cursor = 0;
				// Two boxes far apart share no ground, and then every cell is looked at.
				shore.Keeps = shore.Signature != 0;
			};
			if (isNew) {
				start();
				shore.Place = wanted;
				return;
			}
			if (wanted == shore.Looking) return;
			const double offX = std::fabs(at.X - halfX - static_cast<double>(shore.Looking.X) * tile);
			const double offZ = std::fabs(at.Z - halfZ - static_cast<double>(shore.Looking.Z) * tile);
			// From high up no surf is seen, and what is there does for as long.
			if (static_cast<double>(leader->Y - shore.Corner.Y) > 4.0 * std::max(halfX, halfZ)) return;
			if (offX > LEFT_BEHIND_AT * halfX || offZ > LEFT_BEHIND_AT * halfZ) {
				shore.Hurries = true;
				shore.Bake.reset();
				shore.Next = {};
				shore.Restarted = false;
				start();
				return;
			}
			const bool isIdle = shore.Cursor >= box.Count() && shore.Bake == nullptr && shore.Share >= 1.0f;
			if (isIdle && (offX > MOVES_AT * tile * stepX || offZ > MOVES_AT * tile * stepZ)) start();
		}

		// Sends some of the tiles that are not as the ground is, and once none is left the
		// number of them all.
		void SendGround(ecs::Store &store, ShoreState &shore, size_t most) {
			const auto *row = store.Get<scene::WaterShore>(shore.Body);
			if (row != nullptr && row->Ground == shore.Signature) return;
			const ShoreBox &box = shore.Box;
			if (shore.Tiles.empty()) {
				std::vector<ecs::Entity> spare;
				ReadTiles(store, shore, shore.Sent, shore.Tiles, spare);
				for (const ecs::Entity tile : spare)
					store.DestroyInstance(tile);
			}
			for (int32_t index = 0; index < box.TilesX() * box.TilesZ(); index++) {
				const int32_t tileX = index % box.TilesX(), tileZ = index / box.TilesX();
				bool differs = false;
				EachCellOf(box, tileX, tileZ, [&](size_t cell, size_t) {
					differs |= shore.Sent[cell] != shore.Known[cell];
				});
				if (!differs) continue;
				if (most-- == 0) return;
				scene::WaterTile tile;
				tile.TileX = static_cast<uint8_t>(tileX);
				tile.TileZ = static_cast<uint8_t>(tileZ);
				EachCellOf(box, tileX, tileZ, [&](size_t cell, size_t place) {
					tile.Depth[place] = shore.Sent[cell] = shore.Known[cell];
				});
				ecs::Entity &entity = shore.Tiles[static_cast<size_t>(index)];
				if (!entity || !store.Alive(entity) || !store.Has<scene::WaterTile>(entity)) {
					entity = store.CreateInstance(scene::WaterTileClass(), "WaterTile");
					store.SetParent(entity, shore.Body);
				}
				store.Set(entity, tile);
			}
			store.Set(shore.Body, scene::WaterShore{shore.Signature});
		}

		// Takes the ground from the tiles, on a replica that has them all.
		void HearGround(const ecs::Store &store, ShoreState &shore) {
			const auto *row = store.Get<scene::WaterShore>(shore.Body);
			if (row == nullptr || row->Ground == shore.Signature) return;
			std::vector<ecs::Entity> tiles, spare;
			ReadTiles(store, shore, shore.Looked, tiles, spare);
			if (SignatureOf(shore.Box, shore.Looked) != row->Ground) return;
			shore.Known = shore.Looked;
			shore.Signature = row->Ground;
		}

		// Moves the maps on by a tick: fades the newest in, and bakes the next when the
		// ground or the sea is another.
		//
		// @param isWatched Whether the box follows somebody who looks on this machine alone.
		void MoveMaps(
			ShoreState &shore, const std::optional<ShoreSea> &sea, float level, float seconds, bool isWatched
		) {
			if (shore.Now.Map != nullptr && shore.Share < 1.0f) {
				const float fade = shore.Before.Map == nullptr ? FIRST.Fade : shore.Budget().Fade;
				shore.Share = std::min(shore.Share + seconds / fade, 1.0f);
				if (shore.Share < 1.0f) return;
				shore.Before = {};
				shore.Hurries = false;
			}
			const float floor = shore.Box.Floor + level;
			// Where a box that follows somebody finds no beach, the map of the last one stays.
			const bool isPossible = sea && shore.Signature != 0 && floor > 0.0f && shore.HasBeach;
			if (shore.Bake != nullptr && !shore.Restarted && isPossible &&
				!shore.Next.IsFor(shore.Signature, shore.Place, floor, *sea)) {
				shore.Bake.reset();
				shore.Restarted = true;
			}
			if (shore.Bake == nullptr) {
				if (!isPossible || (shore.Now.Map != nullptr &&
									shore.Now.IsFor(shore.Signature, shore.Place, floor, *sea))) {
					shore.Next = {};
					shore.Restarted = false;
					return;
				}
				const ShoreBox &box = shore.Box;
				shore.Next = {
					shore.Signature,
					shore.Place,
					{box.CellsX, box.CellsZ, box.CellMetres, floor, shore.Known},
					*sea,
					nullptr
				};
				shore.Bake = std::make_unique<ShoreBaking>(shore.Next.Ground, *sea);
				shore.Rows = 0;
				return;
			}
			shore.Rows += shore.Budget().Rows;
			// A machine that draws has a box of its own, so no other waits for the same tick.
			shore.Next.Map = isWatched ? shore.Bake->WhenDone(shore.Rows) : shore.Bake->After(shore.Rows);
			if (shore.Next.Map == nullptr) return;
			shore.Bake.reset();
			shore.Restarted = false;
			shore.Before = std::exchange(shore.Now, std::exchange(shore.Next, {}));
			shore.Share = 0.0f;
			core::Metrics::Count("water.shore_maps", 1.0);
		}

		// Makes what a saved shore had, whole.
		void BakeSaved(ShoreState &shore) {
			for (ShoreMade *made : {&shore.Before, &shore.Now}) {
				if (made->Signature == 0 || made->Map != nullptr) continue;
				ShoreBake bake(made->Ground, made->Sea);
				(void)bake.Step(static_cast<size_t>(-1));
				made->Map = bake.Map();
			}
			if (shore.Next.Signature == 0 || shore.Bake != nullptr) return;
			shore.Bake = std::make_unique<ShoreBaking>(shore.Next.Ground, shore.Next.Sea);
		}

		// Lets go of the rows of a body that has no shore any more.
		void DropGround(ecs::Store &store, ecs::Entity body) {
			if (store.AdoptOnly() || !store.Alive(body) || !store.Has<scene::WaterBody>(body)) return;
			// A simulated body has made these its own.
			if (store.Get<scene::WaterBody>(body)->Shape == scene::WaterShape::Simulated) return;
			std::vector<ecs::Entity> tiles;
			store.EachChild(body, [&](ecs::Entity child) {
				if (store.Has<scene::WaterTile>(child)) tiles.push_back(child);
			});
			for (const ecs::Entity tile : tiles)
				store.DestroyInstance(tile);
			store.Remove<scene::WaterShore>(body);
		}

		void StepShore(
			ecs::Store &store, ShoreState &shore, const std::vector<Vector3> &onlookers, float seconds
		) {
			const scene::WaterBody body = *store.Get<scene::WaterBody>(shore.Body);
			const ShoreBox box = Fit(body, store.Get<scene::WaterCells>(shore.Body));
			if (!(box == shore.Box)) {
				const ecs::Entity entity = shore.Body;
				if (box.Follows) DropGround(store, entity);
				shore = {};
				shore.Body = entity;
				shore.Box = box;
				shore.Looked.assign(box.Count(), 0);
				shore.Known.assign(box.Count(), 0);
			}
			BakeSaved(shore);
			const Vector3 at = store.Get<scene::Transform>(shore.Body)->Frame.Position;
			const float half = box.CellMetres * 0.5f;
			shore.Corner =
				at -
				Vector3{static_cast<float>(box.CellsX) * half, 0.0f, static_cast<float>(box.CellsZ) * half};
			if (box.Follows) {
				shore.Corner = CornerAt(world::WorldOriginOf(store), box, shore.Place, at.Y);
				Follow(store, shore, onlookers);
				shore.Corner = CornerAt(world::WorldOriginOf(store), box, shore.Place, at.Y);
			}
			const float level = std::floor(body.Level / LEVEL_CHANGE + 0.5f) * LEVEL_CHANGE;
			const ShoreBudget &budget = shore.Budget();
			if (store.AdoptOnly() && !box.Follows) {
				HearGround(store, shore);
			} else {
				shore.Age += seconds;
				const auto *world = store.Resource<physics::PhysicsWorld>();
				// Before the first broad phase every ray would miss.
				const bool canLook = world == nullptr || world->BroadphaseChangeVersion() != 0;
				const auto count = static_cast<uint32_t>(box.Count());
				const bool isLooking = shore.Signature == 0 || shore.Cursor < count;
				// A box that moved is looked at again once all is done, for what changed meanwhile.
				const bool isDue = shore.Age >= LOOK_PAUSE && !(box.Follows && shore.Bake != nullptr);
				if (canLook && (isLooking || isDue)) {
					scene::TerrainSnapshot ground = scene::TerrainSnapshotOf(store);
					// Edits are kept while the terrain is a grid, which has none.
					if (!scene::HasSmoothTerrain(store)) ground.Volume = nullptr;
					if (!isLooking) shore.Age = 0.0f;
					if (!isLooking || shore.Cursor == 0) {
						const bool hasChanged = KeyOf(store, box, shore.Corner, ground) != shore.Key;
						if (hasChanged) {
							shore.Cursor = 0;
							shore.Keeps = false;
						}
						if (shore.Cursor == 0) {
							shore.Key = KeyOf(
								store,
								box,
								box.Follows ? CornerAt(world::WorldOriginOf(store), box, shore.Looking, at.Y)
											: shore.Corner,
								ground
							);
							core::Metrics::Count("water.shore_looks", 1.0);
						}
					}
					if (shore.Cursor < count) {
						Look(store, shore, ground, budget.Cells);
						if (shore.Cursor >= count) TakeLooked(shore);
					}
				}
				if (shore.Signature != 0 && !box.Follows) SendGround(store, shore, budget.Tiles);
			}
			const auto *waves = store.Get<scene::WaterWaves>(shore.Body);
			const std::optional<ShoreSea> sea =
				waves == nullptr ? std::nullopt : SeaOf(*waves, body.Size.Y + level);
			if (box.Follows && sea) FindBeach(shore, *sea, level);
			MoveMaps(shore, sea, level, seconds, box.Follows && (store.AdoptOnly() || !onlookers.empty()));
		}

		template <typename Value> void WriteAll(core::ByteWriter &writer, const std::vector<Value> &values) {
			writer.WriteRaw(values.data(), values.size() * sizeof(Value));
		}

		void WriteMade(core::ByteWriter &writer, const ShoreMade &made, const ShoreState &shore) {
			writer.WriteUInt64(made.Signature);
			if (made.Signature == 0) return;
			writer.WriteInt64(made.Place.X);
			writer.WriteInt64(made.Place.Z);
			for (const float value :
				 {made.Ground.Floor,
				  made.Sea.Length,
				  made.Sea.Height,
				  made.Sea.Depth,
				  made.Sea.Direction,
				  made.Sea.Spread})
				writer.WriteFloat(value);
			writer.WriteInt32(made.Sea.Headings);
			// Most often it is made from the ground there is now.
			if (made.Signature != shore.Signature) WriteAll(writer, made.Ground.Steps);
		}

		ShoreMade ReadMade(core::ByteReader &reader, const ShoreState &shore) {
			ShoreMade made;
			made.Signature = reader.ReadUInt64();
			if (made.Signature == 0) return made;
			made.Place.X = reader.ReadInt64();
			made.Place.Z = reader.ReadInt64();
			made.Ground = {shore.Box.CellsX, shore.Box.CellsZ, shore.Box.CellMetres, 0.0f, shore.Known};
			// `ShoreBake` brings these into range.
			for (float *value :
				 {&made.Ground.Floor,
				  &made.Sea.Length,
				  &made.Sea.Height,
				  &made.Sea.Depth,
				  &made.Sea.Direction,
				  &made.Sea.Spread})
				*value = reader.ReadFloat();
			made.Sea.Headings = reader.ReadInt32();
			if (made.Signature != shore.Signature)
				(void)reader.ReadRaw(made.Ground.Steps.data(), made.Ground.Steps.size() * sizeof(uint16_t));
			return made;
		}

		void WriteShore(core::ByteWriter &writer, const ShoreState &shore) {
			writer.WriteUInt64(shore.Body.Id);
			writer.WriteInt32(shore.Box.CellsX);
			writer.WriteInt32(shore.Box.CellsZ);
			for (const float value :
				 {shore.Box.CellMetres, shore.Box.Floor, shore.Box.Ceiling, shore.Age, shore.Share})
				writer.WriteFloat(value);
			writer.WriteUInt32(shore.Cursor);
			writer.WriteUInt64(shore.Key);
			writer.WriteUInt64(shore.Signature);
			writer.WriteUInt64(shore.Bake == nullptr ? 0 : shore.Rows);
			writer.WriteBool(shore.Restarted);
			writer.WriteBool(shore.Box.Follows);
			writer.WriteBool(shore.Keeps);
			writer.WriteBool(shore.Hurries);
			for (const int64_t tile : {shore.Place.X, shore.Place.Z, shore.Looking.X, shore.Looking.Z})
				writer.WriteInt64(tile);
			WriteAll(writer, shore.Looked);
			WriteAll(writer, shore.Known);
			for (const ShoreMade *made : {&shore.Now, &shore.Before, &shore.Next})
				WriteMade(writer, *made, shore);
		}

		std::shared_ptr<ShoreState> ReadShore(core::ByteReader &reader) {
			auto shore = std::make_shared<ShoreState>();
			shore->Body = ecs::Entity{reader.ReadUInt64()};
			ShoreBox &box = shore->Box;
			box.CellsX = reader.ReadInt32();
			box.CellsZ = reader.ReadInt32();
			for (float *value : {&box.CellMetres, &box.Floor, &box.Ceiling, &shore->Age, &shore->Share}) {
				*value = reader.ReadFloat();
				if (!std::isfinite(*value)) reader.Fail();
			}
			shore->Cursor = reader.ReadUInt32();
			shore->Key = reader.ReadUInt64();
			shore->Signature = reader.ReadUInt64();
			shore->Rows = reader.ReadUInt64();
			shore->Restarted = reader.ReadBool();
			box.Follows = reader.ReadBool();
			shore->Keeps = reader.ReadBool();
			shore->Hurries = reader.ReadBool();
			for (int64_t *tile : {&shore->Place.X, &shore->Place.Z, &shore->Looking.X, &shore->Looking.Z})
				*tile = std::clamp(reader.ReadInt64(), -MOST_PLACE, MOST_PLACE);
			if (reader.Failed() || box.CellsX < 3 || box.CellsZ < 3 || box.CellsX > MAX_SHORE_CELLS ||
				box.CellsZ > MAX_SHORE_CELLS) {
				reader.Fail();
				return shore;
			}
			shore->Share = std::clamp(shore->Share, 0.0f, 1.0f);
			shore->Cursor = std::min(shore->Cursor, static_cast<uint32_t>(box.Count()));
			// More than the longest bake has.
			shore->Rows = std::min<uint64_t>(shore->Rows, 1u << 22);
			for (std::vector<uint16_t> *steps : {&shore->Looked, &shore->Known}) {
				steps->resize(box.Count());
				(void)reader.ReadRaw(steps->data(), steps->size() * sizeof(uint16_t));
			}
			for (ShoreMade *made : {&shore->Now, &shore->Before, &shore->Next})
				*made = ReadMade(reader, *shore);
			return shore;
		}
	}

	void RegisterShoreTypes() {
		ecs::Components::Register<WaterShores>(
			SHORES_COMPONENT,
			[](core::ByteWriter &writer, const void *source, size_t count) {
				const auto *worlds = static_cast<const WaterShores *>(source);
				for (size_t index = 0; index < count; index++) {
					writer.WriteUInt32(static_cast<uint32_t>(worlds[index].Shores.size()));
					for (const auto &shore : worlds[index].Shores)
						WriteShore(writer, *shore);
				}
			},
			[](core::ByteReader &reader, void *destination, size_t count) {
				auto *worlds = static_cast<WaterShores *>(destination);
				for (size_t index = 0; index < count; index++) {
					worlds[index] = {};
					const uint32_t shores = reader.ReadUInt32();
					if (shores > MAX_WATER_SHORES) reader.Fail();
					for (uint32_t shore = 0; shore < shores && !reader.Failed(); shore++)
						worlds[index].Shores.push_back(ReadShore(reader));
					if (reader.Failed()) worlds[index] = {};
				}
			}
		);
		constexpr ecs::ComponentDoc DOCS[] = {
			{"water.Shores",
			 "Resource: the ground and the wave map of every Ocean with ShoreWaves. Saved by the authority "
			 "without the maps, never sent; a replica makes its own from scene.WaterTile rows.",
			 true},
		};
		ecs::Components::Document(DOCS);
	}

	ShoreView ShoreOf(const ecs::Store &store, ecs::Entity body) {
		const auto *held = IsRegistered() ? store.Resource<WaterShores>() : nullptr;
		if (held == nullptr) return {};
		const auto found =
			std::ranges::find(held->Shores, body, [](const auto &shore) { return shore->Body; });
		if (found == held->Shores.end()) return {};
		const ShoreState &shore = **found;
		ShoreView view{shore.Corner, shore.Now.Map, shore.Before.Map, shore.Share};
		if (shore.Box.Follows) {
			const auto tile = static_cast<float>(shore.Box.TileMetres());
			view.Corner = CornerAt(world::WorldOriginOf(store), shore.Box, shore.Now.Place, shore.Corner.Y);
			view.LastShift = {
				static_cast<float>(shore.Before.Place.X - shore.Now.Place.X) * tile,
				0.0f,
				static_cast<float>(shore.Before.Place.Z - shore.Now.Place.Z) * tile
			};
			if (view.Last == nullptr) view.LastShift = {};
		}
		return view;
	}

	void SetShoreOnlookers(ecs::Store &store, std::span<const Vector3> eyes) {
		const auto *held = IsRegistered() ? store.Resource<WaterShores>() : nullptr;
		if (held == nullptr || std::ranges::equal(held->Onlookers, eyes)) return;
		store.ResourceMutable<WaterShores>()->Onlookers.assign(eyes.begin(), eyes.end());
	}

	void StepShores(ecs::Store &store, float seconds) {
		std::vector<ecs::Entity> bodies;
		store.Query<const scene::WaterBody, const scene::Transform>().Without<scene::OutsideWorld>().Each(
			[&](ecs::Entity entity, const scene::WaterBody &body, const scene::Transform &placed) {
				const Vector3 &at = placed.Frame.Position;
				if (body.ShoreWaves && body.Enabled && body.Shape == scene::WaterShape::Ocean &&
					std::isfinite(body.Size.X + body.Size.Y + body.Size.Z + body.Level) &&
					std::isfinite(at.X + at.Y + at.Z))
					bodies.push_back(entity);
			}
		);
		if (!IsRegistered() || (bodies.empty() && !store.HasResource<WaterShores>())) return;
		ENGINE_PROFILE_CAT("water.shores", core::ProfileCategory::Physics);
		std::ranges::sort(bodies, {}, &ecs::Entity::Id);
		if (bodies.size() > MAX_WATER_SHORES) bodies.resize(MAX_WATER_SHORES);

		if (!store.HasResource<WaterShores>()) store.SetResource(WaterShores{});
		WaterShores *held = store.ResourceMutable<WaterShores>();
		const std::vector<std::shared_ptr<ShoreState>> before = std::move(held->Shores);
		std::vector<std::shared_ptr<ShoreState>> shores;
		for (const ecs::Entity body : bodies) {
			const auto known = std::ranges::find(before, body, [](const auto &shore) { return shore->Body; });
			shores.push_back(known != before.end() ? *known : std::make_shared<ShoreState>());
			shores.back()->Body = body;
		}
		held->Shores = shores;
		const std::vector<Vector3> onlookers = held->Onlookers;
		// Rows and resources may move from here on. `shores` keeps the grids.

		for (const auto &old : before)
			if (std::ranges::find(shores, old) == shores.end()) DropGround(store, old->Body);
		for (const std::shared_ptr<ShoreState> &shore : shores)
			StepShore(store, *shore, onlookers, seconds);
		if (shores.empty()) store.RemoveResource<WaterShores>();
	}
}
