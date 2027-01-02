#include <engine/net/Cookie.hpp>
#include <engine/net/LossyTransport.hpp>
#include <engine/net/Transport.hpp>
#include <engine/net/quic/Connection.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.net.quic.connection")
TEST_DEPENDS("engine.net.quic.tls")
TEST_DEPENDS("engine.net.transport")
TEST_DEPENDS("engine.net.lossytransport")

using engine::net::Endpoint;
using engine::net::LossSettings;
using engine::net::LossyTransport;
using engine::net::MakeLoopbackTransport;
using engine::net::Transport;
using engine::net::TransportStatus;
using engine::net::quic::Accepts;
using engine::net::quic::Arrival;
using engine::net::quic::Connection;
using engine::net::quic::ConnectionSettings;
using engine::net::quic::ConnectionState;

namespace {
	std::array<std::byte, 32> Seed() {
		std::array<std::byte, 32> seed{};
		for (size_t index = 0; index < seed.size(); index++) {
			seed[index] = static_cast<std::byte>(index * 11 + 3);
		}
		return seed;
	}

	std::vector<std::byte> Text(std::string_view text) {
		std::vector<std::byte> bytes;
		for (const char letter : text) {
			bytes.push_back(static_cast<std::byte>(letter));
		}
		return bytes;
	}

	std::string Read(std::span<const std::byte> bytes) {
		std::string text;
		for (const std::byte value : bytes) {
			text.push_back(static_cast<char>(value));
		}
		return text;
	}

	// Two ends of a loopback network with a QUIC connection over each, driven by
	// a tick the test states rather than by a clock.
	//
	// The server half is what a `Listener` will be: poll, decide whether the
	// datagram opens a connection or belongs to one, and never remember anything
	// about a sender that has not answered.
	struct Fixture {
		std::vector<std::unique_ptr<Transport>> Ends;
		Transport *ClientWire = nullptr;
		Transport *ServerWire = nullptr;
		std::unique_ptr<Transport> ClientLossy;
		std::unique_ptr<Transport> ServerLossy;
		std::unique_ptr<Connection> Client;
		std::unique_ptr<Connection> Server;
		ConnectionSettings ServerSide;
		double Now = 0.0;

		// A tick is a sixtieth, which is what this engine's are.
		static constexpr double TICK = 1.0 / 60.0;

		explicit Fixture(
			const LossSettings &clientLoss = {}, const LossSettings &serverLoss = {}, bool pinCorrectly = true
		) {
			Ends = MakeLoopbackTransport(2);

			ClientLossy = std::make_unique<LossyTransport>(std::move(Ends[0]), clientLoss);
			ServerLossy = std::make_unique<LossyTransport>(std::move(Ends[1]), serverLoss);
			ClientWire = ClientLossy.get();
			ServerWire = ServerLossy.get();

			ServerSide.Tls.Seed = Seed();
			ServerSide.Tls.HasSeed = true;

			ConnectionSettings clientSide;
			clientSide.Tls.PinIdentity = true;
			clientSide.Tls.Expected = engine::net::quic::IdentityFor(Seed());
			if (!pinCorrectly) {
				clientSide.Tls.Expected[0] ^= std::byte{0xff};
			}

			Client = Connection::Connect(*ClientWire, ServerWire->Local(), Now, clientSide);
		}

		// One tick each way: flush, then deliver everything that arrived.
		void Step(int ticks = 1) {
			for (int tick = 0; tick < ticks; tick++) {
				Now += TICK;
				if (Client != nullptr) {
					Client->Flush(Now);
				}
				if (Server != nullptr) {
					Server->Flush(Now);
				}
				PumpServer();
				PumpClient();
			}
		}

		void PumpServer() {
			std::vector<std::byte> datagram;
			while (true) {
				const Transport::Inbound inbound = ServerWire->Receive(datagram);
				if (inbound.Status != TransportStatus::Ok) {
					break;
				}
				if (Server == nullptr) {
					// Nothing is remembered about a sender that has not opened a
					// connection, which is `net/AGENTS.md`'s zero-bytes rule
					// surviving the swap.
					if (Accepts(datagram)) {
						Server = Connection::Accept(*ServerWire, inbound.From, datagram, Now, ServerSide);
					}
					continue;
				}
				Server->Receive(datagram, Now);
			}
		}

		void PumpClient() {
			std::vector<std::byte> datagram;
			while (true) {
				const Transport::Inbound inbound = ClientWire->Receive(datagram);
				if (inbound.Status != TransportStatus::Ok) {
					break;
				}
				Client->Receive(datagram, Now);
			}
		}

