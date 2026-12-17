#include <engine/core/Random.hpp>
#include <engine/ecs/EnumTable.hpp>
#include <engine/script/Codec.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.script.codec")
TEST_DEPENDS("engine.core.random")
TEST_TIER("fast")

using Catch::Approx;
using engine::core::Random;
using engine::script::CODEC_MAX_BYTES;
using engine::script::CODEC_MAX_DEPTH;
using engine::script::CodecStatus;
using engine::script::Decode;
using engine::script::Encode;
using engine::script::EnumMember;
using engine::script::ScriptValue;
using engine::script::ValueTag;

namespace {
	ScriptValue Number(double value) {
		ScriptValue result{ValueTag::Number};
		result.Number = value;
		return result;
	}

	ScriptValue Text(std::string value) {
		ScriptValue result{ValueTag::String};
		result.Text = std::move(value);
		return result;
	}

	std::vector<std::byte> Bytes(ScriptValue value) {
		std::vector<std::byte> out;
		REQUIRE(Encode(value, out) == CodecStatus::Ok);
		return out;
	}

	// One value of every datatype the format holds outside `ScriptValue` itself.
	std::vector<ScriptValue> Datatypes() {
		using namespace engine::core;
		engine::ecs::EnumTable::Register("CodecTest", "Held");
		NumberSequence curve;
		for (uint32_t index = 0; index < SEQUENCE_CAPACITY; index++)
			curve.Add({static_cast<float>(index), static_cast<float>(index) * 0.5f, 0.25f});
		ScriptValue date{ValueTag::DateTime};
		date.Number = 1'700'000'000'123.0;
		ScriptValue buffer{ValueTag::Buffer};
		buffer.Text = std::string("\0\xFF raw", 6);
		return {
			ScriptValue::Of(Vector2{1.5f, -2.0f}),
			ScriptValue::Of(UDim{0.5f, 4.0f}),
			ScriptValue::Of(UDim2{0.1f, 2.0f, 0.3f, 4.0f}),
			ScriptValue::Of(Rect{1.0f, 2.0f, 3.0f, 4.0f}),
			ScriptValue::Of(AABB{{-1.0f, -2.0f, -3.0f}, {1.0f, 2.0f, 3.0f}}),
			ScriptValue::Of(Ray{{1.0f, 2.0f, 3.0f}, {0.0f, 1.0f, 0.0f}}),
			ScriptValue::Of(NumberRange{2.0f, 5.0f}),
			ScriptValue::Of(NumberKeypoint{0.5f, 2.0f, 0.125f}),
			ScriptValue::Of(ColorKeypoint{0.5f, Color3{0.1f, 0.2f, 0.3f}}),
			ScriptValue::Of(curve),
			ScriptValue::Of(ColorSequence{Color3{1.0f, 0.0f, 0.0f}, Color3{0.0f, 0.0f, 1.0f}}),
			ScriptValue::Of(TweenInfo{3.0f, EasingStyle::Elastic, EasingDirection::InOut, -1, true, 0.5f}),
			ScriptValue::Of(EnumMember{Name("CodecTest"), Name("Held")}),
			date,
			buffer,
		};
	}

	void AppendU32(std::vector<std::byte> &bytes, uint32_t value) {
		for (uint32_t shift = 0; shift < 32; shift += 8) {
			bytes.push_back(static_cast<std::byte>((value >> shift) & 0xFFu));
		}
	}
}

