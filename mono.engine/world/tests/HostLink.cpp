// The protocol between a driver and a supervised host.
//
// Driven over a local channel rather than a real process. What a second process
// adds - a socket, a partial write, an exec - is `parallel`'s to test and it
// does; what is left here is the protocol itself, which is the part that has to
// be right whichever transport is underneath.

#include <engine/core/Bytes.hpp>
#include <engine/core/Name.hpp>
#include <engine/core/Random.hpp>
#include <engine/parallel/Channel.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/HostLink.hpp>
#include <engine/world/Supervisor.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.world.hostlink")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::Name;
using engine::core::Random;
using engine::parallel::MakeLocalChannel;
using engine::world::Envelope;
using engine::world::HostDelivery;
using engine::world::HostFrame;
using engine::world::HostLink;
using engine::world::HostPlan;
using engine::world::HostSignal;
using engine::world::HostState;
using engine::world::Supervisor;
using engine::world::SupervisorSettings;

namespace hostlink_test {
	std::vector<std::byte> Bytes(std::string_view text) {
		std::vector<std::byte> payload(text.size());
		if (!text.empty()) {
			std::memcpy(payload.data(), text.data(), text.size());
		}
		return payload;
	}

	std::string Text(std::span<const std::byte> payload) {
		return std::string(reinterpret_cast<const char *>(payload.data()), payload.size());
	}

	Envelope Message(const char *key, const char *payload, uint64_t sequence) {
		Envelope envelope;
		envelope.Bus = engine::world::BusKind::Messaging;
		envelope.Operation = engine::world::BusOperation::Publish;
		envelope.Key = Name(key);
		envelope.From = Name("somewhere");
		envelope.Sequence = sequence;
		envelope.Payload = Bytes(payload);
		return envelope;
	}

	// A connected pair of links, standing in for a driver and one host.
	struct Pair {
		Pair() {
			auto [first, second] = MakeLocalChannel();
			Driver = std::make_unique<HostLink>(std::move(first), Name("driver"));
			Host = std::make_unique<HostLink>(std::move(second), Name("host.one"));
		}

		std::unique_ptr<HostLink> Driver;
		std::unique_ptr<HostLink> Host;
	};
}

using namespace hostlink_test;

TEST_CASE("a frame survives a round trip through the encoding", "[world]") {
	HostFrame written;
	written.Signal = HostSignal::Traffic;
	written.Host = Name("host.seven");
	written.World = Name("lobby");
	written.Tick = 987654321;
	written.Port = 45123;
	written.Traffic.push_back(Message("topic.a", "first", 1));
	written.Traffic.push_back(Message("topic.b", "second", 2));
	written.Deliveries.push_back(HostDelivery{Name("lobby"), {}});

	ByteWriter writer;
	WriteHostFrame(writer, written);

	ByteReader reader(writer.Bytes());
	HostFrame read;
	REQUIRE(ReadHostFrame(reader, read));

	REQUIRE(read.Signal == written.Signal);
	REQUIRE(read.Host == written.Host);
	REQUIRE(read.World == written.World);
	REQUIRE(read.Tick == written.Tick);
	REQUIRE(read.Port == written.Port);
	REQUIRE(read.Traffic.size() == 2);
	REQUIRE(read.Traffic[0].Key == Name("topic.a"));
	REQUIRE(Text(read.Traffic[1].Payload) == "second");
	REQUIRE(read.Deliveries.size() == 1);
	REQUIRE(read.Deliveries[0].World == Name("lobby"));
}

TEST_CASE("a checkpoint piece crosses whole and is refused in any other size", "[world][placement]") {
	HostFrame sent;
	sent.Signal = HostSignal::Checkpoint;
	sent.Piece = {Name("arena"), 90, 5000, 1000, std::vector<std::byte>(64, std::byte{7})};
	ByteWriter writer;
	WriteHostFrame(writer, sent);

	ByteReader reader(writer.Bytes());
	HostFrame read;
	REQUIRE(ReadHostFrame(reader, read));
	CHECK(read.Signal == HostSignal::Checkpoint);
	CHECK(read.Piece.World == sent.Piece.World);
	CHECK(read.Piece.Tick == 90);
	CHECK(read.Piece.Total == 5000);
	CHECK(read.Piece.Offset == 1000);
	CHECK(read.Piece.Bytes == sent.Piece.Bytes);

	ByteReader cut(writer.Bytes().first(writer.Bytes().size() - 1));
	CHECK_FALSE(ReadHostFrame(cut, read));

	// More than one frame may carry, whatever the sender claims.
	sent.Piece.Bytes.resize(engine::world::CHECKPOINT_PIECE_BYTES + 1);
	ByteWriter oversized;
	WriteHostFrame(oversized, sent);
	ByteReader large(oversized.Bytes());
	CHECK_FALSE(ReadHostFrame(large, read));
}

