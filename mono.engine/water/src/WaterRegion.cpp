#include "WaterRegions.hpp"
#include "WaterWeather.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/water/WaterField.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <initializer_list>
#include <optional>

namespace engine::water {
	namespace {
		using core::Vector3;

		// Metres of water one pour lets into a cell in a tick.
		constexpr float POUR_METRES_PER_TICK = 0.25f;

		constexpr std::string_view REGIONS_COMPONENT = "water.Regions";
		constexpr float METRES_PER_MILLIMETRE_HOUR = 1.0e-3f / 3600.0f;
		// Metres of rain or soaking worth a step. Less is lost to rounding beside a
		// metre of water.
		constexpr float LUMP = 2.0e-5f;
		// Water slower than this, in metres a second, for this many ticks is still.
		//@{
		constexpr float STILL_FLOW = 0.002f;
		constexpr uint32_t STILL_TICKS = 60;
		//@}
		// Seconds between two looks at ground that keeps changing. Every body that
		// falls asleep changes it.
		constexpr float GROUND_PAUSE = 1.0f;
		// Share of the way a floater's volume moves to what it is, a tick. At once,
		// crates that touch would drive each other's bobbing.
		constexpr float FLOATER_EASE = 0.2f;
		// Tiles looked at a tick, and the least change of depth worth sending while
		// the water moves, in `WATER_TILE_STEP`.
		//@{
		constexpr uint32_t TILES_LOOKED_AT = 32;
		constexpr int TILE_CHANGE = 2;
		//@}
		constexpr size_t MAX_HOLDERS = 255;
		// The most metres and metres a second a saved cell may hold, and the widest
		// it may be: far past any real water, and low enough that a step's sums stay
		// finite.
		//@{
		constexpr float MOST_METRES = 1.0e12f;
		constexpr float MOST_SPEED = 1.0e6f;
		constexpr float WIDEST_CELL = 1.0e5f;
		//@}

		WaterRegions *RegionsOf(ecs::Store &store) {
			if (!ecs::Components::Find(core::Name(REGIONS_COMPONENT)).IsValid()) return nullptr;
			if (!store.HasResource<WaterRegions>()) store.SetResource(WaterRegions{});
			return store.ResourceMutable<WaterRegions>();
		}

		// A number that differs when any of what it is fed does.
		struct Key {
			uint64_t Value = 14695981039346656037ull;

			void Mix(uint64_t part) {
				Value = (Value ^ part) * 1099511628211ull;
			}
			void Mix(float part) {
				Mix(static_cast<uint64_t>(std::bit_cast<uint32_t>(part)));
			}
			void Mix(const Vector3 &part) {
				Mix(part.X);
				Mix(part.Y);
				Mix(part.Z);
			}
		};

		// Ground is what stands still for good. A crate asleep is not.
		bool IsGround(const ecs::Store &store, ecs::Entity collider) {
			return !store.Has<scene::Simulated>(collider) && !store.Has<scene::Motion>(collider);
		}

		// What the ground depends on: still colliders, and the shape of the other
		// water. Their levels are not part of it.
		uint64_t GroundKeyOf(const ecs::Store &store, const WaterField &field) {
			Key key;
			if (const auto *world = store.Resource<physics::PhysicsWorld>()) {
				key.Mix(world->StaticRebuilds());
				key.Mix(world->StaticPatches());
			}
			for (const CompiledWater &water : field.Bodies) {
				// The ground's own rivers lie in its colliders, which are counted above.
				if (water.Cells != nullptr || water.OfGround) continue;
				key.Mix(water.Body.Id);
				key.Mix(static_cast<uint64_t>(water.Settings.Shape));
				key.Mix(water.Settings.Size);
				key.Mix(water.Position);
				key.Mix(water.AxisX);
				if (water.Rivers == nullptr) continue;
				key.Mix(water.RiversZero);
				for (const ChannelPoint &point : water.Rivers->Points()) {
					key.Mix(point.Position);
					key.Mix(point.Shape.Width);
				}
			}
			return key.Value;
		}

