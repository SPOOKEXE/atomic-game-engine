// The default `PlayerModule`'s camera and controls, run headlessly.
//
// A client world with a `LocalPlayer` runs the embedded Luau defaults exactly
// as a host does: the test writes `scene::InputState` and ticks the scheduler,
// whose `script-render-stepped` runs `ControlModule` and `CameraController`.
// What comes out is what a host consumes: the camera's `CFrame`, the local move
// request a client sends as `game::MoveInput`, and the authority's
// `CharacterIntent`.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/Play.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <memory>
#include <string>

TEST_SUITE_ID("engine.game.playermodule")
TEST_DEPENDS("engine.game.defaultplayerscripts")
TEST_DEPENDS("engine.scene.localintent")

using namespace engine;
using Catch::Approx;
using core::CFrame;
using core::Vector3;
using ecs::Entity;

namespace game_player_module_test {
	constexpr float FRAME = 1.0f / 60.0f;

	// An authority-hosted client: a local player standing in a character on a
	// floor, the default scripts running, and a window's input resources.
	struct Client {
		ecs::Store Store{"player-module"};
		ecs::Scheduler Systems;
		std::shared_ptr<script::Runtime> Runtime;
		Entity Player, Model, Root, Humanoid, Camera;

		Client() {
			game::RegisterGameClasses();
			scene::InstallServices(Store);
			Store.SetResource(script::SourceCache{});
			REQUIRE(script::InstallDefaultPlayerScripts(Store) != ecs::NULL_ENTITY);
			physics::PreparePhysicsWorld(Store);
			Part(CFrame(Vector3{0.0f, -1.0f, 0.0f}), Vector3{100.0f, 2.0f, 100.0f});
			Player = scene::AddPlayer(Store, "Player", true, 1);
			REQUIRE(Player != ecs::NULL_ENTITY);
			Model = scene::LoadCharacter(Store, Player, CFrame(Vector3{0.0f, 3.0f, 0.0f}));
			REQUIRE(Model != ecs::NULL_ENTITY);
			Root = Store.Get<scene::Character>(Model)->Root;
			Humanoid = Store.Get<scene::Character>(Model)->Humanoid;
			Store.SetResource(scene::InputState{});
			Store.SetResource(scene::ControllerState{});
			Camera = Store.Resource<scene::ActiveCamera>()->Entity;
			physics::SyncBroadphase(Store);

			script::RuntimeLimits limits;
			limits.Role = script::HostRole::OfBoth();
			std::string error;
			Runtime = game::StartWorldScripts(Store, Systems, limits, error);
			INFO(error);
			REQUIRE(Runtime != nullptr);
			Frames(2);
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

		scene::InputState &Input() {
			return *Store.ResourceMutable<scene::InputState>();
		}

		// Presented frames: one tick each, with the frame's seconds, and the
		// input's frame edges rolled the way a host's writer rolls them.
		void Frames(int count) {
			for (int frame = 0; frame < count; ++frame) {
				Store.SetFrame(FRAME, 1.0f);
				Systems.Tick(Store, FRAME);
				INFO(Runtime->LastError());
				REQUIRE(Runtime->LastError().empty());
				scene::InputState &input = Input();
				input.Previous = input.Down;
				input.PreviousButtons = input.Buttons;
				input.PreviousFocused = input.Focused;
				input.MouseDelta = {};
			}
		}

		CFrame Eye() const {
			return Store.Get<scene::Transform>(Camera)->Frame;
		}

		Vector3 Head() const {
			const CFrame root = Store.Get<scene::Transform>(Root)->Frame;
			return root.Position + root.UpVector() * 1.5f;
		}
	};