TEST_CASE("a frame that is not one is refused rather than half-read", "[world]") {
	std::vector<std::byte> rubbish(96);
	for (size_t index = 0; index < rubbish.size(); index++) {
		rubbish[index] = static_cast<std::byte>(Random::Bits(7u, static_cast<uint32_t>(index)));
	}

	ByteReader reader(rubbish);
	HostFrame frame;
	frame.Tick = 42;

	REQUIRE_FALSE(ReadHostFrame(reader, frame));

	// Untouched, so a caller reusing one frame across a poll loop cannot end up
	// acting on a mixture of the last good frame and a bad one.
	REQUIRE(frame.Tick == 42);
}

TEST_CASE("a truncated frame is refused", "[world]") {
	HostFrame written;
	written.Signal = HostSignal::Traffic;
	written.Traffic.push_back(Message("topic", "payload", 1));

	ByteWriter writer;
	WriteHostFrame(writer, written);

	const std::span<const std::byte> whole = writer.Bytes();
	for (size_t length = 1; length < whole.size(); length++) {
		ByteReader reader(whole.subspan(0, length));
		HostFrame read;
		REQUIRE_FALSE(ReadHostFrame(reader, read));
	}
}

TEST_CASE("a link stamps the sender rather than trusting it", "[world]") {
	// The same rule the driver applies to `Envelope::From`. An endpoint does
	// not get to say who it is when everything downstream keys on the answer.
	Pair pair;

	HostFrame frame;
	frame.Signal = HostSignal::Heartbeat;
	frame.Host = Name("somebody.else"); // ignored: already set, so kept
	REQUIRE(pair.Host->Send(frame));

	HostFrame unnamed;
	unnamed.Signal = HostSignal::Heartbeat;
	REQUIRE(pair.Host->Send(unnamed));

	std::vector<HostFrame> got;
	REQUIRE(pair.Driver->Receive(got) == 2);
	REQUIRE(got[0].Host == Name("somebody.else"));
	REQUIRE(got[1].Host == Name("host.one"));
}

TEST_CASE("a quiet tick sends nothing at all", "[world]") {
	// A universe is quiet most ticks. A frame per quiet tick is a frame per
	// tick, and the other end has to read every one of them.
	Pair pair;

	REQUIRE(pair.Host->SendTraffic({}));
	REQUIRE(pair.Host->SendDeliveries({}));

	std::vector<HostFrame> got;
	REQUIRE(pair.Driver->Receive(got) == 0);
	REQUIRE(got.empty());
}

TEST_CASE("traffic crosses in the order it was posted", "[world]") {
	Pair pair;

	std::vector<Envelope> traffic;
	for (int index = 0; index < 32; index++) {
		traffic.push_back(Message("churn", std::to_string(index).c_str(), static_cast<uint64_t>(index)));
	}
	REQUIRE(pair.Host->SendTraffic(traffic));

	std::vector<HostFrame> got;
	REQUIRE(pair.Driver->Receive(got) == 1);
	REQUIRE(got[0].Signal == HostSignal::Traffic);
	REQUIRE(got[0].Traffic.size() == 32);

	for (int index = 0; index < 32; index++) {
		REQUIRE(Text(got[0].Traffic[index].Payload) == std::to_string(index));
		REQUIRE(got[0].Traffic[index].Sequence == static_cast<uint64_t>(index));
	}
}

TEST_CASE("receive drains everything waiting rather than one frame", "[world]") {
	// The caller is a barrier that runs once a tick. A backlog left behind is a
	// backlog that grows.
	Pair pair;

	for (int index = 0; index < 25; index++) {
		REQUIRE(pair.Host->Heartbeat(static_cast<uint64_t>(index)));
	}

	std::vector<HostFrame> got;
	REQUIRE(pair.Host->Receive(got) == 0); // its own frames are not its own to read
	REQUIRE(pair.Driver->Receive(got) == 25);
	REQUIRE(got.size() == 25);
	REQUIRE(got.back().Tick == 24);

	// Appended rather than cleared, so a caller may accumulate.
	REQUIRE(pair.Driver->Receive(got) == 0);
	REQUIRE(got.size() == 25);
}