		// Fits the grid to the authored box. True when it had to begin again.
		bool
		Fit(WaterRegion &region, const scene::WaterBody &body, const scene::WaterCells &cells, Vector3 at) {
			const float sizeX = std::clamp(body.Size.X, 0.1f, 1.0e5f);
			const float sizeZ = std::clamp(body.Size.Z, 0.1f, 1.0e5f);
			// What is no size would be the finest grid there is, the dearest one to step.
			const bool isSize = std::isfinite(cells.CellSize) && cells.CellSize > 0.0f;
			const float cell = std::max(
				{isSize ? std::min(cells.CellSize, WIDEST_CELL) : scene::WaterCells{}.CellSize,
				 0.05f,
				 std::max(sizeX, sizeZ) / static_cast<float>(MAX_SHALLOW_CELLS)}
			);
			// One cell more all round, where the water runs off or meets a wall.
			const auto across = [&](float metres) {
				return std::clamp(static_cast<int32_t>(std::lround(metres / cell)), 3, MAX_SHALLOW_CELLS);
			};
			const int32_t cellsX = across(sizeX), cellsZ = across(sizeZ);
			const float floor = std::clamp(body.Size.Y, 0.0f, 1.0e4f);
			const float ceiling =
				std::isfinite(cells.Headroom) ? std::clamp(cells.Headroom, 0.0f, 1.0e4f) : 0.0f;
			const Vector3 corner =
				at -
				Vector3{
					static_cast<float>(cellsX) * cell * 0.5f, 0.0f, static_cast<float>(cellsZ) * cell * 0.5f
				};
			const bool fits = region.Grid.CellsX == cellsX && region.Grid.CellsZ == cellsZ &&
							  region.Grid.CellMetres == cell;
			if (fits && region.Corner == corner && region.Floor == floor && region.Ceiling == ceiling)
				return false;
			region.Corner = corner;
			region.Floor = floor;
			region.Ceiling = ceiling;
			region.GroundCursor = 0;
			region.GroundKey = 0;
			if (fits) return false;
			region.Grid.Resize(cellsX, cellsZ, cell);
			const size_t count = region.Grid.Water.size();
			region.HeldBy.assign(count, 0);
			region.HeldRest.assign(count, 0.0f);
			region.Holders.clear();
			region.Sent.assign(count, 0);
			region.Tiles.clear();
			region.Floaters.clear();
			region.Ready = region.Started = false;
			region.StillTicks = 0;
			region.GroundRevision++;
			region.WaterRevision++;
			return true;
		}

		// Finds the tile rows a region already has, after a load or on a replica.
		void AdoptTiles(ecs::Store &store, WaterRegion &region) {
			region.Tiles.assign(static_cast<size_t>(region.TilesX() * region.TilesZ()), ecs::Entity{});
			store.EachChild(region.Body, [&](ecs::Entity child) {
				const auto *tile = store.Get<scene::WaterTile>(child);
				if (tile == nullptr || tile->TileX >= region.TilesX() || tile->TileZ >= region.TilesZ())
					return;
				region.Tiles[static_cast<size_t>(tile->TileZ * region.TilesX() + tile->TileX)] = child;
			});
		}

		// Runs `cell(grid index, tile index)` for every cell of a tile that the grid
		// has.
		template <typename Cell>
		void EachCellOf(const WaterRegion &region, int32_t tileX, int32_t tileZ, const Cell &cell) {
			constexpr int32_t SIDE = scene::WATER_TILE_CELLS;
			for (int32_t z = 0; z < SIDE && tileZ * SIDE + z < region.Grid.CellsZ; z++)
				for (int32_t x = 0; x < SIDE && tileX * SIDE + x < region.Grid.CellsX; x++)
					cell(
						region.Grid.Index(tileX * SIDE + x, tileZ * SIDE + z),
						static_cast<size_t>(z * SIDE + x)
					);
		}

		uint16_t DepthStep(const WaterRegion &region, size_t cell) {
			// Whoever holds a cell draws it, so there is nothing to send.
			if (region.HeldBy[cell] != 0) return 0;
			const float steps = std::round(region.Grid.Water[cell] / scene::WATER_TILE_STEP);
			return static_cast<uint16_t>(std::clamp(steps, 0.0f, 65535.0f));
		}

		// Reads what the authority sent, on a replica and after a load.
		void ReadTiles(ecs::Store &store, WaterRegion &region, bool intoWater) {
			AdoptTiles(store, region);
			bool changed = false;
			for (int32_t tileZ = 0; tileZ < region.TilesZ(); tileZ++)
				for (int32_t tileX = 0; tileX < region.TilesX(); tileX++) {
					const ecs::Entity entity =
						region.Tiles[static_cast<size_t>(tileZ * region.TilesX() + tileX)];
					const auto *tile = !entity ? nullptr : store.Get<scene::WaterTile>(entity);
					EachCellOf(region, tileX, tileZ, [&](size_t cell, size_t place) {
						const uint16_t depth = tile == nullptr ? uint16_t{0} : tile->Depth[place];
						if (region.Sent[cell] == depth) return;
						region.Sent[cell] = depth;
						changed = true;
						if (intoWater)
							region.Grid.Water[cell] = static_cast<float>(depth) * scene::WATER_TILE_STEP;
					});
				}
			if (changed) region.WaterRevision++;
		}

