// The character controller binding with the installed defaults, run headlessly.
//
// An authority world with a floor, the physics step and the default
// `PlayerModule`: `game::StartWorldScripts` installs `character.step` and
// `character.animate`, which run `CharacterController.Step` (Motor, then
// States) and `Animate` for every character. The tests steer through a script
// lease and read back the rows the step commits.

#include <engine/core/Bytes.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/AuthoredAffordance.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/script/CharacterController.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.game.charactercontroller")
TEST_DEPENDS("engine.game.defaultplayerscripts")
TEST_DEPENDS("engine.physics.movecharacter")

using namespace engine;
using Catch::Approx;
using core::CFrame;
using core::Vector3;
using ecs::Entity;

namespace game_character_controller_test {
	constexpr float TICK = 1.0f / 60.0f;

	// An authority world running the default controller over a 400 m floor.
	struct World {
		ecs::Store Store{"character-controller"};
		ecs::Scheduler Systems;
		std::shared_ptr<script::Runtime> Runtime;
		Entity Floor;

		explicit World(script::Language language = script::Language::Luau) {
			game::RegisterGameClasses();
			scene::InstallServices(Store);
			Store.SetResource(script::SourceCache{});
			REQUIRE(script::InstallDefaultPlayerScripts(Store) != ecs::NULL_ENTITY);
			physics::PreparePhysicsWorld(Store);
			Floor = Part(CFrame(Vector3{0.0f, -1.0f, 0.0f}), Vector3{400.0f, 2.0f, 400.0f});
			physics::RegisterPhysicsSystems(Systems);
			physics::RegisterCharacterSystems(Systems);

			script::RuntimeLimits limits;
			limits.Role = script::HostRole::OfServer();
			limits.EmptyLanguage = language;
			std::string error;
			Runtime = game::StartWorldScripts(Store, Systems, limits, error);
			INFO(error);
			REQUIRE(Runtime != nullptr);
		}

		Entity Part(const CFrame &frame, const Vector3 &size) {
			scene::PartDesc desc;
			desc.Frame = frame;
			desc.Size = size;
			desc.Simulated = false;
			const Entity part = scene::MakePart(Store, desc);
			Store.SetParent(part, scene::WorkspaceOf(Store));
			return part;
		}

		void Tick(int count = 1) {
			for (int tick = 0; tick < count; ++tick)
				Systems.Tick(Store, TICK);
		}

		script::CharacterControllerBinding &Binding() {
			return Runtime->CharacterController();
		}

		// Runs a Luau chunk in the world's runtime; false with the error on a raise.
		bool Luau(const std::string &source) {
			script::Runtime *luau = Runtime->Luau();
			REQUIRE(luau != nullptr);
			const bool ran = luau->Run(source, "test");
			INFO(luau->LastError());
			return ran;
		}
	};

	// One character and the handles a test reads.
	struct Walker {
		Entity Model, Root, Humanoid;
		uint32_t Lease = 0;

		Walker(World &world, const Vector3 &feet, std::string_view name = "Walker") {
			scene::CharacterDesc desc;
			desc.Frame = CFrame(feet);
			desc.Name = name;
			Model = scene::MakeCharacter(world.Store, desc);
			REQUIRE(Model != ecs::NULL_ENTITY);
			Root = world.Store.Get<scene::Character>(Model)->Root;
			Humanoid = world.Store.Get<scene::Character>(Model)->Humanoid;
			Lease = scene::AcquireDriver(world.Store, Humanoid, scene::DriverKind::Script, ecs::NULL_ENTITY);
			REQUIRE(Lease != 0);
		}

		void Steer(World &world, const Vector3 &move, bool jump = false, const Vector3 &facing = {}) const {
			REQUIRE(scene::WriteIntent(world.Store, Humanoid, Lease, move, jump, facing));
		}

		CFrame Pose(World &world) const {
			return world.Store.Get<scene::Transform>(Root)->Frame;
		}

		std::string State(World &world) const {
			return std::string(scene::CharacterStateOf(world.Store, Humanoid).Text());
		}

		const scene::Humanoid &Row(World &world) const {
			return *world.Store.Get<scene::Humanoid>(Humanoid);
		}
	};

	float Feet(const CFrame &frame) {
		return frame.Position.Y - 0.5f * scene::CHARACTER_HEIGHT;
	}

