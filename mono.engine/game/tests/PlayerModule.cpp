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
#include <engine/gui/Components.hpp>
#include <engine/gui/Layout.hpp>
#include <engine/gui/Services.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/physics/Wormholes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Input.hpp>
#include <engine/scene/characters/Intent.hpp>
#include <engine/scene/characters/LocalIntent.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/environment/Gravity.hpp>
#include <engine/scene/environment/GravityController.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/script/DefaultPlayerScripts.hpp>
#include <engine/script/InstanceShim.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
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
	constexpr float DEGREE = 3.14159265f / 180.0f;

	// An authority-hosted client: a local player standing in a character on a
	// floor, the default scripts running, and a window's input resources.
	struct Client {
		ecs::Store Store{"player-module"};
		ecs::Scheduler Systems;
		std::shared_ptr<script::Runtime> Runtime;
		Entity Player, Model, Root, Humanoid, Camera;

		// `touch` gives the world a touch screen before the scripts start, as
		// a client on a phone does; `eye` is where the camera stands then.
		explicit Client(bool touch = false, std::optional<CFrame> eye = std::nullopt) {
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
			scene::TouchState touches;
			touches.Enabled = touch;
			Store.SetResource(touches);
			Camera = Store.Resource<scene::ActiveCamera>()->Entity;
			// The screen a host draws this world on, which the interface is laid out in.
			scene::SetViewportSize(Store, 1600, 900);
			if (eye) {
				scene::Transform placed = *Store.Get<scene::Transform>(Camera);
				placed.Frame = *eye;
				Store.Set(Camera, placed);
			}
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
				// The host lays the interface out before scripts read it.
				gui::Layout(Store, gui::Screen{});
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

		// Appends one finger event, as the client's input translator does.
		void Touch(
			scene::TouchEventKind kind,
			uint32_t contact,
			core::Vector2 at,
			core::Vector2 start,
			core::Vector2 delta = {}
		) {
			scene::TouchEvent event;
			event.Kind = kind;
			event.Contact = contact;
			event.Position = at;
			event.StartPosition = start;
			event.Delta = delta;
			auto &touches = *Store.ResourceMutable<scene::TouchState>();
			touches.Push(event);
			if (kind == scene::TouchEventKind::Started) touches.Active++;
			if (kind == scene::TouchEventKind::Ended) touches.Active--;
		}

		CFrame Eye() const {
			return Store.Get<scene::Transform>(Camera)->Frame;
		}

		// Lands the character, then right-drags the camera to look `radians`
		// down at the head. The arm starts 0.3 rad down. Returns the unit arm
		// from the head to the eye.
		Vector3 PitchArm(float radians) {
			Frames(120);
			Input().Buttons = static_cast<uint8_t>(1u << static_cast<uint8_t>(scene::MouseButton::Right));
			Input().FrameMouseDelta = core::Vector2{0.0f, (radians - 0.3f) / 0.0035f};
			Frames(1);
			Input().Buttons = 0;
			const Vector3 along = (Eye().Position - Head()).Unit();
			REQUIRE(along.Y == Approx(std::sin(radians)).margin(1e-3f));
			return along;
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

TEST_CASE(
	"the first character starts the camera behind it, not where the host left the eye", "[game][playermodule]"
) {
	// Studio hands a client panel the editor's view, 30 m up and looking down
	// at the spawn, which is within the adopt distance of a continuation.
	using namespace game_player_module_test;
	Client client(false, CFrame::LookAt(Vector3{5.0f, 30.0f, 5.0f}, Vector3{0.0f, 0.0f, 0.0f}));
	const CFrame eye = client.Eye();
	const CFrame root = client.Store.Get<scene::Transform>(client.Root)->Frame;
	CHECK(Flat(eye.LookVector()).Dot(Flat(root.LookVector())) == Approx(1.0f).margin(1e-3f));
	CHECK(eye.LookVector().Y == Approx(std::sin(-0.3f)).margin(1e-3f));
	CHECK((eye.Position - client.Head()).Magnitude() == Approx(12.0f).margin(0.05f));
}

TEST_CASE(
	"the default camera stands along the up of its subject and knows no poles", "[game][playermodule]"
) {
	using namespace game_player_module_test;
	Client client;
	scene::RegisterGravitySystem(client.Systems);
	client.Frames(60);
	const CFrame level = client.Eye();
	REQUIRE(std::abs(level.RightVector().Y) < 1e-6f);

	// Turned over, the picture rolls round with the body, in ticks and not at once.
	const Entity controller =
		client.Store.CreateInstance(ecs::Classes::Find(core::Name("GravityController")));
	client.Store.SetParent(controller, client.Model);
	scene::GravityController row;
	const auto turn = [&](const Vector3 &down, const Vector3 &up) {
		row.Direction = down;
		client.Store.Set(controller, row);
		float fastest = 0.0f;
		for (int frame = 0; frame < 150; ++frame) {
			const Vector3 look = client.Eye().LookVector();
			const Vector3 over = client.Eye().UpVector();
			client.Frames(1);
			fastest = std::max(
				{fastest, client.Eye().LookVector().Angle(look), client.Eye().UpVector().Angle(over)}
			);
		}
		CHECK(fastest > 0.05f);
		CHECK(fastest < 0.13f);
		CHECK(std::abs(client.Eye().RightVector().Dot(up)) < 1e-3f);
		CHECK(client.Eye().UpVector().Dot(up) > 0.9f);
	};
	turn(Vector3{0.0f, 1.0f, 0.0f}, Vector3{0.0f, -1.0f, 0.0f});
	turn(Vector3{0.0f, 0.0f, 1.0f}, Vector3{0.0f, 0.0f, -1.0f});
	client.Store.DestroyInstance(controller);
	client.Frames(200);
	CHECK(std::abs(client.Eye().RightVector().Y) < 1e-6f);
	CHECK(client.Eye().UpVector().Y > 0.9f);

	// On foot over the pole of a planet's axis: the picture never jumps, and follows the walk.
	constexpr float BALL = 250.0f;
	scene::PartDesc desc;
	desc.Frame = CFrame(Vector3{0.0f, 2000.0f, 0.0f});
	desc.Size = Vector3{BALL * 2, BALL * 2, BALL * 2};
	desc.Shape = scene::ShapeKind::Sphere;
	client.Store.SetParent(scene::MakePart(client.Store, desc), scene::WorkspaceOf(client.Store));
	const Entity planet = client.Store.CreateInstance(ecs::Classes::Find(core::Name("TerrainPlanet")));
	scene::TerrainPlanet body;
	body.Position = desc.Frame.Position;
	body.Radius = BALL;
	client.Store.Set(planet, body);
	client.Store.SetParent(planet, scene::TerrainInstanceOf(client.Store));
	physics::SyncBroadphase(client.Store);
	const Vector3 beside = (Vector3{0.0f, -1.0f, 0.0f} + Vector3{0.0f, 0.0f, 0.04f}).Unit();
	client.Store.Set(client.Root, scene::Transform{CFrame(body.Position + beside * (BALL + 1.5f))});
	client.Store.Set(client.Root, scene::Motion{});
	client.Frames(200);
	client.Input().Down.Set(scene::KeyCode::W, true);
	const Vector3 begun = client.Store.Get<scene::Transform>(client.Root)->Frame.Position;
	const Vector3 ahead = client.Eye().LookVector();
	float jump = 0.0f, tilt = 0.0f;
	for (int frame = 0; frame < 240; ++frame) {
		const CFrame eye = client.Eye();
		(void)scene::ApplyLocalIntent(client.Store);
		client.Frames(1);
		const Vector3 up =
			(client.Store.Get<scene::Transform>(client.Root)->Frame.Position - body.Position).Unit();
		jump = std::max(jump, client.Eye().LookVector().Angle(eye.LookVector()));
		tilt = std::max(tilt, std::abs(client.Eye().RightVector().Dot(up)));
	}
	const Vector3 gone = client.Store.Get<scene::Transform>(client.Root)->Frame.Position - begun;
	CHECK(gone.Magnitude() > 15.0f);
	CHECK(gone.Unit().Dot(ahead) > 0.9f);
	CHECK(jump < 0.01f);
	CHECK(tilt < 0.002f);
}

TEST_CASE("a respawn keeps the player's zoom, however far off the last body fell", "[game][playermodule]") {
	using namespace game_player_module_test;
	Client client;
	client.Input().Down.Set(scene::KeyCode::I, true);
	client.Frames(10);
	client.Input().Down.Set(scene::KeyCode::I, false);
	client.Frames(1);
	const CFrame before = client.Eye();
	const float zoom = (before.Position - client.Head()).Magnitude();

	client.Model = scene::LoadCharacter(client.Store, client.Player, CFrame(Vector3{0.0f, 3.0f, -25.0f}));
	REQUIRE(client.Model != ecs::NULL_ENTITY);
	client.Root = client.Store.Get<scene::Character>(client.Model)->Root;
	client.Frames(2);
	CHECK((client.Eye().Position - client.Head()).Magnitude() == Approx(zoom).margin(0.05f));
	CHECK(client.Eye().LookVector().Dot(before.LookVector()) == Approx(1.0f).margin(1e-3f));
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

TEST_CASE("an eye turned low goes along the ground a hand over it, without a jump", "[game][playermodule]") {
	using namespace game_player_module_test;
	for (const float lean : {0.0f, 12.0f}) {
		INFO("ground that leans by " << lean << " degrees");
		Client client;
		client.Frames(120);
		// Ground behind the character that climbs away from it, or the level floor alone.
		const Vector3 back = Flat(client.Eye().Position - client.Head());
		const CFrame slope = CFrame::LookAt(Vector3{}, back) * CFrame::Angles(lean * DEGREE, 0.0f, 0.0f);
		if (lean > 0.0f)
			client.Part(
				slope * CFrame(slope.VectorToObjectSpace(back * 2.0f)) * CFrame(Vector3{0, -1, -20}),
				{40, 2, 40}
			);
		physics::SyncBroadphase(client.Store);
		const auto over = [&](const Vector3 &eye) {
			const float floor = eye.Y;
			if (lean == 0.0f) return floor;
			return std::min(floor, (eye - back * 2.0f).Dot(slope.UpVector()));
		};
		client.Input().Buttons = static_cast<uint8_t>(1u << static_cast<uint8_t>(scene::MouseButton::Right));
		float least = 100.0f, furthest = 0.0f;
		Vector3 last = client.Eye().Position;
		// From 17 degrees over the head to as many under it, and back.
		for (int frame = 0; frame < 480; ++frame) {
			client.Input().FrameMouseDelta =
				core::Vector2{0.0f, (frame < 240 ? -0.0035f : 0.0035f) / 0.0035f};
			client.Frames(1);
			const Vector3 eye = client.Eye().Position;
			least = std::min(least, over(eye));
			furthest = std::max(furthest, (eye - last).Magnitude());
			last = eye;
		}
		CHECK(least > 0.2f);
		CHECK(least < 0.3f);
		CHECK(furthest < 0.35f);
	}
}

<<<<<<< /home/declan/.cache/planets/lanes/eye/src/mono.engine/game/tests/PlayerModule.cpp
TEST_CASE(
	"an eye that looks up from right below stays over the ground its character stands in",
	"[game][playermodule]"
) {
	using namespace game_player_module_test;
	Client client;
	client.Frames(120);
	// A foot that reaches through the floor. Whoever steps out of it at its far end is below the ground.
	const Entity foot = client.Part(CFrame(Vector3{0, 0, 0}), {1, 8.4f, 1});
	REQUIRE(client.Store.SetParent(foot, client.Model));
	physics::SyncBroadphase(client.Store);
	client.Input().Buttons = static_cast<uint8_t>(1u << static_cast<uint8_t>(scene::MouseButton::Right));
	float least = 100.0f;
	for (int frame = 0; frame < 240; ++frame) {
		client.Input().FrameMouseDelta = core::Vector2{0.0f, -8.0f};
		client.Frames(1);
		least = std::min(least, client.Eye().Position.Y);
	}
	CHECK(client.Eye().LookVector().Y > 0.99f);
	CHECK(least > 0.2f);
}

=======
>>>>>>> /home/declan/.cache/planets/lanes/eye/tmp/theirs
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

	// Another player standing behind the first does not: the arm reaches past
	// whatever is in a player's character.
	const Entity other = scene::AddPlayer(client.Store, "Other", false, 2);
	const Entity body = scene::LoadCharacter(client.Store, other, CFrame(Vector3{40.0f, 3.0f, 0.0f}));
	REQUIRE(client.Store.SetParent(wall, body));
	client.Frames(120);
	CHECK((client.Eye().Position - client.Head()).Magnitude() == Approx(clear).margin(0.05f));
	REQUIRE(client.Store.SetParent(wall, scene::WorkspaceOf(client.Store)));
	client.Frames(2);
	REQUIRE((client.Eye().Position - client.Head()).Magnitude() < clear / 2.0f);

	// Gone, and the arm eases back out to the player's own zoom.
	client.Store.DestroyInstance(wall);
	physics::SyncBroadphase(client.Store);
	client.Frames(120);
	CHECK((client.Eye().Position - client.Head()).Magnitude() == Approx(clear).margin(0.05f));
}

TEST_CASE(
	"an arm through a wormhole is blocked past the far mouth and not behind the near one",
	"[game][playermodule]"
) {
	using namespace game_player_module_test;
	// The camera looks down at the head at each pitch, so the arm rises
	// behind it into the doorway.
	for (const float pitch : {0.0f, 20.0f, 45.0f, 70.0f}) {
		CAPTURE(pitch);
		Client client;
		const Vector3 along = client.PitchArm(pitch * DEGREE);
		const float clear = (client.Eye().Position - client.Head()).Magnitude();
		REQUIRE(clear > 5.0f);

		// A round doorway two and a half metres down the arm, facing along it, and its far
		// mouth a hundred metres away in the same orientation: a straight pass.
		const CFrame near = CFrame::LookAt(client.Head() + along * 2.5f, client.Head() + along * 3.5f);
		const CFrame far(near.Position + Vector3{100.0f, 0.0f, 0.0f}, near.Rotation());
		const auto mouth = [&](const CFrame &frame) {
			const Entity made =
				client.Store.CreateInstance(ecs::Classes::Find(core::Name("Wormhole")), "Mouth");
			client.Store.SetParent(made, scene::WorkspaceOf(client.Store));
			client.Store.Set(made, scene::Transform{frame});
			return made;
		};
		const Entity a = mouth(near);
		const Entity b = mouth(far);
		REQUIRE(client.Store.SetProperty(a, core::Name("Destination"), &b, sizeof(b)));
		auto &shape = *client.Store.GetMutable<scene::Wormhole>(a);
		shape.Shape = scene::WormholeShape::Disc;
		shape.Size = Vector3{3.0f, 3.0f, 0.03f};
		shape.Depth = 0.05f;

		// A wall two metres past the near mouth in this space is behind the
		// doorway, so the arm, which goes through, is not pulled in.
		const Entity behind = client.Part(
			CFrame::LookAt(near.Position + along * 2.0f, near.Position), Vector3{20.0f, 20.0f, 0.2f}
		);
		physics::SyncBroadphase(client.Store);
		client.Frames(120);
		CHECK((client.Eye().Position - client.Head()).Magnitude() == Approx(clear).margin(0.05f));
		CHECK(scene::LocalTransparencyOf(client.Store, behind) == 0.0f);

		// The arm runs down the doorway's axis at every pitch: it enters just
		// short of the mouth and leaves the far one on its axis heading the
		// same way.
		client.Store.DestroyInstance(behind);
		const Vector3 wall = far.Position + along * 3.0f;
		const Entity past = client.Part(CFrame::LookAt(wall, far.Position), Vector3{20.0f, 20.0f, 0.2f});
		physics::SyncBroadphase(client.Store);
		const auto traced =
			physics::TraceWormholeArm(client.Store, client.Head(), client.Head() + along * clear);
		REQUIRE(traced.has_value());
		REQUIRE(traced->Exits);
		CHECK(traced->EntryDistance < 2.5f);
		CHECK(traced->EntryDistance > 2.3f);
		CHECK(traced->ExitDirection.Dot(along) == Approx(1.0f).margin(1e-4f));
		CHECK((traced->ExitPosition - far.Position).Cross(along).Magnitude() < 1e-3f);

		// The wall past the far mouth is in the way: the arm stops short of it
		// by the occlusion margin, counting the arm before the doorway and
		// through the throat.
		const float toWall = (wall - traced->ExitPosition).Dot(traced->ExitDirection) - 0.1f;
		REQUIRE(toWall > 0.0f);
		client.Frames(2);
		const float pulled = (client.Eye().Position - client.Head()).Magnitude();
		CHECK(pulled == Approx(clear - traced->ExitLength + toWall - 0.15f).margin(0.05f));
		CHECK(pulled < clear - 1.0f);
		CHECK(scene::LocalTransparencyOf(client.Store, past) > 0.0f);
	}
}

TEST_CASE(
	"an arm through a mouth into another world is blocked by a wall past the far mouth there",
	"[game][playermodule]"
) {
	using namespace game_player_module_test;
	for (const float pitch : {0.0f, 20.0f, 45.0f, 70.0f}) {
		CAPTURE(pitch);
		Client client;
		const Vector3 along = client.PitchArm(pitch * DEGREE);
		const float clear = (client.Eye().Position - client.Head()).Magnitude();
		REQUIRE(clear > 5.0f);

		// The far world: a wall three metres past its mouth, a hundred metres
		// along in the shared frame. This world holds only the stand-in there.
		const core::Name farName("far-world");
		ecs::Store far{"far-world"};
		scene::InstallServices(far);
		physics::PreparePhysicsWorld(far);
		const CFrame near = CFrame::LookAt(client.Head() + along * 2.5f, client.Head() + along * 3.5f);
		const CFrame farMouth(near.Position + Vector3{100.0f, 0.0f, 0.0f}, near.Rotation());
		const Vector3 wall = farMouth.Position + along * 3.0f;
		scene::PartDesc desc;
		desc.Frame = CFrame::LookAt(wall, farMouth.Position);
		desc.Size = Vector3{20.0f, 20.0f, 0.2f};
		desc.Simulated = false;
		const Entity farWall = scene::MakePart(far, desc);
		far.SetParent(farWall, scene::WorkspaceOf(far));
		physics::SyncBroadphase(far);

		const auto mouth = [&](const CFrame &frame) {
			const Entity made =
				client.Store.CreateInstance(ecs::Classes::Find(core::Name("Wormhole")), "Mouth");
			client.Store.SetParent(made, scene::WorkspaceOf(client.Store));
			client.Store.Set(made, scene::Transform{frame});
			return made;
		};
		const Entity a = mouth(near);
		const Entity standIn = mouth(farMouth);
		REQUIRE(client.Store.SetProperty(a, core::Name("Destination"), &standIn, sizeof(standIn)));
		auto &shape = *client.Store.GetMutable<scene::Wormhole>(a);
		shape.Shape = scene::WormholeShape::Disc;
		shape.Size = Vector3{3.0f, 3.0f, 0.03f};
		shape.Depth = 0.05f;
		shape.DestinationWorld = farName;

		// The host's half, between frames: each asked cast is answered in the
		// far world it names.
		size_t answered = 0;
		const auto frames = [&](int count) {
			for (int frame = 0; frame < count; ++frame) {
				client.Frames(1);
				answered += physics::ServeWormholeFarCasts(client.Store, [&](scene::WormholeFarCast &cast) {
					if (cast.World != farName) return false;
					physics::RaycastWormholeFarCast(far, cast);
					return true;
				});
			}
		};

		const auto traced =
			physics::TraceWormholeArm(client.Store, client.Head(), client.Head() + along * clear);
		REQUIRE(traced.has_value());
		REQUIRE(traced->Exits);
		CHECK(traced->ExitWorld == farName);
		CHECK(!traced->FarDistance.has_value());
		CHECK(traced->EntryDistance < 2.5f);
		CHECK(traced->EntryDistance > 2.3f);
		CHECK(traced->ExitDirection.Dot(along) == Approx(1.0f).margin(1e-4f));
		const float toWall = (wall - traced->ExitPosition).Dot(traced->ExitDirection) - 0.1f;
		REQUIRE(toWall > 0.0f);
		REQUIRE(toWall < traced->ExitLength);

		// Nothing stands past the stand-in in this world, so only the far
		// world's answer, a frame behind, pulls the arm in.
		frames(3);
		CHECK(answered > 0);
		const auto asked =
			physics::AskWormholeArm(client.Store, client.Head(), client.Head() + along * clear);
		REQUIRE(asked.has_value());
		REQUIRE(asked->FarDistance.has_value());
		CHECK(*asked->FarDistance == Approx(toWall).margin(1e-3f));
		const float pulled = (client.Eye().Position - client.Head()).Magnitude();
		CHECK(pulled == Approx(clear - traced->ExitLength + toWall - 0.15f).margin(0.05f));
		CHECK(pulled < clear - 1.0f);

		// Gone from the far world, and the arm eases back out.
		far.DestroyInstance(farWall);
		physics::SyncBroadphase(far);
		frames(120);
		CHECK((client.Eye().Position - client.Head()).Magnitude() == Approx(clear).margin(0.05f));
	}
}

TEST_CASE(
	"a thumb in the lower left walks, the jump button jumps, a pinch zooms and a drag turns",
	"[game][playermodule][touch]"
) {
	using namespace game_player_module_test;
	Client client(true);

	// The touch controls were built for a touch screen.
	const Entity playerGui = client.Store.FindFirstChild(client.Player, "PlayerGui");
	const Entity touchGui = client.Store.FindFirstChild(playerGui, "TouchGui");
	REQUIRE(touchGui != ecs::NULL_ENTITY);
	REQUIRE(client.Store.FindFirstChild(touchGui, "JumpButton") != ecs::NULL_ENTITY);

	// A thumb lands in the lower left and pushes up the full stick radius:
	// forward, away from the camera.
	client.Touch(scene::TouchEventKind::Started, 1, {200.0f, 600.0f}, {200.0f, 600.0f});
	client.Touch(scene::TouchEventKind::Moved, 1, {200.0f, 540.0f}, {200.0f, 600.0f}, {0.0f, -60.0f});
	client.Frames(1);
	game::MoveInput walking = game::ReadLocalMove(client.Store, client.Player);
	REQUIRE(game::ApplyMoveInput(client.Store, client.Player, walking));
	const scene::IntentCommand command = scene::CommandOf(client.Store, client.Humanoid);
	CHECK(command.Move.Magnitude() == Approx(1.0f).margin(1e-3f));
	CHECK(command.Move.Dot(Flat(client.Eye().LookVector())) == Approx(1.0f).margin(1e-3f));
	CHECK_FALSE(walking.Jump);

	// The thumb lifts and the walk stops.
	client.Touch(scene::TouchEventKind::Ended, 1, {200.0f, 540.0f}, {200.0f, 600.0f});
	client.Frames(1);
	CHECK(game::ReadLocalMove(client.Store, client.Player).Direction.Magnitude() == 0.0f);

	// Above that corner, and right of it, a finger is the camera's.
	client.Touch(scene::TouchEventKind::Started, 8, {200.0f, 200.0f}, {200.0f, 200.0f});
	client.Touch(scene::TouchEventKind::Moved, 8, {200.0f, 140.0f}, {200.0f, 200.0f}, {0.0f, -60.0f});
	client.Frames(1);
	CHECK(game::ReadLocalMove(client.Store, client.Player).Direction.Magnitude() == 0.0f);
	client.Touch(scene::TouchEventKind::Ended, 8, {200.0f, 140.0f}, {200.0f, 200.0f});
	client.Touch(scene::TouchEventKind::Started, 9, {700.0f, 600.0f}, {700.0f, 600.0f});
	client.Touch(scene::TouchEventKind::Moved, 9, {700.0f, 660.0f}, {700.0f, 600.0f}, {0.0f, 60.0f});
	client.Frames(1);
	CHECK(game::ReadLocalMove(client.Store, client.Player).Direction.Magnitude() == 0.0f);
	client.Touch(scene::TouchEventKind::Ended, 9, {700.0f, 660.0f}, {700.0f, 600.0f});

	// A finger on the jump button, low on the right, holds jump.
	const core::Vector2 jump{1600.0f - 110.0f, 900.0f - 150.0f};
	client.Touch(scene::TouchEventKind::Started, 2, jump, jump);
	client.Frames(1);
	CHECK(game::ReadLocalMove(client.Store, client.Player).Jump);
	CHECK(game::ReadLocalMove(client.Store, client.Player).Direction.Magnitude() == 0.0f);
	client.Touch(scene::TouchEventKind::Ended, 2, jump, jump);
	client.Frames(1);
	scene::ConsumeLocalJump(client.Store);
	client.Frames(1);
	CHECK_FALSE(game::ReadLocalMove(client.Store, client.Player).Jump);

	// The camera half of the same screen.
	const float start = (client.Eye().Position - client.Head()).Magnitude();
	const CFrame facing = client.Eye();

	// Fingers spreading to twice their distance halve the zoom, and lifting one
	// leaves the other to turn.
	client.Touch(scene::TouchEventKind::Started, 4, {1000.0f, 400.0f}, {1000.0f, 400.0f});
	client.Touch(scene::TouchEventKind::Started, 5, {1200.0f, 400.0f}, {1200.0f, 400.0f});
	client.Touch(scene::TouchEventKind::Moved, 5, {1400.0f, 400.0f}, {1200.0f, 400.0f}, {200.0f, 0.0f});
	client.Touch(scene::TouchEventKind::Ended, 4, {1000.0f, 400.0f}, {1000.0f, 400.0f});
	client.Frames(1);
	CHECK((client.Eye().Position - client.Head()).Magnitude() == Approx(start / 2.0f).margin(0.05f));
	CHECK(Flat(client.Eye().LookVector()).Angle(Flat(facing.LookVector())) == Approx(0.0f).margin(0.01f));
	client.Touch(scene::TouchEventKind::Moved, 5, {1500.0f, 400.0f}, {1200.0f, 400.0f}, {100.0f, 0.0f});
	client.Touch(scene::TouchEventKind::Ended, 5, {1500.0f, 400.0f}, {1200.0f, 400.0f});
	client.Frames(1);
	CHECK(Flat(client.Eye().LookVector()).Angle(Flat(facing.LookVector())) == Approx(0.6f).margin(0.01f));

	// One thumb walks while the other looks: the two are not a pinch, and
	// lifting the looking one leaves the walk.
	const float zoomed = (client.Eye().Position - client.Head()).Magnitude();
	client.Touch(scene::TouchEventKind::Started, 6, {200.0f, 600.0f}, {200.0f, 600.0f});
	client.Touch(scene::TouchEventKind::Moved, 6, {200.0f, 540.0f}, {200.0f, 600.0f}, {0.0f, -60.0f});
	client.Touch(scene::TouchEventKind::Started, 7, {1200.0f, 400.0f}, {1200.0f, 400.0f});
	client.Touch(scene::TouchEventKind::Moved, 7, {1100.0f, 400.0f}, {1200.0f, 400.0f}, {-100.0f, 0.0f});
	client.Frames(1);
	CHECK(Flat(client.Eye().LookVector()).Angle(Flat(facing.LookVector())) == Approx(0.0f).margin(0.01f));
	CHECK((client.Eye().Position - client.Head()).Magnitude() == Approx(zoomed).margin(0.05f));
	client.Touch(scene::TouchEventKind::Ended, 7, {1100.0f, 400.0f}, {1200.0f, 400.0f});
	client.Frames(1);
	CHECK(
		game::ReadLocalMove(client.Store, client.Player).Direction.Magnitude() == Approx(1.0f).margin(1e-3f)
	);
	client.Touch(scene::TouchEventKind::Ended, 6, {200.0f, 540.0f}, {200.0f, 600.0f});
	client.Frames(1);
	CHECK(game::ReadLocalMove(client.Store, client.Player).Direction.Magnitude() == 0.0f);

	// The jump button is pressed where the game put it, and not where it was.
	const Entity button = client.Store.FindFirstChild(touchGui, "JumpButton");
	const core::UDim2 middle{0.5f, 0.0f, 0.5f, 0.0f};
	REQUIRE(client.Store.SetProperty(button, core::Name("Position"), &middle, sizeof(middle)));
	client.Frames(2);
	client.Touch(scene::TouchEventKind::Started, 10, {800.0f, 450.0f}, {800.0f, 450.0f});
	client.Frames(1);
	CHECK(game::ReadLocalMove(client.Store, client.Player).Jump);
	client.Touch(scene::TouchEventKind::Ended, 10, {800.0f, 450.0f}, {800.0f, 450.0f});
	client.Frames(1);
	scene::ConsumeLocalJump(client.Store);
	client.Touch(scene::TouchEventKind::Started, 11, jump, jump);
	client.Frames(1);
	CHECK_FALSE(game::ReadLocalMove(client.Store, client.Player).Jump);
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

TEST_CASE("Tab shows and hides the chat window, except while somebody types", "[game][playermodule]") {
	using namespace game_player_module_test;
	Client client;
	REQUIRE(gui::InstallGuiServices(client.Store) != ecs::NULL_ENTITY);
	const auto tab = [&client] {
		client.Input().Down.Set(scene::KeyCode::Tab, true);
		client.Frames(2);
		client.Input().Down.Set(scene::KeyCode::Tab, false);
		client.Frames(2);
	};
	// Without a chat window the key does nothing and raises nothing.
	tab();

	// The shape `client::InstallDefaultChat`'s script builds, made as a client script
	// makes it. A server's row would be projected, and the scripts would change its copy.
	const auto make = [&client](const char *className, const char *name, Entity parent) {
		const Entity made = script::CreateScriptInstance(client.Store, className, parent, true).Instance;
		REQUIRE(made != ecs::NULL_ENTITY);
		REQUIRE(client.Store.SetInstanceName(made, name));
		return made;
	};
	const Entity playerGui = client.Store.FindFirstChild(client.Player, "PlayerGui");
	REQUIRE(playerGui != ecs::NULL_ENTITY);
	const Entity window = make("Frame", "Window", make("ScreenGui", "Chat", playerGui));
	const Entity entry = make("TextBox", "Entry", window);
	const auto shown = [&] { return client.Store.Get<gui::Element>(window)->Visible; };
	REQUIRE(shown());

	// One press is one change, however long it is held.
	client.Input().Down.Set(scene::KeyCode::Tab, true);
	client.Frames(30);
	CHECK_FALSE(shown());
	client.Input().Down.Set(scene::KeyCode::Tab, false);
	client.Frames(2);
	CHECK_FALSE(shown());
	tab();
	CHECK(shown());

	// The text box has the keyboard, so its Tab is not the game's.
	REQUIRE(gui::Focus(client.Store, entry));
	tab();
	CHECK(shown());
	REQUIRE(gui::Focus(client.Store, ecs::NULL_ENTITY));
	client.Frames(1);
	tab();
	CHECK_FALSE(shown());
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