	Vector3 Flat(const Vector3 &vector) {
		return Vector3{vector.X, 0.0f, vector.Z}.Unit();
	}
}

TEST_CASE("the default camera orbits, clamps its pitch and zooms into first person", "[game][playermodule]") {
	using namespace game_player_module_test;
	Client client;
	const CFrame start = client.Eye();
	CHECK((start.Position - client.Head()).Magnitude() > 2.0f);
	CHECK(client.Store.Get<scene::CameraSubject>(client.Camera)->Target == client.Humanoid);
	CHECK(client.Store.Get<scene::CameraSubject>(client.Camera)->Automatic);

	// A right-drag turns it; the eye stays on the orbit around the head.
	client.Input().Buttons = static_cast<uint8_t>(1u << static_cast<uint8_t>(scene::MouseButton::Right));
	client.Input().FrameMouseDelta = core::Vector2{100.0f, 0.0f};
	client.Frames(1);
	const CFrame turned = client.Eye();
	CHECK(Flat(turned.LookVector()).Angle(Flat(start.LookVector())) == Approx(0.35f).margin(0.01f));
	CHECK(
		(turned.Position - client.Head()).Magnitude() ==
		Approx((start.Position - client.Head()).Magnitude()).margin(0.01f)
	);

	// Pitch stops short of straight down rather than flipping over.
	client.Input().FrameMouseDelta = core::Vector2{0.0f, 5000.0f};
	client.Frames(1);
	CHECK(client.Eye().LookVector().Y < -0.99f);
	CHECK(client.Eye().LookVector().Y > -1.0f);
	client.Input().Buttons = 0;

	// I held zooms in to the minimum, which is first person: the eye on the
	// head, the pointer locked and the camera's heading sent as the facing.
	client.Input().Down.Set(scene::KeyCode::I, true);
	client.Frames(180);
	CHECK((client.Eye().Position - client.Head()).Magnitude() < 0.01f);
	CHECK(client.Input().Behaviour == scene::MouseBehavior::LockCenter);
	const auto *intent = client.Store.Resource<scene::LocalMoveIntent>();
	REQUIRE(intent != nullptr);
	CHECK(intent->Facing.Magnitude() == Approx(1.0f));
	CHECK(intent->Facing.Dot(Flat(client.Eye().LookVector())) == Approx(1.0f).margin(1e-4f));

	// O held zooms back out of it and lets the pointer go.
	client.Input().Down.Set(scene::KeyCode::I, false);
	client.Input().Down.Set(scene::KeyCode::O, true);
	client.Frames(30);
	CHECK((client.Eye().Position - client.Head()).Magnitude() > 1.0f);
	CHECK(client.Input().Behaviour == scene::MouseBehavior::Default);
	CHECK(client.Store.Resource<scene::LocalMoveIntent>()->Facing.Magnitude() == 0.0f);
}

TEST_CASE("shift lock turns the body through intent and Scriptable is left alone", "[game][playermodule]") {
	using namespace game_player_module_test;
	Client client;

	// Left shift toggles shift lock; its heading reaches the authority's intent
	// through the player's lease.
	client.Input().Down.Set(scene::KeyCode::LeftShift, true);
	client.Frames(1);
	client.Input().Down.Set(scene::KeyCode::LeftShift, false);
	client.Frames(1);
	REQUIRE(scene::ApplyLocalIntent(client.Store));
	const Vector3 facing = scene::CommandOf(client.Store, client.Humanoid).Facing;
	CHECK(facing.Magnitude() == Approx(1.0f));
	CHECK(facing.Dot(Flat(client.Eye().LookVector())) == Approx(1.0f).margin(1e-4f));
	CHECK(client.Input().Behaviour == scene::MouseBehavior::LockCenter);

	// A script that takes the camera keeps it: the pose is not touched and the
	// pointer and facing are handed back.
	const core::Name scriptable("Scriptable");
	REQUIRE(
		client.Store.SetProperty(client.Camera, core::Name("CameraType"), &scriptable, sizeof(scriptable))
	);
	const CFrame placed(Vector3{40.0f, 50.0f, 60.0f});
	client.Store.Set(client.Camera, scene::Transform{placed});
	client.Input().Down.Set(scene::KeyCode::O, true);
	client.Frames(10);
	CHECK(client.Eye().Position == placed.Position);
	CHECK(client.Input().Behaviour == scene::MouseBehavior::Default);
	CHECK(client.Store.Resource<scene::LocalMoveIntent>()->Facing.Magnitude() == 0.0f);
}

TEST_CASE("a wall between the head and the eye pulls the eye in front of it", "[game][playermodule]") {
	using namespace game_player_module_test;
	Client client;
	const Vector3 back = client.Eye().Position - client.Head();
	const float clear = back.Magnitude();
	REQUIRE(clear > 4.0f);

	const Entity wall = client.Part(
		CFrame::LookAt(client.Head() + back.Unit() * 3.0f, client.Head()), Vector3{20.0f, 20.0f, 0.2f}
	);
	physics::SyncBroadphase(client.Store);
	client.Frames(2);
	const float pulled = (client.Eye().Position - client.Head()).Magnitude();
	CHECK(pulled < 3.0f);
	CHECK(scene::LocalTransparencyOf(client.Store, wall) > 0.0f);

	// Gone, and the arm eases back out to the player's own zoom.
	client.Store.DestroyInstance(wall);
	physics::SyncBroadphase(client.Store);
	client.Frames(120);
	CHECK((client.Eye().Position - client.Head()).Magnitude() == Approx(clear).margin(0.05f));
}

TEST_CASE("WASD relative to the camera reaches the server's intent as a move input", "[game][playermodule]") {
	using namespace game_player_module_test;
	Client client;

	// W walks away from the camera, whichever way it has been turned.
	client.Input().Buttons = static_cast<uint8_t>(1u << static_cast<uint8_t>(scene::MouseButton::Right));
	client.Input().FrameMouseDelta = core::Vector2{300.0f, 0.0f};
	client.Frames(1);
	client.Input().Buttons = 0;
	client.Input().Down.Set(scene::KeyCode::W, true);
	client.Input().Down.Set(scene::KeyCode::Space, true);
	client.Frames(1);

	// What a networked client sends, through the codec and the host's door.
	game::MoveInput decoded;
	REQUIRE(
		game::DecodeMoveInput(
			game::EncodeMoveInput(game::ReadLocalMove(client.Store, client.Player)), decoded
		)
	);
	CHECK(decoded.Jump);
	REQUIRE(game::ApplyMoveInput(client.Store, client.Player, decoded));
	const scene::IntentCommand command = scene::CommandOf(client.Store, client.Humanoid);
	CHECK(command.Move.Magnitude() == Approx(1.0f));
	CHECK(command.Move.Dot(Flat(client.Eye().LookVector())) == Approx(1.0f).margin(1e-4f));
	CHECK(command.Jump);

	// Losing focus stops the character even with the keys still down.
	client.Input().Focused = false;
	client.Frames(1);
	const game::MoveInput unfocused = game::ReadLocalMove(client.Store, client.Player);
	CHECK(unfocused.Direction.Magnitude() == 0.0f);
	scene::ConsumeLocalJump(client.Store);
	CHECK_FALSE(scene::LocalJumpWanted(client.Store));
}

TEST_CASE("Player:Move on the server drives the active character", "[game][playermodule]") {
	game::RegisterGameClasses();
	ecs::Store store("player-move-server");
	ecs::Scheduler systems;
	scene::InstallServices(store);
	store.SetResource(script::SourceCache{});
	const Entity player = scene::AddPlayer(store, "Player", false, 1);
	const Entity model = scene::LoadCharacter(store, player);
	REQUIRE(model != ecs::NULL_ENTITY);
	store.ResourceMutable<script::SourceCache>()->Set(
		core::Name("game/Move.luau"), "game:GetService('Players'):GetPlayers()[1]:Move(Vector3.new(1, 0, 0))"
	);
	const Entity mover = script::MakeScript(store, "game/Move.luau", "Move");
	REQUIRE(
		store.SetParent(mover, scene::ServiceOf(store, ecs::Classes::Find(core::Name("ServerScriptService"))))
	);

	script::RuntimeLimits limits;
	limits.Role = script::HostRole::OfServer();
	std::string error;
	const auto runtime = game::StartWorldScripts(store, systems, limits, error);
	INFO(error);
	REQUIRE(runtime != nullptr);
	CHECK(runtime->LastError().empty());
	const Entity humanoid = store.Get<scene::Character>(model)->Humanoid;
	CHECK(scene::DriverOf(store, humanoid) == scene::DriverKind::Player);
	CHECK(scene::CommandOf(store, humanoid).Move.X == Approx(1.0f));
}