	// The `ModuleScript` at `PlayerModule.CharacterController.<name>`.
	Entity ControllerModule(World &world, std::string_view name) {
		const Entity controller =
			world.Store.Get<scene::StarterPlayerComponent>(scene::StarterPlayerOf(world.Store))
				->CharacterController;
		REQUIRE(controller != ecs::NULL_ENTITY);
		return name.empty() ? controller : world.Store.FindFirstChild(controller, name, false);
	}
}

TEST_CASE("the default controller walks a character along its intent", "[game][charactercontroller]") {
	using namespace game_character_controller_test;
	World world;
	const Walker walker(world, Vector3{0.0f, 0.0f, 0.0f});
	world.Tick(5);
	CHECK(walker.State(world) == "Idle");
	CHECK(walker.Row(world).Grounded);
	CHECK(Feet(walker.Pose(world)) == Approx(0.0f).margin(0.02f));

	walker.Steer(world, Vector3{1.0f, 0.0f, 0.0f});
	world.Tick(60);
	const CFrame pose = walker.Pose(world);
	// A second at 16 m/s: the default ground walk starts at once.
	CHECK(pose.Position.X == Approx(16.0f).margin(0.05f));
	CHECK(Feet(pose) == Approx(0.0f).margin(0.02f));
	CHECK(walker.State(world) == "Running");
	CHECK(walker.Row(world).MoveDirection.X == Approx(1.0f));
	CHECK(world.Store.Get<scene::Motion>(walker.Root)->Linear.X == Approx(16.0f).margin(0.01f));
	CHECK(walker.Row(world).GroundEntity == world.Floor);
	// Facing the walk, with AutoRotate on.
	CHECK(pose.LookVector().X == Approx(1.0f).margin(1e-3f));

	walker.Steer(world, Vector3{});
	world.Tick(30);
	CHECK(walker.State(world) == "Idle");
	CHECK(world.Store.Get<scene::Motion>(walker.Root)->Linear.Magnitude() == Approx(0.0f).margin(1e-4f));
}