		// Sends the tiles that are furthest from what was last sent of them.
		void WriteTiles(ecs::Store &store, WaterRegion &region, size_t &budget) {
			const int32_t tilesX = region.TilesX(), tilesZ = region.TilesZ();
			const auto count = static_cast<uint32_t>(tilesX * tilesZ);
			// Once the water is still, the last millimetres are sent too.
			const int least = region.StillTicks >= STILL_TICKS ? 1 : TILE_CHANGE;
			struct Late {
				int Change = 0;
				uint32_t Tile = 0;
			};
			std::vector<Late> late;
			for (uint32_t step = 0; step < std::min(count, TILES_LOOKED_AT); step++) {
				const uint32_t tile = (region.TileCursor + step) % count;
				int change = 0;
				EachCellOf(
					region,
					static_cast<int32_t>(tile) % tilesX,
					static_cast<int32_t>(tile) / tilesX,
					[&](size_t cell, size_t) {
						change =
							std::max(change, std::abs(int{DepthStep(region, cell)} - int{region.Sent[cell]}));
					}
				);
				if (change >= least) late.push_back({change, tile});
			}
			region.TileCursor = (region.TileCursor + TILES_LOOKED_AT) % count;
			std::ranges::sort(late, [](const Late &a, const Late &b) {
				return a.Change != b.Change ? a.Change > b.Change : a.Tile < b.Tile;
			});
			for (const Late &next : late) {
				if (budget == 0) return;
				budget--;
				scene::WaterTile row;
				row.TileX = static_cast<uint8_t>(static_cast<int32_t>(next.Tile) % tilesX);
				row.TileZ = static_cast<uint8_t>(static_cast<int32_t>(next.Tile) / tilesX);
				EachCellOf(region, row.TileX, row.TileZ, [&](size_t cell, size_t place) {
					row.Depth[place] = region.Sent[cell] = DepthStep(region, cell);
				});
				ecs::Entity &entity = region.Tiles[next.Tile];
				if (!entity || !store.Alive(entity) || !store.Has<scene::WaterTile>(entity)) {
					entity = store.CreateInstance(scene::WaterTileClass(), "WaterTile");
					store.SetParent(entity, region.Body);
				}
				store.Set(entity, row);
				region.WaterRevision++;
			}
		}

		// Looks for the ground under the next cells, and for who holds them.
		void FindGround(
			const ecs::Store &store, WaterRegion &region, const WaterField &field, bool open, size_t &budget
		) {
			const ShallowGrid &grid = region.Grid;
			const auto count = static_cast<uint32_t>(grid.Bed.size());
			const auto cells = static_cast<uint32_t>(std::min<size_t>(count - region.GroundCursor, budget));
			if (cells == 0) return;
			budget -= cells;
			static thread_local std::vector<physics::RaycastRequest> rays;
			static thread_local std::vector<std::optional<physics::ColliderHit>> hits;
			rays.resize(cells);
			hits.assign(cells, std::nullopt);
			const float reach = region.Ceiling + region.Floor;
			const auto placeOf = [&](uint32_t cell) {
				const auto x = static_cast<float>(cell % static_cast<uint32_t>(grid.CellsX));
				const auto z = static_cast<float>(cell / static_cast<uint32_t>(grid.CellsX));
				return region.Corner +
					   Vector3{(x + 0.5f) * grid.CellMetres, 0.0f, (z + 0.5f) * grid.CellMetres};
			};
			for (uint32_t index = 0; index < cells; index++) {
				rays[index].Ray.Origin =
					placeOf(region.GroundCursor + index) + Vector3{0.0f, region.Ceiling, 0.0f};
				rays[index].Ray.Direction = {0.0f, -1.0f, 0.0f};
				rays[index].MaxDistance = reach;
			}
			physics::PhysicsQueryParams params;
			params.Triggers = physics::QueryTriggers::Exclude;
			params.Accept = IsGround;
			if (store.HasResource<physics::PhysicsWorld>()) physics::RaycastBatch(store, rays, params, hits);

			bool changed = false;
			for (uint32_t index = 0; index < cells; index++) {
				const uint32_t cell = region.GroundCursor + index;
				const auto x = static_cast<int32_t>(cell % static_cast<uint32_t>(grid.CellsX));
				const auto z = static_cast<int32_t>(cell / static_cast<uint32_t>(grid.CellsX));
				const bool rim = x == 0 || z == 0 || x == grid.CellsX - 1 || z == grid.CellsZ - 1;
				float bed = hits[index] ? region.Ceiling - hits[index]->Distance : -region.Floor;
				if (rim && !open) bed = SHALLOW_WALL;
				uint8_t by = 0;
				float rest = 0.0f;
				const Vector3 place = placeOf(cell);
				for (const CompiledWater &water : field.Bodies) {
					const auto height =
						water.Cells == nullptr ? water.RestHeightAt(place.X, place.Z) : std::nullopt;
					if (!height) continue;
					const float lift = water.Settings.Level + water.Settings.Displaced;
					if (by != 0 && *height - lift - region.Corner.Y <= rest) continue;
					auto holder = std::ranges::find(region.Holders, water.Body, &WaterHolder::Body);
					if (holder == region.Holders.end()) {
						if (region.Holders.size() >= MAX_HOLDERS) continue;
						region.Holders.push_back({water.Body, lift});
						holder = region.Holders.end() - 1;
					}
					by = static_cast<uint8_t>(holder - region.Holders.begin() + 1);
					rest = *height - lift - region.Corner.Y;
				}
				changed |= region.Grid.Bed[cell] != bed || region.HeldBy[cell] != by ||
						   region.HeldRest[cell] != rest;
				region.Grid.Bed[cell] = bed;
				region.HeldBy[cell] = by;
				region.HeldRest[cell] = rest;
			}
			region.GroundCursor += cells;
			if (changed) {
				region.GroundRevision++;
				region.StillTicks = 0;
			}
			if (region.GroundCursor < count) return;
			region.GroundAge = 0.0f;
			region.Ready = true;
		}

