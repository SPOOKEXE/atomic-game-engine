// The land of a round body from its map: the same bits everywhere, no jumps, shores that
// hold their water, and what a coarser look at it leaves out.

#include "planets/PlanetGrid.hpp"

#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <random>

using namespace engine;
using namespace engine::scene;

TEST_SUITE_ID("engine.scene.planetground");
TEST_DEPENDS("engine.scene.planetmap");
TEST_TIER("fast");

namespace {
	constexpr uint32_t SIDE = 64;
	constexpr double RADIUS = 60'000.0, CELL = RADIUS * 1.5707963267948966 / SIDE;
	constexpr size_t LAKES = 6;

	double Dot(const PlanetPlace &a, const PlanetPlace &b) {
		return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
	}
	PlanetPlace Unit(const PlanetPlace &a) {
		const double length = std::sqrt(Dot(a, a));
		return {a[0] / length, a[1] / length, a[2] / length};
	}
	PlanetPlace Way(std::mt19937 &random) {
		std::normal_distribution<double> spread;
		return Unit({spread(random), spread(random), spread(random)});
	}
	// `metres` from `way` along the ground.
	PlanetPlace Beside(const PlanetPlace &way, const PlanetPlace &towards, double metres) {
		const double out = Dot(way, towards);
		const PlanetPlace along =
			Unit({towards[0] - way[0] * out, towards[1] - way[1] * out, towards[2] - way[2] * out});
		return Unit(
			{way[0] + along[0] * metres / RADIUS,
			 way[1] + along[1] * metres / RADIUS,
			 way[2] + along[2] * metres / RADIUS}
		);
	}

	TerrainPlanet Planet() {
		TerrainPlanet planet;
		planet.Radius = float(RADIUS);
		planet.Seed = 5;
		return planet;
	}

	struct World {
		std::shared_ptr<const PlanetMap> Map;
		std::shared_ptr<const PlanetGround> Ground;
		// The middle cell of each lake.
		std::array<uint32_t, LAKES> Lakes{};
	};

	// A map with every kind of land. Only whole numbers go into it besides the noise of a ball
	// without a map, so it is the same on every machine: a bake is not, for it uses any maths.
	const World &TheWorld() {
		static const World WORLD = [] {
			World world;
			PlanetMapAbout about;
			about.Side = SIDE, about.Radius = float(RADIUS);
			about.Lowest = -4'096.0f, about.Highest = 4'095.875f;
			std::vector<PlanetCell> cells(size_t(PlanetMap::FACES) * SIDE * SIDE);
			const auto plain = PlanetMap::Make(about, cells);
			REQUIRE(plain != nullptr);
			// Steps of an eighth of a metre.
			constexpr int SEA_LEVEL = 4'096 * 8;
			TerrainPlanet noise = Planet();
			noise.Relief = 1'000.0f;
			const auto part = [&](uint32_t seed, uint32_t cell) {
				noise.Seed = seed;
				const auto ball = PlanetGround::Make(noise, nullptr);
				return int(ball->HeightAt(plain->WayOf(cell)));
			};
			for (uint32_t cell = 0; cell < cells.size(); ++cell) {
				PlanetCell &at = cells[cell];
				const int height = part(1, cell) * 14 + 1'500;
				at.Height = uint16_t(SEA_LEVEL + (height >= 0 ? height + 24 : height - 24));
				at.Water = height >= 0 ? PlanetCell::NO_WATER : PlanetCell::SEA;
				at.Moisture = uint8_t(std::clamp(128 + part(2, cell) / 3, 0, 255));
				at.Way = uint8_t(std::clamp(8 + part(3, cell) / 50, 0, 15) << 4 | PlanetCell::NOWHERE);
				const uint32_t x = cell % SIDE, y = cell / SIDE % SIDE;
				at.Fold = uint8_t((cell / 977 % 8) << 5 | (x + y) / 12 % 32);
			}
			// Shallow lakes with a rim no higher than their water, and nothing but land round them.
			size_t made = 0;
			const auto each = [&](uint32_t cell, auto &&with) {
				for (uint32_t to = 0; to < 8; ++to)
					if (const uint32_t beside = PlanetMap::Beside(SIDE, cell, to);
						beside != PlanetMap::NO_CELL)
						with(beside);
			};
			for (uint32_t cell = 100; cell < cells.size() && made < LAKES; cell += 331) {
				std::vector<uint32_t> inside{cell}, round;
				each(cell, [&](uint32_t beside) { inside.push_back(beside); });
				for (const uint32_t at : inside)
					each(at, [&](uint32_t beside) {
						if (std::ranges::find(inside, beside) == inside.end()) round.push_back(beside);
					});
				uint16_t level = 65'535;
				bool dry = true;
				for (const uint32_t at : round)
					dry &= cells[at].Water == PlanetCell::NO_WATER, level = std::min(level, cells[at].Height);
				for (const uint32_t at : inside)
					dry &= cells[at].Water == PlanetCell::NO_WATER;
				if (!dry || level < SEA_LEVEL + 100) continue;
				for (const uint32_t at : round)
					cells[at].Water = level, cells[at].Height = level;
				for (const uint32_t at : inside)
					cells[at].Water = level, cells[at].Height = uint16_t(level - (at == cell ? 400 : 24));
				world.Lakes[made++] = cell;
			}
			REQUIRE(made == LAKES);
			world.Map = PlanetMap::Make(about, std::move(cells));
			REQUIRE(world.Map != nullptr);
			world.Ground = PlanetGround::Make(Planet(), world.Map);
			return world;
		}();
		return WORLD;
	}

