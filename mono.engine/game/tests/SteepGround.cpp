// Somebody on ground too steep to stand on slides off it, whatever the ground is
// made of: boxes, a triangle mesh or smooth terrain. The bound Luau motor runs, as
// it does in a game.

#include <engine/collision/TriangleMesh.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/script/CharacterController.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.game.steepground")
TEST_DEPENDS("engine.game.charactercontroller")
TEST_DEPENDS("engine.physics.movecharacter")

using namespace engine;
using core::CFrame;
using core::Vector3;
using ecs::Entity;

namespace {
	constexpr float TICK = 1.0f / 60.0f;
	constexpr float HIGH = 40.0f;
	constexpr float STEEP = 60.0f;

	enum class Made { Boxes, Mesh, Terrain };
	enum class Land { Slope, Rough, Ditch, Walkable };

	float Tan(float degrees) {
		return std::tan(degrees * std::numbers::pi_v<float> / 180.0f);
	}

	// How high `land` is there, in metres.
	float HeightOf(Land land, float x, float z) {
		switch (land) {
		case Land::Slope:
			return std::clamp(-x * Tan(STEEP), 0.0f, HIGH);
		case Land::Rough:
			return std::clamp(
				-x * Tan(STEEP) + (x < -2.0f ? 0.35f * std::sin(z * 0.8f) * std::sin(x * 0.9f) : 0.0f),
				0.0f,
				HIGH
			);
		case Land::Ditch:
			return std::min(std::abs(x) * Tan(STEEP), HIGH);
		case Land::Walkable:
			return std::clamp(-x * Tan(45.0f), 0.0f, HIGH);
		}
		return 0.0f;
	}

	// The seed picks the land, as a height function is only a pointer.
	float Generated(uint64_t seed, double x, double z) {
		return HeightOf(Land(seed), float(x), float(z)) / HIGH;
	}

	struct SteepWorld {
		ecs::Store Store{"steep-ground"};
		ecs::Scheduler Systems;
		std::shared_ptr<script::Runtime> Runtime;
		Entity Root, Humanoid;
		uint32_t Lease = 0;

		SteepWorld(Made made, Land land) {
			game::RegisterGameClasses();
			scene::RegisterTerrainGenerator(core::Name("steep_ground.Land"), Generated);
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
			if (made == Made::Boxes) Boxes(land);
			if (made == Made::Mesh) Mesh(land);
			if (made == Made::Terrain) {
				const Entity terrain = scene::TerrainInstanceOf(Store);
				auto &recipe = *Store.GetMutable<scene::Terrain>(terrain);
				recipe.Generator = core::Name("steep_ground.Land");
				recipe.Seed = uint64_t(land);
				recipe.VerticalExtent = HIGH;
				recipe.ViewDistance = 64.0f;
				recipe.Enabled = true;
				Store.GetMutable<scene::SmoothTerrain>(terrain)->Smooth = true;
			}
		}

		void Box(const CFrame &frame, const Vector3 &size) {
			scene::PartDesc desc;
			desc.Frame = frame;
			desc.Size = size;
			desc.Simulated = false;
			Store.SetParent(scene::MakePart(Store, desc), scene::WorkspaceOf(Store));
		}

		// A face through the world's zero that rises at `degrees` toward -X, or
		// toward +X when that is negative.
		void Face(float degrees) {
			const CFrame turn = CFrame::FromAxisAngle(
				Vector3{0.0f, 0.0f, 1.0f}, -degrees * std::numbers::pi_v<float> / 180.0f
			);
			Box(turn * CFrame(Vector3{0.0f, -1.0f, 0.0f}), Vector3{HIGH * 4.0f, 2.0f, 200.0f});
		}

		void Boxes(Land land) {
			if (land == Land::Ditch) {
				Face(STEEP);
				Face(-STEEP);
				return;
			}
			Face(land == Land::Walkable ? 45.0f : STEEP);
			Box(CFrame(Vector3{0.0f, -1.0f, 0.0f}), Vector3{200.0f, 2.0f, 200.0f});
		}