TEST_CASE("every value kind round-trips exactly", "[codec]") {
	// Every scalar round-trips.
	{
		const ScriptValue values[] = {
			ScriptValue{ValueTag::Nil},
			ScriptValue{ValueTag::False},
			Number(0.0),
			Number(-1.5),
			Number(1e300),
			Text(""),
			Text("hello"),
		};

		for (ScriptValue value : values) {
			std::vector<std::byte> bytes;
			REQUIRE(Encode(value, bytes) == CodecStatus::Ok);

			ScriptValue back;
			REQUIRE(Decode(bytes, back) == CodecStatus::Ok);
			CHECK(back == value);
		}
	}

	// A boolean keeps its value through both tags.
	{
		ScriptValue truth{ValueTag::True};
		truth.Boolean = true;

		std::vector<std::byte> bytes;
		REQUIRE(Encode(truth, bytes) == CodecStatus::Ok);

		ScriptValue back;
		REQUIRE(Decode(bytes, back) == CodecStatus::Ok);
		CHECK(back.Tag == ValueTag::True);
		CHECK(back.Boolean);
	}

	// Arrays and maps nest and round-trip.
	{
		ScriptValue inner{ValueTag::Array};
		inner.Items.push_back(Number(1.0));
		inner.Items.push_back(Text("two"));
		inner.Items.push_back(ScriptValue{ValueTag::Nil});

		ScriptValue outer{ValueTag::Map};
		outer.Entries.emplace_back("items", inner);
		outer.Entries.emplace_back("count", Number(3.0));

		std::vector<std::byte> bytes;
		REQUIRE(Encode(outer, bytes) == CodecStatus::Ok);

		ScriptValue back;
		REQUIRE(Decode(bytes, back) == CodecStatus::Ok);
		CHECK(back == outer);
	}

	// The three value types round-trip exactly.
	{
		ScriptValue vector{ValueTag::Vector3};
		vector.Vector = engine::core::Vector3{1.5f, -2.25f, 3.0f};

		ScriptValue colour{ValueTag::Color3};
		colour.Colour = engine::core::Color3{0.25f, 0.5f, 0.75f};

		ScriptValue frame{ValueTag::CFrame};
		frame.Frame = engine::core::CFrame::Angles(0.3f, 0.4f, 0.5f);

		for (const ScriptValue &value : {vector, colour, frame}) {
			std::vector<std::byte> bytes;
			ScriptValue copy = value;
			REQUIRE(Encode(copy, bytes) == CodecStatus::Ok);

			ScriptValue back;
			REQUIRE(Decode(bytes, back) == CodecStatus::Ok);
			CHECK(back == value);
		}
	}
}

TEST_CASE("a value's encoded width does not depend on its history or layout", "[codec]") {
	// A whole number stays eight bytes.
	{
		// The format must not shorten `1.0` to an integer and leave `1.5` a double.
		// That would make the bytes depend on the value's history rather than on
		// the value, and two VMs would disagree the first time one of them held a
		// number that happened to be whole.
		const std::vector<std::byte> whole = Bytes(Number(1.0));
		const std::vector<std::byte> fractional = Bytes(Number(1.5));

		CHECK(whole.size() == fractional.size());
		CHECK(whole.size() == 1 + sizeof(double));
	}

	// A CFrame is written field by field rather than as its bytes.
	{
		// Seven floats and a tag. A memcpy of the struct would be the same size
		// today and would change meaning the day a field moved or padding appeared,
		// which would silently reinterpret every old recording.
		ScriptValue frame{ValueTag::CFrame};
		frame.Frame = engine::core::CFrame{};

		CHECK(Bytes(frame).size() == 1 + 7 * sizeof(float));
	}
}