		// Runs until both ends are established, or gives up.
		bool Settle(int ticks = 40) {
			for (int tick = 0; tick < ticks; tick++) {
				Step();
				if (Server != nullptr && Client->State() == ConnectionState::Established &&
					Server->State() == ConnectionState::Established) {
					return true;
				}
				if (Client->State() == ConnectionState::Closed) {
					return false;
				}
			}
			return false;
		}
	};

	std::vector<std::string> Messages(const Connection &connection, uint8_t channel) {
		std::vector<std::string> found;
		for (const Arrival &arrival : connection.Inbound()) {
			if (arrival.Channel == channel) {
				found.push_back(Read(arrival.Bytes));
			}
		}
		return found;
	}
}

// --- the handshake ----------------------------------------------------------

TEST_CASE("a QUIC handshake completes over the loopback", "[net][quic][connection]") {
	Fixture fixture;
	REQUIRE(fixture.Settle());

	CHECK(fixture.Client->State() == ConnectionState::Established);
	CHECK(fixture.Server->State() == ConnectionState::Established);
	CHECK(fixture.Server->IsServer());
	CHECK_FALSE(fixture.Client->IsServer());

	// The client knows who it is talking to, which is the whole of what `D00006`
	// asked for and what a bare X25519 exchange could not answer.
	CHECK(fixture.Client->PeerIdentity().size() == engine::net::quic::IDENTITY_BYTES);
	// The server asked for no client certificate, so it has nothing to report.
	CHECK(fixture.Server->PeerIdentity().empty());
}

TEST_CASE("a client refuses a server it did not pin", "[net][quic][connection]") {
	Fixture fixture({}, {}, false);
	CHECK_FALSE(fixture.Settle());
	CHECK(fixture.Client->State() != ConnectionState::Established);
	CHECK(std::string_view(fixture.Client->Failure()).find("pinned") != std::string_view::npos);
}

TEST_CASE("a connection answers to an identifier a listener can route by", "[net][quic][connection]") {
	Fixture fixture;
	REQUIRE(fixture.Settle());

	// A server holds one socket and many connections, so the destination
	// connection id in the header is what says which one a datagram is for.
	CHECK_FALSE(fixture.Server->LocalIds().empty());
	CHECK(fixture.Server->LocalIds()[0].size() == engine::net::quic::CONNECTION_ID_BYTES);
}

// --- reliable channels ------------------------------------------------------

TEST_CASE("reliable messages arrive whole and in order", "[net][quic][connection]") {
	Fixture fixture;
	REQUIRE(fixture.Settle());

	REQUIRE(fixture.Client->Send(0, Text("one"), fixture.Now));
	REQUIRE(fixture.Client->Send(0, Text("two"), fixture.Now));
	REQUIRE(fixture.Client->Send(0, Text("three"), fixture.Now));
	fixture.Step(4);

	const std::vector<std::string> found = Messages(*fixture.Server, 0);
	REQUIRE(found.size() == 3);
	CHECK(found[0] == "one");
	CHECK(found[1] == "two");
	CHECK(found[2] == "three");
}

TEST_CASE("a message longer than one datagram still arrives whole", "[net][quic][connection]") {
	// The old framing refuses anything over `MAXIMUM_PAYLOAD_BYTES` because a
	// fragmented datagram is lost entirely when any one fragment is. A stream has
	// no such limit, which is what makes a join snapshot a message rather than a
	// chunking scheme above the transport.
	Fixture fixture;
	REQUIRE(fixture.Settle());

	const std::string big(20000, 'x');
	REQUIRE(fixture.Client->Send(1, Text(big), fixture.Now));
	fixture.Step(30);

	const std::vector<std::string> found = Messages(*fixture.Server, 1);
	REQUIRE(found.size() == 1);
	CHECK(found[0].size() == big.size());
	CHECK(found[0] == big);
}

TEST_CASE("both directions carry traffic at once", "[net][quic][connection]") {
	Fixture fixture;
	REQUIRE(fixture.Settle());

	REQUIRE(fixture.Client->Send(2, Text("up"), fixture.Now));
	REQUIRE(fixture.Server->Send(2, Text("down"), fixture.Now));
	fixture.Step(4);

	CHECK(Messages(*fixture.Server, 2) == std::vector<std::string>{"up"});
	CHECK(Messages(*fixture.Client, 2) == std::vector<std::string>{"down"});
}

