// A player's character spawns on a pad, walks off it, jumps, lands, and jumps
// onto a block, run headlessly through the installed default controller.
//
// One authority world: a floor, a `SpawnLocation`, a block, the physics step
// and `game::StartWorldScripts`, which runs the default `CharacterController`
// and `Animate` for every character. The player's input is written every tick
// under the player's lease, the way a host writes a client's move stream, and
// a server script logs what a game would hear along the way.

#include <engine/core/Name.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/physics/Characters.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/Teams.hpp>
#include <engine/scene/characters/CharacterState.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <memory>
#include <string>

TEST_SUITE_ID("engine.game.e2e.characterwalkjump")
TEST_TIER("e2e")
TEST_DEPENDS("engine.game.charactercontroller")
TEST_DEPENDS("engine.scene.teams")
TEST_DEPENDS("engine.scene.intent")

using namespace engine;
using Catch::Matchers::WithinAbs;
using core::CFrame;
using core::Vector3;
using ecs::Entity;

namespace game_character_walk_jump_test {
	constexpr float TICK = 1.0f / 60.0f;

	// The pad's top face, which is where a spawned character's feet stand.
	constexpr float PAD_TOP = 1.0f;
	// The block's top face, high enough that only a jump reaches it. It runs
	// 30 m east, so a second of running after the jump stays on it.
	constexpr float BLOCK_TOP = 1.5f;
	// The block's west face, east of where the walk and the standing jump end.
	constexpr float BLOCK_WEST = 26.0f;

	Entity Box(ecs::Store &store, const Vector3 &centre, const Vector3 &size, ecs::ClassId cls = {}) {
		scene::PartDesc desc;
		desc.Frame = CFrame(centre);
		desc.Size = size;
		desc.Simulated = false;
		desc.Class = cls;
		const Entity part = scene::MakePart(store, desc);
		REQUIRE(part != ecs::NULL_ENTITY);
		REQUIRE(store.SetParent(part, scene::WorkspaceOf(store)));
		return part;
	}

	float Feet(const CFrame &frame) {
		return frame.Position.Y - 0.5f * scene::CHARACTER_HEIGHT;
	}
}

