// The generated ground: the same seed builds the same chunks, chunks follow
// the viewer within `ViewDistance`, and a switched-off recipe builds nothing.

#include "terrain/TerrainStreaming.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Random.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/testing/CountedWork.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <set>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.scene.terrain-generation")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using namespace engine::scene;

namespace {
	// Unbounded, so one call settles the whole view.
	constexpr size_t ALL = 100'000;

	Entity Eye(Store &store, Vector3 position) {
		const Entity eye = store.Create();
		store.Set(eye, Transform{CFrame(position)});
		store.SetResource(ActiveCamera{eye});
		return eye;
	}

	Terrain &Hills(Store &store, uint64_t seed) {
		Terrain &recipe = TerrainOf(store);
		recipe.Seed = seed;
		recipe.Generator = Name("Hills");
		recipe.ChunkExtent = 64.0f;
		recipe.ChunkResolution = 8;
		recipe.VerticalExtent = 40.0f;
		recipe.ViewDistance = 100.0f;
		recipe.Enabled = true;
		return recipe;
	}

	std::set<std::pair<int32_t, int32_t>> Chunks(Store &store) {
		std::set<std::pair<int32_t, int32_t>> keys;
		store.Each<const TerrainChunk>([&](Entity, const TerrainChunk &chunk) {
			keys.emplace(chunk.X, chunk.Z);
		});
		return keys;
	}

	// Chunks an authority's physics would leave out as somebody's local part.
	std::vector<Entity> Unmarked(Store &store) {
		std::vector<Entity> chunks;
		store.Each<const TerrainChunk>([&](Entity chunk, const TerrainChunk &) {
			if (!store.Has<HostDerived>(chunk)) chunks.push_back(chunk);
		});
		return chunks;
	}
}

TEST_CASE("the same seed builds the same ground and another seed does not", "[scene][terrain]") {
	RegisterSceneClasses();
	Store store("terrain_generation.seed");
	Terrain recipe = Hills(store, 7);
	const TerrainHeightFunction height = FindTerrainGenerator(recipe.Generator);
	REQUIRE(height != nullptr);

	const TerrainChunkMesh first = BuildTerrainChunk(recipe, height, 3, -2);
	const TerrainChunkMesh again = BuildTerrainChunk(recipe, height, 3, -2);
	CHECK(first.Geometry.Positions == again.Geometry.Positions);
	CHECK(first.Geometry.Normals == again.Geometry.Normals);
	CHECK(first.Centre == again.Centre);

	recipe.Seed = 8;
	const TerrainChunkMesh other = BuildTerrainChunk(recipe, height, 3, -2);
	CHECK(first.Geometry.Positions != other.Geometry.Positions);

	// Neighbouring chunks share their edge in world space, so the ground has
	// no cracks to fall through.
	recipe.Seed = 7;
	const TerrainChunkMesh right = BuildTerrainChunk(recipe, height, 4, -2);
	const uint32_t side = recipe.ChunkResolution + 1u;
	for (uint32_t row = 0; row < side; ++row) {
		const Vector3 edge = first.Geometry.Positions[row * side + side - 1] + first.Centre;
		const Vector3 start = right.Geometry.Positions[row * side] + right.Centre;
		// Same samples; only re-centring rounds, within a float ulp at this size.
		CHECK(edge.X == start.X);
		CHECK(std::abs(edge.Y - start.Y) < 1e-4f);
		CHECK(edge.Z == start.Z);
	}
}

TEST_CASE("chunks are streamed within the view distance of the viewer", "[scene][terrain]") {
	RegisterSceneClasses();
	Store store("terrain_generation.stream");
	Terrain &recipe = Hills(store, 1);
	const Entity eye = Eye(store, {1.0f, 0.0f, 1.0f});

	// 100 m reaches every chunk whose square is within one chunk on each axis.
	StreamTerrain(store, ALL);
	auto chunks = Chunks(store);
	CHECK(chunks.size() == 16);
	CHECK(chunks.contains({-2, -2}));
	CHECK(chunks.contains({1, 1}));
	CHECK_FALSE(chunks.contains({2, 0}));

	// Each chunk is a local, drawable and collidable mesh part under Terrain.
	store.Each<const TerrainChunk>([&](Entity chunk, const TerrainChunk &) {
		CHECK(store.ParentOf(chunk) == TerrainInstanceOf(store));
		CHECK(store.Has<engine::ecs::ClientLocal>(chunk));
		const Name content = EditableMeshContentName(store, chunk);
		CHECK(store.Get<Visual>(chunk)->Mesh == content);
		CHECK(store.Get<Collider>(chunk)->Geometry == content);
		CHECK(store.Get<Collider>(chunk)->Shape == ShapeKind::Mesh);
		CHECK(store.Get<EditableMesh>(chunk)->Indices.size() == 8u * 8u * 6u);
	});

	// A shorter reach drops the outer ring, keeping only the chunks touching it.
	recipe.ViewDistance = 30.0f;
	StreamTerrain(store, ALL);
	chunks = Chunks(store);
	CHECK(chunks == std::set<std::pair<int32_t, int32_t>>{{-1, -1}, {-1, 0}, {0, -1}, {0, 0}});

	// Moving far away replaces every chunk, at most the build cap per call.
	store.GetMutable<Transform>(eye)->Frame = CFrame(Vector3{1000.0f, 0.0f, 1000.0f});
	CHECK(StreamTerrain(store, 1) == 5);
	chunks = Chunks(store);
	CHECK(chunks == std::set<std::pair<int32_t, int32_t>>{{15, 15}});
	// 24 m to the next chunk on each axis, so the diagonal one (34 m) is out.
	StreamTerrain(store, ALL);
	CHECK(Chunks(store) == std::set<std::pair<int32_t, int32_t>>{{15, 15}, {15, 16}, {16, 15}});
}

