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
		// A reader that looks less often still hears of everything.
		if (round % 37 == 0) {
			CHECK(late.Update(store) == (round != 0));
			REQUIRE(late.Held == cache.Held);
		}
	}

	// A write to a row that stays where it is says nothing.
	REQUIRE(cache.Update(store));
	const Entity writer = store.CreateInstance(tree.Part, "writer");
	store.Set<Motion>(writer, Motion{});
	REQUIRE(cache.Update(store));
	store.Set<Motion>(writer, Motion{2.0f});
	REQUIRE(cache.Update(store));
	CHECK(cache.Changed.empty());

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
	store.DestroyInstance(writer);
	ByteReader reader(saved.Bytes());
	REQUIRE(store.Load(reader));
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

	Store authority("authority");
	const Entity real = authority.Create();
	REQUIRE(replica.Promote(guess, real));
	REQUIRE(cache.Update(replica));
	CHECK(cache.Held == std::set<uint64_t>{real.Id});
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
