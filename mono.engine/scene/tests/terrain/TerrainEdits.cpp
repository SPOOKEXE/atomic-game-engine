// An edit gives the bricks a walk over every corner gives, and ground with bricks in it is
// meshed as a search for each corner has it.

#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/RoundGround.hpp>
#include <engine/scene/terrain/TerrainSurface.hpp>
#include <engine/scene/terrain/TerrainVolume.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.scene.terrainedits");
TEST_TIER("fast");

using namespace engine;
using namespace engine::scene;

namespace {
	float Hill(const void *, double x, double z) {
		return float(9.0 * std::sin(x * 0.05) * std::cos(z * 0.043) + 3.0 * std::sin(x * 0.31 + z * 0.2));
	}

	int8_t Rounded(float distance, float voxel) {
		return int8_t(
			std::clamp(std::lround(distance / voxel * TERRAIN_DISTANCE_STEPS), long(-127), long(127))
		);
	}

	float Joined(float a, float b, float blend) {
		if (blend <= 0.0f) return std::min(a, b);
		const float mixed = std::max(blend - std::abs(a - b), 0.0f) / blend;
		return std::min(a, b) - mixed * mixed * blend * 0.25f;
	}

	float Brush(const TerrainEdit &edit, float x, float y, float z) {
		if (edit.Shape == TerrainBrushShape::Ball) return std::sqrt(x * x + y * y + z * z) - edit.Extent.X;
		if (edit.Shape == TerrainBrushShape::Box) {
			const float dx = std::abs(x) - edit.Extent.X, dy = std::abs(y) - edit.Extent.Y,
						dz = std::abs(z) - edit.Extent.Z;
			const float ox = std::max(dx, 0.0f), oy = std::max(dy, 0.0f), oz = std::max(dz, 0.0f);
			return std::sqrt(ox * ox + oy * oy + oz * oz) + std::min(std::max({dx, dy, dz}), 0.0f);
		}
		const auto columns = size_t(edit.HeightColumns);
		const auto along = [](float share, size_t count) {
			const float place = std::clamp(share, 0.0f, 1.0f) * float(count - 1);
			const size_t low = std::min(size_t(place), count - 2);
			return std::pair(low, place - float(low));
		};
		const auto [column, across] = along((x / edit.Extent.X + 1.0f) * 0.5f, columns);
		const auto [row, down] = along((z / edit.Extent.Z + 1.0f) * 0.5f, edit.Heights.size() / columns);
		const float *const at = edit.Heights.data() + row * columns + column;
		const float top =
			std::lerp(
				std::lerp(at[0], at[1], across), std::lerp(at[columns], at[columns + 1], across), down
			) -
			edit.Extent.Y;
		return std::max(
			{y - top, -edit.Extent.Y - y, std::abs(x) - edit.Extent.X, std::abs(z) - edit.Extent.Z}
		);
	}

