#include <engine/core/Random.hpp>
#include <engine/ecs/Schema.hpp>
#include <engine/replication/Protocol.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

TEST_SUITE_ID("engine.replication.protocol")
TEST_DEPENDS("engine.core.bytes")
TEST_DEPENDS("engine.core.random")
TEST_TIER("fast")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::Random;
using engine::replication::Applied;
using engine::replication::Message;
using engine::replication::MessageKind;
using engine::replication::ReadMessage;
using engine::replication::User;
using engine::replication::WriteMessage;

namespace {
	Message Sentinel() {
		Message message;
		message.Kind = MessageKind::User;
		message.User.Bytes = {std::byte{0xC0}, std::byte{0xDE}};
		return message;
	}

	void CheckSentinel(const Message &message) {
		CHECK(message.Kind == MessageKind::User);
		REQUIRE(message.User.Bytes.size() == 2);
		CHECK(message.User.Bytes[0] == std::byte{0xC0});
		CHECK(message.User.Bytes[1] == std::byte{0xDE});
	}
}

TEST_CASE("a replication message refuses a trailing byte", "[replication][protocol]") {
	ByteWriter writer;
	WriteMessage(writer, Applied{.Tick = 42});
	std::vector<std::byte> bytes(writer.Bytes().begin(), writer.Bytes().end());
	bytes.push_back(std::byte{0xA5});

	ByteReader reader(bytes);
	Message message = Sentinel();
	CHECK_FALSE(ReadMessage(reader, message));
	CheckSentinel(message);
}

TEST_CASE("a packed snapshot unpacks whole and refuses damage", "[replication][protocol]") {
	std::vector<std::byte> world(200000);
	for (size_t index = 0; index < world.size(); index++)
		world[index] = static_cast<std::byte>(index / 1000);
	const std::vector<std::byte> packed = engine::replication::PackSnapshot(world);
	CHECK(packed.size() < world.size() / 10);

	std::vector<std::byte> back;
	REQUIRE(engine::replication::UnpackSnapshot(packed, back));
	CHECK(back == world);

	CHECK_FALSE(engine::replication::UnpackSnapshot(std::span(packed).first(packed.size() / 2), back));
	CHECK_FALSE(engine::replication::UnpackSnapshot(world, back));
	CHECK_FALSE(engine::replication::UnpackSnapshot({}, back));

	// A frame that declares four gigabytes and holds nothing.
	constexpr std::array<uint8_t, 9> BOMB{0x28, 0xB5, 0x2F, 0xFD, 0xA0, 0xFF, 0xFF, 0xFF, 0xFF};
	CHECK_FALSE(engine::replication::UnpackSnapshot(std::as_bytes(std::span(BOMB)), back));
	CHECK(back.size() <= world.size());
}

TEST_CASE("marking an encoded delta final is encoding it final", "[replication][protocol]") {
	engine::replication::Delta delta;
	delta.Tick = 7;
	delta.Part = 3;
	delta.Components.emplace_back().Values = {std::byte{0}, std::byte{0}};
	ByteWriter open;
	WriteMessage(open, delta);
	delta.Final = true;
	delta.Settled = 0x0123456789ABCDEF;
	ByteWriter last;
	WriteMessage(last, delta);

	std::vector<std::byte> marked = open.TakeBytes();
	engine::replication::MarkFinal(marked, delta.Settled);
	CHECK(marked == last.TakeBytes());

	// Anything else is left alone.
	ByteWriter other;
	WriteMessage(other, User{.Bytes = std::vector<std::byte>(64)});
	std::vector<std::byte> untouched = other.TakeBytes();
	const std::vector<std::byte> before = untouched;
	engine::replication::MarkFinal(untouched, 5);
	CHECK(untouched == before);
}

TEST_CASE("what a message waits for and what a client holds cross the wire", "[replication][protocol]") {
	const auto read = [](const auto &sent) {
		ByteWriter writer;
		WriteMessage(writer, sent);
		ByteReader reader(writer.Bytes());
		Message message;
		REQUIRE(ReadMessage(reader, message));
		return message;
	};
	engine::replication::Delta delta;
	delta.Settled = 41;
	delta.Structures = 42;
	CHECK(read(delta).Delta.Settled == 41);
	CHECK(read(delta).Delta.Structures == 42);
	CHECK(read(User{{std::byte{1}}, 43}).User.After == 43);
	CHECK(read(Applied{.Tick = 1, .Revision = 50, .Settled = 44}).Applied.Settled == 44);
	CHECK(read(engine::replication::Input{7, {std::byte{1}}, 45}).Input.Sequence == 45);
}