	// What 10,000 places come to, a hundred to a row: their heights and climates to the bit.
	constexpr std::array<uint64_t, 100> TABLE{
		// clang-format off
		0x58368d137b198cf7ull, 0x180ea44ecebaccf9ull, 0x7c106051d95c121cull, 0x034b571c7c729a61ull,
		0x42dade71ec16e202ull, 0x493f624db64fe64eull, 0x96c3bb55b6158ff1ull, 0x8584c00909cfef23ull,
		0x9e65da0fd2c9eb42ull, 0x9dad13d6c0d63f3bull, 0x7148d4c35fde8bf4ull, 0xe67322ccaf0e9de4ull,
		0x0800f3af0b9f55b8ull, 0xde7f7e0657e7b190ull, 0x800823735d86970aull, 0xdc14678784d45ccfull,
		0x6f7761f3c4c535e6ull, 0x2e3775ab46edfe65ull, 0x2e6e6a3297c248d7ull, 0xb0b488ee5a51537eull,
		0x992b021f7bf2907cull, 0x13a0985cadc14235ull, 0xb3ad73556942976cull, 0x3fc14e73a7a7af14ull,
		0xa4b2e8afabf16a65ull, 0x1ef3a5afc3ec0524ull, 0x17aec4b6af65864aull, 0xe8276ab3c97ae4c9ull,
		0xd0e0f699d0c67fb6ull, 0x4deda37387180feeull, 0xa17167abe4bd7ff4ull, 0x27d3fbfd79c02f00ull,
		0xcdc8a33859199c28ull, 0x324366deead63370ull, 0x9f616acd7741eb96ull, 0x894c5565e030e0d1ull,
		0x9b2a139485a87ebdull, 0xcc98dd1d81b078faull, 0xa033a076a8ac6a2full, 0xbafc9bd5041c02a0ull,
		0xdf361af4ed53d1d5ull, 0x542ad8374fbc51ecull, 0x6a4ada1480bfcfcbull, 0x51df9cd4d1b8d13eull,
		0x7655d5bbf39ec364ull, 0x937893259be6e2f4ull, 0x23eb2183362a2f61ull, 0x781c6d10d8bc9c98ull,
		0x23bbd74f7a73c943ull, 0x61769e6265a2deecull, 0xc7f336798e638f41ull, 0x5a2e69fcdf7290caull,
		0x195fb57d668c7f25ull, 0x9024da4b773e732bull, 0xa183850e25894b7aull, 0x6abe3763e6113dbbull,
		0xaba0ca86e53b572full, 0xabaf2ee1d147005bull, 0xcfcdc74383c4bc7bull, 0x64e5a1b94e44b14full,
		0xac01e000ca29cf8full, 0x9b0cddb4685298eeull, 0x943597279d23a39full, 0x23fa509d8aeb6e55ull,
		0x81bc65bc74cf46a1ull, 0x74ddc724bb563e5aull, 0xbf0d566836ba97a7ull, 0x64721ce5d0df3559ull,
		0x14430b5e5da35254ull, 0x66a3e96c4f263d1bull, 0x894dd487bae6959dull, 0xa059df299110bc05ull,
		0x3e8d187d4d3eb00cull, 0x169eceb11dbb8f9cull, 0xf360ccf8908ab651ull, 0xad6abb5699e68c1bull,
		0x170380a859510355ull, 0x9019bbec1ad5ca81ull, 0xd56ae2916e9cdfb2ull, 0x95f6e7827e41f741ull,
		0xfaf19b1a908ef6f4ull, 0x68d5d18152b8579aull, 0x6cd1a1f941394b34ull, 0xb70708f3aa36d8e9ull,
		0xa536acf7b26452eaull, 0x1c4859111699e729ull, 0xf0103a4cfb797914ull, 0x9d09a10ba111ace9ull,
		0x49dff334633dfea2ull, 0xe36b682f1679be90ull, 0x4cfed3d130463c80ull, 0x870dc507b6806239ull,
		0xe1e0e187927572d1ull, 0xa7f0c7a7f977ff9dull, 0x4045d04de61b5132ull, 0x7ec04d34090ce10full,
		0xb4b11c46bcf1f14bull, 0x4445dc8a0d53b7b0ull, 0x7b6c1eb94c212869ull, 0x7cc75b472ca6a64cull,
		// clang-format on
	};
}

