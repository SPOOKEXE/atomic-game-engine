// The chunks shown are always those a fresh start would show, however the eye and
// the brush got there, and none is let go while it is shown.

#include "terrain/TerrainChunks.hpp"

#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <thread>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.terrainchunks");

namespace {
	float Dunes(uint64_t, double x, double z) {
		return float(std::sin(x * 0.021) * std::cos(z * 0.017));
	}

	// Land some kilometres wide, that crosses chunks at many heights.
	float Swells(uint64_t, double x, double z) {
		return float(0.6 * std::sin(x * 0.0003) * std::cos(z * 0.00023) + 0.3);
	}

	struct Workers {
		Workers() {
			parallel::Jobs::Start(4);
		}
		~Workers() {
			parallel::Jobs::Stop();
		}
	};

	// Stands in for the device: keeps each placed mesh until it is dropped.
	struct Places {
		std::map<uint32_t, scene::TerrainChunkSurface> Kept;
		uint32_t Next = 1;

		void Frame(TerrainChunks &chunks, const TerrainChunks::Request &request, size_t most) {
			chunks.Update(request);
			Drop(chunks);
			const size_t count = std::min(most, chunks.Waiting().size());
			for (size_t index = 0; index < count; ++index) {
				TerrainChunks::Chunk &chunk = *chunks.Waiting()[index];
				chunk.FirstVertex = Next++;
				Kept.emplace(chunk.FirstVertex, chunk.Surface);
			}
			chunks.Place(count);
			std::this_thread::sleep_for(std::chrono::microseconds(200));
		}
		void Drop(auto &chunks) {
			for (const TerrainChunks::Chunk &gone : chunks.TakeDropped())
				CHECK(Kept.erase(gone.FirstVertex) == 1);
		}
		void Settle(TerrainChunks &chunks, const TerrainChunks::Request &request) {
			// Time and not frames: on a busy machine the meshing threads get few turns, however
			// often this one looks.
			const auto end = std::chrono::steady_clock::now() + std::chrono::minutes(5);
			do {
				Frame(chunks, request, 1000);
				REQUIRE(std::chrono::steady_clock::now() < end);
			} while (!chunks.Settled());
		}
	};

	// Whether two sets show the same meshes in the same places.
	bool SameShown(
		const TerrainChunks &one, const Places &ofOne, const TerrainChunks &other, const Places &ofOther
	) {
		const auto sorted = [](const TerrainChunks &chunks) {
			std::vector<const TerrainChunks::Chunk *> rows(chunks.Shown().begin(), chunks.Shown().end());
			std::ranges::sort(rows, {}, [](const TerrainChunks::Chunk *chunk) { return chunk->Key; });
			return rows;
		};
		const auto left = sorted(one), right = sorted(other);
		if (left.size() != right.size()) return false;
		for (size_t index = 0; index < left.size(); ++index) {
			if (!(left[index]->Key == right[index]->Key)) return false;
			const scene::TerrainChunkSurface &a = ofOne.Kept.at(left[index]->FirstVertex);
			const scene::TerrainChunkSurface &b = ofOther.Kept.at(right[index]->FirstVertex);
			if (a.Indices != b.Indices || a.Vertices.size() != b.Vertices.size()) return false;
			if (std::memcmp(
					a.Vertices.data(), b.Vertices.data(), a.Vertices.size() * sizeof(a.Vertices[0])
				) != 0)
				return false;
		}
		return true;
	}
}

