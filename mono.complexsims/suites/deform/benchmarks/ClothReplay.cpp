// Real solver steps, run again and again: what each costs, where its time
// goes, and a hash of every bit that comes out.
//
// `just cloth-capture` plays ClothBench and Cloth on a server and writes what
// each step was given; this reads those files, so nothing here is a sheet made
// up to be measured. Every repeat starts from the same captured particles in
// the same system, so scratch memory is warm and the answer is the same each
// time. Two builds whose hashes agree solved every step to the same bit.
//
// Runs only with `MONO_CLOTH_REPLAY`; `just bench suite.engine.deform.bench.cloth-replay` is the entry
// point. Output goes to stdout only. Options, all environment variables:
// - `MONO_CLOTH_REPLAY`: the directory of captured steps.
// - `MONO_CLOTH_REPLAY_ONLY`: take only files whose name holds this.
// - `MONO_CLOTH_REPLAY_REPEATS`: runs of each step, default 20.
// - `MONO_CLOTH_REPLAY_SOLVER`: `vbd` or `xpbd` in place of what was captured.
// - `MONO_CLOTH_REPLAY_PHASES=1`: the second table, time and counts by phase.
//
// Times are this thread's own CPU time and the least of the repeats: the
// machine's other work moves them little.

#include "StepProfile.hpp"

#include <engine/deform/StepCapture.hpp>
#include <engine/testing/Bench.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <map>
#include <string>
#include <string_view>

TEST_SUITE_ID("engine.deform.bench.cloth-replay")

namespace cloth_replay {
	using namespace engine::deform;

	std::string Option(const char *name) {
		const char *value = std::getenv(name);
		return value ? value : "";
	}