TEST_CASE("the ground of a map has the same bits on every machine", "[planetground]") {
	const World &world = TheWorld();
	// The middles of the cells of a finer grid, for this file's own maths may be fused.
	PlanetMapAbout about = world.Map->About();
	about.Side = 256;
	const auto places = PlanetMap::Make(about, std::vector<PlanetCell>(size_t(6) * 256 * 256));
	REQUIRE(places != nullptr);
	std::array<uint64_t, 100> found{};
	for (size_t row = 0; row < found.size(); ++row) {
		uint64_t sum = 0xcbf29ce484222325ull;
		for (size_t at = 0; at < 100; ++at) {
			const PlanetPlace way = places->WayOf(uint32_t((row * 100 + at) * 39 + 7));
			const double height = world.Ground->HeightAt(way);
			const PlanetClimate climate = world.Ground->ClimateAt(way, height);
			for (const uint64_t bits :
				 {std::bit_cast<uint64_t>(height),
				  uint64_t(std::bit_cast<uint32_t>(climate.Temperature)),
				  uint64_t(std::bit_cast<uint32_t>(climate.Moisture)),
				  uint64_t(std::bit_cast<uint32_t>(climate.Rock))})
				sum = (sum ^ bits) * 0x100000001b3ull;
		}
		found[row] = sum;
	}
	std::string text;
	for (const uint64_t sum : found)
		text += "\t\t0x" + [&] {
			std::array<char, 24> digits{};
			std::snprintf(digits.data(), digits.size(), "%016llx", static_cast<unsigned long long>(sum));
			return std::string(digits.data());
		}() + "ull,\n";
	INFO(text);
	CHECK(found == TABLE);

	// Another seed, or a map with one other cell, is other land.
	TerrainPlanet other = Planet();
	other.Seed = 6;
	CHECK(PlanetGround::Make(other, world.Map)->Signature() != world.Ground->Signature());
	std::vector<PlanetCell> cells(world.Map->Cells().begin(), world.Map->Cells().end());
	cells[9].Moisture ^= 1;
	const auto changed = PlanetMap::Make(world.Map->About(), std::move(cells));
	CHECK(PlanetGround::Make(Planet(), changed)->Signature() != world.Ground->Signature());
	CHECK(world.Ground->Map() == world.Map.get());
}