TEST_CASE("map keys are sorted by bytes, once for every consumer, and the bytes are stable", "[codec]") {
	// Map keys are sorted by bytes, whatever order they arrived in.
	{
		// **The determinism guarantee, and the whole reason `Encode` takes a
		// mutable reference.** A binding walks its table in whatever order its VM
		// offers; the sort is part of the format so neither binding has to
		// remember.
		ScriptValue forwards{ValueTag::Map};
		forwards.Entries.emplace_back("alpha", Number(1.0));
		forwards.Entries.emplace_back("beta", Number(2.0));
		forwards.Entries.emplace_back("gamma", Number(3.0));

		ScriptValue backwards{ValueTag::Map};
		backwards.Entries.emplace_back("gamma", Number(3.0));
		backwards.Entries.emplace_back("alpha", Number(1.0));
		backwards.Entries.emplace_back("beta", Number(2.0));

		CHECK(Bytes(forwards) == Bytes(backwards));

		// And the sort is applied in place, so the tree comes back in written order.
		std::vector<std::byte> out;
		REQUIRE(Encode(backwards, out) == CodecStatus::Ok);
		CHECK(backwards.Entries[0].first == "alpha");
		CHECK(backwards.Entries[2].first == "gamma");
	}

	// One sort serves the bus and the JSON document.
	{
		// `SortEntries` is public because `HttpService` writes the same tree as text
		// and the two orders have to be one order. A caller sorting for itself is
		// how the guarantee ends up living in two places and drifting.
		std::vector<std::pair<std::string, ScriptValue>> entries;
		entries.emplace_back("z", Number(1.0));
		entries.emplace_back("\xC3\xA9", Number(2.0)); // "é" in UTF-8
		entries.emplace_back("a", Number(3.0));

		REQUIRE(engine::script::SortEntries(entries) == CodecStatus::Ok);
		CHECK(entries[0].first == "a");
		CHECK(entries[1].first == "z");
		CHECK(entries[2].first == "\xC3\xA9");

		entries.emplace_back("a", Number(4.0));
		CHECK(engine::script::SortEntries(entries) == CodecStatus::DuplicateKey);
	}

	// The sort is by bytes and not by any language's collation.
	{
		// Lua compares with `strcoll` and JavaScript compares UTF-16 code units, so
		// a non-ASCII key is orderable two ways and neither VM's answer may reach
		// the wire. Byte order is the third answer, and it is the one both agree to.
		ScriptValue first{ValueTag::Map};
		first.Entries.emplace_back("z", Number(1.0));
		first.Entries.emplace_back("\xC3\xA9", Number(2.0)); // "é" in UTF-8

		ScriptValue second{ValueTag::Map};
		second.Entries.emplace_back("\xC3\xA9", Number(2.0));
		second.Entries.emplace_back("z", Number(1.0));

		CHECK(Bytes(first) == Bytes(second));

		// 0x7A ('z') sorts below 0xC3, so "z" comes first by bytes - which is the
		// opposite of what a locale-aware comparison would usually say.
		ScriptValue sorted = first;
		std::vector<std::byte> ignored;
		REQUIRE(Encode(sorted, ignored) == CodecStatus::Ok);
		CHECK(sorted.Entries[0].first == "z");
	}

	// Encoding is stable across repeated calls.
	{
		// What `just determinism` ultimately rests on: the same value produces the
		// same bytes every time, with no dependence on allocation addresses or on
		// how many times the encoder has run.
		ScriptValue value{ValueTag::Map};
		value.Entries.emplace_back("b", Number(2.0));
		value.Entries.emplace_back("a", Text("one"));

		const std::vector<std::byte> first = Bytes(value);
		for (int attempt = 0; attempt < 8; attempt++) {
			CHECK(Bytes(value) == first);
		}
	}
}

TEST_CASE("duplicate map keys are refused on both sides and decoded maps are canonical", "[codec]") {
	// Two entries with one key are refused rather than sorted together.
	{
		// **A binding can build one**, which is why this is `Encode`'s problem and
		// not the caller's: Lua's `[1]` and `["1"]` are two table keys and one name
		// once a key becomes a string. Writing both leaves a payload whose decode
		// keeps whichever the sort put second, and `std::sort` does not promise
		// which that is - so the value a receiver ends up with would depend on the
		// order the VM walked the table in. That is exactly the determinism §1 of
		// `Codec.hpp` exists to protect, arriving through a case the sort alone does
		// not cover.
		ScriptValue collided{ValueTag::Map};
		collided.Entries.emplace_back("1", Text("from the number"));
		collided.Entries.emplace_back("1", Text("from the string"));

		std::vector<std::byte> out;
		CHECK(Encode(collided, out) == CodecStatus::DuplicateKey);

		// Nested, so the refusal is not only checked at the top of a tree.
		ScriptValue outer{ValueTag::Map};
		outer.Entries.emplace_back("inner", collided);
		CHECK(Encode(outer, out) == CodecStatus::DuplicateKey);

		// And two keys that merely sort next to each other are fine.
		ScriptValue neighbours{ValueTag::Map};
		neighbours.Entries.emplace_back("1", Number(1.0));
		neighbours.Entries.emplace_back("10", Number(2.0));
		neighbours.Entries.emplace_back("2", Number(3.0));
		CHECK(Encode(neighbours, out) == CodecStatus::Ok);
	}

	// Decoded maps are canonical and duplicate-free.
	{
		std::vector<std::byte> bytes;
		bytes.push_back(static_cast<std::byte>(ValueTag::Map));
		AppendU32(bytes, 2);
		AppendU32(bytes, 1);
		bytes.push_back(std::byte{'z'});
		bytes.push_back(static_cast<std::byte>(ValueTag::Nil));
		AppendU32(bytes, 1);
		bytes.push_back(std::byte{'a'});
		bytes.push_back(static_cast<std::byte>(ValueTag::Nil));

		ScriptValue sorted;
		REQUIRE(Decode(bytes, sorted) == CodecStatus::Ok);
		REQUIRE(sorted.Entries.size() == 2);
		CHECK(sorted.Entries[0].first == "a");
		CHECK(sorted.Entries[1].first == "z");

		bytes[9] = std::byte{'a'};
		ScriptValue duplicate = Number(42.0);
		CHECK(Decode(bytes, duplicate) == CodecStatus::DuplicateKey);
		CHECK(duplicate.Tag == ValueTag::Nil);
	}
}