		void Mesh(Land land) {
			constexpr int CELLS = 120;
			std::vector<Vector3> points;
			std::vector<uint32_t> indices;
			for (int x = 0; x <= CELLS; ++x)
				for (int z = 0; z <= CELLS; ++z) {
					const float atX = float(x - CELLS / 2), atZ = float(z - CELLS / 2);
					points.push_back({atX, HeightOf(land, atX, atZ), atZ});
				}
			const auto at = [](int x, int z) { return uint32_t(x * (CELLS + 1) + z); };
			for (int x = 0; x < CELLS; ++x)
				for (int z = 0; z < CELLS; ++z)
					for (const uint32_t index :
						 {at(x, z), at(x, z + 1), at(x + 1, z + 1), at(x, z), at(x + 1, z + 1), at(x + 1, z)})
						indices.push_back(index);
			scene::CollisionShapes shapes;
			if (const auto *held = Store.Resource<scene::CollisionShapes>()) shapes = *held;
			shapes.SetMesh(core::Name("steep_ground.land"), collision::BuildTriangleMesh(points, indices));
			Store.SetResource(std::move(shapes));
			const Entity ground = Store.Create();
			Store.Set(ground, scene::Transform{});
			scene::Collider collider;
			collider.Shape = scene::ShapeKind::Mesh;
			collider.Geometry = core::Name("steep_ground.land");
			collider.Extent = {CELLS / 2.0f, HIGH, CELLS / 2.0f};
			Store.Set(ground, collider);
			Store.SetParent(ground, scene::WorkspaceOf(Store));
		}

		void Join(const Vector3 &feet) {
			scene::CharacterDesc desc;
			desc.Frame = CFrame(feet);
			desc.Name = "Walker";
			const Entity model = scene::MakeCharacter(Store, desc);
			REQUIRE(model != ecs::NULL_ENTITY);
			const Entity player = scene::AddPlayer(Store, "Walker");
			REQUIRE(scene::AddRosterCharacter(Store, player, model));
			Root = Store.Get<scene::Character>(model)->Root;
			Humanoid = Store.Get<scene::Character>(model)->Humanoid;
			Lease = scene::AcquireDriver(Store, Humanoid, scene::DriverKind::Script, ecs::NULL_ENTITY);
			REQUIRE(Lease != 0);
		}

		void Steer(const Vector3 &move, bool jump = false) {
			REQUIRE(scene::WriteIntent(Store, Humanoid, Lease, move, jump, {}));
		}

		void Tick(int count = 1) {
			for (int tick = 0; tick < count; ++tick)
				Systems.Tick(Store, TICK);
		}

		Vector3 At() const {
			return Store.Get<scene::Transform>(Root)->Frame.Position;
		}
		Vector3 Speed() const {
			return Store.Get<scene::Motion>(Root)->Linear;
		}
		const scene::Humanoid &Row() const {
			return *Store.Get<scene::Humanoid>(Humanoid);
		}
		float Feet() const {
			return At().Y - 0.5f * scene::CHARACTER_HEIGHT;
		}
	};

	std::string Named(Made made, Land land) {
		return std::string(
				   made == Made::Boxes	? "boxes"
				   : made == Made::Mesh ? "mesh"
										: "terrain"
			   ) +
			   (land == Land::Rough	  ? " rough"
				: land == Land::Ditch ? " ditch"
									  : " slope");
	}
}

TEST_CASE("somebody on a slope too steep to stand on slides off it", "[game][charactercontroller]") {
	const Made made = GENERATE(Made::Boxes, Made::Mesh, Made::Terrain);
	const Land land = GENERATE(Land::Slope, Land::Rough);
	// Boxes have no rough slope.
	if (made == Made::Boxes && land == Land::Rough) return;
	INFO(Named(made, land));
	SteepWorld world(made, land);
	const Vector3 top{-12.0f, HeightOf(land, -12.0f, -20.0f) + 1.2f, -20.0f};
	world.Join(top);
	const auto put = [&](const Vector3 &feet) {
		core::CFrame frame(feet + Vector3{0.0f, 0.5f * scene::CHARACTER_HEIGHT, 0.0f});
		world.Store.GetMutable<scene::Transform>(world.Root)->Frame = frame;
		world.Store.Set(world.Root, scene::Motion{});
		scene::Humanoid row = world.Row();
		row.Grounded = false;
		row.GroundNormal = Vector3{0.0f, 1.0f, 0.0f};
		world.Store.Set(world.Humanoid, row);
	};
	// Ticks until it stands at the foot, holding `move`. It never sinks into the slope.
	const auto slide = [&](const Vector3 &move) {
		for (int tick = 0; tick < 600; ++tick) {
			world.Steer(move);
			world.Tick();
			const Vector3 at = world.At();
			REQUIRE(world.Feet() > HeightOf(land, at.X, at.Z) - 0.1f);
			if (world.Row().Grounded && world.Feet() < 0.1f) return tick;
		}
		return 600;
	};

	// With no friction 24 m of slope take 2.4 s. A crawl at half a metre a second or a
	// body that hangs takes all of the ten.
	CHECK(slide({}) < 200);
	CHECK(world.At().Z < -15.0f);
	// Walking up at it does not hold it there either.
	put(top);
	CHECK(slide({-1.0f, 0.0f, 0.0f}) < 200);
	// Walking across takes it across, at the pace of a walk.
	put(top);
	const int across = slide({0.0f, 0.0f, 1.0f});
	CHECK(across < 400);
	CHECK(world.At().Z - top.Z > float(across) * TICK * 16.0f * 0.7f);

	// From a run and a jump at it, up no further than the jump and back to the floor.
	put({6.0f, 0.2f, 0.0f});
	world.Tick(20);
	REQUIRE(world.Row().Grounded);
	float highest = 0.0f;
	for (int tick = 0; tick < 60; ++tick) {
		world.Steer({-1.0f, 0.0f, 0.0f}, tick == 8);
		world.Tick();
		highest = std::max(highest, world.Feet());
	}
	CHECK(highest > 1.5f);
	CHECK(highest < 3.5f);
	CHECK(slide({-1.0f, 0.0f, 0.0f}) < 200);
}

