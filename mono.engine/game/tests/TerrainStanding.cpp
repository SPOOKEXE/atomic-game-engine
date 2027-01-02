// Somebody on smooth ground stands on it: where they appear, while it is dug and
// built round them, when it closes over them, and when physics puts its bakes off. A loose
// thing beside a lone camera does too, however busy the machine is.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/WorkBudget.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/RoundGround.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.game.terrainstanding")
TEST_DEPENDS("engine.game.charactercontroller")

using namespace engine;
using core::CFrame;
using core::Vector3;
using ecs::Entity;

namespace {
	float Rolling(uint64_t, double x, double z) {
		return float(std::sin(x * 0.03) * std::cos(z * 0.025));
	}

	struct GroundWorld {
		ecs::Store Store{"terrain-standing"};
		ecs::Scheduler Systems;
		std::shared_ptr<script::Runtime> Runtime;
		std::vector<Entity> Roots;

		GroundWorld() {
			game::RegisterGameClasses();
			scene::RegisterTerrainGenerator(core::Name("terrain_standing.Rolling"), Rolling);
			scene::InstallServices(Store);
			Store.SetResource(script::SourceCache{});
			REQUIRE(script::InstallDefaultPlayerScripts(Store) != ecs::NULL_ENTITY);
			physics::PreparePhysicsWorld(Store);
			scene::RegisterTerrainSystem(Systems);
			physics::RegisterPhysicsSystems(Systems);
			physics::RegisterCharacterSystems(Systems);
			script::RuntimeLimits limits;
			limits.Role = script::HostRole::OfServer();
			std::string error;
			Runtime = game::StartWorldScripts(Store, Systems, limits, error);
			INFO(error);
			REQUIRE(Runtime != nullptr);
			const Entity terrain = scene::TerrainInstanceOf(Store);
			auto &recipe = *Store.GetMutable<scene::Terrain>(terrain);
			recipe.Generator = core::Name("terrain_standing.Rolling");
			recipe.VerticalExtent = 9.0f;
			recipe.ViewDistance = 24.0f;
			recipe.Enabled = true;
			Store.GetMutable<scene::SmoothTerrain>(terrain)->Smooth = true;
		}

		// The top of the ground there.
		float Ground(float x, float z) {
			scene::TerrainFooting footing;
			REQUIRE(scene::TerrainFootingAt(scene::TerrainSnapshotOf(Store), x, z, footing));
			return float(footing.Height);
		}

		void Join(float x, float z) {
			scene::CharacterDesc desc;
			desc.Frame = CFrame(Vector3{x, Ground(x, z) + 0.2f, z});
			desc.Name = "Walker";
			const Entity model = scene::MakeCharacter(Store, desc);
			REQUIRE(model != ecs::NULL_ENTITY);
			const Entity player = scene::AddPlayer(Store, "Walker" + std::to_string(Roots.size()));
			REQUIRE(scene::AddRosterCharacter(Store, player, model));
			Roots.push_back(Store.Get<scene::Character>(model)->Root);
		}

		// How far the feet are above the ground under them.
		float Above(size_t walker) {
			const auto &collider = *Store.Get<scene::Collider>(Roots[walker]);
			const Vector3 at = Store.Get<scene::Transform>(Roots[walker])->Frame.Position;
			const float half =
				collider.Extent.Y + (collider.Shape == scene::ShapeKind::Capsule ? collider.Extent.X : 0.0f);
			return at.Y - half - Ground(at.X, at.Z);
		}

		void Edit(scene::TerrainEditKind kind, const Vector3 &at, float size) {
			REQUIRE(
				scene::EditTerrain(
					Store,
					{.Kind = kind, .Centre = {at.X, at.Y, at.Z}, .Extent = {size, size, size}, .Blend = 1.0f}
				)
			);
		}

		void Tick(int count = 1) {
			for (int tick = 0; tick < count; ++tick)
				Systems.Tick(Store, 1.0f / 60.0f);
		}
	};
}

