// Smooth ground: its meshes close, edits do what they say and cost what they
// touch, it saves, and what collides is what is drawn.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainLevels.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

TEST_SUITE_ID("engine.scene.smoothterrain");
TEST_TIER("fast");

using namespace engine;
using namespace engine::scene;

namespace {
	float Hill(const void *, double x, double z) {
		return float(20.0 * std::sin(x * 0.05) * std::cos(z * 0.043) + 6.0 * std::sin(x * 0.31 + z * 0.2));
	}

	float TestHeight(uint64_t, double x, double z) {
		return Hill(nullptr, x, z) / 26.0f;
	}

	// A volume with a shaft, an overhang and a smoothed hump in it.
	TerrainVolume Dug(TerrainField field) {
		TerrainVolume volume;
		field.Volume = &volume;
		const auto edit = [&](TerrainEditKind kind, std::array<double, 3> at, float radius) {
			std::vector<TerrainPlacedBrick> made;
			REQUIRE(WorkOutTerrainEdit(
				field,
				{.Kind = kind,
				 .Centre = at,
				 .Extent = {radius, radius, radius},
				 .Blend = 1.5f,
				 .Material = 3},
				made
			));
			REQUIRE(!made.empty());
			// The new bricks first: of two with one key the first stays.
			made.insert(made.end(), volume.Bricks().begin(), volume.Bricks().end());
			std::erase_if(made, [](const TerrainPlacedBrick &brick) { return brick.Brick == nullptr; });
			std::ranges::stable_sort(made, {}, &TerrainPlacedBrick::Key);
			volume.Assign(std::move(made));
		};
		edit(TerrainEditKind::Subtract, {64, 0, 64}, 14.0f);
		edit(TerrainEditKind::Add, {30, 20, 40}, 9.0f);
		edit(TerrainEditKind::Subtract, {66, -6, 30}, 11.0f);
		edit(TerrainEditKind::Smooth, {30, 20, 40}, 12.0f);
		return volume;
	}
}

TEST_CASE(
	"ground at many levels has no crack, faces out and slides onto the coarser one", "[scene][terrain]"
) {
	TerrainField field{Hill, nullptr, nullptr, 1.0f};
	const TerrainVolume volume = Dug(field);
	field.Volume = &volume;
	std::vector<TerrainChunkKey> chunks;
	SelectTerrainChunks(
		{60, 30, 50}, {.Distance = 1500, .Detail = 1.5f, .Lowest = -40, .Highest = 60}, chunks
	);
	REQUIRE(chunks.size() > 100);
	CHECK(std::ranges::max(chunks, {}, &TerrainChunkKey::Level).Level >= 3);

	std::vector<TerrainChunkSurface> meshes;
	for (const TerrainChunkKey &key : chunks)
		meshes.push_back(MeshTerrainChunk(field, key, TerrainSurroundingsOf(chunks, key)));

	using Place = std::array<int64_t, 3>;
	struct PlaceHash {
		size_t operator()(const Place &at) const {
			uint64_t hash = 0;
			for (const int64_t part : at)
				hash = (hash ^ uint64_t(part)) * 0x9E3779B97F4A7C15ull, hash ^= hash >> 29;
			return size_t(hash);
		}
	};
	// A vertex two chunks both have, of one size or of two, is one vertex: the same
	// normal and material, and so the same layers, also once it has slid.
	{
		using Cell = std::array<int64_t, 4>;
		std::map<Cell, std::pair<const TerrainVertex *, uint8_t>> held;
		size_t shared = 0, across = 0, differ = 0;
		for (size_t index = 0; index < chunks.size(); ++index) {
			const TerrainChunkKey &key = chunks[index];
			const int64_t step = int64_t(1) << key.Level;
			for (const TerrainVertex &vertex : meshes[index].Vertices) {
				const Cell at{
					(key.X * 32LL * 256 + vertex.Position[0]) * step,
					(key.Y * 32LL * 256 + vertex.Position[1]) * step,
					(key.Z * 32LL * 256 + vertex.Position[2]) * step,
					key.Level + vertex.Above
				};
				// On a cell's side two cells may each have a vertex in one place.
				if (std::ranges::any_of(std::span(at).first(3), [&](int64_t part) {
						return part % (int64_t(256) << at[3]) == 0;
					}))
					continue;
				const auto [found, fresh] = held.try_emplace(at, &vertex, key.Level);
				if (fresh) continue;
				const auto &[other, level] = found->second;
				++shared;
				across += level != key.Level ? 1 : 0;
				differ += other->Normal != vertex.Normal || other->Material != vertex.Material ||
								  other->ParentNormal != vertex.ParentNormal || other->Shore != vertex.Shore
							  ? 1
							  : 0;
			}
		}
		INFO(shared << " shared, " << across << " between two sizes");
		CHECK(shared > 5000);
		CHECK(across > 500);
		CHECK(differ == 0);
	}
	for (const bool slid : {false, true}) {
		std::unordered_map<Place, uint32_t, PlaceHash> ids;
		std::vector<Place> places;
		// Each edge under its two ends in order, with the way it was walked.
		std::unordered_map<uint64_t, int> edges;
		size_t inward = 0, judged = 0, triangles = 0;
		for (size_t index = 0; index < chunks.size(); ++index) {
			const TerrainChunkKey &key = chunks[index];
			const TerrainChunkSurface &mesh = meshes[index];
			const int64_t step = int64_t(1) << key.Level;
			const auto place = [&](uint16_t at) -> Place {
				const auto &from = slid ? mesh.Vertices[at].Parent : mesh.Vertices[at].Position;
				return {
					(key.X * 32LL * 256 + from[0]) * step,
					(key.Y * 32LL * 256 + from[1]) * step,
					(key.Z * 32LL * 256 + from[2]) * step
				};
			};
			for (size_t at = 0; at < mesh.Indices.size(); at += 3) {
				std::array<Place, 3> corner;
				std::array<uint32_t, 3> id{};
				for (size_t side = 0; side < 3; ++side) {
					corner[side] = place(mesh.Indices[at + side]);
					const auto [found, fresh] = ids.try_emplace(corner[side], uint32_t(ids.size()));
					if (fresh) places.push_back(corner[side]);
					id[side] = found->second;
				}
				if (id[0] == id[1] || id[1] == id[2] || id[0] == id[2]) continue;
				++triangles;
				for (size_t side = 0; side < 3; ++side) {
					const uint32_t from = id[side], to = id[(side + 1) % 3];
					edges[uint64_t(std::min(from, to)) << 32 | std::max(from, to)] += from < to ? 1 : -1;
				}
				// Coarser cells are as wide as the waves of this ground, so which way a
				// face looks there is chance.
				if (slid || key.Level > 1) continue;
				const auto along = [&](size_t to) {
					return core::Vector3{
						float(corner[to][0] - corner[0][0]),
						float(corner[to][1] - corner[0][1]),
						float(corner[to][2] - corner[0][2])
					};
				};
				const core::Vector3 face = along(1).Cross(along(2));
				const bool wrong =
					face.Dot(UnpackTerrainNormal(mesh.Vertices[mesh.Indices[at]].Normal)) < 0.0f;
				inward += wrong ? 1 : 0;
				++judged;
			}
		}
		// Every edge inside the reach is walked once each way.
		size_t open = 0;
		constexpr int64_t INSIDE = 1000 * 256;
		for (const auto &[edge, walked] : edges) {
			if (walked == 0) continue;
			const Place &at = places[size_t(edge >> 32)];
			if (std::ranges::all_of(at, [](int64_t axis) { return std::abs(axis) < INSIDE; })) ++open;
		}
		INFO((slid ? "slid" : "still"));
		CHECK(triangles > 50000);
		// The slide of a chunk's border is the coarser neighbour's to finish, so
		// only the still picture has to close.
		if (!slid) CHECK(open == 0);
		if (!slid) CHECK(inward * 500 < judged);
	}
}

