// Where water throws spray: at the feet of falls that bring enough water down, and at steep
// rock, once for each wave that runs into it. Water that does neither costs nothing.

#include "WaterWorld.hpp"

#include <engine/scene/terrain/RiverNetwork.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/RiverChannels.hpp>
#include <engine/water/ShoreSurface.hpp>
#include <engine/water/Spray.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.water.spray")
TEST_DEPENDS("engine.water.waterfield")
TEST_DEPENDS("engine.water.shore-surface")

namespace {
	using namespace engine;
	using core::Vector3;
	using water::testing::WaterWorld;

	constexpr float FRAME = 1.0f / 60.0f;

	// An eye at `place` that sees half of all there is, the half toward `at`.
	water::SprayEye Looking(const Vector3 &place, const Vector3 &at) {
		return {place, (at - place).Unit(), 0.0f};
	}

	water::CompiledWater RiverOf(
		ecs::Entity body,
		std::span<const water::ChannelPoint> points,
		std::span<const water::RiverStretch> runs
	) {
		water::CompiledWater river;
		river.Body = body;
		river.Settings.Shape = scene::WaterShape::River;
		river.Rivers = std::make_shared<const water::RiverChannels>(points, runs, 0.0f);
		return river;
	}

	// A river along X that falls `height` metres at X zero.
	std::vector<water::ChannelPoint> Falling(float height, scene::WaterPoint shape, float z = 0.0f) {
		return {
			{{-40.0f, height + 0.1f, z}, shape},
			{{0.0f, height, z}, shape},
			{{0.4f + height * 0.1f, 0.0f, z}, shape},
			{{60.0f, -0.1f, z}, shape}
		};
	}

	constexpr int32_t CELLS = 180;
	constexpr float DEPTH = 14.0f, LENGTH = 30.0f, HALF = 90.0f, RADIUS = 30.0f;

	// An island with a cliff on its -Z side and a gentle beach round the rest.
	std::shared_ptr<const water::ShoreMap> Island(float cliff) {
		water::ShoreGround ground{CELLS, CELLS, 1.0f, DEPTH, {}};
		for (int32_t row = 0; row < CELLS; row++)
			for (int32_t column = 0; column < CELLS; column++) {
				const float x = static_cast<float>(column) + 0.5f - HALF,
							z = static_cast<float>(row) + 0.5f - HALF;
				const float away = std::hypot(x, z), inland = RADIUS - away;
				const float beach = inland > 0.0f ? inland / 11.0f : inland / 9.0f;
				const float steep = inland > 0.0f ? 8.0f : std::max(-9.0f, inland * 3.0f - 2.0f);
				const float share = cliff * std::clamp((-z / std::max(away, 1.0f) - 0.5f) * 4.0f, 0.0f, 1.0f);
				const float over = std::max(beach + (steep - beach) * share, -DEPTH);
				ground.Steps.push_back(
					static_cast<uint16_t>(std::round((over + DEPTH) / scene::WATER_TILE_STEP))
				);
			}
		water::ShoreBake bake(ground, {LENGTH, 1.2f, DEPTH, 90.0f, 25.0f, 1});
		while (!bake.Step(4096)) {}
		return bake.Map();
	}

	// The sea round it, whose waves run along +Z, straight into the cliff.
	water::CompiledWater SeaAt(ecs::Entity body, std::shared_ptr<const water::ShoreMap> map, double seconds) {
		scene::WaterWaves waves;
		waves.Model = scene::WaterWaveModel::Swell;
		waves.Height = 1.2f;
		waves.Length = LENGTH;
		waves.Direction = 90.0f;
		waves.Spread = 0.0f;
		waves.Count = 1;
		water::WaveConditions now;
		now.Depth = DEPTH;
		now.Seconds = seconds;
		water::CompiledWater sea;
		sea.Body = body;
		sea.Settings.Shape = scene::WaterShape::Ocean;
		sea.Waves = water::MakeWaves(waves, now);
		sea.Shore = {{-HALF, 0.0f, -HALF}, std::move(map), nullptr, 1.0f};
		return sea;
	}
}

