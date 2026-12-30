// Round ground: its meshes close on every side of a ball and over cliffs, a way down from
// space never shows a hole, and it is dug, saved and stood on as flat ground is.

#include "terrain/TerrainStreaming.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/planets/PlanetBake.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/RoundGround.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainLevels.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <numbers>
#include <random>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <vector>

TEST_SUITE_ID("engine.scene.terrainplanet");
TEST_TIER("fast");

using namespace engine;
using namespace engine::scene;

namespace {
	std::shared_ptr<const RoundGround>
	BodyOf(const TerrainPlanet &planet, std::shared_ptr<const PlanetMap> map = nullptr) {
		PlanetSet set;
		set.Count = 1;
		set.Bodies[0].Planet = SanitizedPlanet(planet);
		for (size_t axis = 0; axis < 3; ++axis)
			set.Bodies[0].Middle[axis] =
				axis == 0 ? planet.Position.X : (axis == 1 ? planet.Position.Y : planet.Position.Z);
		const std::shared_ptr<const PlanetGround> land = PlanetGround::Make(planet, std::move(map));
		return RoundGround::Make(set, {&land, 1});
	}

	// The axes, the corners of a cube, and some places in between.
	std::vector<PlanetPlace> WaysOut(size_t others) {
		std::vector<PlanetPlace> ways;
		for (const double sign : {-1.0, 1.0})
			for (size_t axis = 0; axis < 3; ++axis) {
				PlanetPlace way{};
				way[axis] = sign;
				ways.push_back(way);
			}
		for (int corner = 0; corner < 8; ++corner)
			ways.push_back(
				{(corner & 1) != 0 ? 1.0 : -1.0,
				 (corner & 2) != 0 ? 1.0 : -1.0,
				 (corner & 4) != 0 ? 1.0 : -1.0}
			);
		std::mt19937 random(7);
		while (ways.size() < 14 + others) {
			const auto part = [&] { return double(random()) / double(std::mt19937::max()) * 2.0 - 1.0; };
			ways.push_back({part(), part(), part()});
		}
		for (PlanetPlace &way : ways) {
			const double length = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
			for (double &part : way)
				part /= length;
		}
		return ways;
	}

	PlanetPlace Along(const PlanetPlace &from, const PlanetPlace &way, double metres) {
		return {from[0] + way[0] * metres, from[1] + way[1] * metres, from[2] + way[2] * metres};
	}

	struct Mended {
		// Edges inside the box that are not walked once each way.
		size_t Open = 0;
		size_t Triangles = 0, Edges = 0, Corners = 0;
		// Triangles that look into the ground.
		size_t Inward = 0;
	};

	// Meshes chunks and counts what does not close within `inside` metres of a place.
	Mended Close(
		const TerrainField &field,
		const std::vector<TerrainChunkKey> &all,
		const std::vector<TerrainChunkKey> &made,
		const PlanetPlace &round,
		double inside
	) {
		using Place = std::array<int64_t, 3>;
		struct Hash {
			size_t operator()(const Place &at) const {
				uint64_t hash = 0;
				for (const int64_t part : at)
					hash = (hash ^ uint64_t(part)) * 0x9E3779B97F4A7C15ull, hash ^= hash >> 29;
				return size_t(hash);
			}
		};
		std::unordered_map<Place, uint32_t, Hash> ids;
		std::vector<Place> places;
		std::unordered_map<uint64_t, int> edges;
		Mended out;
		std::vector<TerrainChunkSurface> meshes(made.size());
		parallel::Jobs::For(made.size(), 1, [&](size_t from, size_t to) {
			for (size_t index = from; index < to; ++index)
				meshes[index] = MeshTerrainChunk(field, made[index], TerrainSurroundingsOf(all, made[index]));
		});
		for (size_t index = 0; index < made.size(); ++index) {
			const TerrainChunkKey &key = made[index];
			const TerrainChunkSurface &mesh = meshes[index];
			const int64_t step = int64_t(1) << key.Level;
			for (size_t at = 0; at < mesh.Indices.size(); at += 3) {
				std::array<Place, 3> corner;
				std::array<uint32_t, 3> id{};
				for (size_t side = 0; side < 3; ++side) {
					const std::array<int16_t, 3> &from = mesh.Vertices[mesh.Indices[at + side]].Position;
					corner[side] = {
						(key.X * 32LL * 256 + from[0]) * step,
						(key.Y * 32LL * 256 + from[1]) * step,
						(key.Z * 32LL * 256 + from[2]) * step
					};
					const auto [found, fresh] = ids.try_emplace(corner[side], uint32_t(ids.size()));
					if (fresh) places.push_back(corner[side]);
					id[side] = found->second;
				}
				if (id[0] == id[1] || id[1] == id[2] || id[0] == id[2]) continue;
				++out.Triangles;
				for (size_t side = 0; side < 3; ++side) {
					const uint32_t from = id[side], to = id[(side + 1) % 3];
					edges[uint64_t(std::min(from, to)) << 32 | std::max(from, to)] += from < to ? 1 : -1;
				}
				const auto along = [&](size_t to) {
					return core::Vector3{
						float(corner[to][0] - corner[0][0]),
						float(corner[to][1] - corner[0][1]),
						float(corner[to][2] - corner[0][2])
					};
				};
				const core::Vector3 normal = UnpackTerrainNormal(mesh.Vertices[mesh.Indices[at]].Normal);
				out.Inward += along(1).Cross(along(2)).Dot(normal) < 0.0f ? 1 : 0;
			}
		}
		const double unit = double(field.VoxelSize) / 256.0;
		for (const auto &[edge, walked] : edges) {
			if (walked == 0) continue;
			const Place &at = places[size_t(edge >> 32)];
			bool in = true;
			for (size_t axis = 0; axis < 3; ++axis)
				in = in && std::abs(double(at[axis]) * unit - round[axis]) < inside;
			out.Open += in ? 1 : 0;
		}
		out.Edges = edges.size();
		out.Corners = places.size();
		return out;
	}

