// The sea, the lakes and the rivers of round bodies: waves without a seam round the ball, lakes
// that stand at their rim, boats that float level on every side, and boats that rivers carry down.

#include "WaterWorld.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/planets/PlanetBake.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetRivers.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/RoundLakes.hpp>
#include <engine/water/RoundWater.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>
#include <vector>

TEST_SUITE_ID("engine.water.roundworld")
TEST_DEPENDS("engine.water.waterstep")
TEST_DEPENDS("engine.scene.planetground")

using namespace engine;
using namespace engine::water;
using core::CFrame;
using core::Vector3;
using scene::PlanetPlace;

namespace {
	PlanetPlace Unit(PlanetPlace way) {
		const double length = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
		for (double &part : way)
			part /= length;
		return way;
	}
	double Dot(const PlanetPlace &a, const PlanetPlace &b) {
		return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
	}
	Vector3 At(const PlanetPlace &middle, const PlanetPlace &way, double out) {
		return {
			float(middle[0] + way[0] * out), float(middle[1] + way[1] * out), float(middle[2] + way[2] * out)
		};
	}

	constexpr float RADIUS = 60'000.0f;
	// Where the one lake of the map is, and how high it stands over the sea.
	const PlanetPlace LAKE = Unit({0.3, -0.8, 0.52});
	constexpr double LAKE_LEVEL = 400.0;

	// Sea, but for one round land with a lake in it.
	std::shared_ptr<const scene::PlanetMap> LakeMap() {
		scene::PlanetMapAbout about;
		about.Side = 64;
		about.Radius = RADIUS;
		about.Lowest = -1'000.0f;
		about.Highest = 1'000.0f;
		std::vector<scene::PlanetCell> cells(size_t(scene::PlanetMap::FACES) * about.Side * about.Side);
		const auto plain = scene::PlanetMap::Make(about, cells);
		REQUIRE(plain != nullptr);
		const auto code = [&](double metres) {
			return uint16_t(std::lround((metres - double(about.Lowest)) / 2'000.0 * 65'535.0));
		};
		for (uint32_t index = 0; index < cells.size(); ++index) {
			scene::PlanetCell &cell = cells[index];
			// In cells from the middle of the lake.
			const double away = std::acos(std::clamp(Dot(plain->WayOf(index), LAKE), -1.0, 1.0)) * 64.0 /
								(0.5 * std::numbers::pi);
			const double height = away < 3.5 ? 330.0 : away < 9.0 ? 480.0 : -300.0;
			cell.Height = code(height);
			cell.Water = away < 5.5	   ? code(LAKE_LEVEL)
						 : away >= 9.0 ? scene::PlanetCell::SEA
									   : scene::PlanetCell::NO_WATER;
		}
		auto map = scene::PlanetMap::Make(about, std::move(cells));
		REQUIRE(map != nullptr);
		return map;
	}

	// A world with one planet and the ground of it.
	struct SeaWorld : water::testing::WaterWorld {
		ecs::Entity Planet;
		scene::TerrainPlanet Row;

		explicit SeaWorld(const Vector3 &middle, std::shared_ptr<const scene::PlanetMap> map) {
			const ecs::Entity terrain = scene::TerrainInstanceOf(Store);
			Row.Radius = RADIUS;
			Row.Position = middle;
			if (map != nullptr) {
				Row.Radius = map->About().Radius;
				Row.Map = core::Name("test.planet");
				// Lays its rivers here and now, where workers would and the ground would wait for them.
				(void)scene::PlanetGround::Make(Row, map);
				scene::SetPlanetMap(Store, Row.Map, std::move(map));
				Store.GetMutable<scene::SmoothTerrain>(terrain)->Smooth = true;
			}
			Planet = Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")));
			Store.Set(Planet, Row);
			Store.SetParent(Planet, terrain);
			// Worked out aside in a game, and here before anything asks.
			if (Row.Map.IsValid()) REQUIRE(scene::TerrainSnapshotOf(Store).Round != nullptr);
		}
		PlanetPlace Middle() const {
			return {Row.Position.X, Row.Position.Y, Row.Position.Z};
		}
	};
}