TEST_CASE("repeated inputs cross the wire and refuse what is not one", "[replication][protocol]") {
	using engine::replication::InputsAgain;
	const auto encode = [](const InputsAgain &again) {
		ByteWriter writer;
		WriteMessage(writer, again);
		return writer.TakeBytes();
	};
	// Alike, longer, shorter, empty, all different, and one byte repeated so that
	// what the two ends share could overlap.
	const std::vector<std::vector<uint8_t>> shapes{
		{1, 2, 3, 4, 5, 6},
		{1, 2, 3, 4, 5, 6},
		{1, 2, 9, 4, 5, 6},
		{1, 2, 9, 9, 9, 4, 5, 6},
		{1, 6},
		{},
		{8, 8, 8, 8},
		{8, 8},
	};
	InputsAgain run;
	run.First = 1000;
	uint64_t tick = 5'000'000'000;
	for (const auto &shape : shapes) {
		auto &input = run.Inputs.emplace_back();
		input.Tick = tick;
		input.Sequence = run.First + run.Inputs.size() - 1;
		for (const uint8_t value : shape)
			input.Bytes.push_back(static_cast<std::byte>(value));
		tick += run.Inputs.size() % 3 * 30000;
	}
	const std::vector<std::byte> bytes = encode(run);
	Message message;
	ByteReader reader(bytes);
	REQUIRE(ReadMessage(reader, message));
	REQUIRE(message.InputsAgain.Inputs.size() == run.Inputs.size());
	CHECK(message.InputsAgain.First == 1000);
	for (size_t index = 0; index < run.Inputs.size(); index++) {
		CAPTURE(index);
		CHECK(message.InputsAgain.Inputs[index].Tick == run.Inputs[index].Tick);
		CHECK(message.InputsAgain.Inputs[index].Sequence == run.Inputs[index].Sequence);
		CHECK(message.InputsAgain.Inputs[index].Bytes == run.Inputs[index].Bytes);
	}

	const auto refused = [](std::vector<std::byte> hostile) {
		ByteReader reader(hostile);
		Message read = Sentinel();
		const bool taken = ReadMessage(reader, read);
		if (!taken) CheckSentinel(read);
		return !taken;
	};
	for (size_t size = 0; size < bytes.size(); size++)
		CHECK(refused({bytes.begin(), bytes.begin() + static_cast<ptrdiff_t>(size)}));

	// Front: a version, a kind, the first number, a count, a tick. Then for each
	// how much later, its size, and what it shares at either end.
	constexpr size_t FIRST_AT = 3;
	constexpr size_t COUNT_AT = FIRST_AT + 8;
	constexpr size_t ENTRY_AT = COUNT_AT + 1 + 8;
	const auto changed = [&bytes](size_t at, uint8_t value) {
		std::vector<std::byte> hostile = bytes;
		hostile[at] = static_cast<std::byte>(value);
		return hostile;
	};
	for (const uint8_t count : {0, 1, 9, 255})
		CHECK(refused(changed(COUNT_AT, count)));
	// The first shares with nothing, and is no later than itself.
	CHECK(refused(changed(ENTRY_AT, 1)));
	CHECK(refused(changed(ENTRY_AT + 2, 255)));
	CHECK(refused(changed(ENTRY_AT + 3, 1)));
	CHECK(refused(changed(ENTRY_AT + 4, 1)));
	// The second shares more than there is.
	constexpr size_t SECOND_AT = ENTRY_AT + 5 + 6;
	CHECK(refused(changed(SECOND_AT + 3, 7)));
	CHECK(refused(changed(SECOND_AT + 4, 1)));
	run.First = 0;
	CHECK(refused(encode(run)));
	run.First = std::numeric_limits<uint64_t>::max();
	CHECK(refused(encode(run)));
	run.First = 1;
	run.Inputs.front().Bytes.resize(engine::replication::MAXIMUM_REPEATED_INPUT_BYTES + 1);
	CHECK(refused(encode(run)));

	// Any other damage is read or refused, and never more than the bounds.
	for (uint32_t round = 0; round < 20000; round++) {
		std::vector<std::byte> hostile = bytes;
		for (uint32_t change = 0; change < 3; change++)
			hostile[FIRST_AT + Random::Bits(round, 2 * change) % (hostile.size() - FIRST_AT)] =
				static_cast<std::byte>(Random::Bits(round, 2 * change + 1));
		ByteReader damaged(hostile);
		Message read;
		if (!ReadMessage(damaged, read)) continue;
		CHECK(read.InputsAgain.Inputs.size() <= engine::replication::MAXIMUM_REPEATED_INPUTS);
		for (const auto &input : read.InputsAgain.Inputs)
			REQUIRE(input.Bytes.size() <= engine::replication::MAXIMUM_REPEATED_INPUT_BYTES);
	}
}