TEST_CASE("the ground of a ball points straight out of it", "[scene][terrain]") {
	// What grows by slope follows these normals, so a jump from cell to cell shows
	// as teeth round every hole.
	const std::array<double, 3> middle{16.3, 15.7, 16.1};
	TerrainField field{nullptr, nullptr, nullptr, 1.0f};
	std::vector<TerrainPlacedBrick> made;
	REQUIRE(WorkOutTerrainEdit(field, {.Centre = middle, .Extent = {11, 11, 11}}, made));
	TerrainVolume volume;
	volume.Assign(std::move(made));
	field.Volume = &volume;
	const TerrainChunkSurface mesh = MeshTerrainChunk(field, {0, 0, 0, 0}, TerrainSurroundings::Uniform(0));
	REQUIRE(mesh.Vertices.size() > 1000);
	double worst = 1.0;
	for (const TerrainVertex &vertex : mesh.Vertices) {
		core::Vector3 out;
		out.X = float(vertex.Position[0] / TERRAIN_VERTEX_STEPS - middle[0]);
		out.Y = float(vertex.Position[1] / TERRAIN_VERTEX_STEPS - middle[1]);
		out.Z = float(vertex.Position[2] / TERRAIN_VERTEX_STEPS - middle[2]);
		worst = std::min(worst, double(out.Unit().Dot(UnpackTerrainNormal(vertex.Normal))));
	}
	const double degrees = std::acos(worst) * 180.0 / 3.14159265;
	INFO("furthest off by " << degrees << " degrees");
	CHECK(degrees < 1.5);
}

TEST_CASE("edits build, dig, paint and level, and an undone one leaves nothing", "[scene][terrain]") {
	RegisterSceneClasses();
	ecs::Store store("smooth-terrain");
	const ecs::Entity workspace = InstallServices(store);
	const ecs::Entity terrain = TerrainInstanceOf(store);
	CHECK_FALSE(HasSmoothTerrain(store));
	store.GetMutable<SmoothTerrain>(terrain)->Smooth = true;
	REQUIRE(HasSmoothTerrain(store));

	REQUIRE(EditTerrain(
		store, {.Shape = TerrainBrushShape::Box, .Centre = {0, -4, 0}, .Extent = {40, 4, 40}, .Material = 2}
	));
	const TerrainSnapshot flat = TerrainSnapshotOf(store);
	std::array<double, 3> hit{};
	REQUIRE(TerrainHit(flat, {5, 90, 7}, {0, -1, 0}, 200, hit));
	CHECK(hit[1] == Catch::Approx(0.0).margin(0.05));
	CHECK_FALSE(TerrainHit(flat, {5, 90, 7}, {0, 1, 0}, 200, hit));
	CHECK_FALSE(TerrainHit(flat, {200, 90, 7}, {0, -1, 0}, 200, hit));
	CHECK(flat.Field().MaterialAt(5, -1, 7) == 2);

	REQUIRE(
		EditTerrain(store, {.Kind = TerrainEditKind::Subtract, .Centre = {5, 0, 7}, .Extent = {3, 3, 3}})
	);
	const TerrainSnapshot dug = TerrainSnapshotOf(store);
	CHECK(TerrainDistanceAt(dug.Field(), {5, 0, 7}) == Catch::Approx(3.0f).margin(0.2f));
	// What a worker holds does not change under it.
	CHECK(TerrainDistanceAt(flat.Field(), {5, 0, 7}) == Catch::Approx(0.0f).margin(0.05f));
	std::vector<TerrainBrickKey> changed;
	ChangedTerrainBricks(*flat.Volume, *dug.Volume, changed);
	// A ball of six metres reaches a few bricks of sixteen, not the slab.
	CHECK(changed.size() >= 1);
	CHECK(changed.size() <= 8);

	std::vector<TerrainPlacedBrick> back;
	for (const TerrainBrickKey &key : changed) {
		const auto at = std::ranges::find(flat.Volume->Bricks(), key, &TerrainPlacedBrick::Key);
		back.push_back(at != flat.Volume->Bricks().end() ? *at : TerrainPlacedBrick{key, nullptr, 0});
	}
	REQUIRE(SetTerrainBricks(store, back));
	ChangedTerrainBricks(*flat.Volume, *TerrainSnapshotOf(store).Volume, changed = {});
	CHECK(changed.empty());

	// Too large, not finite, past the lattice.
	CHECK_FALSE(EditTerrain(store, {.Extent = {4000, 4000, 4000}}));
	CHECK_FALSE(EditTerrain(store, {.Centre = {NAN, 0, 0}}));
	CHECK_FALSE(EditTerrain(store, {.Centre = {1.0e12, 0, 0}}));

	const auto regions = [&] {
		size_t count = 0;
		store.Each<const TerrainRegion>([&](ecs::Entity, const TerrainRegion &) { ++count; });
		return count;
	};
	CHECK(regions() > 0);
	std::vector<TerrainPlacedBrick> none;
	for (const TerrainPlacedBrick &brick : flat.Volume->Bricks())
		none.push_back({brick.Key, nullptr, 0});
	REQUIRE(SetTerrainBricks(store, none));
	CHECK(regions() == 0);
	CHECK_FALSE(TerrainHit(TerrainSnapshotOf(store), {5, 90, 7}, {0, -1, 0}, 200, hit));
	(void)workspace;
}

namespace {
	std::atomic<size_t> asked = 0;
	float Counted(uint64_t, double x, double z) {
		++asked;
		return static_cast<float>(std::sin(x * 0.05) * std::cos(z * 0.04)) * 0.5f;
	}
}

// A height function may be slow, and a script looks straight down from the sky by the hundred.
TEST_CASE("a line straight down asks for few heights and ends on the ground", "[scene][terrain]") {
	RegisterSceneClasses();
	RegisterTerrainGenerator(core::Name("smooth_terrain.Counted"), Counted);
	ecs::Store store("terrain-line");
	InstallServices(store);
	Terrain &recipe = TerrainOf(store);
	recipe.Generator = core::Name("smooth_terrain.Counted");
	recipe.VerticalExtent = 200.0f;
	recipe.Enabled = true;
	store.GetMutable<SmoothTerrain>(TerrainInstanceOf(store))->Smooth = true;
	const TerrainSnapshot ground = TerrainSnapshotOf(store);
	TerrainFooting footing;
	std::array<double, 3> hit{};
	for (const double x : {0.0, 13.3, -71.8}) {
		REQUIRE(TerrainFootingAt(ground, x, x * 0.7, footing));
		asked = 0;
		REQUIRE(TerrainHit(ground, {x, 4000, x * 0.7}, {0, -1, 0}, 8000, hit));
		CHECK(asked <= 4);
		CHECK(hit[1] == Catch::Approx(footing.Height).margin(0.1));
	}
	// On whole numbers there is nothing to blend, so one height says it all.
	for (const auto &[x, z, most] : {std::tuple{12.0, -31.0, 1u}, {12.0, 0.5, 2u}, {-7.25, 40.0, 2u}}) {
		REQUIRE(TerrainFootingAt(ground, x, z, footing));
		asked = 0;
		REQUIRE(TerrainHit(ground, {x, 4000, z}, {0, -1, 0}, 8000, hit));
		CHECK(asked == most);
		CHECK(hit[1] == Catch::Approx(footing.Height).margin(0.1));
	}
	// One that crosses the land leaves its columns behind and still ends on it.
	REQUIRE(TerrainHit(ground, {-300, 150, 0}, core::Vector3{1.0f, -0.4f, 0.1f}.Unit(), 2000, hit));
	REQUIRE(TerrainFootingAt(ground, hit[0], hit[2], footing));
	CHECK(hit[1] == Catch::Approx(footing.Height).margin(0.1));
}