		// Holds each covered cell at the level its lake or river stands at now, and
		// drains the rim of an open box.
		void HoldCells(WaterRegion &region, const WaterField &field, bool open) {
			bool changed = false;
			for (WaterHolder &holder : region.Holders) {
				const auto water = std::ranges::find(field.Bodies, holder.Body, &CompiledWater::Body);
				// A body that is gone lets go at the next look at the ground.
				if (water == field.Bodies.end()) continue;
				const float lift = water->Settings.Level + water->Settings.Displaced;
				changed |= lift != holder.Lift;
				holder.Lift = lift;
			}
			ShallowGrid &grid = region.Grid;
			for (size_t cell = 0; cell < grid.Held.size(); cell++) {
				float held = SHALLOW_FREE;
				if (region.HeldBy[cell] != 0) {
					const float surface =
						region.HeldRest[cell] + region.Holders[region.HeldBy[cell] - 1u].Lift;
					// Its bank stands dry and takes water like any other ground.
					if (surface > grid.Bed[cell]) held = surface;
				}
				grid.Held[cell] = held;
			}
			if (open) {
				const auto drain = [&](int32_t x, int32_t z) {
					const size_t cell = grid.Index(x, z);
					if (grid.Held[cell] <= SHALLOW_FREE) grid.Held[cell] = grid.Bed[cell];
				};
				for (int32_t x = 0; x < grid.CellsX; x++) {
					drain(x, 0);
					drain(x, grid.CellsZ - 1);
				}
				for (int32_t z = 0; z < grid.CellsZ; z++) {
					drain(0, z);
					drain(grid.CellsX - 1, z);
				}
			}
			if (changed) {
				region.GroundRevision++;
				region.StillTicks = 0;
			}
		}

		// Lets in this tick's share of each pour, first come first served.
		void GatherPours(WaterRegion &region, float seconds) {
			for (WaterPour &pour : region.Pours) {
				if (region.Sources.size() >= MAX_SHALLOW_SOURCES) break;
				const float metres = PourOf(region.Grid, {pour.X, pour.Z, pour.Radius, 1.0f}).Metres;
				// Nowhere there takes water.
				if (!(metres > 0.0f)) {
					pour.Left = 0.0f;
					continue;
				}
				const float most = POUR_METRES_PER_TICK / metres;
				const float now = std::clamp(pour.Left, -most, most);
				region.Sources.push_back({pour.X, pour.Z, pour.Radius, now / seconds});
				pour.Left -= now;
			}
			std::erase_if(region.Pours, [](const WaterPour &pour) { return pour.Left == 0.0f; });
		}

		void GatherSources(ecs::Store &store, WaterRegion &region) {
			struct Found {
				ecs::Entity Entity;
				ShallowSource Source;
			};
			std::vector<Found> found;
			store.Query<const scene::WaterSource, const scene::Transform>()
				.Without<scene::OutsideWorld>()
				.Each([&](ecs::Entity entity,
						  const scene::WaterSource &source,
						  const scene::Transform &placed) {
					const Vector3 at = placed.Frame.Position - region.Corner;
					if (!source.Enabled || source.Rate == 0.0f || !region.Holds(placed.Frame.Position))
						return;
					found.push_back({entity, {at.X, at.Z, source.Radius, source.Rate}});
				});
			std::ranges::sort(found, {}, [](const Found &row) { return row.Entity.Id; });
			region.Sources.clear();
			for (const Found &row : found)
				if (region.Sources.size() < MAX_SHALLOW_SOURCES) region.Sources.push_back(row.Source);
		}

		// Moves each floater's mound to where it is now, and eases its volume in and
		// out. True when any of it changed enough to stir the water.
		bool GatherFloaters(WaterRegion &region, std::span<const WetBody> wet) {
			std::vector<WetBody> here;
			for (const WetBody &row : wet)
				if (row.Body == region.Body && std::isfinite(row.Displaced)) here.push_back(row);
			// When there are more than are read, those already read stay, then the
			// biggest. Choosing afresh each tick would make mounds blink.
			if (here.size() > MAX_SHALLOW_BODIES) {
				const auto isKnown = [&](const WetBody &row) {
					return std::ranges::find(region.Floaters, row.Part, &RegionFloater::Part) !=
						   region.Floaters.end();
				};
				std::ranges::stable_sort(here, [&](const WetBody &a, const WetBody &b) {
					const bool knownA = isKnown(a), knownB = isKnown(b);
					return knownA != knownB ? knownA : a.Displaced > b.Displaced;
				});
				here.resize(MAX_SHALLOW_BODIES);
				std::ranges::sort(here, {}, [](const WetBody &row) { return row.Part.Id; });
			}
			bool stirred = false;
			std::vector<RegionFloater> next;
			for (const WetBody &row : here) {
				RegionFloater floater{row.Part, {}};
				const auto before = std::ranges::find(region.Floaters, row.Part, &RegionFloater::Part);
				if (before != region.Floaters.end()) floater.Body = before->Body;
				const float x = row.Position.X - region.Corner.X, z = row.Position.Z - region.Corner.Z;
				const float missing = row.Displaced - floater.Body.Volume;
				stirred |= std::fabs(x - floater.Body.X) + std::fabs(z - floater.Body.Z) > 1.0e-3f ||
						   std::fabs(missing) > 0.01f * row.Displaced + 1.0e-5f;
				floater.Body = {x, z, row.Radius, floater.Body.Volume + missing * FLOATER_EASE};
				next.push_back(floater);
			}
			// What left the water, or the region, is let down as gently.
			for (const RegionFloater &old : region.Floaters) {
				if (std::ranges::find(next, old.Part, &RegionFloater::Part) != next.end()) continue;
				RegionFloater going = old;
				going.Body.Volume *= 1.0f - FLOATER_EASE;
				stirred = true;
				if (going.Body.Volume > 1.0e-4f && next.size() < MAX_SHALLOW_BODIES) next.push_back(going);
			}
			std::ranges::sort(next, {}, [](const RegionFloater &row) { return row.Part.Id; });
			region.Floaters = std::move(next);
			return stirred;
		}

