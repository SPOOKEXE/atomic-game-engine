// What is near a planet while its map is on its way: nothing there decides anything. Bodies and
// characters are held and end where they would have ended with the map there from the start, a
// question about the ground has no answer, and a map that never comes lets go on the ball of noise.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/PackagedContent.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Constraints.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetWait.hpp>
#include <engine/scene/streaming/CellSimulation.hpp>
#include <engine/scene/terrain/RoundGround.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/water/RoundWater.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.game.planetmapwait")
TEST_DEPENDS("engine.game.terrainstanding")
TEST_DEPENDS("engine.game.roundcharacters")

using namespace engine;
using core::CFrame;
using core::Vector3;
using ecs::Entity;

namespace {
	constexpr float TICK = 1.0f / 60.0f;
	const scene::PlanetPlace MIDDLE{100.0, -200.0, 300.0};
	// Off the axes, so its cubes lie aslant.
	const scene::PlanetPlace OUT{0.48, 0.64, -0.6}, BESIDE{0.8, -0.6, 0.0};

	core::Name MapName() {
		return core::Name("planets/waited.planet");
	}

	// Land that lies nowhere as the ball of noise does.
	std::shared_ptr<const scene::PlanetMap> Hills() {
		const scene::PlanetMapAbout about{
			.Side = scene::PLANET_MAP_SIDE[0],
			.Seed = 9,
			.Radius = 3'000.0f,
			.Lowest = -50.0f,
			.Highest = 250.0f
		};
		std::vector<scene::PlanetCell> cells(size_t(6) * about.Side * about.Side);
		for (size_t cell = 0; cell < cells.size(); ++cell)
			cells[cell].Height = uint16_t(40'000 + 1'000 * ((cell / 7 + cell / about.Side / 5) % 3));
		return scene::PlanetMap::Make(about, std::move(cells));
	}

	scene::TerrainPlanet Planet() {
		scene::TerrainPlanet planet;
		planet.Map = MapName();
		planet.Position = {float(MIDDLE[0]), float(MIDDLE[1]), float(MIDDLE[2])};
		planet.Radius = 3'000.0f;
		planet.Relief = 40.0f;
		planet.HasSea = false;
		return planet;
	}

	// A place some metres over the land, `along` metres to a side of where all begins.
	Vector3 Over(const scene::PlanetGround &land, double metres, double along) {
		scene::PlanetPlace way{};
		double length = 0.0;
		for (size_t axis = 0; axis < 3; ++axis) {
			way[axis] = OUT[axis] * 3'000.0 + BESIDE[axis] * along;
			length += way[axis] * way[axis];
		}
		for (double &part : way)
			part /= std::sqrt(length);
		const double high = 3'000.0 + land.HeightAt(way) + metres;
		return {
			float(MIDDLE[0] + way[0] * high),
			float(MIDDLE[1] + way[1] * high),
			float(MIDDLE[2] + way[2] * high)
		};
	}

	// An authority with that planet, two balls that touch as they fall, one that flies, two parts
	// welded over the edge of where things are held, and somebody who walks on landing.
	struct Drop {
		ecs::Store Store{"planet-map-wait"};
		ecs::Scheduler Systems;
		std::shared_ptr<script::Runtime> Runtime;
		std::shared_ptr<const scene::PlanetGround> Land;
		std::vector<Entity> Bodies;
		Entity Body, Humanoid;
		uint32_t Lease = 0;

