// Where the rivers of a planet come to the sea: neither the height nor the waves nor the current have a
// step there, and a plume goes out as far as there is earth in the river, and never onto land.

#include <engine/scene/planets/PlanetBake.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetRivers.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/RoundMouths.hpp>
#include <engine/water/RoundRivers.hpp>
#include <engine/water/RoundWater.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

TEST_SUITE_ID("engine.water.roundmouths")
TEST_DEPENDS("engine.water.roundrivers")
TEST_DEPENDS("engine.water.roundworld")

using namespace engine;
using namespace engine::water;
using scene::PlanetPlace;
using scene::PlanetRivers;

namespace {
	constexpr double RADIUS = 400'000.0;

	// A planet with rivers, a sea with waves on it, and lakes without.
	RoundWater PlanetSea() {
		scene::TerrainPlanet recipe;
		recipe.Seed = 7, recipe.Radius = float(RADIUS), recipe.Age = 60.0f, recipe.Plates = 12;
		scene::PlanetBakeOptions options;
		options.Side = 128, options.Samples = 4'000;
		RoundWater round;
		RoundWater::Ball &ball = round.Balls.emplace_back();
		ball.Radius = RADIUS, ball.HasSea = true, ball.Highest = 1.0e4;
		ball.Land = scene::PlanetGround::Make(recipe, scene::BakePlanet(recipe, options));
		ball.Mouths = RoundMouths::Of(ball.Land, ball.Radius, ball.HasSea, ball.Sea);
		ball.SeaDress = 0, ball.LakeDress = 1;
		scene::WaterWaves waves;
		waves.Model = scene::WaterWaveModel::WindSea, waves.WindSpeed = 12.0f, waves.Fetch = 20.0f;
		WaveConditions conditions;
		conditions.Depth = 200.0f;
		round.Dresses.resize(2);
		round.Dresses[0].Waves = MakeWaves(waves, conditions);
		return round;
	}

	// Metres from a mouth, over its axes.
	RiverWindow FrameOf(const RiverMouth &mouth) {
		RiverWindow frame;
		frame.Up = mouth.Way, frame.AxisX = mouth.AxisX, frame.AxisZ = mouth.AxisZ, frame.Radius = RADIUS;
		return frame;
	}

	// The water over a place of a ball round the zero of the world.
	struct Told {
		double Surface = 0.0, Depth = 0.0, Waves = 0.0;
		core::Vector3 Flow;
	};
	std::optional<Told> ToldAt(const RoundWater &round, const PlanetPlace &way) {
		const core::Vector3 place{float(way[0] * RADIUS), float(way[1] * RADIUS), float(way[2] * RADIUS)};
		const LevelWater level = round.LevelAt(place);
		if (level.Field.Bodies.empty()) return std::nullopt;
		const CompiledWater &water = level.Field.Bodies.front();
		Told told;
		told.Surface = double(water.SurfaceY) + level.Altitude;
		told.Depth = double(water.Settings.Size.Y);
		for (int32_t index = 0; index < water.Waves.Count; ++index)
			told.Waves += double(water.Waves.Waves[size_t(index)].Amplitude);
		told.Flow = level.Frame.VectorToWorldSpace(water.Settings.Flow);
		return told;
	}
}

