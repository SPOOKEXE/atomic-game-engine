// Rivers of an island: the same bits everywhere, downhill in beds of their own, and
// ground that waits for them.

#include <engine/core/Name.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/terrain/RiverNetwork.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainSurface.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <thread>
#include <utility>

using namespace engine;
using namespace engine::scene;

TEST_SUITE_ID("engine.scene.rivernetwork");
TEST_TIER("slow");

namespace {
	// The `Island` at a fifth of its size, so that its rivers grow in one second and
	// not in eight: most of the time goes into the land above the sea.
	constexpr double SHRUNK = 5.0;
	constexpr float TOP = 700.0f;

	float SmallIsland(uint64_t seed, double x, double z) {
		if (!(std::abs(x) < RIVER_LAND / SHRUNK && std::abs(z) < RIVER_LAND / SHRUNK)) return -1.0f;
		static const TerrainHeightFunction ISLAND = FindTerrainGenerator(core::Name("Island"));
		return ISLAND(seed, x * SHRUNK, z * SHRUNK);
	}

	std::shared_ptr<const RiverNetwork> Grow(uint64_t seed) {
		// The rest of the program does without workers.
		const bool idle = parallel::Jobs::WorkerCount() == 0;
		if (idle) parallel::Jobs::Start();
		const RiverRecipe recipe{SmallIsland, nullptr, seed, TOP, 1.0f};
		parallel::TaskScope scope("river test");
		auto made =
			scope.Start("rivers", [&scope, recipe]() -> parallel::Task<std::shared_ptr<const RiverNetwork>> {
				co_return co_await GrowRivers(scope, recipe);
			});
		scope.Join();
		if (idle) parallel::Jobs::Stop();
		return made.Value();
	}
}