TEST_CASE("walking and digging end at the chunks a fresh start has", "[render][terrain]") {
	Workers workers;
	scene::RegisterSceneClasses();
	scene::RegisterTerrainGenerator(core::Name("terrain_chunks.Dunes"), Dunes);
	ecs::Store store{"terrain-chunks"};
	scene::InstallServices(store);
	{
		auto &recipe = *store.GetMutable<scene::Terrain>(scene::TerrainInstanceOf(store));
		recipe.Generator = core::Name("terrain_chunks.Dunes");
		recipe.VerticalExtent = 18.0f;
		recipe.Enabled = true;
		store.GetMutable<scene::SmoothTerrain>(scene::TerrainInstanceOf(store))->Smooth = true;
	}
	std::array<double, 3> eye{0.0, 30.0, 0.0};
	const auto request = [&] {
		return TerrainChunks::Request{scene::TerrainSnapshotOf(store), eye, 300.0, 1.0f};
	};
	const auto brush = [&](scene::TerrainEditKind kind, double x, double y, double z, float size) {
		REQUIRE(scene::EditTerrain(store, {.Kind = kind, .Centre = {x, y, z}, .Extent = {size, size, size}}));
	};
	TerrainChunks chunks;
	Places places;
	const auto asFresh = [&] {
		places.Settle(chunks, request());
		TerrainChunks fresh;
		Places ofFresh;
		ofFresh.Settle(fresh, request());
		REQUIRE(fresh.Shown().size() > 20);
		return SameShown(chunks, places, fresh, ofFresh);
	};
	CHECK(asFresh());

	// Steps, jumps and dabs, with few frames between them, so sets are given up at
	// every stage.
	for (int round = 0; round < 3; ++round) {
		for (int step = 0; step < 46; ++step) {
			eye[0] += step % 17 == 0 ? 90.0 : 3.0;
			eye[2] += step % 23 == 0 ? -70.0 : 1.0;
			if (step % 5 == 0)
				brush(
					step % 2 == 0 ? scene::TerrainEditKind::Subtract : scene::TerrainEditKind::Add,
					eye[0] + 20.0,
					step % 3 == 0 ? 0.0 : 8.0,
					eye[2] + double(step % 7) * 4.0,
					float(3 + step % 4)
				);
			places.Frame(chunks, request(), step % 3 == 0 ? 0 : 3);
			// What is shown is held by the device.
			REQUIRE(std::ranges::all_of(chunks.Shown(), [&](const TerrainChunks::Chunk *chunk) {
				return places.Kept.contains(chunk->FirstVertex);
			}));
		}
		INFO("round " << round);
		CHECK(asFresh());
		// A dab on ground that stands still.
		brush(scene::TerrainEditKind::Subtract, eye[0] + 6.0, 2.0, eye[2] + 9.0, 5.0f);
		CHECK(asFresh());
	}

	// Taking the edits away again gives back the ground as it grew.
	const scene::TerrainSnapshot edited = scene::TerrainSnapshotOf(store);
	std::vector<scene::TerrainPlacedBrick> undone;
	for (const scene::TerrainPlacedBrick &brick : edited.Volume->Bricks())
		undone.push_back({brick.Key, nullptr, 0});
	REQUIRE(undone.size() > 40);
	REQUIRE(scene::SetTerrainBricks(store, undone));
	CHECK(asFresh());
	CHECK(scene::TerrainSnapshotOf(store).Volume->Bricks().empty());

	// A flight that never stops leaves no trail of chunks behind it, however few of its sets
	// are shown.
	{
		size_t most = 0;
		const size_t shown = chunks.Shown().size();
		for (int frame = 0; frame < 600; ++frame) {
			eye[0] += 9.0;
			places.Frame(chunks, request(), 1000);
			most = std::max(most, places.Kept.size());
		}
		INFO(shown << " chunks are shown and " << most << " were kept at once");
		CHECK(most < shown * 4);
		CHECK(asFresh());
	}

	// Nothing is kept for good: only what is shown is left on the device.
	for (int frame = 0; frame < 200; ++frame)
		places.Frame(chunks, request(), 1000);
	places.Drop(chunks);
	CHECK(places.Kept.size() == chunks.Shown().size());
}

