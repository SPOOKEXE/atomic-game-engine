#include <engine/core/Bytes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Play.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/script/PortalTransfer.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <limits>

TEST_SUITE_ID("engine.game.play");

namespace {
	TEST_CASE(
		"movement carries client tick duration independently of world time", "[game][play][move-input]"
	) {
		using namespace engine;
		game::MoveInput input{{0, 0, 1}, true, 1.0 / 120};
		const auto bytes = game::EncodeMoveInput(input);
		game::MoveInput decoded;
		REQUIRE(game::DecodeMoveInput(bytes, decoded));
		CHECK(decoded.Direction == input.Direction);
		CHECK(decoded.Jump);
		CHECK(decoded.StepSeconds == input.StepSeconds);
		for (double step :
			 {-1.0,
			  -std::numeric_limits<double>::infinity(),
			  std::numeric_limits<double>::infinity(),
			  std::numeric_limits<double>::quiet_NaN()}) {
			input.StepSeconds = step;
			CHECK_FALSE(game::DecodeMoveInput(game::EncodeMoveInput(input), decoded));
			CHECK(decoded.StepSeconds == 1.0 / 120);
		}
		input.StepSeconds = 0;
		REQUIRE(game::DecodeMoveInput(game::EncodeMoveInput(input), decoded));
		CHECK(decoded.StepSeconds == 0);
		input.StepSeconds = 2;
		REQUIRE(game::DecodeMoveInput(game::EncodeMoveInput(input), decoded));
		CHECK(decoded.StepSeconds == script::MAXIMUM_PLAYER_INPUT_STEP);
		for (size_t length = 0; length < bytes.size(); ++length)
			CHECK_FALSE(game::DecodeMoveInput(std::span(bytes).first(length), decoded));
		auto extra = bytes;
		extra.push_back(std::byte{0});
		CHECK_FALSE(game::DecodeMoveInput(extra, decoded));
	}
	TEST_CASE("movement carries what its player set on the body", "[game][play][move-input]") {
		using namespace engine;
		game::MoveInput input{{1, 0, 0}, false, 1.0 / 60};
		game::MoveInput decoded;
		REQUIRE(game::DecodeMoveInput(game::EncodeMoveInput(input), decoded));
		CHECK_FALSE((decoded.EditsHipHeight || decoded.EditsPlatformStand));
		input.EditsHipHeight = input.EditsPlatformStand = input.PlatformStand = true;
		input.HipHeight = 1e9f;
		REQUIRE(game::DecodeMoveInput(game::EncodeMoveInput(input), decoded));
		CHECK((decoded.EditsHipHeight && decoded.EditsPlatformStand && decoded.PlatformStand));
		CHECK(decoded.HipHeight == scene::MAXIMUM_HIP_HEIGHT);
		input.HipHeight = std::numeric_limits<float>::quiet_NaN();
		CHECK_FALSE(game::DecodeMoveInput(game::EncodeMoveInput(input), decoded));
	}
	TEST_CASE("movement carries the crossing its view had followed", "[game][play][move-input]") {
		using namespace engine;
		game::MoveInput input{{1, 0, 0}, false, 1.0 / 60};
		input.HasTransit = true;
		input.TransitSerial = 7;
		input.TransitRotation[1] = 1.0f;
		input.TransitRotation[3] = 0.0f;
		game::MoveInput decoded;
		REQUIRE(game::DecodeMoveInput(game::EncodeMoveInput(input), decoded));
		CHECK(decoded.HasTransit);
		CHECK(decoded.TransitSerial == 7);
		CHECK(decoded.TransitRotation[1] == 1.0f);
		CHECK(decoded.TransitRotation[3] == 0.0f);

		// An older sender's shorter message still decodes, with no crossing.
		input.HasTransit = false;
		REQUIRE(game::DecodeMoveInput(game::EncodeMoveInput(input), decoded));
		CHECK_FALSE(decoded.HasTransit);

		// A rotation that is not one is refused rather than applied.
		input.HasTransit = true;
		input.TransitRotation[1] = 0.0f;
		CHECK_FALSE(game::DecodeMoveInput(game::EncodeMoveInput(input), decoded));
		input.TransitRotation[1] = std::numeric_limits<float>::quiet_NaN();
		CHECK_FALSE(game::DecodeMoveInput(game::EncodeMoveInput(input), decoded));
	}
	TEST_CASE(
		"native player motion carries one pose and connection input frontier", "[game][play][player-motion]"
	) {
		using namespace engine;
		game::PlayerMotion sample{};
		sample.Player = ecs::Entity{1};
		sample.Root = ecs::Entity{2};
		sample.Motion.DestinationIncarnation = 202;
		sample.Motion.DestinationTick = 50;
		sample.Motion.InputTick = 9000;
		sample.Motion.Frame = core::CFrame(core::Vector3{3, 4, 5});
		sample.Motion.Linear = {1, 2, 3};
		sample.Motion.WalkSpeed = 16;
		sample.Motion.JumpSpeed = 7;
		sample.Motion.Grounded = true;
		sample.Motion.SimulationSeconds = 1.25;
		const auto bytes = game::EncodePlayerMotion(sample);
		REQUIRE_FALSE(bytes.empty());
		game::PlayerMotion decoded;
		REQUIRE(game::DecodePlayerMotion(bytes, decoded));
		CHECK(decoded.Player == sample.Player);
		CHECK(decoded.Root == sample.Root);
		CHECK(decoded.Motion.InputTick == 9000);
		CHECK(decoded.Motion.DestinationTick == 50);
		CHECK(decoded.Motion.SimulationSeconds == 1.25);
		CHECK(decoded.Motion.DestinationIncarnation == 202);
		CHECK(decoded.Motion.Frame.Position == sample.Motion.Frame.Position);
		CHECK(decoded.Motion.Linear == sample.Motion.Linear);
		CHECK(decoded.Motion.Grounded);
		bool prefixesRefused = true;
		for (size_t count = 0; count < bytes.size(); ++count)
			prefixesRefused &= !game::DecodePlayerMotion(std::span(bytes).first(count), decoded);
		CHECK(prefixesRefused);
		CHECK(decoded.Motion.InputTick == 9000);
		auto extra = bytes;
		extra.push_back(std::byte{0});
		CHECK_FALSE(game::DecodePlayerMotion(extra, decoded));
		for (const double invalid :
			 {-1.0, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
			sample.Motion.SimulationSeconds = invalid;
			CHECK(game::EncodePlayerMotion(sample).empty());
			core::ByteWriter badTime;
			badTime.WriteDouble(invalid);
			auto malformed = bytes;
			std::copy(badTime.Bytes().begin(), badTime.Bytes().end(), malformed.end() - sizeof(double));
			CHECK_FALSE(game::DecodePlayerMotion(malformed, decoded));
			CHECK(decoded.Motion.SimulationSeconds == 1.25);
		}
		sample.Motion.SimulationSeconds = 1.25;
		sample.Root = sample.Player;
		CHECK(game::EncodePlayerMotion(sample).empty());
		sample.Root = ecs::Entity{2};
		sample.Motion.InputTick = 0;
		CHECK(game::EncodePlayerMotion(sample).empty());
	}

	using engine::game::DecodeTeleportRequest;
	using engine::game::DecodeTeleportResult;
	using engine::game::EncodeTeleportRequest;
	using engine::game::EncodeTeleportResult;
	using engine::game::PlayMessage;
	using engine::game::TeleportRequest;
	using engine::game::TeleportRequestDecision;
	using engine::game::TeleportRequestResult;

	TEST_CASE("teleport request and result preserve their typed contract", "[game][play]") {
		TeleportRequest request;
		request.Id = 42;
		request.Place = "Arena";
		request.Data = {std::byte{0x01}, std::byte{0x02}};
		request.Spawn = "North Gate";
		request.Instance = "Arena@00112233445566778899aabbccddeeff";

		TeleportRequest decodedRequest;
		REQUIRE(DecodeTeleportRequest(EncodeTeleportRequest(request), decodedRequest));
		CHECK(decodedRequest.Id == request.Id);
		CHECK(decodedRequest.Place == request.Place);
		CHECK(decodedRequest.Data == request.Data);
		CHECK(decodedRequest.Spawn == request.Spawn);
		CHECK(decodedRequest.Instance == request.Instance);

		TeleportRequestResult result;
		result.Id = request.Id;
		result.Decision = TeleportRequestDecision::Denied;
		result.Message = "The arena is full";

		TeleportRequestResult decodedResult;
		REQUIRE(DecodeTeleportResult(EncodeTeleportResult(result), decodedResult));
		CHECK(decodedResult.Id == result.Id);
		CHECK(decodedResult.Decision == TeleportRequestDecision::Denied);
		CHECK(decodedResult.Message == result.Message);

		engine::script::TeleportNotice notice;
		notice.State = engine::script::TeleportState::Failed;
		notice.Outcome = engine::script::TeleportOutcome::GameFull;
		notice.Place = "Arena";
		notice.Spawn = "North Gate";
		notice.Message = "'Arena' is full";
		const auto bytes = engine::game::EncodeTeleportNotice(notice);
		engine::script::TeleportNotice decodedNotice;
		REQUIRE(engine::game::DecodeTeleportNotice(bytes, decodedNotice));
		CHECK(decodedNotice.State == notice.State);
		CHECK(decodedNotice.Outcome == notice.Outcome);
		CHECK(decodedNotice.Place == notice.Place);
		CHECK(decodedNotice.Spawn == notice.Spawn);
		CHECK(decodedNotice.Message == notice.Message);
		for (size_t length = 0; length < bytes.size(); length++)
			CHECK_FALSE(engine::game::DecodeTeleportNotice(std::span(bytes).first(length), decodedNotice));
		for (const size_t field : {size_t{1}, size_t{2}}) {
			auto unknown = bytes;
			unknown[field] = std::byte{200};
			CHECK_FALSE(engine::game::DecodeTeleportNotice(unknown, decodedNotice));
		}
	}

	TEST_CASE("teleport decoders refuse foreign and incomplete messages", "[game][play]") {
		const std::vector<std::byte> foreign{std::byte{0xff}};
		TeleportRequest request;
		TeleportRequestResult result;
		CHECK_FALSE(DecodeTeleportRequest(foreign, request));
		CHECK_FALSE(DecodeTeleportResult(foreign, result));
	}

	TEST_CASE("teleport codecs keep their bounded wire contract", "[game][play]") {
		TeleportRequest request;
		request.Id = 1;
		request.Place = "Arena";
		request.Data.resize(64u * 1024u + 1);
		CHECK(EncodeTeleportRequest(request).empty());

		request.Data.clear();
		request.Spawn.resize(257, 'x');
		CHECK(EncodeTeleportRequest(request).empty());

		request.Spawn.clear();
		request.Id = 0;
		CHECK(EncodeTeleportRequest(request).empty());

		TeleportRequestResult result;
		result.Id = 1;
		result.Message.resize(1025, 'x');
		CHECK(EncodeTeleportResult(result).empty());
		result.Message.clear();
		result.Decision = static_cast<TeleportRequestDecision>(3);
		CHECK(EncodeTeleportResult(result).empty());

		engine::core::ByteWriter oversized;
		oversized.WriteUInt8(static_cast<uint8_t>(PlayMessage::TeleportRequest));
		oversized.WriteUInt64(1);
		oversized.WriteString("Arena");
		oversized.WriteUInt32(64u * 1024u + 1);
		CHECK_FALSE(DecodeTeleportRequest(oversized.Bytes(), request));

		engine::core::ByteWriter tooLong;
		tooLong.WriteUInt8(static_cast<uint8_t>(PlayMessage::TeleportResult));
		tooLong.WriteUInt64(1);
		tooLong.WriteUInt8(static_cast<uint8_t>(TeleportRequestDecision::Denied));
		tooLong.WriteString(std::string(1025, 'x'));
		CHECK_FALSE(DecodeTeleportResult(tooLong.Bytes(), result));
	}

	TEST_CASE("a teleport handoff names its host by bare numeric address or not at all", "[game][play]") {
		engine::game::TeleportHandoff handoff;
		handoff.Place = "Arena";
		handoff.Token = std::string(64, 'a');
		handoff.Port = 7777;
		handoff.Identity.Value.fill(23);

		// The record as a hostile peer would write it, with nothing checked.
		const auto wire = [&](std::string_view address) {
			engine::core::ByteWriter writer;
			writer.WriteUInt8(static_cast<uint8_t>(PlayMessage::TeleportHandoff));
			writer.WriteString(handoff.Place);
			writer.WriteString(handoff.Token);
			writer.WriteUInt16(handoff.Port);
			writer.WriteString(address);
			writer.WriteRaw(handoff.Identity.Value.data(), handoff.Identity.Value.size());
			writer.WriteString("");
			writer.WriteUInt8(0);
			return std::vector<std::byte>(writer.Bytes().begin(), writer.Bytes().end());
		};

		for (const std::string_view address :
			 {"",
			  "10.0.0.7",
			  "255.255.255.255",
			  "::",
			  "::1",
			  "2001:db8::9",
			  "1:2:3:4:5:6:7:8",
			  "1:2:3:4:5:6:7::",
			  "::ffff:192.168.1.20",
			  "1111:2222:3333:4444:5555:6666:192.168.100.200"}) {
			CAPTURE(address);
			handoff.Address = address;
			CHECK(EncodeTeleportHandoff(handoff) == wire(address));
			engine::game::TeleportHandoff decoded;
			REQUIRE(DecodeTeleportHandoff(wire(address), decoded));
			CHECK(decoded.Address == address);
			CHECK(decoded.Port == handoff.Port);
			CHECK(decoded.Identity == handoff.Identity);
		}

		const std::string overlong = "1.2.3.4" + std::string(1024, '0');
		for (const std::string_view address :
			 {std::string_view("localhost"),
			  std::string_view("play.example"),
			  std::string_view("10.0.0.7:7777"),
			  std::string_view("[::1]"),
			  std::string_view("[::1]:7777"),
			  std::string_view("fe80::1%eth0"),
			  std::string_view("10.0.0"),
			  std::string_view("10.0.0.7.8"),
			  std::string_view("10.0.0.256"),
			  std::string_view("10.0.0.07"),
			  std::string_view("10.0.0.-7"),
			  std::string_view("10.0.0.7 "),
			  std::string_view("10.0.0.7\0", 9),
			  std::string_view("1:2:3:4:5:6:7"),
			  std::string_view("1:2:3:4:5:6:7:8:9"),
			  std::string_view("1:2:3:4::5:6:7:8"),
			  std::string_view("1::2::3"),
			  std::string_view(":1::2"),
			  std::string_view(":::"),
			  std::string_view("12345::"),
			  std::string_view("1.2.3.4::"),
			  std::string_view(overlong)}) {
			CAPTURE(address);
			handoff.Address = address;
			CHECK(EncodeTeleportHandoff(handoff).empty());
			engine::game::TeleportHandoff untouched;
			untouched.Place = "before";
			CHECK_FALSE(DecodeTeleportHandoff(wire(address), untouched));
			CHECK(untouched.Place == "before");
		}
	}
}

namespace {
	// A move stamped with the player's current possession, as a client stamps it.
	bool ApplyMove(
		engine::ecs::Store &store, engine::ecs::Entity player, engine::game::MoveInput move, uint64_t tick = 0
	) {
		move.PossessionRevision = engine::scene::PossessionRevisionOf(store, player);
		return engine::game::ApplyMoveInput(store, player, move, tick);
	}