TEST_CASE("rivers run down in beds of their own to the sea or a pond", "[scene][terrain]") {
	const TerrainHeightFunction island = SmallIsland;
	// Worked out on one machine. Another compiler, preset or processor must agree, or a
	// client would see a stream where its server has a hill.
	const std::pair<uint64_t, uint64_t> seeds[] = {
		{1, 0x0659b8b2375fbb2bull}, {7, 0xf22be3791642124bull}, {0xfeed, 0x1da2c48e43b2adefull}
	};
	for (const auto &[seed, signature] : seeds) {
		INFO("seed " << seed);
		const auto rivers = Grow(seed);
		REQUIRE(rivers != nullptr);
		CHECK(rivers->Signature() == signature);
		const auto points = rivers->Points();
		const auto ground = [&](double x, double z) {
			return rivers->Carve(x, z, std::clamp(island(seed, x, z), -1.0f, 1.0f) * TOP);
		};
		CHECK(rivers->Stretches().size() > 100);
		CHECK(rivers->Ponds().size() > 20);
		CHECK(rivers->Bytes() < 32u << 20);

		size_t rising = 0, astray = 0, wrongJoins = 0, mouths = 0, asked = 0, floating = 0, dry = 0;
		size_t racing = 0, covered = 0, over = 0, drops = 0, told = 0, wild = 0;
		size_t beside = 0, walls = 0, reaches = 0, changing = 0, level = 0, bending = 0;
		for (const RiverStretch &run : rivers->Stretches()) {
			REQUIRE(run.Count >= 2);
			const RiverPoint &end = points[run.First + run.Count - 1];
			for (uint32_t at = run.First; at + 1 < run.First + run.Count; ++at) {
				const RiverPoint &from = points[at], &to = points[at + 1];
				rising += to.Y > from.Y ? 1 : 0;
				astray +=
					std::isfinite(from.X + from.Y + from.Z) && from.Width > 0.0f && from.Depth > 0.0f ? 0 : 1;
				racing += from.Speed * from.Speed > 9.82f * from.Depth ? 1 : 0;
				if (at + 4 < run.First + run.Count && points[at + 4].Width > 2.0f) {
					const float ratio = points[at + 4].Width / from.Width;
					++reaches;
					changing += ratio > 1.15f || ratio < 0.87f ? 1 : 0;
				}
				// Over a plain a stream swings from side to side.
				if (at + 8 < run.First + run.Count && points[at].Y - points[at + 8].Y < 2.5f) {
					double way = 0.0;
					for (uint32_t step = at; step < at + 8; ++step)
						way += std::hypot(
							points[step + 1].X - points[step].X, points[step + 1].Z - points[step].Z
						);
					const double straight = std::hypot(points[at + 8].X - from.X, points[at + 8].Z - from.Z);
					++level;
					bending += way > 1.06 * straight ? 1 : 0;
				}
				// The valley under a fall opens downstream: some metres off the water the
				// land beside it goes on, and does not drop as the water does.
				const double drop = double(from.Y) - to.Y;
				if (const double across = std::hypot(to.X - from.X, to.Z - from.Z);
					drop > 4.0 && across < 3.0) {
					const double alongX = (to.X - from.X) / across, alongZ = (to.Z - from.Z) / across;
					// Just over the lip and just past the foot the water belongs to the fall.
					RiverShore lip, foot;
					++drops;
					told += rivers->ShoreAt(from.X - alongX, from.Z - alongZ, lip) && lip.Falls &&
									rivers->ShoreAt(to.X + alongX, to.Z + alongZ, foot) && foot.Falls
								? 1
								: 0;
					for (const double side : {-1.0, 1.0}) {
						const double out = side * (to.Width * 0.5 + 8.0);
						const double x = to.X - alongZ * out, z = to.Z + alongX * out;
						const auto falls = [&](auto &&height) {
							return double(height(x - alongX * 4.0, z - alongZ * 4.0)) -
								   height(x + alongX * 4.0, z + alongZ * 4.0);
						};
						const double land = falls([&](double atX, double atZ) {
							return std::clamp(island(seed, atX, atZ), -1.0f, 1.0f) * TOP;
						});
						++beside;
						walls += falls(ground) - std::max(land, 0.0) > 0.6 * drop ? 1 : 0;
					}
				}
				// Some of the places between the points, on the water and at both its edges.
				if (at % 19 != 0 || from.Y - to.Y > 2.0f) continue;
				const double alongX = to.X - from.X, alongZ = to.Z - from.Z;
				const double way = std::sqrt(alongX * alongX + alongZ * alongZ);
				if (way < 8.0) continue;
				RiverShore shore;
				++asked;
				wild += rivers->ShoreAt((from.X + to.X) * 0.5, (from.Z + to.Z) * 0.5, shore) && shore.Falls
							? 1
							: 0;
				if (!rivers->ShoreAt(from.X, from.Z, shore) || shore.Away >= 0.0f ||
					ground(from.X, from.Z) >= shore.Surface)
					++dry;
				// Where the bank stands in the water's own width it hides the water.
				for (const double side : {-0.48, 0.48}) {
					const double x = from.X - alongZ * side * from.Width / way,
								 z = from.Z + alongX * side * from.Width / way;
					if (rivers->ShoreAt(x, z, shore) && shore.Away >= 0.0f && ground(x, z) < shore.Surface)
						++floating;
				}
				for (const double side : {-1.0, 1.0}) {
					const double out = side * (from.Width * 0.5 + 1.0) / way;
					const double x = from.X - alongZ * out, z = from.Z + alongX * out;
					// Beside a junction this is the other stream.
					if (!rivers->ShoreAt(x, z, shore) || shore.Away < 0.0f) continue;
					if (shore.Surface > 0.0f && ground(x, z) < shore.Surface) ++floating;
				}
			}
			if (run.Into != RiverStretch::NOWHERE) {
				REQUIRE(run.Into < points.size());
				const RiverPoint &into = points[run.Into];
				wrongJoins += into.X == end.X && into.Y == end.Y && into.Z == end.Z ? 0 : 1;
				// From the bank of the larger stream on it has that one's height, which falls
				// little over its own width.
				for (uint32_t at = run.First; at + 1 < run.First + run.Count; ++at) {
					const double offX = double(points[at].X) - into.X, offZ = double(points[at].Z) - into.Z;
					if (offX * offX + offZ * offZ > 0.2 * into.Width * into.Width) continue;
					++covered;
					over += points[at].Y > into.Y + 0.1f * into.Width ? 1 : 0;
				}
			} else if (end.Y == 0.0f) {
				++mouths;
				// Under the step of the heights that streams are sought with.
				CHECK(island(seed, end.X, end.Z) * TOP < 0.0625f);
			} else {
				const auto pond = std::ranges::find_if(rivers->Ponds(), [&](const RiverPond &row) {
					return row.X == end.X && row.Y == end.Y && row.Z == end.Z;
				});
				REQUIRE(pond != rivers->Ponds().end());
				// Inside the pond the stream is as high as the pond, up to its very edge.
				for (uint32_t at = run.First; at < run.First + run.Count; ++at) {
					const float offX = points[at].X - pond->X, offZ = points[at].Z - pond->Z;
					const float along = (offX * pond->TurnX + offZ * pond->TurnZ) / pond->HalfX;
					const float across = (offZ * pond->TurnX - offX * pond->TurnZ) / pond->HalfZ;
					if (along * along + across * across > 1.001f) continue;
					++covered;
					over += points[at].Y != pond->Y ? 1 : 0;
				}
			}
		}
		size_t narrowed = 0;
		for (const RiverPond &pond : rivers->Ponds())
			for (int turn = 0; turn < 32; ++turn) {
				const double angle = turn * 0.19634954084936207;
				const double along = std::cos(angle) * 0.97 * pond.HalfX,
							 across = std::sin(angle) * 0.97 * pond.HalfZ;
				const double x = pond.X + along * pond.TurnX - across * pond.TurnZ,
							 z = pond.Z + along * pond.TurnZ + across * pond.TurnX;
				RiverShore shore;
				if (!rivers->ShoreAt(x, z, shore) || shore.Away < 0.0f) continue;
				++narrowed;
				if (ground(x, z) < pond.Y) ++floating;
			}
		CHECK(narrowed > rivers->Ponds().size() * 16);
		CHECK(rising == 0);
		CHECK(astray == 0);
		CHECK(wrongJoins == 0);
		CHECK(racing == 0);
		CHECK(covered > 70);
		CHECK(over == 0);
		CHECK(mouths > 25);
		CHECK(asked > 150);
		CHECK(dry == 0);
		CHECK(floating == 0);
		INFO(walls << " walls beside " << beside << " sides of falls; " << changing << " of " << reaches);
		INFO(bending << " of " << level << " level reaches bend");
		CHECK(level > 20);
		CHECK(bending * 2 > level);
		CHECK(beside > 100);
		// Another stream may lie nearer to a few of these places.
		CHECK(told * 20 > drops * 19);
		CHECK(wild * 20 < asked);
		CHECK(walls * 10 < beside);
		CHECK(changing * 4 > reaches);

		// Far from any water, and nowhere at all, the land is as it was.
		constexpr double NONE = std::numeric_limits<double>::quiet_NaN();
		for (const double far : {1.0e6, -1.0e300, std::numeric_limits<double>::infinity(), NONE})
			CHECK(rivers->Carve(far, 0.0, 12.0f) == 12.0f);
	}
}