		// The first water of a box that starts full.
		void Start(WaterRegion &region, const scene::WaterBody &body, bool filled) {
			region.Started = true;
			region.StillTicks = 0;
			if (!filled || !std::isfinite(body.Level)) return;
			for (size_t cell = 0; cell < region.Grid.Water.size(); cell++)
				if (region.Grid.Held[cell] <= SHALLOW_FREE)
					region.Grid.Water[cell] = std::max(body.Level - region.Grid.Bed[cell], 0.0f);
		}

		// Pays each lake and river what its cells gained, as a change of level.
		void PayHolders(
			ecs::Store &store,
			const WaterRegion &region,
			const WaterField &field,
			const std::vector<float> &gained
		) {
			std::vector<double> sums(region.Holders.size(), 0.0);
			for (size_t cell = 0; cell < gained.size(); cell++)
				if (region.HeldBy[cell] != 0) sums[region.HeldBy[cell] - 1u] += gained[cell];
			for (size_t index = 0; index < sums.size(); index++) {
				const auto water =
					std::ranges::find(field.Bodies, region.Holders[index].Body, &CompiledWater::Body);
				if (water == field.Bodies.end() || water->OfGround || sums[index] == 0.0) continue;
				const auto *balance = store.Get<scene::WaterBalance>(water->Body);
				const double area = water->SurfaceArea();
				if (balance == nullptr || !balance->Dynamic || !(area > 0.0)) continue;
				if (auto *ledger = store.GetMutable<scene::WaterLedger>(water->Body))
					ledger->PendingMetres += sums[index] / area;
			}
		}

		void StepWaterIn(
			ecs::Store &store,
			WaterRegion &region,
			const WaterField &field,
			std::span<const WetBody> wet,
			const scene::WaterCells &cells,
			float seconds
		) {
			if (const auto weather = WeatherOver(store, WeatherProviderOf(store), region.Corner)) {
				const float rain = weather->Rain * cells.RainScale * METRES_PER_MILLIMETRE_HOUR * seconds;
				if (std::isfinite(rain)) region.PendingRain += std::max(rain, 0.0f);
			}
			const float soak = cells.Soak * METRES_PER_MILLIMETRE_HOUR * seconds;
			if (std::isfinite(soak)) region.PendingSoak += std::max(soak, 0.0f);
			GatherSources(store, region);
			GatherPours(region, seconds);
			const bool stirred = GatherFloaters(region, wet);
			const bool lump = region.PendingRain >= LUMP || region.PendingSoak >= LUMP;
			if (stirred || lump || !region.Sources.empty()) region.StillTicks = 0;
			if (region.StillTicks >= STILL_TICKS) return;

			std::vector<ShallowBody> bodies;
			for (const RegionFloater &floater : region.Floaters)
				bodies.push_back(floater.Body);
			ShallowInput input;
			input.Seconds = seconds;
			input.Gravity = region.Gravity;
			input.Roughness = region.Roughness;
			input.Calming = region.Calming;
			input.Sources = region.Sources;
			input.Bodies = bodies;
			if (lump) {
				input.Rain = std::exchange(region.PendingRain, 0.0f);
				input.Soak = std::exchange(region.PendingSoak, 0.0f);
			}
			static thread_local std::vector<float> gained;
			gained.assign(region.Grid.Water.size(), 0.0f);
			const ShallowReport report = StepShallow(region.Grid, input, &gained);
			PayHolders(store, region, field, gained);
			region.StillTicks = report.FastestSpeed < STILL_FLOW ? region.StillTicks + 1 : 0;
			core::Metrics::SetGauge("water.shallow_steps", static_cast<double>(report.Steps));
		}

		template <typename Value> void WriteRow(core::ByteWriter &writer, const std::vector<Value> &row) {
			writer.WriteRaw(row.data(), row.size() * sizeof(Value));
		}