TEST_CASE("a disabled recipe builds nothing and removes what was built", "[scene][terrain]") {
	RegisterSceneClasses();
	Store store("terrain_generation.disabled");
	Terrain &recipe = Hills(store, 3);
	recipe.Enabled = false;
	(void)Eye(store, {});

	CHECK(StreamTerrain(store, ALL) == 0);
	CHECK(Chunks(store).empty());

	recipe.Enabled = true;
	StreamTerrain(store, ALL);
	CHECK_FALSE(Chunks(store).empty());

	recipe.Enabled = false;
	StreamTerrain(store, ALL);
	CHECK(Chunks(store).empty());

	// An unregistered generator is the same as switching it off.
	recipe.Enabled = true;
	recipe.Generator = Name("terrain_generation.Missing");
	StreamTerrain(store, ALL);
	CHECK(Chunks(store).empty());
}

TEST_CASE("every chunk is marked as derived by its host, however its row came to be", "[scene][terrain]") {
	RegisterSceneClasses();
	Store store("terrain_generation.derived");
	(void)Hills(store, 5);
	const Entity eye = Eye(store, {});
	StreamTerrain(store, ALL);
	const auto keys = Chunks(store);
	REQUIRE_FALSE(keys.empty());
	CHECK(Unmarked(store).empty());

	const auto restore = [&](Store &into) {
		engine::core::ByteWriter writer;
		REQUIRE(store.Save(writer));
		engine::core::ByteReader reader(writer.Bytes());
		REQUIRE(into.Load(reader));
		into.SetResource(ActiveCamera{eye});
	};
	// A snapshot carries the rows, so they stand marked before anything streams.
	Store restored("terrain_generation.derived.restored");
	restore(restored);
	CHECK(restored.Query<const TerrainChunk>().Count() == keys.size());
	CHECK(Unmarked(restored).empty());
	StreamTerrain(restored, ALL);
	CHECK(Chunks(restored) == keys);
	CHECK(Unmarked(restored).empty());

	// One written before the mark existed is rebuilt by the first call, which
	// the scheduler makes before physics reads the ground.
	std::vector<Entity> chunks;
	store.Each<const TerrainChunk>([&](Entity chunk, const TerrainChunk &) { chunks.push_back(chunk); });
	for (const Entity chunk : chunks)
		store.Remove<HostDerived>(chunk);
	Store older("terrain_generation.derived.older");
	restore(older);
	CHECK(Unmarked(older).size() == keys.size());
	StreamTerrain(older, ALL);
	CHECK(Chunks(older) == keys);
	CHECK(Unmarked(older).empty());
}

