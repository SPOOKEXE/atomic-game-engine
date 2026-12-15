// A world of a million parts in which ten thousand move.
//
// The town is blocks of four parts, two anchored and two resting on them, four
// metres apart. One block in 25 also has a crate that never rests: it is pushed
// to and fro across the top of its block, so it keeps meeting what holds it up.
// Everything else has settled by itself before anything is timed, with the
// contacts it fell asleep with.
//
// What a tick costs must follow the moving crates and not the parts, so the same
// crates are timed in a world a tenth of the size too. `stirred` is a tick in
// which still things change: crates are knocked awake, others fall asleep, and
// parts are made and destroyed.

#include "HookNumbers.hpp"

#include <engine/core/Random.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Ray.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Query.hpp>
#include <engine/physics/WorkBudget.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/testing/Bench.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <memory>
#include <numeric>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.physics.bench.million-parts")

using namespace engine;
using namespace engine::physics;
using core::CFrame;
using core::Vector3;
using ecs::Entity;

namespace {
	using TownClock = std::chrono::steady_clock;
	constexpr float PITCH = 4.0f;
	constexpr size_t MOVERS = 10'000;

	double Milliseconds(TownClock::time_point began) {
		return std::chrono::duration<double, std::milli>(TownClock::now() - began).count();
	}

	// Megabytes this process has resident.
	double Resident() {
		std::ifstream file("/proc/self/statm");
		size_t total = 0, resident = 0;
		file >> total >> resident;
		return double(resident) * 4096.0 / 1e6;
	}

	struct Town {
		ecs::Store Store{"physics.bench.million"};
		ecs::Scheduler Systems;
		std::vector<Entity> Movers;
		std::vector<Entity> Resting;
		std::vector<Entity> Anchored;
		size_t Side = 0;
		size_t Parts = 0;
		double Bytes = 0.0;
		uint32_t Tick = 0;

		explicit Town(size_t parts) {
			const double before = Resident();
			PreparePhysicsWorld(Store);
			scene::PrepareGravity(Store);
			scene::RegisterGravitySystem(Systems);
			RegisterPhysicsSystems(Systems);
			PhysicsWorkLimits limits;
			limits.WorkPerTick = 4'000'000'000;
			limits.Colliders = 4'000'000;
			limits.GridEntries = 64'000'000;
			SetPhysicsWorkLimits(Store, limits);

			const size_t blocks = parts / 4;
			Side = static_cast<size_t>(std::ceil(std::sqrt(double(blocks))));
			const size_t every = std::max<size_t>(1, blocks / MOVERS);
			for (size_t block = 0; block < blocks; ++block) {
				const Vector3 foot = Foot(block);
				Anchored.push_back(Add(foot, {1.5f, 0.5f, 1.5f}, false));
				if (block % every == 0 && Movers.size() < MOVERS) {
					Movers.push_back(Add(foot + Vector3{0, 1.0f, 0}, {0.5f, 0.5f, 0.5f}, true));
				} else {
					Resting.push_back(Add(foot + Vector3{0, 1.0f, 0}, {0.5f, 0.5f, 0.5f}, true));
				}
				Anchored.push_back(Add(foot + Vector3{1.25f, 1.0f, 1.25f}, {0.2f, 0.5f, 0.2f}, false));
				Resting.push_back(Add(foot + Vector3{-1.0f, 0.75f, 1.2f}, {0.25f, 0.25f, 0.25f}, true));
			}
			Parts = blocks * 4;
			const auto began = TownClock::now();
			uint32_t ticks = 0;
			for (; ticks < 240 && World().SleepingBodies() != Resting.size(); ++ticks)
				Step();
			Bytes = (Resident() - before) * 1e6;
			std::printf(
				"%zu parts: %zu asleep, %zu moving, %zu anchored after %u ticks and %.1f s\n",
				Parts,
				World().SleepingBodies(),
				World().DynamicColliders(),
				Anchored.size(),
				ticks,
				Milliseconds(began) / 1000.0
			);
		}

		Vector3 Foot(size_t block) const {
			return {
				(float(block % Side) - float(Side) * 0.5f) * PITCH,
				0.0f,
				(float(block / Side) - float(Side) * 0.5f) * PITCH
			};
		}

		Entity Add(const Vector3 &at, const Vector3 &extent, bool moves) {
			const Entity part = Store.Create();
			Store.Set(part, scene::Transform{CFrame{at}});
			scene::Collider collider;
			collider.Extent = extent;
			Store.Set(part, collider);
			if (moves) {
				Store.Set(part, scene::RigidBody{});
				Store.Set(part, scene::Simulated{});
				Store.Set(part, scene::Motion{});
			}
			return part;
		}

		const PhysicsWorld &World() const {
			return *Store.Resource<PhysicsWorld>();
		}

		void Push() {
			++Tick;
			const float speed = 1.2f * std::cos(float(Tick) * 0.05f);
			for (const Entity mover : Movers)
				if (auto *motion = Store.GetMutable<scene::Motion>(mover)) motion->Linear.X = speed;
		}

		// One tick, timed without the pushing.
		double Step() {
			Push();
			const auto began = TownClock::now();
			Systems.Tick(Store, 1.0f / 60.0f);
			// As a host does once it has sent the tick.
			Store.ClearChanges();
			return Milliseconds(began);
		}

