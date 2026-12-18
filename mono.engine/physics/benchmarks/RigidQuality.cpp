// Whole-tick cost and settled quality of the rigid solver, per scene.
//
// Runs only with `MONO_RIGID_QUALITY=1`; `just physics-rigid-quality` is the
// entry point. Each fixture prints one timing line (three fresh scenes, warmed,
// then the p50/p95 of every measured tick, construction outside the clock) and
// one quality line from a separate replay (`tests/fixtures/RigidQuality.hpp`
// says what each quality field means). Output goes to stdout only.
//
// Options, all environment variables:
// - `MONO_RIGID_QUALITY_ONLY`: one layout name to run, or `chain` or `net`,
//   default all.
// - `MONO_RIGID_QUALITY_LARGE=1`: add the 20,000-box xyz scene.
// - `MONO_RIGID_QUALITY_TICKS`: measured ticks per trial, default 60.
// - `MONO_RIGID_QUALITY_REPLAY`: quality replay length in ticks, default 240.

#include "../tests/fixtures/RigidQuality.hpp"

#include "../tests/fixtures/JointQuality.hpp"

#include <engine/testing/Bench.hpp>

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.physics.bench.rigid-quality")

namespace {
	using namespace engine::physics::testing;

	size_t Option(const char *name, size_t fallback) {
		const char *value = std::getenv(name);
		return value ? static_cast<size_t>(std::strtoull(value, nullptr, 10)) : fallback;
	}

	// `MONO_RIGID_QUALITY_PARTIAL_SLEEP=1` lets still parts of a moving island
	// sleep (`SetSleepInMovingIslands`).
	RigidScene Build(RigidLayout layout, size_t count) {
		RigidScene scene = BuildRigidScene(layout, count);
		if (Option("MONO_RIGID_QUALITY_PARTIAL_SLEEP", 0) != 0)
			engine::physics::SetSleepInMovingIslands(*scene.Store, true);
		return scene;
	}

	void RunFixture(RigidLayout layout, size_t count, size_t ticks, size_t replay) {
		using Clock = std::chrono::steady_clock;
		constexpr size_t TRIALS = 3;
		const size_t warmups = layout == RigidLayout::Impact ? 8 : 30;
		std::vector<double> samples;
		for (size_t trial = 0; trial < TRIALS; ++trial) {
			RigidScene scene = Build(layout, count);
			for (size_t tick = 0; tick < warmups; ++tick) {
				TickRigidScene(*scene.Store);
			}
			for (size_t tick = 0; tick < ticks; ++tick) {
				const auto start = Clock::now();
				TickRigidScene(*scene.Store);
				samples.push_back(std::chrono::duration<double, std::milli>(Clock::now() - start).count());
			}
		}
		std::sort(samples.begin(), samples.end());
		const auto percentile = [&](size_t percent) {
			return samples[(samples.size() * percent + 99) / 100 - 1];
		};

		RigidScene scene = Build(layout, count);
		const RigidQuality q = InspectRigidScene(scene, layout, replay);
		std::cout << "rigid-quality layout=" << RigidLayoutName(layout) << " bodies=" << count
				  << " p50_ms=" << percentile(50) << " p95_ms=" << percentile(95)
				  << " drift_max=" << q.DriftMax << " drift_rms=" << q.DriftRms
				  << " scattered=" << q.Scattered << " penetration_max=" << q.PenetrationMax
				  << " speed_max=" << q.SpeedMax << " angular_max=" << q.AngularMax
				  << " kinetic_energy=" << q.KineticEnergy << " late_energy=" << q.LateKineticEnergy
				  << " late_speed=" << q.LateSpeedMean << " late_sleeping=" << q.LateSleepingFraction
				  << " energy_gained=" << q.EnergyGained << " sleeping=" << q.Sleeping
				  << " sleeping_overlapped=" << q.SleepingOverlapped << " nonfinite=" << q.Nonfinite
				  << " ground_escapes=" << q.GroundEscapes << " wall_crossings=" << q.WallCrossings
				  << " replay_ticks=" << q.Ticks << '\n';
	}
}

BENCH("Rigid solver time and quality per scene (MONO_RIGID_QUALITY=1)", 1) {
	if (Option("MONO_RIGID_QUALITY", 0) == 0) return;
	const char *only = std::getenv("MONO_RIGID_QUALITY_ONLY");
	const size_t ticks = Option("MONO_RIGID_QUALITY_TICKS", 60);
	const size_t replay = Option("MONO_RIGID_QUALITY_REPLAY", 240);
	struct Row {
		RigidLayout Layout;
		size_t Count;
	};
	std::vector<Row> rows{
		{RigidLayout::Xyz, 2000},
		{RigidLayout::Xyz, 8192},
		{RigidLayout::Stacks, 256},
		{RigidLayout::MassRatio, 256},
		{RigidLayout::Impact, 256},
	};
	if (Option("MONO_RIGID_QUALITY_LARGE", 0) != 0) rows.push_back({RigidLayout::Xyz, 20000});
	for (const Row &row : rows) {
		if (only != nullptr && *only != 0 && std::string_view(only) != RigidLayoutName(row.Layout)) continue;
		RunFixture(row.Layout, row.Count, ticks, replay);
	}
}

// What a chain's or a net's joints did, after what was built.
void Report(const ChainQuality &q) {
	std::cout << " gap_max=" << q.WorstGap << " gap_mean=" << q.MeanGap << " energy_start=" << q.EnergyStart
			  << " energy_end=" << q.EnergyEnd << " energy_gained=" << q.EnergyGained
			  << " step_ms=" << q.MillisecondsPerStep << " finite=" << q.Finite << '\n';
}

BENCH("Chain joints: how well they hold and what they cost (MONO_RIGID_QUALITY=1)", 1) {
	if (Option("MONO_RIGID_QUALITY", 0) == 0) return;
	const char *only = std::getenv("MONO_RIGID_QUALITY_ONLY");
	if (only != nullptr && *only != 0 && std::string_view(only) != "chain") return;
	struct Row {
		size_t Links;
		float LastMass;
		double Rate;
	};
	for (const Row row :
		 {Row{8, 1.0f, 60.0},
		  Row{32, 1.0f, 60.0},
		  Row{32, 100.0f, 60.0},
		  Row{128, 1.0f, 60.0},
		  Row{16, 1000.0f, 30.0},
		  Row{16, 1000.0f, 60.0},
		  Row{16, 1000.0f, 120.0}}) {
		ChainScene scene = BuildChain(row.Links, row.LastMass, row.Rate);
		const ChainQuality q = InspectChain(scene, row.Rate, 10.0);
		std::cout << "rigid-quality chain links=" << row.Links << " last_kg=" << row.LastMass
				  << " rate=" << row.Rate;
		Report(q);
	}
}

BENCH("Net joints: how well they hold and what they cost (MONO_RIGID_QUALITY=1)", 1) {
	if (Option("MONO_RIGID_QUALITY", 0) == 0) return;
	const char *only = std::getenv("MONO_RIGID_QUALITY_ONLY");
	if (only != nullptr && *only != 0 && std::string_view(only) != "net") return;
	for (const size_t side : {size_t(4), size_t(8), size_t(12)})
		for (const float load : {1.0f, 50.0f}) {
			ChainScene scene = BuildNet(side, load, 60.0);
			const ChainQuality q = InspectChain(scene, 60.0, 10.0);
			std::cout << "rigid-quality net side=" << side << " load_kg=" << load;
			Report(q);
		}
}