TEST_CASE("ground is filled up to a list of heights", "[scene][terrain]") {
	RegisterSceneClasses();
	ecs::Store store("terrain-heights");
	InstallServices(store);
	store.GetMutable<SmoothTerrain>(TerrainInstanceOf(store))->Smooth = true;
	// An island 300 metres wide, wider than a brush may be, two metres to a height: a
	// slope, a cliff between two columns, and bare floor round it.
	constexpr int32_t SIDE = 151;
	const auto heightOf = [](double x, double z) {
		const double away = std::hypot(x, z);
		if (x > 40.0) return away < 90.0 ? 14.0 : 0.0;
		return std::max(20.0 - away * 0.2, 0.0);
	};
	std::vector<float> heights;
	for (int32_t row = 0; row < SIDE; ++row)
		for (int32_t column = 0; column < SIDE; ++column)
			heights.push_back(float(heightOf(column * 2.0 - 150.0, row * 2.0 - 150.0)));
	TerrainEdit edit{
		.Shape = TerrainBrushShape::Heights,
		.Centre = {0, 0, 0},
		.Extent = {150, 10, 150},
		.Heights = heights,
		.HeightColumns = SIDE,
	};
	REQUIRE(EditTerrain(store, edit));
	const TerrainSnapshot island = TerrainSnapshotOf(store);
	const auto heightAt = [&](double x, double z) {
		std::array<double, 3> hit{};
		return TerrainHit(island, {x, 60, z}, {0, -1, 0}, 200, hit) ? hit[1] + 10.0 : -1.0;
	};
	float worst = 0.0f;
	for (int32_t row = 12; row < SIDE - 12; row += 3)
		for (int32_t column = 12; column < SIDE - 12; column += 3) {
			// Between the columns, where the ground runs straight.
			const double x = column * 2.0 - 149.0, z = row * 2.0 - 149.0, height = heightOf(x, z);
			// Not at the top, which is a point, nor beside the cliffs.
			if (height > 1.0 && std::hypot(x, z) > 10.0 && std::abs(x - 41.0) > 2.0 &&
				std::abs(std::hypot(x, z) - 90.0) > 5.0)
				worst = std::max(worst, float(std::abs(heightAt(x, z) - height)));
		}
	INFO("furthest from its height " << worst << " m");
	CHECK(worst < 0.05f);
	// Halfway down the cliff, in the middle between its two columns.
	CHECK(
		TerrainDistanceAt(island.Field(), {40.4, 2.0, 60.0}) *
			TerrainDistanceAt(island.Field(), {41.9, 2.0, 60.0}) <
		0.0f
	);
	// Where a height is zero nothing is added, not even a skin.
	CHECK(heightAt(-130.0, 100.0) == -1.0);
	CHECK(heightAt(120.0, 100.0) == -1.0);

	// Two side by side that overlap by some metres have no gap or wall between them.
	const std::vector<float> flat(4, 9.0f);
	edit.Heights = flat;
	edit.HeightColumns = 2;
	edit.Extent = {20, 10, 20};
	edit.Centre = {-200, 0, 0};
	REQUIRE(EditTerrain(store, edit));
	edit.Centre = {-236, 0, 0};
	REQUIRE(EditTerrain(store, edit));
	const TerrainSnapshot joined = TerrainSnapshotOf(store);
	for (double x = -225.0; x <= -215.0; x += 0.5)
		for (const double y : {-9.5, -5.0, -1.6})
			CHECK(TerrainDistanceAt(joined.Field(), {x, y, 0.0}) < 0.0f);

	// They add, take away and paint. The brushes that fall off from a middle have none here.
	edit.Kind = TerrainEditKind::Smooth;
	CHECK_FALSE(EditTerrain(store, edit));
	edit.Kind = TerrainEditKind::Flatten;
	CHECK_FALSE(EditTerrain(store, edit));
	edit.Kind = TerrainEditKind::Add;

	// Heights that do not fill the grid, or are none, are refused.
	std::vector<float> wrong(5, 1.0f);
	edit.Heights = wrong;
	CHECK_FALSE(EditTerrain(store, edit));
	wrong = {1.0f, NAN, 1.0f, 1.0f};
	edit.Heights = wrong;
	CHECK_FALSE(EditTerrain(store, edit));
	edit.Heights = {};
	CHECK_FALSE(EditTerrain(store, edit));
}

TEST_CASE("a filled slope is as steep and as painted from far as from near", "[scene][terrain]") {
	RegisterSceneClasses();
	ecs::Store store("terrain-far-slope");
	InstallServices(store);
	store.GetMutable<SmoothTerrain>(TerrainInstanceOf(store))->Smooth = true;
	// One metre up in eight along X, with another cover past the middle.
	constexpr int32_t SIDE = 257;
	constexpr double RISE = 1.0 / 8.0;
	std::vector<float> heights, cover;
	for (int32_t row = 0; row < SIDE; ++row)
		for (int32_t column = 0; column < SIDE; ++column) {
			heights.push_back(float(column * RISE) + 4.0f);
			// Where it does not lie it is under its own floor.
			cover.push_back(column > SIDE / 2 ? heights.back() : -6.0f);
		}
	TerrainEdit edit{
		.Shape = TerrainBrushShape::Heights,
		.Centre = {128, 32, 128},
		.Extent = {128, 32, 128},
		.Heights = heights,
		.HeightColumns = SIDE,
		.Material = 1,
	};
	REQUIRE(EditTerrain(store, edit));
	edit.Material = 5;
	edit.Heights = cover;
	REQUIRE(EditTerrain(store, edit));
	const TerrainSnapshot ground = TerrainSnapshotOf(store);

	const float level = 1.0f / std::sqrt(1.0f + float(RISE * RISE));
	const core::Vector3 up{-float(RISE) * level, level, 0.0f};
	for (uint8_t coarse = 0; coarse <= 4; ++coarse) {
		const float cell = ground.VoxelSize * float(1 << coarse), side = cell * TERRAIN_CHUNK_CELLS;
		size_t judged = 0, steep = 0, painted = 0;
		for (int32_t z = 0; float(z) * side < 256.0f; ++z)
			for (int32_t y = 0; float(y) * side < 64.0f; ++y)
				for (int32_t x = 0; float(x) * side < 256.0f; ++x) {
					const TerrainChunkSurface mesh = MeshTerrainChunk(
						ground.Field(), {x, y, z, coarse}, TerrainSurroundings::Uniform(coarse)
					);
					for (const TerrainVertex &vertex : mesh.Vertices) {
						const float at =
							float(x) * side + float(vertex.Position[0]) / TERRAIN_VERTEX_STEPS * cell;
						const float deep =
							float(z) * side + float(vertex.Position[2]) / TERRAIN_VERTEX_STEPS * cell;
						const float high =
							float(y) * side + float(vertex.Position[1]) / TERRAIN_VERTEX_STEPS * cell;
						// The walls it ends in, and cells that reach down to its underside.
						const float rim = 3.0f * cell;
						if (at < rim || at > 256.0f - rim || deep < rim || deep > 256.0f - rim ||
							high < cell + 2.0f)
							continue;
						++judged;
						steep += UnpackTerrainNormal(vertex.Normal).Dot(up) < 0.9976f ? 1 : 0;
						if (std::abs(at - 128.0f) > cell + 1.0f)
							painted += vertex.Material == (at > 128.0f ? 5 : 1) ? 0 : 1;
					}
				}
		INFO(
			"level " << int(coarse) << ": " << judged << " vertices, " << steep << " over 4 degrees off, "
					 << painted << " of the wrong cover"
		);
		CHECK(judged > 50);
		CHECK(steep == 0);
		CHECK(painted == 0);
	}
}