TEST_CASE("A swimmer goes from a river into the sea without a step", "[water][planets][rivers]") {
	RoundWater round = PlanetSea();
	const std::shared_ptr<const RoundMouths> mouths = round.Balls.front().Mouths;
	REQUIRE(mouths != nullptr);
	const PlanetRivers &rivers = *round.Balls.front().Land->AllRivers();
	double whole = 0.0;
	for (const Wave &wave : round.Dresses[0].Waves.Waves)
		whole += double(wave.Amplitude);
	REQUIRE(whole > 0.3);

	constexpr double STEP = 1.0;
	struct Most {
		double Height = 0.0, Waves = 0.0, Flow = 0.0;
	};
	// Down the last of a river, through its mouth and out along its plume.
	const auto swim = [&](size_t which) {
		const RiverMouth &mouth = mouths->All()[which];
		const MouthCourse &course = mouths->CourseOf(which);
		const RiverWindow frame = FrameOf(mouth);
		std::vector<std::array<double, 2>> bends;
		const auto points = rivers.PointsFrom(mouth.Node);
		const double at = mouth.Share * PlanetRivers::POINTS;
		for (uint32_t point = 0; double(point) < at; ++point)
			bends.push_back(frame.To(points[point].Way));
		for (size_t point = MouthCourse::CROSSING; point < MouthCourse::POINTS; ++point)
			bends.push_back({course.Points[point].X, course.Points[point].Z});
		Most most;
		std::optional<Told> before;
		for (size_t bend = 0; bend + 1 < bends.size(); ++bend) {
			const auto [x, z] = bends[bend];
			const double wayX = bends[bend + 1][0] - x, wayZ = bends[bend + 1][1] - z;
			const double length = std::hypot(wayX, wayZ);
			// None is so long that it takes in all of a plume.
			for (double along = 0.0; along < std::min(length, 600.0); along += STEP) {
				const double share = along / length;
				const auto here = ToldAt(round, frame.WayAt(x + wayX * share, z + wayZ * share));
				// What falls does so by metres, and the last of it is a quarter over the sea. One swims in
				// more than a film.
				if (here && before && before->Surface < 0.25 && here->Depth > 0.3) {
					most.Height = std::max(most.Height, std::abs(here->Surface - before->Surface));
					most.Waves = std::max(most.Waves, std::abs(here->Waves - before->Waves) / whole);
					// Up on a river its own current may meet that of another.
					if (std::min(here->Surface, before->Surface) <= RIVER_STILL)
						most.Flow = std::max(most.Flow, double((here->Flow - before->Flow).Magnitude()));
				}
				before =
					along + STEP < length && length > 600.0 && along + STEP >= 600.0 ? std::nullopt : here;
			}
		}
		return most;
	};

	size_t swum = 0, stepped = 0, turned = 0;
	Most most;
	for (size_t which = 0; which < mouths->All().size(); which += 9) {
		const RiverMouth &mouth = mouths->All()[which];
		if (!mouth.Sea || mouth.Width < 8.0f) continue;
		++swum;
		round.Balls.front().Mouths = mouths;
		const Most now = swim(which);
		most.Height = std::max(most.Height, now.Height), most.Waves = std::max(most.Waves, now.Waves);
		most.Flow = std::max(most.Flow, now.Flow);
		INFO("mouth " << which << ": " << now.Height << " m, " << now.Waves << ", " << now.Flow << " m/s");
		CHECK(now.Height < 0.25);
		CHECK(now.Waves < 0.1);
		turned += now.Flow > 0.05 + 0.2 * double(mouth.Speed) ? 1 : 0;
		// What it is like where nobody knows of the mouth.
		round.Balls.front().Mouths = nullptr;
		stepped += swim(which).Waves > 0.5 ? 1 : 0;
	}
	INFO(
		swum << " mouths, " << turned << " with a turn in the current, at most " << most.Height << " m, "
			 << most.Waves << ", " << most.Flow << " m/s"
	);
	CHECK(swum > 20);
	CHECK(stepped * 4 >= swum * 3);
	// Two rivers may meet in the water right before the sea.
	CHECK(turned * 20 <= swum);
}