		// Reads one number for each cell, none further from zero than `most`. One
		// that is not a number would spread to every cell and leave through a lake's
		// level, so it is refused.
		void ReadRow(core::ByteReader &reader, std::vector<float> &row, float most) {
			if (!reader.ReadRaw(row.data(), row.size() * sizeof(float))) return;
			for (float &value : row) {
				if (!std::isfinite(value)) return reader.Fail();
				value = std::clamp(value, -most, most);
			}
		}

		void ReadFinite(core::ByteReader &reader, std::initializer_list<float *> values) {
			for (float *value : values) {
				*value = reader.ReadFloat();
				if (!std::isfinite(*value)) reader.Fail();
			}
		}

		void WriteRegion(core::ByteWriter &writer, const WaterRegion &region) {
			writer.WriteUInt64(region.Body.Id);
			writer.WriteInt32(region.Grid.CellsX);
			writer.WriteInt32(region.Grid.CellsZ);
			for (const float value :
				 {region.Grid.CellMetres,
				  region.Corner.X,
				  region.Corner.Y,
				  region.Corner.Z,
				  region.Floor,
				  region.Ceiling,
				  region.PendingRain,
				  region.PendingSoak,
				  region.GroundAge})
				writer.WriteFloat(value);
			writer.WriteUInt32(region.StillTicks);
			writer.WriteUInt32(region.GroundCursor);
			writer.WriteUInt32(region.TileCursor);
			writer.WriteBool(region.Ready);
			writer.WriteBool(region.Started);
			WriteRow(writer, region.Grid.Bed);
			WriteRow(writer, region.Grid.Water);
			WriteRow(writer, region.Grid.SpeedX);
			WriteRow(writer, region.Grid.SpeedZ);
			WriteRow(writer, region.HeldBy);
			WriteRow(writer, region.HeldRest);
			writer.WriteUInt32(static_cast<uint32_t>(region.Holders.size()));
			for (const WaterHolder &holder : region.Holders) {
				writer.WriteUInt64(holder.Body.Id);
				writer.WriteFloat(holder.Lift);
			}
			writer.WriteUInt32(static_cast<uint32_t>(region.Floaters.size()));
			for (const RegionFloater &floater : region.Floaters) {
				writer.WriteUInt64(floater.Part.Id);
				for (const float value :
					 {floater.Body.X, floater.Body.Z, floater.Body.Radius, floater.Body.Volume})
					writer.WriteFloat(value);
			}
			writer.WriteUInt32(static_cast<uint32_t>(region.Pours.size()));
			for (const WaterPour &pour : region.Pours)
				for (const float value : {pour.X, pour.Z, pour.Radius, pour.Left})
					writer.WriteFloat(value);
		}

		std::shared_ptr<WaterRegion> ReadRegion(core::ByteReader &reader) {
			auto region = std::make_shared<WaterRegion>();
			region->Body = ecs::Entity{reader.ReadUInt64()};
			const int32_t cellsX = reader.ReadInt32(), cellsZ = reader.ReadInt32();
			const float cell = reader.ReadFloat();
			ReadFinite(
				reader,
				{&region->Corner.X,
				 &region->Corner.Y,
				 &region->Corner.Z,
				 &region->Floor,
				 &region->Ceiling,
				 &region->PendingRain,
				 &region->PendingSoak,
				 &region->GroundAge}
			);
			region->StillTicks = reader.ReadUInt32();
			region->GroundCursor = reader.ReadUInt32();
			region->TileCursor = reader.ReadUInt32();
			region->Ready = reader.ReadBool();
			region->Started = reader.ReadBool();
			if (reader.Failed() || cellsX < 3 || cellsZ < 3 || cellsX > MAX_SHALLOW_CELLS ||
				cellsZ > MAX_SHALLOW_CELLS || !(cell >= 0.01f && cell <= WIDEST_CELL)) {
				reader.Fail();
				return region;
			}
			region->Grid.Resize(cellsX, cellsZ, cell);
			const size_t count = region->Grid.Water.size();
			region->HeldBy.resize(count);
			region->HeldRest.resize(count);
			region->Sent.assign(count, 0);
			ReadRow(reader, region->Grid.Bed, MOST_METRES);
			ReadRow(reader, region->Grid.Water, MOST_METRES);
			ReadRow(reader, region->Grid.SpeedX, MOST_SPEED);
			ReadRow(reader, region->Grid.SpeedZ, MOST_SPEED);
			(void)reader.ReadRaw(region->HeldBy.data(), region->HeldBy.size());
			ReadRow(reader, region->HeldRest, MOST_METRES);
			region->PendingRain = std::clamp(region->PendingRain, 0.0f, MOST_METRES);
			region->PendingSoak = std::clamp(region->PendingSoak, 0.0f, MOST_METRES);
			const uint32_t holders = reader.ReadUInt32();
			if (reader.Failed() || holders > MAX_HOLDERS) {
				reader.Fail();
				return region;
			}
			for (uint32_t index = 0; index < holders; index++) {
				const ecs::Entity body{reader.ReadUInt64()};
				region->Holders.push_back({body, 0.0f});
				ReadFinite(reader, {&region->Holders.back().Lift});
				region->Holders.back().Lift =
					std::clamp(region->Holders.back().Lift, -MOST_METRES, MOST_METRES);
			}
			const uint32_t floaters = reader.ReadUInt32();
			if (reader.Failed() || floaters > MAX_SHALLOW_BODIES ||
				std::ranges::any_of(region->HeldBy, [&](uint8_t by) { return by > holders; })) {
				reader.Fail();
				return region;
			}
			for (uint32_t index = 0; index < floaters; index++) {
				RegionFloater floater{ecs::Entity{reader.ReadUInt64()}, {}};
				ReadFinite(
					reader, {&floater.Body.X, &floater.Body.Z, &floater.Body.Radius, &floater.Body.Volume}
				);
				region->Floaters.push_back(floater);
			}
			const uint32_t pours = reader.ReadUInt32();
			if (reader.Failed() || pours > MAX_WATER_POURS) {
				reader.Fail();
				return region;
			}
			for (uint32_t index = 0; index < pours; index++) {
				WaterPour pour;
				ReadFinite(reader, {&pour.X, &pour.Z, &pour.Radius, &pour.Left});
				region->Pours.push_back(pour);
			}
			region->GroundCursor = std::min(region->GroundCursor, static_cast<uint32_t>(count));
			region->TileCursor %= static_cast<uint32_t>(region->TilesX() * region->TilesZ());
			return region;
		}
	}