TEST_CASE("edited ground survives a file and a message, and refuses broken bytes", "[scene][terrain]") {
	RegisterSceneClasses();
	ecs::Store store("smooth-terrain-file");
	InstallServices(store);
	store.GetMutable<SmoothTerrain>(TerrainInstanceOf(store))->Smooth = true;
	REQUIRE(EditTerrain(store, {.Centre = {10, 0, -10}, .Extent = {9, 9, 9}, .Material = 7}));
	const auto held = TerrainSnapshotOf(store).Volume;

	// Which is also what a late joiner is sent.
	core::ByteWriter saved;
	REQUIRE(store.Save(saved));
	ecs::Store restored("smooth-terrain-restored");
	core::ByteReader loader(saved.Bytes());
	REQUIRE(restored.Load(loader));
	std::vector<TerrainBrickKey> changed;
	ChangedTerrainBricks(*held, *TerrainSnapshotOf(restored).Volume, changed);
	CHECK(changed.empty());
	CHECK(HasSmoothTerrain(restored));

	// The same through the text a saved document holds.
	ecs::Store other("smooth-terrain-copy");
	InstallServices(other);
	const ecs::Entity ground = TerrainInstanceOf(other);
	other.GetMutable<SmoothTerrain>(ground)->Smooth = true;
	size_t copied = 0;
	store.Each<const TerrainRegion>([&](ecs::Entity instance, const TerrainRegion &region) {
		std::string text;
		REQUIRE(store.GetProperty(instance, core::Name("Bricks"), &text, sizeof(text)));
		const ecs::Entity made =
			other.CreateInstance(ecs::Classes::Find(core::Name("TerrainRegion")), "Region");
		REQUIRE(other.SetParent(made, ground));
		REQUIRE(other.SetProperty(made, core::Name("Bricks"), &text, sizeof(text)));
		CHECK(other.Get<TerrainRegion>(made)->Key == region.Key);
		// Cut short anywhere it is refused and the ground stays.
		for (size_t size = 0; size < text.size(); size += 31) {
			const std::string cut = text.substr(0, size);
			CHECK_FALSE(other.SetProperty(made, core::Name("Bricks"), &cut, sizeof(cut)));
		}
		CHECK(other.Get<TerrainRegion>(made)->Key == region.Key);
		++copied;
	});
	CHECK(copied > 0);
	ChangedTerrainBricks(*held, *TerrainSnapshotOf(other).Volume, changed = {});
	CHECK(changed.empty());

	// A replica is told its ground.
	other.SetAdoptOnly(true);
	CHECK_FALSE(EditTerrain(other, {.Extent = {4, 4, 4}}));
}

TEST_CASE("painted water stays where it is put, beside ground that knows nothing of it", "[scene][terrain]") {
	RegisterSceneClasses();
	ecs::Store store("painted-water");
	InstallServices(store);
	const ecs::Entity terrain = TerrainInstanceOf(store);
	store.GetMutable<SmoothTerrain>(terrain)->Smooth = true;
	REQUIRE(
		EditTerrain(store, {.Shape = TerrainBrushShape::Box, .Centre = {0, -8, 0}, .Extent = {12, 8, 12}})
	);
	const TerrainSnapshot ground = TerrainSnapshotOf(store);
	const auto bodies = [&](ecs::Store &world) {
		size_t count = 0;
		world.Each<const WaterBody>([&](ecs::Entity body, const WaterBody &water) {
			CHECK(water.Shape == WaterShape::Terrain);
			CHECK(world.ParentOf(body) == TerrainInstanceOf(world));
			++count;
		});
		return count;
	};
	std::array<double, 3> low, high;
	CHECK_FALSE(PaintedWaterBounds(PaintedWaterOf(store), low, high));
	CHECK(bodies(store) == 0);

	// Two slabs of water, one over the other, and a ball far off.
	const auto slab = [](double y) {
		return TerrainEdit{.Shape = TerrainBrushShape::Box, .Centre = {0, y, 0}, .Extent = {6, 2, 6}};
	};
	REQUIRE(EditTerrain(store, slab(10), TerrainMatter::Water));
	const auto one = PaintedWaterOf(store).Volume;
	REQUIRE(EditTerrain(store, slab(30), TerrainMatter::Water));
	REQUIRE(EditTerrain(store, {.Centre = {100, 5, 0}, .Extent = {6, 6, 6}}, TerrainMatter::Water));
	CHECK(bodies(store) == 1);
	// The ground is the very same object: nothing that was made from it is made again.
	CHECK(TerrainSnapshotOf(store).Volume == ground.Volume);

	const auto check = [&](ecs::Store &world) {
		const TerrainSnapshot water = PaintedWaterOf(world);
		PaintedWaterSpan span;
		const auto near = [](double value) { return Catch::Approx(value).margin(0.05); };
		REQUIRE(PaintedWaterAt(water, {1.3, 10.2, 2.7}, span));
		CHECK(span.Top == near(12));
		CHECK(span.Bottom == near(8));
		CHECK(span.Normal.Y > 0.999f);
		// Between the two the lower is the one under a place, and over both the upper.
		REQUIRE(PaintedWaterAt(water, {1.3, 20, 2.7}, span));
		CHECK(span.Top == near(12));
		REQUIRE(PaintedWaterAt(water, {1.3, 99, 2.7}, span));
		CHECK(span.Top == near(32));
		CHECK(span.Bottom == near(28));
		REQUIRE(PaintedWaterAt(water, {1.3, 28.4, 2.7}, span));
		CHECK(span.Top == near(32));
		CHECK_FALSE(PaintedWaterAt(water, {1.3, 7.5, 2.7}, span));
		CHECK_FALSE(PaintedWaterAt(water, {8.5, 10, 0}, span));
		// A ball: its top leans out from its middle.
		REQUIRE(PaintedWaterAt(water, {103, 5, 0}, span));
		CHECK(span.Top == Catch::Approx(5 + std::sqrt(27.0)).margin(0.1));
		CHECK(span.Bottom == Catch::Approx(5 - std::sqrt(27.0)).margin(0.1));
		CHECK(span.Normal.X == Catch::Approx(0.5).margin(0.06));
		CHECK_FALSE(PaintedWaterAt(water, {std::numeric_limits<double>::quiet_NaN(), 0, 0}, span));
		REQUIRE(PaintedWaterBounds(water, low, high));
		CHECK((low[0] <= -6 && low[1] <= 8 && high[0] >= 106 && high[1] >= 32));
	};
	check(store);

	// A file, and the text of a saved document, keep water water.
	core::ByteWriter saved;
	REQUIRE(store.Save(saved));
	ecs::Store restored("painted-water-restored");
	core::ByteReader loader(saved.Bytes());
	REQUIRE(restored.Load(loader));
	check(restored);
	ecs::Store other("painted-water-copy");
	InstallServices(other);
	other.GetMutable<SmoothTerrain>(TerrainInstanceOf(other))->Smooth = true;
	store.Each<const TerrainRegion>([&](ecs::Entity instance, const TerrainRegion &region) {
		std::string text;
		REQUIRE(store.GetProperty(instance, core::Name("Bricks"), &text, sizeof(text)));
		const ecs::Entity made =
			other.CreateInstance(ecs::Classes::Find(core::Name("TerrainRegion")), "Region");
		REQUIRE(other.SetParent(made, TerrainInstanceOf(other)));
		REQUIRE(other.SetProperty(made, core::Name("Bricks"), &text, sizeof(text)));
		CHECK(other.Get<TerrainRegion>(made)->Matter == region.Matter);
	});
	check(other);
	std::vector<TerrainBrickKey> changed;
	ChangedTerrainBricks(*ground.Volume, *TerrainSnapshotOf(other).Volume, changed);
	CHECK(changed.empty());

	// Whole bricks put back are an undo, and take the regions they empty with them.
	const auto now = PaintedWaterOf(store).Volume;
	ChangedTerrainBricks(*now, *one, changed);
	REQUIRE(!changed.empty());
	std::vector<TerrainPlacedBrick> before;
	for (const TerrainBrickKey &key : changed) {
		const auto held = std::ranges::find(one->Bricks(), key, &TerrainPlacedBrick::Key);
		before.push_back({key, held == one->Bricks().end() ? nullptr : held->Brick});
	}
	REQUIRE(SetTerrainBricks(store, before, TerrainMatter::Water));
	ChangedTerrainBricks(*one, *PaintedWaterOf(store).Volume, changed = {});
	CHECK(changed.empty());
	// Drained, there is none, and the ground still stands.
	TerrainEdit drain = slab(10);
	drain.Kind = TerrainEditKind::Subtract;
	drain.Extent = {10, 6, 10};
	REQUIRE(EditTerrain(store, drain, TerrainMatter::Water));
	CHECK_FALSE(PaintedWaterBounds(PaintedWaterOf(store), low, high));
	CHECK(TerrainSnapshotOf(store).Volume == ground.Volume);
}