	// Metres along the furthest axis from a place to a chunk of one-metre voxels.
	double AwayFrom(const TerrainChunkKey &key, const PlanetPlace &place) {
		const double side = 32.0 * double(1u << key.Level);
		const std::array<double, 3> low{key.X * side, key.Y * side, key.Z * side};
		double away = 0.0;
		for (size_t axis = 0; axis < 3; ++axis)
			away = std::max({away, low[axis] - place[axis], place[axis] - low[axis] - side});
		return away;
	}

	// How many cells of a chunk the ground passes, by a look at every corner, and in how many of
	// them its mesh has no vertex. Without the cells along its sides, which a neighbour may move.
	std::pair<size_t, size_t>
	LeftOut(const TerrainField &field, const TerrainChunkKey &key, const std::vector<TerrainChunkKey> &all) {
		constexpr int SIDE = 33;
		const double cell = double(1u << key.Level);
		std::vector<bool> under(size_t(SIDE) * SIDE * SIDE), held(under.size());
		const auto of = [](int x, int y, int z) { return (size_t(z) * SIDE + size_t(y)) * SIDE + size_t(x); };
		for (int z = 0; z < SIDE; ++z)
			for (int y = 0; y < SIDE; ++y)
				for (int x = 0; x < SIDE; ++x)
					under[of(x, y, z)] =
						field.Round->DistanceAt(
							{(key.X * 32.0 + x) * cell, (key.Y * 32.0 + y) * cell, (key.Z * 32.0 + z) * cell}
						) < 0.0;
		for (const TerrainVertex &vertex :
			 MeshTerrainChunk(field, key, TerrainSurroundingsOf(all, key)).Vertices) {
			// One on a side of its cell is in both.
			for (int corner = 0; corner < 8; ++corner) {
				const auto in = [&](size_t axis) {
					return std::clamp((int(vertex.Position[axis]) - (corner >> axis & 1)) / 256, 0, 31);
				};
				held[of(in(0), in(1), in(2))] = true;
			}
		}
		size_t cells = 0, missed = 0;
		for (int z = 2; z < 30; ++z)
			for (int y = 2; y < 30; ++y)
				for (int x = 2; x < 30; ++x) {
					int count = 0;
					for (int corner = 0; corner < 8; ++corner)
						count +=
							under[of(x + (corner & 1), y + (corner >> 1 & 1), z + (corner >> 2))] ? 1 : 0;
					if (count == 0 || count == 8) continue;
					++cells;
					missed += held[of(x, y, z)] ? 0 : 1;
				}
		return {cells, missed};
	}

	// Several threads for the length of a test, where the process has none.
	struct Hands {
		Hands() : Mine(parallel::Jobs::WorkerCount() == 0) {
			if (Mine) parallel::Jobs::Start(6);
		}
		~Hands() {
			if (Mine) parallel::Jobs::Stop();
		}
		bool Mine;
	};

	struct World {
		explicit World(const TerrainPlanet &planet) {
			RegisterSceneClasses();
			const ecs::Entity workspace = InstallServices(Store);
			Ground = TerrainInstanceOf(Store);
			Store.GetMutable<Terrain>(Ground)->ViewDistance = 96.0f;
			Store.GetMutable<SmoothTerrain>(Ground)->Smooth = true;
			const ecs::Entity body =
				Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Ball");
			Store.Set(body, planet);
			REQUIRE(Store.SetParent(body, Ground));
			Eye = Store.CreateInstance(ecs::Classes::Find(core::Name("Camera")), "Eye");
			REQUIRE(Store.SetParent(Eye, workspace));
			Store.SetResource(ActiveCamera{Eye});
		}
		void Look(const PlanetPlace &from) {
			Store.GetMutable<Transform>(Eye)->Frame =
				core::CFrame({float(from[0]), float(from[1]), float(from[2])});
		}

		// Ticks until all that the eye wants stands, however long other threads take over it.
		//
		// @return How many cubes were built or taken away.
		size_t Settle() {
			size_t changed = 0;
			const auto end = std::chrono::steady_clock::now() + std::chrono::minutes(3);
			for (;;) {
				REQUIRE(std::chrono::steady_clock::now() < end);
				const size_t now = StreamTerrain(Store);
				changed += now;
				const auto &settled = Store.Resource<detail::TerrainHeightsHeld>()->Settled;
				const core::Vector3 eye = Store.Get<Transform>(Eye)->Frame.Position;
				if (now == 0 && !settled.Viewers.empty() &&
					settled.Source.get() == TerrainSnapshotOf(Store).Volume.get() &&
					settled.Chunks == Store.ComponentMutationVersion(ecs::Components::Of<TerrainChunk>()) &&
					std::abs(settled.Viewers[0][0] - double(eye.X)) < 8.0 &&
					std::abs(settled.Viewers[0][1] - double(eye.Y)) < 8.0 &&
					std::abs(settled.Viewers[0][2] - double(eye.Z)) < 8.0)
					return changed;
				std::this_thread::sleep_for(std::chrono::microseconds(300));
			}
		}

		ecs::Store Store{"terrain-planet"};
		ecs::Entity Ground, Eye;
	};

	using Cubes = std::map<std::tuple<int32_t, int32_t, int32_t>, std::vector<core::Vector3>>;
	Cubes StandsIn(ecs::Store &store) {
		Cubes out;
		store.Each<const TerrainChunk, const EditableMesh, const Transform>(
			[&](ecs::Entity, const TerrainChunk &chunk, const EditableMesh &mesh, const Transform &placed) {
				std::vector<core::Vector3> &all = out[{chunk.X, chunk.Y, chunk.Z}];
				for (const uint32_t index : mesh.Indices)
					all.push_back(placed.Frame.Position + mesh.Positions[index]);
			}
		);
		return out;
	}