TEST_CASE("a link over a closed channel reports it rather than pretending", "[world]") {
	Pair pair;
	REQUIRE(pair.Driver->Connected());

	pair.Host->Close();
	REQUIRE_FALSE(pair.Driver->Connected());
	REQUIRE_FALSE(pair.Driver->Heartbeat(1));
	REQUIRE(pair.Driver->Dropped() == 1);
}

TEST_CASE("a link with no channel is a no-op rather than a crash", "[world]") {
	// What an unsupervised process holds. Every call has to be safe, because
	// the code above it does not branch on whether it is supervised.
	HostLink alone(nullptr, Name("nobody"));

	REQUIRE_FALSE(alone.Connected());
	REQUIRE_FALSE(alone.Heartbeat(1));

	std::vector<HostFrame> got;
	REQUIRE(alone.Receive(got) == 0);
	alone.Close();
}

TEST_CASE("garbage on the wire is discarded and counted, not acted on", "[world]") {
	auto [first, second] = MakeLocalChannel();
	HostLink driver(std::move(first), Name("driver"));

	// Something that is not a frame at all, straight onto the channel.
	std::vector<std::byte> rubbish(64);
	for (size_t index = 0; index < rubbish.size(); index++) {
		rubbish[index] = static_cast<std::byte>(Random::Bits(11u, static_cast<uint32_t>(index)));
	}
	second->Send(rubbish);

	// And one real frame behind it, which must still get through.
	HostLink host(std::move(second), Name("host.one"));
	REQUIRE(host.Heartbeat(99));

	std::vector<HostFrame> got;
	REQUIRE(driver.Receive(got) == 1);
	REQUIRE(got[0].Tick == 99);
	REQUIRE(driver.Malformed() == 1);
}

// --- the supervisor's side ---------------------------------------------------

namespace hostlink_test {
	// A supervisor with one host and a link to it, without a process.
	struct Supervised {
		Supervised() {
			SupervisorSettings settings;
			settings.HeartbeatSeconds = 5.0;
			Driver = std::make_unique<Supervisor>(settings);

			// Nothing spawned: the launcher succeeds and the link is attached
			// by hand, which is what `Attach` is for.
			Driver->SetLauncher([](const HostPlan &, engine::parallel::Process &) { return true; });

			HostPlan plan;
			plan.Name = Name("host.one");
			plan.Worlds = {Name("lobby"), Name("arena")};
			REQUIRE(Driver->Start({plan}) == 1);

			auto [driverEnd, hostEnd] = MakeLocalChannel();
			REQUIRE(Driver->Attach(Name("host.one"), std::move(driverEnd)));
			Host = std::make_unique<HostLink>(std::move(hostEnd), Name("host.one"));
		}

		std::unique_ptr<Supervisor> Driver;
		std::unique_ptr<HostLink> Host;
	};
}

TEST_CASE("a heartbeat over the link is the same event as one reported by hand", "[world]") {
	// The claim the whole link rests on: where a world runs is a deployment
	// decision, so nothing downstream may distinguish the two.
	Supervised pair;

	REQUIRE(pair.Host->Heartbeat(7));
	REQUIRE(pair.Driver->Pump(1.0) == 1);

	const auto status = pair.Driver->StatusOf(Name("host.one"));
	REQUIRE(status.State == HostState::Running);
	REQUIRE(status.Tick == 7);
	REQUIRE(status.Linked);

	// And the deadline is satisfied by it, which is the point.
	REQUIRE(pair.Driver->Poll(3.0) == 0);
	REQUIRE(pair.Driver->StatusOf(Name("host.one")).State == HostState::Running);
}

TEST_CASE("a host that answers while its tick stands still is visible", "[world]") {
	// A heartbeat says the link is being serviced. The tick says the simulation
	// is. A host wedged inside a system answers the first and not the second,
	// and a deadline alone would never notice.
	Supervised pair;

	for (int step = 0; step < 10; step++) {
		REQUIRE(pair.Host->Heartbeat(4));
		pair.Driver->Pump(static_cast<double>(step));
		REQUIRE(pair.Driver->Poll(static_cast<double>(step)) == 0);
	}

	const auto status = pair.Driver->StatusOf(Name("host.one"));
	REQUIRE(status.State == HostState::Running);
	REQUIRE(status.Tick == 4);
}

TEST_CASE("a ready frame is recorded and is a heartbeat too", "[world]") {
	Supervised pair;
	REQUIRE_FALSE(pair.Driver->StatusOf(Name("host.one")).Ready);

	HostFrame ready;
	ready.Signal = HostSignal::Ready;
	ready.Tick = 0;
	REQUIRE(pair.Host->Send(ready));
	REQUIRE(pair.Driver->Pump(1.0) == 1);

	REQUIRE(pair.Driver->StatusOf(Name("host.one")).Ready);
}

