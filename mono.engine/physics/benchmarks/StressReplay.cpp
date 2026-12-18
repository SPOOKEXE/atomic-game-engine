// The `StressPhysics` demo's tray and 100,000 blocks, one moment at a time, or
// with `MONO_STRESS_REPLAY_SCENE=cube` the `Cube` demo's pit and 10,000 blocks.
//
// `MONO_STRESS_REPLAY_PARTIAL_SLEEP=1` lets still parts of a moving island sleep
// (`physics::SetSleepInMovingIslands`).
//
// The first run plays the scene and writes the bodies going into each moment to
// a file. A later run, of this build or another, starts from that file, so two
// builds time the same ticks and their hashes say whether they answer alike. The
// solver and the event list start without last tick's memory, which the warm
// ticks before the timed ones give back.

#include "HookNumbers.hpp"

#include <engine/core/FrameGraph.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Occupancy.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Solver.hpp>
#include <engine/physics/WorkBudget.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/testing/Bench.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

TEST_SUITE_ID("engine.physics.bench.stress-replay")

namespace stress_replay_bench {
	using engine::core::CFrame;
	using engine::core::FrameGraph;
	using engine::core::Vector3;
	using engine::ecs::Entity;
	using engine::ecs::Scheduler;
	using engine::ecs::Store;
	using engine::parallel::Jobs;
	using namespace engine;

	// `StressPhysics.luau`'s own figures.
	constexpr size_t BODIES = 100'000;
	constexpr size_t EDGE = 160;
	constexpr float SPACING = 1.5f;
	constexpr float SPAN = static_cast<float>(EDGE - 1) * SPACING;
	constexpr float TRAY = SPAN + 2.0f;
	constexpr float TILT = 0.105f;
	constexpr float RATE = 0.35f;
	constexpr float SETTLE_SECONDS = 8.0f;
	constexpr float TICK_SECONDS = 1.0f / 30.0f;

	// `Cube.luau`'s own figures: a lattice dropped into a pit that does not move.
	constexpr size_t CUBE_BODIES = 10'000;
	constexpr size_t CUBE_EDGE = 22;
	constexpr float CUBE_SPAN = static_cast<float>(CUBE_EDGE - 1) * SPACING;
	constexpr float CUBE_PIT = CUBE_SPAN + 2.0f;
	constexpr float CUBE_DROP = 6.0f;

	struct Moment {
		const char *Name;
		uint32_t Tick;
	};
	// Most of the lattice still in the air, the worst of the landing, and the
	// pile sliding for good.
	constexpr std::array<Moment, 3> MOMENTS{{{"falling", 40}, {"landing", 110}, {"churn", 380}}};
	// The cube landing, the heap at the demo's eighth second, and the heap later.
	constexpr std::array<Moment, 3> CUBE_MOMENTS{
		{{"cube-landing", 60}, {"cube-heap", 240}, {"cube-late", 450}}
	};

	bool CubeScene() {
		const char *scene = std::getenv("MONO_STRESS_REPLAY_SCENE");
		return scene != nullptr && std::string_view(scene) == "cube";
	}
	size_t BodyCount() {
		return CubeScene() ? CUBE_BODIES : BODIES;
	}

	// Ticks between health lines while the scene is played through.
	constexpr uint32_t HEALTH_TICKS = 20;

	size_t Option(const char *name, size_t fallback) {
		const char *value = std::getenv(name);
		return value != nullptr && *value != 0 ? static_cast<size_t>(std::strtoull(value, nullptr, 10))
											   : fallback;
	}

	struct Scene {
		std::unique_ptr<Store> World;
		std::unique_ptr<Scheduler> Systems;
		std::vector<Entity> Tray;
		std::vector<CFrame> Places;
		std::vector<Entity> Bodies;
		uint32_t Tick = 0;
	};

	// What a file holds: this, then one `Body` for each block.
	struct Header {
		uint64_t Magic = 0x53545245'53533031ull;
		uint64_t WindowTurn = 0;
		uint64_t RegionQuota = 0;
		uint32_t Tick = 0;
		uint32_t Count = 0;
	};
	// What a `Body` in a file is: fallen out of the world, asleep and so without
	// a `Motion`, or moving.
	constexpr uint32_t GONE = 0;
	constexpr uint32_t ASLEEP = 1;
	constexpr uint32_t MOVING = 2;
	struct Body {
		scene::Transform Place;
		scene::Motion Moving;
		uint32_t Kind = GONE;
	};
	static_assert(std::is_trivially_copyable_v<Body>);