	// Whether a line meets a triangle of what stands, and how far along.
	bool Lands(const Cubes &cubes, const core::Vector3 &from, const core::Vector3 &way, float &metres) {
		metres = 1.0e9f;
		for (const auto &[key, corners] : cubes)
			for (size_t at = 0; at + 2 < corners.size(); at += 3) {
				const core::Vector3 one = corners[at + 1] - corners[at], two = corners[at + 2] - corners[at];
				const core::Vector3 across = way.Cross(two);
				const float area = one.Dot(across);
				if (std::abs(area) < 1.0e-9f) continue;
				const core::Vector3 to = from - corners[at];
				const float u = to.Dot(across) / area;
				const core::Vector3 turned = to.Cross(one);
				const float v = way.Dot(turned) / area, far = two.Dot(turned) / area;
				if (u >= -1.0e-4f && v >= -1.0e-4f && u + v <= 1.0002f && far > 0.0f)
					metres = std::min(metres, far);
			}
		return metres < 1.0e8f;
	}
}

namespace {
	struct Kind {
		const char *Name;
		float Radius, Relief;
		// The ways out of its middle that are looked at, of `WaysOut(Others)`: each `Every`th.
		size_t Others, Every;
	};

	// Meshes the ground round an eye 2 m over it on many sides, and holds that it is closed.
	void HoldClosed(const Kind &kind) {
		TerrainPlanet planet;
		planet.Radius = kind.Radius;
		planet.Relief = kind.Relief;
		planet.Position = {1234.5f, -567.25f, 89.0f};
		const std::shared_ptr<const RoundGround> round = BodyOf(planet);
		REQUIRE(round != nullptr);
		const RoundGround::Body &body = round->Bodies().front();
		TerrainField field;
		field.Round = round.get();
		size_t triangles = 0, inward = 0;
		double steepest = 0.0;
		const std::vector<PlanetPlace> ways = WaysOut(kind.Others);
		for (size_t at = 0; at < ways.size(); at += kind.Every) {
			const PlanetPlace &way = ways[at];
			INFO(kind.Name << " at " << way[0] << ", " << way[1] << ", " << way[2]);
			const PlanetPlace eye = Along(body.Middle, way, body.Radius + body.Land->HeightAt(way) + 2.0);
			std::vector<TerrainChunkKey> chunks, near;
			const TerrainReach reach{.Distance = 1.0e9, .Detail = 1.0f, .Round = round.get()};
			SelectTerrainChunks(eye, reach, chunks);
			REQUIRE(!chunks.empty());
			// The nearest levels: their chunks hold all within this of the eye.
			constexpr double MESHED = 200.0, CLOSED = 130.0;
			uint8_t most = 0;
			for (const TerrainChunkKey &key : chunks) {
				if (AwayFrom(key, eye) < MESHED) near.push_back(key), most = std::max(most, key.Level);
			}
			CHECK(most >= 2);
			// Left whole from a level on, the same but for that, and the eye is told what it lacks.
			TerrainReach rough = reach;
			rough.Finest = 3;
			std::vector<TerrainChunkKey> few, wider;
			SelectTerrainChunks(eye, rough, few);
			CHECK(std::ranges::min(few, {}, &TerrainChunkKey::Level).Level == 3);
			std::ranges::copy_if(chunks, std::back_inserter(wider), [](const TerrainChunkKey &key) {
				return key.Level > 3;
			});
			CHECK(std::ranges::includes(few, wider));
			CHECK(std::ranges::count_if(few, [](const TerrainChunkKey &key) {
					  return key.Level > 3;
				  }) == std::ptrdiff_t(wider.size()));
			CHECK(TerrainLevelsBehind(few, eye, reach) == 3);
			// However fast an eye goes by, a body that is far off stays as round as it is.
			const PlanetPlace far = Along(body.Middle, way, body.Radius * 20.0);
			rough.Finest = TERRAIN_LEVELS - 1;
			SelectTerrainChunks(far, rough, few);
			SelectTerrainChunks(far, reach, wider);
			CHECK(few == wider);
			const Mended made = Close(field, chunks, near, eye, CLOSED);
			CHECK(made.Open == 0);
			CHECK(made.Triangles > 15000);
			triangles += made.Triangles;
			inward += made.Inward;
			const PlanetPlace beside{-way[1], way[0], 0.0};
			for (int step = 0; step < 40; ++step) {
				const PlanetPlace one = Along(eye, beside, step * 13.0), two = Along(one, beside, 2.0);
				steepest =
					std::max(steepest, std::abs(round->DistanceAt(two) - round->DistanceAt(one)) / 2.0);
			}
		}
		// The moon has walls a flat height map would not close over.
		if (kind.Relief > 6'000.0f) CHECK(steepest > 1.5);
		INFO(kind.Name << ": " << triangles << " triangles, steepest " << steepest);
		CHECK(inward * 200 < triangles);
	}
}

// What somebody who comes to a place is shown first of all: the ground there as fine as it will ever be, and
// the rest as coarse as one can bear, without a step of two levels anywhere.
TEST_CASE("round ground can be as fine near by as it gets while all else is coarse", "[scene][terrain]") {
	for (const Kind &kind :
		 {Kind{"a planet", 1'000'000.0f, 6'000.0f, 0, 5}, Kind{"a wild moon", 60'000.0f, 12'000.0f, 0, 7}}) {
		TerrainPlanet planet;
		planet.Radius = kind.Radius;
		planet.Relief = kind.Relief;
		const std::shared_ptr<const RoundGround> round = BodyOf(planet);
		REQUIRE(round != nullptr);
		const RoundGround::Body &body = round->Bodies().front();
		for (const double over : {2.0, 120.0}) {
			const PlanetPlace way = WaysOut(0)[kind.Every];
			const PlanetPlace eye = Along(body.Middle, way, body.Radius + body.Land->HeightAt(way) + over);
			INFO(over << " m over " << kind.Name);
			TerrainReach reach{.Distance = 1.0e9, .Round = round.get()};
			std::vector<TerrainChunkKey> all, soon, coarse;
			SelectTerrainChunks(eye, reach, all);
			reach.Near = 200.0;
			SelectTerrainChunks(eye, reach, soon);
			reach.Near = 0.0, reach.Detail = 1.0f;
			SelectTerrainChunks(eye, reach, coarse);
			INFO(all.size() << " chunks, " << soon.size() << " soon, " << coarse.size() << " coarse");
			CHECK(soon.size() * 2 < all.size());
			CHECK(coarse.size() < soon.size());
			for (const TerrainChunkKey &key : all)
				if (AwayFrom(key, eye) <= 200.0) CHECK(std::ranges::binary_search(soon, key));
			// Every chunk beside one is as wide, twice as wide or half as wide.
			size_t steps = 0;
			for (const TerrainChunkKey &one : soon)
				for (const TerrainChunkKey &two : soon) {
					if (two.Level < one.Level + 2) continue;
					bool touch = true;
					const int shift = two.Level - one.Level;
					for (const auto &[small, large] :
						 {std::pair{one.X, two.X}, std::pair{one.Y, two.Y}, std::pair{one.Z, two.Z}})
						touch = touch && small + 1 >= int64_t(large) << shift &&
								small <= int64_t(large + 1) << shift;
					steps += touch ? 1 : 0;
				}
			CHECK(steps == 0);
		}
	}
}

TEST_CASE("round ground closes on a few sides of a ball, over levels and cliffs", "[scene][terrain]") {
	const Hands hands;
	HoldClosed({"a planet", 1'000'000.0f, 6'000.0f, 0, 5});
	HoldClosed({"a wild moon", 60'000.0f, 12'000.0f, 0, 7});
}

TEST_CASE("round ground closes on every side of a ball, over levels and cliffs", "[scene][terrain][slow]") {
	const Hands hands;
	HoldClosed({"a planet", 1'000'000.0f, 6'000.0f, 20, 1});
	HoldClosed({"a wild moon", 60'000.0f, 12'000.0f, 2, 1});
}

namespace {
	// A map has cliffs over the sea, steeper than noise ever is. What a mesh leaves out because its
	// block looked far from the ground is held against a look at every corner.
	//
	// @param map  Of a planet with a radius of 1,000 km.
	// @param most How many of the steepest walls found are looked at.
	void HoldCliffs(const std::shared_ptr<const PlanetMap> &map, size_t most) {
		TerrainPlanet planet;
		planet.Radius = 1'000'000.0f;
		planet.Seed = 3;
		planet.Position = {1234.5f, -567.25f, 89.0f};
		REQUIRE(map != nullptr);
		const std::shared_ptr<const RoundGround> round = BodyOf(planet, map);
		REQUIRE(round != nullptr);
		const RoundGround::Body &body = round->Bodies().front();
		TerrainField field;
		field.Round = round.get();

		// The steepest of many shores: between a place on land and one in the sea there is one.
		struct Wall {
			double Steep = 0.0;
			PlanetPlace Way{};
		};
		const auto unit = [](PlanetPlace way) {
			const double length = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
			for (double &part : way)
				part /= length;
			return way;
		};
		std::vector<Wall> walls(12'000);
		parallel::Jobs::For(walls.size(), 64, [&](size_t from, size_t to) {
			for (size_t at = from; at < to; ++at) {
				std::mt19937 random(uint32_t(at) * 2654435761u + 5);
				const auto part = [&] { return double(random()) / double(std::mt19937::max()) * 2.0 - 1.0; };
				PlanetPlace land = unit({part(), part(), part()});
				PlanetPlace sea = unit(Along(land, {part(), part(), part()}, 0.1));
				if (body.Land->HeightAt(land) < body.Land->HeightAt(sea)) std::swap(land, sea);
				if (body.Land->HeightAt(land) < 1.0 || body.Land->HeightAt(sea) > -1.0) continue;
				for (int half = 0; half < 24; ++half) {
					const PlanetPlace middle = unit({land[0] + sea[0], land[1] + sea[1], land[2] + sea[2]});
					(body.Land->HeightAt(middle) > 1.0 ? land : sea) = middle;
				}
				const PlanetPlace up = unit(Along(land, sea, -1.0));
				for (int step = 0; step < 24; ++step) {
					const PlanetPlace one = unit(Along(land, up, step * 2.0 / body.Radius)),
									  two = unit(Along(land, up, (step + 1) * 2.0 / body.Radius));
					const double steep = (body.Land->HeightAt(two) - body.Land->HeightAt(one)) / 2.0;
					if (steep > walls[at].Steep) walls[at] = {steep, one};
				}
			}
		});
		std::ranges::partial_sort(
			walls, walls.begin() + ptrdiff_t(most), std::ranges::greater{}, &Wall::Steep
		);
		size_t looked = 0, left = 0;
		for (size_t at = 0; at < most; ++at) {
			const PlanetPlace &way = walls[at].Way;
			INFO("a wall of " << walls[at].Steep << " at " << way[0] << ", " << way[1] << ", " << way[2]);
			const PlanetPlace eye = Along(body.Middle, way, body.Radius + body.Land->HeightAt(way) + 2.0);
			std::vector<TerrainChunkKey> chunks, near;
			SelectTerrainChunks(eye, {.Distance = 1.0e9, .Detail = 0.5f, .Round = round.get()}, chunks);
			for (const TerrainChunkKey &key : chunks)
				if (AwayFrom(key, eye) < 60.0) near.push_back(key);
			const Mended made = Close(field, chunks, near, eye, 35.0);
			CHECK(made.Open == 0);
			CHECK(made.Triangles > 5'000);
			for (const TerrainChunkKey &key : near) {
				if (AwayFrom(key, eye) > 25.0) continue;
				const auto [cells, missed] = LeftOut(field, key, chunks);
				looked += cells, left += missed;
			}
		}
		INFO(looked << " cells with ground, " << left << " left out, the steepest wall " << walls[0].Steep);
		CHECK(left == 0);
		CHECK(looked > most * 5'000);
		CHECK(walls[most - 1].Steep > 1.5);
	}
}

TEST_CASE(
	"the steepest cliff of a planet with a map closes, and none of its ground is left out", "[scene][terrain]"
) {
	const Hands hands;
	// Hard rock, now high and now low.
	PlanetMapAbout about;
	about.Lowest = -4'000.0f, about.Highest = 4'000.0f;
	std::vector<PlanetCell> cells(size_t(PlanetMap::FACES) * about.Side * about.Side);
	std::mt19937 random(3);
	for (PlanetCell &cell : cells) {
		cell.Height = uint16_t(random() % 65'536);
		cell.Water = cell.Height < 32'768 ? PlanetCell::SEA : PlanetCell::NO_WATER;
		cell.Way = 15 << 4 | PlanetCell::NOWHERE;
	}
	HoldCliffs(PlanetMap::Make(about, std::move(cells)), 1);
}

TEST_CASE(
	"the cliffs of a planet with a map close, and none of their ground is left out", "[scene][terrain][slow]"
) {
	const Hands hands;
	TerrainPlanet planet;
	planet.Seed = 3;
	PlanetBakeOptions small;
	small.Side = 128, small.Samples = 12'000;
	HoldCliffs(BakePlanet(planet, small), 10);
}

TEST_CASE("a ball is one closed skin, and one with a tunnel through it a ring", "[scene][terrain]") {
	const Hands hands;
	TerrainPlanet planet;
	planet.Radius = 500.0f;
	planet.Relief = 12.0f;
	planet.Position = {40.0f, -30.0f, 25.0f};
	World world(planet);
	const PlanetPlace middle{40.0, -30.0, 25.0};
	const TerrainSnapshot whole = TerrainSnapshotOf(world.Store);
	REQUIRE(whole.Round != nullptr);
	const auto skin = [&](const TerrainSnapshot &ground, const PlanetPlace &eye) {
		const TerrainField field = ground.Field();
		std::vector<TerrainChunkKey> chunks;
		const auto edited = [&](const TerrainChunkKey &key) {
			const int32_t side = TERRAIN_CHUNK_CELLS << key.Level, round = 2 << key.Level;
			return ground.Volume->Touches(
				{key.X * side - round, key.Y * side - round, key.Z * side - round},
				{(key.X + 1) * side + round, (key.Y + 1) * side + round, (key.Z + 1) * side + round}
			);
		};
		SelectTerrainChunks(
			eye, {.Distance = 1.0e9, .Detail = 1.0f, .Round = ground.Round.get(), .Edited = edited}, chunks
		);
		const Mended made = Close(field, chunks, chunks, middle, 1.0e9);
		CHECK(made.Open == 0);
		CHECK(made.Triangles > 5000);
		return int64_t(made.Corners) - int64_t(made.Edges) + int64_t(made.Triangles);
	};
	// Corners less edges and faces: two for a ball, none for a ring.
	CHECK(skin(whole, {40.0, 480.0, 25.0}) == 2);

	for (double along = -540.0; along <= 540.0; along += 12.0)
		REQUIRE(EditTerrain(
			world.Store,
			{.Kind = TerrainEditKind::Subtract, .Centre = {40.0 + along, -30.0, 25.0}, .Extent = {14, 14, 14}}
		));
	const TerrainSnapshot dug = TerrainSnapshotOf(world.Store);
	CHECK(dug.Recipe == whole.Recipe);
	CHECK(skin(dug, {40.0, 480.0, 25.0}) == 0);
	CHECK(skin(dug, {40.0, -30.0, 25.0}) == 0);
	std::array<double, 3> hit{};
	CHECK_FALSE(TerrainHit(dug, {-700.0, -30.0, 25.0}, {1, 0, 0}, 1500.0, hit));
	REQUIRE(TerrainHit(whole, {-700.0, -30.0, 25.0}, {1, 0, 0}, 1500.0, hit));
	CHECK(std::abs(TerrainDistanceAt(whole.Field(), hit)) < 0.05f);
	// The wall of the tunnel, from the middle of the ball, and out of it again.
	REQUIRE(TerrainHit(dug, middle, {0, 1, 0}, 1500.0, hit));
	CHECK(hit[1] == Catch::Approx(-30.0 + 13.0).margin(2.0));
	REQUIRE(TerrainHit(dug, {40.0, 900.0, 25.0}, {0, -1, 0}, 1500.0, hit));
	CHECK(hit[1] > 440.0);

	// What stands in the tunnel stands on the side away from the middle.
	RoundFooting footing;
	REQUIRE(RoundFootingAt(dug, {40.0, 700.0, 25.0}, footing));
	CHECK(footing.Place[1] == Catch::Approx(hit[1]).margin(0.1));
	CHECK(footing.Up.Y > 0.999f);

	// Saved and sent, and back.
	core::ByteWriter saved;
	REQUIRE(world.Store.Save(saved));
	ecs::Store restored("terrain-planet-restored");
	core::ByteReader loader(saved.Bytes());
	REQUIRE(restored.Load(loader));
	const TerrainSnapshot again = TerrainSnapshotOf(restored);
	std::vector<TerrainBrickKey> changed;
	ChangedTerrainBricks(*dug.Volume, *again.Volume, changed);
	CHECK(changed.empty());
	CHECK(again.Recipe == dug.Recipe);
	CHECK_FALSE(TerrainHit(again, {-700.0, -30.0, 25.0}, {1, 0, 0}, 1500.0, hit));

	// Put back, nothing is left of it.
	std::vector<TerrainPlacedBrick> none(dug.Volume->Bricks().begin(), dug.Volume->Bricks().end());
	for (TerrainPlacedBrick &brick : none)
		brick.Brick = nullptr, brick.Signature = 0;
	REQUIRE(SetTerrainBricks(world.Store, none));
	const TerrainSnapshot filled = TerrainSnapshotOf(world.Store);
	CHECK(filled.Volume->Empty());
	CHECK(skin(filled, {40.0, 480.0, 25.0}) == 2);
	CHECK(world.Store.CountMatching<TerrainRegion>() == 0);
}

TEST_CASE("brushes do on the side of a planet what they do on a hill", "[scene][terrain]") {
	TerrainPlanet planet;
	planet.Radius = 20'000.0f;
	planet.Relief = 300.0f;
	planet.Position = {};
	World world(planet);
	for (const PlanetPlace &way : WaysOut(4)) {
		INFO(way[0] << ", " << way[1] << ", " << way[2]);
		RoundFooting before, after;
		const auto stands = [&](RoundFooting &out) {
			return RoundFootingAt(TerrainSnapshotOf(world.Store), Along({}, way, 21'000.0), out);
		};
		REQUIRE(stands(before));
		CHECK(
			before.Altitude ==
			Catch::Approx(TerrainSnapshotOf(world.Store).Round->Bodies()[0].Land->HeightAt(way)).margin(0.6)
		);
		REQUIRE(EditTerrain(world.Store, {.Centre = before.Place, .Extent = {9, 9, 9}, .Material = 5}));
		REQUIRE(stands(after));
		CHECK(after.Altitude == Catch::Approx(before.Altitude + 9.0).margin(0.5));
		CHECK(after.Material == 5);
		REQUIRE(EditTerrain(
			world.Store, {.Kind = TerrainEditKind::Subtract, .Centre = before.Place, .Extent = {12, 12, 12}}
		));
		REQUIRE(stands(after));
		CHECK(after.Altitude == Catch::Approx(before.Altitude - 12.0).margin(0.8));
		REQUIRE(EditTerrain(
			world.Store, {.Kind = TerrainEditKind::Flatten, .Centre = before.Place, .Extent = {40, 40, 40}}
		));
		REQUIRE(stands(after));
		CHECK(after.Altitude == Catch::Approx(before.Altitude).margin(1.0));
		CHECK(after.Normal.Dot(after.Up) > 0.99f);
		REQUIRE(EditTerrain(
			world.Store, {.Kind = TerrainEditKind::Smooth, .Centre = before.Place, .Extent = {20, 20, 20}}
		));
		REQUIRE(stands(after));
		CHECK(after.Altitude == Catch::Approx(before.Altitude).margin(1.5));
	}
	// Flat ground is not there beside a planet.
	Terrain &recipe = *world.Store.GetMutable<Terrain>(world.Ground);
	const uint64_t was = TerrainSnapshotOf(world.Store).Recipe;
	recipe.Enabled = true;
	const TerrainSnapshot now = TerrainSnapshotOf(world.Store);
	CHECK(now.Height == nullptr);
	CHECK(now.Recipe == was);
	TerrainFooting flat;
	CHECK_FALSE(TerrainFootingAt(now, 0.0, 0.0, flat));
}

TEST_CASE("on the way down from space the chosen chunks hold all that is seen", "[scene][terrain]") {
	TerrainPlanet planet;
	const std::shared_ptr<const RoundGround> round = BodyOf(planet);
	const RoundGround::Body &body = round->Bodies().front();
	const std::vector<PlanetPlace> ways = WaysOut(1);
	std::mt19937 random(11);
	const auto part = [&] { return double(random()) / double(std::mt19937::max()) * 2.0 - 1.0; };
	size_t largest = 0, seen = 0;
	std::vector<TerrainChunkKey> chunks, last;
	PlanetPlace before{};
	for (const PlanetPlace &way : {ways[4], ways[10], ways[14]}) {
		const double land = body.Radius + body.Land->HeightAt(way);
		last.clear();
		for (double over = 2'316'000.0; over >= 2.0;
			 over = over > 2.0 && over * 0.8 < 2.0 ? 2.0 : over * 0.8) {
			INFO(over << " m over the ground");
			const PlanetPlace eye = Along(body.Middle, way, land + over);
			const TerrainReach reach{.Distance = 1.0e9, .Round = round.get()};
			SelectTerrainChunks(eye, reach, chunks);
			largest = std::max(largest, chunks.size());
			REQUIRE(!chunks.empty());
			CHECK(TerrainLevelsBehind(chunks, eye, reach) == 0);
			// A set from a quarter of a finest chunk away is no worse than it says.
			if (!last.empty()) CHECK(TerrainLevelsBehind(last, eye, reach) <= 2);
			last = chunks, before = eye;
			const auto holds = [&](const PlanetPlace &place) {
				size_t found = 0;
				for (uint8_t level = 0; level < TERRAIN_LEVELS; ++level) {
					const double side = 32.0 * double(1u << level);
					const auto cell = [&](double at) { return int32_t(std::floor(at / side)); };
					found +=
						std::ranges::binary_search(
							chunks, TerrainChunkKey{cell(place[0]), cell(place[1]), cell(place[2]), level}
						)
							? 1
							: 0;
				}
				return found;
			};
			CHECK(holds(Along(body.Middle, way, land)) == 1);
			// Where lines from the eye meet the ground, from under it out to the horizon.
			for (int line = 0; line < 24; ++line) {
				const double horizon = std::asin(std::min((body.Radius + 4000.0) / (land + over), 1.0));
				const double tilt = horizon * std::sqrt(double(line) / 23.0);
				PlanetPlace aside{part(), part(), part()};
				const double inward = aside[0] * way[0] + aside[1] * way[1] + aside[2] * way[2];
				aside = Along(aside, way, -inward);
				const double length =
					std::sqrt(aside[0] * aside[0] + aside[1] * aside[1] + aside[2] * aside[2]);
				if (length < 0.05) continue;
				const PlanetPlace look =
					Along(Along({}, way, -std::cos(tilt)), aside, std::sin(tilt) / length);
				// The ground is met where the distance to it runs out, in steps it allows.
				double far = 0.0;
				for (int step = 0; step < 4000; ++step) {
					const double left = round->DistanceAt(Along(eye, look, far));
					if (left < 0.01 + far * 1.0e-7 || far > 6.0e6) break;
					far += left * 0.5;
				}
				if (far > 6.0e6) continue;
				const PlanetPlace place = Along(eye, look, far);
				if (round->DistanceAt(place) > 1.0) continue;
				++seen;
				CHECK(holds(place) == 1);
			}
			// Neighbours are never more than a level apart, or a crack would open.
			for (const TerrainChunkKey &key : chunks)
				for (int side = 0; side < 6; ++side) {
					TerrainChunkKey beside = key;
					(side / 2 == 0	 ? beside.X
					 : side / 2 == 1 ? beside.Y
									 : beside.Z) += side % 2 == 0 ? -1 : 1;
					for (uint8_t up = 2; key.Level + up < TERRAIN_LEVELS; ++up)
						if (std::ranges::binary_search(
								chunks,
								TerrainChunkKey{
									beside.X >> up, beside.Y >> up, beside.Z >> up, uint8_t(key.Level + up)
								}
							))
							FAIL_CHECK("two chunks side by side are " << int(up) << " levels apart");
				}
			if (over == 2.0) break;
		}
	}
	INFO(largest << " chunks at most, " << seen << " places seen");
	CHECK(largest < 10'000);
	CHECK(seen > 1500);
}

TEST_CASE("the cubes round somebody on a planet are solid, whoever works them out", "[scene][terrain]") {
	TerrainPlanet planet;
	planet.Radius = 3'000.0f;
	planet.Relief = 60.0f;
	planet.Position = {500.0f, 0.0f, -300.0f};
	const PlanetPlace middle{500.0, 0.0, -300.0};
	const std::vector<PlanetPlace> ways = WaysOut(3);
	const auto walk = [&] {
		World world(planet);
		std::vector<Cubes> out;
		for (size_t place = 0; place < ways.size(); place += 4) {
			const PlanetPlace &way = ways[place];
			const double land =
				3'000.0 + TerrainSnapshotOf(world.Store).Round->Bodies()[0].Land->HeightAt(way);
			INFO("side " << place);
			world.Look(Along(middle, way, land + 3.0));
			(void)world.Settle();
			Cubes stands = StandsIn(world.Store);
			CHECK(stands.size() >= 9);
			CHECK(stands.size() <= 512);
			// It is where the ground is, under the eye and some way round it.
			PlanetPlace beside{-way[1], way[0], 0.0};
			if (std::abs(way[2]) > 0.9) beside = {0.0, -way[2], way[1]};
			for (const double off : {0.0, 20.0, -45.0}) {
				const PlanetPlace from = Along(Along(middle, way, land + 25.0), beside, off);
				const PlanetPlace up = TerrainSnapshotOf(world.Store).Round->UpAt(from);
				const core::Vector3 down{float(-up[0]), float(-up[1]), float(-up[2])};
				std::array<double, 3> hit{};
				REQUIRE(TerrainHit(TerrainSnapshotOf(world.Store), from, down, 80.0, hit));
				float metres = 0.0f;
				REQUIRE(Lands(stands, {float(from[0]), float(from[1]), float(from[2])}, down, metres));
				const double wanted = std::hypot(hit[0] - from[0], hit[1] - from[1], hit[2] - from[2]);
				CHECK(double(metres) == Catch::Approx(wanted).margin(0.35));
			}
			// A hole opens under the eye, and only its cubes are made again.
			REQUIRE(EditTerrain(
				world.Store,
				{.Kind = TerrainEditKind::Subtract, .Centre = Along(middle, way, land), .Extent = {8, 8, 8}}
			));
			const size_t built = world.Settle();
			CHECK(built >= 1);
			CHECK(built <= 24);
			const Cubes dug = StandsIn(world.Store);
			const PlanetPlace from = Along(middle, way, land + 3.0);
			float metres = 0.0f;
			REQUIRE(Lands(
				dug,
				{float(from[0]), float(from[1]), float(from[2])},
				{float(-way[0]), float(-way[1]), float(-way[2])},
				metres
			));
			CHECK(metres == Catch::Approx(11.0f).margin(0.8f));
			out.push_back(std::move(stands));
			out.push_back(dug);
			// Then nothing is left to do.
			CHECK(StreamTerrain(world.Store) == 0);
		}
		return out;
	};
	const bool idle = parallel::Jobs::WorkerCount() == 0;
	const std::vector<Cubes> one = walk();
	if (idle) parallel::Jobs::Start(5);
	const std::vector<Cubes> many = walk();
	if (idle) parallel::Jobs::Stop();
	CHECK((one == many));
}

TEST_CASE("a hole in a planet opens under the feet a call later, whoever works it out", "[scene][terrain]") {
	TerrainPlanet planet;
	planet.Radius = 3'000.0f;
	planet.Relief = 60.0f;
	planet.Position = {};
	const PlanetPlace way = WaysOut(1)[14];
	// What stands after each call, of one hole and then of one a call.
	const auto dig = [&] {
		World world(planet);
		const double land = 3'000.0 + TerrainSnapshotOf(world.Store).Round->Bodies()[0].Land->HeightAt(way);
		// A camera would wait for nobody's thread. Somebody who stands there does.
		const PlanetPlace from = Along({}, way, land + 3.0);
		const ecs::Entity root = world.Store.Create(), somebody = world.Store.Create();
		world.Store.Set(root, Transform{core::CFrame({float(from[0]), float(from[1]), float(from[2])})});
		world.Store.Set(somebody, Character{.Root = root, .Humanoid = {}});
		world.Store.Set(somebody, RosterMember{});
		world.Look(from);
		(void)world.Settle();
		std::vector<Cubes> out{StandsIn(world.Store)};
		const auto hole = [&](double deep) {
			REQUIRE(EditTerrain(
				world.Store,
				{.Kind = TerrainEditKind::Subtract,
				 .Centre = Along({}, way, land - deep),
				 .Extent = {2, 2, 2}}
			));
			(void)StreamTerrain(world.Store);
			out.push_back(StandsIn(world.Store));
		};
		hole(0.0);
		CHECK(StreamTerrain(world.Store) > 0);
		out.push_back(StandsIn(world.Store));
		CHECK((out[1] == out[0]));
		CHECK((out[2] != out[1]));
		// The old cube goes once the new one is solid.
		(void)StreamTerrain(world.Store);
		out.push_back(StandsIn(world.Store));
		const core::Vector3 down{float(-way[0]), float(-way[1]), float(-way[2])};
		float metres = 0.0f;
		REQUIRE(Lands(out[3], {float(from[0]), float(from[1]), float(from[2])}, down, metres));
		CHECK(metres == Catch::Approx(5.0f).margin(0.5f));
		// Whoever digs on and on does not wait for the last hole.
		size_t moved = 0;
		for (int call = 1; call <= 12; ++call) {
			hole(call * 0.5);
			moved += out.back() != out[out.size() - 2] ? 1 : 0;
		}
		CHECK(moved >= 6);
		(void)world.Settle();
		out.push_back(StandsIn(world.Store));
		REQUIRE(Lands(out.back(), {float(from[0]), float(from[1]), float(from[2])}, down, metres));
		CHECK(metres == Catch::Approx(11.0f).margin(0.5f));
		return out;
	};
	const bool idle = parallel::Jobs::WorkerCount() == 0;
	const std::vector<Cubes> one = dig();
	if (idle) parallel::Jobs::Start(5);
	const std::vector<Cubes> many = dig();
	if (idle) parallel::Jobs::Stop();
	CHECK((one == many));
}

TEST_CASE("a camera that flies over a planet waits for no ground, and somebody does", "[scene][terrain]") {
	const Hands hands;
	TerrainPlanet planet;
	planet.Radius = 3'000.0f;
	planet.Relief = 60.0f;
	planet.Position = {};
	World world(planet);
	const TerrainSnapshot ground = TerrainSnapshotOf(world.Store);
	const auto over = [&](double angle, double height) {
		const PlanetPlace way{std::sin(angle), std::cos(angle), 0.0};
		return Along({}, way, 3'000.0 + ground.Round->Bodies()[0].Land->HeightAt(way) + height);
	};
	const auto held = [&] { return world.Store.Resource<detail::TerrainHeightsHeld>()->Settled.Standing; };
	const auto lands = [&](const PlanetPlace &from) {
		const PlanetPlace up = ground.Round->UpAt(from);
		float metres = 0.0f;
		return Lands(
			StandsIn(world.Store),
			{float(from[0]), float(from[1]), float(from[2])},
			{float(-up[0]), float(-up[1]), float(-up[2])},
			metres
		);
	};

	// Too fast to stand on anything: nothing is begun, or what was begun is let go of.
	for (int tick = 0; tick < 60; ++tick) {
		world.Look(over(tick * 0.02, 20.0));
		CHECK(StreamTerrain(world.Store) == 0);
	}
	CHECK(StandsIn(world.Store).empty());

	// At a walk's pace and then still, no tick builds more than a few cubes, and all come.
	size_t most = 0;
	double angle = 1.2;
	for (int tick = 0; tick < 200; ++tick) {
		angle += 2.0 / 3'000.0;
		world.Look(over(angle, 20.0));
		const size_t before = StandsIn(world.Store).size();
		(void)StreamTerrain(world.Store);
		const size_t after = StandsIn(world.Store).size();
		most = std::max(most, after - std::min(before, after));
		// Now and then many are done at once.
		std::this_thread::sleep_for(std::chrono::milliseconds(tick % 50 == 49 ? 300 : 1));
	}
	CHECK(most <= 2);
	(void)world.Settle();
	CHECK(lands(over(angle, 20.0)));
	const size_t stood = held();
	CHECK(stood >= 9);

	// Gone far off, the old ground goes a few cubes at a time and none is left.
	for (int tick = 0; tick < 40; ++tick) {
		world.Look(over(angle + 0.5, 5'000.0));
		CHECK(StreamTerrain(world.Store) <= 32);
	}
	CHECK(StandsIn(world.Store).empty());

	// Somebody far from the camera has ground the moment they are there, whatever it does.
	const PlanetPlace feet = over(-0.8, 1.0);
	const ecs::Entity root = world.Store.Create();
	world.Store.Set(root, Transform{core::CFrame({float(feet[0]), float(feet[1]), float(feet[2])})});
	const ecs::Entity somebody = world.Store.Create();
	world.Store.Set(somebody, Character{.Root = root, .Humanoid = {}});
	world.Store.Set(somebody, RosterMember{});
	world.Look(over(1.0, 20.0));
	CHECK(StreamTerrain(world.Store) != 0);
	CHECK(lands(feet));
	// A camera beside them asks for nothing more.
	(void)world.Settle();
	world.Look(over(-0.8, 6.0));
	(void)StreamTerrain(world.Store);
	CHECK(lands(feet));
}