TEST_CASE("traffic a host posted reaches the driver in arrival order", "[world]") {
	Supervised pair;

	std::vector<Envelope> first{Message("a", "1", 1), Message("a", "2", 2)};
	std::vector<Envelope> second{Message("b", "3", 3)};
	REQUIRE(pair.Host->SendTraffic(first));
	REQUIRE(pair.Host->SendTraffic(second));

	REQUIRE(pair.Driver->Pump(1.0) == 2);
	REQUIRE(pair.Driver->Traffic().size() == 3);

	const std::vector<engine::world::HostTraffic> taken = pair.Driver->TakeTraffic();
	REQUIRE(taken.size() == 3);
	REQUIRE(Text(taken[0].Message.Payload) == "1");
	REQUIRE(Text(taken[2].Message.Payload) == "3");

	// Tagged with the host that sent it, not with what the frame claimed. The
	// router's check is "this host holds that world" and it cannot be made
	// against a field the sender wrote.
	REQUIRE(taken[0].Host == Name("host.one"));

	// Taken means taken. A second barrier must not re-apply the same requests.
	REQUIRE(pair.Driver->Traffic().empty());
}

TEST_CASE("a driver can send deliveries and a stop", "[world]") {
	Supervised pair;

	std::vector<HostDelivery> deliveries;
	deliveries.push_back(HostDelivery{Name("lobby"), {}});
	deliveries.back().Message.Key = Name("answer");
	deliveries.back().Message.Payload = Bytes("value");

	REQUIRE(pair.Driver->DeliverTo(Name("host.one"), deliveries));
	REQUIRE(pair.Driver->AskToStop(Name("host.one")));

	std::vector<HostFrame> got;
	REQUIRE(pair.Host->Receive(got) == 2);
	REQUIRE(got[0].Signal == HostSignal::Deliveries);
	REQUIRE(got[0].Deliveries.size() == 1);
	REQUIRE(got[0].Deliveries[0].World == Name("lobby"));
	REQUIRE(Text(got[0].Deliveries[0].Message.Payload) == "value");
	REQUIRE(got[1].Signal == HostSignal::Stop);
}

TEST_CASE("a retire request crosses the link and says which arrivals it read", "[world]") {
	Pair pair;
	CHECK(std::string(Describe(HostSignal::Retire)) == "retire");

	HostDelivery arrival;
	arrival.World = Name("arena");
	arrival.Message.Bus = engine::world::BusKind::Teleport;
	HostDelivery reply = arrival;
	reply.Message.Reply.Value = 4;
	const std::vector<HostDelivery> batch{arrival, reply, arrival};
	REQUIRE(pair.Driver->SendDeliveries(batch));
	CHECK(pair.Driver->ArrivalsSent() == 2);

	// Nothing read yet, so the request does not vouch for the two on the way.
	REQUIRE(pair.Host->Retire());
	std::vector<HostFrame> got;
	REQUIRE(pair.Host->Receive(got) == 1);
	REQUIRE(pair.Host->Retire());

	got.clear();
	REQUIRE(pair.Driver->Receive(got) == 2);
	CHECK(got[0].Signal == HostSignal::Retire);
	CHECK(got[0].Host == Name("host.one"));
	CHECK(got[0].Tick == 0);
	CHECK(got[1].Tick == 2);

	// The signal after the last one is still refused.
	ByteWriter writer;
	WriteHostFrame(writer, got[0]);
	std::vector<std::byte> unknown(writer.Bytes().begin(), writer.Bytes().end());
	unknown[sizeof(uint32_t)] = static_cast<std::byte>(static_cast<uint8_t>(HostSignal::Retire) + 1);
	ByteReader reader(unknown);
	HostFrame frame;
	CHECK_FALSE(ReadHostFrame(reader, frame));
}

TEST_CASE("a host whose link closes is treated as dead", "[world]") {
	// Sooner than the deadline, and it works for an in-process host that has no
	// child to reap. The deadline stays as the answer for one that is wedged
	// rather than gone.
	Supervised pair;

	REQUIRE(pair.Host->Heartbeat(1));
	REQUIRE(pair.Driver->Pump(1.0) == 1);
	REQUIRE(pair.Driver->StatusOf(Name("host.one")).State == HostState::Running);

	pair.Host->Close();

	// Well inside the five-second deadline, so nothing but the closed link can
	// be what noticed.
	REQUIRE(pair.Driver->Poll(1.5) == 1);
	REQUIRE(pair.Driver->StatusOf(Name("host.one")).Restarts == 1);
}

