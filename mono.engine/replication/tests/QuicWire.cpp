// A world replicated over QUIC, through the same listener and the same
// connector.
//
// **The point is that nothing above the session changed.** `Authority`,
// `Replica`, `Prediction` and every message format are the ones the datagram
// wire uses; what differs is which `SessionPort` is underneath, which is the
// answer `docs/CODE_ARCH.md` §10.1 leaves open and `SessionPort.hpp` gives.
//
// So the cases here are deliberately the cases the datagram suites already run:
// a client joins, a world arrives, a change replicates, an input goes back, a
// user message crosses, an identity is proved. A case that only QUIC could pass
// would be a case that says nothing about whether the swap is honest.

#include "Noise.hpp"
#include "Wire.hpp"

#include <engine/assets/Signature.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Schema.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/net/LossyTransport.hpp>
#include <engine/net/Transport.hpp>
#include <engine/net/quic/Tls.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/replication/Listener.hpp>
#include <engine/replication/Protocol.hpp>
#include <engine/replication/SessionPort.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.replication.quicwire")
TEST_DEPENDS("engine.replication.endtoend")
TEST_DEPENDS("engine.net.quic.connection")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::net::LossSettings;
using engine::net::LossyTransport;
using engine::net::MakeLoopbackTransport;
using engine::net::Transport;
using engine::net::WireKind;
using engine::net::WireMode;
using engine::replication::ClientId;
using engine::replication::Connector;
using engine::replication::ConnectorSettings;
using engine::replication::Listener;
using engine::replication::ListenerSettings;
using engine::replication::MessageKind;
using engine::replication::QuicRouteFor;

using namespace replication_wire;

namespace {
	// The seed the server's identity is derived from. Stated rather than
	// generated, so a failure is reproducible from the file alone.
	std::array<std::byte, 32> Seed() {
		std::array<std::byte, 32> seed{};
		for (size_t index = 0; index < seed.size(); index++) {
			seed[index] = static_cast<std::byte>(index * 5 + 17);
		}
		return seed;
	}

	std::vector<std::byte> Bytes(std::string_view text) {
		std::vector<std::byte> bytes;
		for (const char character : text) {
			bytes.push_back(static_cast<std::byte>(character));
		}
		return bytes;
	}

	std::string Text(std::span<const std::byte> bytes) {
		std::string text;
		for (const std::byte value : bytes) {
			text.push_back(static_cast<char>(value));
		}
		return text;
	}

	// A listener and one connector, both on the QUIC wire.
	struct Pair {
		std::vector<std::unique_ptr<Transport>> Ends;
		std::unique_ptr<Transport> ServerWire;
		std::unique_ptr<Transport> ClientWire;
		Store World{"server"};
		Store Replica{"client"};
		std::optional<engine::assets::SigningKey> DatagramIdentity;
		std::unique_ptr<Listener> Server;
		std::unique_ptr<Connector> Client;
		double Now = 0.0;

		explicit Pair(
			const LossSettings &serverLoss = {},
			const LossSettings &clientLoss = {},
			WireMode mode = WireMode::Quic,
			uint32_t inputBudget = 64 * 1024,
			uint32_t serverBudget = 64 * 1024
		) {
			RegisterTypes();
			Ends = MakeLoopbackTransport(2);
			REQUIRE(Ends.size() == 2);

			// Both ends wrapped whether or not they lose anything, for `Wire.hpp`'s
			// reason: a harness with the wrapper only on the cases that use it is
			// two harnesses, and the one nobody looks at is the one that drifts.
			ServerWire = std::make_unique<LossyTransport>(std::move(Ends[0]), serverLoss);
			ClientWire = std::make_unique<LossyTransport>(std::move(Ends[1]), clientLoss);

			ListenerSettings serving;
			serving.Wire = mode;
			serving.Quic.BytesPerTick = serverBudget;
			serving.Quic.Connection.Tls.Seed = Seed();
			serving.Quic.Connection.Tls.HasSeed = true;
			Server = std::make_unique<Listener>(*ServerWire, serving);
			if (mode == WireMode::Datagram) {
				DatagramIdentity = engine::assets::SigningKey::FromSeed(Seed());
				REQUIRE(DatagramIdentity.has_value());
				Server->SetIdentity(&*DatagramIdentity);
			}
			Server->Authority().Replicate(Name("endtoend_test.Spot"));

			ConnectorSettings connecting;
			connecting.Quic.BytesPerTick = inputBudget;
			connecting.Session.Link.BytesPerTick = inputBudget;
			// The pin is stated once and lands wherever the wire needs it. Under
			// QUIC it becomes the raw public key TLS checks.
			engine::assets::PublicKey identity;
			const auto derived = engine::net::quic::IdentityFor(Seed());
			for (size_t index = 0; index < identity.Value.size(); index++) {
				identity.Value[index] = static_cast<uint8_t>(derived[index]);
			}
			connecting.ServerIdentity = identity;

			Client = std::make_unique<Connector>(*ClientWire, ServerWire->Local(), Now, connecting);
		}