TEST_CASE("a jump fires its state changes in order and lands", "[game][charactercontroller]") {
	using namespace game_character_controller_test;
	World world;
	const Walker walker(world, Vector3{0.0f, 0.0f, 0.0f});
	world.Tick(3);
	REQUIRE(world.Luau(R"(
		local humanoid = workspace.Walker.Humanoid
		humanoid:SetAttribute("Log", "")
		humanoid.StateChanged:Connect(function(old, new)
			humanoid:SetAttribute("Log", humanoid:GetAttribute("Log") .. old .. ">" .. new .. ",")
		end)
		humanoid.Jumping:Connect(function(active)
			humanoid:SetAttribute("Jumps", (humanoid:GetAttribute("Jumps") or 0) + (if active then 1 else 0))
		end)
	)"));
	walker.Steer(world, Vector3{}, true);
	world.Tick(1);
	CHECK(walker.State(world) == "Jumping");
	CHECK_FALSE(walker.Row(world).Grounded);
	world.Tick(1);
	CHECK(walker.State(world) == "Freefall");
	float highest = 0.0f;
	for (int tick = 0; tick < 120; ++tick) {
		world.Tick();
		highest = std::max(highest, Feet(walker.Pose(world)));
	}
	// 7 m/s against 9.81: an apex of 2.5 m.
	CHECK(highest == Approx(2.5f).margin(0.15f));
	CHECK(walker.Row(world).Grounded);
	CHECK(walker.State(world) == "Idle");
	CHECK(world.Luau(R"(
		local humanoid = workspace.Walker.Humanoid
		local log = humanoid:GetAttribute("Log")
		assert(log == "Idle>Jumping,Jumping>Freefall,Freefall>Landed,Landed>Idle,", log)
		assert(humanoid:GetAttribute("Jumps") == 1)
		assert(humanoid:GetState() == "Idle")
	)"));
}

TEST_CASE(
	"AutoRotate and an intent's facing decide which way a character faces", "[game][charactercontroller]"
) {
	using namespace game_character_controller_test;
	World world;
	const Walker turning(world, Vector3{0.0f, 0.0f, 0.0f}, "Turning");
	const Walker fixed(world, Vector3{0.0f, 0.0f, 20.0f}, "Fixed");
	const Walker facing(world, Vector3{0.0f, 0.0f, 40.0f}, "Facing");
	world.Store.GetMutable<scene::Humanoid>(fixed.Humanoid)->AutoRotate = false;
	world.Tick(2);
	const Vector3 start = fixed.Pose(world).LookVector();

	turning.Steer(world, Vector3{1.0f, 0.0f, 0.0f});
	fixed.Steer(world, Vector3{1.0f, 0.0f, 0.0f});
	facing.Steer(world, Vector3{1.0f, 0.0f, 0.0f}, false, Vector3{0.0f, 0.0f, 1.0f});
	world.Tick(30);

	CHECK(turning.Pose(world).LookVector().X == Approx(1.0f).margin(1e-3f));
	CHECK((fixed.Pose(world).LookVector() - start).Magnitude() == Approx(0.0f).margin(1e-4f));
	CHECK(fixed.Pose(world).Position.X > 5.0f);
	CHECK(facing.Pose(world).LookVector().Z == Approx(1.0f).margin(1e-3f));
	CHECK(facing.Pose(world).Position.X > 5.0f);
}

TEST_CASE("a dead character does not walk and Died fires once", "[game][charactercontroller]") {
	using namespace game_character_controller_test;
	World world;
	const Walker walker(world, Vector3{0.0f, 0.0f, 0.0f});
	world.Tick(2);
	REQUIRE(world.Luau(R"(
		local humanoid = workspace.Walker.Humanoid
		humanoid.Died:Connect(function()
			humanoid:SetAttribute("Deaths", (humanoid:GetAttribute("Deaths") or 0) + 1)
		end)
	)"));
	REQUIRE(scene::TakeDamage(world.Store, walker.Humanoid, 1000.0f));
	walker.Steer(world, Vector3{1.0f, 0.0f, 0.0f});
	const Vector3 before = walker.Pose(world).Position;
	world.Tick(30);
	CHECK(walker.State(world) == "Dead");
	CHECK((walker.Pose(world).Position - before).Magnitude() == Approx(0.0f).margin(0.01f));
	CHECK(world.Luau(R"(assert(workspace.Walker.Humanoid:GetAttribute("Deaths") == 1))"));
}

TEST_CASE("requests and disabled states reach the policy", "[game][charactercontroller]") {
	using namespace game_character_controller_test;
	World world;
	const Walker walker(world, Vector3{0.0f, 0.0f, 0.0f});
	world.Tick(2);

	REQUIRE(world.Luau(R"(workspace.Walker.Humanoid:SetStateEnabled("Jumping", false))"));
	walker.Steer(world, Vector3{}, true);
	world.Tick(10);
	CHECK(walker.Row(world).Grounded);
	CHECK(walker.State(world) == "Idle");
	CHECK(world.Luau(R"(assert(workspace.Walker.Humanoid:GetStateEnabled("Jumping") == false))"));

	// Physics holds until another request; the motor stops driving the body
	// from the tick the state commits.
	REQUIRE(world.Luau(R"(assert(workspace.Walker.Humanoid:ChangeState("Physics")))"));
	world.Tick(1);
	walker.Steer(world, Vector3{1.0f, 0.0f, 0.0f});
	world.Tick(20);
	CHECK(walker.State(world) == "Physics");
	CHECK(walker.Pose(world).Position.X == Approx(0.0f).margin(1e-3f));
	CHECK(world.Store.Get<scene::CharacterState>(walker.Humanoid)->RequestCount == 0);
	REQUIRE(world.Luau(R"(workspace.Walker.Humanoid:ChangeState("Running"))"));
	world.Tick(20);
	CHECK(walker.State(world) == "Running");
	CHECK(walker.Pose(world).Position.X > 2.0f);
}

TEST_CASE("a nil controller lets characters fall but not walk", "[game][charactercontroller]") {
	using namespace game_character_controller_test;
	World world;
	scene::StarterPlayerComponent settings =
		*world.Store.Get<scene::StarterPlayerComponent>(scene::StarterPlayerOf(world.Store));
	settings.CharacterController = ecs::NULL_ENTITY;
	world.Store.Set(scene::StarterPlayerOf(world.Store), settings);
	const Walker walker(world, Vector3{0.0f, 3.0f, 0.0f});
	walker.Steer(world, Vector3{1.0f, 0.0f, 0.0f});
	world.Tick(60);
	CHECK(walker.Pose(world).Position.X == 0.0f);
	CHECK(Feet(walker.Pose(world)) == Approx(0.0f).margin(0.02f));
	CHECK(walker.Row(world).Grounded);
	CHECK(walker.State(world) == "Idle");
}

TEST_CASE("an error in Step leaves the rows and is reported once", "[game][charactercontroller]") {
	using namespace game_character_controller_test;
	World world;
	const Walker walker(world, Vector3{0.0f, 0.0f, 0.0f});
	world.Tick(3);
	std::string error;
	const Entity motor = ControllerModule(world, "Motor");
	REQUIRE(
		script::WriteScriptSourceText(
			world.Store,
			motor,
			"local Motor = {}\nfunction Motor.Step(ctx) ctx.CFrame = nil end\nreturn Motor\n",
			error
		)
	);
	walker.Steer(world, Vector3{1.0f, 0.0f, 0.0f});
	const CFrame before = walker.Pose(world);
	world.Tick(5);
	CHECK(walker.Pose(world).Position.X == before.Position.X);
	CHECK(world.Binding().LastError().find("readonly") != std::string::npos);
}

TEST_CASE("editing the Motor module changes the next tick", "[game][charactercontroller]") {
	using namespace game_character_controller_test;
	World world;
	const Walker walker(world, Vector3{0.0f, 0.0f, 0.0f});
	walker.Steer(world, Vector3{1.0f, 0.0f, 0.0f});
	world.Tick(30);
	CHECK(world.Store.Get<scene::Motion>(walker.Root)->Linear.X == Approx(16.0f).margin(0.01f));

	const Entity motor = ControllerModule(world, "Motor");
	std::string source;
	std::string error;
	REQUIRE(script::ReadScriptSourceText(world.Store, motor, source, error));
	const std::string from = "local target = move * humanoid.WalkSpeed";
	const size_t at = source.find(from);
	REQUIRE(at != std::string::npos);
	source.replace(at, from.size(), "local target = move * humanoid.WalkSpeed * 2");
	REQUIRE(script::WriteScriptSourceText(world.Store, motor, source, error));
	world.Tick(30);
	CHECK(world.Store.Get<scene::Motion>(walker.Root)->Linear.X == Approx(32.0f).margin(0.01f));
}

TEST_CASE("a JavaScript world steps its characters in the Luau companion", "[game][charactercontroller]") {
	using namespace game_character_controller_test;
	World world(script::Language::JavaScript);
	REQUIRE(world.Runtime->Which() == script::Language::JavaScript);
	REQUIRE(world.Runtime->Companion() != nullptr);
	const Walker walker(world, Vector3{0.0f, 0.0f, 0.0f});
	walker.Steer(world, Vector3{0.0f, 0.0f, -1.0f});
	world.Tick(30);
	CHECK(walker.Pose(world).Position.Z < -6.0f);
	CHECK(walker.State(world) == "Running");
}

TEST_CASE("two characters walking at each other stop at each other", "[game][charactercontroller]") {
	using namespace game_character_controller_test;
	World world;
	const Walker west(world, Vector3{-6.0f, 0.0f, 0.0f}, "West");
	const Walker east(world, Vector3{6.0f, 0.0f, 0.0f}, "East");
	west.Steer(world, Vector3{1.0f, 0.0f, 0.0f});
	east.Steer(world, Vector3{-1.0f, 0.0f, 0.0f});
	world.Tick(90);
	const float gap = east.Pose(world).Position.X - west.Pose(world).Position.X;
	CHECK(gap >= 2.0f * scene::R6_CAPSULE_RADIUS - 0.01f);
	CHECK(gap < 2.5f);
}

TEST_CASE("pushing into a Climbable wall climbs it and names the affordance", "[game][charactercontroller]") {
	using namespace game_character_controller_test;
	World world;
	const Entity wall = world.Part(CFrame(Vector3{0.0f, 10.0f, -3.0f}), Vector3{10.0f, 20.0f, 1.0f});
	const core::Name ladder("wall/ladder");
	world.Store.Set(wall, scene::AuthoredAffordance{ladder, scene::AuthoredAffordanceKind::Climbable, true});
	const Walker walker(world, Vector3{0.0f, 0.0f, 0.0f});
	walker.Steer(world, Vector3{0.0f, 0.0f, -1.0f});
	world.Tick(60);
	CHECK(walker.State(world) == "Climbing");
	CHECK(Feet(walker.Pose(world)) > 5.0f);
	const scene::ClimbingAffordance *climbing = world.Store.Get<scene::ClimbingAffordance>(walker.Root);
	REQUIRE(climbing != nullptr);
	CHECK(climbing->Id == ladder);

	walker.Steer(world, Vector3{});
	world.Tick(120);
	CHECK(walker.Row(world).Grounded);
	CHECK(world.Store.Get<scene::ClimbingAffordance>(walker.Root) == nullptr);
}

TEST_CASE(
	"prediction replaying the same inputs lands where the authority did", "[game][charactercontroller]"
) {
	using namespace game_character_controller_test;
	World world;
	world.Part(CFrame(Vector3{8.0f, 0.5f, 0.0f}), Vector3{4.0f, 1.0f, 20.0f});
	const Walker walker(world, Vector3{0.0f, 0.0f, 0.0f});
	world.Tick(3);

	script::PredictedCharacter copy{
		walker.Pose(world),
		world.Store.Get<scene::Motion>(walker.Root)->Linear,
		{},
		walker.Row(world),
		*world.Store.Get<scene::CharacterState>(walker.Humanoid),
	};
	struct Input {
		Vector3 Move;
		bool Jump;
	};
	std::vector<Input> inputs;
	for (int tick = 0; tick < 90; ++tick)
		inputs.push_back({Vector3{1.0f, 0.0f, tick < 40 ? 0.0f : 0.6f}.Unit(), tick == 50});

	for (const Input &input : inputs) {
		walker.Steer(world, input.Move, input.Jump);
		world.Tick();
	}
	// The client's replay: every input again from the acknowledged rows.
	for (const Input &input : inputs)
		REQUIRE(script::PredictCharacter(world.Store, walker.Root, copy, {input.Move, {}, input.Jump}, TICK));

	CHECK((copy.Frame.Position - walker.Pose(world).Position).Magnitude() < 1e-3f);
	CHECK(copy.State.Name == scene::CharacterStateOf(world.Store, walker.Humanoid));
	CHECK(copy.Humanoid.Grounded == walker.Row(world).Grounded);
	// It stepped onto the kerb on the way.
	CHECK(walker.Pose(world).Position.X > 10.0f);
}

TEST_CASE("character step cost with 300 walkers", "[game][charactercontroller][.][bench]") {
	using namespace game_character_controller_test;
	World world;
	std::vector<Walker> walkers;
	for (int index = 0; index < 300; ++index) {
		const float x = static_cast<float>(index % 20) * 8.0f - 80.0f;
		const float z = static_cast<float>(index / 20) * 8.0f - 60.0f;
		walkers.emplace_back(world, Vector3{x, 0.0f, z}, "Walker" + std::to_string(index));
	}
	world.Tick(5);
	for (size_t index = 0; index < walkers.size(); ++index)
		walkers[index].Steer(world, Vector3{index % 2 ? 1.0f : -1.0f, 0.0f, 0.5f}.Unit());
	world.Tick(5);
	constexpr int TICKS = 60;
	double step = 0.0;
	for (int tick = 0; tick < TICKS; ++tick) {
		for (const Walker &walker : walkers)
			walker.Steer(world, world.Store.Get<scene::Humanoid>(walker.Humanoid)->MoveDirection);
		const auto start = std::chrono::steady_clock::now();
		(void)script::StepCharacters(world.Store, world.Binding());
		step += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
		world.Tick();
	}
	std::cout << "character.step " << walkers.size()
			  << " characters: " << step / TICKS / static_cast<double>(walkers.size())
			  << " us per character per tick\n";
}

TEST_CASE("a stepped character's rows survive a snapshot", "[game][charactercontroller]") {
	using namespace game_character_controller_test;
	World world;
	const Walker walker(world, Vector3{0.0f, 0.0f, 0.0f});
	REQUIRE(world.Luau(R"(workspace.Walker.Humanoid:SetStateEnabled("Jumping", false))"));
	walker.Steer(world, Vector3{1.0f, 0.0f, 0.0f});
	world.Tick(10);
	core::ByteWriter writer;
	REQUIRE(world.Store.Save(writer));
	ecs::Store restored("character-controller.restored");
	core::ByteReader reader(writer.Bytes());
	REQUIRE(restored.Apply(reader, ecs::ApplyMode::Authoritative));
	const scene::CharacterState *state = restored.Get<scene::CharacterState>(walker.Humanoid);
	REQUIRE(state != nullptr);
	CHECK(state->Name == core::Name("Running"));
	CHECK(state->Revision > 0);
	CHECK_FALSE(scene::CharacterStateEnabled(restored, walker.Humanoid, core::Name("Jumping")));
	CHECK(restored.Get<scene::Humanoid>(walker.Humanoid)->Grounded);
	CHECK(restored.Has<scene::CharacterRoot>(walker.Root));

	// And over a replica that already holds its own world, as a join applies.
	ecs::Store replica("character-controller.replica");
	scene::InstallServices(replica);
	replica.SetAdoptOnly(true);
	core::ByteReader overlay(writer.Bytes());
	CHECK(replica.Apply(overlay, ecs::ApplyMode::Overlay, ecs::ApplyClock::PreserveLocal));
}