TEST_CASE("an unknown host cannot be sent to or attached", "[world]") {
	Supervised pair;

	REQUIRE_FALSE(pair.Driver->SendTo(Name("nobody"), {}));
	REQUIRE_FALSE(pair.Driver->AskToStop(Name("nobody")));
	REQUIRE_FALSE(pair.Driver->DeliverTo(Name("nobody"), {}));

	auto [first, second] = MakeLocalChannel();
	REQUIRE_FALSE(pair.Driver->Attach(Name("nobody"), std::move(first)));
}

TEST_CASE("a host reporting a world held down says which one", "[world]") {
	Supervised pair;

	HostFrame faulted;
	faulted.Signal = HostSignal::Faulted;
	faulted.World = Name("arena");
	REQUIRE(pair.Host->Send(faulted));

	// Twice, to prove it is not counted twice: a host repeating itself every
	// tick would otherwise grow the list without bound.
	REQUIRE(pair.Host->Send(faulted));
	REQUIRE(pair.Driver->Pump(1.0) == 2);

	REQUIRE(pair.Driver->HeldDown().size() == 1);
	REQUIRE(pair.Driver->HeldDown()[0] == Name("arena"));
}

TEST_CASE("a host sending what only a driver sends is refused", "[world]") {
	// Not merged, not acted on. A host answering its own worlds' bus requests
	// would be the second source of truth the design exists to avoid.
	Supervised pair;

	std::vector<HostDelivery> deliveries;
	deliveries.push_back(HostDelivery{Name("lobby"), {}});
	REQUIRE(pair.Host->SendDeliveries(deliveries));

	HostFrame stop;
	stop.Signal = HostSignal::Stop;
	REQUIRE(pair.Host->Send(stop));

	REQUIRE(pair.Driver->Pump(1.0) == 2);
	REQUIRE(pair.Driver->Traffic().empty());
	REQUIRE(pair.Driver->HeldDown().empty());
}

TEST_CASE("a link carries whatever a fuzzer puts through it", "[world][fuzz]") {
	// Payloads and names of every shape, in both directions, with the reader
	// asserting on what the writer said rather than on a fixed expectation.
	Pair pair;

	for (uint32_t round = 0; round < 400; round++) {
		HostFrame sent;
		sent.Signal = static_cast<HostSignal>(Random::Bits(round, 1) % 5);
		sent.World = Name("world." + std::to_string(Random::Bits(round, 2) % 8));
		sent.Tick = Random::Bits(round, 3);

		const size_t count = Random::Bits(round, 4) % 6;
		for (size_t index = 0; index < count; index++) {
			const size_t length = Random::Bits(round, static_cast<uint32_t>(10 + index)) % 300;
			sent.Traffic.push_back(Message("k", std::string(length, 'z').c_str(), index));
		}

		REQUIRE(pair.Host->Send(sent));

		std::vector<HostFrame> got;
		REQUIRE(pair.Driver->Receive(got) == 1);
		REQUIRE(got[0].Signal == sent.Signal);
		REQUIRE(got[0].World == sent.World);
		REQUIRE(got[0].Tick == sent.Tick);
		REQUIRE(got[0].Traffic.size() == sent.Traffic.size());
		for (size_t index = 0; index < count; index++) {
			REQUIRE(got[0].Traffic[index].Payload == sent.Traffic[index].Payload);
		}
	}
}

TEST_CASE("a heartbeat carries what the host's tick cost", "[world]") {
	// A driver cannot time another address space, so the only honest figure is
	// the one the host measured and sent. Without it a process holding half the
	// universe does not appear on the frame graph at all.
	Supervised pair;

	REQUIRE(pair.Host->Heartbeat(12, 4.5f));
	REQUIRE(pair.Driver->Pump(1.0) == 1);

	const auto status = pair.Driver->StatusOf(Name("host.one"));
	REQUIRE(status.Tick == 12);
	REQUIRE(status.Milliseconds == 4.5f);
}

TEST_CASE("a host that has never reported a cost reports zero, not a guess", "[world]") {
	Supervised pair;

	REQUIRE(pair.Host->Heartbeat(1));
	REQUIRE(pair.Driver->Pump(1.0) == 1);

	REQUIRE(pair.Driver->StatusOf(Name("host.one")).Milliseconds == 0.0f);
}