TEST_CASE("The waves of a round sea have no seam", "[water][planets]") {
	scene::WaterWaves settings;
	settings.Height = 1.6f;
	settings.Length = 60.0f;
	settings.Count = 14;
	WaveConditions conditions;
	conditions.Depth = 200.0f;
	conditions.Seconds = 12'345.6;
	const WaveSet waves = MakeWaves(settings, conditions);
	std::mt19937 random(11);
	const auto part = [&] { return double(random()) / double(std::mt19937::max()) * 2.0 - 1.0; };
	for (const double radius : {500.0, 60'000.0, 1'000'000.0, 6'371'000.0}) {
		INFO("a ball of " << radius << " m");
		double worst = 0.0, energy = 0.0;
		constexpr int PLACES = 3'000;
		for (int index = 0; index < PLACES; ++index) {
			PlanetPlace up = Unit({part(), part(), part()});
			// The poles, places where a wave begins, and where the turn of the frame has its own edge.
			if (index % 5 == 0) {
				const Wave &wave = waves.Waves[size_t(index / 5 % waves.Count)];
				const double off = part() * 200.0 / radius;
				const double rise = RoundWaveRise(index / 5 % waves.Count),
							 flat = std::sqrt(1.0 - rise * rise);
				up = Unit({wave.DirectionX * flat, rise + off, wave.DirectionZ * flat});
			} else if (index % 5 == 1) {
				up = Unit({part() * 3.0 / radius, index % 2 == 0 ? 1.0 : -1.0, part() * 3.0 / radius});
			}
			const CFrame frame = LevelFrame({}, up);
			const WaveSet here = RoundWavesAt(waves, radius, up, frame);
			for (int32_t wave = 0; wave < here.Count; ++wave)
				energy +=
					0.5 * double(here.Waves[size_t(wave)].Amplitude) * here.Waves[size_t(wave)].Amplitude;
			// The same water from a frame some metres on. What the ball falls over them counts for nothing
			// on a large one.
			const float x = float(part() * 3.0), z = float(part() * 3.0);
			const Vector3 to = frame.VectorToWorldSpace({x, 0.0f, z});
			const PlanetPlace beside =
				Unit({up[0] + to.X / radius, up[1] + to.Y / radius, up[2] + to.Z / radius});
			const WaveSet there = RoundWavesAt(waves, radius, beside, LevelFrame({}, beside));
			const double one = EvaluateWaves(here, x, z).Offset.Y,
						 two = EvaluateWaves(there, 0.0f, 0.0f).Offset.Y;
			worst = std::max(worst, std::abs(one - two));
		}
		// Of the height of the waves, 0.05 is where a seam would count as one.
		CHECK(worst < 0.05 * double(settings.Height));
		// And they are as high as asked for but where one of them begins.
		const double height = 4.0 * std::sqrt(energy / PLACES);
		CHECK(height > 0.8 * double(settings.Height));
		CHECK(height < 1.001 * double(settings.Height));
	}
	// On the equator they do not all run one way, which would be a sea of furrows.
	for (const PlanetPlace &side : {PlanetPlace{0, 0, 1}, {1, 0, 0}, {-0.7, 0, 0.7}, {0.5, 0.6, -0.6}}) {
		const PlanetPlace up = Unit(side);
		const WaveSet here = RoundWavesAt(waves, 1.0e6, up, LevelFrame({}, up));
		double xx = 0.0, xz = 0.0, zz = 0.0;
		for (int32_t index = 0; index < here.Count; ++index) {
			const Wave &wave = here.Waves[size_t(index)];
			const double energy = double(wave.Amplitude) * wave.Amplitude;
			xx += energy * wave.DirectionX * wave.DirectionX;
			xz += energy * wave.DirectionX * wave.DirectionZ;
			zz += energy * wave.DirectionZ * wave.DirectionZ;
		}
		// The share of the waves that run across the way most of them do.
		const double apart = std::sqrt((xx - zz) * (xx - zz) + 4.0 * xz * xz);
		CHECK((xx + zz - apart) / (2.0 * (xx + zz)) > 0.1);
	}
	// On top of the ball they are those of a flat sea.
	const PlanetPlace top{0.0, 1.0, 0.0};
	const WaveSet flat = RoundWavesAt(waves, 1.0e6, top, LevelFrame({}, top));
	for (int32_t index = 0; index < waves.Count; ++index) {
		CHECK(
			flat.Waves[size_t(index)].Phase == Catch::Approx(waves.Waves[size_t(index)].Phase).margin(1e-5)
		);
		CHECK(flat.Waves[size_t(index)].DirectionX == Catch::Approx(waves.Waves[size_t(index)].DirectionX));
	}
}

TEST_CASE("The sea and the lakes of a map stand where it says, on every side", "[water][planets]") {
	SeaWorld world({0.0f, -RADIUS, 0.0f}, LakeMap());
	const WaterField &field = CurrentWater(world.Store);
	REQUIRE(field.Round != nullptr);
	CHECK(field.Bodies.empty());
	const PlanetPlace middle = world.Middle();
	const RoundWater::Ball &ball = field.Round->Balls.front();
	REQUIRE(ball.Land != nullptr);

	// The sea is at its level all round, and has the depth of the ground under it.
	for (const PlanetPlace &way :
		 {PlanetPlace{0, 1, 0}, PlanetPlace{0, -0.2, -1}, PlanetPlace{1, 0, 0}, PlanetPlace{-1, 0.4, 0}}) {
		const PlanetPlace up = Unit(way);
		const auto sample = field.At(At(middle, up, double(RADIUS) - 5.0));
		REQUIRE(sample);
		CHECK(std::abs(sample->RestHeight) < 0.02f);
		CHECK(sample->Depth == Catch::Approx(-ball.Land->HeightAt(up)).margin(0.05));
		CHECK(
			double(sample->Up.X) * up[0] + double(sample->Up.Y) * up[1] + double(sample->Up.Z) * up[2] >
			0.999999
		);
		CHECK(sample->Normal.Dot(sample->Up) > 0.8f);
		CHECK(sample->Body == world.Planet);
	}
	// From the lake outward: its water is level up to its rim, and past that there is dry land until
	// the sea.
	const PlanetPlace aside = Unit({LAKE[1], -LAKE[0], 0.0});
	int wet = 0, dry = 0, sea = 0;
	double rim = 0.0;
	for (double away = 0.0; away < 20'000.0; away += 25.0) {
		const double angle = away / double(RADIUS);
		PlanetPlace up;
		for (size_t axis = 0; axis < 3; ++axis)
			up[axis] = LAKE[axis] * std::cos(angle) + aside[axis] * std::sin(angle);
		const double ground = ball.Land->HeightAt(up);
		const auto sample = field.At(At(middle, up, double(RADIUS) + ground + 1.0));
		if (!sample) {
			++dry;
			continue;
		}
		if (dry == 0) {
			++wet;
			rim = away;
			CHECK(std::abs(double(sample->RestHeight) - LAKE_LEVEL) < 0.05);
			CHECK(double(sample->RestHeight) > ground);
		} else {
			++sea;
			CHECK(std::abs(sample->RestHeight) < 0.02f);
		}
	}
	INFO("the lake is wet for " << rim << " m");
	CHECK(wet > 40);
	CHECK(dry > 20);
	CHECK(sea > 20);

	// What draws lakes finds the same one, and the mask of it says of every place what the water does.
	const std::vector<RoundLake> lakes = LakesOf(*ball.Land->Map());
	REQUIRE(lakes.size() == 1);
	const RoundLake &lake = lakes.front();
	CHECK(lake.Level == Catch::Approx(LAKE_LEVEL).margin(0.05));
	CHECK(Dot(lake.Middle, LAKE) > std::cos(400.0 / double(RADIUS)));
	CHECK(std::asin(lake.Reach) * double(RADIUS) > rim);
	const uint32_t side = LakeMaskSide(lake, *ball.Land->Map());
	std::vector<uint8_t> mask(size_t(side) * side);
	// In two goes, as workers may paint it.
	const size_t half = size_t(side / 2) * side;
	PaintLakeMask(*ball.Land, lake, side, 0, std::span(mask).first(half));
	PaintLakeMask(*ball.Land, lake, side, side / 2, std::span(mask).subspan(half));
	const LakeAxes axes = AxesOf(lake);
	double worst = 0.0;
	for (uint32_t row = 0; row < side; ++row)
		for (uint32_t column = 0; column < side; ++column) {
			const double x = (2.0 * (column + 0.5) / side - 1.0) * lake.Reach,
						 z = (2.0 * (row + 0.5) / side - 1.0) * lake.Reach,
						 y = std::sqrt(1.0 - x * x - z * z);
			PlanetPlace up;
			for (size_t axis = 0; axis < 3; ++axis)
				up[axis] = lake.Middle[axis] * y + axes.X[axis] * x + axes.Z[axis] * z;
			const uint8_t painted = mask[size_t(row) * side + column];
			worst = std::max(worst, std::abs(painted / 255.0 - double(ball.Land->LakeAt(up).Share)));
			// None of it is cut off at the edge of the picture.
			if (row == 0 || column == 0 || row + 1 == side || column + 1 == side) CHECK(painted == 0);
		}
	CHECK(worst < 0.01);

	// A body of water of a game says how it looks and how high it stands. One under a planet is
	// before one that is not, and neither is an endless flat sea.
	const ecs::Entity any = world.Store.CreateInstance(scene::WaterBodyClass(), "Seas");
	world.Store.GetMutable<scene::WaterBody>(any)->Shape = scene::WaterShape::Ocean;
	world.Store.SetParent(any, world.Workspace);
	CHECK(CompileWater(world.Store, 0.0).Round->Dresses.front().Body == any);
	const ecs::Entity own = world.Store.CreateInstance(scene::WaterBodyClass(), "Sea");
	auto *said = world.Store.GetMutable<scene::WaterBody>(own);
	said->Shape = scene::WaterShape::Ocean;
	said->Level = 12.0f;
	world.Store.SetParent(own, world.Planet);
	const WaterField later = CompileWater(world.Store, 0.0);
	CHECK(later.Bodies.empty());
	const auto risen = later.At(At(middle, {1.0, 0.0, 0.0}, double(RADIUS)));
	REQUIRE(risen);
	CHECK(risen->Body == own);
	CHECK(std::abs(risen->RestHeight - 12.0f) < 0.02f);

	// A sea that rises over a lake takes it in.
	const Vector3 inLake = At(middle, LAKE, double(RADIUS) + 380.0);
	CHECK(CompileWater(world.Store, 0.0).At(inLake)->RestHeight == Catch::Approx(LAKE_LEVEL).margin(0.05));
	world.Store.GetMutable<scene::WaterBody>(own)->Level = 450.0f;
	CHECK(CompileWater(world.Store, 0.0).At(inLake)->RestHeight == Catch::Approx(450.0).margin(0.05));

	// Without a sea its bed is dry, and the lake stays.
	world.Store.GetMutable<scene::TerrainPlanet>(world.Planet)->HasSea = false;
	(void)scene::TerrainSnapshotOf(world.Store);
	const WaterField bare = CompileWater(world.Store, 0.0);
	CHECK_FALSE(bare.At(At(middle, {1.0, 0.0, 0.0}, double(RADIUS))));
	CHECK(bare.At(At(middle, LAKE, double(RADIUS) + LAKE_LEVEL)));
}

TEST_CASE("A boat floats level on every side of a planet", "[water][planets]") {
	// The world's zero stays close to the boat, as it does in a game, so the planet is moved.
	for (const PlanetPlace &way :
		 {PlanetPlace{0, 1, 0},
		  PlanetPlace{0, -1, 0},
		  PlanetPlace{1, 0, 0},
		  PlanetPlace{0, 0, -1},
		  PlanetPlace{-0.5, -0.6, 0.4}}) {
		const PlanetPlace up = Unit(way);
		INFO("at " << up[0] << ", " << up[1] << ", " << up[2]);
		SeaWorld world(At({}, up, -double(RADIUS)), nullptr);
		scene::WaterWaves calm;
		calm.Model = scene::WaterWaveModel::Calm;
		const ecs::Entity sea = world.Store.CreateInstance(scene::WaterBodyClass(), "Sea");
		world.Store.GetMutable<scene::WaterBody>(sea)->Shape = scene::WaterShape::Ocean;
		world.Store.Set(sea, calm);
		world.Store.SetParent(sea, world.Planet);

		// A wide hull of two parts, let go askew over the water, and a stone.
		const CFrame level = LevelFrame({}, up);
		const Vector3 over = level.UpVector();
		const ecs::Entity hull = world.Box({}, {1.5f, 0.4f, 3.0f}, 350.0f);
		const ecs::Entity cabin = world.Box({}, {1.0f, 0.4f, 1.0f}, 200.0f);
		const ecs::Entity stone = world.Box({}, {0.3f, 0.3f, 0.3f}, 2'600.0f);
		const CFrame lean = level * CFrame(Vector3{0.0f, 0.6f, 0.0f}) * CFrame::Angles(0.15f, 0.4f, -0.1f);
		world.Store.Set(hull, scene::Transform{lean});
		world.Store.Set(cabin, scene::Transform{lean * CFrame(Vector3{0.0f, 0.8f, 0.0f})});
		world.Store.Set(stone, scene::Transform{level * CFrame(Vector3{8.0f, 0.5f, 0.0f})});
		world.Weld(hull, cabin);
		world.Run(12.0f);

		const CFrame rests = world.Store.Get<scene::Transform>(hull)->Frame;
		const float tilt = std::acos(std::clamp(rests.UpVector().Dot(over), -1.0f, 1.0f));
		CHECK(tilt * 180.0f / std::numbers::pi_v<float> < 1.0f);
		// It has sunk in as far as its weight asks for: its middle stands under the line.
		const float high = rests.Position.Dot(over);
		CHECK(high < 0.25f);
		CHECK(high > -0.2f);
		// It has not slid away along the ground of a ball.
		CHECK((rests.Position - over * high).Magnitude() < 2.0f);
		CHECK(world.At(stone).Dot(over) < -10.0f);
		const WetBody *wet = WetBodyOf(world.Store, hull);
		REQUIRE(wet != nullptr);
		CHECK(std::abs(wet->SurfaceY) < 0.02f);
		CHECK(wet->Body == sea);
	}
}

TEST_CASE("Waves lift a boat the same at both poles", "[water][planets]") {
	for (const double side : {1.0, -1.0}) {
		const PlanetPlace up{0.0, side, 0.0};
		SeaWorld world(At({}, up, -double(RADIUS)), nullptr);
		const ecs::Entity float_ = world.Box({}, {0.5f, 0.25f, 0.5f}, 400.0f);
		float worst = 0.0f, highest = -10.0f, lowest = 10.0f;
		world.Run(3.0f);
		for (int step = 0; step < 60 * 8; ++step) {
			world.Run(water::testing::TICK);
			const Vector3 at = world.At(float_);
			const auto sample = CurrentWater(world.Store).At(at);
			REQUIRE(sample);
			const float high = at.Y * float(side),
						surface = sample->Height -
								  float(scene::LocalPlanetsOf(world.Store).AltitudeAt({at.X, at.Y, at.Z})) +
								  high;
			worst = std::max(worst, std::abs(high - surface));
			highest = std::max(highest, high), lowest = std::min(lowest, high);
		}
		INFO("side " << side << " rose " << highest - lowest << " m, off " << worst);
		CHECK(highest - lowest > 0.2f);
		CHECK(worst < 0.4f);
	}
}

TEST_CASE("Rivers of a map run in their beds and carry a boat to the next one", "[water][planets][rivers]") {
	scene::TerrainPlanet recipe;
	recipe.Seed = 7, recipe.Radius = 400'000.0f, recipe.Age = 60.0f, recipe.Plates = 12;
	scene::PlanetBakeOptions options;
	options.Side = 128, options.Samples = 4'000;
	const std::shared_ptr<const scene::PlanetMap> map = scene::BakePlanet(recipe, options);
	const double radius = double(recipe.Radius);
	SeaWorld world({0.0f, 0.0f, 0.0f}, map);
	const WaterField field = CompileWater(world.Store, 0.0);
	const RoundWater &round = *field.Round;
	const RoundWater::Ball &ball = round.Balls.front();
	REQUIRE(ball.Land != nullptr);
	const scene::PlanetRivers *const rivers = ball.Land->AllRivers();
	REQUIRE(rivers != nullptr);

	// The middle of every seventh river, and from there out over the bank. Floats this far from the
	// world's zero are 3 cm apart.
	size_t wet = 0, wrong = 0, against = 0, floods = 0, dry = 0, unreached = 0;
	uint32_t largest = 0;
	for (uint32_t node = 0; node < rivers->Nodes().size(); ++node) {
		if (rivers->Nodes()[node].Next == scene::PlanetRivers::NOWHERE) continue;
		const auto course = rivers->PointsFrom(node);
		if (rivers->Nodes()[node].Width > rivers->Nodes()[largest].Width &&
			course.front().Level > course.back().Level + 1.0 &&
			course.back().Level > double(recipe.SeaLevel) + 1.0)
			largest = node;
		if (node % 7 != 0) continue;
		const scene::PlanetRivers::Point &here = course[8], &next = course[9];
		const Vector3 place = At({}, here.Way, radius + here.Level - 0.1);
		const auto sample = round.At(place);
		scene::PlanetRiver river;
		if (!ball.Land->RiverAt(here.Way, 0.0, river)) continue;
		++wet;
		unreached += round.Reaches(place, 0.5f) ? 0 : 1;
		if (!sample || std::abs(double(sample->RestHeight) - here.Level) > 0.3 || sample->Depth <= 0.0f) {
			// A lake or the sea may stand over it.
			if (!sample || double(sample->RestHeight) < here.Level) ++wrong;
			continue;
		}
		const Vector3 down = At({}, next.Way, radius) - At({}, here.Way, radius);
		// Where it is as low as the sea or in a lake, the waves of that run over it.
		const bool calm =
			here.Level > double(recipe.SeaLevel) + 0.01 && ball.Land->LakeAt(here.Way).Share <= 0.0f;
		if (calm && sample->Velocity.Dot(down) <= 0.0f) ++against;
		// Past the bank there is ground, or other water that is no higher than its own rim.
		const PlanetPlace &up = here.Way, along = river.Along;
		const PlanetPlace aside{
			up[1] * along[2] - up[2] * along[1],
			up[2] * along[0] - up[0] * along[2],
			up[0] * along[1] - up[1] * along[0]
		};
		const double out = (river.Half * 1.2 + 3.0) / radius;
		const PlanetPlace bank =
			Unit({up[0] + aside[0] * out, up[1] + aside[1] * out, up[2] + aside[2] * out});
		scene::PlanetRiver other;
		if (ball.Land->RiverAt(bank, 0.0, other) || ball.Land->LakeAt(bank).Share > 0.0f) continue;
		++dry;
		const double ground = ball.Land->HeightAt(bank);
		if (ground < double(recipe.SeaLevel)) continue;
		floods += round.At(At({}, bank, radius + ground + 1.0)).has_value() ? 1 : 0;
	}
	INFO(wet << " rivers, " << dry << " banks");
	CHECK(wet > 300);
	CHECK(dry > 100);
	CHECK(wrong == 0);
	CHECK(against == 0);
	CHECK(floods == 0);
	CHECK(unreached == 0);

	// A boat on the widest one goes where it runs, and stays on its water, which falls on the way.
	const scene::PlanetRivers::Point start = rivers->PointsFrom(largest)[8];
	SeaWorld near(At({}, start.Way, -(radius + start.Level)), map);
	const ecs::Entity hull = near.Box({}, {1.0f, 0.4f, 1.0f}, 350.0f);
	near.Store.Set(hull, scene::Transform{LevelFrame({}, start.Way)});
	near.Run(20.0f);
	const auto under = CurrentWater(near.Store).At(near.At(hull));
	scene::PlanetRiver river;
	REQUIRE(ball.Land->RiverAt(start.Way, 0.0, river));
	const Vector3 went = near.At(hull);
	const double carried = went.X * river.Along[0] + went.Y * river.Along[1] + went.Z * river.Along[2];
	INFO(
		"carried " << carried << " m in water of " << river.Speed << " m/s, " << 2.0 * river.Half << " m wide"
	);
	CHECK(carried > 0.5 * river.Speed * 20.0);
	CHECK(carried < 1.2 * river.Speed * 20.0);
	REQUIRE(under);
	const double high = scene::LocalPlanetsOf(near.Store).AltitudeAt({went.X, went.Y, went.Z});
	CHECK(std::abs(high - double(under->Height)) < 0.4);
}

TEST_CASE("Water is where it was when the world's zero moves within a tick", "[water][planets]") {
	SeaWorld world({0.0f, 0.0f, 0.0f}, nullptr);
	const double step = world::WorldOriginOf(world.Store).Step;
	const int64_t steps = std::llround(double(RADIUS) / step);
	const PlanetPlace east{1, 0, 0}, down{0, -1, 0};
	const ecs::Entity boat = world.Box(At({}, down, double(RADIUS)), {1.0f, 0.5f, 1.0f}, 300.0f);
	// Flat water beside the planet, whose surface is told by its Y.
	const ecs::Entity lake = world.Lake();
	world.Store.Set(lake, scene::Transform{CFrame{Vector3{0.0f, RADIUS * 2.0f, 0.0f}}});
	const ecs::Entity raft = world.Box({0.0f, RADIUS * 2.0f, 0.0f}, {1.0f, 0.5f, 1.0f}, 300.0f);
	world.Run(water::testing::TICK);
	// Asked before, so that there is an answer to keep.
	REQUIRE(CurrentWater(world.Store).At(At({}, east, double(RADIUS) - 5.0)));
	REQUIRE(WetBodyOf(world.Store, boat) != nullptr);
	REQUIRE(WetBodyOf(world.Store, raft) != nullptr);
	const float boatSurface = WetBodyOf(world.Store, boat)->SurfaceY;
	const float raftSurface = WetBodyOf(world.Store, raft)->SurfaceY;
	const Vector3 crossed = WetBodyOf(world.Store, raft)->Position;

	REQUIRE(world::ShiftWorldOrigin(world.Store, {steps, -steps, 0}));
	const float moved = float(double(steps) * step);
	const Vector3 place = At({}, east, double(RADIUS) - 5.0) + Vector3{-moved, moved, 0.0f};
	const auto after = CurrentWater(world.Store).At(place);
	REQUIRE(after);
	CHECK(std::abs(after->RestHeight) < 0.1f);
	// The old numbers of the place are at a pole.
	CHECK(after->Up.X > 0.999f);
	// Of the planet the height over its zero, of flat water the Y.
	CHECK(WetBodyOf(world.Store, boat)->SurfaceY == boatSurface);
	CHECK(WetBodyOf(world.Store, raft)->SurfaceY == raftSurface + moved);
	CHECK(WetBodyOf(world.Store, raft)->Position == crossed + Vector3{-moved, moved, 0.0f});
}

TEST_CASE("The water of a planet is there from the moment its land is", "[water][planets]") {
	SeaWorld world({0.0f, 0.0f, 0.0f}, nullptr);
	world.Store.GetMutable<scene::SmoothTerrain>(scene::TerrainInstanceOf(world.Store))->Smooth = true;
	const auto map = LakeMap();
	world.Row.Radius = map->About().Radius;
	world.Row.Map = core::Name("test.late.planet");
	world.Store.Set(world.Planet, world.Row);
	const Vector3 above = At(world.Middle(), Unit({0.3, 0.8, -0.52}), double(RADIUS) + 100.0);
	CHECK_FALSE(CurrentWater(world.Store).At(above));
	const uint64_t tick = world.Store.Time().Tick;
	(void)scene::PlanetGround::Make(world.Row, map);
	scene::SetPlanetMap(world.Store, world.Row.Map, map);
	REQUIRE(scene::PlanetLandOf(world.Store, world.Row).State == scene::PlanetLandState::Known);
	// In the same tick, for which the water has been asked before.
	REQUIRE(world.Store.Time().Tick == tick);
	CHECK(CurrentWater(world.Store).At(above));
	CHECK(CurrentWater(world.Store).Round->Awaited.empty());
}

TEST_CASE("A planet whose rivers are laid at any moment never costs another its land", "[water][planets]") {
	scene::TerrainPlanet recipe;
	recipe.Seed = 7, recipe.Radius = 300'000.0f, recipe.Age = 60.0f, recipe.Plates = 12;
	scene::PlanetBakeOptions options;
	options.Side = 64, options.Samples = 2'000;
	const std::shared_ptr<const scene::PlanetMap> map = scene::BakePlanet(recipe, options);
	parallel::Jobs::Start(2);
	size_t landless = 0, waited = 0, whole = 0;
	for (int round = 0; round < 40; ++round) {
		SeaWorld world({0.0f, 0.0f, 0.0f}, LakeMap());
		// Beside it others of sizes nobody has asked for yet, so workers lay their rivers meanwhile.
		constexpr size_t OTHERS = 3;
		for (size_t other = 0; other < OTHERS; ++other) {
			scene::TerrainPlanet row = recipe;
			row.Radius = 300'000.0f + float(round * 10 + int(other));
			row.Position = {2'000'000.0f * float(other + 1), 0.0f, 0.0f};
			row.Map = core::Name("test.other.planet");
			const ecs::Entity planet =
				world.Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")));
			world.Store.Set(planet, row);
			world.Store.SetParent(planet, scene::TerrainInstanceOf(world.Store));
		}
		scene::SetPlanetMap(world.Store, core::Name("test.other.planet"), map);
		for (int tick = 0; tick < 200'000; ++tick) {
			const std::shared_ptr<const RoundWater> water = CompileRoundWater(world.Store, 0.0);
			REQUIRE(water != nullptr);
			for (const RoundWater::Ball &ball : water->Balls)
				landless += ball.Land == nullptr || ball.Land->Map() == nullptr ? 1 : 0;
			if (water->Balls.size() == OTHERS + 1) {
				++whole;
				break;
			}
			++waited;
		}
	}
	parallel::Jobs::Stop();
	INFO(waited << " looks while rivers were on their way");
	CHECK(waited > 40);
	CHECK(whole == 40);
	CHECK(landless == 0);
}