TEST_CASE("a channel out of range is refused", "[net][quic][connection]") {
	// A channel indexes an array on both ends, so the refusal is at the call site
	// rather than at the far one.
	Fixture fixture;
	REQUIRE(fixture.Settle());
	CHECK_FALSE(fixture.Client->Send(engine::net::quic::MAXIMUM_CHANNELS, Text("no"), fixture.Now));
}

TEST_CASE("a message over the configured maximum is refused", "[net][quic][connection]") {
	Fixture fixture;
	REQUIRE(fixture.Settle());
	const std::string huge(2 * 1024 * 1024, 'y');
	CHECK_FALSE(fixture.Client->Send(0, Text(huge), fixture.Now));
}

// --- the head-of-line property this was done for ----------------------------

TEST_CASE(
	"a large message on one channel does not hold up a small one on another", "[net][quic][connection]"
) {
	// **The reason for the whole exercise.** `docs/CODE_ARCH.md` §10 calls the
	// shared reliable window "a property of the design": a megabyte snapshot
	// stalls a door opening because both travel through one ordered window. Two
	// streams have two windows.
	Fixture fixture;
	REQUIRE(fixture.Settle());

	const std::string snapshot(60000, 'z');
	REQUIRE(fixture.Client->Send(0, Text(snapshot), fixture.Now));
	REQUIRE(fixture.Client->Send(1, Text("door"), fixture.Now));

	// A handful of ticks: nowhere near enough for sixty kilobytes, and plenty for
	// four bytes on a channel of its own.
	fixture.Step(3);

	CHECK(Messages(*fixture.Server, 1) == std::vector<std::string>{"door"});
	CHECK(Messages(*fixture.Server, 0).empty());

	fixture.Step(60);
	const std::vector<std::string> late = Messages(*fixture.Server, 0);
	REQUIRE(late.size() == 1);
	CHECK(late[0].size() == snapshot.size());
}

// --- unreliable traffic -----------------------------------------------------

TEST_CASE("an unreliable message arrives as a datagram frame", "[net][quic][connection]") {
	Fixture fixture;
	REQUIRE(fixture.Settle());

	REQUIRE(fixture.Client->SendUnreliable(3, Text("position"), fixture.Now));
	fixture.Step(3);

	const std::vector<std::string> found = Messages(*fixture.Server, 3);
	REQUIRE(found.size() == 1);
	CHECK(found[0] == "position");
	CHECK(fixture.Client->Stats().Datagrams == 1);
}

TEST_CASE("what a later flush of one tick has to send goes out in that tick", "[net][quic][connection]") {
	Fixture fixture;
	REQUIRE(fixture.Settle());
	fixture.Step(10);
	fixture.Server->ClearInbound();

	// An acknowledgement when the host polls, then what the tick made.
	fixture.Now += Fixture::TICK;
	REQUIRE(fixture.Client->SendUnreliable(8, Text("poll"), fixture.Now));
	fixture.Client->Flush(fixture.Now);
	REQUIRE(fixture.Client->Send(2, Text("input"), fixture.Now));
	REQUIRE(fixture.Client->SendUnreliable(9, Text("again"), fixture.Now));
	fixture.Client->Flush(fixture.Now);
	CHECK(fixture.Client->DroppedAtFlush() == 0);
	fixture.PumpServer();

	CHECK(Messages(*fixture.Server, 8) == std::vector<std::string>{"poll"});
	CHECK(Messages(*fixture.Server, 2) == std::vector<std::string>{"input"});
	CHECK(Messages(*fixture.Server, 9) == std::vector<std::string>{"again"});
}

TEST_CASE("an unreliable message reports whether it arrived", "[net][quic][connection]") {
	// **The one thing the hand-rolled stack structurally cannot do.** RFC 9221
	// datagrams are never retransmitted and their containing packet is still
	// acknowledged, so a server publishing a still world sees the whole outbound
	// stream rather than the reliable slice of it - which is `D00014`'s fourth
	// argument and the gap `net::CongestionControl` was shipped with.
	Fixture fixture;
	REQUIRE(fixture.Settle());

	for (int index = 0; index < 5; index++) {
		REQUIRE(fixture.Client->SendUnreliable(3, Text("tick"), fixture.Now));
		fixture.Step(2);
	}
	fixture.Step(6);

	CHECK(fixture.Client->Stats().Datagrams == 5);
	CHECK(fixture.Client->Stats().DatagramsAcknowledged > 0);
}