TEST_CASE("Encode refuses past its nesting and size limits and leaves nothing behind", "[codec]") {
	// Nesting past the limit is refused rather than truncated.
	{
		ScriptValue deep{ValueTag::Nil};
		for (uint32_t level = 0; level <= CODEC_MAX_DEPTH + 1; level++) {
			ScriptValue wrapper{ValueTag::Array};
			wrapper.Items.push_back(deep);
			deep = wrapper;
		}

		std::vector<std::byte> bytes;
		CHECK(Encode(deep, bytes) == CodecStatus::TooDeep);

		// And nothing partial is left behind: a caller that ignored the status must
		// not find half a message it could send.
		CHECK(bytes.empty());
	}

	// A payload past the size limit is refused.
	{
		ScriptValue big{ValueTag::Array};
		for (size_t index = 0; index < CODEC_MAX_BYTES; index++) {
			big.Items.push_back(Number(static_cast<double>(index)));
		}

		std::vector<std::byte> bytes;
		CHECK(Encode(big, bytes) == CodecStatus::TooLarge);
		CHECK(bytes.empty());
	}
}

TEST_CASE("Decode refuses malformed payloads rather than returning part of a value", "[codec]") {
	// A truncated payload is malformed rather than a partial value.
	{
		ScriptValue value{ValueTag::Map};
		value.Entries.emplace_back("key", Text("a reasonably long string"));

		std::vector<std::byte> bytes = Bytes(value);
		bytes.resize(bytes.size() - 4);

		ScriptValue back;
		CHECK(Decode(bytes, back) == CodecStatus::Malformed);
		CHECK(back.Tag == ValueTag::Nil);
	}

	// A lying length is refused before anything is reserved.
	{
		// A corrupt payload claiming four billion entries must fail on the check
		// rather than in the allocator. One byte is the least an encoded value can
		// be, so a count larger than the bytes remaining is a lie.
		std::vector<std::byte> bytes;
		bytes.push_back(static_cast<std::byte>(ValueTag::Array));
		for (int index = 0; index < 4; index++) {
			bytes.push_back(static_cast<std::byte>(0xFF));
		}

		ScriptValue back;
		CHECK(Decode(bytes, back) == CodecStatus::Malformed);
	}

	// Trailing bytes are refused.
	{
		// Accepting them would let a sender append anything it liked to a
		// well-formed message and have it ignored - a channel, and one nobody
		// audits.
		std::vector<std::byte> bytes = Bytes(Number(1.0));
		bytes.push_back(std::byte{0});

		ScriptValue back;
		CHECK(Decode(bytes, back) == CodecStatus::Malformed);
	}

	// An unknown tag is malformed rather than skipped.
	{
		// This format carries no length in front of a value, so there is no way to
		// step over something unknown. Guessing would decode the rest of the
		// payload as garbage that looks like data.
		std::vector<std::byte> bytes;
		bytes.push_back(static_cast<std::byte>(0x7F));

		ScriptValue back;
		CHECK(Decode(bytes, back) == CodecStatus::Malformed);
	}

	// An empty payload is malformed.
	{
		ScriptValue back;
		CHECK(Decode({}, back) == CodecStatus::Malformed);
	}
}

TEST_CASE("every datatype round-trips and any damage to one is refused or still a value", "[codec]") {
	for (const ScriptValue &value : Datatypes()) {
		CAPTURE(engine::script::Describe(value.Tag));
		const std::vector<std::byte> bytes = Bytes(value);
		ScriptValue back;
		REQUIRE(Decode(bytes, back) == CodecStatus::Ok);
		CHECK(back == value);

		for (size_t size = 0; size < bytes.size(); size++)
			CHECK(Decode(std::span(bytes).first(size), back) == CodecStatus::Malformed);
		for (size_t index = 0; index < bytes.size(); index++)
			for (const uint8_t written : {0x00, 0x01, 0x7F, 0xFF}) {
				auto damaged = bytes;
				damaged[index] = static_cast<std::byte>(written);
				if (Decode(damaged, back) == CodecStatus::Ok)
					CHECK(Encode(back, damaged) == CodecStatus::Ok);
				else
					CHECK(back.Tag == ValueTag::Nil);
			}
	}
}