TEST_CASE("a player's character spawns, walks, jumps and lands", "[game][e2e][character]") {
	using namespace game_character_walk_jump_test;
	game::RegisterGameClasses();
	ecs::Store store("character-walk-jump");
	ecs::Scheduler systems;
	scene::InstallServices(store);
	store.SetResource(script::SourceCache{});
	REQUIRE(script::InstallDefaultPlayerScripts(store) != ecs::NULL_ENTITY);
	physics::PreparePhysicsWorld(store);
	physics::RegisterPhysicsSystems(systems);
	physics::RegisterCharacterSystems(systems);

	const Entity floor = Box(store, Vector3{0.0f, -1.0f, 0.0f}, Vector3{400.0f, 2.0f, 400.0f});
	const Entity pad = Box(
		store, Vector3{0.0f, PAD_TOP - 0.5f, 0.0f}, Vector3{4.0f, 1.0f, 4.0f}, scene::SpawnLocationClass()
	);
	const Entity block =
		Box(store, Vector3{BLOCK_WEST + 15.0f, BLOCK_TOP * 0.5f, 0.0f}, Vector3{30.0f, BLOCK_TOP, 8.0f});

	script::RuntimeLimits limits;
	limits.Role = script::HostRole::OfServer();
	std::string error;
	const std::shared_ptr<script::Runtime> runtime = game::StartWorldScripts(store, systems, limits, error);
	INFO(error);
	REQUIRE(runtime != nullptr);
	script::Runtime *luau = runtime->Luau();
	REQUIRE(luau != nullptr);
	const auto lua = [&](const char *source) {
		const bool ran = luau->Run(source, "e2e");
		INFO(source);
		INFO(luau->LastError());
		return ran;
	};

	// Spawn: the player is admitted and handed a body through the same door
	// `player:LoadCharacter()` uses, which stands it on the first neutral pad.
	const Entity player = scene::AddPlayer(store, "Runner", false, 1);
	REQUIRE(player != ecs::NULL_ENTITY);
	const Entity model = scene::LoadCharacter(store, player);
	REQUIRE(model != ecs::NULL_ENTITY);
	CHECK(store.ParentOf(model) == scene::WorkspaceOf(store));
	const scene::Character *rig = store.Get<scene::Character>(model);
	REQUIRE(rig != nullptr);
	const Entity root = rig->Root;
	const Entity humanoid = rig->Humanoid;
	CHECK(scene::PossessorOf(store, model) == player);
	CHECK(scene::DriverOf(store, humanoid) == scene::DriverKind::Player);
	const uint32_t lease = scene::PlayerDriverOf(store, humanoid, player);
	REQUIRE(lease != 0);

	const auto pose = [&] { return store.Get<scene::Transform>(root)->Frame; };
	const auto row = [&] { return *store.Get<scene::Humanoid>(humanoid); };
	const auto state = [&] { return std::string(scene::CharacterStateOf(store, humanoid).Text()); };
	// One tick of player input: a player's intent lapses when it is not
	// refreshed, so the host writes it every tick, as a client's stream does.
	const auto play = [&](int ticks, const Vector3 &move, bool jump = false) {
		for (int tick = 0; tick < ticks; ++tick) {
			REQUIRE(scene::WriteIntent(store, humanoid, lease, move, jump && tick == 0));
			systems.Tick(store, TICK);
		}
	};

	// A server script hears the body's state changes and jumps, as a game would.
	REQUIRE(lua(R"(
		local humanoid = workspace.Runner.Humanoid
		humanoid:SetAttribute("Log", "")
		humanoid.StateChanged:Connect(function(old, new)
			humanoid:SetAttribute("Log", humanoid:GetAttribute("Log") .. old .. ">" .. new .. ",")
		end)
		humanoid.Jumping:Connect(function(active)
			if active then
				humanoid:SetAttribute("Jumps", (humanoid:GetAttribute("Jumps") or 0) + 1)
			end
		end)
	)"));

	// Standing on the pad.
	play(5, Vector3{});
	CHECK(state() == "Idle");
	CHECK(row().Grounded);
	CHECK(row().GroundEntity == pad);
	// The step rests a capsule on its ground within a few centimetres.
	CHECK_THAT(Feet(pose()), WithinAbs(PAD_TOP, 0.02));
	CHECK_THAT(pose().Position.X, WithinAbs(0.0, 0.02));

	// Walking east off the pad and down onto the floor: a second at the default
	// 16 m/s, facing the walk with AutoRotate on.
	play(60, Vector3{1.0f, 0.0f, 0.0f});
	CHECK(state() == "Running");
	CHECK(row().Grounded);
	CHECK(row().GroundEntity == floor);
	CHECK_THAT(Feet(pose()), WithinAbs(0.0, 0.02));
	// A second at 16 m/s, less the short fall off the pad's edge.
	CHECK_THAT(pose().Position.X, WithinAbs(16.0, 0.5));
	CHECK_THAT(row().MoveDirection.X, WithinAbs(1.0, 1e-4));
	CHECK_THAT(store.Get<scene::Motion>(root)->Linear.X, WithinAbs(16.0, 0.01));
	CHECK_THAT(pose().LookVector().X, WithinAbs(1.0, 1e-3));

	// Stopping: the next ticks with no input settle back to Idle and rest.
	play(30, Vector3{});
	CHECK(state() == "Idle");
	CHECK_THAT(store.Get<scene::Motion>(root)->Linear.Magnitude(), WithinAbs(0.0, 1e-4));
	const float restX = pose().Position.X;

	// A standing jump: Jumping on the first tick, Freefall on the next, an apex
	// of 7 m/s against 9.81 m/s^2, then Landed and Idle where it took off.
	REQUIRE(lua(R"(workspace.Runner.Humanoid:SetAttribute("Log", ""))"));
	play(1, Vector3{}, true);
	CHECK(state() == "Jumping");
	CHECK_FALSE(row().Grounded);
	play(1, Vector3{});
	CHECK(state() == "Freefall");
	float highest = 0.0f;
	for (int tick = 0; tick < 120; ++tick) {
		play(1, Vector3{});
		highest = std::max(highest, Feet(pose()));
	}
	// v^2 / 2g = 2.497 m; the margin covers the discrete 60 Hz integration.
	CHECK_THAT(highest, WithinAbs(2.5, 0.15));
	CHECK(row().Grounded);
	CHECK(state() == "Idle");
	CHECK_THAT(pose().Position.X, WithinAbs(restX, 0.01));
	CHECK(lua(R"(
		local humanoid = workspace.Runner.Humanoid
		local log = humanoid:GetAttribute("Log")
		assert(log == "Idle>Jumping,Jumping>Freefall,Freefall>Landed,Landed>Idle,", log)
		assert(humanoid:GetAttribute("Jumps") == 1)
	)"));

	// Onto the block: walking alone stops at its face, and a running jump
	// carries the body onto its top, which becomes the ground.
	const Vector3 east{1.0f, 0.0f, 0.0f};
	play(60, east);
	CHECK(row().Grounded);
	CHECK(row().GroundEntity == floor);
	CHECK_THAT(Feet(pose()), WithinAbs(0.0, 0.02));
	// Pressed against the face, short of it by the capsule's radius.
	CHECK(pose().Position.X < BLOCK_WEST);
	play(1, east, true);
	play(60, east);
	play(30, Vector3{});
	CHECK(row().Grounded);
	CHECK(row().GroundEntity == block);
	CHECK_THAT(Feet(pose()), WithinAbs(BLOCK_TOP, 0.02));
	CHECK(pose().Position.X > BLOCK_WEST);
	CHECK(state() == "Idle");
	CHECK(lua(R"(assert(workspace.Runner.Humanoid:GetAttribute("Jumps") == 2))"));
	CHECK(row().Health > 0.0f);
}
