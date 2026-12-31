// The ground of a moon and of an asteroid: craters of many sizes, the same bits everywhere.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetPicture.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/RoundGround.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

using namespace engine;
using namespace engine::scene;

TEST_SUITE_ID("engine.scene.planetcraters");
TEST_TIER("fast");

namespace {
	TerrainPlanet Moon() {
		TerrainPlanet planet;
		planet.Radius = 270'000.0f;
		planet.Relief = 7'000.0f;
		planet.Seed = 5;
		planet.Craters = 1.0f;
		planet.Temperature = -110.0f;
		planet.HasSea = planet.HasAir = false;
		return planet;
	}
	TerrainPlanet Rock() {
		TerrainPlanet planet = Moon();
		planet.Radius = 400.0f;
		planet.Relief = 80.0f;
		return planet;
	}

	// Ways all over a ball. Whole numbers and square roots alone, so every machine asks the same places.
	std::vector<PlanetPlace> Ways(int side) {
		std::vector<PlanetPlace> ways;
		for (int face = 0; face < 6; ++face)
			for (int row = 0; row < side; ++row)
				for (int column = 0; column < side; ++column) {
					PlanetPlace way{};
					way[size_t(face / 2)] = face % 2 == 0 ? 1.0 : -1.0;
					way[size_t((face / 2 + 1) % 3)] = (double(row) + 0.5) / double(side) * 2.0 - 1.0;
					way[size_t((face / 2 + 2) % 3)] = (double(column) + 0.5) / double(side) * 2.0 - 1.0;
					const double size = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
					ways.push_back({way[0] / size, way[1] / size, way[2] / size});
				}
		return ways;
	}

	// Metres of the ground along a great circle, one height each `step` metres.
	std::vector<double> Line(const PlanetGround &ground, double radius, double step, int count) {
		std::vector<double> heights;
		for (int at = 0; at < count; ++at) {
			const double along = step * at / radius;
			heights.push_back(
				ground.HeightAt({std::cos(along) * 0.6, std::sin(along), std::cos(along) * 0.8})
			);
		}
		return heights;
	}

	uint64_t BitsOf(const PlanetGround &ground, const std::vector<PlanetPlace> &ways) {
		uint64_t sum = 0xcbf29ce484222325ull;
		for (const PlanetPlace &way : ways) {
			const double height = ground.HeightAt(way);
			const PlanetClimate climate = ground.ClimateAt(way, height);
			for (const uint64_t bits :
				 {std::bit_cast<uint64_t>(height),
				  uint64_t(std::bit_cast<uint32_t>(climate.Moisture)),
				  uint64_t(std::bit_cast<uint32_t>(climate.Rock))})
				sum = (sum ^ bits) * 0x100000001b3ull;
		}
		return sum;
	}
}