TEST_CASE("nobody falls through ground whose collider is being made", "[game][terrain]") {
	const bool putOff = GENERATE(false, true);
	INFO("bakes put off: " << putOff);
	GroundWorld world;
	// More than a tick's worth of squares, each with somebody on it from the start.
	constexpr size_t WALKERS = 7;
	for (size_t walker = 0; walker < WALKERS; ++walker)
		world.Join(float(walker) * 700.0f + 5.0f, float(walker) * 90.0f);
	std::array<float, WALKERS> lowest{};
	const auto watch = [&](int ticks) {
		for (int tick = 0; tick < ticks; ++tick) {
			world.Tick();
			for (size_t walker = 0; walker < WALKERS; ++walker)
				lowest[walker] = std::min(lowest[walker], world.Above(walker));
		}
	};
	watch(60);
	for (size_t walker = 0; walker < WALKERS; ++walker) {
		INFO("walker " << walker);
		CHECK(lowest[walker] > -0.35f);
	}

	if (putOff) {
		// Room for about one square a tick, where the ground makes two.
		physics::PhysicsWorkLimits limits;
		limits.WorkPerTick = 130'000;
		physics::SetPhysicsWorkLimits(world.Store, limits);
	}
	// Dug and built beside everybody, so the ground they stand on is made again all
	// the time.
	lowest.fill(0.0f);
	std::array<Vector3, WALKERS> stand;
	for (size_t walker = 0; walker < WALKERS; ++walker)
		stand[walker] = world.Store.Get<scene::Transform>(world.Roots[walker])->Frame.Position;
	for (int round = 0; round < 12; ++round) {
		const float turn = float(round) * 0.7f;
		for (const Vector3 &at : stand)
			world.Edit(
				round % 2 == 0 ? scene::TerrainEditKind::Subtract : scene::TerrainEditKind::Add,
				at + Vector3{std::cos(turn) * 6.5f, -2.0f, std::sin(turn) * 6.5f},
				2.0f
			);
		watch(6);
	}
	for (size_t walker = 0; walker < WALKERS; ++walker) {
		INFO("walker " << walker);
		CHECK(lowest[walker] > -0.35f);
	}

	// Dug away under the feet: down to the new ground, and no further.
	lowest.fill(0.0f);
	const Vector3 feet = world.Store.Get<scene::Transform>(world.Roots[0])->Frame.Position;
	const float before = world.Ground(feet.X, feet.Z);
	world.Edit(scene::TerrainEditKind::Subtract, {feet.X, before, feet.Z}, 4.0f);
	CHECK(world.Ground(feet.X, feet.Z) < before - 3.0f);
	watch(120);
	CHECK(lowest[0] > -0.35f);
	CHECK(world.Above(0) < 0.6f);

	// Closed over the head: up on top of it.
	const Vector3 now = world.Store.Get<scene::Transform>(world.Roots[0])->Frame.Position;
	world.Edit(scene::TerrainEditKind::Add, now, 6.0f);
	const float top = world.Ground(now.X, now.Z);
	CHECK(top > now.Y + 4.0f);
	world.Tick(120);
	CHECK(world.Above(0) > -0.35f);
	CHECK(world.Above(0) < 0.6f);
	CHECK(world.Store.Get<scene::Transform>(world.Roots[0])->Frame.Position.Y > now.Y + 3.0f);
}

namespace {
	// Keeps every worker busy until it is told otherwise.
	struct Occupied {
		Occupied() {
			const size_t workers = parallel::Jobs::WorkerCount();
			for (size_t worker = 0; worker < workers; ++worker)
				(void)Scope.Start("occupied", [this] {
					++Begun;
					while (!Free.load())
						std::this_thread::sleep_for(std::chrono::microseconds(200));
				});
			const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(2);
			while (Begun.load() < workers && std::chrono::steady_clock::now() < end)
				std::this_thread::yield();
		}
		~Occupied() {
			Free = true;
		}
		std::atomic<size_t> Begun = 0;
		std::atomic<bool> Free = false;
		parallel::TaskScope Scope{"occupied", parallel::TaskLane::Background};
	};
}