	Entity AddPart(Store &store, const CFrame &place, const Vector3 &size) {
		const Entity part = store.Create();
		store.Set(part, scene::Transform{place});
		scene::Collider collider;
		collider.Extent = size * 0.5f;
		store.Set(part, collider);
		return part;
	}

	Scene Build() {
		Scene scene;
		scene.World = std::make_unique<Store>("physics.bench.stress-replay");
		scene.Systems = std::make_unique<Scheduler>();
		Store &store = *scene.World;
		physics::PreparePhysicsWorld(store);
		physics::RegisterPhysicsSystems(*scene.Systems);
		// Still parts of a moving heap may sleep. Play the scene again into its
		// own directory with this set: a moment saved without it holds no rest.
		if (Option("MONO_STRESS_REPLAY_PARTIAL_SLEEP", 0) != 0) physics::SetSleepInMovingIslands(store, true);
		store.SetResource(engine::scene::Gravity{});
		// Millions of work units a tick, to see the scene with nothing parked.
		if (const size_t millions = Option("MONO_STRESS_REPLAY_WORK", 0); millions != 0) {
			physics::PhysicsWorkLimits limits;
			limits.WorkPerTick = millions * 1'000'000;
			limits.MovingBodies = BodyCount();
			physics::SetPhysicsWorkLimits(store, limits);
		}
		engine::scene::RegisterGravitySystem(*scene.Systems);

		const auto piece = [&](const Vector3 &size, const Vector3 &at) {
			scene.Places.push_back(CFrame{at});
			scene.Tray.push_back(AddPart(store, scene.Places.back(), size));
		};
		const bool cube = CubeScene();
		// The cube's walls are 40 high and 2 thick, the tray's 30 and 2.
		const float tray = cube ? CUBE_PIT : TRAY, high = cube ? 40.0f : 30.0f;
		piece({tray, 2.0f, tray}, {0.0f, -0.99f, 0.0f});
		const float across = tray + 4.0f, out = (tray + 2.0f) * 0.5f;
		piece({2.0f, high, across}, {out, high * 0.5f, 0.0f});
		piece({2.0f, high, across}, {-out, high * 0.5f, 0.0f});
		piece({across, high, 2.0f}, {0.0f, high * 0.5f, out});
		piece({across, high, 2.0f}, {0.0f, high * 0.5f, -out});

		const size_t count = BodyCount(), edge = cube ? CUBE_EDGE : EDGE;
		const float span = cube ? CUBE_SPAN : SPAN, lift = cube ? CUBE_DROP + 0.5f : 8.5f;
		scene.Bodies.reserve(count);
		for (size_t index = 0; index < count; index++) {
			const size_t x = index % edge, z = index / edge % edge, y = index / (edge * edge);
			const Vector3 at{
				static_cast<float>(x) * SPACING - span * 0.5f,
				static_cast<float>(y) * SPACING + lift,
				static_cast<float>(z) * SPACING - span * 0.5f,
			};
			const Entity body = AddPart(store, CFrame{at}, {1.0f, 1.0f, 1.0f});
			store.Set(body, engine::scene::Motion{});
			store.Set(body, engine::scene::RigidBody{});
			store.Set(body, engine::scene::Simulated{});
			scene.Bodies.push_back(body);
		}
		return scene;
	}

	void Step(Scene &scene) {
		const float elapsed = static_cast<float>(scene.Tick) * TICK_SECONDS;
		const float lean = TILT * std::min(elapsed / SETTLE_SECONDS, 1.0f);
		const CFrame tray =
			CFrame::Angles(std::sin(elapsed * RATE) * lean, 0.0f, std::cos(elapsed * RATE * 0.7f) * lean);
		// The cube's pit stands still, and a pose written every tick would edit
		// the static set every tick.
		if (!CubeScene())
			for (size_t at = 0; at < scene.Tray.size(); at++)
				scene.World->Set(scene.Tray[at], engine::scene::Transform{tray * scene.Places[at]});
		scene.Systems->Tick(*scene.World, TICK_SECONDS);
		// As a host does once it has sent the tick.
		scene.World->ClearChanges();
		scene.Tick++;
		const physics::PhysicsWorkBudget *budget = physics::PhysicsWorkBudgetOf(*scene.World);
		if (budget == nullptr || budget->Blocked) throw std::runtime_error("stress replay: physics stopped");
	}

