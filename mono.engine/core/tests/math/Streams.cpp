// Packed stream arithmetic: each function gets one worked case and its refusal.

#include <engine/core/math/Streams.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

TEST_SUITE_ID("engine.core.math.streams")
TEST_TIER("fast")

namespace mk = engine::core::math::streams;

namespace {
	template <typename T> engine::core::math::Bytes Span(std::vector<T> &values) {
		return {reinterpret_cast<std::byte *>(values.data()), values.size() * sizeof(T)};
	}
}

TEST_CASE("Axpy adds a scaled stream at any alignment and refuses a short one untouched", "[math][streams]") {
	std::vector<float> out = {1, 2, 3}, x = {10, 20, 30};
	CHECK(mk::Axpy(Span(out), 0.5f, Span(x), 3));
	CHECK(out == std::vector<float>{6, 12, 18});
	CHECK_FALSE(mk::Axpy(Span(out), 1.0f, Span(x), 4));
	CHECK(out == std::vector<float>{6, 12, 18});

	// One byte in, so every f32 straddles an alignment boundary, and the bytes
	// match the aligned call.
	std::vector<std::byte> raw(1 + 12), deltaRaw(1 + 12);
	const float start[3] = {1, 2, 3};
	std::memcpy(raw.data() + 1, start, 12);
	std::memcpy(deltaRaw.data() + 1, x.data(), 12);
	CHECK(
		mk::Axpy(
			engine::core::math::Bytes(raw).subspan(1), 0.5f, engine::core::math::Bytes(deltaRaw).subspan(1), 3
		)
	);
	std::vector<float> unaligned(3);
	std::memcpy(unaligned.data(), raw.data() + 1, 12);
	CHECK(unaligned == std::vector<float>{6, 12, 18});
}

TEST_CASE("WeightedAxpy weights each vertex of a strided stream", "[math][streams]") {
	std::vector<float> out = {0, 0, 0, 0, 0, 0}, weights = {1, 0.5f}, x = {1, 2, 3, 4, 4, 4};
	CHECK(mk::WeightedAxpy(Span(out), Span(weights), Span(x), 2, 3));
	CHECK(out == std::vector<float>{1, 2, 3, 2, 2, 2});
	CHECK_FALSE(mk::WeightedAxpy(Span(out), Span(weights), Span(x), 2, 0));
}

TEST_CASE("Gather and Scatter remap elements and are inverses", "[math][streams]") {
	std::vector<float> canonical = {1, 1, 2, 2, 3, 3}, display(8);
	std::vector<uint32_t> indices = {2, 0, 0, 1};
	CHECK(mk::Gather(Span(display), Span(canonical), Span(indices), 2));
	CHECK(display == std::vector<float>{3, 3, 1, 1, 1, 1, 2, 2});

	std::vector<float> back(6);
	CHECK(mk::Scatter(Span(back), Span(display), Span(indices), 2));
	CHECK(back == canonical);

	indices[0] = 3;
	CHECK_FALSE(mk::Gather(Span(display), Span(canonical), Span(indices), 2));
	CHECK_FALSE(mk::Gather(Span(display), Span(canonical), Span(indices), 0));
}

TEST_CASE("Interleave converts strided fields by index and refuses an out-of-range row", "[math][streams]") {
	// Two source rows of three bytes; rows taken in the order 1, 0, 1.
	std::vector<uint8_t> source = {10, 20, 30, 40, 50, 60};
	std::vector<uint32_t> indices = {1, 0, 1};
	std::vector<float> out(3 * 4, -1.0f);
	const mk::Field to{4, 16, mk::FieldType::F32}, from{1, 3, mk::FieldType::U8};
	CHECK(mk::Interleave(Span(out), to, Span(source), from, 2, 3, Span(indices), 0, 1.0, 10.0));
	CHECK(out == std::vector<float>{-1, 5, 6, -1, -1, 2, 3, -1, -1, 5, 6, -1});

	// An f32 doubled into u16, rows in order.
	std::vector<float> weights = {1.0f, 2.5f};
	std::vector<uint16_t> packed(2);
	CHECK(
		mk::Interleave(
			Span(packed),
			{0, 2, mk::FieldType::U16},
			Span(weights),
			{0, 4, mk::FieldType::F32},
			1,
			2,
			std::nullopt,
			0,
			2.0,
			1.0
		)
	);
	CHECK(packed == std::vector<uint16_t>{2, 5});

	indices[2] = 2;
	const std::vector<float> before = out;
	CHECK_FALSE(mk::Interleave(Span(out), to, Span(source), from, 2, 3, Span(indices), 0, 1.0, 10.0));
	CHECK(out == before);
}

TEST_CASE("no offset, stride or shared buffer takes a stream outside its bytes", "[math][streams]") {
	std::vector<uint32_t> out(4, 7), source = {1, 2, 3, 4}, indices = {0};
	const std::vector<uint32_t> before = out;
	const auto copy = [&](mk::Field to, mk::Field from, uint32_t components, uint32_t count) {
		return mk::Interleave(
			Span(out), to, Span(source), from, components, count, Span(indices), 0, 1.0, 1.0
		);
	};
	const auto u32 = mk::FieldType::U32;
	// Sums that wrap to a small number: an offset just below zero, and strides
	// whose product with the last row is a multiple of 2^64.
	CHECK_FALSE(copy({UINT64_MAX - 3, 4, u32}, {0, 4, u32}, 1, 1));
	CHECK_FALSE(copy({0, 4, u32}, {UINT64_MAX - 3, 4, u32}, 1, 1));
	indices[0] = 2048;
	CHECK_FALSE(copy({0, 4, u32}, {0, uint64_t(1) << 53, u32}, 1, 1));
	indices.assign(2049, 0);
	CHECK_FALSE(copy({0, uint64_t(1) << 53, u32}, {0, 4, u32}, 1, 2049));
	CHECK_FALSE(copy({0, 4, u32}, {0, 4, u32}, UINT32_MAX, 1));
	CHECK(out == before);

	// The indices are the output. Each passes the check, and the first row then
	// writes a huge number over the second.
	std::vector<uint32_t> shared = {1, 0}, wild = {0xFFFFFFF0u, 0xFFFFFFF0u};
	CHECK(mk::Scatter(Span(shared), Span(wild), Span(shared), 1));
	CHECK(shared == wild);
	shared = {0, 1};
	CHECK(
		mk::Interleave(Span(shared), {0, 4, u32}, Span(wild), {0, 4, u32}, 1, 2, Span(shared), 0, 1.0, 1.0)
	);
	CHECK(shared == wild);
}