TEST_CASE("host phase frames preserve codec bounds and direction", "[world][host-exchange]") {
	for (bool command : {true, false}) {
		HostFrame frame;
		frame.Signal = command ? HostSignal::TickExchangeCommand : HostSignal::TickExchangeResult;
		frame.ExchangeCommand.Frame = 3;
		frame.ExchangeCommand.FrameSeconds = 1.0f / 60;
		frame.ExchangeResult.Frame = 3;
		frame.ExchangeResult.Success = true;
		frame.ExchangeResult.Rounds = 1;
		ByteWriter writer;
		WriteHostFrame(writer, frame);
		REQUIRE_FALSE(writer.Empty());
		ByteReader reader(writer.Bytes());
		HostFrame read;
		REQUIRE(ReadHostFrame(reader, read));
		CHECK(read.Signal == frame.Signal);
		CHECK((command ? read.ExchangeCommand.Frame : read.ExchangeResult.Frame) == 3);
		for (size_t count = 0; count < writer.Size(); count++) {
			ByteReader truncated(writer.Bytes().first(count));
			HostFrame sentinel;
			sentinel.Tick = 97;
			CHECK_FALSE(ReadHostFrame(truncated, sentinel));
			CHECK(sentinel.Tick == 97);
		}
		std::vector<std::byte> confused(writer.Bytes().begin(), writer.Bytes().end());
		confused[4] = static_cast<std::byte>(
			command ? HostSignal::TickExchangeResult : HostSignal::TickExchangeCommand
		);
		ByteReader wrongDirection(confused);
		CHECK_FALSE(ReadHostFrame(wrongDirection, read));
		const auto size = writer.Size();
		frame.ExchangeCommand.Frame = frame.ExchangeResult.Frame = 0;
		WriteHostFrame(writer, frame);
		CHECK(writer.Size() == size);
	}
}

TEST_CASE(
	"supervisor phase replies belong to the pending command and connected host", "[world][host-exchange]"
) {
	using namespace engine::world;
	Supervised pair;
	const Name host("host.one");
	TickExchangeCommand command;
	command.Operation = TickExchangeOperation::Collect;
	command.Frame = 7;
	REQUIRE_FALSE(pair.Driver->SendTickExchange(Name("missing"), command));
	REQUIRE(pair.Driver->SendTickExchange(host, command));
	REQUIRE_FALSE(pair.Driver->SendTickExchange(host, command));
	std::vector<HostFrame> received;
	REQUIRE(pair.Host->Receive(received) == 1);
	CHECK(received.front().ExchangeCommand.Frame == 7);
	CHECK(received.front().Signal == HostSignal::TickExchangeCommand);
	HostFrame response;
	response.Signal = HostSignal::TickExchangeResult;
	response.Host = Name("somebody.else");
	auto &result = response.ExchangeResult;
	result.Operation = command.Operation;
	result.Frame = command.Frame;
	result.Success = true;
	result.Requests.push_back({{"not.owned", "elsewhere", "contacts", 1, 2, 3}, {}});
	REQUIRE(pair.Host->Send(response));
	pair.Driver->Pump(1.0);
	REQUIRE_FALSE(pair.Driver->TakeTickExchange(host));
	result.Requests.front().Stamp.SourceWorld = "lobby";
	result.Round = 1;
	REQUIRE(pair.Host->Send(response));
	pair.Driver->Pump(1.0);
	REQUIRE_FALSE(pair.Driver->TakeTickExchange(host));
	result.Round = 0;
	REQUIRE(pair.Host->Send(response));
	REQUIRE(pair.Host->Send(response));
	pair.Driver->Pump(1.0);
	REQUIRE_FALSE(pair.Driver->TakeTickExchange(Name("somebody.else")));
	const auto accepted = pair.Driver->TakeTickExchange(host);
	REQUIRE(accepted);
	REQUIRE(accepted->Requests.size() == 1);
	CHECK(accepted->Requests.front().Stamp.SourceWorld == "lobby");
	CHECK(pair.Driver->TickExchangeDropped() == 3);
	CHECK_FALSE(pair.Driver->TakeTickExchange(host));

	command.Operation = TickExchangeOperation::Serve;
	command.Requests.push_back({{"elsewhere", "not.owned", "contacts", 1, 2, 3}, {}});
	REQUIRE_FALSE(pair.Driver->SendTickExchange(host, command));
	command.Requests.front().Stamp.DestinationWorld = "arena";
	REQUIRE(pair.Driver->SendTickExchange(host, command));
	result.Operation = command.Operation;
	result.Requests.clear();
	result.Replies.push_back({command.Requests.front().Stamp, 2, 3, TickExchangeStatus::Complete, {}});
	result.Replies.front().Stamp.Sequence++;
	REQUIRE(pair.Host->Send(response));
	pair.Driver->Pump(1.0);
	CHECK_FALSE(pair.Driver->TakeTickExchange(host));
	result.Replies.front().Stamp = command.Requests.front().Stamp;
	REQUIRE(pair.Host->Send(response));
	pair.Driver->Pump(1.0);
	REQUIRE(pair.Driver->TakeTickExchange(host));
	CHECK(pair.Driver->TickExchangeDropped() == 4);
	command.Operation = TickExchangeOperation::Apply;
	command.Requests.clear();
	command.Replies = result.Replies;
	CHECK_FALSE(pair.Driver->SendTickExchange(host, command));
}

