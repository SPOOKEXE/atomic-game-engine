// One character move: `physics::MoveCharacter` standing still, which sweeps the
// capsule down onto whatever is under it, and walking over fine terrain.
#include <engine/collision/TriangleMesh.hpp>
#include <engine/core/HeapProfile.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/MoveCharacter.hpp>
#include <engine/physics/PhysicsWorld.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/testing/Bench.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.physics.bench.characterqueries")
TEST_DEPENDS("engine.physics.movecharacter")
TEST_DEPENDS("engine.physics.query")

namespace {
	using namespace engine;
	using Clock = std::chrono::steady_clock;
	constexpr size_t CALLS = 64, CAPACITY = 512;
	void Require(bool okay, const char *message) {
		if (!okay) throw std::runtime_error(message);
	}
	bool Flag(const char *name) {
		const char *raw = std::getenv(name);
		if (!raw) return false;
		const std::string_view value(raw);
		Require(value == "0" || value == "1", "character query flags require 0 or 1");
		return value == "1";
	}
	size_t Option(const char *name, size_t fallback, size_t low, size_t high) {
		const char *raw = std::getenv(name);
		if (!raw) return fallback;
		const std::string_view value(raw);
		size_t number = 0;
		const auto result = std::from_chars(value.data(), value.data() + value.size(), number);
		Require(
			result.ec == std::errc{} && result.ptr == value.data() + value.size() && number >= low &&
				number <= high,
			"character query option outside bounded range"
		);
		return number;
	}
	enum class Kind { Ground, GroundMiss, GroundTrigger, TerrainStand, TerrainWalk };
	bool OnTerrain(Kind kind) {
		return kind == Kind::TerrainStand || kind == Kind::TerrainWalk;
	}
	const char *NameOf(Kind kind) {
		switch (kind) {
		case Kind::Ground:
			return "character_floor";
		case Kind::GroundMiss:
			return "character_no_floor";
		case Kind::GroundTrigger:
			return "character_trigger_not_floor";
		case Kind::TerrainStand:
			return "character_stands_on_terrain";
		case Kind::TerrainWalk:
			return "character_walks_on_terrain";
		}
		throw std::runtime_error("unknown character query row");
	}
	struct Fixture {
		ecs::Store Store{"bench.character.queries"};
		ecs::Entity Subject, Humanoid;
		// What the character stood on before the move, so that the move looks for it. Null without a floor.
		ecs::Entity Floor;
		core::Vector3 Velocity;
		size_t Obstacles = 0;
		Kind Scenario;
		Fixture(size_t obstacles, Kind kind) : Scenario(kind) {
			scene::RegisterSceneClasses();
			scene::InstallServices(Store);
			physics::PreparePhysicsWorld(Store, 4);
			scene::PartDesc body;
			body.Simulated = false;
			body.Size = {1, 2, 1};
			body.Frame.Position = {0, 1.05f, 0};
			Subject = scene::MakePart(Store, body);
			Store.SetParent(Subject, scene::WorkspaceOf(Store));
			Humanoid = Store.CreateInstance(scene::HumanoidClass(), "Steering");
			auto humanoid = *Store.Get<scene::Humanoid>(Humanoid);
			humanoid.RootPart = Subject;
			humanoid.Enabled = true;
			Store.Set(Humanoid, humanoid);
			if (OnTerrain(kind)) {
				// The size of a player's capsule, a little over the ground.
				auto capsule = *Store.Get<scene::Collider>(Subject);
				capsule.Shape = scene::ShapeKind::Capsule;
				capsule.Extent = {1.0f, 1.5f, 1.0f};
				Store.Set(Subject, capsule);
				Store.Set(Subject, scene::Transform{core::CFrame({0, 2.8f, 0})});
				if (kind == Kind::TerrainWalk) Velocity = {8, 0, 3};
				Floor = Terrain();
			} else if (kind != Kind::GroundMiss) {
				Floor = Box(core::CFrame({0, -1, 0}), {4, 2, 4});
				if (kind == Kind::GroundTrigger) {
					auto collider = *Store.Get<scene::Collider>(Floor);
					collider.Trigger = true;
					Store.Set(Floor, collider);
				}
			}
			Require(Obstacles <= obstacles, "character query fixture exceeds obstacle budget");
			while (Obstacles < obstacles) {
				const size_t index = Obstacles;
				auto pose = core::CFrame::Angles(.2f, .3f, -.1f);
				pose.Position = {256 + float(index % 128) * 8, 30, 256 + float(index / 128) * 8};
				const auto entity = Box(pose, {1, 1, 1});
				if (index % 4 == 0) Store.Set(entity, scene::Motion{});
			}
			physics::SyncBroadphase(Store);
		}
		// A rolling slope of half metre cells, which puts dozens of triangles in the box
		// round a character.
		ecs::Entity Terrain() {
			constexpr uint32_t CELLS = 64;
			std::vector<core::Vector3> points;
			std::vector<uint32_t> indices;
			for (uint32_t z = 0; z <= CELLS; ++z)
				for (uint32_t x = 0; x <= CELLS; ++x) {
					const float atX = 0.5f * float(x) - 16.0f, atZ = 0.5f * float(z) - 16.0f;
					points.push_back(
						{atX, 0.35f * atX + 0.1f * std::sin(atX * 1.3f) * std::cos(atZ * 0.9f), atZ}
					);
				}
			const auto at = [](uint32_t x, uint32_t z) { return z * (CELLS + 1) + x; };
			for (uint32_t z = 0; z < CELLS; ++z)
				for (uint32_t x = 0; x < CELLS; ++x)
					for (const uint32_t index :
						 {at(x, z), at(x, z + 1), at(x + 1, z), at(x + 1, z), at(x, z + 1), at(x + 1, z + 1)})
						indices.push_back(index);
			const core::Name name("bench.character.terrain");
			scene::CollisionShapes shapes;
			shapes.SetMesh(name, collision::BuildTriangleMesh(points, indices));
			Store.SetResource(std::move(shapes));
			const auto entity = Store.Create();
			Store.Set(entity, scene::Transform{});
			scene::Collider collider;
			collider.Shape = scene::ShapeKind::Mesh;
			collider.Geometry = name;
			collider.Extent = {16.0f, 8.0f, 16.0f};
			Store.Set(entity, collider);
			Store.SetParent(entity, scene::WorkspaceOf(Store));
			return entity;
		}
		ecs::Entity Box(const core::CFrame &frame, core::Vector3 size) {
			scene::PartDesc desc;
			desc.Frame = frame;
			desc.Size = size;
			desc.Simulated = false;
			const auto entity = scene::MakePart(Store, desc);
			Store.SetParent(entity, scene::WorkspaceOf(Store));
			++Obstacles;
			return entity;
		}
		void Verify(const physics::CharacterMoveResult &move) const {
			Require(move.Complete, "grounding caller missed part of the world");
			Require(
				move.Grounded == (Scenario == Kind::Ground || OnTerrain(Scenario)),
				"character analytic grounded state differs"
			);
		}
	};
	struct Report {
		Kind Scenario = Kind::Ground;
		size_t Obstacles = 0, Colliders = 0, Trials = 0, Warmups = 0;
		bool Memory = false, Heap = false;
		std::array<uint64_t, CAPACITY> Samples{};
		uint64_t CallerCalls = 0, TestedHumanoids = 0, AllocatedBytes = 0, AllocatedBlocks = 0;
		core::HeapTotals LastHeap;
		physics::PhysicsMemoryStats LastPhysics;
	};
	std::vector<Report> Latest;
	void Print() {
		for (const auto &report : Latest) {
			std::cout << "character-queries row=" << NameOf(report.Scenario)
					  << " obstacles=" << report.Obstacles << " total_colliders=" << report.Colliders
					  << " samples=" << report.Trials << " warmups=" << report.Warmups
					  << " actual_caller_calls=" << report.CallerCalls
					  << " actual_humanoids_tested=" << report.TestedHumanoids
					  << " underlying_ray_calls=unavailable setup_oracles=excluded"
					  << " heap_compiled=" << report.Heap
					  << " timing_valid=" << (!report.Memory && !report.Heap) << " measurement_mode="
					  << (report.Memory ? "memory_diagnostic"
						  : report.Heap ? "heap_instrumented_latency"
										: "heap_off_latency");
			if (report.Memory) {
				if (report.Heap)
					std::cout << " allocated_bytes=" << report.AllocatedBytes
							  << " allocated_blocks=" << report.AllocatedBlocks
							  << " process_live_bytes=" << report.LastHeap.LiveBytes
							  << " process_live_blocks=" << report.LastHeap.LiveBlocks
							  << " process_lifetime_peak_bytes=" << report.LastHeap.PeakBytes
							  << " profiler_overhead_bytes=" << report.LastHeap.OverheadBytes;
				else
					std::cout
						<< " allocated_bytes=unavailable allocated_blocks=unavailable "
						   "process_live_bytes=unavailable process_live_blocks=unavailable "
						   "process_lifetime_peak_bytes=unavailable profiler_overhead_bytes=unavailable";
				const auto bytes = report.LastPhysics.Total();
				std::cout << " physics_live_bytes=" << bytes.LiveBytes
						  << " physics_retained_bytes=" << bytes.RetainedBytes
						  << " physics_scope=world_containers_excludes_ecs_geometry "
							 "heap_scope=sum_measured_windows\n";
				continue;
			}
			auto times = report.Samples;
			std::sort(times.begin(), times.begin() + report.Trials);
			const auto rank = [&](size_t p) { return times[(report.Trials * p + 99) / 100 - 1]; };
			double total = 0;
			for (size_t i = 0; i < report.Trials; ++i)
				total += double(report.Samples[i]);
			std::cout << " batch_p50_ns=" << rank(50) << " batch_p95_ns=" << rank(95)
					  << " batch_p99_ns=" << rank(99) << " batch_max_ns=" << times[report.Trials - 1]
					  << " derived_mean_ns_per_caller=" << total / double(report.CallerCalls)
					  << " quantile=nearest_rank individual_caller_tails=not_measured tail_status="
					  << (report.Trials >= 100 ? "at_least100" : "insufficient_below100") << '\n';
		}
	}
	void Measure(size_t obstacles, Kind kind, size_t trials, size_t warmups, bool memory) {
		Fixture fixture(obstacles, kind);
		Report report;
		report.Scenario = kind;
		report.Obstacles = obstacles;
		report.Trials = trials;
		report.Warmups = warmups;
		report.Memory = memory;
		report.Heap = core::HeapProfile::IsCompiledIn();
		const auto *world = fixture.Store.Resource<physics::PhysicsWorld>();
		report.Colliders = world->StaticColliders() + world->DynamicColliders();
		physics::CharacterMoveParams params;
		params.GroundEntity = fixture.Floor;
		std::array<physics::CharacterMoveResult, CALLS> moves{};
		const auto call = [&] {
			for (size_t index = 0; index < CALLS; ++index)
				moves[index] = physics::MoveCharacter(
					fixture.Store,
					fixture.Subject,
					*fixture.Store.Get<scene::Collider>(fixture.Subject),
					fixture.Store.Get<scene::Transform>(fixture.Subject)->Frame,
					fixture.Velocity,
					1.0f / 60.0f,
					params
				);
		};
		call();
		for (const auto &move : moves)
			fixture.Verify(move);
		for (size_t sample = 0; sample < trials + warmups; ++sample) {
			core::HeapTotals before;
			if (memory && report.Heap) before = core::HeapProfile::Totals();
			const auto begin = Clock::now();
			call();
			const auto elapsed =
				std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - begin).count();
			core::HeapTotals after;
			if (memory && report.Heap) after = core::HeapProfile::Totals();
			for (const auto &move : moves)
				fixture.Verify(move);
			if (sample < warmups) continue;
			report.Samples[sample - warmups] = static_cast<uint64_t>(elapsed);
			report.CallerCalls += CALLS;
			report.TestedHumanoids += CALLS;
			if (memory && report.Heap) {
				Require(
					before.DroppedScopes == after.DroppedScopes, "character benchmark heap scopes dropped"
				);
				report.AllocatedBytes += after.TotalBytes - before.TotalBytes;
				report.AllocatedBlocks += after.TotalBlocks - before.TotalBlocks;
				report.LastHeap = after;
			}
			report.LastPhysics = world->MemoryStats();
		}
		Latest.push_back(report);
	}
	void Run() {
		const bool enabled = Flag("MONO_CHARACTER_QUERIES_BENCH"),
				   memory = Flag("MONO_CHARACTER_QUERIES_MEMORY");
		if (!enabled) {
			std::cout << "character-queries skipped=opt_in_required\n";
			return;
		}
		const size_t trials = Option("MONO_CHARACTER_QUERIES_TRIALS", 101, 1, CAPACITY),
					 warmups = Option("MONO_CHARACTER_QUERIES_WARMUPS", 3, 0, 32);
		static const bool registered = [] {
			Require(std::atexit(Print) == 0, "character report registration failed");
			return true;
		}();
		(void)registered;
		Latest.clear();
		Latest.reserve(8);
		for (size_t count : {0u, 8u, 1024u, 8192u}) {
			Measure(count, count ? Kind::Ground : Kind::GroundMiss, trials, warmups, memory);
			if (count == 8192)
				for (const auto kind : {Kind::GroundMiss, Kind::GroundTrigger})
					Measure(count, kind, trials, warmups, memory);
		}
		for (const auto kind : {Kind::TerrainStand, Kind::TerrainWalk})
			Measure(1024, kind, trials, warmups, memory);
	}
}

BENCH("Character queries | real grounding caller", 1) {
	Run();
}