	double ThreadMicroseconds() {
		timespec now{};
		clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now);
		return double(now.tv_sec) * 1e6 + double(now.tv_nsec) * 1e-3;
	}

	uint64_t Mix(uint64_t hash, const void *data, size_t size) {
		const auto *bytes = static_cast<const unsigned char *>(data);
		for (size_t i = 0; i < size; ++i)
			hash = (hash ^ bytes[i]) * 1099511628211ull;
		return hash;
	}

	template <typename Value> uint64_t Mix(uint64_t hash, const std::vector<Value> &values) {
		return Mix(hash, values.data(), values.size() * sizeof(Value));
	}

	uint64_t HashOf(uint64_t hash, const ParticleSystem &system) {
		hash = Mix(hash, system.Positions);
		hash = Mix(hash, system.Previous);
		hash = Mix(hash, system.Touching);
		hash = Mix(hash, system.ColliderImpulses);
		hash = Mix(hash, system.ColliderShoves);
		hash = Mix(hash, system.ColliderTurns);
		return Mix(hash, system.ColliderSpins);
	}

	// How good an answer a step gave, for a change that does not keep the bits.
	struct Quality {
		// The longest whole Stretch link past its rest, and the mean error of
		// them all either way, as shares of their rest.
		double MostStretch = 0.0;
		double StretchError = 0.0;
		size_t Links = 0;
		// How far the deepest particle is inside a shape itself.
		double Deepest = 0.0;

		void Take(const StepInput &input, const ParticleSystem &system) {
			for (const Link &link : system.Links) {
				if (link.Torn || link.Kind != LinkKind::Stretch || link.Rest < 1e-6f) continue;
				const double length = std::sqrt(
					double((system.Positions[link.B] - system.Positions[link.A]).MagnitudeSquared())
				);
				const double past = length / double(link.Rest) - 1.0;
				MostStretch = std::max(MostStretch, past);
				StretchError += std::abs(past);
				++Links;
			}
			for (size_t c = 0; c < input.Colliders.size(); ++c) {
				Collider collider = input.Colliders[c];
				const CFrame &frame = collider.Frame;
				collider.Frame = CFrame(
					frame.Position + system.ColliderShoves[c],
					glm::normalize(system.ColliderTurns[c] * frame.Rotation())
				);
				for (size_t i = 0; i < system.Count(); ++i) {
					if (system.InverseMasses[i] == 0.0f) continue;
					if (i < system.Collides.size() && !system.Collides[i]) continue;
					Vector3 surface, normal;
					float depth = 0.0f;
					ClosestOnCollider(collider, system.Positions[i], surface, normal, depth);
					Deepest = std::max(Deepest, double(depth));
				}
			}
		}
	};

	// Every captured step of one cloth.
	struct Station {
		size_t Steps = 0;
		size_t Particles = 0;
		size_t Links = 0;
		size_t Colliders = 0;
		double Microseconds = 0.0;
		uint64_t Hash = 1469598103934665603ull;
		Quality Answer;
		detail::StepProfile Profile;
	};

	void Run() {
		const std::string directory = Option("MONO_CLOTH_REPLAY");
		if (directory.empty()) return;
		const std::string only = Option("MONO_CLOTH_REPLAY_ONLY"),
						  solver = Option("MONO_CLOTH_REPLAY_SOLVER"),
						  asked = Option("MONO_CLOTH_REPLAY_REPEATS");
		const int repeats = asked.empty() ? 20 : std::max(1, std::atoi(asked.c_str()));
		const bool phases = Option("MONO_CLOTH_REPLAY_PHASES") == "1";

		std::map<std::string, Station> stations;
		for (StepInput &input : ReadSteps(directory)) {
			if (input.Name.find(only) == std::string::npos) continue;
			if (solver == "vbd") input.Solve.Solver = SolverKind::VBD;
			if (solver == "xpbd") input.Solve.Solver = SolverKind::XPBD;
			Station &station = stations[input.Name.substr(0, input.Name.find('.'))];
			ParticleSystem system;
			double least = INFINITY;
			for (int repeat = 0; repeat < repeats; ++repeat) {
				// VBD keeps multipliers from step to step, so it starts afresh.
				if (input.Solve.Solver == SolverKind::VBD) system = ParticleSystem();
				CopyInputs(input.System, system);
				const double began = ThreadMicroseconds();
				(void)system.Step(input.Delta, input.Solve, input.Colliders);
				least = std::min(least, ThreadMicroseconds() - began);
			}
			++station.Steps;
			station.Particles = system.Count();
			station.Links = system.Links.size();
			station.Colliders = std::max(station.Colliders, input.Colliders.size());
			station.Microseconds += least;
			station.Hash = HashOf(station.Hash, system);
			station.Answer.Take(input, system);
			if (phases) {
				CopyInputs(input.System, system);
				system.Profile = &station.Profile;
				(void)system.Step(input.Delta, input.Solve, input.Colliders);
			}
		}

		std::printf(
			"%-16s %5s %9s %6s %9s %10s %9s %9s %8s  %s\n",
			"cloth",
			"steps",
			"particles",
			"links",
			"colliders",
			"us/step",
			"stretch",
			"mean err",
			"deepest",
			"hash"
		);
		double total = 0.0;
		uint64_t hash = 1469598103934665603ull;
		for (const auto &[name, station] : stations) {
			const double each = station.Microseconds / double(station.Steps);
			total += each;
			hash = Mix(hash, &station.Hash, sizeof(station.Hash));
			std::printf(
				"%-16s %5zu %9zu %6zu %9zu %10.1f %8.2f%% %8.3f%% %8.4f  %016llx\n",
				name.c_str(),
				station.Steps,
				station.Particles,
				station.Links,
				station.Colliders,
				each,
				station.Answer.MostStretch * 100.0,
				station.Answer.StretchError * 100.0 / double(std::max<size_t>(station.Answer.Links, 1)),
				station.Answer.Deepest,
				static_cast<unsigned long long>(station.Hash)
			);
		}
		std::printf(
			"%-16s %42.1f %38s%016llx\n", "all, one of each", total, "", static_cast<unsigned long long>(hash)
		);
		if (!phases) return;

		std::printf("\n%-16s", "us/step by phase");
		for (const std::string_view phase : detail::STEP_PHASE_NAMES)
			std::printf(" %9.*s", int(phase.size()), phase.data());
		std::printf("\n");
		for (const auto &[name, station] : stations) {
			std::printf("%-16s", name.c_str());
			for (const uint64_t nanoseconds : station.Profile.Nanoseconds)
				std::printf(" %9.1f", double(nanoseconds) * 1e-3 / double(station.Steps));
			std::printf("\n");
		}
		std::printf(
			"\n%-16s %8s %17s %17s %17s %17s %8s %8s %8s\n",
			"counts/step",
			"substeps",
			"particles met",
			"links met",
			"faces met",
			"pairs met",
			"lists",
			"limits",
			"touches"
		);
		for (const auto &[name, station] : stations) {
			const detail::StepCounts &counts = station.Profile.Counts;
			auto each = [&](uint64_t count) { return double(count) / double(station.Steps); };
			std::printf("%-16s %8.0f", name.c_str(), each(counts.Substeps));
			const uint64_t met[][2] = {
				{counts.ParticlesMet, counts.ParticlesTried},
				{counts.LinksMet, counts.LinksTried},
				{counts.FacesMet, counts.FacesTried},
				{counts.PairsMet, counts.PairsTried},
			};
			for (const auto &[found, tried] : met)
				std::printf(" %7.0f/%9.0f", each(found), each(tried));
			std::printf(
				" %8.1f %8.1f %8.0f\n", each(counts.ListsMade), each(counts.LimitPasses), each(counts.Touches)
			);
		}
	}
}

BENCH("captured steps", 1) {
	cloth_replay::Run();
}
