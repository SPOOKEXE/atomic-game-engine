// The log of what goes from shard to shard, and what its messages may hold.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/SparseSet.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/ShardTransfer.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <vector>

TEST_SUITE_ID("engine.world.shardtransfer")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using namespace engine::world;

namespace {
	// A handle of the first generation in a block.
	uint64_t Handle(uint32_t block, uint32_t index) {
		return (uint64_t{1} << 32) | (block * engine::ecs::SparseSet::BLOCK_INDICES + index);
	}
	ShardOffer Offer(uint32_t to, std::vector<uint64_t> handles, size_t bytes = 16) {
		return {"Town", to, std::move(handles), std::vector<std::byte>(bytes, std::byte{5})};
	}
	std::vector<uint64_t> Sequences(const std::vector<ShardTransfer> &transfers) {
		std::vector<uint64_t> all;
		for (const ShardTransfer &transfer : transfers)
			all.push_back(transfer.Sequence);
		return all;
	}
}

TEST_CASE("the log lets each handle go only from the shard that has it", "[world][shards]") {
	ShardTransferLog log;
	log.GrantBlock(1, 0);
	log.GrantBlock(2, 1);
	const uint64_t loaded = Handle(0, 9), made = Handle(1, 3), other = Handle(2, 3);

	CHECK(log.Admit(1, Offer(0, {made})) == ShardVerdict::Refused);
	CHECK(log.Admit(0, Offer(1, {Handle(5, 1)})) == ShardVerdict::Refused);
	CHECK(log.Admit(0, Offer(0, {made})) == ShardVerdict::Refused);
	CHECK(log.Admit(0, Offer(1, {})) == ShardVerdict::Refused);
	CHECK(log.Admit(0, Offer(1, {made, made})) == ShardVerdict::Refused);
	CHECK(log.Admit(0, Offer(1, {made, other})) == ShardVerdict::Refused);
	CHECK(log.Admit(0, Offer(1, {Handle(1, 4) | 0x8000'0000u})) == ShardVerdict::Refused);
	CHECK(log.Sequence() == 0);

	REQUIRE(log.Admit(0, Offer(1, {made, loaded})) == ShardVerdict::Accepted);
	CHECK(log.Admit(0, Offer(1, {made})) == ShardVerdict::Refused);
	CHECK(log.Admit(0, Offer(1, {loaded})) == ShardVerdict::Refused);
	REQUIRE(log.Admit(1, Offer(0, {made})) == ShardVerdict::Accepted);
	REQUIRE(log.Admit(1, Offer(2, {loaded})) == ShardVerdict::Accepted);

	std::vector<ShardTransfer> out;
	CHECK(log.Collect(1, "Town~1", 0, 4096, out));
	CHECK(Sequences(out) == std::vector<uint64_t>{1, 2, 3});
	CHECK(out[0].Arriving);
	CHECK(out[0].Payload.size() == 16);
	CHECK_FALSE(out[1].Arriving);
	CHECK(out[1].Payload.empty());
	out.clear();
	CHECK(log.Collect(0, "Town", 1, 4096, out));
	CHECK(Sequences(out) == std::vector<uint64_t>{2});
	// In parts, and never nothing.
	out.clear();
	CHECK_FALSE(log.Collect(1, "Town~1", 0, 1, out));
	CHECK(Sequences(out) == std::vector<uint64_t>{1});

	// An entry stays until both of its shards keep it.
	log.Prune(std::array<uint64_t, 3>{2, 1, 0});
	CHECK(log.Entries() == 2);
	CHECK(log.Forgotten(1, 0));
	CHECK_FALSE(log.Forgotten(1, 1));
	CHECK_FALSE(log.Forgotten(2, 0));
	const std::vector<ShardTransfer> pieces = log.Rebuild(1, "Town~1");
	REQUIRE(pieces.size() == 1);
	CHECK(pieces[0].Handles == std::vector<uint64_t>{loaded});
	CHECK(pieces[0].Sequence == 1);
	log.Prune(std::array<uint64_t, 3>{3, 3, 3});
	CHECK(log.Entries() == 0);
	CHECK(log.Bytes() == 0);
}

TEST_CASE("what was loaded goes only from the shard that loaded it in a cell", "[world][shards]") {
	ShardTransferLog log;
	const CellUnit mine{-2, 0, 0}, theirs{3, 0, 0};
	const uint64_t west = Handle(0, 7), east = Handle(0, 3), stays = Handle(0, 4), nowhere = Handle(0, 9);
	log.SetLoaded({{west, mine, 0}, {east, theirs, 1}, {stays, theirs, 1}});
	CHECK(log.Admit(0, Offer(1, {east})) == ShardVerdict::Refused);
	CHECK(log.Admit(1, Offer(0, {west})) == ShardVerdict::Refused);
	// What was in no cell is the home shard's.
	CHECK(log.Admit(1, Offer(2, {nowhere})) == ShardVerdict::Refused);
	CHECK(log.Admit(0, Offer(1, {nowhere})) == ShardVerdict::Accepted);
	CHECK(log.Admit(1, Offer(0, {east})) == ShardVerdict::Accepted);
	CHECK(log.Admit(0, Offer(1, {east})) == ShardVerdict::Accepted);
	// A shard that starts from the file has what was in a cell it was given.
	CHECK(log.Admit(2, Offer(0, {stays})) == ShardVerdict::Refused);
	REQUIRE(log.AdmitCell(1, 2, theirs, 1, 2, {}, std::vector<std::byte>(8)) == ShardVerdict::Accepted);
	CHECK(log.Admit(2, Offer(0, {stays})) == ShardVerdict::Accepted);
}

TEST_CASE("a full log makes the next set wait", "[world][shards]") {
	ShardTransferLog log(1'000, 4);
	log.GrantBlock(1, 0);
	REQUIRE(log.Admit(0, Offer(1, {Handle(1, 1)}, 500)) == ShardVerdict::Accepted);
	CHECK(log.Admit(0, Offer(1, {Handle(1, 2)}, 500)) == ShardVerdict::Full);
	log.Prune(std::array<uint64_t, 2>{1, 1});
	CHECK(log.Admit(0, Offer(1, {Handle(1, 2)}, 500)) == ShardVerdict::Accepted);
	log.Prune(std::array<uint64_t, 2>{2, 2});
	CHECK(log.Admit(0, Offer(1, {Handle(1, 3), Handle(1, 4), Handle(1, 5)})) == ShardVerdict::Full);
}

TEST_CASE("transfer messages that nobody writes are refused", "[world][shards]") {
	const std::vector<ShardOffer> offers{Offer(1, {Handle(1, 1), Handle(1, 2)}, 40)};
	const std::vector<ShardTransfer> transfers{
		{"Town", 4, true, {Handle(1, 1)}, std::vector<std::byte>(24)},
		{"Town~1", 4, false, {Handle(1, 1)}, {}}
	};
	ByteWriter sent, told;
	REQUIRE(WriteShardOffers(sent, offers));
	REQUIRE(WriteShardTransfers(told, transfers));
	std::vector<ShardOffer> offersBack;
	std::vector<ShardTransfer> transfersBack;
	ByteReader offerReader(sent.Bytes()), transferReader(told.Bytes());
	REQUIRE(ReadShardOffers(offerReader, offersBack));
	REQUIRE(ReadShardTransfers(transferReader, transfersBack));
	CHECK(offersBack == offers);
	CHECK(transfersBack == transfers);

	for (size_t size = 0; size < sent.Size(); size++) {
		ByteReader cut(sent.Bytes().first(size));
		CHECK_FALSE(ReadShardOffers(cut, offersBack));
	}
	for (size_t size = 0; size < told.Size(); size++) {
		ByteReader cut(told.Bytes().first(size));
		CHECK_FALSE(ReadShardTransfers(cut, transfersBack));
	}
	CHECK(offersBack == offers);

	// A length the message does not have, and a count that could fill the memory.
	for (const size_t at : {size_t{0}, size_t{4}}) {
		std::vector<std::byte> bytes(sent.Bytes().begin(), sent.Bytes().end());
		std::fill_n(bytes.begin() + static_cast<std::ptrdiff_t>(at), 4, std::byte{0xFF});
		ByteReader broken(bytes);
		CHECK_FALSE(ReadShardOffers(broken, offersBack));
	}
	ByteWriter large;
	CHECK_FALSE(WriteShardOffers(large, std::vector<ShardOffer>(3, Offer(1, {Handle(1, 1)}, 512 * 1024))));
	// Something arrives with its bytes, and leaves without any.
	ByteWriter empty;
	REQUIRE(WriteShardTransfers(empty, std::vector<ShardTransfer>{{"Town", 1, true, {Handle(1, 1)}, {}}}));
	ByteReader emptyReader(empty.Bytes());
	CHECK_FALSE(ReadShardTransfers(emptyReader, transfersBack));
}