TEST_CASE("a fall sprays by the water it brings down, and calm water costs nothing", "[water][spray]") {
	WaterWorld world;
	const ecs::Entity body = world.Lake();
	const water::RiverStretch whole{0, 4};
	const auto wattsOf = [&](float height, scene::WaterPoint shape) {
		const auto points = Falling(height, shape);
		const water::RiverChannels river(points, std::span(&whole, 1), 0.0f);
		REQUIRE(river.RiverFalls().size() == 1);
		return river.RiverFalls()[0].Watts;
	};
	// A step in a creek, then falls of more and more height and water.
	CHECK(water::FallSpray(wattsOf(0.3f, {2.0f, 0.2f, 1.0f})) == 0.0f);
	const float low = water::FallSpray(wattsOf(3.0f, {4.0f, 0.3f, 1.0f})),
				more = water::FallSpray(wattsOf(3.0f, {4.0f, 0.6f, 1.5f})),
				high = water::FallSpray(wattsOf(12.0f, {4.0f, 0.6f, 1.5f}));
	CHECK(low > 0.1f);
	CHECK(more > low);
	CHECK(high > more);
	CHECK(water::FallSpray(1.0e9f) == 1.0f);
	// Into a wider pool it falls as wide as the pool, and as much water sprays less for each
	// metre.
	std::vector<water::ChannelPoint> spreads = Falling(12.0f, {4.0f, 0.6f, 1.5f});
	spreads[2].Shape.Width = 8.0f;
	const water::RiverChannels pool(spreads, std::span(&whole, 1), 0.0f);
	REQUIRE(pool.RiverFalls().size() == 1);
	CHECK(pool.RiverFalls()[0].HalfWidth == 4.0f);
	CHECK(pool.RiverFalls()[0].Watts == Catch::Approx(wattsOf(12.0f, {4.0f, 0.6f, 1.5f}) * 0.5f));

	// A fall with points on its way down is one, and its foot is where it ends. The second
	// river of the two runs level.
	std::vector<water::ChannelPoint> points = Falling(10.0f, {6.0f, 0.6f, 2.0f});
	points.insert(points.begin() + 2, {{1.0f, 5.0f, 0.0f}, {5.0f, 0.6f, 2.0f}});
	for (const float x : {-40.0f, 60.0f})
		points.push_back({{x, 2.0f, 30.0f}, {8.0f, 2.0f, 0.3f}});
	const std::array<water::RiverStretch, 2> both{{{0, 5}, {5, 2}}};
	water::WaterField field;
	field.Bodies.push_back(RiverOf(body, points, both));
	field.Bodies[0].RiversZero = {1000.0f, 50.0f, 0.0f};
	REQUIRE(field.Bodies[0].Rivers->RiverFalls().size() == 1);
	const water::RiverFall &fall = field.Bodies[0].Rivers->RiverFalls()[0];
	CHECK(fall.Piece < field.Bodies[0].Rivers->Pieces().size());
	CHECK(field.Bodies[0].Rivers->Pieces()[fall.Piece].Bounds.Contains(fall.Foot));

	water::SprayCollector spray;
	const water::SprayEye near = Looking({1030.0f, 55.0f, 0.0f}, {1000.0f, 55.0f, 0.0f});
	float shown = 0.0f;
	for (int step = 0; step < 40; step++) {
		spray.Step(world.Store, field, std::span(&near, 1), FRAME);
		REQUIRE(spray.Sources().size() == 1);
		const water::SpraySource &source = spray.Sources()[0];
		// It comes in slowly.
		CHECK(source.Shown <= shown + FRAME / 0.5f + 1.0e-4f);
		shown = source.Shown;
	}
	CHECK(shown == 1.0f);
	const water::SpraySource source = spray.Sources()[0];
	CHECK(source.Kind == water::SprayKind::Fall);
	CHECK(source.Place.FuzzyEq({1001.4f, 50.0f, 0.0f}, 1.0e-3f));
	CHECK(source.Out.X > 0.99f);
	CHECK(source.HalfWidth == 3.0f);
	CHECK_THAT(source.Height, Catch::Matchers::WithinAbs(10.0f, 1.0e-4f));
	CHECK(source.Strength == water::FallSpray(fall.Watts));

	// Behind the back it fades out, and from far off there is nothing to look at.
	const water::SprayEye away = Looking({1030.0f, 55.0f, 0.0f}, {1060.0f, 55.0f, 0.0f});
	for (int step = 0; step < 40; step++)
		spray.Step(world.Store, field, std::span(&away, 1), FRAME);
	CHECK(spray.Sources().empty());
	const water::SprayEye far = Looking({3000.0f, 55.0f, 0.0f}, {1000.0f, 55.0f, 0.0f});
	spray.Step(world.Store, field, std::span(&far, 1), FRAME);
	CHECK(spray.Asked() == 0);

	// The water of a stream of the ground ends where the ground paints it, and so does this:
	// for a fall six metres wide not in sight's reach, for one half a metre wide near by.
	const float perMetre = scene::RiverSwitchMetres(scene::SmoothTerrainSettings(world.Store).Detail);
	const water::CompiledWater wide = field.Bodies[0];
	field.Bodies[0].OfGround = true;
	const auto strengthAt = [&](float away) {
		const water::SprayEye eye = Looking({1000.0f + away, 55.0f, 0.0f}, {1000.0f, 55.0f, 0.0f});
		water::SprayCollector fresh;
		fresh.Step(world.Store, field, std::span(&eye, 1), FRAME);
		return fresh.Sources().empty() ? 0.0f : fresh.Sources()[0].Strength;
	};
	CHECK(strengthAt(30.0f) == water::FallSpray(fall.Watts));
	const water::RiverStretch brook{0, 4};
	field.Bodies[0] = RiverOf(body, Falling(10.0f, {0.5f, 0.6f, 2.0f}), std::span(&brook, 1));
	field.Bodies[0].RiversZero = {1000.0f, 50.0f, 0.0f};
	REQUIRE(perMetre * 0.5f < 150.0f);
	CHECK(strengthAt(perMetre * 0.6f) > 0.0f);
	field.Bodies[0].OfGround = true;
	CHECK(strengthAt(perMetre * 0.25f) > 0.0f);
	CHECK(strengthAt(perMetre * 0.6f) == 0.0f);
	field.Bodies[0] = wide;

	// Without `Spray` the fall is as good as not there.
	world.Store.GetMutable<scene::WaterAppearance>(body)->Spray = 0.0f;
	spray.Step(world.Store, field, std::span(&near, 1), FRAME);
	CHECK(spray.Sources().empty());
	CHECK(spray.Asked() == 0);
	world.Store.GetMutable<scene::WaterAppearance>(body)->Spray = 1.0f;

	// A pond, a slow river and an open sea, all with `Spray` as it comes.
	water::WaterField calm;
	calm.Bodies.emplace_back().Body = body;
	calm.Bodies.push_back(RiverOf(body, std::span(points).last(2), std::span(&both[0], 1).first(0)));
	const water::RiverStretch level{0, 2};
	calm.Bodies[1] = RiverOf(body, std::span(points).last(2), std::span(&level, 1));
	calm.Bodies.emplace_back().Settings.Shape = scene::WaterShape::Ocean;
	const water::SprayEye over = Looking({0.0f, 4.0f, 20.0f}, {0.0f, 2.0f, 30.0f});
	water::SprayCollector none;
	for (int step = 0; step < 10; step++)
		none.Step(world.Store, calm, std::span(&over, 1), FRAME);
	CHECK(none.Sources().empty());
	CHECK(none.Asked() == 0);
}