	void Write(const Scene &scene, const std::filesystem::path &path) {
		const physics::PhysicsWorkBudget &budget = *physics::PhysicsWorkBudgetOf(*scene.World);
		Header header;
		header.WindowTurn = budget.WindowTurn;
		header.RegionQuota = budget.RegionQuota;
		header.Tick = scene.Tick;
		header.Count = static_cast<uint32_t>(scene.Bodies.size());
		std::vector<Body> bodies;
		bodies.reserve(scene.Bodies.size());
		for (const Entity body : scene.Bodies) {
			Body &written = bodies.emplace_back();
			if (!scene.World->Alive(body)) continue;
			written.Place = *scene.World->Get<engine::scene::Transform>(body);
			written.Kind = ASLEEP;
			if (const auto *motion = scene.World->Get<engine::scene::Motion>(body)) {
				written.Moving = *motion;
				written.Kind = MOVING;
			}
		}
		std::ofstream file(path, std::ios::binary);
		file.write(reinterpret_cast<const char *>(&header), sizeof(header));
		file.write(
			reinterpret_cast<const char *>(bodies.data()),
			static_cast<std::streamsize>(bodies.size() * sizeof(Body))
		);
		if (!file) throw std::runtime_error("stress replay: could not write " + path.string());
	}

	void Read(Scene &scene, const std::filesystem::path &path) {
		std::ifstream file(path, std::ios::binary);
		Header header;
		std::vector<Body> bodies(scene.Bodies.size());
		file.read(reinterpret_cast<char *>(&header), sizeof(header));
		file.read(
			reinterpret_cast<char *>(bodies.data()),
			static_cast<std::streamsize>(bodies.size() * sizeof(Body))
		);
		if (!file || header.Magic != Header{}.Magic || header.Count != bodies.size())
			throw std::runtime_error("stress replay: " + path.string() + " is not from this scene");
		for (size_t at = 0; at < bodies.size(); at++) {
			if (bodies[at].Kind == GONE) {
				scene.World->Destroy(scene.Bodies[at]);
				continue;
			}
			scene.World->Set(scene.Bodies[at], bodies[at].Place);
			if (bodies[at].Kind == MOVING)
				scene.World->Set(scene.Bodies[at], bodies[at].Moving);
			else
				scene.World->Remove<engine::scene::Motion>(scene.Bodies[at]);
		}
		auto *budget = scene.World->ResourceMutable<physics::PhysicsWorkBudget>();
		budget->WindowTurn = header.WindowTurn;
		budget->RegionQuota = header.RegionQuota;
		scene.Tick = header.Tick;
	}

	engine::scene::Motion MotionOf(const Scene &scene, Entity body) {
		const auto *motion = scene.World->Get<engine::scene::Motion>(body);
		return motion == nullptr ? engine::scene::Motion{} : *motion;
	}

	// FNV-1a over every body, contact and event, word by word.
	uint64_t Hash(const Scene &scene) {
		uint64_t hash = 0xcbf29ce484222325ull;
		const auto word = [&](uint64_t value) { hash = (hash ^ value) * 0x100000001b3ull; };
		const auto number = [&](float value) {
			uint32_t bits = 0;
			std::memcpy(&bits, &value, sizeof(bits));
			word(bits);
		};
		const auto vector = [&](const Vector3 &value) {
			number(value.X);
			number(value.Y);
			number(value.Z);
		};
		for (const Entity body : scene.Bodies) {
			if (!scene.World->Alive(body)) continue;
			const CFrame &frame = scene.World->Get<engine::scene::Transform>(body)->Frame;
			const engine::scene::Motion motion = MotionOf(scene, body);
			vector(frame.Position);
			number(frame.QuaternionX);
			number(frame.QuaternionY);
			number(frame.QuaternionZ);
			number(frame.QuaternionW);
			vector(motion.Linear);
			vector(motion.Angular);
		}
		const auto &world = *scene.World->Resource<physics::PhysicsWorld>();
		for (const physics::ContactManifold &manifold : world.Manifolds()) {
			word(manifold.A.Id);
			word(manifold.B.Id);
			vector(manifold.Normal);
			for (size_t point = 0; point < manifold.PointCount; point++) {
				vector(manifold.Points[point].Position);
				number(manifold.Points[point].Penetration);
			}
		}
		for (const physics::ContactEvent &event : world.Events()) {
			word(event.A.Id);
			word(event.B.Id);
			word(static_cast<uint64_t>(event.Phase));
		}
		return hash;
	}