TEST_CASE("an unreliable message too large for one datagram is refused whole", "[net][quic][connection]") {
	Fixture fixture;
	REQUIRE(fixture.Settle());

	const std::string big(4000, 'q');
	CHECK_FALSE(fixture.Client->SendUnreliable(3, Text(big), fixture.Now));
	CHECK(fixture.Client->Stats().DatagramsRefused == 1);
}

TEST_CASE(
	"an unreliable message before the handshake is refused rather than queued", "[net][quic][connection]"
) {
	// Nothing would resend it, and a backlog that arrives all at once when the
	// handshake finishes is worse than the loss it was trying to avoid.
	Fixture fixture;
	CHECK_FALSE(fixture.Client->SendUnreliable(0, Text("early"), fixture.Now));
	CHECK(fixture.Client->Stats().DatagramsRefused == 1);
}

// --- over a link that loses things ------------------------------------------

TEST_CASE("a handshake completes across a lossy link", "[net][quic][connection]") {
	// `LossyTransport` is how the hand-rolled stack was proved and is how this
	// one is. The seed makes the failure reproducible from the file alone.
	LossSettings loss;
	loss.Inbound.LossChance = 0.2f;
	loss.Seed = 7;

	Fixture fixture(loss, loss);
	REQUIRE(fixture.Settle(200));
	CHECK(fixture.Client->State() == ConnectionState::Established);
}

TEST_CASE("a reliable message survives a dropped packet", "[net][quic][connection]") {
	Fixture fixture;
	REQUIRE(fixture.Settle());

	REQUIRE(fixture.Client->Send(0, Text("kept"), fixture.Now));

	// The next arrival at the server is discarded, whichever datagram that turns
	// out to be - which is worth more than a percentage, because a test knows
	// what it just sent and does not know which arrival that will be.
	static_cast<LossyTransport *>(fixture.ServerWire)->DropNext(1);
	fixture.Step(60);

	CHECK(Messages(*fixture.Server, 0) == std::vector<std::string>{"kept"});
}

TEST_CASE("a duplicated packet delivers its message once", "[net][quic][connection]") {
	LossSettings loss;
	loss.Duplicate = {3, 4, 5};

	Fixture fixture({}, loss);
	REQUIRE(fixture.Settle(80));

	REQUIRE(fixture.Client->Send(0, Text("once"), fixture.Now));
	fixture.Step(10);

	CHECK(Messages(*fixture.Server, 0) == std::vector<std::string>{"once"});
}

TEST_CASE("reordered packets are delivered in order on the stream", "[net][quic][connection]") {
	LossSettings loss;
	loss.Reorder = {2, 4, 6, 8};

	Fixture fixture({}, loss);
	REQUIRE(fixture.Settle(80));

	for (int index = 0; index < 6; index++) {
		REQUIRE(fixture.Client->Send(0, Text(std::to_string(index)), fixture.Now));
	}
	fixture.Step(30);

	const std::vector<std::string> found = Messages(*fixture.Server, 0);
	REQUIRE(found.size() == 6);
	for (size_t index = 0; index < found.size(); index++) {
		CHECK(found[index] == std::to_string(index));
	}
}

// --- lifecycle ---------------------------------------------------------------

TEST_CASE("a polite close reaches the peer", "[net][quic][connection]") {
	// **Not a formality.** Skipping it makes a peer that left politely
	// indistinguishable from one that crashed, and every clean exit then costs
	// the other end a full idle timeout.
	Fixture fixture;
	REQUIRE(fixture.Settle());

	fixture.Client->Close(fixture.Now);
	CHECK(fixture.Client->State() == ConnectionState::Closing);

	fixture.Step(2);
	CHECK(fixture.Server->State() == ConnectionState::Closed);
}

TEST_CASE("inbound is dropped when the caller has taken it", "[net][quic][connection]") {
	Fixture fixture;
	REQUIRE(fixture.Settle());

	REQUIRE(fixture.Client->Send(0, Text("taken"), fixture.Now));
	fixture.Step(4);
	REQUIRE(fixture.Server->Inbound().size() == 1);

	fixture.Server->ClearInbound();
	CHECK(fixture.Server->Inbound().empty());
}

TEST_CASE("the round trip is measured and the window is reported", "[net][quic][connection]") {
	Fixture fixture;
	REQUIRE(fixture.Settle());

	REQUIRE(fixture.Client->Send(0, Text("measure"), fixture.Now));
	fixture.Step(10);

	const Connection::Statistics stats = fixture.Client->Stats();
	CHECK(stats.Sent > 0);
	CHECK(stats.CongestionWindow > 0);
	// Zero would mean unknown rather than instant; something has crossed and
	// come back by now.
	CHECK(stats.RoundTripMilliseconds > 0.0);
}