	// The intent row an applied move wrote, as the step reads it.
	engine::scene::CharacterIntent &IntentOf(engine::ecs::Store &store, engine::ecs::Entity humanoid) {
		REQUIRE(store.Has<engine::scene::CharacterIntent>(humanoid));
		return *store.GetMutable<engine::scene::CharacterIntent>(humanoid);
	}
}

TEST_CASE(
	"host movement follows a portal player until native destination input", "[game][play][portal-move]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	world::Universe worlds;
	world::WorldSettings settings;
	settings.Name = core::Name("source");
	settings.TickRate = 60;
	const auto source = worlds.Create(settings);
	settings.Name = core::Name("destination");
	const auto destination = worlds.Create(settings);
	for (const auto world : {source, destination}) {
		worlds.Enter(world, [&](ecs::Store &store, ecs::Scheduler &scheduler) {
			scene::InstallServices(store);
			REQUIRE(script::ConfigurePortalTransfers(store, world == source ? 101 : 202));
			script::RegisterTeleportAdmission(scheduler);
		});
	}
	for (int tick = 0; tick < 3; ++tick)
		worlds.Tick(1.0f / 60);
	ecs::Entity oldPlayer;
	script::PortalTransferId id;
	worlds.Enter(source, [&](ecs::Store &store) {
		oldPlayer = scene::AddPlayer(store, "walker", false, 1);
		REQUIRE(scene::LoadCharacter(store, oldPlayer) != ecs::NULL_ENTITY);
		std::string failure;
		REQUIRE(script::BeginPortalTransfer(store, oldPlayer, "destination", {}, id, failure));
		REQUIRE(ApplyMove(store, oldPlayer, {{1, 0, 0}, false}));
	});
	for (int tick = 0; tick < 8; ++tick)
		worlds.Tick(1.0f / 60);
	worlds.Enter(source, [&](ecs::Store &store) {
		REQUIRE_FALSE(store.Alive(oldPlayer));
		REQUIRE(ApplyMove(store, oldPlayer, {{0, 0, -1}, true}));
	});
	for (int tick = 0; tick < 8; ++tick)
		worlds.Tick(1.0f / 60);
	ecs::Entity newHumanoid;
	worlds.Enter(destination, [&](ecs::Store &store) {
		const auto player = script::PortalTransferPlayer(store, id);
		REQUIRE(player != ecs::NULL_ENTITY);
		newHumanoid = store.Get<scene::Character>(scene::CharacterOf(store, player))->Humanoid;
		auto *humanoid = &IntentOf(store, newHumanoid);
		REQUIRE(humanoid->MoveDirection == core::Vector3{0, 0, -1});
		REQUIRE(humanoid->Jump);
		humanoid->Jump = false;
		REQUIRE(ApplyMove(store, player, {{-1, 0, 0}, false}));
	});
	worlds.Enter(source, [&](ecs::Store &store) { REQUIRE(ApplyMove(store, oldPlayer, {})); });
	for (int tick = 0; tick < 8; ++tick)
		worlds.Tick(1.0f / 60);
	worlds.Enter(destination, [&](ecs::Store &store) {
		const auto *humanoid = &IntentOf(store, newHumanoid);
		REQUIRE(humanoid->MoveDirection == core::Vector3{-1, 0, 0});
		REQUIRE_FALSE(humanoid->Jump);
	});
	worlds.Enter(source, [&](ecs::Store &store) { REQUIRE_FALSE(ApplyMove(store, oldPlayer, {})); });
}

TEST_CASE(
	"native portal controls wait for their input time and acknowledge completed steps",
	"[game][play][portal-input-schedule]"
) {
	using namespace engine;
	const double worldRate = GENERATE(30.0, 60.0, 120.0);
	const bool localOverride = GENERATE(false, true);
	const float worldStep = static_cast<float>(1.0 / worldRate);
	const double inputStep = 1.0 / 120;
	scene::RegisterSceneClasses();
	world::Universe worlds;
	world::WorldSettings settings;
	settings.Name = core::Name("source");
	settings.TickRate = worldRate;
	const auto source = worlds.Create(settings);
	settings.Name = core::Name("destination");
	const auto destination = worlds.Create(settings);
	for (const auto world : {source, destination}) {
		worlds.Enter(world, [&](ecs::Store &store, ecs::Scheduler &scheduler) {
			scene::InstallServices(store);
			REQUIRE(script::ConfigurePortalTransfers(store, world == source ? 101 : 202));
			script::RegisterTeleportAdmission(scheduler);
		});
	}
	for (int tick = 0; tick < 3; ++tick)
		worlds.Tick(worldStep);
	ecs::Entity sourcePlayer, player;
	script::PortalTransferId id;
	worlds.Enter(source, [&](ecs::Store &store) {
		sourcePlayer = scene::AddPlayer(store, "timed", false, 1);
		REQUIRE(scene::LoadCharacter(store, sourcePlayer) != ecs::NULL_ENTITY);
		std::string error;
		REQUIRE(script::BeginPortalTransfer(store, sourcePlayer, "destination", {}, id, error));
		REQUIRE(ApplyMove(store, sourcePlayer, {{1, 0, 0}, false, inputStep}, 100));
	});
	bool forwarded = false;
	for (int tick = 0; tick < 20 && !forwarded; ++tick) {
		worlds.Tick(worldStep);
		worlds.Enter(destination, [&](ecs::Store &store) {
			player = script::PortalTransferPlayer(store, id);
			const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, player));
			forwarded = rig && store.Has<scene::CharacterIntent>(rig->Humanoid) &&
						IntentOf(store, rig->Humanoid).MoveDirection == core::Vector3{1, 0, 0};
		});
	}
	REQUIRE(forwarded);
	worlds.Enter(destination, [&](ecs::Store &store) {
		const auto forwardedPose = game::CapturePlayerMotion(store, player, 99);
		REQUIRE(forwardedPose);
		CHECK(forwardedPose->Motion.InputTick == 100);
		CHECK(forwardedPose->Motion.SimulationSeconds == store.Time().Elapsed);
		REQUIRE(ApplyMove(store, player, {{-1, 0, 0}, true, inputStep}, 107));
		REQUIRE(ApplyMove(store, player, {{0, 0, 1}, false, inputStep}, 108));
		REQUIRE(ApplyMove(store, player, {{-1, 0, 0}, false, inputStep}, 107));
		CHECK_FALSE(ApplyMove(store, player, {{1, 0, 0}, false, inputStep * 2}, 109));
		CHECK_FALSE(
			ApplyMove(store, player, {{1, 0, 0}, false, inputStep}, std::numeric_limits<uint64_t>::max())
		);
		const auto sample = game::CapturePlayerMotion(store, player, 108);
		REQUIRE(sample);
		CHECK(sample->Motion.InputTick == 100);
		CHECK(sample->Motion.SimulationSeconds == store.Time().Elapsed);
	});
	core::ByteWriter saved;
	REQUIRE(worlds.Save(saved));
	world::Universe restored;
	core::ByteReader reader(saved.Bytes());
	REQUIRE(restored.Load(reader));
	for (const auto world : restored.Worlds())
		restored.Enter(world, [](ecs::Store &, ecs::Scheduler &scheduler) {
			script::RegisterTeleportAdmission(scheduler);
		});
	const int dueSteps = static_cast<int>(8 * worldRate / 120);
	for (int tick = 1; tick <= dueSteps; ++tick) {
		worlds.Tick(worldStep);
		restored.Tick(worldStep);
		worlds.Enter(destination, [&](ecs::Store &store) {
			const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, player));
			const auto *humanoid = &IntentOf(store, rig->Humanoid);
			const auto sample = game::CapturePlayerMotion(store, player, 108);
			REQUIRE(sample);
			if (tick == dueSteps) {
				CHECK(sample->Motion.InputTick == 108);
				CHECK(humanoid->MoveDirection == core::Vector3{0, 0, 1});
				CHECK(humanoid->Jump);
			} else if (tick < dueSteps - 1 || worldRate < 120) {
				CHECK(sample->Motion.InputTick == 100);
				CHECK(sample->Motion.SimulationSeconds == store.Time().Elapsed);
				CHECK(humanoid->MoveDirection == core::Vector3{1, 0, 0});
			} else {
				CHECK(sample->Motion.InputTick == 107);
				CHECK(humanoid->MoveDirection == core::Vector3{-1, 0, 0});
				CHECK(humanoid->Jump);
			}
		});
	}
	core::ByteWriter expected, actual;
	REQUIRE(worlds.Save(expected));
	REQUIRE(restored.Save(actual));
	CHECK(std::ranges::equal(expected.Bytes(), actual.Bytes()));
	worlds.Enter(destination, [&](ecs::Store &store) {
		const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, player));
		IntentOf(store, rig->Humanoid).Jump = false;
		if (worldRate == 120) {
			// More than the queue holds, all in one tick, as after a stall. A move more than
			// a second ahead plays next, so none is refused and no later one is stale.
			uint64_t input = 109;
			while (input < 1000 && ApplyMove(store, player, {{1, 0, 0}, input == 109, inputStep}, input))
				++input;
			CHECK(input == 1000);
			CHECK(script::AppliedPortalPlayerInput(store, player) == 108);
		} else {
			REQUIRE(ApplyMove(store, player, {{1, 0, 0}, true, inputStep}, 112));
		}
		if (localOverride) {
			REQUIRE(ApplyMove(store, player, {{0, 0, -1}, false}));
			CHECK_FALSE(script::AppliedPortalPlayerInput(store, player));
		} else {
			REQUIRE(scene::LoadCharacter(store, player) != ecs::NULL_ENTITY);
			CHECK_FALSE(script::AppliedPortalPlayerInput(store, player));
			REQUIRE(ApplyMove(store, player, {{0, 0, -1}, false, inputStep}, 200));
		}
	});
	for (int tick = 0; tick < 4; ++tick)
		worlds.Tick(worldStep);
	worlds.Enter(destination, [&](ecs::Store &store) {
		const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, player));
		const auto *humanoid = &IntentOf(store, rig->Humanoid);
		CHECK(humanoid->MoveDirection == core::Vector3{0, 0, -1});
		CHECK_FALSE(humanoid->Jump);
	});
	script::PortalTransferId returning;
	worlds.Enter(destination, [&](ecs::Store &store) {
		std::string error;
		REQUIRE(script::BeginPortalTransfer(store, player, "source", {}, returning, error));
	});
	for (int tick = 0; tick < 8; ++tick)
		worlds.Tick(worldStep);
	worlds.Enter(source, [&](ecs::Store &store) {
		const auto returned = script::PortalTransferPlayer(store, returning);
		REQUIRE(returned != ecs::NULL_ENTITY);
		CHECK_FALSE(script::AppliedPortalPlayerInput(store, returned));
	});
}