// Play in Studio shows the server's ground and a player's in one picture.
TEST_CASE("views of the same ground share its chunks", "[render][terrain]") {
	Workers workers;
	scene::RegisterSceneClasses();
	scene::RegisterTerrainGenerator(core::Name("terrain_chunks.Dunes"), Dunes);
	const auto prepare = [](ecs::Store &store) {
		scene::InstallServices(store);
		auto &recipe = *store.GetMutable<scene::Terrain>(scene::TerrainInstanceOf(store));
		recipe.Generator = core::Name("terrain_chunks.Dunes");
		recipe.VerticalExtent = 18.0f;
		recipe.Enabled = true;
		store.GetMutable<scene::SmoothTerrain>(scene::TerrainInstanceOf(store))->Smooth = true;
	};
	ecs::Store server{"terrain-chunks-server"}, player{"terrain-chunks-player"};
	prepare(server);
	prepare(player);
	const auto request = [](ecs::Store &store, double x = 0.0) {
		return TerrainChunks::Request{scene::TerrainSnapshotOf(store), {x, 30.0, 0.0}, 300.0, 1.0f};
	};
	const auto places = [](const TerrainChunks &chunks) {
		std::set<uint32_t> out;
		for (const TerrainChunks::Chunk *const chunk : chunks.Shown())
			out.insert(chunk->FirstVertex);
		return out;
	};

	TerrainChunkPool pool;
	Places device;
	TerrainChunks first(pool);
	device.Settle(first, request(server));
	REQUIRE(first.Shown().size() > 20);

	// Whoever comes second sends nothing, and shows what the first does.
	const uint32_t sent = device.Next;
	auto second = std::make_unique<TerrainChunks>(pool);
	device.Settle(*second, request(player));
	CHECK(device.Next == sent);
	CHECK(places(*second) == places(first));
	CHECK(second->ShownSerial() != first.ShownSerial());

	// One digs. The other keeps its ground, and only what was touched is sent.
	REQUIRE(
		scene::EditTerrain(
			player,
			{.Kind = scene::TerrainEditKind::Subtract,
			 .Centre = {4.0, 2.0, 4.0},
			 .Extent = {5.0f, 5.0f, 5.0f}}
		)
	);
	const std::set<uint32_t> whole = places(first);
	device.Settle(*second, request(player));
	CHECK(device.Next > sent);
	CHECK(device.Next - sent < whole.size() / 2);
	device.Settle(first, request(server));
	CHECK(places(first) == whole);
	CHECK(places(*second) != whole);
	{
		TerrainChunks alone;
		Places ofAlone;
		ofAlone.Settle(alone, request(player));
		CHECK(SameShown(*second, device, alone, ofAlone));
	}

	// One goes, and takes along only what the other does not show.
	second->Retire();
	CHECK(second->Shown().empty());
	second.reset();
	for (int frame = 0; frame < 50; ++frame)
		device.Frame(first, request(server), 1000);
	CHECK(places(first) == whole);
	CHECK(device.Kept.size() == whole.size());

	// One goes in the middle of its work, for ground both want. Nobody misses a chunk, and
	// what nobody wants any more is neither meshed nor kept.
	{
		TerrainChunks passing(pool);
		for (int frame = 0; frame < 6; ++frame) {
			device.Frame(passing, request(server, 2000.0), 1);
			device.Frame(first, request(server, frame < 3 ? 0.0 : 2000.0), 1);
		}
		passing.Retire();
	}
	device.Settle(first, request(server, 2000.0));
	{
		TerrainChunks alone;
		Places ofAlone;
		ofAlone.Settle(alone, request(server, 2000.0));
		CHECK(SameShown(first, device, alone, ofAlone));
	}
	first.Retire();
	for (int frame = 0; frame < 2000 && !(pool.Empty() && pool.Working() == 0); ++frame) {
		pool.Tend();
		device.Drop(pool);
		std::this_thread::sleep_for(std::chrono::microseconds(200));
	}
	CHECK(pool.Empty());
	CHECK(pool.Working() == 0);
	CHECK(device.Kept.empty());
}