TEST_CASE("ground from a file or the wire keeps to what a script may set", "[scene][terrain]") {
	RegisterSceneClasses();
	const auto described = [](const char *name) -> const ecs::TypeDescriptor & {
		return ecs::Components::Describe(ecs::Components::Find(core::Name(name)));
	};
	const float none = std::numeric_limits<float>::quiet_NaN();
	const float endless = std::numeric_limits<float>::infinity();

	// A layer's numbers are brought into range, and what is no number is the
	// default.
	{
		TerrainLayer sent;
		sent.Colour = {none, 0.5f, endless};
		sent.Roughness = 7.0f;
		sent.MinimumSlope = -40.0f;
		sent.MaximumSlope = 1.0e30f;
		sent.MinimumHeight = -1.0e30f;
		sent.MaximumHeight = none;
		sent.SlopeBlend = -1.0f;
		sent.HeightBlend = 1.0e30f;
		sent.From = -5.0f;
		sent.CrownSize = 1.0e30f;
		sent.TileSize = 0.0f;
		sent.NearWater = 1.0e30f;
		sent.TurfHeight = 1.0e30f;
		sent.TurfFrom = none;
		sent.TurfSize = 0.0f;
		sent.TurfColour = {0.5f, none, 0.25f};
		sent.Cover = -3.0f;
		sent.PatchSize = 0.0f;
		sent.UnderTrees = 1.0e30f;
		sent.MinimumTemperature = -1.0e30f;
		sent.MaximumTemperature = none;
		sent.TemperatureBlend = -2.0f;
		sent.MinimumMoisture = 0.25f;
		sent.MaximumMoisture = 9.0f;
		sent.MoistureBlend = none;
		sent.MinimumRock = -1.0f;
		sent.MaximumRock = 0.75f;
		sent.Material = core::Name("rock.amaterial");
		sent.Index = 250;
		core::ByteWriter writer;
		described("scene.TerrainLayer").Write(writer, &sent, 1);
		core::ByteReader reader(writer.Bytes());
		TerrainLayer got;
		described("scene.TerrainLayer").Read(reader, &got, 1);
		REQUIRE_FALSE(reader.Failed());
		CHECK(got.Colour.R == 1.0f);
		CHECK(got.Colour.G == 0.5f);
		CHECK(got.Colour.B == 1.0f);
		CHECK(got.Roughness == 1.0f);
		CHECK(got.MinimumSlope == 0.0f);
		CHECK(got.MaximumSlope == 180.0f);
		CHECK(got.MinimumHeight == -1.0e6f);
		CHECK(got.MaximumHeight == 1.0e6f);
		CHECK(got.SlopeBlend == 0.0f);
		CHECK(got.HeightBlend == 100000.0f);
		CHECK(got.From == 0.0f);
		CHECK(got.CrownSize == 1024.0f);
		CHECK(got.TileSize == 0.05f);
		CHECK(got.NearWater == RiverNetwork::SHORE - 1.0f);
		CHECK(got.TurfHeight == 4.0f);
		CHECK(got.TurfFrom == 60.0f);
		CHECK(got.TurfSize == 0.05f);
		CHECK(got.TurfColour.R == 0.5f);
		CHECK(got.TurfColour.G == 1.0f);
		CHECK(got.TurfColour.B == 0.25f);
		CHECK(got.Cover == 0.0f);
		CHECK(got.PatchSize == 1.0f);
		CHECK(got.UnderTrees == 1.0f);
		CHECK(got.MinimumTemperature == -1000.0f);
		CHECK(got.MaximumTemperature == 1000.0f);
		CHECK(got.TemperatureBlend == 0.0f);
		CHECK(got.MinimumMoisture == 0.25f);
		CHECK(got.MaximumMoisture == 1.0f);
		CHECK(got.MoistureBlend == 0.15f);
		CHECK(got.MinimumRock == 0.0f);
		CHECK(got.MaximumRock == 0.75f);
		CHECK(got.Material == sent.Material);
		CHECK(got.Index == MAXIMUM_TERRAIN_LAYERS - 1);
	}

	// A region out of the lattice, or painted with a layer no world has, is
	// refused, and the row it would have replaced stays.
	const auto brick = [](uint8_t material) {
		auto made = std::make_shared<TerrainBrick>();
		made->Distance.fill(-64);
		made->Material.fill(material);
		return made;
	};
	const auto read = [&](const TerrainRegion &sent, TerrainRegion &got) {
		core::ByteWriter writer;
		described("scene.TerrainRegion").Write(writer, &sent, 1);
		core::ByteReader reader(writer.Bytes());
		described("scene.TerrainRegion").Read(reader, &got, 1);
		return !reader.Failed();
	};
	constexpr int32_t FURTHEST = (1 << 27) / (TERRAIN_BRICK * TERRAIN_REGION);
	for (const auto &[place, material, good] : std::vector<std::tuple<std::array<int32_t, 3>, int, bool>>{
			 {{1, 2, 3}, 0, true},
			 {{1, 2, 3}, int(MAXIMUM_TERRAIN_LAYERS) - 1, true},
			 {{1, 2, 3}, TERRAIN_NATURAL, true},
			 {{-FURTHEST, FURTHEST - 1, 0}, 3, true},
			 {{1, 2, 3}, int(MAXIMUM_TERRAIN_LAYERS), false},
			 {{1, 2, 3}, 200, false},
			 {{FURTHEST, 0, 0}, 3, false},
			 {{0, -FURTHEST - 1, 0}, 3, false},
			 {{0, 0, std::numeric_limits<int32_t>::min()}, 3, false}
		 }) {
		INFO(place[0] << " " << place[1] << " " << place[2] << " painted " << material);
		TerrainRegion sent, got;
		std::tie(sent.X, sent.Y, sent.Z) = std::tie(place[0], place[1], place[2]);
		sent.Bricks[0] = brick(uint8_t(material));
		CHECK(read(sent, got) == good);
		CHECK((got.Bricks[0] != nullptr) == good);
		CHECK((got.Key != 0) == good);
	}

	// A recipe as tall as a float goes, and a tower of bricks to the top of the
	// lattice over one square: a tick's work stays bounded.
	RegisterTerrainGenerator(core::Name("smooth_terrain_test.Hostile"), TestHeight);
	ecs::Store store("smooth-terrain-hostile");
	const ecs::Entity workspace = InstallServices(store);
	const ecs::Entity terrain = TerrainInstanceOf(store);
	{
		Terrain &recipe = *store.GetMutable<Terrain>(terrain);
		recipe.Generator = core::Name("smooth_terrain_test.Hostile");
		recipe.VerticalExtent = 1.0e30f;
		recipe.ViewDistance = 1.0e30f;
		recipe.Enabled = true;
		SmoothTerrain &smooth = *store.GetMutable<SmoothTerrain>(terrain);
		smooth = {.VoxelSize = none, .Horizon = endless, .Detail = -3.0f, .Smooth = true};
	}
	CHECK(TerrainSnapshotOf(store).VerticalExtent == 100000.0f);
	CHECK(TerrainSnapshotOf(store).VoxelSize == 1.0f);
	store.GetMutable<Terrain>(terrain)->VerticalExtent = endless;
	CHECK(TerrainSnapshotOf(store).VerticalExtent == 0.0f);
	store.GetMutable<Terrain>(terrain)->ViewDistance = none;
	CHECK(TerrainSettings(store).ViewDistance == 0.0f);
	store.GetMutable<Terrain>(terrain)->VerticalExtent = 26.0f;
	store.GetMutable<Terrain>(terrain)->ViewDistance = 1.0e30f;

	constexpr int32_t STACK = 2000;
	for (int32_t step = 0; step < STACK; ++step) {
		const ecs::Entity made =
			store.CreateInstance(ecs::Classes::Find(core::Name("TerrainRegion")), "Region");
		REQUIRE(store.SetParent(made, terrain));
		TerrainRegion sent, got;
		sent.Y = 4 + step * ((FURTHEST - 5) / STACK);
		sent.Bricks[0] = brick(3);
		REQUIRE(read(sent, got));
		store.Set(made, std::move(got));
	}
	const ecs::Entity eye = store.CreateInstance(ecs::Classes::Find(core::Name("Camera")), "Eye");
	REQUIRE(store.SetParent(eye, workspace));
	store.SetResource(ActiveCamera{eye});
	int rounds = 0;
	while (StreamTerrain(store) != 0 && rounds < 400)
		++rounds;
	CHECK(rounds < 400);
	std::set<int64_t> heights;
	size_t squares = 0;
	store.Each<const TerrainChunk, const EditableMesh, const Transform>(
		[&](ecs::Entity, const TerrainChunk &, const EditableMesh &mesh, const Transform &placed) {
			++squares;
			for (const core::Vector3 &corner : mesh.Positions)
				heights.insert(int64_t(std::floor((placed.Frame.Position.Y + corner.Y) / 32.0f)));
		}
	);
	// As many squares as the limit, some of the tower solid, and no more of it than
	// the limit either.
	CHECK(squares == 512);
	CHECK(heights.size() > 4);
	CHECK(heights.size() <= 24);
}

