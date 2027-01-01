// The chunks shown are always those a fresh start would show, however the eye and
// the brush got there, and none is let go while it is shown.

#include "terrain/TerrainChunks.hpp"

#include <engine/core/FrameGraph.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/RoundGround.hpp>
#include <engine/testing/CountedWork.hpp>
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
#include <string>
#include <thread>
#include <utility>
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
		// Flat ground is drawn by the detail of its set, and slides over nothing else.
		CHECK(std::ranges::all_of(chunks.Slides(), [](float share) { return share == 1.0f; }));
		CHECK(chunks.SlideDetail() == chunks.ShownDetail());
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

TEST_CASE("flat ground settles once in the detail asked for, out to a far horizon", "[render][terrain]") {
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
	// One coarse set and one as it was asked for, and then no more: ground that is asked for over and over
	// shows set after set and never settles.
	size_t sets = 0;
	uint64_t serial = 0;
	const auto count = [&] {
		sets += chunks.ShownSerial() != std::exchange(serial, chunks.ShownSerial()) ? 1 : 0;
	};
	const auto end = std::chrono::steady_clock::now() + std::chrono::minutes(5);
	do {
		places.Frame(chunks, request, 1000);
		count();
		REQUIRE(sets <= 2);
		REQUIRE(std::chrono::steady_clock::now() < end);
	} while (!chunks.Settled());
	CHECK(sets == 2);
	size_t unsettled = 0;
	for (int frame = 0; frame < 100; ++frame) {
		places.Frame(chunks, request, 1000);
		count();
		unsettled += chunks.Settled() && chunks.Working() == 0 ? 0 : 1;
	}
	CHECK(unsettled == 0);
	CHECK(sets == 2);
	// What is on the device is not kept here as well.
	size_t kept = 0;
	for (const TerrainChunks::Chunk *const chunk : chunks.Shown())
		kept += chunk->Surface.Vertices.capacity() + chunk->Surface.Indices.capacity();
	CHECK(kept == 0);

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
	// Wherever the ground passes through the middle of a chunk of the detail asked for, that chunk is shown.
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

// Down from space onto a planet: what is shown lies under the eye at every frame of the way,
// and ends as the ground a fresh start has, with what was dug on the way.
TEST_CASE("coming down on a planet shows ground at every frame", "[render][terrain]") {
	Workers workers;
	scene::RegisterSceneClasses();
	ecs::Store store{"terrain-chunks-planet"};
	scene::InstallServices(store);
	const ecs::Entity terrain = scene::TerrainInstanceOf(store);
	scene::SmoothTerrain &ground = *store.GetMutable<scene::SmoothTerrain>(terrain);
	ground.Smooth = true;
	ground.VoxelSize = 8.0f;
	const ecs::Entity body = store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Ball");
	scene::TerrainPlanet planet;
	planet.Radius = 40'000.0f;
	planet.Relief = 400.0f;
	planet.Position = {-9'000.0f, 5'000.0f, 70'000.0f};
	store.Set(body, planet);
	REQUIRE(store.SetParent(body, terrain));

	const scene::TerrainSnapshot grown = scene::TerrainSnapshotOf(store);
	REQUIRE(grown.Round != nullptr);
	const scene::RoundGround::Body &ball = grown.Round->Bodies().front();
	const double part = 1.0 / std::sqrt(3.0);
	const scene::PlanetPlace way{-part, part, -part},
		beside{part * std::sqrt(1.5), part * std::sqrt(1.5), 0.0};
	const double land = ball.Radius + ball.Land->HeightAt(way);
	const auto over = [&](double height, double aside) {
		scene::PlanetPlace at{};
		for (size_t axis = 0; axis < 3; ++axis)
			at[axis] = ball.Middle[axis] + way[axis] * (land + height) + beside[axis] * aside;
		return at;
	};
	std::array<double, 3> eye{};
	const auto request = [&] {
		return TerrainChunks::Request{scene::TerrainSnapshotOf(store), eye, 1.0e9, 1.0f};
	};
	TerrainChunks chunks;
	Places places;
	// Whether a place on the ground is in a chunk that is shown, or a cell beside it.
	const auto covered = [&](const scene::PlanetPlace &place) {
		return std::ranges::any_of(chunks.Shown(), [&](const TerrainChunks::Chunk *chunk) {
			const double cell = 8.0 * double(1u << chunk->Key.Level), side = 32.0 * cell;
			const std::array<double, 3> low{chunk->Key.X * side, chunk->Key.Y * side, chunk->Key.Z * side};
			for (size_t axis = 0; axis < 3; ++axis)
				if (place[axis] < low[axis] - cell || place[axis] > low[axis] + side + cell) return false;
			return true;
		});
	};
	size_t holes = 0, frames = 0, sets = 0, most = 0;
	uint32_t behind = 0;
	uint64_t serial = 0;
	// What a frame of the descent counts, for whoever looks for what a planet costs.
	std::map<std::string, double, std::less<>> counted;
	const bool counting = core::FrameGraph::IsEnabled();
	core::FrameGraph::SetEnabled(true);
	for (double height = 100'000.0; height > 8.0; height *= 0.85, ++frames) {
		eye = over(height, 0.0);
		// Now and then it waits for the next set, and else it goes on down over the last.
		const uint64_t last = frames % 12 == 0 ? serial : 0;
		do {
			core::FrameGraph::BeginFrame();
			places.Frame(chunks, request(), 60);
			core::FrameGraph::EndFrame();
			for (const core::FrameCount &count : core::FrameGraph::Counts())
				if (count.Name.starts_with("planet.")) {
					double &most = counted.try_emplace(std::string(count.Name)).first->second;
					most = std::max(most, count.Value);
				}
		} while (chunks.Shown().empty() || chunks.ShownSerial() == last);
		sets += chunks.ShownSerial() != serial ? 1 : 0;
		serial = chunks.ShownSerial();
		most = std::max(most, chunks.Shown().size());
		behind = std::max(behind, chunks.Behind().Levels);
		holes += covered(over(0.0, 0.0)) ? 0 : 1;
		if (frames == 45)
			REQUIRE(
				scene::EditTerrain(
					store,
					{.Kind = scene::TerrainEditKind::Subtract,
					 .Centre = over(0.0, 15.0),
					 .Extent = {30, 30, 30}}
				)
			);
	}
	INFO(frames << " frames, " << sets << " sets, " << most << " chunks at most, " << behind << " behind");
	core::FrameGraph::SetEnabled(counting);
	CHECK(holes == 0);

	// An eye that stands asks none of the chunks shown how near they are, and one that goes does.
	const auto asked = [&] {
		const auto frame = engine::testing::CountWork([&] { places.Frame(chunks, request(), 1000); });
		return frame["render.terrain.chunks.reach"].Hits != 0;
	};
	places.Settle(chunks, request());
	CHECK_FALSE(asked());
	const std::array<double, 3> landed = eye;
	eye = over(9.0, 0.0);
	CHECK(asked());
	eye = landed;
	REQUIRE(counted.size() == 4);
	CHECK(counted["planet.heights"] > 1000.0);
	CHECK(counted["planet.height-time"] > 1.0);
	CHECK(counted["planet.levels-behind"] == double(behind));
	CHECK(counted["planet.behind-time"] > 0.0);
	CHECK(sets > 4);
	CHECK(most < 3000);
	// Then it stands, and nothing is left to catch up with.
	eye = over(8.0, 0.0);
	places.Settle(chunks, request());
	CHECK(chunks.Behind().Levels == 0);
	CHECK(std::ranges::min(chunks.Shown(), {}, [](const auto *chunk) {
			  return chunk->Key.Level;
		  })->Key.Level == 0);
	// A tower over the highest land and a shaft under the deepest are shown as well, and go.
	const size_t plain = chunks.Shown().size();
	const double sky = ball.Outer - land + 300.0, deep = ball.Inner - land - 300.0;
	REQUIRE(scene::EditTerrain(store, {.Centre = over(sky, 0.0), .Extent = {60, 60, 60}}));
	REQUIRE(
		scene::EditTerrain(
			store,
			{.Kind = scene::TerrainEditKind::Subtract, .Centre = over(deep, 0.0), .Extent = {60, 60, 60}}
		)
	);
	places.Settle(chunks, request());
	CHECK(covered(over(sky + 60.0, 0.0)));
	CHECK(covered(over(deep + 60.0, 0.0)));
	CHECK(chunks.Shown().size() > plain);
	std::vector<scene::TerrainPlacedBrick> undone;
	for (const scene::TerrainPlacedBrick &brick : scene::TerrainSnapshotOf(store).Volume->Bricks())
		undone.push_back({brick.Key, nullptr, 0});
	REQUIRE(scene::SetTerrainBricks(store, undone));
	places.Settle(chunks, request());
	// Once the eye has stood for a while it is the set for just that place.
	std::this_thread::sleep_for(std::chrono::milliseconds(400));
	places.Settle(chunks, request());
	{
		TerrainChunks fresh;
		Places ofFresh;
		ofFresh.Settle(fresh, request());
		CHECK(SameShown(chunks, places, fresh, ofFresh));
	}

	// Where the finer chunks are late the ground slides to the coarser ones and back, and never
	// jumps, also not in the frame that shows the next set.
	// A set serves an eye within a quarter of its finest chunk, an eighth of the way to the next.
	constexpr float WHOLE = 0.87f;
	const auto full = [&] { return std::ranges::min(chunks.Slides()) > WHOLE; };
	const auto details = [&] {
		std::vector<scene::TerrainChunkKey> keys;
		for (const TerrainChunks::Chunk *chunk : chunks.Shown())
			keys.push_back(chunk->Key);
		return TerrainDetailsShown(keys, eye, 8.0f, 1.0f);
	};
	const auto end = std::chrono::steady_clock::now() + std::chrono::minutes(1);
	// When the last frame began, since the ground slides by the time from frame to frame.
	auto began = std::chrono::steady_clock::now();
	do {
		began = std::chrono::steady_clock::now();
		places.Frame(chunks, request(), 60);
	} while (!full() && std::chrono::steady_clock::now() < end);
	REQUIRE(full());
	CHECK(std::ranges::min(details()) > WHOLE);
	eye = over(8.0, 400.0);
	CHECK(details()[0] < 0.7f);
	CHECK(details().back() == 1.0f);
	const uint64_t stood = chunks.ShownSerial();
	auto held = chunks.Slides();
	size_t jumps = 0;
	float least = 1.0f;
	do {
		const auto before = std::exchange(began, std::chrono::steady_clock::now());
		places.Frame(chunks, request(), 60);
		const double passed =
			std::chrono::duration<double>(std::chrono::steady_clock::now() - before).count();
		for (size_t level = 0; level < held.size(); ++level) {
			const double doubled = std::log2(double(chunks.Slides()[level]) / double(held[level]));
			const double more = double(chunks.Slides()[level]) - double(held[level]);
			const bool up = doubled > passed / 0.5 + 1.0e-3 && more > passed / 2.0 + 1.0e-3;
			jumps += up || doubled < -passed / 0.2 - 1.0e-3 ? 1 : 0;
		}
		held = chunks.Slides();
		least = std::min(least, held[0]);
	} while ((chunks.ShownSerial() == stood || !full()) && began < end);
	CHECK(jumps == 0);
	CHECK(least < 1.0f);
	CHECK(full());
	CHECK(std::ranges::min(details()) > WHOLE);

	// An eye that is put down from far away has coarse ground first and then more and more of it,
	// and nothing of what was under way for the place it left. So has one whose planet only comes
	// when there is a moon in the sky already.
	const ecs::Entity other = store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Moon");
	scene::TerrainPlanet moon = planet;
	moon.Radius = 20'000.0f;
	moon.Position = {600'000.0f, 0.0f, 0.0f};
	store.Set(other, moon);
	const auto fine = [&] {
		TerrainChunks::Request asked = request();
		asked.Detail = 3.0f;
		return asked;
	};
	for (const bool waits : {false, true}) {
		INFO((waits ? "a planet that comes" : "an eye that leaps"));
		eye = over(100'000.0, 0.0);
		REQUIRE(store.SetParent(other, waits ? terrain : ecs::NULL_ENTITY));
		REQUIRE(store.SetParent(body, waits ? ecs::NULL_ENTITY : terrain));
		places.Settle(chunks, fine());
		REQUIRE(chunks.ShownDetail() == 3.0f);
		eye = over(60'000.0, 0.0);
		for (int frame = 0; frame < 3; ++frame)
			places.Frame(chunks, fine(), 0);
		if (waits) REQUIRE(store.SetParent(body, terrain));
		eye = over(20.0, 0.0);
		std::vector<std::pair<float, double>> shown;
		uint64_t last = chunks.ShownSerial();
		const auto late = std::chrono::steady_clock::now() + std::chrono::minutes(5);
		while (chunks.FineWithin() != TerrainChunks::ALL_FINE || shown.empty()) {
			places.Frame(chunks, fine(), 1000);
			REQUIRE(std::chrono::steady_clock::now() < late);
			if (chunks.ShownSerial() != last) {
				// How far it is fine is told from the next frame on.
				places.Frame(chunks, fine(), 0);
				shown.push_back({chunks.ShownDetail(), chunks.FineWithin()});
				CHECK(covered(over(0.0, 0.0)));
				CHECK(chunks.Coming() == 0);
			} else if (shown.empty() && chunks.Coming() > 0)
				CHECK(chunks.Coming() < 1000);
			last = chunks.ShownSerial();
		}
		// Coarse, then all that is near, then all.
		const std::vector<std::pair<float, double>> wanted{
			{1.0f, 0.0}, {3.0f, 200.0}, {3.0f, TerrainChunks::ALL_FINE}
		};
		CHECK((shown == wanted));
	}

	// An eye that is put where a small camera has looked for a while shows what that one shows, in the
	// very frame it comes, and goes on from there by itself.
	TerrainChunkPool pool;
	{
		TerrainChunks seen(pool), scout(pool), fresh;
		Places both, own;
		eye = over(60'000.0, 0.0);
		both.Settle(seen, fine());
		eye = over(20.0, 0.0);
		const auto late = std::chrono::steady_clock::now() + std::chrono::minutes(5);
		while (scout.FineWithin() < 200.0) {
			both.Frame(scout, fine(), 1000);
			REQUIRE(std::chrono::steady_clock::now() < late);
		}
		eye = over(60'000.0, 0.0);
		CHECK_FALSE(seen.TakeOver(scout, fine()));
		eye = over(20.0, 0.0);
		CHECK(seen.TakeOver(scout, fine()));
		// A place it did not fly to, and only the once.
		const uint32_t landings = seen.Landings();
		seen.Update(fine());
		CHECK(seen.Landings() == landings + 1);
		eye = over(21.0, 0.0);
		seen.Update(fine());
		CHECK(seen.Landings() == landings + 1);
		eye = over(20.0, 0.0);
		seen.Update(fine());
		CHECK(std::ranges::equal(seen.Shown(), scout.Shown()));
		CHECK(seen.FineWithin() == scout.FineWithin());
		CHECK_FALSE(seen.TakeOver(scout, fine()));
		scout.Retire();
		both.Settle(seen, fine());
		CHECK(seen.FineWithin() == TerrainChunks::ALL_FINE);
		own.Settle(fresh, fine());
		CHECK(SameShown(seen, both, fresh, own));
		seen.Retire();
		while (!pool.Empty() && std::chrono::steady_clock::now() < late) {
			pool.Tend();
			pool.Place(pool.Waiting().size());
			(void)pool.TakeDropped();
		}
	}
	CHECK(pool.Empty());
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

// The same from an eye thousands of kilometres off, whose anchor lies on a coarser grid.
TEST_CASE("a planet seen from far away has each vertex in one place", "[render][terrain]") {
	size_t apart = 0, moved = 0;
	for (const double clearance : {0.0, 3.0e4, 5.0e5, 2.3e6, 9.0e6}) {
		const double step = TerrainAnchorStep(clearance, 1.0f);
		for (int spot = 0; spot < 300; ++spot) {
			const auto part = [&](int at) { return std::fmod((spot * 5 + at) * 0.61803398875, 1.0) - 0.5; };
			const std::array<double, 3> eye{part(0) * 2.0e7, part(1) * 2.0e7, part(2) * 2.0e7};
			const std::array<double, 3> anchor = TerrainAnchorOf(eye, 1.0f, step);
			const std::array<double, 3> base = TerrainBaseOf(anchor, step);
			const std::array<float, 3> shift = TerrainShiftOf(base, anchor);
			// As far as the ground goes on that is seen from there.
			const double far = clearance == 0.0 ? 2.5e5 : clearance * 3.0;
			scene::TerrainChunkKey key;
			while (32.0 * 6.0 * double(1u << key.Level) < far)
				++key.Level;
			const double side = 32.0 * double(1u << key.Level);
			key.X = int32_t(std::floor((anchor[0] + part(3) * far) / side));
			key.Y = int32_t(std::floor((anchor[1] + part(4) * far) / side));
			key.Z = int32_t(std::floor((anchor[2] + part(5) * far) / side));
			for (size_t axis = 0; axis < 3; ++axis) {
				moved += std::abs(anchor[axis] - eye[axis]) > std::max(clearance * 1.0e-5, 0.01) ? 1 : 0;
				scene::TerrainChunkKey next = key;
				(axis == 0 ? next.X : axis == 1 ? next.Y : next.Z) += 1;
				const std::array<float, 4> here = TerrainChunkRow(key, base),
										   there = TerrainChunkRow(next, base);
				for (int32_t steps = -256; steps <= 256; steps += 7) {
					const float one = here[axis] + shift[axis] + float(32 * 256 + steps) * (here[3] / 256.0f);
					const float two = there[axis] + shift[axis] + float(steps) * (there[3] / 256.0f);
					apart += one != two ? 1 : 0;
				}
			}
		}
	}
	INFO(apart << " vertices are in two places, " << moved << " anchors are too far from the eye");
	CHECK(apart == 0);
	CHECK(moved == 0);
}

TEST_CASE("chunks of a planet tell where the ground was dug or heaped up", "[render][terrain][planet]") {
	Workers workers;
	scene::RegisterSceneClasses();
	ecs::Store store{"terrain-chunks-dug"};
	scene::InstallServices(store);
	const ecs::Entity terrain = scene::TerrainInstanceOf(store);
	scene::SmoothTerrain &ground = *store.GetMutable<scene::SmoothTerrain>(terrain);
	ground.Smooth = true;
	ground.VoxelSize = 1.0f;
	const ecs::Entity body = store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Ball");
	scene::TerrainPlanet planet;
	planet.Radius = 200'000.0f;
	planet.Relief = 400.0f;
	store.Set(body, planet);
	REQUIRE(store.SetParent(body, terrain));
	const scene::RoundGround::Body ball = scene::TerrainSnapshotOf(store).Round->Bodies().front();
	const scene::PlanetPlace way{0.0, 0.6, 0.8}, beside{1.0, 0.0, 0.0};
	const auto over = [&](double height, double aside) {
		scene::PlanetPlace at{};
		const double land = ball.Radius + ball.Land->HeightAt(way);
		for (size_t axis = 0; axis < 3; ++axis)
			at[axis] = ball.Middle[axis] + way[axis] * (land + height) + beside[axis] * aside;
		return at;
	};
	// A flat hole, a heap and a wide patch of paint, each 80 m from the next.
	constexpr double WIDE = 20.0;
	const std::array works{
		std::pair{scene::TerrainEditKind::Subtract, over(0.0, -80.0)},
		std::pair{scene::TerrainEditKind::Add, over(0.0, 0.0)},
		std::pair{scene::TerrainEditKind::Paint, over(0.0, 80.0)}
	};
	const scene::TerrainSnapshot grown = scene::TerrainSnapshotOf(store);
	for (const auto &[kind, middle] : works)
		REQUIRE(
			scene::EditTerrain(
				store,
				{.Kind = kind,
				 .Centre = middle,
				 .Extent = {float(WIDE), float(WIDE), float(WIDE)},
				 .Material = kind == scene::TerrainEditKind::Paint ? uint8_t(3) : scene::TERRAIN_NATURAL}
			)
		);
	const scene::TerrainSnapshot worked = scene::TerrainSnapshotOf(store);
	for (const uint8_t level : {uint8_t(0), uint8_t(1), uint8_t(2)}) {
		std::array<size_t, 3> told{}, held{};
		size_t strayed = 0, before = 0;
		const double cell = double(1u << level), side = scene::TERRAIN_CHUNK_CELLS * cell;
		std::set<scene::TerrainChunkKey> keys;
		for (double aside = -120.0; aside <= 120.0; aside += 8.0)
			for (double along = -40.0; along <= 40.0; along += 8.0)
				for (double height = -40.0; height <= 40.0; height += 8.0) {
					scene::PlanetPlace at = over(height, aside);
					// Along the ground, square to `beside` and to the way up.
					at[1] += 0.8 * along, at[2] -= 0.6 * along;
					keys.insert(
						{int32_t(std::floor(at[0] / side)),
						 int32_t(std::floor(at[1] / side)),
						 int32_t(std::floor(at[2] / side)),
						 level}
					);
				}
		for (const scene::TerrainChunkKey &key : keys) {
			scene::TerrainChunkSurface bare = scene::MeshTerrainChunk(grown.Field(), key, {});
			const auto were = bare.Vertices;
			TellMovedGround(grown.Field(), key, bare);
			before += bare.Vertices == were ? 0 : 1;
			scene::TerrainChunkSurface surface = scene::MeshTerrainChunk(worked.Field(), key, {});
			TellMovedGround(worked.Field(), key, surface);
			for (const scene::TerrainVertex &vertex : surface.Vertices) {
				const std::array<int32_t, 3> low{key.X, key.Y, key.Z};
				double nearest = 1e9;
				size_t which = 0;
				for (size_t work = 0; work < works.size(); ++work) {
					double squared = 0.0;
					for (size_t axis = 0; axis < 3; ++axis) {
						const double at = low[axis] * side + vertex.Position[axis] / 256.0 * cell;
						squared += std::pow(at - works[work].second[axis], 2.0);
					}
					if (squared < nearest) nearest = squared, which = work;
				}
				nearest = std::sqrt(nearest);
				const bool moved = vertex.Material == TERRAIN_MOVED;
				if (nearest > WIDE + 3.0 * cell) strayed += moved ? 1 : 0;
				// The surface of the hole and of the heap lies that far from their middles. Close to their
				// rims it is hardly under or over what was there.
				if (std::abs(nearest - WIDE) < cell && which < 2) {
					++held[which];
					told[which] += moved ? 1 : 0;
				} else if (nearest < WIDE - 2.0 * cell && which == 2) {
					++held[2];
					told[2] += vertex.Material == 3 ? 1 : 0;
				}
			}
		}
		INFO("level " << int(level) << ": of " << held[0] << ", " << held[1] << " and " << held[2]);
		INFO(
			told[0] << ", " << told[1] << " and " << told[2] << " are told, " << strayed
					<< " where nothing was done"
		);
		for (size_t work = 0; work < works.size(); ++work) {
			CHECK(held[work] > 20);
			CHECK(double(told[work]) > 0.7 * double(held[work]));
		}
		CHECK(strayed == 0);
		CHECK(before == 0);
	}
}