TEST_CASE("entity lists retain the scalar little endian wire", "[replication][protocol]") {
	for (const size_t count : {size_t{0}, size_t{1}, size_t{257}, size_t{4096}}) {
		CAPTURE(count);
		engine::replication::Structure structure;
		structure.Tick = 0x0123456789ABCDEF;
		structure.Revision = 0x1122334455667788;
		for (size_t index = 0; index < count; index++) {
			structure.Created.emplace_back(std::numeric_limits<uint64_t>::max() - index * 0x0102030405ULL);
		}
		structure.Destroyed = {engine::ecs::Entity{0}, engine::ecs::Entity{0x8877665544332211}};
		structure.Forgotten = {engine::ecs::Entity{0xFEDCBA9876543210}};
		structure.Owed.assign(count, std::byte{3});

		ByteWriter scalar;
		scalar.WriteUInt16(engine::replication::PROTOCOL_VERSION);
		scalar.WriteUInt8(static_cast<uint8_t>(MessageKind::Structure));
		scalar.WriteUInt64(structure.Tick);
		scalar.WriteUInt64(structure.Revision);
		for (const auto *entities : {&structure.Created, &structure.Destroyed, &structure.Forgotten}) {
			scalar.WriteUInt32(static_cast<uint32_t>(entities->size()));
			for (const auto entity : *entities)
				scalar.WriteUInt64(entity.Id);
		}
		scalar.WriteUInt32(static_cast<uint32_t>(structure.Owed.size()));
		scalar.WriteRaw(structure.Owed.data(), structure.Owed.size());
		ByteWriter encoded;
		WriteMessage(encoded, structure);
		CHECK(
			std::vector<std::byte>(encoded.Bytes().begin(), encoded.Bytes().end()) ==
			std::vector<std::byte>(scalar.Bytes().begin(), scalar.Bytes().end())
		);
		ByteReader reader(scalar.Bytes());
		Message decoded;
		REQUIRE(ReadMessage(reader, decoded));
		CHECK(decoded.Structure.Tick == structure.Tick);
		CHECK(decoded.Structure.Revision == structure.Revision);
		CHECK(decoded.Structure.Created == structure.Created);
		CHECK(decoded.Structure.Destroyed == structure.Destroyed);
		CHECK(decoded.Structure.Forgotten == structure.Forgotten);
		CHECK(decoded.Structure.Owed == structure.Owed);

		for (size_t length = 0; length < encoded.Size(); length++) {
			ByteReader truncated(encoded.Bytes().first(length));
			Message message = Sentinel();
			CHECK_FALSE(ReadMessage(truncated, message));
			CheckSentinel(message);
		}
	}
}

TEST_CASE("entity lists refuse excessive counts before reading rows", "[replication][protocol]") {
	ByteWriter writer;
	writer.WriteUInt16(engine::replication::PROTOCOL_VERSION);
	writer.WriteUInt8(static_cast<uint8_t>(MessageKind::Structure));
	writer.WriteUInt64(1);
	writer.WriteUInt64(1);
	writer.WriteUInt32(engine::replication::MAXIMUM_ENTRIES + 1);
	writer.WriteUInt64(0x8877665544332211);
	ByteReader reader(writer.Bytes());
	Message message = Sentinel();
	CHECK_FALSE(ReadMessage(reader, message));
	CHECK(reader.Remaining() == sizeof(uint64_t));
	CheckSentinel(message);
}

TEST_CASE("a delta names no more components than its bytes hold", "[replication][protocol][hostile]") {
	const auto front = [](uint32_t components) {
		ByteWriter writer;
		engine::replication::Delta empty;
		empty.Tick = 1;
		WriteMessage(writer, empty);
		std::vector<std::byte> bytes = writer.TakeBytes();
		// An empty delta ends with its component count.
		bytes.resize(bytes.size() - sizeof(uint32_t));
		ByteWriter count;
		count.WriteUInt32(components);
		bytes.insert(bytes.end(), count.Bytes().begin(), count.Bytes().end());
		return bytes;
	};
	const auto reads = [](std::span<const std::byte> bytes) {
		ByteReader reader(bytes);
		Message message;
		return ReadMessage(reader, message);
	};
	CHECK(reads(front(0)));
	CHECK_FALSE(reads(front(engine::replication::MAXIMUM_ENTRIES)));

	// The least a component can be still reads.
	engine::replication::Delta least;
	least.Tick = 1;
	for (int index = 0; index < 3; ++index)
		least.Components.emplace_back().Component = engine::core::Name("a");
	ByteWriter writer;
	WriteMessage(writer, least);
	CHECK(reads(writer.Bytes()));
}