TEST_CASE(
	"an exported value is the same on both ends and differs per connection", "[net][quic][connection]"
) {
	// What replaces `AdmissionTranscript`. A client's identity claim is signed
	// over one of these, so a signature captured from one connection proves
	// nothing on another and a relay holding one handshake with each side cannot
	// carry the claim across.
	Fixture first;
	REQUIRE(first.Settle());

	std::array<std::byte, 32> mine{};
	std::array<std::byte, 32> theirs{};
	REQUIRE(first.Client->Export("atomic identity", mine));
	REQUIRE(first.Server->Export("atomic identity", theirs));
	CHECK(mine == theirs);

	// A different label over the same connection is a different value.
	std::array<std::byte, 32> other{};
	REQUIRE(first.Client->Export("atomic something else", other));
	CHECK(mine != other);

	Fixture second;
	REQUIRE(second.Settle());
	std::array<std::byte, 32> later{};
	REQUIRE(second.Client->Export("atomic identity", later));
	CHECK(mine != later);
}

TEST_CASE("nothing can be exported before the handshake completes", "[net][quic][connection]") {
	Fixture fixture;
	std::array<std::byte, 32> value{};
	CHECK_FALSE(fixture.Client->Export("atomic identity", value));
}

// --- over a socket the operating system owns ---------------------------------

TEST_CASE("a handshake completes over two real UDP sockets", "[net][quic][connection]") {
	// **Everything above runs on the loopback, and this one does not.** The
	// loopback is a routed network in this process, which is the right harness
	// for the protocol and says nothing about whether the framing survives a
	// kernel: the datagram sizes, the source address a reply comes back from,
	// and the path bytes ngtcp2 compares are all the operating system's here.
	//
	// `tests/Transport.cpp` already binds sockets, so this is the same
	// precedent rather than a new one.
	std::unique_ptr<Transport> serverWire = engine::net::MakeUdpTransport(0);
	std::unique_ptr<Transport> clientWire = engine::net::MakeUdpTransport(0);
	if (serverWire == nullptr || clientWire == nullptr) {
		// A machine with no socket to bind. Skipped rather than failed, which is
		// what `Transport.cpp` does with the same situation.
		SUCCEED("no UDP socket available");
		return;
	}

	ConnectionSettings serving;
	serving.Tls.Seed = Seed();
	serving.Tls.HasSeed = true;

	ConnectionSettings connecting;
	connecting.Tls.PinIdentity = true;
	connecting.Tls.Expected = engine::net::quic::IdentityFor(Seed());

	// `Local()` reports the wildcard address a socket bound every interface on,
	// and a datagram has to be addressed somewhere in particular.
	const Endpoint where = Endpoint::FromIPv4({127, 0, 0, 1}, serverWire->Local().Port);

	double now = 0.0;
	std::unique_ptr<Connection> client = Connection::Connect(*clientWire, where, now, connecting);
	REQUIRE(client != nullptr);
	std::unique_ptr<Connection> server;

	std::vector<std::byte> datagram;
	for (int tick = 0; tick < 400; tick++) {
		now += 1.0 / 60.0;
		client->Flush(now);
		if (server != nullptr) {
			server->Flush(now);
		}

		while (serverWire->Receive(datagram).Status == TransportStatus::Ok) {
			if (server == nullptr) {
				if (Accepts(datagram)) {
					const Endpoint from = Endpoint::FromIPv4({127, 0, 0, 1}, clientWire->Local().Port);
					server = Connection::Accept(*serverWire, from, datagram, now, serving);
				}
				continue;
			}
			server->Receive(datagram, now);
		}
		while (clientWire->Receive(datagram).Status == TransportStatus::Ok) {
			client->Receive(datagram, now);
		}

		if (server != nullptr && client->State() == ConnectionState::Established &&
			server->State() == ConnectionState::Established) {
			break;
		}
	}

	REQUIRE(server != nullptr);
	CHECK(client->State() == ConnectionState::Established);
	CHECK(server->State() == ConnectionState::Established);
}

