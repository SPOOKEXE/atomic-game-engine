// The sea over a shore: the open sea at the sides of the box, one smooth sheet
// everywhere inside it, and water that climbs a beach, washes over a low rock and
// runs off again.

#include <engine/testing/Suite.hpp>
#include <engine/water/ShoreSurface.hpp>
#include <engine/water/WaterField.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.water.shore-surface")
TEST_DEPENDS("engine.water.shore-map")
TEST_DEPENDS("engine.water.waves")

namespace {
	using namespace engine;

	constexpr int32_t CELLS = 180;
	constexpr float DEPTH = 14.0f, LENGTH = 45.0f, HALF = 90.0f, RADIUS = 30.0f;
	constexpr core::Vector3 CORNER{-HALF, 0.0f, -HALF};

	// An island with a cliff on its -Z side and a gentle beach around the rest. West of it
	// lie a low rock and, off the beach, a high one.
	float Coast(float x, float z) {
		const float away = std::hypot(x, z), inland = RADIUS - away;
		const float beach = inland > 0.0f ? inland / 11.0f : inland / 6.0f;
		const float cliff = inland > 0.0f ? 9.0f : std::max(-9.0f, inland * 3.0f - 2.0f);
		const float share = std::clamp((-z / std::max(away, 1.0f) - 0.5f) * 4.0f, 0.0f, 1.0f);
		const auto rock = [&](float atX, float top) {
			const float off = std::hypot(x - atX, z);
			return top - 0.25f * off * off;
		};
		return std::max({beach + (cliff - beach) * share, rock(-42.0f, 0.2f), rock(-55.0f, 5.0f), -DEPTH});
	}

	scene::WaterWaves Sea(scene::WaterWaveModel model, float height) {
		scene::WaterWaves waves;
		waves.Model = model;
		waves.Height = height;
		waves.Length = LENGTH;
		waves.Spread = 25.0f;
		waves.Steepness = 1.0f;
		waves.WindSpeed = 9.0f;
		waves.Fetch = 30000.0f;
		return waves;
	}

	water::WaveSet At(const scene::WaterWaves &waves, double seconds) {
		water::WaveConditions now;
		now.Depth = DEPTH;
		now.Seconds = seconds;
		return water::MakeWaves(waves, now);
	}

	std::shared_ptr<const water::ShoreMap> MapOf(const scene::WaterWaves &waves) {
		water::ShoreGround ground{CELLS, CELLS, 1.0f, DEPTH, {}};
		for (int32_t z = 0; z < CELLS; z++)
			for (int32_t x = 0; x < CELLS; x++) {
				const float over =
					Coast(static_cast<float>(x) + 0.5f - HALF, static_cast<float>(z) + 0.5f - HALF);
				ground.Steps.push_back(
					static_cast<uint16_t>(std::round((over + DEPTH) / scene::WATER_TILE_STEP))
				);
			}
		const bool turns = waves.Model == scene::WaterWaveModel::WindSea;
		water::ShoreBake bake(
			ground, {LENGTH, waves.Height, DEPTH, 0.0f, 25.0f, turns ? water::SHORE_HEADINGS : 1}
		);
		while (!bake.Step(4096)) {}
		return bake.Map();
	}

	// At the sides of the box nobody can tell the surface from the open sea's.
	void CheckSides(const water::ShoreView &shore, const water::WaveSet &set) {
		float offset = 0.0f, normal = 0.0f, speed = 0.0f;
		for (float along = -HALF + 1.0f; along < HALF; along += 2.9f)
			for (const auto &[x, z] :
				 {std::pair(-HALF + 0.01f, along),
				  std::pair(HALF - 0.01f, along),
				  std::pair(along, -HALF + 0.01f),
				  std::pair(along, HALF - 0.01f)}) {
				const water::ShorePoint near = water::EvaluateShore(shore, set, x, z, 0.7f);
				const water::WavePoint sea = water::EvaluateWaves(set, x, z, 1.0f, 0.7f);
				offset = std::max(offset, (near.Offset - sea.Offset).Magnitude());
				normal = std::max(normal, (near.Normal - sea.Normal).Magnitude());
				speed = std::max(speed, (near.Velocity - sea.Velocity).Magnitude());
			}
		INFO("at the sides of the box");
		CHECK(water::OverShore(shore, -HALF + 0.01f, 0.0f));
		CHECK_FALSE(water::OverShore(shore, -HALF - 0.01f, 0.0f));
		CHECK(offset < 0.0001f);
		CHECK(normal < 0.0001f);
		CHECK(speed < 0.0001f);
	}