// One world keeps what it knows between two calls and the other is made to look at
// everything each time. They must build and drop the same squares at the same steps,
// for viewers that stand, creep, walk and jump, with room for all squares and not.
TEST_CASE("ground that settled follows its viewers as ground that is looked at whole", "[scene][terrain]") {
	RegisterSceneClasses();
	using engine::core::Random;
	for (const size_t most : {size_t(400), size_t(20)}) {
		struct Side {
			Store World{"terrain_generation.settled"};
			Entity Terrain{}, Eye{}, Walker{};
			size_t Asked = 0;
		};
		Side kept, whole;
		for (Side *side : {&kept, &whole}) {
			(void)TerrainOf(side->World);
			side->Terrain = TerrainInstanceOf(side->World);
			side->Eye = Eye(side->World, {});
			side->Walker = side->World.Create();
			side->World.Set(side->Walker, Transform{});
			const Entity model = side->World.Create();
			side->World.Set(model, Character{side->Walker, {}});
			side->World.Set(model, RosterMember{});
		}
		uint64_t recipe = 1;
		const auto step = [&](Side &side) {
			const detail::GroundSquares squares{
				.Extent = 32.0,
				.Reach = 100.0,
				.Most = most,
				.Recipe = recipe,
				.Signature =
					[&](const detail::GroundSquare &square) {
						side.Asked++;
						return square.X % 5 == 0 ? uint64_t(0) : recipe;
					},
				.Build =
					[&](const detail::GroundSquare &square, uint64_t signature) {
						return detail::MakeGroundChunk(
							side.World,
							side.Terrain,
							{square.X, square.Z, signature},
							{square.X * 32.0, 0.0, square.Z * 32.0},
							{16.0f, 1.0f, 16.0f},
							{},
							false
						);
					},
			};
			return detail::StreamGround(side.World, side.Terrain, squares, 6);
		};
		uint32_t drawn = 0;
		const auto draw = [&] { return float(Random::Bits(drawn++, 0x6207) % 1000) / 1000.0f - 0.5f; };
		Vector3 eye, walker;
		size_t moved = 0;
		for (int tick = 0; tick < 1500; ++tick) {
			// Standing for a while, creeping, walking, and now and then somewhere else.
			const int gait = tick / 100 % 4;
			const float stride = gait == 0 ? 0.0f : gait == 1 ? 0.2f : gait == 2 ? 3.0f : 1.0f;
			eye = eye + Vector3{draw(), 0.0f, draw() + 0.3f} * stride;
			walker = walker + Vector3{draw(), 0.0f, draw()} * stride;
			if (tick % 400 == 399) eye = Vector3{draw(), 0.0f, draw()} * 900.0f;
			if (tick % 500 == 250) ++recipe;
			// Somebody takes a chunk away.
			const bool taken = tick % 300 == 77;
			size_t answers[2];
			for (Side *side : {&kept, &whole}) {
				side->World.GetMutable<Transform>(side->Eye)->Frame = CFrame(eye);
				side->World.GetMutable<Transform>(side->Walker)->Frame = CFrame(walker);
				if (taken) {
					Entity least{};
					side->World.Each<const TerrainChunk>([&](Entity chunk, const TerrainChunk &row) {
						const auto *held = least.Id != 0 ? side->World.Get<TerrainChunk>(least) : nullptr;
						if (held == nullptr || std::pair(row.X, row.Z) < std::pair(held->X, held->Z))
							least = chunk;
					});
					side->World.DestroyInstance(least);
				}
				if (side == &whole) side->World.RemoveResource<detail::TerrainHeightsHeld>();
				answers[side == &whole] = step(*side);
				if (tick % 7 == 0) side->World.ClearChanges();
			}
			moved += answers[1] != 0 ? 1 : 0;
			REQUIRE(answers[0] == answers[1]);
			REQUIRE(Chunks(kept.World) == Chunks(whole.World));
		}
		CHECK(moved > 20);
		CHECK(Chunks(kept.World).size() > 10);
		// Whoever stands still asks for nothing more.
		CHECK(kept.Asked < whole.Asked);
		for (int tick = 0; tick < 200; ++tick)
			(void)step(kept);
		const size_t before = kept.Asked;
		CHECK(step(kept) == 0);
		CHECK(kept.Asked == before);
	}
}

TEST_CASE("ground is looked over when somebody goes, and not while nobody does", "[scene][terrain]") {
	RegisterSceneClasses();
	Store store("terrain_generation.idle");
	const auto stream = [&] { (void)StreamTerrain(store, ALL); };
	CHECK(engine::testing::CountWork(stream)["scene.terrain.chunks.stream"].Hits == 0);
	Hills(store, 1);
	const Entity eye = Eye(store, {1.0f, 0.0f, 1.0f});
	CHECK(engine::testing::CountWork(stream)["scene.terrain.chunks.stream"].Changed > 0);
	stream();
	CHECK(engine::testing::CountWork(stream)["scene.terrain.chunks.stream"].Hits == 0);
	store.Set(eye, Transform{CFrame(Vector3{300.0f, 0.0f, 1.0f})});
	CHECK(engine::testing::CountWork(stream)["scene.terrain.chunks.stream"].Changed > 0);
	// A ground that is switched off goes, though nothing makes it any more.
	TerrainOf(store).Enabled = false;
	stream();
	CHECK(Chunks(store).empty());
	CHECK(engine::testing::CountWork(stream)["scene.terrain.chunks.stream"].Hits == 0);
}