	// What an edit is meant to do, a corner at a time and with nothing left out.
	std::map<TerrainBrickKey, std::shared_ptr<const TerrainBrick>>
	Walked(const TerrainField &field, const TerrainEdit &edit) {
		std::map<TerrainBrickKey, std::shared_ptr<const TerrainBrick>> out;
		std::array<int32_t, 3> low{}, high{};
		REQUIRE(TerrainEditReach(edit, field.VoxelSize, low, high));
		const float voxel = field.VoxelSize, strength = std::clamp(edit.Strength, 0.0f, 1.0f);
		const TerrainBrickKey first = TerrainBrickOf(low[0], low[1], low[2]);
		const TerrainBrickKey last = TerrainBrickOf(high[0], high[1], high[2]);
		TerrainField wild = field;
		wild.Volume = nullptr;
		const PlanetPlace up =
			field.Round != nullptr ? field.Round->UpAt(edit.Centre) : PlanetPlace{0.0, 1.0, 0.0};
		constexpr int32_t WIDE = TERRAIN_BRICK + 2;
		for (int32_t bx = first.X; bx <= last.X; ++bx)
			for (int32_t bz = first.Z; bz <= last.Z; ++bz) {
				std::array<float, size_t(WIDE) * WIDE> heights{};
				const auto height = [&](int32_t cx, int32_t cz) -> float & {
					return heights
						[size_t(cz - bz * TERRAIN_BRICK + 1) * WIDE + size_t(cx - bx * TERRAIN_BRICK + 1)];
				};
				for (int32_t cz = bz * TERRAIN_BRICK - 1; cz <= (bz + 1) * TERRAIN_BRICK; ++cz)
					for (int32_t cx = bx * TERRAIN_BRICK - 1; cx <= (bx + 1) * TERRAIN_BRICK; ++cx)
						height(cx, cz) = field.HeightAt(cx, cz);
				for (int32_t by = first.Y; by <= last.Y; ++by) {
					const TerrainBrickKey key{bx, by, bz};
					const TerrainBrick *const old = field.Volume->Find(key);
					auto brick = std::make_shared<TerrainBrick>();
					bool differs = false, natural = true;
					for (size_t corner = 0; corner < TERRAIN_BRICK_CORNERS; ++corner) {
						const int32_t cx = bx * TERRAIN_BRICK + int32_t(corner % 16),
									  cy = by * TERRAIN_BRICK + int32_t(corner / 16 % 16),
									  cz = bz * TERRAIN_BRICK + int32_t(corner / 256);
						const auto stands = [&](int32_t x, int32_t y, int32_t z) {
							return field.DistanceAt(cx + x, cy + y, cz + z, height(cx + x, cz + z));
						};
						const float before = stands(0, 0, 0);
						const float px = float(double(cx) * voxel - edit.Centre[0]),
									py = float(double(cy) * voxel - edit.Centre[1]),
									pz = float(double(cz) * voxel - edit.Centre[2]);
						const float brush = Brush(edit, px, py, pz);
						const float inside =
							std::clamp(-brush / std::max(edit.Extent.X * 0.5f, voxel), 0.0f, 1.0f);
						uint8_t material = old != nullptr ? old->Material[corner] : TERRAIN_NATURAL;
						float after = before;
						if (edit.Kind == TerrainEditKind::Add) {
							after = Joined(before, brush, edit.Blend);
							if (brush < before + voxel && brush < voxel) material = edit.Material;
						} else if (edit.Kind == TerrainEditKind::Subtract) {
							after = -Joined(-before, brush, edit.Blend);
						} else if (edit.Kind == TerrainEditKind::Smooth && inside > 0.0f) {
							const float around = (stands(-1, 0, 0) + stands(1, 0, 0) + stands(0, -1, 0) +
												  stands(0, 1, 0) + stands(0, 0, -1) + stands(0, 0, 1)) /
												 6.0f;
							after = before + (around - before) * strength * inside;
						} else if (edit.Kind == TerrainEditKind::Flatten) {
							const float level = px * float(up[0]) + py * float(up[1]) + pz * float(up[2]);
							after = before + (level - before) * strength * inside;
						} else if (edit.Kind == TerrainEditKind::Paint && brush <= 0.0f) {
							material = edit.Material;
						}
						const int8_t stored = Rounded(after, voxel);
						const int8_t plain = Rounded(wild.DistanceAt(cx, cy, cz, height(cx, cz)), voxel);
						brick->Distance[corner] = stored;
						brick->Material[corner] = material;
						natural = natural && stored == plain && material == TERRAIN_NATURAL;
						differs = differs ||
								  (old != nullptr
									   ? stored != old->Distance[corner] || material != old->Material[corner]
									   : stored != plain || material != TERRAIN_NATURAL);
					}
					if (differs) out.emplace(key, natural ? nullptr : std::move(brick));
				}
			}
		return out;
	}

	using Bricks = std::map<TerrainBrickKey, std::shared_ptr<const TerrainBrick>>;

	// How many bricks an edit made that are not what the walk made, or that have another's
	// signature.
	size_t Apart(const Bricks &wanted, const std::vector<TerrainPlacedBrick> &made) {
		size_t apart = 0;
		for (const TerrainPlacedBrick &brick : made) {
			const auto at = wanted.find(brick.Key);
			if (at == wanted.end() || (at->second == nullptr) != (brick.Brick == nullptr))
				++apart;
			else if (brick.Brick == nullptr)
				apart += brick.Signature != 0 ? 1 : 0;
			else if (*at->second != *brick.Brick || brick.Signature != TerrainBrickSignature(*brick.Brick))
				++apart;
		}
		return apart;
	}

