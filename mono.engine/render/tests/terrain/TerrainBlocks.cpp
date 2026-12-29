// Room for ground chunks: no two overlap, room that is given back is used again, and what a
// long flight left behind is closed.

#include "terrain/TerrainBlocks.hpp"

#include <engine/core/Random.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <utility>
#include <vector>

using namespace engine;
using namespace engine::render;

TEST_SUITE_ID("engine.render.terrainblocks");

namespace {
	using Room = TerrainBlocks::Room;
	using Place = TerrainBlocks::Place;
	constexpr TerrainBlocks::Limits LIMITS{
		.Smallest = {4'000, 30'000}, .Largest = {16'000, 120'000}, .All = {200'000, 1'500'000}
	};

	struct Chunk {
		Room Size;
		Place At;
	};

	// Whether every chunk lies in its block and none on another.
	bool Apart(const TerrainBlocks &blocks, const std::vector<Chunk> &chunks) {
		std::map<std::pair<uint32_t, uint32_t>, uint32_t> vertices, indices;
		for (const Chunk &chunk : chunks) {
			const Room block = blocks.SizeOf(chunk.At.Block);
			if (chunk.At.FirstVertex + chunk.Size.Vertices > block.Vertices ||
				chunk.At.FirstIndex + chunk.Size.Indices > block.Indices)
				return false;
			vertices[{chunk.At.Block, chunk.At.FirstVertex}] = chunk.Size.Vertices;
			indices[{chunk.At.Block, chunk.At.FirstIndex}] = chunk.Size.Indices;
		}
		if (vertices.size() != chunks.size() || indices.size() != chunks.size()) return false;
		for (const auto *const runs : {&vertices, &indices})
			for (auto at = runs->begin(); std::next(at) != runs->end(); ++at) {
				const auto next = std::next(at);
				if (at->first.first == next->first.first &&
					at->first.second + at->second > next->first.second)
					return false;
			}
		return true;
	}
}

TEST_CASE("chunks of ground get room, give it back and leave no block behind", "[render][terrain]") {
	TerrainBlocks blocks(LIMITS);
	std::vector<Chunk> chunks;
	uint32_t drawn = 0;
	const auto draw = [&](uint32_t low, uint32_t high) {
		return low + uint32_t(core::Random::Bits(drawn++, 0x7e44a1) % (high - low));
	};
	const auto take = [&] {
		const Room size{draw(100, 1'500), draw(600, 9'000)};
		const std::optional<Place> place = blocks.Take(size);
		if (place) chunks.push_back({size, *place});
		return place.has_value();
	};
	const auto give = [&](size_t index) {
		blocks.Give(chunks[index].At, chunks[index].Size);
		chunks[index] = chunks.back();
		chunks.pop_back();
	};

	// A small ground has a small block.
	REQUIRE(take());
	CHECK(blocks.Size() == LIMITS.Smallest);
	CHECK(blocks.Count() == 1);

	// As ground comes and goes the room stays near what is used.
	size_t refused = 0;
	for (int round = 0; round < 4'000; ++round) {
		if (chunks.size() < 60 || (chunks.size() < 120 && draw(0, 2) == 0))
			refused += take() ? 0 : 1;
		else
			give(draw(0, uint32_t(chunks.size())));
		(void)blocks.CloseEmpty(false);
		if (round % 50 == 0) REQUIRE(Apart(blocks, chunks));
	}
	CHECK(refused == 0);
	uint64_t used = 0;
	for (const Chunk &chunk : chunks)
		used += chunk.Size.Vertices;
	INFO(blocks.Size().Vertices << " vertices of room for " << used);
	CHECK(blocks.Size().Vertices < used * 3 + LIMITS.Largest.Vertices);

	// Filled up it refuses, and holds no more than it may.
	while (take()) {}
	CHECK(blocks.Size().Vertices <= LIMITS.All.Vertices);
	CHECK(blocks.Size().Indices <= LIMITS.All.Indices);
	CHECK(blocks.Count() > 5);
	CHECK(Apart(blocks, chunks));

	// What is far goes. One block is kept for what comes next, and with the last ground it
	// goes too.
	while (!chunks.empty())
		give(chunks.size() - 1);
	const size_t open = blocks.Count();
	CHECK(blocks.CloseEmpty(false).size() == open - 1);
	CHECK(blocks.CloseEmpty(false).empty());
	CHECK(blocks.CloseEmpty(true).size() == 1);
	CHECK(blocks.Size() == Room{});

	// A chunk larger than any block gets one of its own, and the numbers are used again.
	const Room large{30'000, 200'000};
	const std::optional<Place> place = blocks.Take(large);
	REQUIRE(place);
	CHECK(place->Block == 0);
	CHECK(blocks.SizeOf(0) == large);
	CHECK(blocks.Count() == open);
	CHECK_FALSE(blocks.Take({300'000, 1}));
}