TEST_CASE("a schema chunk refuses an oversized payload before reading it", "[replication][protocol]") {
	const std::vector<std::byte> payload(engine::ecs::Schemas::MAXIMUM_DEFINITION_BYTES + 1);
	ByteWriter writer;
	writer.WriteUInt16(engine::replication::PROTOCOL_VERSION);
	writer.WriteUInt8(static_cast<uint8_t>(MessageKind::Schemas));
	writer.WriteString("test.SchemaPayloadBound");
	writer.WriteUInt32(sizeof(uint32_t));
	writer.WriteUInt32(0);
	writer.WriteUInt32(static_cast<uint32_t>(payload.size()));
	writer.WriteRaw(payload.data(), payload.size());

	ByteReader reader(writer.Bytes());
	Message message = Sentinel();
	CHECK_FALSE(ReadMessage(reader, message));
	CHECK(reader.Remaining() == payload.size());
	CheckSentinel(message);
}

TEST_CASE("arbitrary replication input cannot produce a partial message", "[.][sandbox][fuzz]") {
	// A failed seed is reproducible by its loop index, and the sentinel makes
	// the public all-or-nothing output contract observable.
	constexpr uint32_t ITERATIONS = 2'000;
	for (uint32_t iteration = 0; iteration < ITERATIONS; iteration++) {
		CAPTURE(iteration);
		const size_t size = Random::Bits(iteration, 1) % 256;
		std::vector<std::byte> bytes(size);
		for (size_t index = 0; index < bytes.size(); index++) {
			bytes[index] = static_cast<std::byte>(Random::Bits(iteration, static_cast<uint32_t>(index) + 2));
		}

		ByteReader reader(bytes);
		Message message = Sentinel();
		if (ReadMessage(reader, message)) {
			CHECK(reader.AtEnd());
		} else {
			CheckSentinel(message);
		}
	}
}

TEST_CASE("publication revisions and component tombstones round trip", "[replication][protocol]") {
	engine::replication::Delta delta;
	delta.Tick = 42;
	delta.Revision = 81;
	delta.Baseline = 42;
	delta.BaselineRevision = 79;
	engine::replication::ComponentDelta component;
	component.Component = engine::core::Name("test.Removed");
	component.Removed = {engine::ecs::Entity{19}, engine::ecs::NULL_ENTITY};
	delta.Components.push_back(component);
	ByteWriter writer;
	WriteMessage(writer, delta);
	ByteReader reader(writer.Bytes());
	Message message;
	REQUIRE(ReadMessage(reader, message));
	CHECK(message.Delta.Tick == delta.Tick);
	CHECK(message.Delta.Revision == delta.Revision);
	CHECK(message.Delta.BaselineRevision == delta.BaselineRevision);
	REQUIRE(message.Delta.Components.size() == 1);
	CHECK(message.Delta.Components[0].Removed == component.Removed);

	ByteWriter acknowledgement;
	WriteMessage(acknowledgement, Applied{42, 7, 81});
	ByteReader acknowledged(acknowledgement.Bytes());
	REQUIRE(ReadMessage(acknowledged, message));
	CHECK(message.Applied.Tick == 42);
	CHECK(message.Applied.ConsumedInput == 7);
	CHECK(message.Applied.Revision == 81);
}

TEST_CASE("traffic is counted by message kind and unreadable bytes are kept apart", "[replication]") {
	using namespace engine;
	replication::TrafficBreakdown traffic;
	core::ByteWriter user;
	replication::WriteMessage(user, replication::User{.Bytes = std::vector<std::byte>(5)});
	traffic.Count(user.Bytes());
	traffic.Count(user.Bytes());
	const std::array<std::byte, 3> junk{};
	traffic.Count(junk);

	const auto index = static_cast<size_t>(replication::MessageKind::User);
	CHECK(traffic.Messages[index] == 2);
	CHECK(traffic.Bytes[index] == 2 * user.Bytes().size());
	CHECK(traffic.UnknownMessages == 1);
	CHECK(traffic.UnknownBytes == 3);
	CHECK(traffic.TotalBytes() == 2 * user.Bytes().size() + 3);
}