TEST_CASE("ground gathered edit by edit is the ground gathered at once", "[scene][terrain]") {
	RegisterSceneClasses();
	const auto world = [](const char *name) {
		auto store = std::make_unique<ecs::Store>(name);
		const ecs::Entity workspace = InstallServices(*store);
		store->GetMutable<SmoothTerrain>(TerrainInstanceOf(*store))->Smooth = true;
		store->GetMutable<Terrain>(TerrainInstanceOf(*store))->ViewDistance = 200.0f;
		const ecs::Entity eye = store->CreateInstance(ecs::Classes::Find(core::Name("Camera")), "Eye");
		REQUIRE(store->SetParent(eye, workspace));
		store->SetResource(ActiveCamera{eye});
		return store;
	};
	const auto live = world("smooth-terrain-live");
	// The volume and what every collider was made from, against a world that has
	// the same regions and never saw an edit.
	const auto compare = [&](size_t expected) {
		const auto fresh = world("smooth-terrain-fresh");
		std::vector<std::pair<uint64_t, TerrainRegion>> regions;
		live->Each<const TerrainRegion>([&](ecs::Entity entity, const TerrainRegion &region) {
			regions.emplace_back(entity.Id, region);
		});
		std::ranges::sort(regions, {}, [](const auto &row) { return row.first; });
		for (const auto &[entity, region] : regions) {
			const ecs::Entity made =
				fresh->CreateInstance(ecs::Classes::Find(core::Name("TerrainRegion")), "Region");
			REQUIRE(fresh->SetParent(made, TerrainInstanceOf(*fresh)));
			fresh->Set(made, region);
		}
		const auto left = TerrainSnapshotOf(*live).Volume, right = TerrainSnapshotOf(*fresh).Volume;
		REQUIRE(left->Bricks().size() == right->Bricks().size());
		CHECK((left->Bricks().size() > 0) == (expected > 0));
		CHECK(std::ranges::equal(left->Bricks(), right->Bricks(), [](const auto &one, const auto &other) {
			return one.Key == other.Key && one.Signature == other.Signature;
		}));
		const auto chunks = [](ecs::Store &store) {
			for (int round = 0; round < 200 && StreamTerrain(store, 64) != 0; ++round) {}
			std::map<std::pair<int32_t, int32_t>, uint64_t> out;
			store.Each<const TerrainChunk>([&](ecs::Entity, const TerrainChunk &chunk) {
				out[{chunk.X, chunk.Z}] = chunk.Signature;
			});
			return out;
		};
		const auto at = chunks(*live);
		CHECK(at == chunks(*fresh));
		CHECK(at.size() >= expected);
	};
	const auto dab = [&](TerrainEditKind kind, std::array<double, 3> place, float radius) {
		REQUIRE(EditTerrain(*live, {.Kind = kind, .Centre = place, .Extent = {radius, radius, radius}}));
		(void)TerrainSnapshotOf(*live);
	};
	for (int step = 0; step < 12; ++step)
		dab(TerrainEditKind::Add, {step * 13.0 - 80.0, (step % 3) * 30.0 - 40.0, step * step * 0.9}, 7.0f);
	compare(8);
	dab(TerrainEditKind::Subtract, {-54.0, 20.0, 3.0}, 9.0f);
	dab(TerrainEditKind::Subtract, {-80.0, -40.0, 0.0}, 12.0f);
	compare(8);

	// Two regions at one place: the first counts, and the other when that one goes.
	std::vector<ecs::Entity> held;
	live->Each<const TerrainRegion>([&](ecs::Entity entity, const TerrainRegion &) {
		held.push_back(entity);
	});
	std::ranges::sort(held, {}, &ecs::Entity::Id);
	TerrainRegion twin = *live->Get<TerrainRegion>(held[2]);
	const TerrainRegion moved = *live->Get<TerrainRegion>(held[4]);
	twin.Bricks = moved.Bricks;
	twin.Signatures = moved.Signatures;
	twin.Key ^= 0x5555;
	const ecs::Entity second =
		live->CreateInstance(ecs::Classes::Find(core::Name("TerrainRegion")), "Region");
	REQUIRE(live->SetParent(second, TerrainInstanceOf(*live)));
	live->Set(second, twin);
	compare(8);
	live->DestroyInstance(held[2]);
	compare(8);
	for (const ecs::Entity entity : held)
		if (live->Alive(entity)) live->DestroyInstance(entity);
	live->DestroyInstance(second);
	compare(0);
}