TEST_CASE("many heights asked for together are those asked for one by one", "[planetground]") {
	const World &world = TheWorld();
	std::mt19937 random(13);
	// Any way at all, over the edges and corners of the map's faces, and round the lakes. Groups lie
	// within a step of each other as the corners of a mesh do, or further off.
	std::vector<PlanetPlace> ways;
	const auto group = [&](const PlanetPlace &middle, double wide) {
		for (int at = 0; at < 8; ++at)
			ways.push_back(Beside(middle, Way(random), wide * at));
	};
	for (int place = 0; place < 1'500; ++place) {
		const double wide = std::array{0.5, 20.0, 700.0, 9'000.0}[size_t(place) % 4];
		group(Way(random), wide);
		group(Beside(world.Map->WayOf(world.Lakes[size_t(place) % LAKES]), Way(random), place % 4'000), wide);
		PlanetPlace edge = Way(random);
		edge[size_t(place) % 3] = edge[size_t(place + 1) % 3];
		group(Unit(edge), wide);
	}
	group(Unit({1.0, 1.0, 1.0}), 300.0);
	group({0.0, 0.0, 1.0}, 300.0);
	// A few more than whole groups.
	for (int more = 0; more < 5; ++more)
		ways.push_back(Way(random));

	TerrainPlanet bare = Planet(), moon = Planet();
	bare.Relief = 1'000.0f, moon.Relief = 1'000.0f, moon.Craters = 0.5f;
	const std::array grounds{
		world.Ground, PlanetGround::Make(bare, nullptr), PlanetGround::Make(moon, nullptr)
	};
	for (size_t ground = 0; ground < grounds.size(); ++ground)
		for (const double cell : {0.0, 3.0, 500.0}) {
			std::vector<double> one(ways.size()), many(ways.size()), narrow(ways.size()), few(ways.size());
			for (size_t at = 0; at < ways.size(); ++at)
				one[at] = grounds[ground]->HeightAt(ways[at], cell);
			grounds[ground]->HeightsAt(ways, cell, many);
			detail::NarrowHeights.Arm();
			grounds[ground]->HeightsAt(ways, cell, narrow);
			detail::NarrowHeights.Disarm();
			// Any number of them.
			for (size_t from = 0, count = 0; from < ways.size(); from += count, ++count)
				grounds[ground]->HeightsAt(
					std::span(ways).subspan(from).first(std::min(count, ways.size() - from)),
					cell,
					std::span(few).subspan(from)
				);
			CAPTURE(ground, cell);
			CHECK(many == one);
			CHECK(narrow == one);
			CHECK(few == one);
		}
}

TEST_CASE("the ground has no jump, and a coarse look at it is close", "[planetground]") {
	const World &world = TheWorld();
	const PlanetGround &ground = *world.Ground;
	std::mt19937 random(11);
	double steepest = 0.0, damp = 0.0, warm = 0.0;
	std::array<double, 6> off{};
	for (int place = 0; place < 40'000; ++place) {
		PlanetPlace way = Way(random);
		// Every other one near a lake, where the most is asked of it.
		if (place % 2 == 1)
			way = Beside(world.Map->WayOf(world.Lakes[size_t(place / 2) % LAKES]), way, place % 5'000);
		const double height = ground.HeightAt(way);
		REQUIRE(height <= ground.Highest());
		REQUIRE(height >= ground.Lowest());
		const PlanetPlace near = Beside(way, Way(random), 0.05);
		steepest = std::max(steepest, std::abs(ground.HeightAt(near) - height) / 0.05);
		if (place % 8 == 0) {
			const PlanetPlace next = Beside(way, Way(random), 1.0);
			const PlanetClimate here = ground.ClimateAt(way, 0.0), there = ground.ClimateAt(next, 0.0);
			damp = std::max(damp, std::abs(double(here.Moisture) - double(there.Moisture)));
			warm = std::max(warm, std::abs(double(here.Temperature) - double(there.Temperature)));
			double cell = 8.0;
			for (double &most : off) {
				most = std::max(most, std::abs(ground.HeightAt(way, cell) - height) / cell);
				cell *= 4.0;
			}
		}
	}
	CAPTURE(steepest, damp, warm, off);
	CHECK(steepest < 12.0);
	CHECK(damp < 0.01);
	CHECK(warm < 0.05);
	for (const double most : off)
		CHECK(most < 0.1);
}

TEST_CASE("the sea and the lakes stay where the map has them", "[planetground]") {
	const World &world = TheWorld();
	const PlanetGround &ground = *world.Ground;
	const PlanetMap &map = *world.Map;
	std::mt19937 random(12);
	size_t inland = 0, open = 0;
	for (int place = 0; place < 40'000; ++place) {
		const PlanetPlace way = Way(random);
		// Whatever is within a cell of it, since the ground wavers by less than one.
		bool sea = false, land = false, lake = false;
		for (int part = 0; part < 12; ++part) {
			const PlanetMapPlace round = map.At(Beside(way, Way(random), part * CELL * 0.1));
			sea |= round.Sea > 0.0, land |= round.Sea < 1.0, lake |= round.Lake > 0.0;
		}
		const double height = ground.HeightAt(way);
		inland += !sea && !lake ? 1 : 0, open += !land ? 1 : 0;
		REQUIRE((sea || lake || height > 0.0));
		REQUIRE((land || height < 0.0));
	}
	CHECK(inland > 5'000);
	CHECK(open > 1'000);

	for (const uint32_t lake : world.Lakes) {
		const PlanetPlace middle = map.WayOf(lake);
		const double level = map.WaterOf(map.Cells()[lake]);
		CHECK(ground.HeightAt(middle) < level - 5.0);
		// No way out of it is under its water all along.
		for (int ray = 0; ray < 64; ++ray) {
			const PlanetPlace towards = Way(random);
			double most = -1.0e9;
			for (double metres = 0.0; metres < 4.2 * CELL; metres += 10.0)
				most = std::max(most, ground.HeightAt(Beside(middle, towards, metres)));
			REQUIRE(most > level);
		}
	}
}
