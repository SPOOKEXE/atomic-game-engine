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
		void Drop(TerrainChunks &chunks) {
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

	// Nothing is kept for good: only what is shown is left on the device.
	for (int frame = 0; frame < 200; ++frame)
		places.Frame(chunks, request(), 1000);
	places.Drop(chunks);
	CHECK(places.Kept.size() == chunks.Shown().size());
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

// The sums of `terrain-chunk.glsl`, for vertices that two chunks at one border both have.
TEST_CASE("chunks that share a vertex draw it in one place", "[render][terrain]") {
	// Of a voxel, in steps no float holds.
	const auto part = [](int at) { return std::fmod(at * 0.61803398875, 1.0); };
	const auto place = [](const std::array<float, 4> &row, size_t axis, int32_t steps, float voxel) {
		return (row[axis] + float(steps) * (row[3] / scene::TERRAIN_VERTEX_STEPS)) * voxel;
	};
	size_t apart = 0, moved = 0;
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
					const auto here = TerrainChunkRow(key, anchor), there = TerrainChunkRow(next, anchor);
					constexpr int32_t ACROSS =
						scene::TERRAIN_CHUNK_CELLS * int32_t(scene::TERRAIN_VERTEX_STEPS);
					for (int32_t steps = -256; steps <= 256; steps += 7)
						apart += place(here, axis, ACROSS + steps, voxel) != place(there, axis, steps, voxel);
				}
			}
	INFO(apart << " vertices are in two places, " << moved << " anchors are too far from the eye");
	CHECK(apart == 0);
	CHECK(moved == 0);
}