	// What the moment's contacts look like, from the records and the manifolds.
	void PrintFacts(Scene &scene) {
		physics::bench::PrintHookNumbers(*scene.World, "facts", [&](Store &) { Step(scene); });
		const auto &world = *scene.World->Resource<physics::PhysicsWorld>();
		std::map<uint64_t, uint32_t> touching;
		size_t points = 0;
		for (const physics::ContactManifold &manifold : world.Manifolds()) {
			touching[manifold.A.Id]++;
			touching[manifold.B.Id]++;
			points += manifold.PointCount;
		}
		for (const Entity piece : scene.Tray)
			touching.erase(piece.Id);
		std::array<size_t, 9> spread{};
		for (const auto &[body, count] : touching)
			spread[std::min<size_t>(count, spread.size() - 1)]++;
		std::vector<float> speeds;
		for (const Entity body : scene.Bodies)
			if (scene.World->Alive(body)) speeds.push_back(MotionOf(scene, body).Linear.Magnitude());
		std::sort(speeds.begin(), speeds.end());
		const physics::PhysicsWorkBudget &budget = *physics::PhysicsWorkBudgetOf(*scene.World);
		std::printf(
			"# facts · active %zu of %zu, quota %llu, work %llu, pairs %zu, manifolds %zu, points %zu, "
			"events "
			"%zu\n# facts · speed p50 %.2f p99 %.2f max %.2f, bodies by contacts 1 to 8 or more:",
			budget.Windowed ? budget.Active.size() : speeds.size(),
			speeds.size(),
			static_cast<unsigned long long>(budget.RegionQuota),
			static_cast<unsigned long long>(budget.Used),
			world.Pairs().size(),
			world.Manifolds().size(),
			points,
			world.Events().size(),
			static_cast<double>(speeds[speeds.size() / 2]),
			static_cast<double>(speeds[speeds.size() * 99 / 100]),
			static_cast<double>(speeds.back())
		);
		for (size_t count = 1; count < spread.size(); count++)
			std::printf(" %zu", spread[count]);
		std::printf("\n");
	}

	// Adds the last frame's spans to `totals`, a span inside its namesake once.
	void AddSpans(std::map<std::string, std::vector<double>> &totals, size_t tick) {
		const std::vector<core::FrameSpan> &spans = FrameGraph::Spans();
		std::map<std::string_view, double> sums;
		for (size_t at = 0; at < spans.size(); at++) {
			bool nested = false;
			for (uint32_t up = spans[at].Parent; up != FrameGraph::NO_PARENT && !nested;
				 up = spans[up].Parent)
				nested = spans[up].Name == spans[at].Name;
			if (!nested) sums[spans[at].Name] += static_cast<double>(spans[at].Milliseconds);
		}
		for (const auto &[name, milliseconds] : sums) {
			std::vector<double> &row = totals[std::string(name)];
			row.resize(tick + 1, 0.0);
			row[tick] = milliseconds;
		}
	}

	// One line of how the whole scene is doing: what the budget let move, and
	// whether the blocks are still in the tray.
	void PrintHealth(const Scene &scene, double milliseconds) {
		const physics::PhysicsWorkBudget &budget = *physics::PhysicsWorkBudgetOf(*scene.World);
		const auto &world = *scene.World->Resource<physics::PhysicsWorld>();
		size_t alive = 0, asleep = 0, below = 0, fast = 0;
		float fastest = 0.0f;
		for (const Entity body : scene.Bodies) {
			if (!scene.World->Alive(body)) continue;
			alive++;
			const auto *motion = scene.World->Get<engine::scene::Motion>(body);
			asleep += motion == nullptr ? 1 : 0;
			const float speed = motion == nullptr ? 0.0f : motion->Linear.Magnitude();
			fast += speed > 30.0f ? 1 : 0;
			if (!(speed <= fastest)) fastest = speed;
			below += scene.World->Get<engine::scene::Transform>(body)->Frame.Position.Y < -20.0f ? 1 : 0;
		}
		std::printf(
			"# health · tick %u, %.1f ms, alive %zu, active %zu, asleep %zu, below the tray %zu, over 30 m/s "
			"%zu, "
			"fastest %g, quota %llu, work %llu, manifolds %zu\n",
			scene.Tick,
			milliseconds,
			alive,
			budget.Windowed ? budget.Active.size() : alive - asleep,
			asleep,
			below,
			fast,
			static_cast<double>(fastest),
			static_cast<unsigned long long>(budget.RegionQuota),
			static_cast<unsigned long long>(budget.Used),
			world.Manifolds().size()
		);
	}