TEST_CASE("no chunk is taken for another, out to a far horizon", "[render][terrain]") {
	Workers workers;
	scene::RegisterSceneClasses();
	scene::RegisterTerrainGenerator(core::Name("terrain_chunks.Swells"), Swells);
	ecs::Store store{"terrain-chunks-far"};
	scene::InstallServices(store);
	auto &recipe = *store.GetMutable<scene::Terrain>(scene::TerrainInstanceOf(store));
	recipe.Generator = core::Name("terrain_chunks.Swells");
	recipe.VerticalExtent = 2400.0f;
	recipe.Seed = 7;
	recipe.Enabled = true;
	store.GetMutable<scene::SmoothTerrain>(scene::TerrainInstanceOf(store))->Smooth = true;
	const TerrainChunks::Request request{
		scene::TerrainSnapshotOf(store), {9000.0, 3347.0, -12000.0}, 120'000.0, 3.0f
	};
	TerrainChunks chunks;
	Places places;
	places.Settle(chunks, request);

	std::vector<scene::TerrainChunkKey> selected;
	const std::array<double, 2> heights = request.Ground.Heights();
	scene::SelectTerrainChunks(
		request.Eye,
		{request.Ground.VoxelSize, request.Horizon, request.Detail, heights[0], heights[1]},
		selected
	);
	std::vector<scene::TerrainChunkKey> shown;
	for (const TerrainChunks::Chunk *const chunk : chunks.Shown())
		shown.push_back(chunk->Key);
	std::ranges::sort(shown);
	CHECK(std::ranges::adjacent_find(shown) == shown.end());
	// Wherever the ground passes through the middle of a chunk, that chunk is shown.
	size_t crossed = 0, missing = 0;
	for (const scene::TerrainChunkKey &key : selected) {
		const std::array<double, 3> low = scene::TerrainChunkCorner(key, request.Ground.VoxelSize);
		const double side =
			scene::TERRAIN_CHUNK_CELLS * scene::TerrainCellSize(request.Ground.VoxelSize, key.Level);
		const double height = 2400.0 * Swells(0, low[0] + side * 0.5, low[2] + side * 0.5);
		if (height < low[1] + side * 0.1 || height > low[1] + side * 0.9) continue;
		++crossed;
		missing += std::ranges::binary_search(shown, key) ? 0 : 1;
	}
	CHECK(crossed > 500);
	CHECK(missing == 0);
}

// A chunk that has slid all the way is the shape its parents make, whichever of its two
// lists of triangles draws it.
TEST_CASE("a chunk drawn as the level above has that level's triangles", "[render][terrain]") {
	scene::TerrainSnapshot ground;
	ground.VoxelSize = 1.0f;
	ground.Height = Dunes;
	ground.VerticalExtent = 40.0f;
	size_t whole = 0, few = 0;
	for (uint8_t level = 0; level < 3; ++level)
		for (int32_t x = -1; x < 2; ++x) {
			// One neighbour is a level above, whose vertices the chunk borrows.
			auto around = scene::TerrainSurroundings::Uniform(level);
			if (x == 1)
				for (int32_t side = 0; side < 9; ++side)
					around.At(1, side % 3 - 1, side / 3 - 1) += 1;
			scene::TerrainChunkKey key;
			key.Level = level;
			key.X = x;
			const scene::TerrainChunkSurface mesh = scene::MeshTerrainChunk(ground.Field(), key, around);
			using Triangle = std::array<std::array<int16_t, 3>, 3>;
			const auto shape = [&](std::span<const uint16_t> indices) {
				std::vector<Triangle> triangles;
				for (size_t at = 0; at < indices.size(); at += 3) {
					Triangle one;
					for (size_t corner = 0; corner < 3; ++corner)
						one[corner] = mesh.Vertices[indices[at + corner]].Parent;
					if (one[0] != one[1] && one[1] != one[2] && one[2] != one[0]) triangles.push_back(one);
				}
				return triangles;
			};
			const std::vector<uint16_t> parents = TerrainParentIndices(mesh);
			CHECK((shape(parents) == shape(mesh.Indices)));
			CHECK(shape(parents).size() * 3 == parents.size());
			std::set<uint16_t> used(parents.begin(), parents.end());
			std::set<std::array<int16_t, 3>> places;
			for (const uint16_t vertex : used)
				places.insert(mesh.Vertices[vertex].Parent);
			CHECK(used.size() == places.size());
			whole += mesh.Indices.size(), few += parents.size();
		}
	INFO(whole / 3 << " triangles, " << few / 3 << " as the level above");
	CHECK(whole > 0);
	CHECK(few * 3 < whole);
}