TEST_CASE("a wave strikes a cliff once and never a beach", "[water][spray]") {
	WaterWorld world;
	const ecs::Entity body = world.Lake();
	const auto map = Island(1.0f);
	std::vector<water::StrikePoint> points, pieces;
	water::FindStrikePoints(*map, 0, water::StrikeRows(*map), points);
	for (int32_t row = 0; row < water::StrikeRows(*map); row += 7)
		water::FindStrikePoints(*map, row, 7, pieces);
	// One for each three metres of the cliff, which faces -Z, and none on the beach.
	CHECK(points.size() > 10);
	CHECK(points.size() < 30);
	REQUIRE(pieces.size() == points.size());
	for (size_t index = 0; index < points.size(); index++) {
		const water::StrikePoint &point = points[index];
		CHECK(pieces[index].X == point.X);
		CHECK(pieces[index].OutZ == point.OutZ);
		CHECK(point.Z - HALF < 0.0f);
		CHECK(std::fabs(std::hypot(point.X - HALF, point.Z - HALF) - RADIUS) < 1.5f);
		CHECK(point.OutZ < 0.0f);
	}
	std::vector<water::StrikePoint> beach;
	const auto sand = Island(0.0f);
	water::FindStrikePoints(*sand, 0, water::StrikeRows(*sand), beach);
	CHECK(beach.empty());

	// A minute in which every wave runs into the cliff, on two machines.
	const water::SprayEye eye = Looking({0.0f, 12.0f, -60.0f}, {0.0f, 0.0f, -30.0f});
	water::SprayCollector here, there;
	std::map<uint64_t, int> strikes, held;
	// At the ends of the cliff half of each wave has turned to it. The halves meet there, and where
	// they do so against each other the water stands still.
	std::set<uint64_t> between;
	const float period = 6.2831853f / SeaAt(body, map, 0.0).Waves.Waves[0].AngularFrequency;
	const int from = 180, steps = from + static_cast<int>(10.0f * period / FRAME);
	size_t most = 0;
	bool same = true;
	for (int step = 0; step < steps; step++) {
		water::WaterField field;
		field.Bodies.push_back(SeaAt(body, map, static_cast<double>(step) * FRAME));
		here.Step(world.Store, field, std::span(&eye, 1), FRAME);
		there.Step(world.Store, field, std::span(&eye, 1), FRAME);
		most = std::max(most, here.Asked());
		same = same && here.Sources().size() == there.Sources().size();
		for (size_t index = 0; index < here.Sources().size(); index++) {
			const water::SpraySource &source = here.Sources()[index];
			same = same && source.Id == there.Sources()[index].Id &&
				   source.Struck == there.Sources()[index].Struck;
			if (step < from) continue;
			held[source.Id]++;
			const float turned = map->WallAt(source.Place.X + HALF, source.Place.Z + HALF).Share;
			if (turned > 0.3f && turned < 0.6f) between.insert(source.Id);
			strikes[source.Id] += source.Struck > 0.0f ? 1 : 0;
		}
	}
	CHECK(same);
	// Two looks at most at every other face.
	CHECK(most <= 64);
	// Those that had their place all the time.
	int asked = 0, once = 0;
	std::string odd;
	for (const auto &[id, count] : strikes) {
		if (held[id] != steps - from || between.contains(id)) continue;
		asked++;
		once += count == 10;
		if (count != 10) odd += " " + std::to_string(id & 0xffff) + ":" + std::to_string(count);
	}
	INFO(once << " of " << asked << " faces are struck once by each of ten waves, and not" << odd);
	CHECK(asked > 10);
	CHECK(once == asked);

	// While time stands still nothing strikes.
	water::WaterField field;
	field.Bodies.push_back(SeaAt(body, map, 60.0));
	for (int step = 0; step < 4; step++)
		here.Step(world.Store, field, std::span(&eye, 1), 0.0f);
	CHECK(here.Asked() == 0);
	CHECK(std::ranges::none_of(here.Sources(), [](const auto &source) { return source.Struck > 0.0f; }));
}

