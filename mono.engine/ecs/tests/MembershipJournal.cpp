// A cache kept up from the membership journal holds what a walk of the world
// would find, through every way a row can come, change and go.

#include "ClassTree.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/MembershipJournal.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <random>
#include <set>
#include <vector>

TEST_SUITE_ID("engine.ecs.membership-journal")
TEST_DEPENDS("engine.ecs.instance")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::Name;
using engine::ecs::ComponentId;
using engine::ecs::Components;
using engine::ecs::Entity;
using engine::ecs::MembershipJournal;
using engine::ecs::MembershipStamp;
using engine::ecs::RowStamp;
using engine::ecs::Store;
using engine::ecs::TakeMembership;

using namespace ecs_test;

namespace {
	struct Still {};

	// The entities with a `Motion` and no `Still`, kept from the journal alone.
	struct Cache {
		Name Reader;
		std::set<uint64_t> Held;
		std::vector<Entity> Changed;

		bool Update(Store &store) {
			const ComponentId subjects[]{Components::Of<Motion>(), Components::Of<Still>()};
			const bool complete = TakeMembership(store, Reader, subjects, Changed);
			if (!complete) Held = Walk(store);
			for (const Entity entity : Changed) {
				if (store.Has<Motion>(entity) && !store.Has<Still>(entity))
					Held.insert(entity.Id);
				else
					Held.erase(entity.Id);
			}
			return complete;
		}

		static std::set<uint64_t> Walk(Store &store) {
			std::set<uint64_t> found;
			store.Each<const Motion>([&](Entity entity, const Motion &) {
				if (!store.Has<Still>(entity)) found.insert(entity.Id);
			});
			return found;
		}
	};

	std::set<uint64_t> Carriers(Store &store) {
		std::set<uint64_t> found;
		store.Each<const Motion>([&](Entity entity, const Motion &) { found.insert(entity.Id); });
		return found;
	}

	void Ready() {
		(void)ClassTree();
		Components::Register<Motion>("test.Motion");
		Components::Register<Still>("test.JournalStill");
	}
}