// The sums of `terrain-chunk.glsl`, for vertices that two chunks at one border both have.
TEST_CASE("chunks that share a vertex draw it in one place", "[render][terrain]") {
	// Of a voxel, in steps no float holds.
	const auto part = [](int at) { return std::fmod(at * 0.61803398875, 1.0); };
	const auto place = [](const std::array<float, 4> &row, size_t axis, int32_t steps, float voxel) {
		return (row[axis] + float(steps) * (row[3] / scene::TERRAIN_VERTEX_STEPS)) * voxel;
	};
	size_t apart = 0, moved = 0, strayed = 0;
	int at = 0;
	for (const float voxel : {0.3f, 1.0f, 1.7f})
		for (uint8_t level = 0; level < 11; ++level)
			for (int spot = 0; spot < 60; ++spot, ++at) {
				const std::array<double, 3> eye{
					(part(at) - 0.5) * 90'000.0, part(at + 7) * 900.0, (part(at + 13) - 0.5) * 90'000.0
				};
				const std::array<double, 3> anchor = TerrainAnchorOf(eye, voxel);
				const double side = double(scene::TERRAIN_CHUNK_CELLS) * double(1u << level);
				scene::TerrainChunkKey key;
				key.Level = level;
				// As far from the eye as chunks of a level are shown.
				key.X = int32_t(std::floor(anchor[0] / side)) + spot % 13 - 6;
				key.Y = int32_t(std::floor(anchor[1] / side)) - spot % 2;
				key.Z = int32_t(std::floor(anchor[2] / side)) + spot % 11 - 5;
				for (size_t axis = 0; axis < 3; ++axis) {
					moved += std::abs(anchor[axis] - eye[axis] / voxel) > 0.01 ? 1 : 0;
					scene::TerrainChunkKey next = key;
					(axis == 0 ? next.X : axis == 1 ? next.Y : next.Z) += 1;
					// The rows were made some way back, and the device adds the rest of the way.
					std::array<double, 3> back = anchor;
					back[axis] += (part(at + 29) - 0.5) * 3'000.0;
					const std::array<double, 3> base = TerrainBaseOf(back);
					const std::array<float, 3> shift = TerrainShiftOf(base, anchor);
					const auto rowOf = [&](const scene::TerrainChunkKey &chunk) {
						std::array<float, 4> row = TerrainChunkRow(chunk, base);
						for (size_t side = 0; side < 3; ++side)
							row[side] += shift[side];
						strayed += row != TerrainChunkRow(chunk, anchor);
						return row;
					};
					const auto here = rowOf(key), there = rowOf(next);
					constexpr int32_t ACROSS =
						scene::TERRAIN_CHUNK_CELLS * int32_t(scene::TERRAIN_VERTEX_STEPS);
					for (int32_t steps = -256; steps <= 256; steps += 7)
						apart += place(here, axis, ACROSS + steps, voxel) != place(there, axis, steps, voxel);
				}
			}
	INFO(apart << " vertices are in two places, " << moved << " anchors are too far from the eye");
	CHECK(apart == 0);
	CHECK(moved == 0);
	CHECK(strayed == 0);
}