TEST_CASE("a moon has craters of every size, dark plains and bright dust", "[planets][craters]") {
	const auto ground = PlanetGround::Make(Moon(), nullptr);
	double lowest = 0.0, highest = 0.0;
	size_t dark = 0, bright = 0, wrong = 0;
	const std::vector<PlanetPlace> ways = Ways(40);
	for (const PlanetPlace &way : ways) {
		const double height = ground->HeightAt(way);
		lowest = std::min(lowest, height), highest = std::max(highest, height);
		// The look from afar leaves out what is finer than its cell and nothing else.
		for (const double cell : {64.0, 1'024.0, 8'192.0})
			wrong += std::abs(ground->HeightAt(way, cell) - height) > 0.35 * cell;
		PlanetPlace beside = way;
		beside[0] += 1.0e-6;
		const double size = std::sqrt(beside[0] * beside[0] + beside[1] * beside[1] + beside[2] * beside[2]);
		for (double &part : beside)
			part /= size;
		// A quarter of a metre further on.
		CHECK(std::abs(ground->HeightAt(beside) - height) < 0.6);
		const PlanetClimate climate = ground->ClimateAt(way, height);
		CHECK(climate.Moisture == 0.0f);
		CHECK((climate.Rock >= 0.0f && climate.Rock <= 1.0f));
		dark += climate.Rock < 0.2f, bright += climate.Rock > 0.8f;
	}
	CHECK(wrong == 0);
	CHECK(lowest >= ground->Lowest());
	CHECK(highest <= ground->Highest());
	CHECK(highest - lowest > 0.7 * 7'000.0);
	CHECK(dark > ways.size() / 50);
	CHECK(dark < ways.size() / 2);
	CHECK(bright > ways.size() / 200);
	CHECK(bright < ways.size() / 4);

	// At every scale the ground goes up and down by a share of that scale.
	for (const double wide : {60.0, 600.0, 6'000.0, 60'000.0}) {
		const std::vector<double> heights = Line(*ground, 270'000.0, wide / 8.0, 2'000);
		double rough = 0.0;
		for (size_t at = 8; at + 8 < heights.size(); ++at)
			rough += std::abs(heights[at] - 0.5 * (heights[at - 8] + heights[at + 8]));
		rough /= double(heights.size() - 16) * wide;
		INFO(wide << " m: " << rough);
		CHECK(rough > 0.008);
		CHECK(rough < 0.3);
	}
}

TEST_CASE("a small body with craters is a lump, and one without has its old shape", "[planets][craters]") {
	const auto rock = PlanetGround::Make(Rock(), nullptr);
	double lowest = 0.0, highest = 0.0;
	for (const PlanetPlace &way : Ways(24)) {
		const double height = rock->HeightAt(way);
		lowest = std::min(lowest, height), highest = std::max(highest, height);
	}
	// Longer one way than the other by a quarter of its radius.
	CHECK(highest - lowest > 100.0);
	CHECK(highest <= rock->Highest());
	CHECK(lowest >= rock->Lowest());

	TerrainPlanet plain = Rock();
	plain.Craters = 0.0f;
	CHECK(BitsOf(*PlanetGround::Make(plain, nullptr), Ways(6)) != BitsOf(*rock, Ways(6)));
	TerrainPlanet fewer = Rock();
	fewer.Craters = 0.5f;
	CHECK(PlanetGround::Make(fewer, nullptr)->Signature() != rock->Signature());
	CHECK(PlanetSignature(plain) != PlanetSignature(Rock()));

	// The same bits on every machine and with every compiler, or two players stand on two moons.
	CHECK(BitsOf(*PlanetGround::Make(Moon(), nullptr), Ways(12)) == 0xef137abd207c4189ull);
	CHECK(BitsOf(*rock, Ways(12)) == 0x145f1ae69ef4b99eull);

	// It has no climates, so no picture of them is made. A moon's plains and rays need one.
	CHECK(PlanetPictureSide(*rock) == 0);
	CHECK(PlanetPictureSide(*PlanetGround::Make(Moon(), nullptr)) > 0);
}

TEST_CASE(
	"craters come back from a file, and a planet without any is written as before", "[planets][craters]"
) {
	RegisterSceneComponents();
	const auto &type = ecs::Components::Describe(ecs::Components::Of<TerrainPlanet>());
	const auto written = [&](const TerrainPlanet &planet) {
		core::ByteWriter writer;
		type.Write(writer, &planet, 1);
		return writer.TakeBytes();
	};
	TerrainPlanet none = Moon();
	none.Craters = 0.0f;
	const std::vector<std::byte> moon = written(Moon()), plain = written(none);
	CHECK(moon.size() == plain.size() + sizeof(float));
	for (const auto &[bytes, craters] : {std::pair{moon, 1.0f}, std::pair{plain, 0.0f}}) {
		core::ByteReader reader(bytes);
		TerrainPlanet read;
		type.Read(reader, &read, 1);
		CHECK_FALSE(reader.Failed());
		CHECK(reader.Remaining() == 0);
		CHECK(read.Craters == craters);
		CHECK(read.Radius == 270'000.0f);
	}
	TerrainPlanet wild = Moon();
	wild.Craters = 7.0f;
	CHECK(SanitizedPlanet(wild).Craters == 1.0f);
}

TEST_CASE("the picture of a moon has the slope of its ground", "[planets][craters]") {
	const auto ground = PlanetGround::Make(Moon(), nullptr);
	REQUIRE(PlanetPictureHasRelief(*ground));
	CHECK_FALSE(PlanetPictureHasRelief(*PlanetGround::Make(Rock(), nullptr)));
	CHECK_FALSE(PlanetPictureHasRelief(*PlanetGround::Make({}, nullptr)));
	constexpr uint32_t SIDE = 256;
	const double texel = 2.0 * 270'000.0 / SIDE;
	const auto steep = [](uint8_t byte) { return (byte - 128) / 127.0 * double(PLANET_PICTURE_STEEPEST); };
	std::vector<PlanetTexel> row(SIDE * 2);
	double off = 0.0, all = 0.0;
	size_t places = 0;
	// Two rows that lie on two faces, so the last of one and the first of the next.
	for (uint32_t face = 0; face < 5; ++face) {
		const uint32_t first = (face + 1) * SIDE - 1;
		PaintPlanetPicture(*ground, SIDE, first, row);
		for (uint32_t at = 0; at < row.size(); at += 3) {
			const PlanetPlace way =
				PlanetPictureWay(SIDE, (first + at / SIDE) / SIDE, (first + at / SIDE) % SIDE, at % SIDE);
			if (std::abs(way[1]) > 0.98) continue;
			const PlanetPlace east = PlanetEastOf(way);
			const auto beside = [&](double metres) {
				const double turn = metres / 270'000.0;
				return ground->HeightAt(
					{way[0] * std::cos(turn) + east[0] * std::sin(turn),
					 way[1] * std::cos(turn) + east[1] * std::sin(turn),
					 way[2] * std::cos(turn) + east[2] * std::sin(turn)},
					texel
				);
			};
			// On the edge of a face a texel is half as wide as in its middle.
			const double slope = (beside(texel * 0.6) - beside(-texel * 0.6)) / (texel * 1.2);
			off += std::abs(steep(row[at].Moisture) - slope), all += std::abs(slope), ++places;
			CHECK(row[at].Rock == PlanetTexelAt(*ground, way).Rock);
		}
	}
	INFO(off / double(places) << " of " << all / double(places));
	CHECK(off < 0.35 * all);
	CHECK(all / double(places) > 0.01);
}

TEST_CASE("ground among many bodies is that of the nearest one, in any order of them", "[planets][craters]") {
	// A moon that a rock nearly touches and one that lies far off.
	PlanetSet set;
	set.Bodies[0] = {{0.0, 270'900.0, 0.0}, Rock()};
	set.Bodies[1] = {{0.0, 0.0, 0.0}, Moon()};
	set.Bodies[2] = {{5.0e7, 0.0, 0.0}, Rock()};
	set.Count = 3;
	std::vector<std::shared_ptr<const PlanetGround>> lands;
	for (const PlanetSet::Body &body : set.All())
		lands.push_back(PlanetGround::Make(body.Planet, nullptr));
	const auto ground = RoundGround::Make(set, lands);
	REQUIRE(ground != nullptr);
	size_t rocks = 0, wrong = 0;
	std::vector<PlanetPlace> places;
	for (const PlanetPlace &way : Ways(6))
		for (const double off : {300.0, 480.0, 2'000.0}) {
			const PlanetPlace place{way[0] * off, 270'900.0 + way[1] * off, way[2] * off};
			std::array<double, 3> each{};
			for (size_t index = 0; index < 3; ++index) {
				const PlanetPlace &middle = set.Bodies[index].Middle;
				PlanetPlace from{place[0] - middle[0], place[1] - middle[1], place[2] - middle[2]};
				const double length = std::sqrt(from[0] * from[0] + from[1] * from[1] + from[2] * from[2]);
				for (double &part : from)
					part /= length;
				each[index] = length - double(set.Bodies[index].Planet.Radius) - lands[index]->HeightAt(from);
			}
			wrong += ground->DistanceAt(place) != std::ranges::min(each);
			wrong += std::abs(ground->RoughAt(place, 1.0e5) - std::ranges::min(each)) > 5.0e3;
			rocks += each[0] < each[1];
			places.push_back(place);
		}
	// All of them asked for together, with places far under and over any ground among them.
	places.insert(places.end(), {{0.0, 0.0, 0.0}, {0.0, 9.0e6, 0.0}, {2.0e7, 0.0, 0.0}});
	std::vector<double> many(places.size());
	ground->DistancesAt(places, many);
	for (size_t at = 0; at < places.size(); ++at)
		wrong += many[at] != ground->DistanceAt(places[at]);
	for (const double slack : {50.0, 1.0e5}) {
		ground->RoughsAt(places, slack, many);
		for (size_t at = 0; at < places.size(); ++at)
			wrong += many[at] != ground->RoughAt(places[at], slack);
	}
	CHECK(wrong == 0);
	CHECK(rocks > 100);
	CHECK(rocks < 640);
}
