// Inputs that are sent twice, and counted once.
//
// An `Input` is reliable, so on a network that loses datagrams one of them holds up
// every later one until it was sent again. `InputsAgain` brings the same inputs on
// a channel that does not wait. The server may use whichever comes first, and must
// use each input once and in order, whatever a network or a client does.

#include "Wire.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/net/LossyTransport.hpp>
#include <engine/replication/Connector.hpp>
#include <engine/replication/InputRepeats.hpp>
#include <engine/replication/Listener.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.replication.inputrepeats")
TEST_DEPENDS("engine.net.lossytransport")
TEST_DEPENDS("engine.replication.quicwire")

using namespace replication_wire;
using namespace engine;
using replication::Input;
using replication::InputRepeats;
using replication::InputsAgain;

namespace {
	std::vector<std::byte> Encoded(const auto &message) {
		core::ByteWriter writer;
		replication::WriteMessage(writer, message);
		return {writer.Bytes().begin(), writer.Bytes().end()};
	}

	// An input that says which one it is, among bytes that stay the same.
	Input Numbered(uint64_t number, uint64_t tick) {
		Input input{tick, std::vector<std::byte>(40, std::byte{7}), number};
		input.Bytes[12] = static_cast<std::byte>(number);
		input.Bytes[13] = static_cast<std::byte>(number >> 8u);
		return input;
	}
	uint64_t NumberOf(const Input &input) {
		REQUIRE(input.Bytes.size() == 40);
		return static_cast<uint64_t>(input.Bytes[12]) | static_cast<uint64_t>(input.Bytes[13]) << 8u;
	}

	InputsAgain Run(uint64_t first, size_t count) {
		InputsAgain run;
		run.First = first;
		for (size_t index = 0; index < count; index++)
			run.Inputs.push_back(Numbered(first + index, 100 + first + index));
		return run;
	}

	std::vector<uint64_t> Taken(const replication::Authority &authority, replication::ClientId client) {
		std::vector<uint64_t> numbers;
		for (const Input &input : authority.Inputs(client))
			numbers.push_back(NumberOf(input));
		return numbers;
	}
}

TEST_CASE(
	"an input counts once however often and in whatever order it comes", "[replication][input-repeats]"
) {
	replication::Authority authority;
	const replication::ClientId client = authority.Admit();
	const auto send = [&](const auto &message) { return authority.Receive(client, Encoded(message)); };
	using Numbers = std::vector<uint64_t>;

	// The original is late, and comes after the repeat that had it.
	CHECK(send(Numbered(1, 101)));
	CHECK(send(Run(1, 3)));
	CHECK(Taken(authority, client) == Numbers{1, 2, 3});
	CHECK(send(Numbered(2, 102)));
	CHECK(send(Numbered(3, 103)));
	CHECK(send(Run(1, 3)));
	CHECK(Taken(authority, client) == Numbers{1, 2, 3});
	CHECK(authority.StatusOf(client).InputsFilled == 2);

	// It still counts once after the host used it.
	authority.ClearInputs(client);
	CHECK(authority.StatusOf(client).ConsumedInput == 103);
	CHECK(send(Numbered(3, 103)));
	CHECK(send(Run(2, 2)));
	CHECK(Taken(authority, client).empty());

	// A run that begins past the next input is left alone, and the originals bring it.
	CHECK(send(Run(6, 3)));
	CHECK(Taken(authority, client).empty());
	CHECK(send(Run(3, 3)));
	CHECK(Taken(authority, client) == Numbers{4, 5});
	CHECK(send(Numbered(6, 106)));
	CHECK(send(Run(6, 3)));
	CHECK(Taken(authority, client) == Numbers{4, 5, 6, 7, 8});

	// One without a number is a caller that repeats nothing.
	CHECK(send(Input{200, Numbered(9, 0).Bytes}));
	CHECK(send(Input{200, Numbered(9, 0).Bytes}));
	CHECK(Taken(authority, client) == Numbers{4, 5, 6, 7, 8, 9, 9});

	// A number from far ahead ends what this client can say, and nobody else's.
	const replication::ClientId other = authority.Admit();
	CHECK(send(Numbered(UINT64_MAX, 300)));
	CHECK(send(Numbered(9, 109)));
	CHECK(send(Run(9, 8)));
	CHECK(authority.Inputs(client).size() == 8);
	CHECK(authority.Receive(other, Encoded(Numbered(1, 1))));
	CHECK(authority.Inputs(other).size() == 1);
	CHECK(authority.Stats().Refused == 0);
}