TEST_CASE("a sea that runs along a cliff strikes a stretch of it together", "[water][spray]") {
	// A cliff along X with deep water on its +Z side, a rock nine metres wide before it, and the
	// sea of a wind that blows along both.
	constexpr int32_t WIDE = 260, LONG = 200;
	constexpr float WALL = 60.0f, ROCK_X = 130.0f, ROCK_Z = 84.0f, ROCK = 4.5f;
	constexpr float MIDDLE_X = 80.0f, REACHES = 30.0f, WIND_LENGTH = 24.0f, DEEP = 20.0f;
	const auto mapOf = [&](bool isCliff) {
		water::ShoreGround ground{WIDE, LONG, 1.0f, DEEP, {}};
		for (int32_t row = 0; row < LONG; row++)
			for (int32_t column = 0; column < WIDE; column++) {
				const float x = static_cast<float>(column) + 0.5f, z = static_cast<float>(row) + 0.5f;
				const float inland = WALL - z, onRock = ROCK - std::hypot(x - ROCK_X, z - ROCK_Z);
				const float over = isCliff ? std::clamp(std::max(inland, onRock) * 4.0f, -DEEP, 8.0f)
										   : std::max(inland / 11.0f, -DEEP);
				ground.Steps.push_back(
					static_cast<uint16_t>(std::round((over + DEEP) / scene::WATER_TILE_STEP))
				);
			}
		water::ShoreBake bake(ground, {WIND_LENGTH, 1.0f, DEEP, 0.0f, 40.0f, 1});
		while (!bake.Step(4096)) {}
		return bake.Map();
	};
	const auto map = mapOf(true), beach = mapOf(false);
	// No long wave is turned at a beach, or far out before a cliff.
	CHECK(std::ranges::all_of(beach->Walls, [](const water::ShoreWall &wall) { return wall.Share == 0.0f; }));
	CHECK(map->WallAt(MIDDLE_X, WALL + 80.0f).Share == 0.0f);
	for (float x = MIDDLE_X - REACHES; x <= MIDDLE_X + REACHES; x += 5.0f) {
		INFO("the wall at " << x);
		const water::ShoreWall at = map->WallAt(x, WALL + 0.5f), off = map->WallAt(x, WALL + 12.0f);
		CHECK(at.Share > 0.9f);
		CHECK(at.Thrown > 0.5f);
		// What comes in and what goes out are one wave where it strikes, and further out they
		// are as far apart as there and back.
		CHECK_THAT(at.Coming - at.Leaving, Catch::Matchers::WithinAbs(0.0f, 2.5f));
		CHECK_THAT(std::fabs(off.Coming - off.Leaving), Catch::Matchers::WithinAbs(24.0f, 4.0f));
	}

	// Of the wind, or a swell so many metres high.
	const auto wavesAt = [&](double seconds, float swell = 0.0f) {
		scene::WaterWaves waves;
		waves.Model = swell > 0.0f ? scene::WaterWaveModel::Swell : scene::WaterWaveModel::WindSea;
		waves.Height = swell;
		waves.WindSpeed = 9.0f;
		waves.Fetch = 45.0f;
		waves.Length = 42.0f;
		waves.Direction = 0.0f;
		waves.Count = 16;
		water::WaveConditions now;
		now.Depth = DEEP;
		now.Seconds = seconds;
		return water::MakeWaves(waves, now);
	};
	// How the water stands at a place, and how fast it rises there.
	const water::ShoreView shore{{0.0f, 0.0f, 0.0f}, map, nullptr, 1.0f};
	const auto waterAt = [&](const water::WaveSet &set, float x, float z) {
		return water::EvaluateShore(shore, set, x, z);
	};
	constexpr float STEP = 1.0f / 20.0f, SECONDS = 60.0f;
	constexpr int STEPS = 60 * 20;
	const auto countsOf = [&](float x, float z) {
		std::vector<float> heights;
		for (int step = 0; step < STEPS; step += 4)
			heights.push_back(waterAt(wavesAt(step * STEP), x, z).Offset.Y);
		return heights;
	};
	// How alike two places move, 1 for the same and 0 for nothing to do with each other.
	const auto alike = [](const std::vector<float> &a, const std::vector<float> &b) {
		double ab = 0.0, aa = 0.0, bb = 0.0, meanA = 0.0, meanB = 0.0;
		for (size_t at = 0; at < a.size(); at++)
			meanA += a[at] / static_cast<double>(a.size()), meanB += b[at] / static_cast<double>(b.size());
		for (size_t at = 0; at < a.size(); at++) {
			ab += (a[at] - meanA) * (b[at] - meanB);
			aa += (a[at] - meanA) * (a[at] - meanA);
			bb += (b[at] - meanB) * (b[at] - meanB);
		}
		return ab / std::sqrt(aa * bb);
	};
	const std::vector<float> middle = countsOf(MIDDLE_X, WALL + 0.5f);
	for (const float along : {-REACHES * 0.5f, -REACHES * 0.25f, REACHES * 0.25f, REACHES * 0.5f}) {
		const double same = alike(middle, countsOf(MIDDLE_X + along, WALL + 0.5f));
		INFO("alike " << same << " at " << along);
		CHECK(same > 0.6);
	}

	// Every splash is thrown as the water rises where it stands, and a stretch is struck within
	// a third of a wave.
	WaterWorld world;
	const ecs::Entity body = world.Lake();
	const auto strikesOf = [&](float swell, int steps) {
		struct Strike {
			float Seconds = 0.0f, X = 0.0f, Z = 0.0f, Rise = 0.0f;
		};
		std::vector<Strike> strikes;
		water::SprayCollector spray;
		const water::SprayEye eye = Looking({MIDDLE_X, 25.0f, WALL + 70.0f}, {MIDDLE_X, 0.0f, WALL});
		water::CompiledWater sea;
		sea.Body = body;
		sea.Settings.Shape = scene::WaterShape::Ocean;
		sea.Shore = shore;
		for (int step = 0; step < steps; step++) {
			sea.Waves = wavesAt(step * STEP, swell);
			water::WaterField field;
			field.Bodies.push_back(sea);
			spray.Step(world.Store, field, std::span(&eye, 1), STEP);
			for (const water::SpraySource &source : spray.Sources())
				if (source.Struck > 0.0f)
					strikes.push_back({step * STEP, source.Place.X, source.Place.Z, source.Rise});
		}
		return strikes;
	};
	const auto strikes = strikesOf(0.0f, STEPS);
	const float period = 6.2831853f / wavesAt(0.0).Waves[0].AngularFrequency;
	std::vector<float> times;
	for (const auto &strike : strikes) {
		if (strike.Z > WALL + 4.0f || std::fabs(strike.X - MIDDLE_X) > REACHES * 0.5f) continue;
		times.push_back(strike.Seconds);
	}
	// The strikes of one wave have a gap to those of the next.
	int waves = times.empty() ? 0 : 1, together = 0;
	float began = times.empty() ? 0.0f : times[0], longest = 0.0f;
	for (size_t at = 1; at < times.size(); at++) {
		if (times[at] - times[at - 1] > period * 0.3f) {
			longest = std::max(longest, times[at - 1] - began);
			together += times[at - 1] - began < period * 0.4f ? 1 : 0;
			waves++;
			began = times[at];
		}
	}
	INFO(
		times.size() << " strikes in " << waves << " waves of " << period << " s, " << together
					 << " together, the longest for " << longest << " s"
	);
	CHECK(waves > SECONDS / period * 0.5f);
	CHECK(waves < SECONDS / period * 1.3f);
	CHECK(together >= (waves - 1) * 8 / 10);
	CHECK(times.size() > static_cast<size_t>(waves) * 5);
	for (const auto &strike : strikes)
		CHECK(strike.Rise > 0.0f);

	// A higher swell throws the water up faster.
	const auto risesIn = [&](float swell) {
		double rises = 0.0;
		const auto thrown = strikesOf(swell, STEPS / 3);
		for (const auto &strike : thrown)
			rises += strike.Rise / static_cast<double>(thrown.size());
		return rises;
	};
	const double rises = risesIn(0.6f), higher = risesIn(1.2f);
	INFO("the water rises at " << rises << " m/s, and in a swell twice as high at " << higher);
	CHECK(higher > rises * 1.4);

	// The rock is struck on the side of the sea, and it is calmer behind.
	const auto swings = [&](float x, float z) {
		double square = 0.0;
		for (const float height : countsOf(x, z))
			square += static_cast<double>(height) * height;
		return std::sqrt(square * 4.0 / STEPS);
	};
	const double front = swings(ROCK_X, ROCK_Z + ROCK + 1.0f), behind = swings(ROCK_X, ROCK_Z - ROCK - 1.0f);
	INFO("before the rock " << front << " m, behind it " << behind);
	CHECK(front > behind * 1.15);
}