	core::Vector3 WaterRegion::SpeedIn(int32_t x, int32_t z) const {
		const size_t cell = Grid.Index(x, z);
		const float left = x > 0 ? Grid.SpeedX[cell - 1] : 0.0f;
		const float back = z > 0 ? Grid.SpeedZ[cell - static_cast<size_t>(Grid.CellsX)] : 0.0f;
		return {(left + Grid.SpeedX[cell]) * 0.5f, 0.0f, (back + Grid.SpeedZ[cell]) * 0.5f};
	}

	bool WaterRegion::Holds(const core::Vector3 &place) const {
		const Vector3 at = place - Corner;
		return at.X >= 0.0f && at.X < static_cast<float>(Grid.CellsX) * Grid.CellMetres && at.Z >= 0.0f &&
			   at.Z < static_cast<float>(Grid.CellsZ) * Grid.CellMetres && at.Y >= -Floor && at.Y <= Ceiling;
	}

	int32_t WaterRegion::TilesX() const {
		return (Grid.CellsX + scene::WATER_TILE_CELLS - 1) / scene::WATER_TILE_CELLS;
	}

	int32_t WaterRegion::TilesZ() const {
		return (Grid.CellsZ + scene::WATER_TILE_CELLS - 1) / scene::WATER_TILE_CELLS;
	}

	std::shared_ptr<const WaterRegion> RegionOf(const ecs::Store &store, ecs::Entity body) {
		// Asking for a type nobody registered would register it.
		if (!ecs::Components::Find(core::Name(REGIONS_COMPONENT)).IsValid()) return nullptr;
		const auto *regions = store.Resource<WaterRegions>();
		if (regions == nullptr) return nullptr;
		const auto found =
			std::ranges::find(regions->Regions, body, [](const auto &region) { return region->Body; });
		return found != regions->Regions.end() && (*found)->Ready ? *found : nullptr;
	}

	void RegisterRegionTypes() {
		ecs::Components::Register<WaterRegions>(
			REGIONS_COMPONENT,
			[](core::ByteWriter &writer, const void *source, size_t count) {
				const auto *worlds = static_cast<const WaterRegions *>(source);
				for (size_t index = 0; index < count; index++) {
					writer.WriteUInt32(static_cast<uint32_t>(worlds[index].Regions.size()));
					for (const auto &region : worlds[index].Regions)
						WriteRegion(writer, *region);
				}
			},
			[](core::ByteReader &reader, void *destination, size_t count) {
				auto *worlds = static_cast<WaterRegions *>(destination);
				for (size_t index = 0; index < count; index++) {
					worlds[index] = {};
					const uint32_t regions = reader.ReadUInt32();
					if (regions > MAX_WATER_REGIONS) reader.Fail();
					for (uint32_t region = 0; region < regions && !reader.Failed(); region++)
						worlds[index].Regions.push_back(ReadRegion(reader));
					if (reader.Failed()) worlds[index] = {};
				}
			}
		);
		constexpr ecs::ComponentDoc DOCS[] = {
			{"water.Regions",
			 "Resource: the grid of every Simulated WaterBody: ground, depth and motion. Saved by the "
			 "authority, never sent; a replica reads scene.WaterTile rows into its own.",
			 true},
		};
		ecs::Components::Document(DOCS);
	}