	// Inside, the normal, the matrix and the speed are those of the surface itself, no place
	// has two heights, and no front is steeper than water stands.
	void CheckSheet(const water::ShoreView &shore, const scene::WaterWaves &waves) {
		constexpr float STEP = 0.02f;
		const water::WaveSet set = At(waves, 100.0), before = At(waves, 99.99), after = At(waves, 100.01);
		water::CompiledWater ocean;
		ocean.Settings.Shape = scene::WaterShape::Ocean;
		ocean.Waves = set;
		ocean.Shore = shore;
		ocean.SurfaceY = 3.0f;
		ocean.Bounds = {{-HALF, -DEPTH, -HALF}, {HALF, DEPTH, HALF}};
		std::vector<float> normals, matrices, speeds, misses, drifts;
		float least = 1.0f, steepest = 0.0f, highest = 0.0f;
		for (float x = -80.0f; x < 80.0f; x += 2.3f)
			for (float z = -80.0f; z < 80.0f; z += 2.1f) {
				const auto offsetAt = [&](float restX, float restZ) {
					return water::EvaluateShore(shore, set, restX, restZ).Offset;
				};
				const water::ShorePoint point = water::EvaluateShore(shore, set, x, z);
				const core::Vector3 alongX = (offsetAt(x + STEP, z) - offsetAt(x - STEP, z)) / (2.0f * STEP) +
											 core::Vector3{1.0f, 0.0f, 0.0f};
				const core::Vector3 alongZ = (offsetAt(x, z + STEP) - offsetAt(x, z - STEP)) / (2.0f * STEP) +
											 core::Vector3{0.0f, 0.0f, 1.0f};
				normals.push_back((alongZ.Cross(alongX).Unit() - point.Normal).Magnitude());
				matrices.push_back(
					std::fabs(alongX.X - point.XAlongX) + std::fabs(alongX.Z - point.ZAlongX) +
					std::fabs(alongZ.X - point.XAlongZ) + std::fabs(alongZ.Z - point.ZAlongZ)
				);
				const float rises = (water::EvaluateShore(shore, after, x, z).Offset.Y -
									 water::EvaluateShore(shore, before, x, z).Offset.Y) /
									0.02f;
				speeds.push_back(std::fabs(rises - point.Velocity.Y));
				least = std::min(least, point.XAlongX * point.ZAlongZ - point.XAlongZ * point.ZAlongX);
				if (point.Film < 0.01f) continue;
				const auto found = ocean.At({x + point.Offset.X, 20.0f, z + point.Offset.Z});
				REQUIRE(found.has_value());
				misses.push_back(std::fabs(found->Height - 3.0f - point.Offset.Y));
				const auto under = ocean.At({x + point.Offset.X, 2.3f + point.Offset.Y, z + point.Offset.Z});
				REQUIRE(under.has_value());
				drifts.push_back(
					(under->Velocity - water::EvaluateShore(shore, set, x, z, 0.7f).Velocity).Magnitude()
				);
				steepest = std::max(
					steepest, std::hypot(point.Normal.X, point.Normal.Z) / std::max(point.Normal.Y, 0.01f)
				);
				highest = std::max(highest, std::fabs(point.Offset.Y));
			}
		// All but one in a hundred: at the few creases a difference over 4 cm is no slope.
		const auto most = [](std::vector<float> &errors) {
			std::ranges::sort(errors);
			return errors[errors.size() * 99 / 100];
		};
		INFO("inside the box");
		CHECK(most(normals) < 0.02f);
		// How the way waves travel turns is left out of it, and a body finds the water anyway.
		CHECK(most(matrices) < 0.15f);
		CHECK(most(misses) < 0.001f);
		CHECK(misses.back() < 0.02f);
		CHECK(most(drifts) < 0.02f);
		CHECK(most(speeds) < 0.05f);
		CHECK(least > 0.15f);
		CHECK(steepest < 2.2f);
		CHECK(highest < set.Reach * water::SHORE_REACH);
	}