	void Replay(const Moment &moment, const std::filesystem::path &path) {
		const size_t repeats = std::max<size_t>(Option("MONO_STRESS_REPLAY_REPEATS", 5), 1);
		const size_t ticks = std::max<size_t>(Option("MONO_STRESS_REPLAY_TICKS", 4), 1);
		const size_t warm = Option("MONO_STRESS_REPLAY_WARM", 3);
		std::map<std::string, std::vector<double>> spans;
		std::vector<double> walls;
		uint64_t hash = 0;
		std::string occupancy;
		Scene scene;
		for (size_t repeat = 0; repeat < repeats; repeat++) {
			scene = Build();
			Read(scene, path);
			for (size_t tick = 0; tick < warm; tick++)
				Step(scene);
			// Counted over the last repeat alone.
			if (repeat + 1 == repeats) parallel::SetOccupancyTracking(true);
			for (size_t tick = 0; tick < ticks; tick++) {
				FrameGraph::BeginFrame();
				const auto started = std::chrono::steady_clock::now();
				Step(scene);
				const std::chrono::duration<double, std::milli> spent =
					std::chrono::steady_clock::now() - started;
				FrameGraph::EndFrame();
				walls.push_back(spent.count());
				AddSpans(spans, walls.size() - 1);
			}
			if (repeat + 1 == repeats) occupancy = parallel::OccupancyTable(24, static_cast<double>(ticks));
			parallel::SetOccupancyTracking(false);
			const uint64_t found = Hash(scene);
			if (repeat != 0 && found != hash) std::printf("# NOT REPEATABLE\n");
			hash = found;
		}
		std::printf(
			"\nstress-replay %s hash %016llx ticks %zu repeats %zu\n",
			moment.Name,
			static_cast<unsigned long long>(hash),
			ticks,
			repeats
		);
		const auto line = [&](const std::string &name, std::vector<double> values) {
			values.resize(walls.size(), 0.0);
			std::sort(values.begin(), values.end());
			std::printf(
				"stress-replay %s %-32s min %8.3f p50 %8.3f max %8.3f\n",
				moment.Name,
				name.c_str(),
				values.front(),
				values[values.size() / 2],
				values.back()
			);
		};
		line("tick", walls);
		std::vector<std::pair<double, std::string>> order;
		for (const auto &[name, values] : spans) {
			double sum = 0.0;
			for (const double value : values)
				sum += value;
			order.emplace_back(-sum, name);
		}
		std::sort(order.begin(), order.end());
		for (const auto &[sum, name] : order)
			if (-sum >= 0.1 * static_cast<double>(walls.size())) line(name, spans[name]);
		if (Option("MONO_STRESS_REPLAY_FACTS", 1) == 0) return;
		PrintFacts(scene);
		std::printf("%s", occupancy.c_str());
	}
}

using namespace stress_replay_bench;

BENCH("StressPhysics moments replayed (MONO_STRESS_REPLAY=directory)", 1) {
	const char *directory = std::getenv("MONO_STRESS_REPLAY");
	if (directory == nullptr || *directory == 0) return;
	const char *only = std::getenv("MONO_STRESS_REPLAY_ONLY");
	Jobs::Start(static_cast<unsigned>(Option("MONO_STRESS_REPLAY_WORKERS", 0)));
	const auto path = [&](const Moment &moment) {
		return std::filesystem::path(directory) / (std::string(moment.Name) + ".stress");
	};

	std::filesystem::create_directories(directory);
	const std::array<Moment, 3> &moments = CubeScene() ? CUBE_MOMENTS : MOMENTS;
	if (std::any_of(moments.begin(), moments.end(), [&](const Moment &moment) {
			return !std::filesystem::exists(path(moment));
		})) {
		Scene scene = Build();
		for (const Moment &moment : moments) {
			while (scene.Tick < moment.Tick) {
				const auto started = std::chrono::steady_clock::now();
				Step(scene);
				const std::chrono::duration<double, std::milli> spent =
					std::chrono::steady_clock::now() - started;
				if (scene.Tick % HEALTH_TICKS == 0) PrintHealth(scene, spent.count());
			}
			Write(scene, path(moment));
		}
	}
	FrameGraph::SetEnabled(true);
	for (const Moment &moment : moments)
		if (only == nullptr || *only == 0 || std::string_view(only) == moment.Name)
			Replay(moment, path(moment));
	FrameGraph::SetEnabled(false);
	Jobs::Stop();
}