		// Twenty crates knocked, one block in their place swapped for another.
		void Stir(uint32_t turn) {
			for (uint32_t index = 0; index < 20; ++index) {
				const size_t at =
					core::Random::Range(turn * 64 + index, 1, 0.0f, 1.0f) * float(Resting.size() - 1);
				SetLinearVelocity(Store, Resting[at], {0.0f, 1.0f, 0.0f});
			}
			for (uint32_t index = 0; index < 4; ++index) {
				const size_t at =
					core::Random::Range(turn * 64 + index, 2, 0.0f, 1.0f) * float(Anchored.size() - 1);
				const Vector3 place = Store.Get<scene::Transform>(Anchored[at])->Frame.Position;
				const Vector3 extent = Store.Get<scene::Collider>(Anchored[at])->Extent;
				Store.Destroy(Anchored[at]);
				Anchored[at] = Add(place, extent, false);
			}
		}

		template <class Before> void Tell(const char *label, uint32_t ticks, Before &&before) {
			std::vector<double> times;
			for (uint32_t tick = 0; tick < ticks; ++tick) {
				before(tick);
				times.push_back(Step());
			}
			std::sort(times.begin(), times.end());
			std::printf(
				"%zu parts, %s: tick %.3f ms median, %.3f ms at the 95th, %.3f ms at most over %u | %zu "
				"moving, %zu asleep, %zu static rebuilds\n",
				Parts,
				label,
				times[times.size() / 2],
				times[times.size() * 95 / 100],
				times.back(),
				ticks,
				World().DynamicColliders(),
				World().SleepingBodies(),
				size_t(World().StaticRebuilds())
			);
			std::fflush(stdout);
		}

		// What one query costs, each kind asked `count` times on this thread.
		void TellQueries() {
			constexpr uint32_t count = 20'000;
			const float half = float(Side) * 0.5f * PITCH;
			const auto place = [&](uint32_t index, uint32_t lane, float height) {
				return Vector3{
					core::Random::Range(index, lane, -half, half),
					height,
					core::Random::Range(index, lane + 1, -half, half)
				};
			};
			size_t met = 0;
			const auto time = [&](auto &&ask) {
				const auto began = TownClock::now();
				for (uint32_t index = 0; index < count; ++index)
					met += ask(index);
				return Milliseconds(began) * 1000.0 / count;
			};
			const double down = time([&](uint32_t index) {
				return Raycast(Store, {place(index, 1, 20.0f), {0, -1, 0}}, 40.0f, {}).has_value();
			});
			const double along = time([&](uint32_t index) {
				const float turn = core::Random::Range(index, 5, 0.0f, 6.28f);
				return Raycast(
						   Store, {place(index, 1, 2.2f), {std::cos(turn), 0, std::sin(turn)}}, 200.0f, {}
				)
					.has_value();
			});
			const double slanted = time([&](uint32_t index) {
				const float turn = core::Random::Range(index, 5, 0.0f, 6.28f);
				const Vector3 way = Vector3{std::cos(turn), -0.1f, std::sin(turn)}.Unit();
				return Raycast(Store, {place(index, 1, 10.0f), way}, 200.0f, {}).has_value();
			});
			scene::Collider ball;
			ball.Shape = scene::ShapeKind::Sphere;
			ball.Extent = {0.4f, 0.4f, 0.4f};
			const double swept = time([&](uint32_t index) {
				const float turn = core::Random::Range(index, 5, 0.0f, 6.28f);
				const Vector3 way = Vector3{std::cos(turn), -0.1f, std::sin(turn)} * 50.0f;
				return ShapeCast(Store, ball, CFrame{place(index, 1, 5.0f)}, way, {}).has_value();
			});
			std::array<Entity, 64> found;
			const double near = time([&](uint32_t index) {
				const Vector3 at = place(index, 1, 1.0f), reach{3, 3, 3};
				return OverlapBox(Store, {at - reach, at + reach}, {}, found).Written;
			});
			std::printf(
				"%zu parts, one query: ray down %.2f us, ray 200 m level %.2f us, ray 200 m slanted %.2f us, "
				"ball "
				"swept 50 m %.2f us, 6 m box %.2f us | %zu met\n",
				Parts,
				down,
				along,
				slanted,
				swept,
				near,
				met
			);
			const PhysicsMemoryStats memory = World().MemoryStats();
			std::printf(
				"%zu parts, memory: %.0f MB resident, %.0f bytes a part, of which physics %.0f\n",
				Parts,
				Bytes / 1e6,
				Bytes / double(Parts),
				double(memory.Total().RetainedBytes) / double(Parts)
			);
			std::fflush(stdout);
		}
	};
}

BENCH("MillionParts | 10,000 moving of 1,000,000", 1) {
	parallel::Jobs::Start(0);
	for (const size_t parts : {size_t(100'000), size_t(1'000'000)}) {
		auto town = std::make_unique<Town>(parts);
		for (int tick = 0; tick < 60; ++tick)
			town->Step();
		bench::PrintHookNumbers(town->Store, std::to_string(parts), [&](ecs::Store &) { town->Step(); });
		town->Tell("steady", 120, [](uint32_t) {});
		town->Tell("stirred", 120, [&](uint32_t tick) { town->Stir(tick); });
		bench::PrintHookNumbers(town->Store, std::to_string(parts) + " stirred", [&](ecs::Store &) {
			town->Stir(9999);
			town->Step();
		});
		town->TellQueries();
	}
}