TEST_CASE("a ditch between steep faces is no trap", "[game][charactercontroller]") {
	const Made made = GENERATE(Made::Boxes, Made::Mesh, Made::Terrain);
	INFO(Named(made, Land::Ditch));
	SteepWorld world(made, Land::Ditch);
	world.Join({-6.0f, HeightOf(Land::Ditch, -6.0f, -30.0f) + 1.2f, -30.0f});
	world.Tick(240);
	// It stands at the bottom, though neither face can be stood on.
	REQUIRE(world.Row().Grounded);
	CHECK(std::abs(world.At().X) < 0.1f);
	CHECK(scene::CharacterStateOf(world.Store, world.Humanoid) == core::Name("Idle"));
	const Vector3 rest = world.At();
	world.Tick(60);
	CHECK((world.At() - rest).Magnitude() < 0.01f);
	// It walks along the bottom,
	world.Steer({0.0f, 0.0f, 1.0f});
	world.Tick(120);
	CHECK(world.At().Z - rest.Z > 30.0f);
	CHECK(world.Row().Grounded);
	// and jumps there and lands again.
	world.Steer({}, true);
	float highest = 0.0f;
	for (int tick = 0; tick < 120; ++tick) {
		world.Tick();
		highest = std::max(highest, world.At().Y - rest.Y);
	}
	CHECK(highest > 2.0f);
	CHECK(world.Row().Grounded);
}

TEST_CASE("a slope one can stand on is stood on without creeping", "[game][charactercontroller]") {
	const Made made = GENERATE(Made::Boxes, Made::Mesh, Made::Terrain);
	INFO(Named(made, Land::Walkable));
	SteepWorld world(made, Land::Walkable);
	world.Join({-12.0f, 12.0f + 0.6f, 0.3f});
	world.Tick(60);
	REQUIRE(world.Row().Grounded);
	const Vector3 rest = world.At();
	world.Tick(300);
	CHECK((world.At() - rest).Magnitude() == 0.0f);
	// A jump while walking up it lands on it, and does not carry the body up into the air.
	world.Steer({-0.5f, 0.0f, 0.0f}, true);
	world.Tick(75);
	CHECK(world.Row().Grounded);
	CHECK(world.At().X < rest.X - 5.0f);
}

TEST_CASE("a client foresees the slide its character makes", "[game][charactercontroller]") {
	const Made made = GENERATE(Made::Boxes, Made::Mesh, Made::Terrain);
	const Land land = GENERATE(Land::Slope, Land::Ditch);
	INFO(Named(made, land));
	SteepWorld world(made, land);
	world.Join({-9.0f, HeightOf(land, -9.0f, 0.0f) + 1.2f, 0.0f});
	world.Tick(20);
	REQUIRE_FALSE(world.Row().Grounded);
	script::PredictedCharacter copy{
		world.Store.Get<scene::Transform>(world.Root)->Frame,
		world.Store.Get<scene::Motion>(world.Root)->Linear,
		{},
		world.Row(),
		*world.Store.Get<scene::CharacterState>(world.Humanoid),
	};
	const Vector3 from = world.At();
	for (int tick = 0; tick < 150; ++tick) {
		const Vector3 move = tick < 40 ? Vector3{} : Vector3{-0.6f, 0.0f, 0.8f};
		world.Steer(move);
		world.Tick();
		REQUIRE(script::PredictCharacter(world.Store, world.Root, copy, {move, {}, false}, TICK));
		REQUIRE((copy.Frame.Position - world.At()).Magnitude() < 1e-3f);
		REQUIRE(copy.Humanoid.Grounded == world.Row().Grounded);
	}
	CHECK(world.At().Y < from.Y - 5.0f);
}