TEST_CASE(
	"a control message goes out ahead of queued unreliable messages", "[net][quic][connection][scheduling]"
) {
	// Under a congested window the unreliable backlog used to take every packet
	// first, and a control message waited seconds behind deltas it outlives.
	Fixture fixture;
	REQUIRE(fixture.Settle());
	const std::vector<std::byte> delta(900, std::byte{7});
	for (int index = 0; index < 200; index++)
		REQUIRE(fixture.Client->SendUnreliable(9, delta, fixture.Now));
	REQUIRE(fixture.Client->Send(4, Text("portal crossed"), fixture.Now));
	fixture.Step();

	CHECK(Messages(*fixture.Server, 4) == std::vector<std::string>{"portal crossed"});
	// The window, not the queue, bounds the first flush.
	CHECK(fixture.Client->Stats().Datagrams < 200);
}

TEST_CASE("a bulk channel takes turns with unreliable messages", "[net][quic][connection][scheduling]") {
	Fixture fixture;
	fixture.ServerSide.BulkChannels = 1u << 0;
	REQUIRE(fixture.Settle());
	const std::vector<std::byte> snapshot(200 * 1024, std::byte{5});
	REQUIRE(fixture.Server->Send(0, snapshot, fixture.Now));
	for (int index = 0; index < 20; index++)
		REQUIRE(fixture.Server->SendUnreliable(9, std::vector<std::byte>(900, std::byte{7}), fixture.Now));
	fixture.Step();

	// A large reliable message on a bulk channel cannot hold the unreliable queue still.
	CHECK(fixture.Server->Stats().Datagrams > 0);
}

// --- what one flush costs ---------------------------------------------------

namespace {
	// The link underneath, with a count of what was asked of it and a limit on
	// what it takes.
	class Gate final : public Transport {
	  public:
		explicit Gate(Transport &beneath) : Inner(beneath) {}

		size_t Batches = 0;
		size_t Taken = 0;
		size_t Room = SIZE_MAX;
		std::vector<size_t> Sizes;

		TransportStatus Send(const Endpoint &to, std::span<const std::byte> datagram) override {
			if (Room == 0) return TransportStatus::Full;
			Room--;
			Taken++;
			Sizes.push_back(datagram.size());
			return Inner.Send(to, datagram);
		}
		Handed SendAll(const Endpoint &to, std::span<const std::span<const std::byte>> datagrams) override {
			Batches++;
			return Transport::SendAll(to, datagrams);
		}
		Inbound Receive(std::vector<std::byte> &datagram) override {
			return Inner.Receive(datagram);
		}
		Endpoint Local() const override {
			return Inner.Local();
		}
		bool Open() const override {
			return Inner.Open();
		}
		void Close() override {
			Inner.Close();
		}

	  private:
		Transport &Inner;
	};

	// A settled pair whose client sends through a `Gate`.
	struct Gated : Fixture {
		Gate Out{*ClientWire};

		Gated() {
			ConnectionSettings settings;
			settings.Tls.PinIdentity = true;
			settings.Tls.Expected = engine::net::quic::IdentityFor(Seed());
			settings.BulkChannels = 1u << 0;
			Client = Connection::Connect(Out, ServerWire->Local(), Now, settings);
			REQUIRE(Settle());
			Step(20);
			Server->ClearInbound();
			Out.Batches = 0;
			Out.Taken = 0;
			Out.Sizes.clear();
		}
	};
}

TEST_CASE("small messages of every kind share packets", "[net][quic][connection][scheduling]") {
	Gated fixture;
	// Two frames' worth of each: more small messages than one frame names.
	std::vector<std::string> control;
	std::vector<std::string> unreliable;
	for (int index = 0; index < 40; index++) {
		control.push_back("control " + std::to_string(index));
		REQUIRE(fixture.Client->Send(4, Text(control.back()), fixture.Now));
		REQUIRE(fixture.Client->Send(2, Text("input " + std::to_string(index)), fixture.Now));
		unreliable.push_back("delta " + std::to_string(index));
		REQUIRE(fixture.Client->SendUnreliable(9, Text(unreliable.back()), fixture.Now));
	}
	REQUIRE(fixture.Client->Send(0, std::vector<std::byte>(3000, std::byte{5}), fixture.Now));
	fixture.Now += Fixture::TICK;
	fixture.Client->Flush(fixture.Now);
	CHECK(fixture.Client->DroppedAtFlush() == 0);

	// 121 messages and some five thousand bytes. A packet to each message would
	// be over a hundred.
	CHECK(fixture.Out.Taken <= 8);
	CHECK(fixture.Out.Batches == 1);
	for (size_t index = 0; index + 1 < fixture.Out.Sizes.size(); index++)
		CHECK(fixture.Out.Sizes[index] > Transport::MAXIMUM_DATAGRAM_BYTES / 2);

	fixture.PumpServer();
	CHECK(Messages(*fixture.Server, 4) == control);
	CHECK(Messages(*fixture.Server, 9) == unreliable);
	REQUIRE(Messages(*fixture.Server, 0).size() == 1);
	CHECK(Messages(*fixture.Server, 0)[0].size() == 3000);
}