TEST_CASE("a cache fed by the membership journal agrees with a walk of the world", "[ecs][journal]") {
	Ready();
	Store store("journal");
	const auto &tree = ClassTree();
	Cache cache{Name("first"), {}, {}};
	Cache late{Name("second"), {}, {}};

	std::mt19937 random(41);
	const auto pick = [&](size_t count) { return static_cast<size_t>(random() % count); };
	std::vector<Entity> live;
	for (int at = 0; at < 64; at++) {
		live.push_back(store.CreateInstance(tree.Part, "part"));
		store.Set<Motion>(live.back(), Motion{});
	}
	CHECK_FALSE(cache.Update(store));
	CHECK(cache.Held.size() == 64);
	const ComponentId motion[]{Components::Of<Motion>()};
	RowStamp stamp = MembershipStamp(store, motion);
	std::set<uint64_t> carriers = Carriers(store);
	int stayed = 0;

	for (int round = 0; round < 400; round++) {
		for (size_t times = pick(6); times > 0; times--) {
			const size_t at = live.empty() ? 0 : pick(live.size());
			switch (pick(live.empty() ? 1 : 7)) {
			case 0: {
				live.push_back(store.CreateInstance(tree.Part, "part"));
				if (pick(2) == 0) store.Set<Motion>(live.back(), Motion{});
				break;
			}
			case 1:
				store.DestroyInstance(live[at]);
				live.erase(live.begin() + static_cast<long>(at));
				break;
			case 2:
				store.Set<Motion>(live[at], Motion{1.0f});
				break;
			case 3:
				store.Remove<Motion>(live[at]);
				break;
			case 4:
				store.TagEach<Still>(live);
				break;
			case 5:
				store.UntagEach<Still>(std::span(live).first(at));
				break;
			default:
				// Changes made inside a walk land when it ends.
				store.Each<const Motion>([&](Entity entity, const Motion &) {
					if (entity.Id % 3 == 0) store.Remove<Motion>(entity);
				});
			}
		}
		REQUIRE(cache.Update(store));
		REQUIRE(cache.Held == Cache::Walk(store));
		// A stamp that stayed says the same rows carry the component still.
		const RowStamp now = MembershipStamp(store, motion);
		const std::set<uint64_t> carrying = Carriers(store);
		if (now == stamp) {
			REQUIRE(carrying == carriers);
			stayed++;
		}
		stamp = now;
		carriers = carrying;
		// A reader that looks less often still hears of everything.
		if (round % 37 == 0) {
			CHECK(late.Update(store) == (round != 0));
			REQUIRE(late.Held == cache.Held);
		}
	}

	CHECK(stayed > 40);

	// A write to a row that stays where it is says nothing.
	REQUIRE(cache.Update(store));
	const Entity writer = store.CreateInstance(tree.Part, "writer");
	store.Set<Motion>(writer, Motion{});
	REQUIRE(cache.Update(store));
	store.Set<Motion>(writer, Motion{2.0f});
	REQUIRE(cache.Update(store));
	CHECK(cache.Changed.empty());

	// Nor to a stamp, and neither does a component it was not asked about, one
	// row at a time or a whole table. The one it was asked about does.
	stamp = MembershipStamp(store, motion);
	CHECK(stamp != RowStamp{});
	store.Set<Motion>(writer, Motion{3.0f});
	store.Set(writer, Still{});
	store.TagEach<Still>(live);
	store.UntagEach<Still>(live);
	store.Remove<Still>(writer);
	CHECK(MembershipStamp(store, motion) == stamp);
	store.Remove<Motion>(writer);
	CHECK(MembershipStamp(store, motion) != stamp);
	store.Set<Motion>(writer, Motion{});
	REQUIRE(cache.Update(store));

	// Out of the world and back under the same handle.
	ByteWriter shelf;
	REQUIRE(store.Shelve(std::span(&writer, 1), shelf));
	REQUIRE(cache.Update(store));
	CHECK(cache.Held == Cache::Walk(store));
	ByteReader back(shelf.Bytes());
	std::vector<Entity> roots;
	REQUIRE(store.Unshelve(back, roots));
	REQUIRE(cache.Update(store));
	CHECK(cache.Held.contains(writer.Id));

	// A loaded world has no reader, so the next take asks for a walk.
	ByteWriter saved;
	REQUIRE(store.Save(saved));
	// Nor does a reader change what is saved.
	store.RemoveResource<MembershipJournal>();
	ByteWriter unread;
	REQUIRE(store.Save(unread));
	CHECK(std::ranges::equal(saved.Bytes(), unread.Bytes()));
	CHECK_FALSE(cache.Update(store));
	stamp = MembershipStamp(store, motion);
	store.DestroyInstance(writer);
	ByteReader reader(saved.Bytes());
	REQUIRE(store.Load(reader));
	CHECK(MembershipStamp(store, motion) != stamp);
	CHECK_FALSE(cache.Update(store));
	CHECK(cache.Held.contains(writer.Id));
	CHECK(cache.Update(store));

	// So does one that fell too far behind, and it recovers.
	for (size_t at = 0; at <= MembershipJournal::CAPACITY / 2; at++) {
		store.Remove<Motion>(writer);
		store.Set<Motion>(writer, Motion{});
	}
	CHECK_FALSE(cache.Update(store));
	CHECK(cache.Held == Cache::Walk(store));
	CHECK(cache.Update(store));
}

TEST_CASE("a promoted row is listed under both of its handles", "[ecs][journal]") {
	Ready();
	Store replica("replica");
	replica.SetAdoptOnly(true);
	const Entity guess = replica.CreatePredicted("guess");
	replica.Set<Motion>(guess, Motion{});
	Cache cache{Name("first"), {}, {}};
	CHECK_FALSE(cache.Update(replica));
	const ComponentId motion[]{Components::Of<Motion>()};
	const RowStamp guessed = MembershipStamp(replica, motion);

	Store authority("authority");
	const Entity real = authority.Create();
	REQUIRE(replica.Promote(guess, real));
	REQUIRE(cache.Update(replica));
	CHECK(cache.Held == std::set<uint64_t>{real.Id});
	CHECK(MembershipStamp(replica, motion) != guessed);
}