TEST_CASE(
	"phase cancellation supersedes lost replies and link replacement discards old state",
	"[world][host-exchange]"
) {
	using namespace engine::world;
	Supervised pair;
	const Name host("host.one");
	TickExchangeCommand command;
	command.Frame = 11;
	REQUIRE(pair.Driver->SendTickExchange(host, command));
	HostFrame old;
	old.Signal = HostSignal::TickExchangeResult;
	old.ExchangeResult.Frame = 11;
	old.ExchangeResult.Success = true;
	command.Operation = TickExchangeOperation::Cancel;
	command.Frame = 12;
	CHECK_FALSE(pair.Driver->SendTickExchange(host, command));
	command.Frame = 11;
	command.Round = 9;
	REQUIRE(pair.Driver->SendTickExchange(host, command));
	REQUIRE(pair.Host->Send(old));
	pair.Driver->Pump(1.0);
	CHECK_FALSE(pair.Driver->TakeTickExchange(host));
	HostFrame cancelled;
	cancelled.Signal = HostSignal::TickExchangeResult;
	cancelled.ExchangeResult.Operation = TickExchangeOperation::Cancel;
	cancelled.ExchangeResult.Frame = 11;
	cancelled.ExchangeResult.Round = 9;
	cancelled.ExchangeResult.Success = true;
	REQUIRE(pair.Host->Send(cancelled));
	pair.Driver->Pump(1.0);
	auto [driverEnd, hostEnd] = MakeLocalChannel();
	REQUIRE(pair.Driver->Attach(host, std::move(driverEnd)));
	pair.Host = std::make_unique<HostLink>(std::move(hostEnd), host);
	CHECK_FALSE(pair.Driver->TakeTickExchange(host));
	REQUIRE(pair.Host->Send(cancelled));
	pair.Driver->Pump(1.0);
	CHECK_FALSE(pair.Driver->TakeTickExchange(host));
	command = {};
	command.Frame = 1;
	REQUIRE(pair.Driver->SendTickExchange(host, command));
	old.ExchangeResult.Frame = 1;
	REQUIRE(pair.Host->Send(old));
	pair.Driver->Pump(1.0);
	REQUIRE(pair.Driver->TakeTickExchange(host));
	CHECK(pair.Driver->TickExchangeDropped() == 2);
}

TEST_CASE(
	"presentation bindings preserve exact tuples and reject malformed snapshots transactionally",
	"[world][hostlink]"
) {
	using namespace engine::world;
	const PresentationEndpointBinding exported{{"far", "images", 200, 2}, {"far", "images", 100, 8}};
	const PresentationEndpointBinding returned{
		{"$presentation-return.0", "reply", 100, 9}, {"far", "reply", 100, 9}
	};
	const PresentationBindings expected{100, 3, {exported}, {returned}};
	ByteWriter writer;
	REQUIRE(WritePresentationBindings(writer, expected));
	PresentationBindings decoded;
	ByteReader reader(writer.Bytes());
	REQUIRE(ReadPresentationBindings(reader, decoded));
	CHECK(decoded == expected);
	CHECK(reader.Remaining() == 0);
	for (size_t length = 0; length < writer.Size(); ++length) {
		ByteReader truncated(writer.Bytes().first(length));
		CHECK_FALSE(ReadPresentationBindings(truncated, decoded));
		CHECK(decoded == expected);
	}
	SECTION("duplicate local tuple") {
		auto invalid = expected;
		auto duplicate = exported;
		duplicate.Published.Generation++;
		invalid.Exports.push_back(duplicate);
		ByteWriter refused;
		CHECK_FALSE(WritePresentationBindings(refused, invalid));
		CHECK(refused.Size() == 0);
	}
	SECTION("duplicate public tuple") {
		auto invalid = expected;
		auto duplicate = exported;
		duplicate.Local.Generation++;
		invalid.Exports.push_back(duplicate);
		ByteWriter refused;
		CHECK_FALSE(WritePresentationBindings(refused, invalid));
	}
	SECTION("aggregate count rejected before endpoints") {
		ByteWriter invalid;
		invalid.WriteUInt32(0x31424250u);
		invalid.WriteUInt64(100);
		invalid.WriteUInt64(4);
		invalid.WriteUInt32(MAX_PRESENTATION_DIRECTORY);
		invalid.WriteUInt32(1);
		ByteReader input(invalid.Bytes());
		CHECK_FALSE(ReadPresentationBindings(input, decoded));
		CHECK(decoded == expected);
	}
	SECTION("invalid endpoint") {
		auto invalid = expected;
		invalid.Returns[0].Published.Generation = 0;
		ByteWriter refused;
		CHECK_FALSE(WritePresentationBindings(refused, invalid));
	}
	HostFrame frame;
	frame.Signal = HostSignal::PresentationBindings;
	frame.Bindings = expected;
	ByteWriter framed;
	WriteHostFrame(framed, frame);
	HostFrame received;
	ByteReader framedInput(framed.Bytes());
	REQUIRE(ReadHostFrame(framedInput, received));
	CHECK(received.Signal == HostSignal::PresentationBindings);
	CHECK(received.Bindings == expected);
}

