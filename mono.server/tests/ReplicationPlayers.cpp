// Keys pressed on a client walk its character on a real server. Split from
// Replication.cpp so the runner can run the two side by side; the case runs a
// real 60 Hz server process. Several players sharing one server is
// e2e/PlayersShareServer.cpp.

#include "fixtures/ReplicationRemote.hpp"

#include <engine/scene/characters/CharacterState.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("server.replication-players")
TEST_DEPENDS("engine.scene.registration")

using namespace server_replication_test;

TEST_CASE("WASD on a client walks its character on the server", "[server][replication]") {
	// **`e2e/PlayersShareServer.cpp` sends a direction; this one presses a
	// key.** `Remote::Walk` hands `EncodeMoveInput` a vector the test chose, which leaves the
	// whole client half untested: which world direction W means, that the camera
	// is what it is measured against, that an unfocused window walks nobody, and
	// that the space bar leaves the ground. Every one of those is arithmetic in
	// `scene::CameraRelative` and `game::ReadLocalMove` that a hand-built vector
	// steps straight over - `Remote::Press` writes what the default
	// `ControlModule` would and `Remote::SubmitMove` runs `Client::SubmitMove`'s
	// body.
	//
	// **One case and not five, because the five share a server.** Standing a
	// process up and joining it costs about a second; the keys do not interact,
	// so what is worth paying for once is the world and not the assertion.
	if (!ServerAvailable()) {
		SKIP("the server program is not built into this preset");
	}

	// A floor wide enough that a character walking for a second in any of four
	// directions is still on it, and a spawn to start from.
	const std::filesystem::path scene =
		std::filesystem::temp_directory_path() / "server_replication_wasd.luau";
	{
		std::ofstream file(scene, std::ios::trunc);
		REQUIRE(file);
		file << "local floor = Instance.new(\"Part\")\n"
			 << "floor.Name = \"SpawnLocation\"\n"
			 << "floor.Size = Vector3.new(400, 4, 400)\n"
			 << "floor.Position = Vector3.new(0, -2, 0)\n"
			 << "floor.Anchored = true\n"
			 << "floor.Parent = workspace\n";
	}

	Remote client;
	REQUIRE(client.Start(0, scene.string()));
	REQUIRE(client.Join(400));
	// The first scripts of a joined client read their own player.
	CHECK(client.World.Alive(client.Mine));
	REQUIRE(client.Wait(
		[&] {
			return client.Mine != engine::ecs::NULL_ENTITY &&
				   engine::scene::CharacterOf(client.World, client.Mine) != engine::ecs::NULL_ENTITY;
		},
		400
	));

	REQUIRE(client.Mine != engine::ecs::NULL_ENTITY);
	REQUIRE(engine::scene::CharacterOf(client.World, client.Mine) != engine::ecs::NULL_ENTITY);

	// Looking down -Z, the camera's rest heading. Stated rather than assumed:
	// every expectation below is a direction in *this* frame.
	client.LookAlong(0.0f);

	using engine::scene::KeyCode;

	// How far counts as walking. **A metre**, which is a fifteenth of a second
	// at `WalkSpeed` and hundreds of times the wire's own quantisation - so it
	// separates "walked" from both "stood still" and "drifted".
	constexpr float WALKED = 1.0f;

	// Long enough for the round trip to matter: the input crosses a socket, the
	// server applies it on its own tick, and the new pose comes back as ordinary
	// replicated state. Nothing here simulates the character locally.
	constexpr int HELD = 90;

	const engine::core::Vector3 start = client.MyPosition();

	// **W is away from the camera**, which with a yaw of zero is -Z. This is the
	// assertion that would catch a keycode table wired to the wrong axis, and it
	// is the one a hand-built direction can never make.
	const engine::core::Vector3 north = client.Hold({KeyCode::W}, HELD);
	CHECK(north.Z < start.Z - WALKED);
	CHECK(std::abs(north.X - start.X) < WALKED);

	// S is back the other way, and past where it started rather than merely
	// slower - a character that only ever walked forwards would pass a test that
	// asked for "moved".
	const engine::core::Vector3 south = client.Hold({KeyCode::S}, HELD * 2);
	CHECK(south.Z > north.Z + WALKED);

	// D is the camera's right, which at this yaw is +X, and A is its mirror.
	const engine::core::Vector3 east = client.Hold({KeyCode::D}, HELD);
	CHECK(east.X > south.X + WALKED);

	const engine::core::Vector3 west = client.Hold({KeyCode::A}, HELD * 2);
	CHECK(west.X < east.X - WALKED);

	// **Nothing held is nothing moved**, and this is not a tautology about the
	// keyboard: `Humanoid::MoveDirection` is a field the server keeps, so a
	// client that stopped sending - or one whose released keys still read as
	// held - leaves a character walking for ever. A zero move sent every tick
	// is what stops it.
	const engine::core::Vector3 released = client.Hold({}, HELD);
	const engine::core::Vector3 stillThere = client.Hold({}, HELD);
	CHECK(std::abs(stillThere.X - released.X) < WALKED);
	CHECK(std::abs(stillThere.Z - released.Z) < WALKED);

	// **A quarter turn, and W now means what the camera means.** This is the
	// whole reason `Player:Move` takes `relativeToCamera` - a game
	// whose forward key stopped meaning forward when the camera turned is the
	// one thing every player notices immediately. Yaw is measured about +Y, so a
	// positive quarter turn puts "away from the camera" along -X.
	client.LookAlong(std::numbers::pi_v<float> * 0.5f);
	const engine::core::Vector3 turned = client.Hold({KeyCode::W}, HELD);
	CHECK(turned.X < stillThere.X - WALKED);

	// **And the space bar leaves the floor.** Jumping is the half that fails on
	// its own: walking writes a horizontal velocity whatever the ground says,
	// while a jump reads `Humanoid::Grounded` and does nothing without it - so a
	// broken ground query is invisible to every check above and is the entire
	// bug to somebody holding space. Sampled at every tick because the apex is
	// between two of them.
	client.LookAlong(0.0f);
	client.Press({});
	client.Tick();

	const float ground = client.MyPosition().Y;

	// **Tapped rather than held.** A tap latches one jump until a submission
	// carries it, and the input channel is unreliable by design: a single
	// datagram that does not arrive is a jump that silently did not happen.
	// Releasing between presses is what a player does with a jump key anyway,
	// and it makes the test measure the behaviour instead of the loss rate.
	float apex = ground;
	for (int tick = 0; tick < HELD; tick++) {
		client.Press(
			tick % 2 == 0 ? std::initializer_list<KeyCode>{KeyCode::Space} : std::initializer_list<KeyCode>{}
		);
		client.SubmitMove();
		client.Tick();
		apex = std::max(apex, client.MyPosition().Y);
		std::this_thread::sleep_for(std::chrono::milliseconds(4));
	}

	CHECK(apex > ground + WALKED);

	// What this player sets on its own body goes with its moves, and comes back
	// as the server's word: raised, let go, stood up, put down.
	const auto humanoid =
		client.World.Get<engine::scene::Character>(engine::scene::CharacterOf(client.World, client.Mine))
			->Humanoid;
	// Long enough for the last jump to have landed.
	const float standing = client.Hold({}, HELD * 6).Y;
	REQUIRE(engine::scene::SetLocalHipHeight(client.World, humanoid, 2.0f));
	CHECK(std::abs(client.Hold({}, HELD).Y - standing - 2.0f) < 0.1f);
	CHECK(client.World.Get<engine::scene::Humanoid>(humanoid)->HipHeight == 2.0f);
	REQUIRE(engine::scene::SetLocalPlatformStand(client.World, humanoid, true));
	const float lying = client.Hold({KeyCode::W}, HELD * 2).Y;
	CHECK(lying < standing + 0.1f);
	CHECK(engine::scene::CharacterStateOf(client.World, humanoid).Text() == engine::scene::PLATFORM_STATE);
	REQUIRE(engine::scene::SetLocalHipHeight(client.World, humanoid, 0.0f));
	REQUIRE(engine::scene::SetLocalPlatformStand(client.World, humanoid, false));
	CHECK(std::abs(client.Hold({}, HELD * 2).Y - standing) < 0.1f);
	CHECK(engine::scene::CharacterStateOf(client.World, humanoid).Text() != engine::scene::PLATFORM_STATE);

	std::error_code ignored;
	std::filesystem::remove(scene, ignored);
}