TEST_CASE("the ground waits for its rivers and never changes to one without them", "[scene][terrain]") {
	ecs::Store store("river-ground");
	(void)InstallServices(store);
	RegisterTerrainGenerator(core::Name("SmallIsland"), SmallIsland, true);
	const ecs::Entity terrain = TerrainInstanceOf(store);
	{
		Terrain &recipe = *store.GetMutable<Terrain>(terrain);
		recipe.Generator = core::Name("SmallIsland");
		recipe.Seed = 901;
		recipe.VerticalExtent = TOP;
		recipe.Enabled = true;
		store.GetMutable<SmoothTerrain>(terrain)->Smooth = true;
	}
	// Off, the ground is what it always was, at once.
	const TerrainSnapshot plain = TerrainSnapshotOf(store, TerrainWait::Never);
	CHECK(plain.Height != nullptr);
	CHECK(plain.Rivers == nullptr);
	CHECK_FALSE(plain.Growing);

	store.GetMutable<SmoothTerrain>(terrain)->RiverCatchment = 8.0f;
	const TerrainSnapshot early = TerrainSnapshotOf(store, TerrainWait::Never);
	CHECK(early.Growing);
	CHECK(early.Height == nullptr);
	const TerrainSnapshot first = TerrainSnapshotOf(store, TerrainWait::Start);
	REQUIRE(first.Rivers != nullptr);
	CHECK_FALSE(first.Growing);
	CHECK(first.Recipe != plain.Recipe);

	// The mesh of the ground knows its banks, for the layers that lie along them.
	const auto points = first.Rivers->Points();
	const auto wide = std::ranges::find_if(points, [](const RiverPoint &point) {
		return point.Width > 4.0f && point.Y > 5.0f;
	});
	REQUIRE(wide != points.end());
	const float cells = first.VoxelSize * TERRAIN_CHUNK_CELLS;
	const auto chunkOf = [&](float metres) { return int32_t(std::floor(metres / cells)); };
	const TerrainChunkKey key{chunkOf(wide->X), chunkOf(wide->Y - wide->Depth), chunkOf(wide->Z), 0};
	const TerrainChunkSurface mesh = MeshTerrainChunk(first.Field(), key, TerrainSurroundings::Uniform(0));
	size_t wet = 0, beside = 0, wrong = 0;
	for (const TerrainVertex &vertex : mesh.Vertices) {
		const auto world = [&](int32_t chunk, int16_t step) {
			return (double(chunk) * TERRAIN_CHUNK_CELLS + step / double(TERRAIN_VERTEX_STEPS)) *
				   first.VoxelSize;
		};
		RiverShore shore;
		const bool near =
			first.Rivers->ShoreAt(world(key.X, vertex.Position[0]), world(key.Z, vertex.Position[2]), shore);
		const float told = vertex.Shore / TERRAIN_SHORE_STEPS;
		wet += told < 0.0f ? 1 : 0;
		beside += told > 0.0f && told < RiverNetwork::SHORE ? 1 : 0;
		// Wide rivers go deeper than the number does.
		wrong += near && shore.Away > -60.0f ? std::abs(told - shore.Away) > 0.01f
											 : !near && vertex.Shore != INT16_MAX;
	}
	INFO(mesh.Vertices.size() << " vertices, " << wet << " in the water and " << beside << " beside it");
	CHECK(wet > 20);
	CHECK(beside > 20);
	CHECK(wrong == 0);

	// A new seed: the old ground stays whole until the new one is.
	store.GetMutable<Terrain>(terrain)->Seed = 902;
	const TerrainSnapshot between = TerrainSnapshotOf(store, TerrainWait::Start);
	CHECK(between.Growing);
	CHECK(between.Seed == 901);
	CHECK(between.Rivers == first.Rivers);
	CHECK(between.Recipe == first.Recipe);
	// Another one before that is ready: only the last one is ever shown.
	store.GetMutable<Terrain>(terrain)->Seed = 903;
	TerrainSnapshot later = TerrainSnapshotOf(store, TerrainWait::Never);
	CHECK(later.Seed == 901);
	for (int look = 0; later.Growing && look < 60'000; ++look) {
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
		later = TerrainSnapshotOf(store, TerrainWait::Never);
		if (later.Growing) REQUIRE(later.Seed == 901);
	}
	CHECK_FALSE(later.Growing);
	CHECK(later.Seed == 903);
	REQUIRE(later.Rivers != nullptr);
	CHECK(later.Rivers->Signature() != first.Rivers->Signature());

	// Land without an end has no sea for a river to run to.
	store.GetMutable<Terrain>(terrain)->Generator = core::Name("Hills");
	const TerrainSnapshot hills = TerrainSnapshotOf(store);
	CHECK(hills.Height != nullptr);
	CHECK(hills.Rivers == nullptr);
}