TEST_CASE("a promoted row's writes are listed under the handle it has now", "[ecs][journal]") {
	Ready();
	Store replica("replica");
	replica.SetAdoptOnly(true);
	replica.Observe<Motion>();
	const Entity guess = replica.CreatePredicted(), other = replica.CreatePredicted();
	replica.Set<Motion>(guess, Motion{});
	replica.Set<Motion>(other, Motion{});
	replica.ClearChanges();
	replica.Set<Motion>(guess, Motion{});

	Store authority("authority");
	const Entity real = authority.Create(), quiet = authority.Create();
	REQUIRE(replica.Promote(guess, real));
	REQUIRE(replica.Promote(other, quiet));
	const auto visited = [&] {
		std::vector<Entity> seen;
		replica.EachChanged<Motion>([&](Entity entity, Motion &) { seen.push_back(entity); });
		return seen;
	};
	// Once, however often it is written, and not the row nobody wrote.
	CHECK(visited() == std::vector<Entity>{real});
	replica.Set<Motion>(real, Motion{});
	CHECK(visited() == std::vector<Entity>{real});
	replica.ClearChanges();
	CHECK(visited().empty());
	replica.Set<Motion>(quiet, Motion{});
	CHECK(visited() == std::vector<Entity>{quiet});
}

TEST_CASE("a write is listed once it is cleared, for the reader that asked", "[ecs][journal]") {
	Ready();
	Store store("journal.written");
	store.Observe<Motion>();
	const ComponentId motion[]{Components::Of<Motion>()};
	const ComponentId still = Components::Of<Still>();
	std::vector<Entity> changed, plain;
	const Entity moved = store.Create(), held = store.Create(), gone = store.Create();
	for (const Entity entity : {moved, held, gone})
		store.Set(entity, Motion{});
	store.Set(held, Still{});
	CHECK_FALSE(TakeMembership(store, Name("writes"), motion, changed, motion, still));
	CHECK_FALSE(TakeMembership(store, Name("plain"), motion, plain));
	store.ClearChanges();
	(void)TakeMembership(store, Name("writes"), motion, changed, motion, still);

	for (const Entity entity : {moved, held, gone})
		store.Set(entity, Motion{});
	// Still in the change marks, so it is not for the journal to tell.
	REQUIRE(TakeMembership(store, Name("writes"), motion, changed, motion, still));
	CHECK(changed.empty());
	store.Remove<Motion>(gone);
	store.Destroy(gone);
	store.ClearChanges();
	REQUIRE(TakeMembership(store, Name("writes"), motion, changed, motion, still));
	CHECK(std::count(changed.begin(), changed.end(), moved) == 1);
	CHECK(std::count(changed.begin(), changed.end(), held) == 0);
	REQUIRE(TakeMembership(store, Name("plain"), motion, plain));
	CHECK(std::count(plain.begin(), plain.end(), moved) == 0);
	store.ClearChanges();
	REQUIRE(TakeMembership(store, Name("writes"), motion, changed, motion, still));
	CHECK(changed.empty());
}

TEST_CASE("many cleared writes come in the order they were made, dead rows left out", "[ecs][journal]") {
	Ready();
	Store store("journal.many");
	store.Observe<Motion>();
	const ComponentId motion[]{Components::Of<Motion>()};
	const ComponentId still = Components::Of<Still>();
	constexpr size_t MANY = 20'000;
	std::vector<Entity> rows(MANY);
	for (size_t at = 0; at < MANY; at++) {
		rows[at] = store.Create();
		store.Set(rows[at], Motion{});
		if (at % 3 == 0) store.Set(rows[at], Still{});
	}
	std::vector<Entity> all, loose;
	(void)TakeMembership(store, Name("all"), {}, all, motion);
	(void)TakeMembership(store, Name("loose"), {}, loose, motion, still);
	store.ClearChanges();
	(void)TakeMembership(store, Name("all"), {}, all, motion);
	(void)TakeMembership(store, Name("loose"), {}, loose, motion, still);

	std::vector<Entity> written = rows, wantedAll, wantedLoose;
	std::shuffle(written.begin(), written.end(), std::mt19937(7));
	for (const Entity entity : written)
		store.Set(entity, Motion{});
	for (size_t at = 0; at < MANY; at += 7)
		store.Destroy(rows[at]);
	for (const Entity entity : written) {
		if (!store.Alive(entity)) continue;
		wantedAll.push_back(entity);
		if (!store.Has<Still>(entity)) wantedLoose.push_back(entity);
	}
	store.ClearChanges();
	REQUIRE(TakeMembership(store, Name("all"), {}, all, motion));
	REQUIRE(TakeMembership(store, Name("loose"), {}, loose, motion, still));
	CHECK(all == wantedAll);
	CHECK(loose == wantedLoose);
}