TEST_CASE(
	"smooth ground collides where it is, round each viewer, wherever the origin is", "[scene][terrain]"
) {
	RegisterSceneClasses();
	RegisterTerrainGenerator(core::Name("smooth_terrain_test.Hill"), TestHeight);
	ecs::Store store("smooth-terrain-collision");
	const ecs::Entity workspace = InstallServices(store);
	const ecs::Entity terrain = TerrainInstanceOf(store);
	{
		Terrain &recipe = *store.GetMutable<Terrain>(terrain);
		recipe.Generator = core::Name("smooth_terrain_test.Hill");
		recipe.VerticalExtent = 26.0f;
		recipe.ViewDistance = 64.0f;
		recipe.Enabled = true;
		store.GetMutable<SmoothTerrain>(terrain)->Smooth = true;
	}
	const ecs::Entity eye = store.CreateInstance(ecs::Classes::Find(core::Name("Camera")), "Eye");
	REQUIRE(store.SetParent(eye, workspace));
	store.GetMutable<Transform>(eye)->Frame = core::CFrame({100.0f, 30.0f, 20.0f});
	store.SetResource(ActiveCamera{eye});

	size_t built = 0;
	for (int round = 0; round < 64; ++round)
		built += StreamTerrain(store, 4);
	CHECK(built >= 9);
	// Every corner of every collider lies on the ground.
	const auto check = [&] {
		const TerrainSnapshot ground = TerrainSnapshotOf(store);
		size_t corners = 0, chunks = 0;
		float worst = 0.0f;
		store.Each<const TerrainChunk, const EditableMesh, const Transform, const Collider>(
			[&](ecs::Entity,
				const TerrainChunk &,
				const EditableMesh &mesh,
				const Transform &placed,
				const Collider &collider) {
				if (mesh.Positions.empty()) return;
				++chunks;
				CHECK(collider.Geometry.IsValid());
				for (const core::Vector3 &corner : mesh.Positions) {
					const core::Vector3 at = placed.Frame.PointToWorldSpace(corner);
					worst = std::max(worst, std::abs(TerrainDistanceAt(ground.Field(), {at.X, at.Y, at.Z})));
					++corners;
				}
			}
		);
		CHECK(chunks >= 9);
		CHECK(corners > 5000);
		// A vertex is the middle of its cell's crossings, so on a bend it is a part
		// of a voxel off.
		CHECK(worst < 0.6f);
		return chunks;
	};
	const size_t chunks = check();
	CHECK(StreamTerrain(store, 64) == 0);
	REQUIRE(chunks > 12);

	// Digging builds the columns it touched again and no others.
	std::array<double, 3> hit{};
	REQUIRE(TerrainHit(TerrainSnapshotOf(store), {100, 90, 20}, {0, -1, 0}, 200, hit));
	REQUIRE(EditTerrain(store, {.Kind = TerrainEditKind::Subtract, .Centre = hit, .Extent = {4, 4, 4}}));
	size_t again = 0;
	for (int round = 0; round < 16; ++round)
		again += StreamTerrain(store, 4);
	CHECK(again >= 1);
	// The bricks it changed are 32 voxels each way, and a column reads three past
	// its own, so two columns one way and three the other.
	CHECK(again <= 6);
	CHECK(check() == chunks);

	// Far off, the ones left behind go.
	store.GetMutable<Transform>(eye)->Frame = core::CFrame({5000.0f, 30.0f, 20.0f});
	for (int round = 0; round < 64; ++round)
		(void)StreamTerrain(store, 4);
	store.Each<const TerrainChunk>([&](ecs::Entity, const TerrainChunk &chunk) {
		CHECK(std::abs(chunk.X * 32.0f - 5000.0f) < 200.0f);
	});
	// Off again, the grid is back.
	store.GetMutable<SmoothTerrain>(terrain)->Smooth = false;
	for (int round = 0; round < 64; ++round)
		(void)StreamTerrain(store, 4);
	size_t grid = 0;
	store.Each<const TerrainChunk, const Visual>([&](
													 ecs::Entity, const TerrainChunk &, const Visual &visual
												 ) { grid += visual.Mesh.IsValid() ? 1 : 0; });
	CHECK(grid > 0);
}

