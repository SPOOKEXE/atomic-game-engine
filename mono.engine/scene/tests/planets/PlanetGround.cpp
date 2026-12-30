// The land of a round body from its map: the same bits everywhere, no jumps, shores that
// hold their water, and what a coarser look at it leaves out.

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
		0x2701a9e7e99adbbeull, 0x632ebe076133ca9aull, 0x9b5220e706ba0c78ull, 0x529ab3717668d6fdull,
		0x9ebeed6d914915cdull, 0x3956fd7fdb55eb05ull, 0x5c76c7ae5d8c3836ull, 0x58ada52e24f0add6ull,
		0x8f905cd50d875c7eull, 0xda3b0ef14fcf42f7ull, 0xd59d32e1c77beabeull, 0x192009b886394790ull,
		0xd44e91a4be8c0b68ull, 0x41d19de58536da68ull, 0x0b1dde348883ec3full, 0x0f516c707395c6aaull,
		0x1758f3f4f5c0181dull, 0x6d8e479b17315ec1ull, 0x83d3f68d9d901e95ull, 0xef7023b500d3ede7ull,
		0x0fbb01e6a9e46b17ull, 0xed51e34a32da27f8ull, 0x6b8baaf6d4eea421ull, 0x16f8bc0f2b1b2b4bull,
		0x048299ef60697343ull, 0xbdefd9ca593aa6b5ull, 0x0970ee11bb629116ull, 0xd6f4663244d6a150ull,
		0xc6c5305590e17f1aull, 0x939dd98619ca2796ull, 0x4ba62952bfb66532ull, 0xa9cead088d4fc044ull,
		0xa053a38aaab2d6afull, 0x16f904f9b487f913ull, 0xa054a865a134d3ffull, 0x2b94ae03b2a333f3ull,
		0xad32db2a1259a254ull, 0x5fa9ad409765a3f9ull, 0x4af5cd8a135e2115ull, 0xb1484d8e96d09f6eull,
		0xa2499111f1f08376ull, 0xce05cc6ac2df559bull, 0x6fff4ffa49a70f74ull, 0x4b62d3f49628979eull,
		0x22f43971722b4429ull, 0x1948c8196b91c5daull, 0xf9dda8a81577fe34ull, 0x3190b301a658cf07ull,
		0xabae760ce4809d53ull, 0x59efef98038cdcddull, 0x0c1a509a1e07b806ull, 0x2ff734dd51602619ull,
		0x82b13a6e19f5ef47ull, 0x30ff5de752121d3full, 0xe7295943f3958adcull, 0x5e07b683bc5deb6full,
		0x2494a65135a4febdull, 0xdbbb62076a4dab62ull, 0xefa76c6a0ce0306cull, 0x5760de100f351e67ull,
		0x647aab190a24a0acull, 0x032101f34a4cdbd9ull, 0x4a81e8374f852693ull, 0x4576261d56457541ull,
		0x82c31e5377b9414eull, 0xc2c670c87ce197e1ull, 0x0350c67068508aadull, 0xf5f763ef093df8f9ull,
		0x27448d339f7b5804ull, 0xefb7a219b8b3d6bdull, 0x84168f416bd8b6dfull, 0x75671960224e169eull,
		0x4c8af394114ae736ull, 0x67155a458bcd2b2aull, 0x59c1e913e960e78cull, 0x4cd62bc77fd696aaull,
		0xfd5019fca4f8c7acull, 0xf96b0bdb8d0b3eebull, 0x7e25392c046c1fc0ull, 0xba7979d1776a3345ull,
		0xaf33a3cf01ec228full, 0x0562b7bec77139caull, 0x23daf0c287bf2cb0ull, 0xb821265b109ecd89ull,
		0x55af427727275369ull, 0xb313efb090d2dfd3ull, 0x1920e1ed8ac64dc0ull, 0x1c45ea1acabed5e4ull,
		0x2a72d2305b1515e3ull, 0xee773096048ac568ull, 0xa96a243e39256268ull, 0xd0fe1ce01afdc53full,
		0x604c6b9c5d8bf115ull, 0x02d28684b64c3852ull, 0x0023d014535be474ull, 0x490c195b0c12fed7ull,
		0x447842a099a454d7ull, 0x730646f7e42770f9ull, 0x28ac13e5e6ad03b2ull, 0xaefc0c596fd35d97ull,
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
