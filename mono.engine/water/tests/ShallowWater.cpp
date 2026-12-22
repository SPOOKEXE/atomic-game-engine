// The shallow-water sums against the theory of dam breaks and against themselves.

#include <engine/testing/Suite.hpp>
#include <engine/water/ShallowWater.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>
#include <vector>

TEST_SUITE_ID("engine.water.shallow")

namespace {
	using namespace engine::water;

	constexpr float TICK = 1.0f / 60.0f;
	constexpr float GRAVITY = 9.81f;

	// A closed channel of still water, deep up to `dam` cells and shallow past it.
	ShallowGrid Channel(int32_t length, int32_t dam, float deep, float shallow) {
		ShallowGrid grid;
		grid.Resize(length, 5, 0.25f);
		for (int32_t z = 0; z < grid.CellsZ; z++)
			for (int32_t x = 0; x < grid.CellsX; x++)
				grid.Water[grid.Index(x, z)] = x < dam ? deep : shallow;
		return grid;
	}

	void Run(ShallowGrid &grid, float seconds, ShallowInput input = {}) {
		for (int tick = 0; tick < static_cast<int>(seconds / TICK + 0.5f); tick++)
			(void)StepShallow(grid, input);
	}

	// Hills between -0.5 and 1.5 metres, some standing out of the water.
	void Roughen(ShallowGrid &grid) {
		for (int32_t z = 0; z < grid.CellsZ; z++)
			for (int32_t x = 0; x < grid.CellsX; x++)
				grid.Bed[grid.Index(x, z)] =
					0.5f + std::sin(static_cast<float>(x) * 0.31f) * std::cos(static_cast<float>(z) * 0.23f);
	}
}

TEST_CASE("a dam break runs at the speeds theory gives", "[water]") {
	// Stoker's solution of a dam break onto shallow water, found by halving.
	const float deep = 2.0f, shallow = 0.5f;
	float low = shallow, high = deep;
	for (int step = 0; step < 60; step++) {
		const float middle = (low + high) * 0.5f;
		const float drop = 2.0f * (std::sqrt(GRAVITY * deep) - std::sqrt(GRAVITY * middle));
		const float bore =
			(middle - shallow) * std::sqrt(GRAVITY * (middle + shallow) / (2.0f * middle * shallow));
		(drop > bore ? low : high) = middle;
	}
	const float between = low;
	const float speed = 2.0f * (std::sqrt(GRAVITY * deep) - std::sqrt(GRAVITY * between));
	const float boreSpeed = between * speed / (between - shallow);

	ShallowInput input;
	input.Roughness = 0.0f;
	input.Calming = 0.0f;
	ShallowGrid grid = Channel(256, 128, deep, shallow);
	const float seconds = 5.0f;
	Run(grid, seconds, input);
	// The bore stands where the water is halfway between the two depths.
	int32_t front = 0;
	for (int32_t x = 0; x < grid.CellsX; x++)
		if (grid.Water[grid.Index(x, 2)] > (between + shallow) * 0.5f) front = x;
	const float reached = static_cast<float>(front + 1 - 128) * grid.CellMetres / seconds;
	INFO("bore " << reached << " m/s, theory " << boreSpeed);
	CHECK(std::fabs(reached - boreSpeed) < 0.03f * boreSpeed);
	CHECK(std::fabs(grid.Water[grid.Index(128 + 16, 2)] - between) < 0.03f * between);
	CHECK(std::fabs(grid.SpeedX[grid.Index(128 + 16, 2)] - speed) < 0.03f * speed);

	// Onto dry ground, Ritter's: four ninths of the depth stays at the dam.
	ShallowGrid dry = Channel(256, 128, deep, 0.0f);
	Run(dry, 2.5f, input);
	CHECK(dry.Water[dry.Index(127, 2)] == Catch::Approx(deep * 4.0f / 9.0f).epsilon(0.05));
	int32_t wet = 0;
	for (int32_t x = 0; x < dry.CellsX; x++)
		if (dry.Water[dry.Index(x, 2)] > 0.01f * deep) wet = x;
	// Where the depth is a hundredth: twice the wave speed, less three times a tenth of it.
	const float edge = std::sqrt(GRAVITY * deep) * (2.0f - 3.0f * 0.1f) * 2.5f;
	const float ran = static_cast<float>(wet + 1 - 128) * dry.CellMetres;
	INFO("front " << ran << " m, theory " << edge);
	CHECK(std::fabs(ran - edge) < 0.12f * edge);
	// The channel is straight, so nothing ran across it.
	for (const float across : dry.SpeedZ)
		REQUIRE(across == 0.0f);
}