TEST_CASE(
	"the ground under a point and the edits of an area stay where they are when the origin moves",
	"[scene][terrain]"
) {
	RegisterSceneClasses();
	RegisterTerrainGenerator(core::Name("smooth_terrain_test.Footing"), TestHeight);
	ecs::Store store("smooth-terrain-footing");
	const ecs::Entity workspace = InstallServices(store);
	const ecs::Entity terrain = TerrainInstanceOf(store);
	{
		Terrain &recipe = *store.GetMutable<Terrain>(terrain);
		recipe.Generator = core::Name("smooth_terrain_test.Footing");
		recipe.VerticalExtent = 26.0f;
		recipe.ViewDistance = 64.0f;
		recipe.Enabled = true;
		store.GetMutable<SmoothTerrain>(terrain)->Smooth = true;
	}
	// Far from zero, where a place that forgets the origin is somewhere else.
	constexpr double X = 6000.0, Z = -3000.0;
	const auto footing = [&](double x, double z) {
		TerrainFooting out;
		REQUIRE(TerrainFootingAt(TerrainSnapshotOf(store), x, z, out));
		return out;
	};

	// Untouched it is the height function, facing up its slope.
	float worst = 0.0f;
	for (int32_t step = 0; step < 400; ++step) {
		const double x = X + step * 0.37, z = Z - step * 0.61;
		const TerrainFooting stood = footing(x, z);
		worst = std::max(worst, std::abs(float(stood.Height) - Hill(nullptr, x, z)));
		CHECK(stood.Normal.Y > 0.3f);
	}
	CHECK(worst < 0.15f);

	// A pit and a mound change what is under them and nothing beside them.
	const double ground = footing(X, Z).Height, beside = footing(X + 60, Z).Height;
	const std::array<double, 2> low{X - 8, Z - 8}, high{X + 8, Z + 8};
	const auto edits = [&](double by) {
		return TerrainEditSignature(TerrainSnapshotOf(store), {low[0] + by, low[1]}, {high[0] + by, high[1]});
	};
	CHECK(edits(0) == 0);
	const TerrainVolume before = *TerrainSnapshotOf(store).Volume;
	REQUIRE(
		EditTerrain(store, {.Kind = TerrainEditKind::Subtract, .Centre = {X, ground, Z}, .Extent = {5, 5, 5}})
	);
	const double pit = footing(X, Z).Height;
	CHECK(pit == Catch::Approx(ground - 5.0).margin(0.2));
	CHECK(footing(X + 60, Z).Height == beside);
	const uint64_t dug = edits(0);
	CHECK(dug != 0);
	CHECK(edits(60) == 0);
	// The changed rectangle holds the pit and no more than the bricks it reaches.
	const auto area = [&](std::array<double, 2> &from, std::array<double, 2> &to) {
		return ChangedTerrainArea(before, *TerrainSnapshotOf(store).Volume, 1.0f, from, to);
	};
	std::array<double, 2> from{7.0, 7.0}, to{7.0, 7.0};
	CHECK_FALSE(ChangedTerrainArea(before, before, 1.0f, from, to));
	CHECK(from == std::array{7.0, 7.0});
	REQUIRE(area(from, to));
	for (size_t axis = 0; axis < 2; ++axis) {
		const double middle = axis == 0 ? X : Z;
		CHECK(from[axis] <= middle - 5.0);
		CHECK(from[axis] >= middle - 5.0 - 2.0 - TERRAIN_BRICK - 2.0);
		CHECK(to[axis] >= middle + 5.0);
		CHECK(to[axis] <= middle + 5.0 + 2.0 + TERRAIN_BRICK + 2.0);
	}
	// High over it a slab, with air between: something set down stands on that.
	REQUIRE(EditTerrain(
		store,
		{.Shape = TerrainBrushShape::Box, .Centre = {X, ground + 90, Z}, .Extent = {6, 3, 6}, .Material = 5}
	));
	const TerrainFooting slab = footing(X, Z);
	CHECK(slab.Height == Catch::Approx(ground + 93.0).margin(0.2));
	CHECK(slab.Normal.Y > 0.99f);
	CHECK(slab.Material == 5);
	CHECK(edits(0) != dug);

	// Who brings the heights of the four columns gets the same ground: under the slab, over the
	// pit's rim and where nothing was touched.
	const TerrainSnapshot snapshot = TerrainSnapshotOf(store);
	const TerrainField field = snapshot.Field();
	const double voxel = snapshot.VoxelSize;
	size_t apart = 0;
	for (int32_t step = 0; step < 400; ++step) {
		const double x = X - 20 + step * 0.17, z = Z + 9 - step * 0.05;
		const auto column = int32_t(std::floor(x / voxel)), row = int32_t(std::floor(z / voxel));
		std::array<float, 4> heights{};
		for (size_t corner = 0; corner < 4; ++corner)
			heights[corner] = field.HeightAt(column + int32_t(corner & 1), row + int32_t(corner >> 1));
		TerrainFooting given;
		REQUIRE(TerrainFootingAt(snapshot, x, z, heights, given));
		const TerrainFooting own = footing(x, z);
		apart +=
			given.Height != own.Height || !(given.Normal == own.Normal) || given.Material != own.Material;
	}
	CHECK(apart == 0);
	// Beside the slab the fall goes on to the ground, past the empty air.
	CHECK(footing(X + 12, Z).Height == Catch::Approx(Hill(nullptr, X + 12, Z)).margin(0.2));

	// The same answers, and the same colliders in the world, wherever the origin is.
	const ecs::Entity eye = store.CreateInstance(ecs::Classes::Find(core::Name("Camera")), "Eye");
	REQUIRE(store.SetParent(eye, workspace));
	store.GetMutable<Transform>(eye)->Frame = core::CFrame({float(X), 30.0f, float(Z)});
	store.SetResource(ActiveCamera{eye});
	const auto settle = [&] {
		for (int round = 0; round < 64; ++round)
			(void)StreamTerrain(store, 4);
	};
	settle();
	const auto places = [&] {
		std::map<std::pair<int32_t, int32_t>, std::array<double, 3>> out;
		store.Each<const TerrainChunk, const Transform>(
			[&](ecs::Entity, const TerrainChunk &chunk, const Transform &placed) {
				const world::WorldPoint at = world::WorldPointOf(store, placed.Frame.Position);
				out[{chunk.X, chunk.Z}] = {at.X, at.Y, at.Z};
			}
		);
		return out;
	};
	const auto stood = places();
	const uint64_t marked = edits(0);
	const double top = footing(X, Z).Height;
	REQUIRE(stood.size() >= 9);
	REQUIRE(area(from, to));
	std::array<double, 2> fromNow{}, toNow{};
	REQUIRE(world::ShiftWorldOrigin(store, {6, 0, -3}));
	REQUIRE(store.Get<Transform>(eye)->Frame.Position.X == float(X - 6.0 * 1024.0));
	// Nothing is built again, because nothing moved in the world.
	CHECK(StreamTerrain(store, 64) == 0);
	CHECK(footing(X, Z).Height == top);
	CHECK(edits(0) == marked);
	REQUIRE(area(fromNow, toNow));
	CHECK(fromNow == from);
	CHECK(toNow == to);
	CHECK(places() == stood);
	// Built from nothing under the new origin it is the same ground.
	std::vector<ecs::Entity> chunks;
	store.Each<const TerrainChunk>([&](ecs::Entity chunk, const TerrainChunk &) { chunks.push_back(chunk); });
	for (const ecs::Entity chunk : chunks)
		store.DestroyInstance(chunk);
	settle();
	const auto again = places();
	REQUIRE(again.size() == stood.size());
	for (const auto &[square, at] : stood)
		for (size_t axis = 0; axis < 3; ++axis)
			CHECK(again.at(square)[axis] == Catch::Approx(at[axis]).margin(0.01));

	// Taken back, the area is as if nobody had been there.
	std::vector<TerrainBrickKey> changed;
	ChangedTerrainBricks(before, *TerrainSnapshotOf(store).Volume, changed);
	std::vector<TerrainPlacedBrick> gone;
	for (const TerrainBrickKey &key : changed)
		gone.push_back({key, nullptr, 0});
	REQUIRE(SetTerrainBricks(store, gone));
	CHECK(edits(0) == 0);
	CHECK(footing(X, Z).Height == ground);
}

TEST_CASE("a brick is written as the longest runs of equal corners", "[scene]") {
	// The reader takes any split into runs, so only this holds the bytes still.
	const auto plain = [](core::ByteWriter &writer, const auto &corners) {
		for (size_t at = 0; at < corners.size();) {
			size_t length = 1;
			while (length < 256 && at + length < corners.size() && corners[at + length] == corners[at])
				++length;
			writer.WriteUInt8(uint8_t(length - 1));
			writer.WriteUInt8(uint8_t(corners[at]));
			at += length;
		}
	};
	uint32_t state = 7;
	const auto next = [&state](uint32_t limit) {
		state = state * 1664525u + 1013904223u;
		return (state >> 8) % limit;
	};
	for (const uint32_t longest : {1u, 3u, 9u, 40u, 255u, 256u, 257u, 700u, 5000u}) {
		TerrainBrick brick;
		for (size_t at = 0; at < brick.Distance.size();) {
			const size_t end = std::min(brick.Distance.size(), at + 1 + next(longest));
			const auto value = int8_t(int32_t(next(256)) - 128);
			for (; at < end; ++at) {
				brick.Distance[at] = value;
				brick.Material[at] = uint8_t(value) % MAXIMUM_TERRAIN_LAYERS;
			}
		}
		core::ByteWriter wanted;
		plain(wanted, brick.Distance);
		plain(wanted, brick.Material);
		core::ByteWriter written;
		WriteTerrainBrick(written, brick);
		REQUIRE(std::ranges::equal(written.Bytes(), wanted.Bytes()));
		core::ByteReader reader(written.Bytes());
		TerrainBrick back;
		REQUIRE(ReadTerrainBrick(reader, back));
		CHECK(back == brick);
	}
}
