// One world run by several stores, each minting handles from a block of its own.

#include <engine/core/Bytes.hpp>
#include <engine/core/Random.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/SparseSet.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <set>
#include <vector>

TEST_SUITE_ID("engine.ecs.handleblocks")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::Random;
using engine::ecs::ApplyMode;
using engine::ecs::Classes;
using engine::ecs::Components;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::SparseSet;
using engine::ecs::Store;

namespace handle_block_test {
	struct Spot {
		float X = 0.0f;
		// Explicit padding, so a snapshot carries no unwritten bytes.
		uint32_t Reserved = 0;
		Entity Next;
	};
}

namespace {
	using handle_block_test::Spot;

	std::vector<std::byte> Saved(const Store &store) {
		ByteWriter writer;
		REQUIRE(store.Save(writer));
		return {writer.Bytes().begin(), writer.Bytes().end()};
	}

	std::vector<Entity> All(Store &store) {
		std::vector<Entity> found;
		store.EachEntity([&](Entity entity) { found.push_back(entity); });
		return found;
	}

	Entity Make(Store &store, float x, Entity next = NULL_ENTITY) {
		const Entity entity = store.Create();
		store.Set(entity, Spot{x, 0, next});
		return entity;
	}
}

TEST_CASE("stores that split one world never mint the same handle", "[ecs]") {
	Components::Register<Spot>("handleblocks.Spot");
	Store first("first");
	Store second("second");
	std::vector<Entity> authored;
	for (int index = 0; index < 600; index++) {
		authored.push_back(Make(first, static_cast<float>(index)));
		REQUIRE(Make(second, static_cast<float>(index)) == authored.back());
	}
	REQUIRE_FALSE(first.SplitHandles(SparseSet::BLOCKS));
	REQUIRE_FALSE(first.HandlesSplit());
	REQUIRE(first.SplitHandles(1));
	REQUIRE(second.SplitHandles(64));

	// Destroying what both loaded must not give its index to either of them.
	first.Destroy(authored[10]);
	std::set<uint64_t> minted;
	std::vector<Entity> live[2];
	Store *stores[2] = {&first, &second};
	for (uint32_t step = 0; step < 6'000; step++) {
		const uint32_t which = Random::Bits(step, 1) % 2;
		std::vector<Entity> &mine = live[which];
		if (!mine.empty() && Random::Bits(step, 2) % 3 == 0) {
			stores[which]->Destroy(mine.back());
			mine.pop_back();
			continue;
		}
		const Entity made = Make(*stores[which], 1.0f, authored[20]);
		REQUIRE(Store::HandleBlockOf(made) == (which == 0 ? 1u : 64u));
		REQUIRE(minted.insert(made.Id).second);
		mine.push_back(made);
	}
	CHECK(All(first).size() == 599 + live[0].size());
	CHECK(All(second).size() == 600 + live[1].size());

	// One store can hold what another minted, beside its own.
	const Entity visitor = live[0].back();
	REQUIRE(second.CreateAt(visitor));
	second.Set(visitor, *first.Get<Spot>(visitor));
	CHECK(second.Alive(second.Get<Spot>(visitor)->Next));
	CHECK_FALSE(second.CreateAt(visitor));
	REQUIRE(Store::HandleBlockOf(Make(second, 0.0f)) == 64);
	second.Destroy(visitor);
	CHECK_FALSE(second.Alive(visitor));
	REQUIRE(second.CreateAt(visitor));
	CHECK(second.Alive(visitor));
}