TEST_CASE("Decode refuses names and numbers this build has no meaning for", "[codec]") {
	using namespace engine::core;
	ScriptValue back;
	const auto text = [](std::vector<std::byte> &bytes, std::string_view value) {
		AppendU32(bytes, static_cast<uint32_t>(value.size()));
		for (const char letter : value)
			bytes.push_back(static_cast<std::byte>(letter));
	};

	// A sender's text never becomes a name.
	engine::ecs::EnumTable::Register("CodecTest", "Held");
	for (const std::string_view member : {"NeverRegisteredByAnyone", "CodecTest"}) {
		std::vector<std::byte> bytes{static_cast<std::byte>(ValueTag::EnumItem)};
		text(bytes, "CodecTest");
		text(bytes, member);
		CHECK(Decode(bytes, back) == CodecStatus::Malformed);
	}
	CHECK_FALSE(Name::Exists("NeverRegisteredByAnyone"));

	std::vector<std::byte> sequence{static_cast<std::byte>(ValueTag::ColorSequence)};
	AppendU32(sequence, SEQUENCE_CAPACITY + 1);
	sequence.resize(sequence.size() + (SEQUENCE_CAPACITY + 1) * 16);
	CHECK(Decode(sequence, back) == CodecStatus::Malformed);

	for (const double millis : {1e300, 0.5, -1e15, std::numeric_limits<double>::quiet_NaN()}) {
		ScriptValue date{ValueTag::DateTime};
		date.Number = millis;
		CHECK(Decode(Bytes(date), back) == CodecStatus::Malformed);
	}
}

TEST_CASE("a decoder refuses values past its depth and byte limits", "[codec]") {
	SECTION("nesting") {
		std::vector<std::byte> bytes;
		for (uint32_t level = 0; level <= CODEC_MAX_DEPTH; level++) {
			bytes.push_back(static_cast<std::byte>(ValueTag::Array));
			AppendU32(bytes, 1);
		}
		bytes.push_back(static_cast<std::byte>(ValueTag::Nil));

		ScriptValue back = Number(42.0);
		CHECK(Decode(bytes, back) == CodecStatus::TooDeep);
		CHECK(back.Tag == ValueTag::Nil);
	}

	SECTION("bytes") {
		std::vector<std::byte> bytes(CODEC_MAX_BYTES + 1, std::byte{0});
		ScriptValue back = Number(42.0);
		CHECK(Decode(bytes, back) == CodecStatus::TooLarge);
		CHECK(back.Tag == ValueTag::Nil);
	}
}

TEST_CASE("hostile codec payloads leave a defined result", "[.][sandbox][fuzz]") {
	constexpr uint32_t ITERATIONS = 2'000;
	for (uint32_t iteration = 0; iteration < ITERATIONS; iteration++) {
		CAPTURE(iteration);

		const size_t byteCount = Random::Bits(iteration, 1) % 4096;
		std::vector<std::byte> bytes(byteCount);
		for (size_t index = 0; index < bytes.size(); index++) {
			bytes[index] = static_cast<std::byte>(Random::Bits(iteration, static_cast<uint32_t>(index) + 2));
		}

		ScriptValue value = Number(42.0);
		const CodecStatus status = Decode(bytes, value);
		if (status == CodecStatus::Ok) {
			std::vector<std::byte> canonical;
			CHECK(Encode(value, canonical) == CodecStatus::Ok);
		} else {
			CHECK(value.Tag == ValueTag::Nil);
		}
	}
}

TEST_CASE("owned value reads refuse structure overflow without consuming their budget", "[codec]") {
	engine::script::ValueReadBudget budget{15};
	CHECK(budget.Charge(3, 4));
	CHECK(budget.Remaining == 3);
	CHECK_FALSE(budget.Charge(4, 4));
	CHECK(budget.Remaining == 3);
	CHECK_FALSE(budget.Charge(SIZE_MAX, SIZE_MAX));
	CHECK(budget.Remaining == 3);
	CHECK(budget.Charge(0, SIZE_MAX));
	CHECK(budget.Remaining == 3);
}
