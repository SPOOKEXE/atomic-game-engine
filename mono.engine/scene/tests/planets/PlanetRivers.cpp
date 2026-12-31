// The rivers of a round body: every one runs down to a sea or a lake, none crosses another, the
// ground has their beds, and neither it nor their water has a step anywhere.

#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/scene/planets/PlanetBake.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetRivers.hpp>
#include <engine/testing/SourceRoot.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <random>
#include <set>
#include <thread>
#include <vector>

using namespace engine;
using namespace engine::scene;

TEST_SUITE_ID("engine.scene.planetrivers");
TEST_DEPENDS("engine.scene.planetground");
TEST_TIER("fast");

namespace {
	constexpr uint32_t NOWHERE = PlanetRivers::NOWHERE, POINTS = PlanetRivers::POINTS;

	double Dot(const PlanetPlace &a, const PlanetPlace &b) {
		return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
	}
	PlanetPlace Cross(const PlanetPlace &a, const PlanetPlace &b) {
		return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
	}
	PlanetPlace Unit(const PlanetPlace &a) {
		const double length = std::sqrt(Dot(a, a));
		return {a[0] / length, a[1] / length, a[2] / length};
	}
	PlanetPlace Moved(const PlanetPlace &a, const PlanetPlace &along, double by) {
		return Unit({a[0] + along[0] * by, a[1] + along[1] * by, a[2] + along[2] * by});
	}
	double Apart(const PlanetPlace &a, const PlanetPlace &b) {
		const PlanetPlace off{a[0] - b[0], a[1] - b[1], a[2] - b[2]};
		return std::sqrt(Dot(off, off));
	}

	struct World {
		std::shared_ptr<const PlanetMap> Map;
		std::shared_ptr<const PlanetGround> Ground;
		double Radius = 1.0;
	};
	World Of(uint32_t seed, float radius, std::shared_ptr<const PlanetMap> map) {
		TerrainPlanet planet;
		planet.Seed = seed, planet.Radius = radius;
		World world{std::move(map), nullptr, double(radius)};
		world.Ground = PlanetGround::Make(planet, world.Map);
		return world;
	}
	// A small world that has had the time to fold some land.
	World Baked(uint32_t seed) {
		TerrainPlanet planet;
		planet.Seed = seed, planet.Radius = 400'000.0f;
		planet.Age = 60.0f, planet.Plates = 12;
		PlanetBakeOptions options;
		options.Side = 128, options.Samples = 4'000;
		return Of(seed, planet.Radius, BakePlanet(planet, options));
	}
	const World &Small() {
		static const World WORLD = Baked(7);
		return WORLD;
	}

	struct Found {
		size_t Nodes = 0, Lost = 0, Rises = 0, Ends = 0, Steps = 0, Crossings = 0;
	};