	bool
	PourInRegion(ecs::Store &store, ecs::Entity body, float cubicMetres, const Vector3 &place, float radius) {
		if (!ecs::Components::Find(core::Name(REGIONS_COMPONENT)).IsValid()) return false;
		const auto *regions = store.Resource<WaterRegions>();
		if (regions == nullptr) return false;
		const auto found =
			std::ranges::find(regions->Regions, body, [](const auto &region) { return region->Body; });
		if (found == regions->Regions.end() || !(*found)->Ready || !(*found)->Holds(place) ||
			(*found)->Pours.size() >= MAX_WATER_POURS)
			return false;
		WaterRegion &region = **found;
		const Vector3 at = place - region.Corner;
		// Narrower than a cell it would miss every one.
		region.Pours.push_back({at.X, at.Z, std::max(radius, region.Grid.CellMetres), cubicMetres});
		return true;
	}

	void
	StepRegions(ecs::Store &store, const WaterField &field, std::span<const WetBody> wet, float seconds) {
		std::vector<ecs::Entity> bodies;
		store.Query<const scene::WaterBody, const scene::WaterCells, const scene::Transform>()
			.Without<scene::OutsideWorld>()
			.Each([&](ecs::Entity entity,
					  const scene::WaterBody &body,
					  const scene::WaterCells &,
					  const scene::Transform &placed) {
				const Vector3 &at = placed.Frame.Position;
				if (body.Shape == scene::WaterShape::Simulated && body.Enabled &&
					std::isfinite(body.Size.X + body.Size.Y + body.Size.Z) &&
					std::isfinite(at.X + at.Y + at.Z))
					bodies.push_back(entity);
			});
		if (bodies.empty() && (!ecs::Components::Find(core::Name(REGIONS_COMPONENT)).IsValid() ||
							   !store.HasResource<WaterRegions>()))
			return;
		ENGINE_PROFILE_CAT("water.regions", core::ProfileCategory::Physics);
		WaterRegions *held = RegionsOf(store);
		if (held == nullptr) return;
		std::ranges::sort(bodies, {}, &ecs::Entity::Id);
		if (bodies.size() > MAX_WATER_REGIONS) bodies.resize(MAX_WATER_REGIONS);
		std::vector<std::shared_ptr<WaterRegion>> regions;
		for (const ecs::Entity body : bodies) {
			const auto known =
				std::ranges::find(held->Regions, body, [](const auto &region) { return region->Body; });
			regions.push_back(known != held->Regions.end() ? *known : std::make_shared<WaterRegion>());
			regions.back()->Body = body;
		}
		ENGINE_DELTA("water.regions.step");
		held->Regions = regions;
		// Rows and resources may move from here on. `regions` keeps the grids.

		const auto *world = store.Resource<physics::PhysicsWorld>();
		// Before the first broad phase every ray would miss.
		const bool canLook = world == nullptr || world->BroadphaseChangeVersion() != 0;
		const bool authority = !store.AdoptOnly();
		const uint64_t key = regions.empty() ? 0 : GroundKeyOf(store, field);
		size_t rays = GROUND_RAYS_PER_TICK, tiles = WATER_TILES_PER_TICK;
		double volume = 0.0;
		const scene::WorldGravity pulls = scene::WorldGravityOf(store);
		for (const std::shared_ptr<WaterRegion> &shared : regions) {
			WaterRegion &region = *shared;
			const scene::WaterBody body = *store.Get<scene::WaterBody>(region.Body);
			const scene::WaterCells cells = *store.Get<scene::WaterCells>(region.Body);
			Fit(region, body, cells, store.Get<scene::Transform>(region.Body)->Frame.Position);
			if (region.Tiles.empty()) ReadTiles(store, region, !authority);
			region.Gravity =
				std::max(-pulls.At(store.Get<scene::Transform>(region.Body)->Frame.Position).Y, 0.0f);
			region.Roughness =
				std::isfinite(cells.Roughness) ? std::clamp(cells.Roughness, 0.0f, 1.0f) : 0.03f;
			region.Calming = std::isfinite(cells.Calming) ? std::clamp(cells.Calming, 0.0f, 10.0f) : 0.1f;
			region.GroundAge += seconds;
			const auto count = static_cast<uint32_t>(region.Grid.Bed.size());
			// The rim is part of the ground, so opening the box is a change of it.
			const uint64_t wanted = key ^ (cells.OpenEdges ? 1ull : 2ull);
			if (canLook && region.GroundCursor >= count && region.GroundKey != wanted &&
				region.GroundAge >= GROUND_PAUSE)
				region.GroundCursor = 0;
			if (canLook && region.GroundCursor < count) {
				if (region.GroundCursor == 0) region.GroundKey = wanted;
				FindGround(store, region, field, cells.OpenEdges, rays);
			}
			if (!region.Ready) continue;
			HoldCells(region, field, cells.OpenEdges);
			if (authority) {
				if (!region.Started) Start(region, body, cells.Filled);
				StepWaterIn(store, region, field, wet, cells, seconds);
				WriteTiles(store, region, tiles);
			} else {
				ReadTiles(store, region, true);
				GatherSources(store, region);
				(void)GatherFloaters(region, wet);
			}
			volume += region.Grid.Volume();
		}
		core::Metrics::SetGauge("water.regions", static_cast<double>(regions.size()));
		core::Metrics::SetGauge("water.region_volume", volume);
	}
}