TEST_CASE(
	"a bulk message goes on beside unreliable ones that nearly fill a packet", "[net][quic][connection]"
) {
	// The room behind such a message is too small for a piece of the bulk one,
	// which then has the next turn and not the one after.
	Gated fixture;
	REQUIRE(fixture.Client->Send(0, std::vector<std::byte>(4000, std::byte{5}), fixture.Now));
	for (int tick = 0; tick < 8; tick++) {
		for (int index = 0; index < 4; index++)
			REQUIRE(
				fixture.Client->SendUnreliable(9, std::vector<std::byte>(1100, std::byte{7}), fixture.Now)
			);
		fixture.Step();
	}
	CHECK(Messages(*fixture.Server, 0).size() == 1);
	CHECK(Messages(*fixture.Server, 9).size() > 8);
}

TEST_CASE("a flush with nothing to say says nothing", "[net][quic][connection]") {
	Gated fixture;
	// The second flush of a tick, and it must not delay what comes after it.
	for (int tick = 0; tick < 5; tick++) {
		fixture.Now += Fixture::TICK;
		REQUIRE(fixture.Client->Send(4, Text("said"), fixture.Now));
		CHECK(fixture.Client->Flush(fixture.Now) > 0);
		CHECK(fixture.Client->Flush(fixture.Now) == 0);
		fixture.PumpServer();
		fixture.Server->Flush(fixture.Now);
		fixture.PumpClient();
	}
	CHECK(Messages(*fixture.Server, 4).size() == 5);

	// Silence still ends the connection when the timers say so.
	for (int tick = 0; tick < 60 * 30 && fixture.Client->State() != ConnectionState::Closed; tick++) {
		fixture.Now += Fixture::TICK;
		fixture.Client->Flush(fixture.Now);
	}
	CHECK(fixture.Client->State() == ConnectionState::Closed);
}

TEST_CASE("packets a full wire refused go first when it has room", "[net][quic][connection]") {
	Gated fixture;
	const std::vector<std::byte> message(6000, std::byte{9});
	REQUIRE(fixture.Client->Send(1, message, fixture.Now));
	fixture.Out.Room = 2;
	fixture.Now += Fixture::TICK;
	// Sealed here and sent there, which is what a host with many clients does.
	fixture.Client->Write(fixture.Now);
	CHECK(fixture.Out.Taken == 0);
	CHECK(fixture.Client->SendWritten() == 2);
	// Nothing new goes past what waits.
	REQUIRE(fixture.Client->Send(2, Text("later"), fixture.Now));
	CHECK(fixture.Client->Flush(fixture.Now) == 0);
	CHECK(fixture.Client->Stats().Undeliverable == 0);

	fixture.Out.Room = SIZE_MAX;
	fixture.Client->Flush(fixture.Now);
	fixture.Client->Flush(fixture.Now);
	fixture.PumpServer();
	const std::vector<std::string> found = Messages(*fixture.Server, 1);
	REQUIRE(found.size() == 1);
	CHECK(found[0].size() == message.size());
	CHECK(Messages(*fixture.Server, 2) == std::vector<std::string>{"later"});
	// Kept and sent, so no loss had to be found and repaired.
	CHECK(fixture.Client->Stats().PacketsLost == 0);
}

// --- a peer that proves nothing, or takes nothing ---------------------------