		// One barrier's worth, in the order a program runs them.
		void Tick(uint64_t tick) {
			Now += 1.0 / 60.0;
			Client->Poll(Replica, Now);
			Server->Poll(Now);
			Server->Publish(World, tick, Now);
			Server->Advance(Now);
			Client->Poll(Replica, Now);
			Client->Advance(Now);
		}

		bool Admit(uint64_t ticks = 200) {
			for (uint64_t tick = 1; tick <= ticks && !Client->Admitted(); ++tick) {
				Tick(tick);
			}
			// **Two more, because the two ends do not finish on the same tick.**
			// A TLS client is done when it has verified the server's Finished; a
			// server is done when the client's arrives, which is one flight
			// later. A harness that returned on the client's answer would have
			// every case race the server's.
			Tick(ticks + 1);
			Tick(ticks + 2);
			return Client->Admitted();
		}

		void Settle(uint64_t from, int ticks = 8) {
			for (int step = 0; step < ticks; ++step) {
				Tick(from + static_cast<uint64_t>(step));
			}
		}
	};
}

// --- the mapping ------------------------------------------------------------

TEST_CASE("bulk prerequisites share a reliable route apart from controls", "[replication][quic]") {
	// `docs/CODE_ARCH.md` §10's table, read back. The pair that most obviously
	// must not share a stream is a snapshot chunk and a structural change: one
	// is megabytes and the other is a door opening.
	CHECK(QuicRouteFor(MessageKind::SnapshotChunk).Channel != QuicRouteFor(MessageKind::Structure).Channel);
	CHECK(QuicRouteFor(MessageKind::SnapshotChunk).Reliable);
	CHECK(QuicRouteFor(MessageKind::Schemas).Reliable);
	CHECK(QuicRouteFor(MessageKind::Schemas).Channel == QuicRouteFor(MessageKind::SnapshotChunk).Channel);
	CHECK(QuicRouteFor(MessageKind::Structure).Reliable);
	CHECK(QuicRouteFor(MessageKind::Input).Reliable);
	CHECK_FALSE(QuicRouteFor(MessageKind::InputsAgain).Reliable);

	// And the one whose loss is covered by the next one arriving does not go on
	// a stream at all.
	CHECK_FALSE(QuicRouteFor(MessageKind::Delta).Reliable);
	CHECK_FALSE(QuicRouteFor(MessageKind::GroupSignatures).Reliable);
	CHECK_FALSE(QuicRouteFor(MessageKind::Disputed).Reliable);
}

// --- the join ---------------------------------------------------------------

TEST_CASE("a client joins a server over QUIC", "[replication][quic]") {
	Pair pair;
	REQUIRE(pair.Admit());

	CHECK(pair.Client->Admitted());
	CHECK(pair.Server->Count() == 1);
	CHECK(pair.Server->Stats().Admitted == 1);

	// No `net::Link` underneath, and the absence is what a caller has to look at
	// rather than walk into.
	CHECK(pair.Client->Link() == nullptr);
}