TEST_CASE("a resting player's pose is still captured", "[game][play][portal-input-schedule]") {
	// A body that stops sleeps, and a sleeping body has no `scene::Motion`. The
	// pose acknowledgement must continue while the player stands still.
	using namespace engine;
	scene::RegisterSceneClasses();
	world::Universe worlds;
	const auto world = worlds.Create({.Name = core::Name("rest")});
	ecs::Entity player;
	worlds.Enter(world, [&](ecs::Store &store) {
		scene::InstallServices(store);
		REQUIRE(script::ConfigurePortalTransfers(store, 7));
		player = scene::AddPlayer(store, "idle", false, 1);
		REQUIRE(scene::LoadCharacter(store, player) != ecs::NULL_ENTITY);
	});
	worlds.Tick(1.0f / 60);
	worlds.Enter(world, [&](ecs::Store &store) {
		const auto *rig = store.Get<scene::Character>(scene::CharacterOf(store, player));
		REQUIRE(rig);
		store.Remove<scene::Motion>(rig->Root);
		const auto sample = game::CapturePlayerMotion(store, player, 42);
		REQUIRE(sample);
		CHECK(sample->Motion.InputTick == 42);
		CHECK(sample->Motion.Linear == core::Vector3{});
		CHECK(sample->Motion.Frame.Position == store.Get<scene::Transform>(rig->Root)->Frame.Position);
	});
}