TEST_CASE("a split store comes back from a snapshot and goes on minting the same handles", "[ecs]") {
	Components::Register<Spot>("handleblocks.Spot");
	const auto kind = Classes::Register("handleblocks.Node", {});
	Store source("source");
	const Entity root = source.CreateInstance(kind, "root");
	for (int index = 0; index < 5'000; index++)
		(void)Make(source, static_cast<float>(index), root);
	const std::vector<std::byte> plain = Saved(source);
	REQUIRE(source.SplitHandles(3));

	std::vector<Entity> minted;
	for (int index = 0; index < 5'000; index++)
		minted.push_back(Make(source, static_cast<float>(index), root));
	for (size_t index = 0; index < minted.size(); index += 7)
		source.Destroy(minted[index]);
	const Entity child = source.CreateInstance(kind, "child");
	REQUIRE(source.SetParent(child, root));
	REQUIRE(source.CreateAt(Entity{(uint64_t{9} << 32) | (9 * SparseSet::BLOCK_INDICES + 700)}));
	(void)source.CreatePredicted();

	// Once into a store that knows nothing, and once over one split elsewhere.
	const std::vector<std::byte> saved = Saved(source);
	Store fresh("fresh");
	Store other("other");
	REQUIRE(other.SplitHandles(40));
	(void)Make(other, 1.0f);
	for (Store *restored : {&fresh, &other}) {
		ByteReader reader(saved);
		REQUIRE(restored->Load(reader));
		CHECK(restored->HandleBlock() == 3);
		CHECK(All(*restored) == All(source));
	}
	const bool unchanged = Saved(fresh) == saved;
	CHECK(unchanged);
	for (int index = 0; index < 1'000; index++)
		REQUIRE(fresh.Create() == source.Create());

	// The same rows, all from one range, take as many bytes.
	Store whole("source");
	const auto same = [](Store &store, int from, int to) {
		for (int index = from; index < to; index++)
			(void)Make(store, static_cast<float>(index));
	};
	Store halves("source");
	same(whole, 0, 4'000);
	same(halves, 0, 2'000);
	REQUIRE(halves.SplitHandles(1));
	same(halves, 2'000, 4'000);
	CHECK(Saved(halves).size() <= Saved(whole).size() + 64);

	// A replica takes the split with the world, and mints nothing from it.
	Store replica("replica");
	replica.SetAdoptOnly(true);
	ByteReader joining(saved);
	REQUIRE(replica.Apply(joining, ApplyMode::Authoritative));
	CHECK(replica.HandlesSplit());
	CHECK(replica.HandleBlock() == 0);
	CHECK(replica.Alive(minted[1]));
	size_t children = 0;
	replica.EachChild(root, [&](Entity found) { children += found == child ? 1 : 0; });
	CHECK(children == 1);

	// A world that was never split is written as it always was, and still loads.
	CHECK(plain[8] == std::byte{11});
	CHECK(saved[8] == std::byte{12});
	ByteReader old(plain);
	REQUIRE(fresh.Load(old));
	CHECK(All(fresh).size() == 5'001);
	for (size_t cut = 9; cut < saved.size(); cut += 997) {
		ByteReader truncated{std::span(saved).first(cut)};
		CHECK_FALSE(other.Load(truncated));
	}
}

TEST_CASE("a peer may name the last handle of a block and not of every block", "[ecs][hostile]") {
	const auto handle = [](uint32_t index) { return Entity{(uint64_t{1} << 32) | index}; };
	const auto first = [&](uint32_t block) { return handle(block * SparseSet::BLOCK_INDICES); };
	const auto last = [&](uint32_t block) { return handle((block + 1) * SparseSet::BLOCK_INDICES - 1); };
	const auto takes = [](const Store &store, const std::vector<Entity> &entities) {
		return store.CanCreateAt(entities);
	};

	// Asking allocates no page, so every end can be tried.
	Store whole("whole");
	CHECK(takes(whole, {last(0)}));
	CHECK_FALSE(takes(whole, {first(1)}));
	CHECK_FALSE(takes(whole, {last(SparseSet::BLOCKS - 1)}));

	Store split("split");
	REQUIRE(split.SplitHandles(0));
	std::vector<Entity> firsts;
	std::vector<Entity> lasts;
	for (uint32_t block = 0; block < SparseSet::BLOCKS; block++) {
		CHECK(takes(split, {last(block)}));
		firsts.push_back(first(block));
		lasts.push_back(last(block));
	}
	CHECK(takes(split, firsts));
	CHECK_FALSE(takes(split, lasts));
	CHECK_FALSE(takes(split, {handle(SparseSet::PREDICTED_BASE)}));

	// Two shards at the end of their blocks, beside one handle of every shard.
	firsts.push_back(last(5));
	firsts.push_back(last(SparseSet::BLOCKS - 1));
	CHECK(takes(split, firsts));
	firsts.push_back(last(6));
	firsts.push_back(last(7));
	CHECK_FALSE(takes(split, firsts));

	// What is held already counts, so the ends cannot come one at a time.
	split.CreateAt(first(3));
	CHECK(takes(split, {last(4), last(5)}));
	CHECK_FALSE(takes(split, {last(4), last(5), last(6)}));
}