	PlanetPlace OutOf(PlanetPlace way) {
		const double length = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
		for (double &part : way)
			part /= length;
		return way;
	}

	std::shared_ptr<const RoundGround>
	RoundOf(const TerrainPlanet &planet, std::shared_ptr<const PlanetMap> map = nullptr) {
		PlanetSet set;
		set.Count = 1;
		set.Bodies[0].Planet = SanitizedPlanet(planet);
		set.Bodies[0].Middle = {planet.Position.X, planet.Position.Y, planet.Position.Z};
		const std::shared_ptr<const PlanetGround> land = PlanetGround::Make(planet, std::move(map));
		return RoundGround::Make(set, {&land, 1});
	}

	// The steepest place of some hundred shores of hard rock, now high and now low: a cliff.
	std::pair<std::shared_ptr<const RoundGround>, PlanetPlace> Cliff() {
		PlanetMapAbout about;
		about.Side = 128;
		about.Lowest = -1'500.0f, about.Highest = 1'500.0f;
		std::vector<PlanetCell> cells(size_t(PlanetMap::FACES) * about.Side * about.Side);
		std::mt19937 random(3);
		for (PlanetCell &cell : cells) {
			cell.Height = uint16_t(random() % 65'536);
			cell.Water = cell.Height < 32'768 ? PlanetCell::SEA : PlanetCell::NO_WATER;
			cell.Way = 15 << 4 | PlanetCell::NOWHERE;
		}
		TerrainPlanet planet;
		planet.Radius = 1'000'000.0f;
		planet.Seed = 3;
		planet.Position = {1234.5f, -567.25f, 89.0f};
		const auto round = RoundOf(planet, PlanetMap::Make(about, std::move(cells)));
		REQUIRE(round != nullptr);
		const PlanetGround &land = *round->Bodies().front().Land;
		const auto part = [&] { return double(random()) / double(std::mt19937::max()) * 2.0 - 1.0; };
		const auto beside = [](const PlanetPlace &from, const PlanetPlace &way, double far) {
			return OutOf({from[0] + way[0] * far, from[1] + way[1] * far, from[2] + way[2] * far});
		};
		double steepest = 0.0;
		PlanetPlace best{};
		for (int shore = 0; shore < 600; ++shore) {
			PlanetPlace dry = OutOf({part(), part(), part()});
			PlanetPlace wet = beside(dry, {part(), part(), part()}, 0.1);
			if (land.HeightAt(dry) < land.HeightAt(wet)) std::swap(dry, wet);
			if (land.HeightAt(dry) < 1.0 || land.HeightAt(wet) > -1.0) continue;
			for (int half = 0; half < 24; ++half) {
				const PlanetPlace middle = OutOf({dry[0] + wet[0], dry[1] + wet[1], dry[2] + wet[2]});
				(land.HeightAt(middle) > 1.0 ? dry : wet) = middle;
			}
			const PlanetPlace up = OutOf(beside(dry, wet, -1.0));
			for (int step = 0; step < 24; ++step) {
				const PlanetPlace one = beside(dry, up, step * 2.0e-6);
				const double steep =
					(land.HeightAt(beside(dry, up, (step + 1) * 2.0e-6)) - land.HeightAt(one)) / 2.0;
				if (steep > steepest) steepest = steep, best = one;
			}
		}
		CAPTURE(steepest);
		REQUIRE(steepest > 1.5);
		// On a steeper one a block of four corners that counts as far may have some that are not.
		REQUIRE(steepest < 3.5);
		return {round, best};
	}

	void Place(TerrainVolume &volume, std::vector<TerrainPlacedBrick> made) {
		std::set<TerrainBrickKey> changed;
		for (const TerrainPlacedBrick &brick : made)
			changed.insert(brick.Key);
		for (const TerrainPlacedBrick &brick : volume.Bricks())
			if (!changed.contains(brick.Key)) made.push_back(brick);
		volume.Assign(std::move(made));
	}
}

TEST_CASE("an edit makes the bricks a walk over every corner makes", "[scene][terrain]") {
	using Kind = TerrainEditKind;
	using Shape = TerrainBrushShape;
	std::vector<float> tops;
	for (int32_t row = 0; row < 7; ++row)
		for (int32_t column = 0; column < 9; ++column)
			tops.push_back(30.0f + 5.0f * float((row * 5 + column * 3) % 7));
	const std::vector<TerrainEdit> edits{
		// Bodies large enough to have bricks that are all inside, over ground and in the air.
		{.Kind = Kind::Add, .Shape = Shape::Box, .Centre = {3, 6, -5}, .Extent = {27, 25, 26}, .Material = 2},
		// Again, over ground whose depth the first one cut to four voxels, and then for nothing.
		{.Kind = Kind::Add, .Shape = Shape::Box, .Centre = {3, 6, -5}, .Extent = {27, 25, 26}, .Material = 2},
		{.Kind = Kind::Add, .Shape = Shape::Box, .Centre = {3, 6, -5}, .Extent = {27, 25, 26}, .Material = 2},
		{.Kind = Kind::Add,
		 .Shape = Shape::Heights,
		 .Centre = {60, -4, 9},
		 .Extent = {30, 28, 27},
		 .Heights = tops,
		 .HeightColumns = 9,
		 .Material = 4},
		{.Kind = Kind::Add, .Centre = {20, 14, 20}, .Extent = {26, 26, 26}, .Blend = 3.0f},
		{.Kind = Kind::Subtract, .Centre = {31, 0, 6}, .Extent = {25, 25, 25}, .Blend = 2.0f},
		{.Kind = Kind::Subtract, .Shape = Shape::Box, .Centre = {-60, 4, 3}, .Extent = {26, 25, 25}},
		{.Kind = Kind::Smooth, .Centre = {31, 10, 6}, .Extent = {17, 17, 17}, .Strength = 0.8f},
		{.Kind = Kind::Flatten, .Centre = {-20, 5, 2}, .Extent = {15, 15, 15}, .Strength = 0.6f},
		{.Kind = Kind::Smooth,
		 .Shape = Shape::Box,
		 .Centre = {-33.4, 5.2, 2},
		 .Extent = {9, 14, 7},
		 .Strength = 2.0f},
		{.Kind = Kind::Paint, .Centre = {8.5, 21, 4}, .Extent = {12, 12, 12}, .Material = 6},
		{.Kind = Kind::Paint, .Centre = {0, 0, 0}, .Extent = {40, 40, 40}, .Material = TERRAIN_NATURAL},
		{.Kind = Kind::Subtract,
		 .Shape = Shape::Heights,
		 .Centre = {55, 0, 9},
		 .Extent = {25, 28, 27},
		 .Heights = tops,
		 .HeightColumns = 9,
		 .Blend = 1.0f},
		// The ground's own material, high above it and far below.
		{.Kind = Kind::Add, .Shape = Shape::Box, .Centre = {-60, -40, 3}, .Extent = {30, 60, 30}},
		{.Kind = Kind::Subtract, .Shape = Shape::Box, .Centre = {-60, 60, 3}, .Extent = {30, 30, 30}},
		{.Kind = Kind::Add,
		 .Centre = {-60.3, -45.7, 3.1},
		 .Extent = {29, 29, 29},
		 .Blend = 40.0f,
		 .Material = 1},
		{.Kind = Kind::Add, .Centre = {0.2, 0.1, 0.4}, .Extent = {0.3f, 0.3f, 0.3f}, .Blend = -1.0f},
	};
	for (const bool grown : {true, false})
		for (const float voxel : {1.0f, 0.75f}) {
			TerrainVolume volume;
			const TerrainField field{grown ? Hill : nullptr, nullptr, &volume, voxel};
			size_t shared = 0;
			for (size_t index = 0; index < edits.size(); ++index) {
				INFO("edit " << index << ", ground " << grown << ", voxel " << voxel);
				const auto wanted = Walked(field, edits[index]);
				std::vector<TerrainPlacedBrick> made;
				REQUIRE(WorkOutTerrainEdit(field, edits[index], made));
				CHECK(made.size() == wanted.size());
				CHECK(Apart(wanted, made) == 0);
				std::set<const TerrainBrick *> bricks;
				for (const TerrainPlacedBrick &brick : made)
					if (brick.Brick != nullptr) shared += bricks.insert(brick.Brick.get()).second ? 0 : 1;
				if (index == 2) CHECK(made.empty());
				Place(volume, std::move(made));
			}
			// The insides are one brick, held once.
			CHECK(shared > 0);
		}
}

// Round ground costs a height for every corner, so most are left out or kept from the last time
// they were asked for. Neither may show in what is stored.
TEST_CASE("an edit of a planet makes the bricks a walk over every corner makes", "[scene][terrain]") {
	using Kind = TerrainEditKind;
	struct Site {
		const char *Name;
		std::shared_ptr<const RoundGround> Round;
		PlanetPlace Way;
		float Voxel;
	};
	TerrainPlanet ball;
	ball.Radius = 3'000.0f, ball.Relief = 500.0f;
	// The place stands at the world's zero, where bricks of any size have the same numbers.
	const PlanetPlace way = OutOf({0.3, 0.8, -0.5});
	const double away = 3'000.0 + RoundOf(ball)->Bodies().front().Land->HeightAt(way);
	ball.Position = {float(-way[0] * away), float(-way[1] * away), float(-way[2] * away)};
	// Its hills are a few metres off from those of the first.
	TerrainPlanet other = ball;
	other.Relief = 515.0f;
	const auto [cliff, wall] = Cliff();
	const std::vector<Site> sites{
		{"hills", RoundOf(ball), way, 1.0f},
		// Bricks with the same numbers, of another planet and of the same one with other voxels.
		{"other hills", RoundOf(other), way, 1.0f},
		{"hills of half voxels", RoundOf(ball), way, 0.5f},
		{"a cliff", cliff, wall, 1.0f},
	};
	size_t bricks = 0;
	for (const Site &site : sites) {
		REQUIRE(site.Round != nullptr);
		const RoundGround::Body &body = site.Round->Bodies().front();
		const double land = body.Radius + body.Land->HeightAt(site.Way);
		const PlanetPlace side = OutOf({-site.Way[1], site.Way[0], 0.0});
		const auto at = [&](double along, double up) {
			std::array<double, 3> out;
			for (size_t axis = 0; axis < 3; ++axis)
				out[axis] = body.Middle[axis] + site.Way[axis] * (land + up) + side[axis] * along;
			return out;
		};
		const std::vector<TerrainEdit> edits{
			{.Kind = Kind::Subtract, .Centre = at(0, 0), .Extent = {4, 4, 4}},
			// Beside it, so that some of its bricks are old, and then again for nothing.
			{.Kind = Kind::Subtract, .Centre = at(3, -2), .Extent = {4, 4, 4}},
			{.Kind = Kind::Subtract, .Centre = at(3, -2), .Extent = {4, 4, 4}},
			{.Kind = Kind::Subtract, .Centre = at(-6, 1), .Extent = {5, 5, 5}, .Blend = 3.0f},
			// Whole bricks of it in the ground, and as many in the air.
			{.Kind = Kind::Subtract,
			 .Shape = TerrainBrushShape::Box,
			 .Centre = at(14, -8),
			 .Extent = {15, 14, 13}},
			{.Kind = Kind::Add, .Centre = at(-9, 2), .Extent = {6, 6, 6}, .Blend = 2.0f},
			{.Kind = Kind::Add, .Centre = at(-14, 0), .Extent = {5, 5, 5}, .Material = 3},
			// The hole filled up with what grew there.
			{.Kind = Kind::Add, .Centre = at(2, -3), .Extent = {9, 9, 9}},
			{.Kind = Kind::Smooth, .Centre = at(6, 0), .Extent = {6, 6, 6}, .Strength = 0.7f},
			{.Kind = Kind::Flatten, .Centre = at(-4, 1), .Extent = {6, 6, 6}, .Strength = 0.9f},
			{.Kind = Kind::Paint, .Centre = at(-20, 0), .Extent = {4, 4, 4}, .Material = 5},
			{.Kind = Kind::Paint, .Centre = at(-20, 0), .Extent = {5, 5, 5}, .Material = TERRAIN_NATURAL},
			{.Kind = Kind::Subtract, .Centre = at(-18, 0), .Extent = {3, 3, 3}, .Blend = 12.0f},
		};
		// Once with nothing kept of this ground, and once with all of it.
		std::vector<Bricks> wanted;
		std::vector<TerrainChunkSurface> meshes;
		for (const bool again : {false, true}) {
			TerrainVolume volume;
			TerrainField field;
			field.Volume = &volume, field.VoxelSize = site.Voxel, field.Round = site.Round.get();
			for (size_t index = 0; index < edits.size(); ++index) {
				INFO(site.Name << ", edit " << index << ", again " << again);
				if (!again) wanted.push_back(Walked(field, edits[index]));
				std::vector<TerrainPlacedBrick> made;
				REQUIRE(WorkOutTerrainEdit(field, edits[index], made));
				CHECK(made.size() == wanted[index].size());
				CHECK(Apart(wanted[index], made) == 0);
				if (index == 2) CHECK(made.empty());
				bricks += made.size();
				Place(volume, std::move(made));
			}
			// What is kept of the corners shows in no mesh either.
			const std::array<double, 3> middle = at(0, 0);
			std::array<int32_t, 3> chunk{};
			for (size_t axis = 0; axis < 3; ++axis)
				chunk[axis] = int32_t(std::floor(middle[axis] / site.Voxel / TERRAIN_CHUNK_CELLS));
			TerrainField wild = field;
			wild.Volume = nullptr;
			size_t vertices = 0;
			for (int32_t near = 0; near < 27; ++near) {
				const TerrainChunkKey key{
					chunk[0] + near % 3 - 1, chunk[1] + near / 3 % 3 - 1, chunk[2] + near / 9 - 1, 0
				};
				const auto around = TerrainSurroundings::Uniform(0);
				const TerrainChunkSurface plain = MeshTerrainChunk(wild, key, around);
				for (int time = 0; time < 2; ++time) {
					const TerrainChunkSurface kept = MeshTerrainChunk(wild, key, around, true);
					CHECK(kept.Indices == plain.Indices);
					CHECK(kept.Vertices == plain.Vertices);
				}
				vertices += plain.Vertices.size();
				TerrainChunkSurface dug = MeshTerrainChunk(field, key, around);
				if (again) {
					CHECK(dug.Indices == meshes[size_t(near)].Indices);
					CHECK(dug.Vertices == meshes[size_t(near)].Vertices);
				} else
					meshes.push_back(std::move(dug));
			}
			CHECK(vertices > 1'000);
		}
	}
	CHECK(bricks > 400);
}

TEST_CASE("bricks put in and taken out a few at a time are those put in at once", "[scene][terrain]") {
	std::mt19937 random(11);
	const auto brick = [](uint32_t mark) {
		auto made = std::make_shared<TerrainBrick>();
		made->Distance.fill(int8_t(mark % 100));
		return made;
	};
	std::map<TerrainBrickKey, TerrainPlacedBrick> all;
	TerrainVolume volume;
	const auto pick = [&](int32_t wide) {
		const auto part = [&] { return int32_t(random() % uint32_t(wide)) - wide / 2; };
		return TerrainBrickKey{part(), part(), part()};
	};
	for (int round = 0; round < 120; ++round) {
		INFO("round " << round);
		const TerrainVolume before = volume;
		// Grows, then is worn away, with a round now and then that is larger than a leaf.
		const size_t count = round % 20 == 7 ? 900 : 1 + random() % 40;
		std::map<TerrainBrickKey, TerrainPlacedBrick> changes;
		for (size_t index = 0; index < count; ++index) {
			TerrainBrickKey key = pick(30);
			const bool goes = round > 70 || random() % 5 == 0;
			if (goes && !all.empty()) {
				const auto at = all.lower_bound(key);
				key = at != all.end() ? at->first : all.begin()->first;
			}
			changes[key] = {key, goes ? nullptr : brick(random()), 0};
		}
		std::vector<TerrainPlacedBrick> rows;
		for (const auto &[key, change] : changes) {
			rows.push_back(change);
			if (change.Brick == nullptr)
				all.erase(key);
			else
				all[key] = {key, change.Brick, TerrainBrickSignature(*change.Brick)};
		}
		volume.Replace(rows);
		TerrainVolume whole;
		std::vector<TerrainPlacedBrick> list;
		for (const auto &[key, placed] : all)
			list.push_back(placed);
		whole.Assign(list);
		REQUIRE(volume.Bricks().size() == all.size());
		REQUIRE(std::ranges::equal(volume.Bricks(), list, [](const auto &one, const auto &other) {
			return one.Key == other.Key && one.Brick == other.Brick && one.Signature == other.Signature;
		}));

		// What differs, with leaves stepped over, is what a look at every brick finds.
		size_t differs = 0;
		EachTerrainDifference(before, volume, [&](const auto *old, const auto *now) {
			const TerrainBrickKey key = old != nullptr ? old->Key : now->Key;
			CHECK(changes.contains(key));
			CHECK(before.FindPlaced(key) == old);
			CHECK(volume.FindPlaced(key) == now);
			++differs;
		});
		size_t apart = 0;
		for (const auto &[key, change] : changes) {
			const auto *const old = before.FindPlaced(key), *const now = volume.FindPlaced(key);
			apart +=
				(old == nullptr) != (now == nullptr) || (old != nullptr && old->Signature != now->Signature)
					? 1
					: 0;
		}
		CHECK(differs == apart);

		for (int look = 0; look < 20; ++look) {
			const TerrainBrickKey a = pick(34), b = pick(34);
			const TerrainBrickKey from{std::min(a.X, b.X), std::min(a.Y, b.Y), std::min(a.Z, b.Z)};
			const TerrainBrickKey to{std::max(a.X, b.X), std::max(a.Y, b.Y), std::max(a.Z, b.Z)};
			std::vector<TerrainBrickKey> found, wanted;
			volume.EachIn(from, to, [&](const TerrainPlacedBrick &placed) {
				found.push_back(placed.Key);
				return true;
			});
			for (const auto &[key, placed] : all)
				if (key.X >= from.X && key.X <= to.X && key.Y >= from.Y && key.Y <= to.Y && key.Z >= from.Z &&
					key.Z <= to.Z)
					wanted.push_back(key);
			REQUIRE(found == wanted);
			const std::array<int32_t, 3> low{from.X * 16, from.Y * 16, from.Z * 16};
			const std::array<int32_t, 3> high{to.X * 16 + 15, to.Y * 16 + 15, to.Z * 16 + 15};
			CHECK(volume.Touches(low, high) == !wanted.empty());
			CHECK(volume.SignatureInBox(low, high) == whole.SignatureInBox(low, high));
			CHECK((volume.SignatureInBox(low, high) != 0) == !wanted.empty());
		}
	}
}

TEST_CASE("ground with bricks in it is meshed as a search for each corner has it", "[scene][terrain]") {
	TerrainVolume volume;
	const TerrainField field{Hill, nullptr, &volume, 1.0f};
	// Six materials over and under each other, a hole through them, and far bricks on every
	// side that the chunks must step over.
	const auto edit = [&](const TerrainEdit &change) {
		std::vector<TerrainPlacedBrick> made;
		REQUIRE(WorkOutTerrainEdit(field, change, made));
		Place(volume, std::move(made));
	};
	for (int32_t index = 0; index < 6; ++index)
		edit(
			{.Centre = {index * 11.0 - 20.0, 8.0 + index * 5.0, index * 7.0 - 9.0},
			 .Extent = {10, 10, 10},
			 .Material = uint8_t(index)}
		);
	edit({.Kind = TerrainEditKind::Subtract, .Centre = {4, 18, 4}, .Extent = {9, 9, 9}, .Blend = 1.0f});
	for (const double far : {-900.0, 900.0}) {
		edit({.Centre = {10, far, 10}, .Material = 7});
		edit({.Centre = {10, 10, far}, .Material = 7});
		edit({.Centre = {far, 10, 10}, .Material = 7});
	}

	size_t seen = 0, painted = 0;
	for (const uint8_t level : {uint8_t(0), uint8_t(1), uint8_t(3), uint8_t(5)}) {
		const int32_t step = 1 << level, reach = level == 0 ? 1 : 0;
		for (int32_t kx = -1; kx <= reach; ++kx)
			for (int32_t ky = -1; ky <= reach; ++ky)
				for (int32_t kz = -1; kz <= reach; ++kz) {
					INFO("chunk " << kx << " " << ky << " " << kz << " level " << int(level));
					const std::array<int32_t, 3> origin{
						kx * TERRAIN_CHUNK_CELLS * step,
						ky * TERRAIN_CHUNK_CELLS * step,
						kz * TERRAIN_CHUNK_CELLS * step
					};
					constexpr int32_t SIDE = TERRAIN_CHUNK_CELLS + 2;
					std::vector<float> corners;
					corners.reserve(size_t(SIDE) * SIDE * SIDE);
					for (int32_t z = -1; z < SIDE - 1; ++z)
						for (int32_t y = -1; y < SIDE - 1; ++y)
							for (int32_t x = -1; x < SIDE - 1; ++x)
								corners.push_back(field.DistanceAt(
									origin[0] + x * step, origin[1] + y * step, origin[2] + z * step
								));
					const auto corner = [&](const std::array<int32_t, 3> &at) {
						return corners
							[(size_t(at[2] + 1) * SIDE + size_t(at[1] + 1)) * SIDE + size_t(at[0] + 1)];
					};
					// Every edge that crosses the ground is a quad between the four cells round it.
					size_t quads = 0;
					std::set<std::array<int32_t, 3>> cells;
					for (int32_t z = 0; z < TERRAIN_CHUNK_CELLS; ++z)
						for (int32_t y = 0; y < TERRAIN_CHUNK_CELLS; ++y)
							for (int32_t x = 0; x < TERRAIN_CHUNK_CELLS; ++x)
								for (size_t axis = 0; axis < 3; ++axis) {
									const std::array<int32_t, 3> at{x, y, z};
									std::array<int32_t, 3> next = at;
									++next[axis];
									if ((corner(at) < 0.0f) == (corner(next) < 0.0f)) continue;
									++quads;
									for (int32_t part = 0; part < 4; ++part) {
										std::array<int32_t, 3> cell = at;
										cell[(axis + 1) % 3] -= part & 1;
										cell[(axis + 2) % 3] -= part >> 1;
										cells.insert(cell);
									}
								}
					// A cell is made of what its shallowest corner in the ground is.
					std::map<uint8_t, size_t> wanted;
					for (const std::array<int32_t, 3> &cell : cells) {
						uint8_t material = TERRAIN_NATURAL;
						float nearest = -1e30f;
						for (int32_t part = 0; part < 8; ++part) {
							const std::array<int32_t, 3> at{
								cell[0] + (part & 1), cell[1] + ((part >> 1) & 1), cell[2] + (part >> 2)
							};
							if (corner(at) >= 0.0f || corner(at) < nearest) continue;
							nearest = corner(at);
							material = field.MaterialAt(
								origin[0] + at[0] * step, origin[1] + at[1] * step, origin[2] + at[2] * step
							);
						}
						++wanted[material];
					}
					const TerrainChunkSurface surface =
						MeshTerrainChunk(field, {kx, ky, kz, level}, TerrainSurroundings::Uniform(level));
					CHECK(surface.Indices.size() == quads * 6);
					CHECK(surface.Vertices.size() == cells.size());
					std::map<uint8_t, size_t> made;
					for (const TerrainVertex &vertex : surface.Vertices)
						++made[vertex.Material];
					CHECK(made == wanted);
					seen += quads;
					painted +=
						cells.size() - (wanted.contains(TERRAIN_NATURAL) ? wanted.at(TERRAIN_NATURAL) : 0);
				}
	}
	CHECK(seen > 1000);
	CHECK(painted > 100);
}