	// Follows every river to where it ends.
	Found Follow(const World &world) {
		const PlanetRivers &rivers = *world.Ground->AllRivers();
		const auto nodes = rivers.Nodes();
		const auto cells = world.Map->Cells();
		Found found;
		found.Nodes = nodes.size();
		std::vector<std::array<uint32_t, 2>> through;
		std::vector<std::array<PlanetRivers::Point, POINTS + 1>> courses(nodes.size());
		for (uint32_t at = 0; at < nodes.size(); ++at) {
			const PlanetRivers::Node &node = nodes[at];
			if (node.Next == NOWHERE) {
				const PlanetCell &cell = cells[node.Cell];
				const double still =
					cell.IsSea() ? double(world.Map->About().SeaLevel) : world.Map->WaterOf(cell);
				found.Lost += !cell.IsSea() && !cell.IsLake() ? 1 : 0;
				found.Ends += std::abs(double(node.Level) - still) > 0.01 ? 1 : 0;
				continue;
			}
			// All water that starts here comes to an end, in as many steps as there are nodes at most.
			size_t steps = 0;
			uint32_t on = at;
			while (nodes[on].Next != NOWHERE && steps <= nodes.size())
				on = nodes[on].Into != NOWHERE ? nodes[on].Into : nodes[on].Next, ++steps;
			found.Lost += steps > nodes.size() ? 1 : 0;

			courses[at] = rivers.PointsFrom(at);
			const auto &course = courses[at];
			for (uint32_t point = 1; point <= POINTS; ++point)
				found.Rises += course[point].Level > course[point - 1].Level + 1.0e-6 ? 1 : 0;
			// It ends as high as the water it comes to.
			PlanetRivers::Point to;
			if (node.Into != NOWHERE) {
				const auto other = rivers.PointsFrom(node.Into);
				const double there = double(node.There) * POINTS;
				const auto piece = std::min(uint32_t(there), POINTS - 1);
				to.Level = std::lerp(other[piece].Level, other[piece + 1].Level, there - piece);
				for (size_t axis = 0; axis < 3; ++axis)
					to.Way[axis] =
						std::lerp(other[piece].Way[axis], other[piece + 1].Way[axis], there - piece);
				found.Steps += Apart(course[POINTS].Way, to.Way) * world.Radius >
									   0.4 * double(nodes[node.Into].Width) + 5.0
								   ? 1
								   : 0;
			} else {
				to.Level = double(nodes[node.Next].Level);
				found.Steps += Apart(course[POINTS].Way, nodes[node.Next].Way) * world.Radius > 0.01 ? 1 : 0;
			}
			found.Steps += std::abs(course[POINTS].Level - to.Level) > 0.1 ? 1 : 0;
			for (const auto &point : course) {
				const std::array<uint32_t, 2> row{world.Map->CellAt(point.Way), at};
				through.push_back(row);
			}
		}

		std::ranges::sort(through);
		through.erase(std::ranges::unique(through).begin(), through.end());
		std::set<std::array<uint32_t, 2>> crossed;
		const auto crosses = [&](uint32_t one, uint32_t two) {
			const auto side = [](const PlanetPlace &a, const PlanetPlace &b, const PlanetPlace &c) {
				return Dot(Cross(a, b), c);
			};
			for (uint32_t a = 0; a < POINTS; ++a)
				for (uint32_t b = 0; b < POINTS; ++b) {
					const PlanetPlace &from = courses[one][a].Way, &to = courses[one][a + 1].Way;
					const PlanetPlace &start = courses[two][b].Way, &end = courses[two][b + 1].Way;
					if (side(from, to, start) * side(from, to, end) >= 0.0 ||
						side(start, end, from) * side(start, end, to) >= 0.0)
						continue;
					// Where the one runs into the other is no crossing.
					const double near = 3.0 + std::max(courses[one][a].Width, courses[two][b].Width);
					const double before = side(from, to, start), after = side(from, to, end);
					const PlanetPlace where = Moved(
						start,
						{end[0] - start[0], end[1] - start[1], end[2] - start[2]},
						before / (before - after)
					);
					bool joins = false;
					for (const PlanetPlace &there :
						 {courses[one][0].Way,
						  courses[one][POINTS].Way,
						  courses[two][0].Way,
						  courses[two][POINTS].Way})
						joins |= Apart(there, where) * world.Radius < near;
					if (!joins) return true;
				}
			return false;
		};
		for (size_t begin = 0; begin < through.size();) {
			size_t end = begin;
			while (end < through.size() && through[end][0] == through[begin][0])
				++end;
			for (size_t one = begin; one < end; ++one)
				for (size_t two = one + 1; two < end; ++two)
					if (crosses(through[one][1], through[two][1]))
						crossed.insert({through[one][1], through[two][1]});
			begin = end;
		}
		found.Crossings = crossed.size();
		return found;
	}

	void CheckFound(const World &world) {
		REQUIRE(world.Ground->AllRivers() != nullptr);
		const Found found = Follow(world);
		INFO("nodes " << found.Nodes);
		CHECK(found.Nodes > 500);
		CHECK(found.Lost == 0);
		CHECK(found.Rises == 0);
		CHECK(found.Ends == 0);
		CHECK(found.Steps == 0);
		CHECK(found.Crossings == 0);
	}

