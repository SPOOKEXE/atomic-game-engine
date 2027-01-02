// The character controller binding with the installed defaults, run headlessly.
//
// An authority world with a floor, the physics step and the default
// `PlayerModule`: `game::StartWorldScripts` installs `character.step` and
// `character.animate`, which run `CharacterController.Step` (Motor, then
// States) and `Animate` for every character. The tests steer through a script
// lease and read back the rows the step commits.

#include <engine/core/Bytes.hpp>
#include <engine/core/Metrics.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/physics/BodyMotion.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/AuthoredAffordance.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Fidelity.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/script/CharacterController.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Postbox.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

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

	// A player possessing a body at `feet`: the viewer tiers are measured from.
	Entity Viewer(World &world, const Vector3 &feet) {
		scene::CharacterDesc desc;
		desc.Frame = CFrame(feet);
		desc.Name = "Viewer";
		const Entity body = scene::MakeCharacter(world.Store, desc);
		const Entity player = scene::AddPlayer(world.Store, "Viewer");
		REQUIRE(scene::AddRosterCharacter(world.Store, player, body));
		REQUIRE(scene::SetActiveCharacter(world.Store, player, body));
		return body;
	}

	const scene::CharacterFidelity &Fidelity(World &world, const Walker &walker) {
		const scene::CharacterFidelity *row = scene::FidelityOf(world.Store, walker.Humanoid);
		REQUIRE(row != nullptr);
		return *row;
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

// A pointer that escaped makes replication compare every row of the component on every tick, so one
// character would cost each still part of the world a comparison for each of them. The bodies' own
// queries hand out `Transform`, which is why it is not among them.
TEST_CASE("a character that walks keeps no pointer to the rows parts have", "[game][charactercontroller]") {
	using namespace game_character_controller_test;
	World world;
	const Walker walker(world, Vector3{0.0f, 0.0f, 0.0f});
	world.Tick(2);
	walker.Steer(world, Vector3{1.0f, 0.0f, 0.0f}, true);
	world.Tick(30);
	CHECK(walker.Pose(world).Position.X > 5.0f);
	CHECK_FALSE(world.Store.ComponentMutationEscaped(ecs::Components::Of<scene::Collider>()));
	CHECK_FALSE(world.Store.ComponentMutationEscaped(ecs::Components::Of<scene::RigidBody>()));
	CHECK_FALSE(world.Store.ComponentMutationEscaped(ecs::Components::Of<scene::Visual>()));
	CHECK_FALSE(world.Store.ComponentMutationEscaped(ecs::Components::Of<scene::Bounds>()));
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

TEST_CASE(
	"a standing character is not written, and readers of changes may trust what is written to a Humanoid",
	"[game][charactercontroller]"
) {
	using namespace game_character_controller_test;
	World world;
	world.Systems.Add("capture-previous", ecs::Phase::PreSimulation, scene::CapturePreviousTransforms);
	const Walker walker(world, Vector3{0.0f, 0.0f, 0.0f});
	world.Tick(90);
	world.Store.Observe<scene::Motion>();
	world.Store.Observe<scene::Transform>();
	world.Tick();
	world.Store.ClearChanges();
	world.Tick();
	CHECK_FALSE(world.Store.Changed<scene::Motion>(walker.Root));
	CHECK_FALSE(world.Store.Changed<scene::Transform>(walker.Root));
	// Whoever trusts the write counts of `Humanoid` may still do so.
	CHECK_FALSE(world.Store.ComponentMutationEscaped(ecs::Components::Of<scene::Humanoid>()));

	// A row that came another way is still held inside its ceiling.
	scene::Humanoid raw = walker.Row(world);
	raw.Health = 2.0f * raw.MaxHealth;
	world.Store.Set(walker.Humanoid, raw);
	const uint64_t writes = world.Store.ComponentMutationVersion(ecs::Components::Of<scene::Humanoid>());
	world.Tick();
	CHECK(walker.Row(world).Health == walker.Row(world).MaxHealth);
	CHECK(world.Store.ComponentMutationVersion(ecs::Components::Of<scene::Humanoid>()) > writes);

	walker.Steer(world, Vector3{1.0f, 0.0f, 0.0f});
	world.Store.ClearChanges();
	world.Tick();
	CHECK(world.Store.Changed<scene::Motion>(walker.Root));
	CHECK(world.Store.Changed<scene::Transform>(walker.Root));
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
	// No step ran, so only the fall moved it; a millimetre covers solver residue.
	CHECK(walker.Pose(world).Position.X == Approx(0.0f).margin(1e-3f));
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
	// The failed step drives nothing; a millimetre covers solver residue.
	CHECK(walker.Pose(world).Position.X == Approx(before.Position.X).margin(1e-3f));
	CHECK(world.Binding().LastError().find("readonly") != std::string::npos);
}

TEST_CASE("a controller binds once its modules have all arrived", "[game][charactercontroller]") {
	using namespace game_character_controller_test;
	World world;
	world.Tick();
	REQUIRE(world.Binding().Refresh(world.Store));
	const Entity motor = ControllerModule(world, "Motor");
	const Entity controller = world.Store.ParentOf(motor);

	// A client meets the module while its rows are on the way. `Animate` asks for
	// `script.Parent.Parent` as it loads, which reads as nil until they are there.
	for (const Entity late : {controller, motor}) {
		world.Store.SetResource(world::Replica{});
		world.Store.ResourceMutable<world::Replica>()->Arriving = {late.Id};
		CHECK_FALSE(world.Binding().Refresh(world.Store));
		CHECK(world.Binding().LastError().empty());
		world.Store.ResourceMutable<world::Replica>()->Arriving.clear();
		CHECK(world.Binding().Refresh(world.Store));
		CHECK(world.Binding().LastError().empty());
	}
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

TEST_CASE("a script raises a character with HipHeight and lowers it again", "[game][charactercontroller]") {
	using namespace game_character_controller_test;
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	World world(language);
	world.Part(CFrame(Vector3{0.0f, 0.5f, -14.0f}), Vector3{20.0f, 1.0f, 20.0f});
	const Walker walker(world, Vector3{0.0f, 0.0f, 0.0f});
	world.Tick(5);
	const auto set = [&](const std::string &height) {
		const std::string call = language == script::Language::Luau ? ":" : ".";
		const bool ran = world.Runtime->Run(
			"workspace" + call + "FindFirstChildWhichIsA('Model')" + call +
			"FindFirstChildWhichIsA('Humanoid').HipHeight = " + height
		);
		INFO(world.Runtime->LastError());
		REQUIRE(ran);
	};

	set("2");
	world.Tick(2);
	CHECK(Feet(walker.Pose(world)) == Approx(2.0f).margin(0.05f));
	CHECK(walker.Row(world).Grounded);
	CHECK(walker.State(world) == "Idle");

	// Up the kerb, over it, and off the ground in a jump as high as any.
	walker.Steer(world, Vector3{0.0f, 0.0f, -1.0f});
	world.Tick(45);
	CHECK(walker.State(world) == "Running");
	CHECK(Feet(walker.Pose(world)) == Approx(3.0f).margin(0.05f));
	walker.Steer(world, Vector3{}, true);
	world.Tick(10);
	CHECK(Feet(walker.Pose(world)) > 3.5f);
	walker.Steer(world, Vector3{});
	world.Tick(120);
	CHECK(walker.Row(world).Grounded);

	// Let down onto the same ground, never in the air.
	set("0");
	world.Tick(1);
	CHECK(walker.Row(world).Grounded);
	CHECK(Feet(walker.Pose(world)) == Approx(1.0f).margin(0.05f));
}

TEST_CASE("a platform standing character is a loose body until it is let up", "[game][charactercontroller]") {
	using namespace game_character_controller_test;
	const auto language = GENERATE(script::Language::Luau, script::Language::JavaScript);
	World world(language);
	scene::PrepareGravity(world.Store);
	scene::RegisterGravitySystem(world.Systems);
	const Walker walker(world, Vector3{0.0f, 0.0f, 0.0f});
	world.Tick(5);
	const auto run = [&](const std::string &luau, const std::string &javascript) {
		const bool ran = world.Runtime->Run(
			language == script::Language::Luau
				? "local humanoid = "
				  "workspace:FindFirstChildWhichIsA('Model'):FindFirstChildWhichIsA('Humanoid')\n" +
					  luau
				: "{ const humanoid = workspace.FindFirstChildWhichIsA('Model')"
				  ".FindFirstChildWhichIsA('Humanoid');\n" +
					  javascript + "}"
		);
		INFO(world.Runtime->LastError());
		REQUIRE(ran);
	};
	run(R"(
humanoid:SetAttribute('Heard', '')
local function hear(what) humanoid:SetAttribute('Heard', humanoid:GetAttribute('Heard') .. what .. ' ') end
humanoid.StateChanged:Connect(function(_, new) hear(new) end)
humanoid.PlatformStanding:Connect(function(active) hear(tostring(active)) end)
humanoid.PlatformStand = true
humanoid.RootPart:SetLinearVelocity(Vector3.new(6, 8, 0))
humanoid.RootPart:SetAngularVelocity(Vector3.new(0, 0, 4))
)",
		R"(
humanoid.SetAttribute('Heard', '');
const hear = (what) => humanoid.SetAttribute('Heard', humanoid.GetAttribute('Heard') + what + ' ');
humanoid.StateChanged.Connect((before, after) => hear(after));
humanoid.PlatformStanding.Connect((active) => hear(String(active)));
humanoid.PlatformStand = true;
humanoid.RootPart.SetLinearVelocity(Vector3.new(6, 8, 0));
humanoid.RootPart.SetAngularVelocity(Vector3.new(0, 0, 4));
)");
	// Thrown, spinning, and deaf to its driver.
	walker.Steer(world, Vector3{0.0f, 0.0f, -1.0f}, true);
	world.Tick(20);
	CHECK(walker.State(world) == "PlatformStanding");
	CHECK(walker.Pose(world).Position.X == Approx(2.0f).margin(0.3f));
	CHECK(std::abs(walker.Pose(world).Position.Z) < 0.1f);
	CHECK(Feet(walker.Pose(world)) > 1.0f);
	CHECK(walker.Pose(world).UpVector().Y < 0.8f);

	// A script puts it somewhere and it falls from there, to lie on its side.
	walker.Steer(world, Vector3{});
	run("humanoid.RootPart.CFrame = CFrame.new(20, 8, 0) * CFrame.Angles(0, 0, math.rad(80))",
		"humanoid.RootPart.CFrame = CFrame.new(20, 8, 0).mul(CFrame.Angles(0, 0, 80 * Math.PI / 180));");
	world.Tick(1);
	CHECK(walker.Pose(world).Position.X == Approx(20.0f).margin(0.5f));
	world.Tick(180);
	CHECK(std::abs(walker.Pose(world).UpVector().Y) < 0.3f);
	CHECK(walker.State(world) == "PlatformStanding");

	run("humanoid.PlatformStand = false", "humanoid.PlatformStand = false;");
	world.Tick(30);
	CHECK(walker.State(world) == "Idle");
	CHECK(walker.Pose(world).UpVector().Y == Approx(1.0f).margin(1e-3f));
	CHECK(Feet(walker.Pose(world)) == Approx(0.0f).margin(0.05f));
	walker.Steer(world, Vector3{0.0f, 0.0f, -1.0f});
	world.Tick(30);
	CHECK(walker.Pose(world).Position.Z < -4.0f);

	// The state and the property are one thing.
	run(R"(
local heard = humanoid:GetAttribute('Heard')
assert(string.find(heard, '^PlatformStanding true ') and string.find(heard, ' false '), heard)
assert(humanoid:ChangeState(Enum.HumanoidStateType.PlatformStanding))
assert(humanoid.PlatformStand)
)",
		R"(
const heard = humanoid.GetAttribute('Heard');
if (!heard.startsWith('PlatformStanding true ') || !heard.includes(' false ')) throw new Error(heard);
if (!humanoid.ChangeState(Enum.HumanoidStateType.PlatformStanding)) throw new Error('refused');
if (!humanoid.PlatformStand) throw new Error('not set');
)");
	world.Tick(2);
	run("assert(humanoid:GetState() == 'PlatformStanding'); humanoid:ChangeState('GettingUp'); "
		"assert(not humanoid.PlatformStand)",
		"if (humanoid.GetState() !== 'PlatformStanding') throw new Error('state'); "
		"humanoid.ChangeState('GettingUp'); if (humanoid.PlatformStand) throw new Error('still');");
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

TEST_CASE("a knock moves a standing character, and counts once in the air", "[game][charactercontroller]") {
	using namespace game_character_controller_test;
	World world;
	const Walker shoved(world, Vector3{0.0f, 0.0f, 0.0f}, "Shoved");
	const Walker driven(world, Vector3{0.0f, 0.0f, 20.0f}, "Driven");
	const Walker falling(world, Vector3{0.0f, 30.0f, 40.0f}, "Falling");
	// A mob loaded from a file: a humanoid that names its root, and no `Character` row.
	world.Store.Remove<scene::Character>(driven.Model);
	world.Tick(3);
	REQUIRE(shoved.Row(world).Grounded);
	REQUIRE_FALSE(falling.Row(world).Grounded);

	const float mass = scene::MassOf(
		*world.Store.Get<scene::Collider>(shoved.Root),
		*world.Store.Get<scene::RigidBody>(shoved.Root),
		world.Store.Get<scene::PhysicsProperties>(shoved.Root)
	);
	REQUIRE(physics::ApplyImpulse(world.Store, shoved.Root, Vector3{10.0f * mass, 0.0f, 0.0f}));
	REQUIRE(physics::SetLinearVelocity(world.Store, driven.Root, Vector3{10.0f, 0.0f, 0.0f}));
	const float before = world.Store.Get<scene::Motion>(falling.Root)->Linear.Y;
	REQUIRE(physics::ApplyImpulse(world.Store, falling.Root, Vector3{0.0f, 5.0f * mass, 0.0f}));
	world.Tick(6);

	// A tenth of a second at ten metres per second, a little lost to the decay.
	CHECK(shoved.Pose(world).Position.X == Approx(1.0f).margin(0.15f));
	CHECK(driven.Pose(world).Position.X == Approx(1.0f).margin(0.15f));
	// The knock in the air counts once; only gravity works on it after.
	const float gravity = scene::Gravity{}.Acceleration.Y;
	const float after = world.Store.Get<scene::Motion>(falling.Root)->Linear.Y;
	CHECK(after == Approx(before + 5.0f + gravity * 6.0f * TICK).margin(0.05f));

	// A velocity of nothing stops it where it is.
	REQUIRE(physics::SetLinearVelocity(world.Store, driven.Root, Vector3{}));
	const float held = driven.Pose(world).Position.X;
	world.Tick(6);
	CHECK(driven.Pose(world).Position.X == Approx(held).margin(0.01f));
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

	// A step of no time, turning round at full speed, leaves it as it was.
	const Vector3 speed = copy.Velocity;
	const Vector3 place = copy.Frame.Position;
	REQUIRE(script::PredictCharacter(world.Store, walker.Root, copy, {Vector3{-1, 0, 0}, {}, false}, 0.0f));
	CHECK((copy.Velocity - speed).Magnitude() == 0.0f);
	CHECK((copy.Frame.Position - place).Magnitude() == 0.0f);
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
		// The tick's own `character.step`, as its gauge times it: calling the
		// step again here would find every character already stepped this tick.
		world.Tick();
		step += core::Metrics::GetGauge("character.step.microseconds")->Value;
	}
	std::cout << "character.step " << walkers.size()
			  << " characters: " << step / TICKS / static_cast<double>(walkers.size())
			  << " us per character per tick\n";
}

// The crowd stress demo's tick on the authority, with tiers on and off: 300
// walkers on a 200 m floor steering between waypoints, one possessed viewer at
// the south edge. Prints the whole tick and `character.step` per tick, and the
// tier counts, for the preset it ran on.
TEST_CASE("crowd tick cost with and without simulation LOD", "[game][charactercontroller][.][bench]") {
	using namespace game_character_controller_test;
	for (const bool tiered : {false, true}) {
		World world;
		scene::CharacterFidelitySettings settings;
		settings.ReducedDistance = 40.0f;
		settings.CoarseDistance = 70.0f;
		settings.DormantDistance = 120.0f;
		settings.Enabled = tiered;
		world.Store.SetResource(settings);
		(void)Viewer(world, Vector3{0.0f, 0.0f, -60.0f});
		std::vector<Walker> walkers;
		std::vector<Vector3> targets;
		uint32_t seed = 26;
		const auto next = [&seed] {
			seed = seed * 1664525u + 1013904223u;
			return static_cast<float>(seed >> 8) / static_cast<float>(1u << 24) * 180.0f - 90.0f;
		};
		for (int index = 0; index < 300; ++index) {
			const float x = static_cast<float>(index % 18) * 10.0f - 85.0f;
			const float z = static_cast<float>(index / 18) * 10.0f - 85.0f;
			walkers.emplace_back(world, Vector3{x, 0.0f, z}, "Walker" + std::to_string(index));
			targets.push_back(Vector3{next(), 0.0f, next()});
		}
		world.Tick(10);
		constexpr int TICKS = 240;
		double tick = 0.0;
		double step = 0.0;
		double animate = 0.0;
		for (int frame = 0; frame < TICKS; ++frame) {
			for (size_t index = 0; index < walkers.size(); ++index) {
				const Vector3 at = walkers[index].Pose(world).Position;
				Vector3 toward{targets[index].X - at.X, 0.0f, targets[index].Z - at.Z};
				if (toward.Magnitude() < 3.0f) targets[index] = Vector3{next(), 0.0f, next()};
				if (toward.Magnitude() > 1e-3f) walkers[index].Steer(world, toward.Unit());
			}
			const auto started = std::chrono::steady_clock::now();
			world.Tick();
			tick +=
				std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - started).count();
			step += core::Metrics::GetGauge("character.step.microseconds")->Value;
			animate += core::Metrics::GetGauge("character.animate.microseconds")->Value;
		}
		uint32_t tiers[4] = {};
		for (const Walker &walker : walkers)
			tiers[static_cast<size_t>(Fidelity(world, walker).Tier)]++;
		std::cout << "crowd 300 characters, LOD " << (tiered ? "on " : "off") << ": tick " << tick / TICKS
				  << " us, character.step " << step / TICKS << " us; full " << tiers[0] << ", reduced "
				  << tiers[1] << ", coarse " << tiers[2] << ", dormant " << tiers[3] << "; character.animate "
				  << animate / TICKS << " us\n";
	}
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

TEST_CASE(
	"tiered characters step on the same ticks in two identical worlds",
	"[game][charactercontroller][fidelity]"
) {
	using namespace game_character_controller_test;
	// One walker per tier band, steered the same way in both worlds.
	const std::vector<float> distances{5.0f, 35.0f, 70.0f, 150.0f};
	struct Run {
		std::vector<Vector3> Positions;
		std::vector<uint64_t> LastSteps;
	};
	const auto run = [&] {
		World world;
		(void)Viewer(world, Vector3{0.0f, 0.0f, -150.0f});
		std::vector<Walker> walkers;
		for (size_t index = 0; index < distances.size(); ++index)
			walkers.emplace_back(
				world, Vector3{0.0f, 0.0f, distances[index] - 150.0f}, "Walker" + std::to_string(index)
			);
		// Every body lands before any walks, so the coarse ones start on the ground too.
		world.Tick(12);
		for (const Walker &walker : walkers)
			walker.Steer(world, Vector3{1.0f, 0.0f, 0.0f});
		for (int tick = 0; tick < 90; ++tick) {
			world.Tick();
			// No character is ever further behind than its interval.
			const uint64_t now = world.Store.Time().Tick;
			for (const Walker &walker : walkers) {
				const scene::CharacterFidelity &row = Fidelity(world, walker);
				CHECK(now - row.LastStepTick < scene::TierInterval(row.Tier));
			}
		}
		CHECK(Fidelity(world, walkers[0]).Tier == scene::SimulationTier::Full);
		CHECK(Fidelity(world, walkers[1]).Tier == scene::SimulationTier::Reduced);
		CHECK(Fidelity(world, walkers[2]).Tier == scene::SimulationTier::Coarse);
		CHECK(Fidelity(world, walkers[3]).Tier == scene::SimulationTier::Dormant);
		Run result;
		for (const Walker &walker : walkers) {
			result.Positions.push_back(walker.Pose(world).Position);
			result.LastSteps.push_back(Fidelity(world, walker).LastStepTick);
		}
		return result;
	};
	const Run first = run();
	const Run second = run();
	for (size_t index = 0; index < distances.size(); ++index) {
		CHECK(first.Positions[index].X == second.Positions[index].X);
		CHECK(first.Positions[index].Z == second.Positions[index].Z);
		CHECK(first.LastSteps[index] == second.LastSteps[index]);
	}
	// A coarser walker covers the same ground, within the ticks it has not yet stepped.
	CHECK(first.Positions[1].X == Approx(first.Positions[0].X).margin(16.0f * 2.0f / 60.0f + 0.05f));
	CHECK(first.Positions[2].X == Approx(first.Positions[0].X).margin(16.0f * 4.0f / 60.0f + 0.05f));
	// A dormant one does not walk.
	CHECK(first.Positions[3].X == Approx(0.0f).margin(1e-3f));
}

TEST_CASE("a dormant character still falls and lands", "[game][charactercontroller][fidelity]") {
	using namespace game_character_controller_test;
	World world;
	(void)Viewer(world, Vector3{-150.0f, 0.0f, 0.0f});
	const Walker walker(world, Vector3{150.0f, 6.0f, 0.0f});
	walker.Steer(world, Vector3{1.0f, 0.0f, 0.0f});
	world.Tick(2);
	REQUIRE(Fidelity(world, walker).Tier == scene::SimulationTier::Dormant);
	world.Tick(180);
	CHECK(Feet(walker.Pose(world)) == Approx(0.0f).margin(0.05f));
	CHECK(walker.Row(world).Grounded);
	CHECK(walker.Pose(world).Position.X == Approx(150.0f).margin(1e-3f));
	CHECK(Fidelity(world, walker).Interval == 8);
}

TEST_CASE(
	"damage promotes a far character to every tick until it expires", "[game][charactercontroller][fidelity]"
) {
	using namespace game_character_controller_test;
	World world;
	const Entity viewer = Viewer(world, Vector3{0.0f, 0.0f, 0.0f});
	const Walker walker(world, Vector3{70.0f, 0.0f, 0.0f});
	world.Tick(3);
	REQUIRE(Fidelity(world, walker).Tier == scene::SimulationTier::Coarse);

	CHECK_FALSE(scene::TakeDamage(world.Store, walker.Humanoid, 5.0f));
	CHECK(walker.Row(world).Health == 95.0f);
	world.Tick();
	CHECK(Fidelity(world, walker).Tier == scene::SimulationTier::Full);
	CHECK(Fidelity(world, walker).Reason == scene::FidelityReason::Promoted);
	for (int tick = 0; tick < 10; ++tick) {
		world.Tick();
		CHECK(Fidelity(world, walker).LastStepTick == world.Store.Time().Tick);
	}
	world.Tick(130);
	CHECK(Fidelity(world, walker).Tier == scene::SimulationTier::Coarse);
	// The possessed viewer never left Full.
	CHECK(
		scene::FidelityOf(world.Store, world.Store.Get<scene::Character>(viewer)->Humanoid)->Reason ==
		scene::FidelityReason::Possessed
	);
}

TEST_CASE("Animate sees the tier and the step's span", "[game][charactercontroller][fidelity]") {
	using namespace game_character_controller_test;
	World world;
	(void)Viewer(world, Vector3{0.0f, 0.0f, 0.0f});
	const Walker walker(world, Vector3{70.0f, 0.0f, 0.0f});
	std::string error;
	REQUIRE(
		script::WriteScriptSourceText(
			world.Store,
			ControllerModule(world, ""),
			"local Motor = require(script.Motor)\n"
			"local States = require(script.States)\n"
			"local Animate = require(script.Animate)\n"
			"return {\n"
			"\tStep = function(ctx) local jumped, climbing = Motor.Step(ctx) States.Step(ctx, jumped, "
			"climbing) end,\n"
			"\tAnimate = function(ctx)\n"
			"\t\tAnimate.Step(ctx)\n"
			"\t\tctx.Character:SetAttribute('Tier', ctx.Tier)\n"
			"\t\tctx.Character:SetAttribute('Span', ctx.DeltaTime)\n"
			"\tend,\n"
			"}\n",
			error
		)
	);
	walker.Steer(world, Vector3{1.0f, 0.0f, 0.0f});
	world.Tick(20);
	REQUIRE(world.Luau(R"(
		local walker = workspace.Walker
		assert(walker:GetAttribute('Tier') == 'Coarse', tostring(walker:GetAttribute('Tier')))
		assert(math.abs(walker:GetAttribute('Span') - 4 / 60) < 1e-4, tostring(walker:GetAttribute('Span')))
		assert(walker.Humanoid.SimulationTier == 'Coarse')
	)"));
}