	// Metres the water stands over the ground at a place over a minute of waves.
	struct Film {
		float Least = std::numeric_limits<float>::max(), Most = std::numeric_limits<float>::lowest();
	};

	// Water climbs a beach, washes over a low rock and runs off both. It never gets to high
	// ground, and it is lower in shallow water and behind the island. The sheet on the beach
	// stays joined to the sea.
	void CheckWash(const water::ShoreView &shore, const scene::WaterWaves &waves) {
		constexpr float BEACH = (RADIUS - 1.0f) * 0.70711f;
		const std::array<std::pair<float, float>, 7> places{{
			{-BEACH, BEACH},
			{-42.0f, 0.0f},
			{0.0f, 0.0f},
			{-55.0f, 0.0f},
			{-86.0f, 40.0f},
			{-26.0f, 26.0f},
			{38.0f, 0.0f},
		}};
		std::array<Film, 7> films;
		int looks = 0, torn = 0;
		for (double seconds = 0.0; seconds < 60.0; seconds += 0.2) {
			const water::WaveSet set = At(waves, seconds);
			for (size_t at = 0; at < places.size(); at++) {
				const float now = water::EvaluateShore(shore, set, places[at].first, places[at].second).Film;
				films[at].Least = std::min(films[at].Least, now);
				films[at].Most = std::max(films[at].Most, now);
			}
			// Up the beach from half a metre of water: how much bare sand lies below some sheet.
			float bare = 0.0f, below = 0.0f;
			for (float away = RADIUS + 3.0f; away > RADIUS - 10.0f; away -= 0.25f) {
				const water::ShorePoint point =
					water::EvaluateShore(shore, set, -0.70711f * away, 0.70711f * away);
				if (point.Film < 0.005f)
					bare += 0.25f;
				else
					below = bare;
			}
			looks++;
			if (below > 0.5f) torn++;
		}
		const auto &[beach, lowRock, inland, highRock, open, front, lee] = films;
		INFO("beach " << beach.Least << " to " << beach.Most);
		INFO("low rock " << lowRock.Least << " to " << lowRock.Most);
		INFO("bare sand below the sheet in " << torn << " of " << looks << " looks");
		CHECK(torn < looks / 8);
		CHECK(beach.Least < 0.0f);
		CHECK(beach.Most > 0.02f);
		CHECK(lowRock.Least < 0.0f);
		CHECK(lowRock.Most > 0.05f);
		CHECK(inland.Most < 0.0f);
		CHECK(highRock.Most < 0.0f);
		INFO("open " << open.Least << " to " << open.Most);
		INFO("in front of the beach " << front.Least << " to " << front.Most);
		INFO("behind the island " << lee.Least << " to " << lee.Most);
		CHECK(front.Most - front.Least < 0.8f * (open.Most - open.Least));
		CHECK(lee.Most - lee.Least < 0.6f * (open.Most - open.Least));
	}