TEST_CASE("a client that answers a Retry is let in, and only that client", "[net][quic][connection][retry]") {
	using engine::net::Cookie;
	using engine::net::quic::AnswersRetry;
	using engine::net::quic::RetryAnswer;
	using engine::net::quic::WriteRetry;

	Fixture fixture;
	std::optional<Cookie> made = Cookie::Begin();
	REQUIRE(made.has_value());
	Cookie &cookie = *made;
	std::vector<std::byte> initial;
	fixture.Client->Flush(fixture.Now);
	const Transport::Inbound first = fixture.ServerWire->Receive(initial);
	REQUIRE(first.Status == TransportStatus::Ok);
	REQUIRE(Accepts(initial));

	// Nothing proved yet, so there is no answer in it to accept.
	CHECK_FALSE(AnswersRetry(initial, first.From, fixture.Now, cookie).has_value());

	std::array<std::byte, engine::net::quic::RETRY_BYTES> packet{};
	const size_t written = WriteRetry(initial, first.From, fixture.Now, cookie, packet);
	REQUIRE(written > 0);
	// What it sends an address that never asked is far under what it was sent.
	CHECK(written * 8 < initial.size());

	// One bit of the tag, and the client ignores the packet. An on-path writer
	// cannot forge it, though an on-path reader can.
	std::array<std::byte, engine::net::quic::RETRY_BYTES> damaged = packet;
	damaged[written - 1] ^= std::byte{1};
	fixture.Client->Receive(std::span<const std::byte>(damaged).first(written), fixture.Now);
	CHECK(fixture.Client->State() == ConnectionState::Handshaking);

	fixture.ServerWire->Send(first.From, std::span<const std::byte>(packet).first(written));
	fixture.PumpClient();
	fixture.Now += Fixture::TICK;
	fixture.Client->Flush(fixture.Now);

	std::vector<std::byte> second;
	const Transport::Inbound again = fixture.ServerWire->Receive(second);
	REQUIRE(again.Status == TransportStatus::Ok);

	// The token is for this address, from this listener, for a short while.
	const std::optional<Endpoint> elsewhere = Endpoint::Parse("203.0.113.9:4433");
	REQUIRE(elsewhere.has_value());
	std::optional<Cookie> other = Cookie::Begin();
	REQUIRE(other.has_value());
	Cookie &stranger = *other;
	CHECK_FALSE(AnswersRetry(second, *elsewhere, fixture.Now, cookie).has_value());
	CHECK_FALSE(AnswersRetry(second, again.From, fixture.Now, stranger).has_value());
	// Asked again with a token in hand, a listener stays quiet.
	CHECK(WriteRetry(second, again.From, fixture.Now, cookie, packet) == 0);

	const std::optional<RetryAnswer> answer = AnswersRetry(second, again.From, fixture.Now, cookie);
	REQUIRE(answer.has_value());
	fixture.Server =
		Connection::Accept(*fixture.ServerWire, again.From, second, fixture.Now, fixture.ServerSide, answer);
	REQUIRE(fixture.Server != nullptr);
	CHECK(fixture.Settle());

	// Last, because a secret only rotates forwards.
	CHECK_FALSE(AnswersRetry(second, again.From, fixture.Now + 3600.0, cookie).has_value());
}

TEST_CASE("a repeated Initial names the connection it already opened", "[net][quic][connection][retry]") {
	// The client repeats its Initial until the server's id reaches it. A
	// listener that could not route the repeat would open a second connection.
	Fixture fixture;
	std::vector<std::byte> initial;
	fixture.Client->Flush(fixture.Now);
	const Transport::Inbound first = fixture.ServerWire->Receive(initial);
	REQUIRE(first.Status == TransportStatus::Ok);
	fixture.Server =
		Connection::Accept(*fixture.ServerWire, first.From, initial, fixture.Now, fixture.ServerSide);
	REQUIRE(fixture.Server != nullptr);

	std::array<std::byte, engine::net::quic::CONNECTION_ID_BYTES> named{};
	REQUIRE(engine::net::quic::RouteOf(initial, named));
	bool routed = false;
	for (const auto &id : fixture.Server->LocalIds()) {
		routed = routed || std::ranges::equal(id, named);
	}
	CHECK(routed);
}

TEST_CASE("a peer that takes nothing cannot grow the queue for it", "[net][quic][connection]") {
	Fixture fixture;
	REQUIRE(fixture.Settle());

	// The client goes silent. Everything sent to it from here waits.
	const std::vector<std::byte> message(256 * 1024, std::byte{3});
	uint64_t held = 0;
	while (held <= 2 * engine::net::quic::MAXIMUM_BACKLOG_BYTES &&
		   fixture.Server->Send(1, message, fixture.Now)) {
		held += message.size();
	}
	CHECK(held > engine::net::quic::MAXIMUM_BACKLOG_BYTES / 2);
	CHECK(held <= engine::net::quic::MAXIMUM_BACKLOG_BYTES);
	CHECK(fixture.Server->State() == ConnectionState::Established);

	// And the room comes back with the acknowledgements.
	bool taken = false;
	for (int tick = 0; tick < 600 && !taken; tick++) {
		fixture.Step();
		fixture.Client->ClearInbound();
		taken = fixture.Server->Send(1, message, fixture.Now);
	}
	CHECK(taken);
}