TEST_CASE(
	"presentation bindings retry the latest revision and deliver empty withdrawals", "[world][hostlink]"
) {
	using namespace engine::world;
	auto [first, second] = MakeLocalChannel({1024, 1024});
	HostLink sender(std::move(first)), receiver(std::move(second));
	PresentationBindings bindings{100, 1, {{{"far", "images", 200, 2}, {"far", "images", 100, 8}}}, {}};
	while (sender.Heartbeat(1)) {}
	CHECK_FALSE(sender.PublishPresentationBindings(bindings));
	std::vector<HostFrame> frames;
	receiver.Receive(frames);
	bindings.Revision = 2;
	bindings.Exports[0].Published.Generation++;
	REQUIRE(sender.PublishPresentationBindings(bindings));
	REQUIRE(sender.PublishPresentationBindings(bindings));
	frames.clear();
	receiver.Receive(frames);
	REQUIRE(frames.size() == 1);
	CHECK(frames[0].Bindings == bindings);
	bindings.Revision = 1;
	CHECK_FALSE(sender.PublishPresentationBindings(bindings));
	bindings.Revision = 3;
	bindings.Exports.clear();
	REQUIRE(sender.PublishPresentationBindings(bindings));
	frames.clear();
	receiver.Receive(frames);
	REQUIRE(frames.size() == 1);
	CHECK(frames[0].Bindings == bindings);
}

TEST_CASE(
	"presentation bindings refuse cross-kind local ambiguity while preserving identity mappings",
	"[world][hostlink]"
) {
	using namespace engine::world;
	const PresentationAddress local{"far", "images", 200, 2};
	const PresentationAddress publicExport{"far", "images", 100, 8};
	const PresentationAddress publicReturn{"near", "images", 100, 9};
	const PresentationBindings ambiguous{100, 1, {{local, publicExport}}, {{local, publicReturn}}};
	ByteWriter refused;
	refused.WriteUInt8(42);
	CHECK_FALSE(WritePresentationBindings(refused, ambiguous));
	REQUIRE(refused.Size() == 1);
	CHECK(refused.Bytes()[0] == std::byte{42});

	// Build the conflicting wire directly, independently of the rejecting encoder.
	ByteWriter wire;
	wire.WriteUInt32(0x31424250u);
	wire.WriteUInt64(100);
	wire.WriteUInt64(1);
	wire.WriteUInt32(1);
	wire.WriteUInt32(1);
	for (const auto &endpoint : {local, publicExport, local, publicReturn}) {
		wire.WriteString(endpoint.World);
		wire.WriteString(endpoint.Channel);
		wire.WriteUInt64(endpoint.Session);
		wire.WriteUInt64(endpoint.Generation);
	}
	const PresentationBindings identity{100, 2, {{local, local}}, {{publicReturn, publicReturn}}};
	auto decoded = identity;
	ByteReader reader(wire.Bytes());
	CHECK_FALSE(ReadPresentationBindings(reader, decoded));
	CHECK(reader.Failed());
	CHECK(decoded == identity);

	ByteWriter valid;
	REQUIRE(WritePresentationBindings(valid, identity));
	ByteReader validReader(valid.Bytes());
	decoded = {};
	REQUIRE(ReadPresentationBindings(validReader, decoded));
	CHECK(decoded == identity);
	CHECK(validReader.Remaining() == 0);
}