	// One map turns into the next, or the open sea into the first, without a jump.
	void CheckFade(const water::ShoreView &next, const water::ShoreView *before, const water::WaveSet &set) {
		INFO("from " << (before != nullptr ? "another shore" : "the open sea"));
		water::ShoreView shore = next;
		if (before != nullptr) shore.Last = before->Map;
		float jump = 0.0f, start = 0.0f, end = 0.0f, slid = 0.0f, sunk = 0.0f;
		for (float x = -87.0f; x < 87.0f; x += 9.7f)
			for (float z = -87.0f; z < 87.0f; z += 11.3f) {
				const float ground = water::EvaluateShore(next, set, x, z).Ground;
				shore.Share = 0.0f;
				water::ShorePoint last = water::EvaluateShore(shore, set, x, z);
				const core::Vector3 first = before != nullptr
												? water::EvaluateShore(*before, set, x, z).Offset
												: water::EvaluateWaves(set, x, z).Offset;
				start = std::max(start, (last.Offset - first).Magnitude());
				for (int step = 1; step <= 50; step++) {
					shore.Share = static_cast<float>(step) * 0.02f;
					const water::ShorePoint here = water::EvaluateShore(shore, set, x, z);
					// Under the ground the surface may go as fast as it likes.
					if (Coast(x, z) < 0.0f) jump = std::max(jump, (here.Offset - last.Offset).Magnitude());
					last = here;
					sunk = std::max(sunk, std::fabs(here.Ground - ground));
				}
				const core::Vector3 whole = water::EvaluateShore(next, set, x, z).Offset;
				end = std::max(end, (last.Offset - whole).Magnitude());
				// Half way the sea off the beach is the middle of the two and has not slid along.
				shore.Share = 0.5f;
				if (Coast(x, z) < -8.0f)
					slid = std::max(
						slid,
						std::fabs(
							water::EvaluateShore(shore, set, x, z).Offset.Y - (first.Y + whole.Y) * 0.5f
						)
					);
			}
		CHECK(start < 0.001f);
		CHECK(end < 0.001f);
		CHECK(jump < 0.5f);
		CHECK(slid < 0.1f);
		// The ground is no part of the sea, and stands from the first.
		CHECK(sunk < 0.001f);
	}
}

TEST_CASE("the sea over a small coast", "[water][shore]") {
	const scene::WaterWaves swell = Sea(scene::WaterWaveModel::Swell, 1.6f);
	const scene::WaterWaves wind = Sea(scene::WaterWaveModel::WindSea, 1.6f);
	const water::ShoreView coast{CORNER, MapOf(swell), nullptr, 1.0f};
	const water::ShoreView turning{CORNER, MapOf(wind), nullptr, 1.0f};
	{
		INFO("swell");
		CheckSides(coast, At(swell, 100.0));
		CheckSheet(coast, swell);
		CheckWash(coast, swell);
		CheckFade(coast, nullptr, At(swell, 100.0));
	}
	{
		INFO("sea of the wind");
		CheckSides(turning, At(wind, 100.0));
		CheckSheet(turning, wind);
		CheckFade(turning, &coast, At(wind, 100.0));
	}
}

// Off many sandy coasts the sea is knee deep for a hundred metres. Waves break where that
// begins and run in over it as low white bores. What a long island lets through behind it is
// as low, and has not broken.
TEST_CASE("broken waves stay white across a shallow shelf", "[water][shore]") {
	const scene::WaterWaves waves = Sea(scene::WaterWaveModel::Swell, 1.2f);
	const auto depthAt = [](float x) {
		return x < -40.0f ? 1.2f + (-40.0f - x) * 0.3f : 1.2f - (x + 40.0f) * 0.01f;
	};
	water::ShoreGround ground{CELLS, CELLS, 1.0f, DEPTH, {}};
	for (int32_t z = 0; z < CELLS; z++)
		for (int32_t x = 0; x < CELLS; x++) {
			const float atX = static_cast<float>(x) + 0.5f - HALF, atZ = static_cast<float>(z) + 0.5f - HALF;
			const bool isIsland = atX > -60.0f && atX < -45.0f && atZ > 0.0f;
			const float over = isIsland ? 9.0f : -std::min(depthAt(atX), DEPTH);
			ground.Steps.push_back(
				static_cast<uint16_t>(std::round((over + DEPTH) / scene::WATER_TILE_STEP))
			);
		}
	water::ShoreBake bake(ground, {LENGTH, waves.Height, DEPTH, 0.0f, 25.0f, 1});
	while (!bake.Step(4096)) {}
	const water::ShoreView shore{CORNER, bake.Map(), nullptr, 1.0f};
	const auto whitest = [&](float x, float z) {
		float most = 0.0f;
		for (double seconds = 0.0; seconds < 30.0; seconds += 0.25)
			most = std::max(most, water::EvaluateShore(shore, At(waves, seconds), x, z).Broken);
		return most;
	};
	CHECK(whitest(-75.0f, -45.0f) < 0.02f);
	for (const float x : {-25.0f, 0.0f, 25.0f}) {
		INFO("depth " << depthAt(x));
		CHECK(whitest(x, -45.0f) > 0.9f);
	}
	CHECK(whitest(-25.0f, 60.0f) < 0.2f);
}