TEST_CASE("a move read against a body the player has left is refused", "[game][play][move-input]") {
	using namespace engine;
	scene::RegisterSceneClasses();
	ecs::Store store("play.possession");
	scene::InstallServices(store);
	const auto player = scene::AddPlayer(store, "swapper");
	const auto first = scene::LoadCharacter(store, player);
	const auto second = scene::MakeCharacter(store, scene::CharacterDesc{});
	REQUIRE(scene::AddRosterCharacter(store, player, second));

	// The client read its keys while it possessed the first body.
	game::MoveInput stale{{1, 0, 0}, true};
	stale.FacingDirection = {0, 0, -1};
	stale.PossessionRevision = scene::PossessionRevisionOf(store, player);

	// The codec carries both new fields.
	game::MoveInput decoded;
	REQUIRE(game::DecodeMoveInput(game::EncodeMoveInput(stale), decoded));
	CHECK(decoded.PossessionRevision == stale.PossessionRevision);
	CHECK(decoded.FacingDirection == stale.FacingDirection);

	REQUIRE(scene::SetActiveCharacter(store, player, second));
	const auto humanoid = store.Get<scene::Character>(second)->Humanoid;
	CHECK_FALSE(game::ApplyMoveInput(store, player, stale));
	CHECK(scene::CommandOf(store, humanoid).Move.Magnitude() == 0.0f);
	CHECK_FALSE(scene::CommandOf(store, humanoid).Jump);
	CHECK(scene::CommandOf(store, store.Get<scene::Character>(first)->Humanoid).Move.Magnitude() == 0.0f);

	// Stamped with the current possession, it steers the new body and faces it.
	game::MoveInput current = stale;
	current.PossessionRevision = scene::PossessionRevisionOf(store, player);
	REQUIRE(game::ApplyMoveInput(store, player, current));
	CHECK(scene::CommandOf(store, humanoid).Move == core::Vector3{1, 0, 0});
	CHECK(scene::CommandOf(store, humanoid).Facing == core::Vector3{0, 0, -1});
	CHECK(scene::CommandOf(store, humanoid).Jump);
}