		explicit Drop(const std::shared_ptr<const scene::PlanetMap> &map)
			: Land(scene::PlanetGround::Make(Planet(), map)) {
			game::RegisterGameClasses();
			const Entity workspace = scene::InstallServices(Store);
			Store.SetResource(script::SourceCache{});
			REQUIRE(script::InstallDefaultPlayerScripts(Store) != ecs::NULL_ENTITY);
			physics::PreparePhysicsWorld(Store);
			scene::PrepareGravity(Store);
			scene::RegisterTerrainSystem(Systems);
			physics::RegisterPhysicsSystems(Systems);
			physics::RegisterCharacterSystems(Systems);
			scene::RegisterGravitySystem(Systems);
			script::RuntimeLimits limits;
			limits.Role = script::HostRole::OfServer();
			std::string error;
			Runtime = game::StartWorldScripts(Store, Systems, limits, error);
			INFO(error);
			REQUIRE(Runtime != nullptr);

			const Entity terrain = scene::TerrainInstanceOf(Store);
			Store.GetMutable<scene::Terrain>(terrain)->ViewDistance = 96.0f;
			Store.GetMutable<scene::SmoothTerrain>(terrain)->Smooth = true;
			Body = Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Waited");
			Store.Set(Body, Planet());
			REQUIRE(Store.SetParent(Body, terrain));

			const double edge = scene::PlanetReach(Planet()) - 3'000.0 - Land->HeightAt(OUT);
			for (const Vector3 at :
				 {Over(*Land, 3.0, 4.0),
				  Over(*Land, 4.2, 4.3),
				  Over(*Land, 25.0, 60.0),
				  Over(*Land, edge - 1.0, 0.0),
				  Over(*Land, edge + 1.0, 0.0)}) {
				scene::PartDesc desc;
				desc.Frame = CFrame(at);
				desc.Size = Vector3{1.0f, 1.0f, 1.0f};
				desc.Shape = scene::ShapeKind::Sphere;
				desc.Simulated = true;
				Bodies.push_back(scene::MakePart(Store, desc));
				REQUIRE(Store.SetParent(Bodies.back(), workspace));
			}
			REQUIRE(physics::SetLinearVelocity(Store, Bodies[2], Vector3{-18.0f, 0.0f, 9.0f}));
			const Entity weld = Store.CreateInstance(ecs::Classes::Find(core::Name("WeldConstraint")));
			Store.Set(weld, scene::WeldConstraint{.Part0 = Bodies[3], .Part1 = Bodies[4]});
			REQUIRE(Store.SetParent(weld, workspace));

			scene::CharacterDesc desc;
			desc.Frame = CFrame(Over(*Land, 2.0, -30.0));
			desc.Name = "Walker";
			const Entity model = scene::MakeCharacter(Store, desc);
			// A player, for ground collides only near those and near a camera.
			REQUIRE(scene::AddRosterCharacter(Store, scene::AddPlayer(Store, "Walker"), model));
			Bodies.push_back(Store.Get<scene::Character>(model)->Root);
			Humanoid = Store.Get<scene::Character>(model)->Humanoid;
			Lease = scene::AcquireDriver(Store, Humanoid, scene::DriverKind::Script, ecs::NULL_ENTITY);
			REQUIRE(Lease != 0);
		}

		void Tick() {
			REQUIRE(scene::WriteIntent(Store, Humanoid, Lease, Vector3{0.6f, 0.0f, 0.8f}, false, {}));
			Systems.Tick(Store, TICK);
		}

		std::vector<CFrame> Places() const {
			std::vector<CFrame> places;
			for (const Entity body : Bodies)
				places.push_back(Store.Get<scene::Transform>(body)->Frame);
			return places;
		}
		scene::PlanetLandState State() const {
			return Store.Get<scene::TerrainPlanet>(Body)->LandState;
		}
		// How far a body's middle is from the ground.
		float Away(size_t body) {
			const Vector3 at = Store.Get<scene::Transform>(Bodies[body])->Frame.Position;
			float distance = 0.0f;
			REQUIRE(scene::TerrainDistanceTo(scene::TerrainSnapshotOf(Store), {at.X, at.Y, at.Z}, distance));
			return distance;
		}
	};

	bool Same(const std::vector<CFrame> &one, const std::vector<CFrame> &other) {
		return one.size() == other.size() &&
			   std::memcmp(one.data(), other.data(), one.size() * sizeof(CFrame)) == 0;
	}

	enum class Ends { Map, Refused, Complete };