TEST_CASE("a repeat holds the last inputs the server has not used", "[replication][input-repeats]") {
	InputRepeats repeats;
	const auto sent = [&](uint64_t tick, size_t bytes = 40) {
		Input input{tick, std::vector<std::byte>(bytes, std::byte{1}), repeats.Next()};
		repeats.Took(input);
	};
	const auto read = [&](uint64_t consumed) {
		core::ByteWriter writer;
		replication::Message message;
		if (!repeats.Write(writer, consumed)) {
			CHECK(writer.Bytes().empty());
			return InputsAgain{};
		}
		core::ByteReader reader(writer.Bytes());
		REQUIRE(replication::ReadMessage(reader, message));
		REQUIRE(message.Kind == replication::MessageKind::InputsAgain);
		return message.InputsAgain;
	};
	CHECK(read(0).Inputs.empty());
	sent(1);
	// The original went a moment ago, so there is nothing to say again.
	CHECK(read(0).Inputs.empty());
	for (uint64_t tick = 2; tick <= 20; tick++)
		sent(tick);
	CHECK(read(0).First == 13);
	CHECK(read(0).Inputs.size() == replication::MAXIMUM_REPEATED_INPUTS);
	CHECK(read(0).Inputs.back().Tick == 20);
	CHECK(read(17).First == 18);
	CHECK(read(17).Inputs.size() == 3);
	CHECK(read(19).Inputs.empty());
	// Two may have one tick, and the numbers tell them apart.
	sent(21);
	sent(21);
	CHECK(read(20).First == 21);
	CHECK(read(20).Inputs.size() == 2);
	// What cannot be repeated starts the run over, and the numbers go on.
	sent(22, replication::MAXIMUM_REPEATED_INPUT_BYTES + 1);
	CHECK(read(0).Inputs.empty());
	sent(23, replication::MAXIMUM_REPEATED_INPUT_BYTES);
	sent(24, 0);
	CHECK(read(0).First == 24);
	CHECK(read(0).Inputs.size() == 2);
	sent(5);
	CHECK(read(0).Inputs.empty());
	sent(6);
	CHECK(read(0).First == 26);
	sent(6 + 65536);
	CHECK(read(0).Inputs.empty());
}

TEST_CASE(
	"inputs over a bad network are used once, in order, and some of them sooner", "[replication][lab]"
) {
	const net::WireMode mode = GENERATE(net::WireMode::Quic, net::WireMode::Datagram);
	const std::string_view profile = GENERATE("mobile", "poor", "extreme");
	RegisterTypes();
	uint64_t filled = 0;
	for (const uint32_t seed : {1u, 2u, 3u, 5u}) {
		INFO("wire " << static_cast<int>(mode) << ", " << profile << ", seed " << seed);
		double now = 0.0;
		uint64_t tick = 0;
		auto ends = net::MakeLoopbackTransport(2);
		std::string error;
		const auto network = net::ParseProfileSpec(profile, {}, error);
		INFO(error);
		REQUIRE(network);
		net::LossSettings conditions = net::SettingsFor(*network, net::LinkEnd::Client, seed);
		conditions.Now = [&now] { return now; };
		net::LossyTransport far(std::move(ends[1]), conditions);
		replication::ListenerSettings serving;
		serving.Wire = mode;
		serving.Quic.Connection.ScheduleSeed = 1;
		replication::Listener server(*ends[0], serving);
		server.Authority().Replicate(core::Name("endtoend_test.Spot"));
		replication::ConnectorSettings joining;
		joining.Quic.Connection.ScheduleSeed = 2;
		joining.AttemptSeconds = 20.0;
		replication::Connector client(far, ends[0]->Local(), now, joining);
		ecs::Store world{"server"};
		ecs::Store copy{"client"};
		world.Set(world.Create(), Spot{1.0f, 0.0f});

		std::vector<uint64_t> used;
		const auto step = [&] {
			tick++;
			now = static_cast<double>(tick) / 60.0;
			server.Poll(now);
			for (const auto &submission : server.Inputs())
				for (const Input &input : submission.Inputs)
					used.push_back(NumberOf(input));
			server.ClearInputs();
			server.Publish(world, tick, now);
			server.Advance(now);
			world.ClearChanges();
			client.Poll(copy, now);
			client.Advance(now);
		};
		for (int wait = 0; wait < 3600 && !client.Joined(); wait++)
			step();
		REQUIRE(client.Joined());
		std::vector<uint64_t> sent;
		for (uint64_t number = 1; number <= 900; number++) {
			step();
			if (client.Submit(number, Numbered(number, number).Bytes, now)) sent.push_back(number);
		}
		for (int wait = 0; wait < 1200; wait++)
			step();
		// The datagram wire refuses an input while too many wait for an answer. A
		// refused one was never sent, and the client does not predict it.
		CHECK(sent.size() > (mode == net::WireMode::Quic ? 800 : 300));
		CHECK(used == sent);
		CHECK(client.Unconfirmed().empty());
		const auto links = server.Links();
		REQUIRE(links.size() == 1);
		filled += server.Authority().StatusOf(links.front().Client).InputsFilled;
	}
	CHECK(filled > 0);
}