TEST_CASE("still water stays still and a closed basin keeps its volume", "[water]") {
	ShallowGrid grid;
	grid.Resize(64, 48, 0.5f);
	Roughen(grid);
	for (size_t index = 0; index < grid.Water.size(); index++)
		grid.Water[index] = std::max(0.8f - grid.Bed[index], 0.0f);
	const ShallowGrid before = grid;
	ShallowReport report = StepShallow(grid, {});
	// Islands and all, a level surface pushes nothing.
	CHECK(report.FastestSpeed < 1.0e-5f);
	Run(grid, 5.0f);
	for (size_t index = 0; index < grid.Water.size(); index++)
		REQUIRE(std::fabs(grid.Water[index] - before.Water[index]) < 1.0e-5f);

	// A slosh, a spring, a drain and rain, for a minute.
	for (int32_t z = 0; z < 10; z++)
		for (int32_t x = 0; x < 10; x++)
			grid.Water[grid.Index(x, z)] += 1.5f;
	const ShallowSource sources[] = {{8.0f, 8.0f, 1.0f, 0.2f}, {17.5f, 13.5f, 1.0f, -0.05f}};
	ShallowInput input;
	input.Sources = sources;
	const double held = grid.Volume();
	double added = 0.0, removed = 0.0;
	float fastest = 0.0f;
	for (int tick = 0; tick < 3600; tick++) {
		// A lump of rain a second, as a region gives it.
		input.Rain = tick % 60 == 0 ? 2.0e-5f : 0.0f;
		input.Soak = tick % 60 == 30 ? 1.0e-5f : 0.0f;
		report = StepShallow(grid, input);
		added += report.Added;
		removed += report.Removed;
		fastest = std::max(fastest, report.FastestSpeed);
	}
	CHECK(added == Catch::Approx(0.2 * 60.0 + 2.0e-5 * 60.0 * 32.0 * 24.0).epsilon(1.0e-3));
	CHECK(removed > 0.05 * 59.0);
	const double drift = std::fabs(grid.Volume() - (held + added - removed)) / held;
	INFO("volume drift " << drift);
	CHECK(drift < 1.0e-6);
	CHECK(fastest > 1.0f);
	for (const float water : grid.Water)
		REQUIRE((std::isfinite(water) && water >= 0.0f));

	// The same sums twice are the same bytes, whatever threads ran them.
	ShallowGrid first = before, second = before;
	first.Water[200] += 2.0f;
	second.Water[200] += 2.0f;
	Run(first, 1.0f, input);
	Run(second, 1.0f, input);
	CHECK(first.Water == second.Water);
	CHECK(first.SpeedX == second.SpeedX);
}

TEST_CASE("bodies, held cells and walls shape the water", "[water]") {
	// A body set in a pond raises the pond, and the surface over it is level.
	ShallowGrid pond;
	pond.Resize(48, 48, 0.25f);
	std::ranges::fill(pond.Water, 1.0f);
	const ShallowBody body{6.0f, 6.0f, 1.0f, 0.8f};
	ShallowInput input;
	input.Calming = 1.0f;
	input.Bodies = std::span(&body, 1);
	(void)StepShallow(pond, input);
	const size_t middle = pond.Index(24, 24), corner = pond.Index(2, 2);
	CHECK(pond.Water[middle] + pond.Raised[middle] > 1.04f);
	Run(pond, 90.0f, input);
	const float level = pond.Water[corner];
	CHECK(level == Catch::Approx(1.0f + SHALLOW_MOUND_SHARE * 0.8f / (12.0f * 12.0f)).margin(0.002));
	CHECK(pond.Water[middle] + pond.Raised[middle] == Catch::Approx(level).margin(0.004));
	// A body that moves leaves waves.
	ShallowBody moving = body;
	ShallowInput pushed = input;
	pushed.Bodies = std::span(&moving, 1);
	float highest = 0.0f;
	for (int tick = 0; tick < 60; tick++) {
		moving.X += 2.0f * TICK;
		highest = std::max(highest, StepShallow(pond, pushed).FastestSpeed);
	}
	CHECK(highest > 0.05f);

	// A lake along one side floods the low ground beside it and is owed for it.
	ShallowGrid shore;
	shore.Resize(40, 8, 0.5f);
	for (int32_t z = 0; z < shore.CellsZ; z++) {
		for (int32_t x = 0; x < shore.CellsX; x++)
			shore.Bed[shore.Index(x, z)] = x < 10 ? -2.0f : x == 25 ? SHALLOW_WALL : -0.2f;
		for (int32_t x = 0; x < 10; x++)
			shore.Held[shore.Index(x, z)] = 0.1f;
	}
	ShallowInput calm;
	calm.Calming = 1.0f;
	std::vector<float> gained(shore.Water.size(), 0.0f);
	double lent = 0.0;
	for (int tick = 0; tick < 3600; tick++)
		lent += StepShallow(shore, calm, &gained).Lent;
	CHECK(shore.Water[shore.Index(20, 4)] == Catch::Approx(0.3f).margin(0.01));
	CHECK(shore.Water[shore.Index(30, 4)] == 0.0f);
	CHECK(lent == Catch::Approx(-shore.Volume()).epsilon(1.0e-4));
	double summed = 0.0;
	for (const float cell : gained)
		summed += cell;
	CHECK(summed == Catch::Approx(lent).epsilon(1.0e-3));

	// Numbers that are not numbers, and more of them than are read.
	const float nan = std::numeric_limits<float>::quiet_NaN();
	std::vector<ShallowSource> sources(100, {nan, nan, nan, nan});
	sources[3] = {1.0f, 1.0f, 1.0e30f, 1.0e30f};
	std::vector<ShallowBody> bodies(200, {nan, 1.0f, nan, nan});
	bodies[1] = {1.0f, 1.0f, 1.0f, 1.0e30f};
	ShallowInput hostile;
	hostile.Sources = sources;
	hostile.Bodies = bodies;
	Run(pond, 0.5f, hostile);
	ShallowGrid wide;
	wide.Resize(100000, -5, -1.0f);
	CHECK(wide.CellsX == MAX_SHALLOW_CELLS);
	CHECK(wide.CellsZ == 3);
	ShallowInput stopped;
	stopped.Seconds = 0.0f;
	CHECK(StepShallow(wide, stopped).Steps == 0);
	std::ranges::fill(wide.Water, 1.0e6f);
	CHECK(StepShallow(wide, {}).Steps == 8);
	for (const float water : wide.Water)
		REQUIRE(std::isfinite(water));
}