TEST_CASE("Earth goes out from a brown river and not from a clear one", "[water][planets][rivers]") {
	const RoundWater round = PlanetSea();
	const std::shared_ptr<const RoundMouths> mouths = round.Balls.front().Mouths;
	REQUIRE(mouths != nullptr);
	const scene::PlanetGround &land = *round.Balls.front().Land;
	// Who asks again gets the same ones, and a sea two centimetres higher has the same ones too.
	CHECK(RoundMouths::Of(round.Balls.front().Land, RADIUS, true, 0.02) == mouths);

	// Lakes have theirs, where a river comes and where one goes.
	size_t comes = 0, goes = 0;
	for (const RiverMouth &mouth : mouths->All()) {
		if (mouth.Sea) {
			CHECK(mouth.Speed >= 0.0f);
			continue;
		}
		CHECK(std::abs(mouth.Level - land.LakeAt(mouth.Way).Level) < 0.05);
		(mouth.Speed < 0.0f ? goes : comes) += 1;
	}
	INFO(comes << " come to a lake, " << goes << " leave one");
	CHECK(comes > 3);
	CHECK(goes > 3);

	size_t clear = 0, brown = 0, right = 0, left = 0, wrong = 0, ashore = 0, afloat = 0;
	for (size_t which = 0; which < mouths->All().size(); which += 3) {
		const RiverMouth &mouth = mouths->All()[which];
		if (!mouth.Sea) continue;
		const MouthCourse &course = mouths->CourseOf(which);
		const MouthCourse::Point &coast = course.Points[MouthCourse::COAST];
		// The furthest that the water still has a fifth of the earth that a brown river brings.
		double far = 0.0;
		for (int angle = 0; angle < 48; ++angle)
			for (double out = 10.0; out < 1.6 * double(mouth.Plume); out *= 1.15) {
				const double turn = angle * std::numbers::pi / 24.0;
				const auto x = float(coast.X + out * std::cos(turn)),
						   z = float(coast.Z + out * std::sin(turn));
				const MouthWater here = MouthWaterOf(mouth, course, x, z, std::nullopt);
				CHECK((here.Own >= 0.0f && here.Own <= 1.0f && here.Waves >= 0.0f && here.Waves <= 1.0f));
				if (here.Own * here.Silt > 0.2f) far = std::max(far, out);
				// Nothing is known of it past its reach.
				if (std::hypot(double(x), double(z)) > double(mouth.Reach)) CHECK(here.Own == 0.0f);
			}
		if (mouth.Silt < 0.15f) {
			++clear;
			wrong += far > 0.0 ? 1 : 0;
			// Nor does its clear water lie there as a spot of another colour.
			if (mouth.Silt < 0.06f) CHECK(course.Points[MouthCourse::COAST + 1].Own < 0.4f);
		} else if (mouth.Silt > 0.5f && mouth.Width > 20.0f) {
			++brown;
			wrong += far < 4.0 * double(mouth.Width) ? 1 : 0;
		}
		// Its middle keeps to the water.
		const RiverWindow frame = FrameOf(mouth);
		for (size_t point = MouthCourse::COAST + 1; point < MouthCourse::POINTS; ++point) {
			const auto way = frame.WayAt(course.Points[point].X, course.Points[point].Z);
			(land.HeightAt(way) < 0.0 ? afloat : ashore) += 1;
		}
		// And leans the way the turning ball bends it, but where a coast is in the way.
		const auto heading = [&](size_t point) {
			const MouthCourse::Point &a = course.Points[point], &b = course.Points[point + 1];
			return std::atan2(double(b.Z - a.Z), double(b.X - a.X));
		};
		const double leans = std::remainder(
			heading(MouthCourse::POINTS - 2) - heading(MouthCourse::COAST), 2.0 * std::numbers::pi
		);
		if (std::abs(mouth.Way[1]) > 0.3) (leans * mouth.Way[1] > 0.0 ? right : left) += 1;
	}
	INFO(
		clear << " clear, " << brown << " brown, " << wrong << " wrong; " << afloat << " afloat, " << ashore
			  << " ashore; " << right << " lean as they should, " << left << " do not"
	);
	CHECK(clear > 20);
	CHECK(brown > 5);
	CHECK(wrong == 0);
	CHECK(ashore * 20 < afloat);
	CHECK(right > 3 * left);
}

TEST_CASE("A river takes over little by little from the lake it runs out of", "[water][planets][rivers]") {
	const RoundWater round = PlanetSea();
	const RoundWater::Ball &ball = round.Balls.front();
	REQUIRE(ball.Mouths != nullptr);
	constexpr float STEP = 0.25f;
	size_t looked = 0;
	for (const RiverMouth &mouth : ball.Mouths->All()) {
		CHECK((mouth.Leaves > 0.0f) == (mouth.Speed < 0.0f));
		if (mouth.Speed >= 0.0f) continue;
		const RiverWindow frame = FrameOf(mouth);
		const RiverWindow laid = LayRivers(ball, mouth.Way, 500.0, RiverDetail::Channels, nullptr);
		REQUIRE(laid.Channels != nullptr);
		float before = 0.0f, most = 0.0f, last = 0.0f;
		for (float off = 0.0f; off < mouth.Leaves + 3.0f; off += STEP) {
			// It bends away from the axis of its mouth.
			std::optional<RiverSpot> river;
			for (double aside = 0.0; !river && aside < 100.0; aside = aside > 0.0 ? -aside : 1.0 - aside) {
				const auto at = laid.To(frame.WayAt(double(-off), aside));
				river = laid.Channels->At(float(at[0]), float(at[1]));
			}
			CAPTURE(mouth.Node, mouth.Leaves, off);
			REQUIRE(river);
			last = RiverShown(river->Over);
			most = std::max(most, last - before), before = last;
		}
		CAPTURE(mouth.Node, mouth.Leaves, most);
		CHECK(last > 0.95f);
		// Twice as steep as a line, for the two ease into each other, and the bed is a bow.
		CHECK(most < 3.0f * STEP / mouth.Leaves + 0.02f);
		++looked;
	}
	CHECK(looked > 3);
}