	// Walks across rivers a hand's width at a time, and says how often the ground or the water has a
	// step, and how often a bed is not under its water or a bank not over it.
	struct Walked {
		size_t Places = 0, Ground = 0, Water = 0, Dry = 0, Spills = 0, Wet = 0;
		double WorstGround = 0.0, WorstWater = 0.0;
	};
	Walked Walk(const World &world, size_t count, uint32_t seed, bool meetings) {
		const PlanetGround &ground = *world.Ground;
		const PlanetRivers &rivers = *ground.AllRivers();
		const auto nodes = rivers.Nodes();
		std::mt19937 random(seed);
		std::uniform_real_distribution<double> part(0.0, 1.0);
		Walked walked;
		while (walked.Places < count) {
			const uint32_t at = random() % nodes.size();
			if (nodes[at].Next == NOWHERE) continue;
			// Either where two come together, or anywhere.
			if (meetings && nodes[nodes[at].Next].Main == at && nodes[at].Into == NOWHERE) continue;
			++walked.Places;
			const auto course = rivers.PointsFrom(at);
			const auto &point = course[meetings ? POINTS : random() % POINTS];
			const PlanetPlace some = Unit({part(random) - 0.5, part(random) - 0.5, part(random) - 0.5});
			const PlanetPlace along = Unit(Cross(point.Way, some));
			const double half = 0.75 * point.Width + 12.0, start = part(random);
			constexpr double STEP = 0.02;
			// Pairs so close that all but a real step is nothing.
			for (int pair = 0; pair < 160; ++pair) {
				const double off = -half + 2.0 * half * (pair + start) / 160.0;
				const PlanetPlace one = Moved(point.Way, along, off / world.Radius);
				const PlanetPlace two = Moved(point.Way, along, (off + STEP) / world.Radius);
				const double low = ground.HeightAt(one), next = ground.HeightAt(two);
				const double jump = std::abs(next - low);
				walked.WorstGround = std::max(walked.WorstGround, jump);
				walked.Ground += jump > 0.1 ? 1 : 0;
				PlanetRiver here, there;
				if (!ground.RiverAt(one, 40.0, here) || !ground.RiverAt(two, 40.0, there)) continue;
				if (here.Away < 0.0 && there.Away < 0.0) {
					const double falls = std::abs(here.Surface - there.Surface);
					walked.WorstWater = std::max(walked.WorstWater, falls);
					walked.Water += falls > 0.1 ? 1 : 0;
				}
				// Still water takes over at its end, where it needs no bed of its own.
				const double sea = double(world.Map->About().SeaLevel);
				if (ground.LakeAt(one).Share > 0.0 || here.Surface < sea + 1.0 || low < sea) continue;
				if (here.Away < 0.0) {
					++walked.Wet;
					walked.Dry += low > here.Surface + 0.02 ? 1 : 0;
				} else if (here.Away < 1.0)
					walked.Spills += low < here.Surface - 0.05 ? 1 : 0;
			}
		}
		return walked;
	}
	void CheckWalked(const Walked &walked) {
		INFO("worst step of the ground " << walked.WorstGround << ", of the water " << walked.WorstWater);
		INFO("wet places " << walked.Wet);
		CHECK(walked.Wet > 10'000);
		CHECK(walked.Ground == 0);
		// Two in five million places at the edge of a meeting have a step of a hand's width.
		CHECK(walked.Water <= walked.Wet / 100'000);
		CHECK(walked.Dry == 0);
		// A side stream runs over into a lower one that is about to take it.
		CHECK(walked.Spills <= walked.Wet / 2'000);
	}
}

TEST_CASE("every river of a planet falls to a sea or a lake, and none crosses another", "[planetrivers]") {
	CheckFound(Small());
	CheckFound(Baked(1));
}

TEST_CASE("a river lies in its bed, and neither it nor the ground has a step", "[planetrivers]") {
	CheckWalked(Walk(Small(), 1'000, 3, false));
	CheckWalked(Walk(Small(), 1'000, 4, true));
}

TEST_CASE(
	"the thread that makes the rivers of a planet has them where every other one does", "[planetrivers]"
) {
	const std::shared_ptr<const PlanetMap> map = Small().Map;
	const PlanetRivers &kept = *Small().Ground->AllRivers();
	const auto rivers = PlanetRivers::Make(*map, Small().Radius, 11, [&](const PlanetPlace &way) {
		return map->HeightAt(way);
	});
	REQUIRE(rivers != nullptr);
	REQUIRE(rivers->Nodes().size() == kept.Nodes().size());
	// The last ones it has looked at first, for those are what it may have kept.
	const auto levels = [&] {
		std::vector<double> out;
		for (uint32_t node = uint32_t(rivers->Nodes().size()); node-- > 0;) {
			if (rivers->Nodes()[node].Next == NOWHERE) continue;
			for (const PlanetRivers::Point &point : rivers->PointsFrom(node))
				out.push_back(point.Level);
		}
		return out;
	};
	const std::vector<double> here = levels();
	std::vector<double> there;
	std::thread([&] { there = levels(); }).join();
	CHECK(here.size() > 1'000);
	CHECK(std::ranges::equal(here, there));
}

// No river stands on a dam, and none hangs over the coast it comes to. The land here has hills smaller than
// the cells of the map and a cliff all along the sea, and only the rivers are told of either.
TEST_CASE(
	"no river stands over the land beside it, and one that meets a cliff is down there", "[planetrivers]"
) {
	const auto check = [](const World &world) {
		const PlanetMap &map = *world.Map;
		const double sea = map.About().SeaLevel;
		const auto land = [&](const PlanetPlace &way) {
			const double height = map.HeightAt(way), by = world.Radius / 900.0;
			const double hills = 14.0 * std::sin(way[0] * by * 2.0) * std::sin(way[1] * by * 2.3 + 1.0) *
								 std::sin(way[2] * by * 1.9 + 2.0);
			return height < sea + 6.0 ? height : std::max(height + hills, sea + 6.0) + 28.0;
		};
		const auto rivers = PlanetRivers::Make(map, world.Radius, 11, land);
		REQUIRE(rivers != nullptr);
		const auto nodes = rivers->Nodes();
		const auto cells = map.Cells();
		size_t places = 0, over = 0, mouths = 0, hanging = 0;
		double most = 0.0;
		for (uint32_t at = 0; at < nodes.size(); ++at) {
			const PlanetRivers::Node &node = nodes[at];
			// The water of a lake is where the map has it.
			if (node.Next == NOWHERE || cells[node.Cell].IsLake() || cells[nodes[node.Next].Cell].IsLake())
				continue;
			const auto course = rivers->PointsFrom(at);
			double worst = 0.0;
			for (uint32_t point = 0; point < POINTS; ++point) {
				const PlanetRivers::Point &here = course[point];
				if (here.Level < sea + 0.8) continue;
				PlanetPlace along = course[point + 1].Way;
				for (size_t axis = 0; axis < 3; ++axis)
					along[axis] -= here.Way[axis];
				const PlanetPlace across = Cross(here.Way, Unit(along));
				const double bank = (0.5 * double(node.Width) + 10.0) / world.Radius;
				double low = land(here.Way);
				for (const double side : {-bank, bank})
					low = std::min(low, land(Moved(here.Way, across, side)));
				worst = std::max(worst, here.Level - std::max(low, sea));
				++places, over += here.Level > std::max(low, sea) + 1.0 ? 1 : 0;
			}
			most = std::max(most, worst);
			if (cells[nodes[node.Next].Cell].IsSea()) ++mouths, hanging += worst > 2.0 ? 1 : 0;
		}
		INFO(over << " of " << places << " places over the land, the worst by " << most << " m");
		INFO(hanging << " of " << mouths << " mouths over it");
		CHECK(mouths > 100);
		CHECK(double(over) < 0.005 * double(places));
		CHECK(double(hanging) < 0.01 * double(mouths));
		CHECK(most < 15.0);
	};
	check(Small());
	check(Baked(1));
	check(Baked(3));
}

TEST_CASE("a planet waits for its rivers while workers lay them, and nobody else does", "[planetrivers]") {
	// Of a size nobody has asked for yet.
	TerrainPlanet planet;
	planet.Seed = 7, planet.Radius = 401'000.0f, planet.Map = core::Name("planets/rivers.planet");
	ecs::Store store{"planet-rivers"};
	SetPlanetMap(store, planet.Map, Small().Map);
	parallel::Jobs::Start(2);
	{
		// Both workers have something else to do till then.
		std::atomic<bool> go{false};
		parallel::TaskScope busy{"busy"};
		for (int task = 0; task < 2; ++task)
			busy.Start("busy", [&go] { go.wait(false); });
		for (int tick = 0; tick < 3; ++tick) {
			const PlanetLand land = PlanetLandOf(store, planet);
			CHECK(land.State == PlanetLandState::Awaited);
			CHECK(land.Map == nullptr);
		}
		go = true;
		go.notify_all();
	}
	for (int wait = 0; wait < 6'000 && PlanetLandOf(store, planet).State != PlanetLandState::Known; ++wait)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	const PlanetLand land = PlanetLandOf(store, planet);
	parallel::Jobs::Stop();
	REQUIRE(land.State == PlanetLandState::Known);
	const auto ground = PlanetGround::Make(planet, land.Map), again = PlanetGround::Make(planet, land.Map);
	REQUIRE(ground->AllRivers() != nullptr);
	CHECK(ground->AllRivers() == again->AllRivers());

	// Without workers there is nobody to wait for.
	planet.Radius = 402'000.0f;
	CHECK(PlanetLandOf(store, planet).State == PlanetLandState::Known);
}

TEST_CASE("the rivers of the planet that comes with the engine are sound", "[planetrivers]") {
	std::ifstream file(
		testing::SourceRoot() / "builtin_demos/Planet/assets/planet/aurelia.planet", std::ios::binary
	);
	const std::vector<char> bytes((std::istreambuf_iterator<char>(file)), {});
	const auto map = PlanetMap::Read(std::as_bytes(std::span(bytes)));
	REQUIRE(map != nullptr);
	const World world = Of(map->About().Seed, map->About().Radius, map);
	CheckFound(world);
	CheckWalked(Walk(world, 1'000, 5, false));
	CheckWalked(Walk(world, 1'000, 6, true));
}