TEST_CASE("a client refuses a server it did not pin", "[replication][quic]") {
	Pair pair;

	// A different key entirely. An X25519 agreement with nothing bound to it is
	// safe against a listener and not against a relay, which is what `D00006`
	// was filed about and what the pin closes.
	ConnectorSettings connecting;
	engine::assets::PublicKey wrong;
	wrong.Value.fill(0x7f);
	connecting.ServerIdentity = wrong;

	Connector stranger(*pair.ClientWire, pair.ServerWire->Local(), pair.Now, connecting);
	for (uint64_t tick = 1; tick <= 60 && !stranger.Admitted(); ++tick) {
		pair.Now += 1.0 / 60.0;
		stranger.Poll(pair.Replica, pair.Now);
		pair.Server->Poll(pair.Now);
		pair.Server->Advance(pair.Now);
		stranger.Advance(pair.Now);
	}
	CHECK_FALSE(stranger.Admitted());
}

// A person with last month's client is told so in one round trip, and by which numbers.
TEST_CASE("a client of another version is told which one the server runs", "[replication][quic]") {
	Pair pair;
	for (const std::string &speaks : {std::string("atomic/1.0"), std::string("something else")}) {
		ConnectorSettings connecting;
		connecting.Quic.Connection.Tls.Protocol = speaks;
		Connector stranger(*pair.ClientWire, pair.ServerWire->Local(), pair.Now, connecting);
		int ticks = 0;
		for (; ticks < 60 && !stranger.Rejected(); ++ticks) {
			pair.Now += 1.0 / 60.0;
			stranger.Poll(pair.Replica, pair.Now);
			pair.Server->Poll(pair.Now);
			pair.Server->Advance(pair.Now);
			stranger.Advance(pair.Now);
		}
		CHECK_FALSE(stranger.Admitted());
		// No wait for the other wire, which only drops what is of another version.
		CHECK(ticks < 10);
		const std::string version = std::to_string(engine::replication::PROTOCOL_VERSION);
		CHECK(stranger.Advice().find("server has network version " + version) != std::string::npos);
	}
	// Any other failure gives no such advice.
	CHECK(pair.Client->Advice().empty());
}

// --- the world --------------------------------------------------------------

TEST_CASE("a world replicates over QUIC", "[replication][quic]") {
	Pair pair;
	REQUIRE(pair.Admit());

	const Entity marker = pair.World.Create();
	pair.World.Set(marker, Spot{4.0f, 9.0f});
	pair.Settle(300, 12);

	const Spot *arrived = pair.Replica.Get<Spot>(marker);
	REQUIRE(arrived != nullptr);
	CHECK(arrived->X == 4.0f);
	CHECK(arrived->Y == 9.0f);
}

TEST_CASE("a change replicates over QUIC", "[replication][quic]") {
	Pair pair;
	REQUIRE(pair.Admit());

	const Entity marker = pair.World.Create();
	pair.World.Set(marker, Spot{1.0f, 1.0f});
	pair.Settle(300, 12);

	pair.World.Set(marker, Spot{2.0f, 3.0f});
	pair.Settle(400, 12);

	const Spot *arrived = pair.Replica.Get<Spot>(marker);
	REQUIRE(arrived != nullptr);
	CHECK(arrived->X == 2.0f);
	CHECK(arrived->Y == 3.0f);
}

TEST_CASE("a removal replicates over QUIC", "[replication][quic]") {
	Pair pair;
	REQUIRE(pair.Admit());

	const Entity marker = pair.World.Create();
	pair.World.Set(marker, Spot{1.0f, 1.0f});
	pair.Settle(300, 12);
	REQUIRE(pair.Replica.Get<Spot>(marker) != nullptr);

	pair.World.Destroy(marker);
	pair.Settle(400, 12);
	CHECK(pair.Replica.Get<Spot>(marker) == nullptr);
}

// --- traffic in the other direction ----------------------------------------