	// @param late The tick in which the wait ends.
	// @return Where everything was in each tick from then on.
	std::vector<CFrame> Fall(Ends ends, int late) {
		const auto map = ends == Ends::Map ? Hills() : nullptr;
		Drop world(map);
		const std::vector<CFrame> begun = world.Places();
		std::vector<CFrame> path;
		constexpr int TICKS = 240;
		for (int tick = 0; tick < late + TICKS; ++tick) {
			if (tick == late) {
				if (ends == Ends::Map) scene::SetPlanetMap(world.Store, MapName(), map);
				if (ends == Ends::Refused) scene::RefusePlanetMap(world.Store, MapName());
				if (ends == Ends::Complete) scene::CompletePlanetMaps(world.Store);
			}
			world.Tick();
			if (tick >= late) {
				const std::vector<CFrame> places = world.Places();
				path.insert(path.end(), places.begin(), places.end());
				continue;
			}
			if (tick != 0 && tick != late - 1) continue;
			INFO("tick " << tick);
			CHECK(Same(world.Places(), begun));
			CHECK(world.State() == scene::PlanetLandState::Awaited);
			for (const Entity body : world.Bodies)
				CHECK(world.Store.Has<scene::Suspended>(body));
			// Nobody knows the ground, whoever asks and wherever from.
			const scene::TerrainSnapshot ground = scene::TerrainSnapshotOf(world.Store);
			CHECK(ground.Round == nullptr);
			CHECK(ground.Height == nullptr);
			const Vector3 at = begun[2].Position, down = Vector3{-0.48f, -0.64f, 0.6f};
			std::array<double, 3> hit{};
			CHECK_FALSE(scene::TerrainHit(ground, {at.X, at.Y, at.Z}, down, 500.0, hit));
			CHECK_FALSE(
				scene::TerrainHit(
					ground, {OUT[0] * 9'000.0, OUT[1] * 9'000.0, OUT[2] * 9'000.0}, down, 9'000.0, hit
				)
			);
			float distance = 0.0f;
			CHECK_FALSE(scene::TerrainDistanceTo(ground, {at.X, at.Y, at.Z}, distance));
			scene::RoundFooting footing;
			CHECK_FALSE(scene::RoundFootingAt(ground, {at.X, at.Y, at.Z}, footing));
			CHECK_FALSE(
				scene::EditTerrain(
					world.Store,
					{.Kind = scene::TerrainEditKind::Add,
					 .Centre = {at.X, at.Y, at.Z},
					 .Extent = {4.0f, 4.0f, 4.0f}}
				)
			);
			CHECK(world.Store.CountMatching<scene::TerrainChunk>() == 0);
			CHECK_FALSE(water::CompileRoundWater(world.Store, 0.0)->At(at).has_value());
		}
		CHECK(
			world.State() ==
			(map != nullptr ? scene::PlanetLandState::Known : scene::PlanetLandState::Missing)
		);
		CHECK(world.Store.CountMatching<scene::Suspended>() == 0);
		CHECK(world.Store.CountMatching<scene::AwaitsGround>() == 0);
		// The three that began near it lie on that ground, and somebody walked off on it.
		for (const size_t body : {0, 1, 2}) {
			INFO("body " << body);
			CHECK(std::abs(world.Away(body) - 0.5f) < 0.2f);
		}
		CHECK(world.Store.Get<scene::Humanoid>(world.Humanoid)->Grounded);
		CHECK((world.Places().back().Position - begun.back().Position).Magnitude() > 20.0f);
		return path;
	}
}

TEST_CASE(
	"what falls beside a planet ends in one place, however late the map of the planet is",
	"[game][terrain][planet][slow]"
) {
	const std::vector<CFrame> first = Fall(Ends::Map, 0);
	for (const int late : {60, 600}) {
		INFO("late for " << late);
		CHECK(Same(Fall(Ends::Map, late), first));
	}
}

TEST_CASE(
	"a map that never comes lets go on the ball of noise, whoever finds out and when",
	"[game][terrain][planet][slow]"
) {
	const std::vector<CFrame> first = Fall(Ends::Complete, 0);
	CHECK(Same(Fall(Ends::Refused, 0), first));
	CHECK(Same(Fall(Ends::Refused, 90), first));

	// A server reads what it has in the tick that asks, so there nothing ever waits.
	Drop server(nullptr);
	game::RegisterPackagedContentSystem(server.Systems, "no such folder");
	std::vector<CFrame> path;
	for (int tick = 0; tick < 240; ++tick) {
		server.Tick();
		const std::vector<CFrame> places = server.Places();
		path.insert(path.end(), places.begin(), places.end());
	}
	CHECK(Same(path, first));
}

TEST_CASE("a replica takes from its server what the land of a planet is", "[game][terrain][planet]") {
	game::RegisterGameClasses();
	ecs::Store store{"planet-map-replica"};
	scene::InstallServices(store);
	const Entity terrain = scene::TerrainInstanceOf(store);
	store.GetMutable<scene::SmoothTerrain>(terrain)->Smooth = true;
	const Entity body = store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Waited");
	store.Set(body, Planet());
	REQUIRE(store.SetParent(body, terrain));
	// One without a map stands beside it, and has ground all along.
	scene::TerrainPlanet plain;
	plain.Position = {20'000.0f, 0.0f, 0.0f};
	plain.Radius = 1'000.0f;
	const Entity other = store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")), "Plain");
	store.Set(other, plain);
	REQUIRE(store.SetParent(other, terrain));
	// Something was built on both.
	store.SetAdoptOnly(false);
	scene::CompletePlanetMaps(store);
	const Vector3 near = Over(*scene::PlanetGround::Make(Planet(), nullptr), 0.0, 0.0);
	const auto build = [&](const std::array<double, 3> &at) {
		return scene::EditTerrain(
			store, {.Kind = scene::TerrainEditKind::Add, .Centre = at, .Extent = {6.0f, 6.0f, 6.0f}}
		);
	};
	REQUIRE(build({near.X, near.Y, near.Z}));
	const size_t one = scene::TerrainSnapshotOf(store).Volume->Bricks().size();
	REQUIRE(build({20'000.0, 1'000.0, 0.0}));
	const size_t both = scene::TerrainSnapshotOf(store).Volume->Bricks().size();
	REQUIRE(both > one);
	store.SetAdoptOnly(true);

	const auto grounds = [&](scene::PlanetLandState says) {
		store.GetMutable<scene::TerrainPlanet>(body)->LandState = says;
		scene::StepPlanetWait(store);
		// It decides nothing of its own.
		CHECK(store.Get<scene::TerrainPlanet>(body)->LandState == says);
		const scene::TerrainSnapshot ground = scene::TerrainSnapshotOf(store);
		REQUIRE(ground.Round != nullptr);
		const size_t count = ground.Round->Bodies().size();
		CHECK((ground.Awaited != nullptr) == (count == 1));
		CHECK(ground.Volume->Bricks().size() == (count == 1 ? both - one : both));
		// Over the plain one there is an answer either way, with nothing else nearer.
		float distance = 0.0f;
		CHECK(scene::TerrainDistanceTo(ground, {20'000.0, 1'100.0, 0.0}, distance));
		CHECK(scene::TerrainDistanceTo(ground, {near.X, near.Y, near.Z}, distance) == (count == 2));
		CHECK(water::CompileRoundWater(store, 0.0)->Balls.size() == count);
		return count;
	};
	using enum scene::PlanetLandState;
	// Without the map it waits, whatever it finds out itself.
	CHECK(grounds(Known) == 1);
	scene::RefusePlanetMap(store, MapName());
	CHECK(grounds(Known) == 1);
	CHECK(grounds(Awaited) == 1);
	CHECK(grounds(Missing) == 2);
	const uint64_t noise = scene::TerrainSnapshotOf(store).Recipe;
	// With the map it has the land its server has, and no other.
	scene::SetPlanetMap(store, MapName(), Hills());
	CHECK(grounds(Awaited) == 1);
	CHECK(grounds(Missing) == 2);
	CHECK(scene::TerrainSnapshotOf(store).Recipe == noise);
	CHECK(grounds(Known) == 2);
	CHECK(scene::TerrainSnapshotOf(store).Recipe != noise);
}