TEST_CASE(
	"a loose thing beside a lone camera comes to rest in one place, however late the ground is",
	"[game][terrain]"
) {
	const bool round = GENERATE(true, false);
	INFO("round: " << round);
	const bool idle = parallel::Jobs::WorkerCount() == 0;
	if (idle) parallel::Jobs::Start(4);
	constexpr float BALL = 0.5f;
	// @param busy   For how many ticks no other thread does anything for the ground.
	// @param leaves Whether the camera goes off for a second, so that the ground goes too.
	const auto drop = [&](int busy, bool leaves) {
		game::RegisterGameClasses();
		scene::RegisterTerrainGenerator(core::Name("terrain_standing.Rolling"), Rolling);
		ecs::Store store{"terrain-dropped"};
		ecs::Scheduler systems;
		const Entity workspace = scene::InstallServices(store);
		physics::PreparePhysicsWorld(store);
		scene::PrepareGravity(store);
		scene::RegisterTerrainSystem(systems);
		physics::RegisterPhysicsSystems(systems);
		scene::RegisterGravitySystem(systems);
		const Entity terrain = scene::TerrainInstanceOf(store);
		auto &recipe = *store.GetMutable<scene::Terrain>(terrain);
		recipe.ViewDistance = 128.0f;
		store.GetMutable<scene::SmoothTerrain>(terrain)->Smooth = true;
		if (round) {
			scene::TerrainPlanet planet;
			planet.Position = {100.0f, -200.0f, 300.0f};
			planet.Radius = 3'000.0f;
			planet.Relief = 40.0f;
			const Entity body = store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Ball");
			store.Set(body, planet);
			REQUIRE(store.SetParent(body, terrain));
		} else {
			recipe.Generator = core::Name("terrain_standing.Rolling");
			recipe.VerticalExtent = 9.0f;
			recipe.Enabled = true;
		}
		// Off the axes on a planet, so its cubes lie aslant.
		const scene::PlanetPlace out{0.48, 0.64, -0.6}, beside{0.8, -0.6, 0.0};
		const auto above = [&](double metres, double along) {
			if (!round) return Vector3{float(along), Rolling(0, along, 0.0) * 9.0f + float(metres), 0.0f};
			scene::PlanetPlace way{};
			double length = 0.0;
			for (size_t axis = 0; axis < 3; ++axis) {
				way[axis] = out[axis] * 3'000.0 + beside[axis] * along;
				length += way[axis] * way[axis];
			}
			length = std::sqrt(length);
			for (double &part : way)
				part /= length;
			const auto ground = scene::TerrainSnapshotOf(store).Round;
			REQUIRE(ground != nullptr);
			const double high = 3'000.0 + ground->Bodies()[0].Land->HeightAt(way) + metres;
			return Vector3{
				float(100.0 + way[0] * high), float(-200.0 + way[1] * high), float(300.0 + way[2] * high)
			};
		};
		const Entity eye = store.CreateInstance(ecs::Classes::Find(core::Name("Camera")), "Eye");
		REQUIRE(store.SetParent(eye, workspace));
		store.GetMutable<scene::Transform>(eye)->Frame = CFrame(above(12.0, 0.0));
		store.SetResource(scene::ActiveCamera{eye});
		std::vector<Entity> balls;
		for (const double along : {4.0, 60.0, 110.0}) {
			scene::PartDesc desc;
			desc.Frame = CFrame(above(along == 60.0 ? 25.0 : 3.0, along));
			desc.Size = Vector3{BALL * 2, BALL * 2, BALL * 2};
			desc.Shape = scene::ShapeKind::Sphere;
			desc.Simulated = true;
			balls.push_back(scene::MakePart(store, desc));
			REQUIRE(store.SetParent(balls.back(), workspace));
		}
		// One of them flies from cube to cube.
		REQUIRE(physics::SetLinearVelocity(store, balls[1], Vector3{-18.0f, 0.0f, 9.0f}));

		std::vector<Vector3> path;
		{
			auto occupied = std::make_unique<Occupied>();
			for (int tick = 0; tick < 360; ++tick) {
				if (tick == busy) occupied.reset();
				if (leaves && (tick == 60 || tick == 120))
					store.GetMutable<scene::Transform>(eye)->Frame =
						CFrame(above(12.0, tick == 60 ? 900.0 : 0.0));
				systems.Tick(store, 1.0f / 60.0f);
				for (const Entity ball : balls)
					path.push_back(store.Get<scene::Transform>(ball)->Frame.Position);
			}
		}
		if (leaves) return path;
		// None is under the ground, and each is on it.
		const scene::TerrainSnapshot ground = scene::TerrainSnapshotOf(store);
		for (size_t ball = 0; ball < balls.size(); ++ball) {
			const Vector3 at = path[path.size() - balls.size() + ball];
			INFO("ball " << ball << ", late for " << busy);
			CHECK(std::abs(scene::TerrainDistanceAt(ground.Field(), {at.X, at.Y, at.Z}) - BALL) < 0.3f);
		}
		return path;
	};
	for (const bool leaves : {false, true}) {
		INFO("the camera leaves: " << leaves);
		const std::vector<Vector3> first = drop(0, leaves);
		CHECK((drop(leaves ? 90 : 300, leaves) == first));
	}
	if (idle) parallel::Jobs::Stop();
}