TEST_CASE("an input reaches the server over QUIC", "[replication][quic]") {
	Pair pair;
	REQUIRE(pair.Admit());

	REQUIRE(pair.Client->Submit(7, Bytes("jump"), pair.Now));
	pair.Settle(300, 8);

	const std::vector<Listener::Submission> inputs = pair.Server->Inputs();
	REQUIRE(inputs.size() == 1);
	REQUIRE(inputs[0].Inputs.size() == 1);
	CHECK(inputs[0].Inputs[0].Tick == 7);
	CHECK(Text(inputs[0].Inputs[0].Bytes) == "jump");
}

TEST_CASE("an input leaves in its own tick, and no answer goes ahead of it", "[replication][quic]") {
	RegisterTypes();
	double now = 0.0;
	uint64_t tick = 0;
	auto ends = MakeLoopbackTransport(2);
	Listener server(*ends[0], ListenerSettings{});
	server.Authority().Replicate(Name("endtoend_test.Spot"));
	Connector client(*ends[1], ends[0]->Local(), now);
	Store world{"server"};
	Store copy{"client"};
	const Entity spot = world.Create();
	size_t used = 0;
	const auto step = [&](bool submit) {
		tick++;
		now = static_cast<double>(tick) / 60.0;
		server.Poll(now);
		for (const auto &submission : server.Inputs())
			used += submission.Inputs.size();
		server.ClearInputs();
		// News every tick, so every tick has an answer.
		world.Set(spot, Spot{static_cast<float>(tick), 0.0f});
		server.Publish(world, tick, now);
		server.Advance(now);
		world.ClearChanges();
		const uint64_t before = client.LinkStats().PacketsSent;
		client.Poll(copy, now);
		if (submit) {
			// While BBR keeps the window small, an answer sent here takes the room
			// that the input needs.
			CHECK(client.LinkStats().PacketsSent == before);
			REQUIRE(client.Submit(tick, std::array{std::byte{1}, std::byte{2}}, now));
		}
		client.Advance(now);
		if (submit) CHECK(client.LinkStats().PacketsSent > before);
	};
	for (int wait = 0; wait < 600 && !client.Joined(); wait++)
		step(false);
	REQUIRE(client.Joined());
	REQUIRE(client.Wire() == WireKind::Quic);
	for (int count = 1; count <= 120; count++) {
		step(true);
		// All but the one that has just left.
		CHECK(used == static_cast<size_t>(count) - 1);
	}
}

TEST_CASE("a user message crosses over QUIC", "[replication][quic]") {
	Pair pair;
	REQUIRE(pair.Admit());

	std::vector<std::string> heard;
	pair.Server->OnUserMessage([&](ClientId, std::span<const std::byte> payload) {
		heard.push_back(Text(payload));
	});

	REQUIRE(pair.Client->SendUser(Bytes("an edit"), pair.Now));
	pair.Settle(300, 8);

	REQUIRE(heard.size() == 1);
	CHECK(heard[0] == "an edit");
}

TEST_CASE("a server message reaches the client over QUIC", "[replication][quic]") {
	Pair pair;
	REQUIRE(pair.Admit());

	std::vector<std::string> heard;
	pair.Client->OnUserMessage([&](std::span<const std::byte> payload) { heard.push_back(Text(payload)); });

	REQUIRE(pair.Server->Broadcast(Bytes("a reply"), pair.Now) == 1);
	pair.Settle(300, 8);

	REQUIRE(heard.size() == 1);
	CHECK(heard[0] == "a reply");
}

// --- identity ---------------------------------------------------------------