TEST_CASE("the nearest sources have the places there are", "[water][spray]") {
	WaterWorld world;
	const ecs::Entity body = world.Lake();
	std::vector<water::ChannelPoint> points;
	std::vector<water::RiverStretch> runs;
	constexpr float APART = 3.0f, LAST = 59.0f * APART;
	for (int fall = 0; fall < 60; fall++) {
		runs.push_back({static_cast<uint32_t>(points.size()), 4});
		for (const water::ChannelPoint &point :
			 Falling(6.0f, {3.0f, 0.5f, 2.0f}, static_cast<float>(fall) * APART))
			points.push_back(point);
	}
	water::WaterField field;
	field.Bodies.push_back(RiverOf(body, points, runs));
	water::SprayCollector spray;
	const auto stand = [&](float z, int steps) {
		const water::SprayEye eye = Looking({30.0f, 4.0f, z}, {0.0f, 4.0f, z});
		std::map<uint64_t, float> before;
		float jump = 0.0f;
		for (int step = 0; step < steps; step++) {
			before.clear();
			for (const water::SpraySource &source : spray.Sources())
				before[source.Id] = source.Shown;
			spray.Step(world.Store, field, std::span(&eye, 1), FRAME);
			REQUIRE(spray.Sources().size() <= water::MAX_SPRAY_SOURCES);
			for (const water::SpraySource &source : spray.Sources()) {
				jump = std::max(jump, std::fabs(source.Shown - before[source.Id]));
				before.erase(source.Id);
			}
			for (const auto &[id, shown] : before)
				jump = std::max(jump, shown);
		}
		// None comes or goes at once.
		CHECK(jump <= FRAME / 0.5f + 1.0e-4f);
		return std::vector(spray.Sources().begin(), spray.Sources().end());
	};
	const auto first = stand(0.0f, 60);
	CHECK(first.size() == water::MAX_SPRAY_SOURCES);
	for (const water::SpraySource &source : first)
		CHECK(source.Place.Z < APART * static_cast<float>(water::MAX_SPRAY_SOURCES + 1));
	const auto last = stand(LAST, 120);
	CHECK(last.size() == water::MAX_SPRAY_SOURCES);
	for (const water::SpraySource &source : last) {
		CHECK(source.Place.Z > LAST - APART * static_cast<float>(water::MAX_SPRAY_SOURCES + 1));
		CHECK(source.Shown == 1.0f);
	}
	// Two eyes at one place see each once.
	const std::array<water::SprayEye, 2> twins{
		Looking({30.0f, 4.0f, LAST}, {0.0f, 4.0f, LAST}), Looking({30.0f, 4.0f, LAST}, {0.0f, 4.0f, LAST})
	};
	spray.Step(world.Store, field, twins, FRAME);
	std::set<uint64_t> ids;
	for (const water::SpraySource &source : spray.Sources())
		ids.insert(source.Id);
	CHECK(ids.size() == spray.Sources().size());
}