TEST_CASE("a client proves an identity over QUIC", "[replication][quic]") {
	// **The exporter is what replaces `AdmissionTranscript`.** A claim is signed
	// over a value derived from this connection and no other, so a signature
	// captured here proves nothing anywhere else and a relay holding one
	// handshake with each side cannot carry it across.
	Pair pair;

	std::array<std::byte, 32> clientSeed{};
	clientSeed.fill(std::byte{0x21});
	const std::optional<engine::assets::SigningKey> key = engine::assets::SigningKey::FromSeed(clientSeed);
	REQUIRE(key.has_value());

	ConnectorSettings connecting;
	engine::assets::PublicKey identity;
	const auto derived = engine::net::quic::IdentityFor(Seed());
	for (size_t index = 0; index < identity.Value.size(); index++) {
		identity.Value[index] = static_cast<uint8_t>(derived[index]);
	}
	connecting.ServerIdentity = identity;
	connecting.ClientIdentity = &key.value();

	pair.Client =
		std::make_unique<Connector>(*pair.ClientWire, pair.ServerWire->Local(), pair.Now, connecting);

	pair.Server->RequireClientIdentity(true);
	// Existing state is published while the identity claim is in flight. The
	// listener must return those withheld packets to the authority or this
	// marker's initial snapshot is consumed before the gate opens.
	const Entity marker = pair.World.Create();
	pair.World.Set(marker, Spot{5.0f, 6.0f});
	REQUIRE(pair.Admit());
	pair.Settle(300, 12);

	ClientId who;
	for (const Listener::Submission &submission : pair.Server->Inputs()) {
		who = submission.Client;
	}
	(void)who;

	// The world only reaches an identified client, so the arrival of any of it
	// is the claim having verified.
	pair.Settle(400, 16);

	CHECK(pair.Replica.Get<Spot>(marker) != nullptr);
}

TEST_CASE("what a client says is read after the proof of who it is", "[replication][quic]") {
	// The proof and the message are queued in one tick, and either may be lost
	// and sent again.
	const std::optional<engine::assets::SigningKey> key = engine::assets::SigningKey::FromSeed(Seed());
	REQUIRE(key.has_value());
	for (uint64_t seed = 1; seed <= 12; ++seed) {
		CAPTURE(seed);
		LossSettings bad;
		bad.Inbound.LossChance = 0.2f;
		bad.Inbound.ReorderChance = 0.2f;
		bad.Seed = seed;
		Pair pair(bad);
		ConnectorSettings connecting;
		connecting.ClientIdentity = &key.value();
		pair.Client =
			std::make_unique<Connector>(*pair.ClientWire, pair.ServerWire->Local(), pair.Now, connecting);
		std::vector<bool> known;
		pair.Server->OnUserMessage([&](ClientId client, std::span<const std::byte>) {
			known.push_back(pair.Server->IdentityOf(client).has_value());
		});
		bool said = false;
		for (uint64_t tick = 1; tick <= 1'200 && known.empty(); ++tick) {
			pair.Tick(tick);
			said = said || pair.Client->SendUser(Bytes("it is me"), pair.Now);
		}
		REQUIRE(known.size() == 1);
		CHECK(known.front());
	}
}

TEST_CASE("a join uses the room its link has", "[replication][quic]") {
	// Loss shrinks the window, so there the same join is held back and whole.
	const bool lossy = GENERATE(false, true);
	CAPTURE(lossy);
	LossSettings loss;
	loss.Inbound.LossChance = lossy ? 0.05f : 0.0f;
	loss.Seed = 3;
	// The server's ceiling on steady play is not the join's: at 8 KiB a tick
	// this would take over 70.
	Pair pair(loss, loss, WireMode::Quic, 64 * 1024, 8 * 1024);
	const Entity bulk = pair.World.Create();
	pair.World.Set(bulk, Bulk{replication_test::NoisyText(600'000, 'a')});
	pair.Server->Authority().Replicate(Name("endtoend_test.Bulk"));
	REQUIRE(pair.Admit(400));

	uint64_t ticks = 0;
	while (!pair.Client->Joined() && ticks < 4000)
		pair.Tick(500 + ticks++);
	REQUIRE(pair.Client->Joined());
	if (!lossy) CHECK(ticks < 40);
	REQUIRE(pair.Replica.Get<Bulk>(bulk) != nullptr);
	CHECK(pair.Replica.Get<Bulk>(bulk)->Text == pair.World.Get<Bulk>(bulk)->Text);
}

// --- over a link that loses things ------------------------------------------

TEST_CASE("a world replicates over QUIC across a lossy link", "[replication][quic]") {
	LossSettings loss;
	loss.Inbound.LossChance = 0.15f;
	loss.Seed = 11;

	Pair pair(loss, loss);
	REQUIRE(pair.Admit(400));

	const Entity marker = pair.World.Create();
	pair.World.Set(marker, Spot{8.0f, 2.0f});
	pair.Settle(500, 120);

	const Spot *arrived = pair.Replica.Get<Spot>(marker);
	REQUIRE(arrived != nullptr);
	CHECK(arrived->X == 8.0f);
}

// --- lifecycle ---------------------------------------------------------------

TEST_CASE("an admitted QUIC connector reports a later transport timeout", "[replication][quic]") {
	Pair pair;
	REQUIRE(pair.Admit());
	REQUIRE(pair.Client->Live());
	pair.Server.reset();
	for (size_t tick = 0; tick < 4000 && pair.Client->Live(); ++tick) {
		pair.Now += 1.0 / 60.0;
		pair.Client->Poll(pair.Replica, pair.Now);
		pair.Client->Advance(pair.Now);
	}
	CHECK(pair.Client->Admitted());
	CHECK_FALSE(pair.Client->Live());
	CHECK_FALSE(pair.Client->SendUser(Bytes("after timeout"), pair.Now));
}

TEST_CASE("a client that goes away is dropped over QUIC", "[replication][quic]") {
	Pair pair;
	REQUIRE(pair.Admit());
	REQUIRE(pair.Server->Count() == 1);

	std::vector<ClientId> gone;
	pair.Server->OnDropped([&](ClientId client) { gone.push_back(client); });

	// The client stops answering entirely. What must not happen is the slot
	// being held for ever: the idle timeout is the transport's and is driven off
	// the tick rather than off a thread.
	pair.Client.reset();
	for (uint64_t tick = 0; tick < 4000 && pair.Server->Count() > 0; tick++) {
		pair.Now += 1.0 / 60.0;
		pair.Server->Poll(pair.Now);
		pair.Server->Advance(pair.Now);
	}

	CHECK(pair.Server->Count() == 0);
	CHECK(gone.size() == 1);
}

TEST_CASE(
	"a connector retires consumed inputs independently of world ticks on both wires",
	"[replication][input-clock]"
) {
	const auto mode = GENERATE(WireMode::Quic, WireMode::Datagram);
	const bool poseAcknowledgements = GENERATE(false, true);
	Pair pair({}, {}, mode);
	REQUIRE(pair.Admit());
	pair.Settle(203);
	REQUIRE(pair.Client->Joined());
	if (poseAcknowledgements) pair.Client->UsePoseAcknowledgements();
	for (const auto inputTick : {uint64_t(1), uint64_t(9000)}) {
		CAPTURE(mode, inputTick);
		REQUIRE(pair.Client->Submit(inputTick, Bytes("move"), pair.Now));
		const uint64_t worldTick = inputTick == 1 ? 300 : 400;
		pair.Settle(worldTick);
		REQUIRE_FALSE(pair.Server->Inputs().empty());
		REQUIRE(pair.Client->Unconfirmed().size() == 1);
		CHECK(pair.Client->Unconfirmed().front().Tick == inputTick);
		pair.Server->ClearInputs();
		pair.Settle(worldTick + 10);
		if (poseAcknowledgements) {
			CHECK(pair.Client->Unconfirmed().size() == 1);
			CHECK_FALSE(pair.Client->AcknowledgePrediction(inputTick + 1));
			REQUIRE(pair.Client->AcknowledgePrediction(inputTick));
			CHECK(pair.Client->PredictionCoverage() == inputTick);
			CHECK_FALSE(pair.Client->AcknowledgePrediction(inputTick - 1));
		}
		CHECK(pair.Client->Unconfirmed().empty());
	}
}

TEST_CASE("held input stays unconfirmed until the hold lifts", "[replication][input-clock]") {
	// A portal source forwards input it does not apply while its body is frozen.
	// Holding the consumed frontier keeps that input in the client's prediction.
	Pair pair({}, {}, WireMode::Quic);
	REQUIRE(pair.Admit());
	pair.Settle(203);
	REQUIRE(pair.Client->Joined());
	REQUIRE(pair.Client->Submit(10, Bytes("applied"), pair.Now));
	REQUIRE(pair.Client->Submit(11, Bytes("forwarded"), pair.Now));
	pair.Settle(300);
	REQUIRE_FALSE(pair.Server->Inputs().empty());
	const ClientId client = pair.Server->Inputs().front().Client;
	pair.Server->Authority().HoldConsumedInput(client, 10);
	pair.Server->ClearInputs();
	pair.Settle(310);
	REQUIRE(pair.Client->Unconfirmed().size() == 1);
	CHECK(pair.Client->Unconfirmed().front().Tick == 11);
	// The hold lasts one clear. The next input moves the frontier past it.
	REQUIRE(pair.Client->Submit(12, Bytes("native"), pair.Now));
	pair.Settle(320);
	pair.Server->ClearInputs();
	pair.Settle(330);
	CHECK(pair.Client->Unconfirmed().empty());
}

TEST_CASE(
	"continued inputs precede newer submissions through budget refusal", "[replication][input-continuation]"
) {
	const auto mode = GENERATE(WireMode::Quic, WireMode::Datagram);
	const bool tightBudget = GENERATE(false, true);
	const bool sourceAlreadyApplied = GENERATE(false, true);
	Pair pair({}, {}, mode, tightBudget ? 4096 : 64 * 1024);
	REQUIRE(pair.Admit());
	pair.Settle(203);
	std::vector<engine::replication::Input> carried;
	for (uint64_t tick = 101; tick <= 116; ++tick)
		carried.push_back({tick, std::vector<std::byte>(512, static_cast<std::byte>(tick))});
	CHECK_FALSE(pair.Client->ContinueInputs(carried, 100));
	pair.Client->UsePoseAcknowledgements();
	auto malformed = carried;
	malformed.back().Tick = 101;
	CHECK_FALSE(pair.Client->ContinueInputs(malformed, 100));
	CHECK(pair.Client->Unconfirmed().empty());
	REQUIRE(pair.Client->ContinueInputs(carried, 100));
	CHECK_FALSE(pair.Client->ContinueInputs(carried, 100));
	CHECK(pair.Client->PredictionCoverage() == 100);
	CHECK(pair.Client->Unconfirmed().size() == 16);
	if (sourceAlreadyApplied) REQUIRE(pair.Client->AcknowledgePrediction(108));
	bool submitted = pair.Client->Submit(117, Bytes("new"), pair.Now);
	CHECK(submitted == !tightBudget);
	for (int tick = 0; tick < 16; ++tick) {
		pair.Tick(300 + tick);
		if (!submitted) submitted = pair.Client->Submit(117, Bytes("new"), pair.Now);
	}
	REQUIRE(submitted);
	std::vector<uint64_t> received;
	for (const auto &submission : pair.Server->Inputs())
		for (const auto &input : submission.Inputs) {
			received.push_back(input.Tick);
			REQUIRE(input.Tick >= 101);
			REQUIRE(input.Tick <= 117);
			if (input.Tick <= 116)
				CHECK(input.Bytes == carried[input.Tick - 101].Bytes);
			else
				CHECK(input.Bytes == Bytes("new"));
		}
	REQUIRE(received.size() == (sourceAlreadyApplied ? 9 : 17));
	for (size_t index = 0; index < received.size(); ++index)
		CHECK(received[index] == (sourceAlreadyApplied ? 109 : 101) + index);
	REQUIRE(pair.Client->AcknowledgePrediction(116));
	REQUIRE(pair.Client->Unconfirmed().size() == 1);
	CHECK(pair.Client->Unconfirmed().front().Tick == 117);
}

TEST_CASE(
	"opt-in component definitions and live values cross both session transports",
	"[replication][schema][quic]"
) {
	const WireMode mode = GENERATE(WireMode::Quic, WireMode::Datagram);
	Pair pair({}, {}, mode);
	const std::string name = mode == WireMode::Quic ? "wire_dynamic.QuicState" : "wire_dynamic.DatagramState";
	const auto schema = engine::ecs::Schemas::Register(
		name, std::array{engine::ecs::FieldSpec{"Energy", engine::ecs::PropertyType::Double}}
	);
	REQUIRE(schema.Why == engine::ecs::Schemas::Status::Ok);
	REQUIRE(engine::ecs::Schemas::SetTags(schema.Id, std::array<std::string_view, 1>{"replicated"}));
	const Entity entity = pair.World.Create();
	const double initial = 6;
	pair.World.SetComponent(entity, schema.Id, &initial);
	REQUIRE(pair.Admit());
	pair.Settle(203, 32);
	REQUIRE(pair.Client->Joined());
	REQUIRE(pair.Replica.GetComponent(entity, schema.Id) != nullptr);
	CHECK(*static_cast<const double *>(pair.Replica.GetComponent(entity, schema.Id)) == 6);
	const double changed = 19;
	pair.World.SetComponent(entity, schema.Id, &changed);
	pair.Settle(235, 16);
	CHECK(*static_cast<const double *>(pair.Replica.GetComponent(entity, schema.Id)) == 19);
}

TEST_CASE("many clients are written to at once and each holds the world", "[replication][quic][parallel]") {
	RegisterTypes();
	// A few workers whatever the machine has, or every session is written inline.
	struct Pool {
		Pool() {
			engine::parallel::Jobs::Start(3);
		}
		~Pool() {
			engine::parallel::Jobs::Stop();
		}
	} pool;
	constexpr size_t CLIENTS = 7, ENTITIES = 300;
	auto ends = MakeLoopbackTransport(CLIENTS + 1);
	double now = 0.0;
	ListenerSettings serving;
	Listener server(*ends[0], serving);
	server.Authority().Replicate(Name("endtoend_test.Spot"));
	Store world("server");
	world.Observe<Spot>();
	std::vector<Entity> entities;
	for (size_t index = 0; index < ENTITIES; index++) {
		entities.push_back(world.Create());
		world.Set(entities.back(), Spot{0.0f, static_cast<float>(index)});
	}

	struct Guest {
		std::unique_ptr<Connector> Client;
		std::unique_ptr<Store> Held;
	};
	std::vector<Guest> guests(CLIENTS);
	for (size_t index = 0; index < CLIENTS; index++) {
		guests[index].Client = std::make_unique<Connector>(*ends[index + 1], ends[0]->Local(), now);
		guests[index].Held = std::make_unique<Store>("client");
	}
	uint64_t tick = 0;
	const auto run = [&](int ticks, bool moving) {
		for (int step = 0; step < ticks; step++) {
			now += 1.0 / 60.0;
			++tick;
			if (moving)
				for (size_t index = 0; index < ENTITIES; index++)
					world.Set(entities[index], Spot{static_cast<float>(tick), static_cast<float>(index)});
			server.Poll(now);
			server.Publish(world, tick, now);
			server.Advance(now);
			world.ClearChanges();
			for (Guest &guest : guests) {
				if (guest.Client == nullptr) continue;
				guest.Client->Poll(*guest.Held, now);
				guest.Client->Advance(now);
			}
		}
	};
	const auto agree = [&] {
		for (const Guest &guest : guests) {
			if (guest.Client == nullptr) continue;
			CHECK(guest.Client->Admitted());
			size_t apart = 0;
			for (const Entity entity : entities) {
				const Spot *held = guest.Held->Get<Spot>(entity);
				apart += held == nullptr || held->X != world.Get<Spot>(entity)->X;
			}
			CHECK(apart == 0);
		}
	};
	run(200, true);
	run(60, false);
	CHECK(server.Count() == CLIENTS);
	agree();

	// One goes away. What comes from the rest still finds its session,
	// before the server gives the lost one up and after.
	guests[2] = {};
	run(120, true);
	run(60, false);
	agree();
	run(60 * 40, false);
	CHECK(server.Count() == CLIENTS - 1);
	run(30, true);
	run(60, false);
	agree();
}
