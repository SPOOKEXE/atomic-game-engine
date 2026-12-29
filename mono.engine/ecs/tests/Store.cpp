#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <optional>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.ecs.store")
TEST_TIER("fast")

using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;

namespace store_test {
	struct Position {
		float X = 0.0f;
		float Y = 0.0f;
	};

	struct Velocity {
		float X = 0.0f;
		float Y = 0.0f;
	};

	struct Tag {
		int Value = 0;
	};

	struct Flag {};
}

using namespace store_test;

TEST_CASE("store renaming retains earlier name views and storage identity", "[ecs][store]") {
	Store store("first name");
	const auto first = store.Name();
	const uint64_t identity = store.Identity();
	const Entity entity = store.Create();
	store.Rename(std::string(256, 'x'));
	const auto second = store.Name();
	store.Rename("third name");
	CHECK(first == "first name");
	CHECK(second == std::string(256, 'x'));
	CHECK(store.Name() == "third name");
	CHECK(store.Identity() == identity);
	CHECK(store.Alive(entity));
	store.Rename(first);
	CHECK(store.Name() == "first name");
	store.Clear();
	CHECK(first == "first name");
	CHECK(second == std::string(256, 'x'));
}

TEST_CASE("store incarnation separates lifetime and snapshot identities", "[ecs][source-identity]") {
	Store first("identity");
	Store second("identity");
	REQUIRE(first.Identity() != 0);
	REQUIRE(first.Identity() != second.Identity());
	engine::core::ByteWriter firstImage;
	engine::core::ByteWriter secondImage;
	REQUIRE(first.Save(firstImage));
	REQUIRE(second.Save(secondImage));
	CHECK(std::ranges::equal(firstImage.Bytes(), secondImage.Bytes()));

	std::optional<Store> reused(std::in_place, "identity");
	const uint64_t original = reused->Identity();
	const Store *address = &*reused;
	reused.reset();
	reused.emplace("identity");
	CHECK(&*reused == address);
	CHECK(reused->Identity() != original);
	const uint64_t beforeWrite = reused->Identity();
	const Entity entity = reused->Create();
	reused->Set<Tag>(entity, Tag{3});
	CHECK(reused->Identity() == beforeWrite);
	reused->Clear();
	CHECK(reused->Identity() != beforeWrite);

	for (const int operation : {0, 1, 2}) {
		INFO("snapshot operation=" << operation);
		const uint64_t before = second.Identity();
		engine::core::ByteReader reader(firstImage.Bytes());
		REQUIRE(
			(operation == 0	  ? second.Load(reader)
			 : operation == 1 ? second.LoadContents(reader)
							  : second.Apply(reader, engine::ecs::ApplyMode::Authoritative))
		);
		CHECK(second.Identity() != before);
		CHECK(second.Identity() != first.Identity());
	}
	for (const int operation : {0, 1, 2}) {
		INFO("failed snapshot operation=" << operation);
		const Entity live = second.Create();
		const uint64_t before = second.Identity();
		engine::core::ByteReader reader(std::span<const std::byte>{});
		CHECK_FALSE(
			(operation == 0	  ? second.Load(reader)
			 : operation == 1 ? second.LoadContents(reader)
							  : second.Apply(reader, engine::ecs::ApplyMode::Authoritative))
		);
		CHECK((second.Identity() == before) == (operation == 2));
		CHECK(second.Alive(live) == (operation == 2));
	}

	// An overlay is a run of ordinary writes, and what others keep of the store stays good.
	const uint64_t before = second.Identity();
	const Entity own = second.Create();
	engine::core::ByteReader reader(firstImage.Bytes());
	REQUIRE(second.Apply(reader, engine::ecs::ApplyMode::Overlay));
	CHECK(second.Identity() == before);
	CHECK(second.Alive(own));
}

TEST_CASE("an entity lives until destroyed and carries components until removed", "[ecs]") {
	Store store("test");

	REQUIRE_FALSE(store.Alive(NULL_ENTITY));
	REQUIRE_FALSE(static_cast<bool>(NULL_ENTITY));

	const Entity entity = store.Create("camera");
	REQUIRE(store.Alive(entity));
	REQUIRE(entity);
	REQUIRE(store.NameOf(entity) == "camera");
	REQUIRE(store.Find("camera") == entity);

	// An absent component reads as null rather than a default.
	REQUIRE_FALSE(store.Has<Position>(entity));
	REQUIRE(store.Get<Position>(entity) == nullptr);

	store.Set<Position>(entity, Position{3.0f, 4.0f});
	store.Set<Tag>(entity, Tag{7});
	REQUIRE(store.Has<Position>(entity));
	REQUIRE(store.Get<Position>(entity)->X == 3.0f);
	REQUIRE(store.Get<Position>(entity)->Y == 4.0f);

	store.GetMutable<Position>(entity)->X = 9.0f;
	REQUIRE(store.Get<Position>(entity)->X == 9.0f);

	store.Remove<Position>(entity);
	REQUIRE_FALSE(store.Has<Position>(entity));
	REQUIRE(store.Get<Tag>(entity)->Value == 7);
	REQUIRE(store.Alive(entity));

	store.Destroy(entity);
	REQUIRE_FALSE(store.Alive(entity));
}

TEST_CASE("Each and CountMatching see only entities carrying every component named", "[ecs]") {
	Store store("test");

	const Entity velocityOnly = store.Create();
	store.Set<Velocity>(velocityOnly, Velocity{9.0f, 9.0f});

	for (int index = 0; index < 100; index++) {
		const Entity entity = store.Create();
		store.Set<Position>(entity, Position{0.0f, 0.0f});
		if (index < 30) {
			store.Set<Velocity>(entity, Velocity{1.0f, 0.0f});
		}
	}

	REQUIRE(store.CountMatching<Position>() == 100);
	REQUIRE(store.CountMatching<Position, Velocity>() == 30);

	size_t visited = 0;
	constexpr float STEP = 0.5f;
	store.Each<Position, Velocity>([&](Entity entity, Position &position, Velocity &velocity) {
		REQUIRE(entity != velocityOnly);
		position.X += velocity.X * STEP;
		visited++;
	});
	REQUIRE(visited == 30);

	// The references are the store's rows, so the write landed.
	size_t moved = 0;
	store.Each<Position>([&](Entity, Position &position) {
		if (position.X == STEP) {
			moved++;
		}
	});
	REQUIRE(moved == 30);
}

TEST_CASE("EachBatch hands out contiguous live runs covering each matching row once", "[ecs]") {
	Store store("test");

	// Not one call with a zero row count. A body handed a count is entitled to
	// assume there is something at the pointer it came with.
	size_t calls = 0;
	store.EachBatch<Position>([&](size_t, Position *) { calls++; });
	REQUIRE(calls == 0);

	// Two archetypes: Tag alone, and Tag with Position. A batch is a run of
	// rows in one table, so this cannot be delivered as a single call - and a
	// caller must not assume it was.
	constexpr int COUNT = 500;
	for (int index = 0; index < COUNT; index++) {
		const Entity entity = store.Create();
		store.Set<Tag>(entity, Tag{index});
		if (index % 2 == 0) {
			store.Set<Position>(entity, Position{});
		}
	}

	// Batches may divide any way the storage likes. What must hold is that
	// their concatenation is the whole set, with nothing seen twice - which is
	// the only promise a caller writing into a packed array can rely on. And
	// contiguity is the whole reason this exists: the body is meant to be a
	// loop over an array, not a walk of something that only looks like one.
	std::vector<int> found;
	size_t batches = 0;
	store.EachBatch<Tag>([&](size_t rows, Tag *tags) {
		REQUIRE(rows > 0);
		batches++;
		for (size_t row = 0; row < rows; row++) {
			found.push_back(tags[row].Value);
			if (row > 0) {
				REQUIRE(&tags[row] == &tags[row - 1] + 1);
			}
		}
	});
	REQUIRE(batches > 1);
	std::sort(found.begin(), found.end());
	REQUIRE(found.size() == COUNT);
	REQUIRE(std::adjacent_find(found.begin(), found.end()) == found.end());
	REQUIRE(found.front() == 0);
	REQUIRE(found.back() == COUNT - 1);

	// The batched form is an iteration strategy, not a different query, and
	// its pointers are into the live tables, so a write through one is a write
	// to the store.
	size_t seen = 0;
	store.EachBatch<Tag, Position>([&](size_t rows, Tag *tags, Position *positions) {
		for (size_t row = 0; row < rows; row++) {
			positions[row].X = static_cast<float>(tags[row].Value);
		}
		seen += rows;
	});
	REQUIRE(seen == store.CountMatching<Tag, Position>());
	REQUIRE(seen == COUNT / 2);
	store.Each<Tag, Position>([&](Entity, Tag &tag, Position &position) {
		REQUIRE(position.X == static_cast<float>(tag.Value));
	});
}

TEST_CASE("destroying during iteration is deferred, not a crash", "[ecs]") {
	Store store("test");

	std::vector<Entity> created;
	for (int index = 0; index < 50; index++) {
		const Entity entity = store.Create();
		store.Set<Tag>(entity, Tag{index});
		created.push_back(entity);
	}

	// A structural change from inside a loop is the standard way to corrupt an
	// archetype store. It has to be deferred to the end of the iteration.
	store.Each<Tag>([&](Entity entity, Tag &tag) {
		if (tag.Value % 2 == 0) {
			store.Destroy(entity);
		}
	});

	size_t alive = 0;
	for (const Entity entity : created) {
		if (store.Alive(entity)) {
			alive++;
		}
	}

	REQUIRE(alive == 25);
}

TEST_CASE("a store rebound to another thread accepts that thread", "[ecs]") {
	Store store("test");

	// Constructing on the loader thread and ticking on a worker is the
	// ordinary case for a world, not a violation.
	bool succeeded = false;
	std::thread worker([&] {
		store.BindToCallingThread();
		const Entity entity = store.Create();
		store.Set<Tag>(entity, Tag{1});
		succeeded = store.Has<Tag>(entity);
	});
	worker.join();

	REQUIRE(succeeded);
	REQUIRE_FALSE(store.IsOnOwningThread());
}

TEST_CASE("a store survives being rebound every tick", "[ecs]") {
	Store store("test");

	// What a world does once it is a range in a job batch: a different worker
	// picks it up each tick, so the handoff is the common path rather than a
	// setup step. Each thread must see its own bind, and the entity count must
	// be exactly the number of ticks - a lost handoff shows up as an abort, a
	// torn read as a miscount.
	constexpr int TICKS = 64;

	for (int tick = 0; tick < TICKS; tick++) {
		bool ownedHere = false;
		std::thread worker([&] {
			store.BindToCallingThread();
			ownedHere = store.IsOnOwningThread();
			store.Set<Tag>(store.Create(), Tag{tick});
		});
		worker.join();

		REQUIRE(ownedHere);
		REQUIRE_FALSE(store.IsOnOwningThread());
	}

	store.BindToCallingThread();
	REQUIRE(store.CountMatching<Tag>() == TICKS);
}

TEST_CASE("every live entity can be walked in index order, components or not", "[ecs]") {
	// The primitive an interest filter wants. A query cannot express "every
	// entity" - a query is defined by the components it names - and an entity
	// carrying none is in no table and is still an entity.
	Store store("walk");

	const Entity bare = store.Create();
	const Entity carrying = store.Create();
	store.Set<Position>(carrying, Position{1.0f, 2.0f});
	const Entity gone = store.Create();
	for (int index = 0; index < 64; index++) {
		store.Create();
	}

	// Creating inside a walk is deferred: the body's own creations are not
	// visited. No index is free here, so every creation lands past the walk.
	size_t visited = 0;
	store.EachEntity([&](Entity) {
		visited++;
		store.Create();
	});
	REQUIRE(visited == 67);

	// Index-ordered, so two runs of the same world visit the same entities in
	// the same sequence and anything built on this can be compared between
	// runs.
	store.Destroy(gone);
	std::vector<uint64_t> found;
	store.EachEntity([&found](Entity entity) { found.push_back(entity.Id); });

	REQUIRE(found.size() == 133);
	REQUIRE(std::is_sorted(found.begin(), found.end()));
	REQUIRE(std::find(found.begin(), found.end(), bare.Id) != found.end());
	REQUIRE(std::find(found.begin(), found.end(), carrying.Id) != found.end());
	REQUIRE(std::find(found.begin(), found.end(), gone.Id) == found.end());
}

TEST_CASE("source mutation evidence covers writes and membership without observation", "[ecs][store]") {
	Store store("evidence");
	const auto id = engine::ecs::Components::Of<Position>();
	const Entity entity = store.Create();
	CHECK(store.ComponentMutationVersion(id) == 0);
	store.Set(entity, Position{1, 2});
	const uint64_t inserted = store.ComponentMutationVersion(id);
	REQUIRE(inserted != 0);
	CHECK_FALSE(store.ComponentMutationEscaped(id));
	store.Set(entity, Position{3, 4});
	CHECK(store.ComponentMutationVersion(id) > inserted);
	const uint64_t written = store.ComponentMutationVersion(id);
	store.ClearChanges();
	CHECK(store.ComponentMutationVersion(id) == written);
	store.Each<const Position>([](Entity, const Position &) {});
	store.EachConstRuns(id, [](const Entity *, const void *, size_t) {});
	CHECK_FALSE(store.ComponentMutationEscaped(id));
	store.Remove<Position>(entity);
	CHECK(store.ComponentMutationVersion(id) > written);
	store.Set(entity, Position{});
	const uint64_t replaced = store.ComponentMutationVersion(id);
	store.Destroy(entity);
	CHECK(store.ComponentMutationVersion(id) > replaced);
}

TEST_CASE("mutable access escape survives writes and change clearing", "[ecs][store]") {
	const int exposure = GENERATE(0, 1, 2, 3, 4, 5, 6);
	Store store("escape");
	const auto id = engine::ecs::Components::Of<Position>();
	const Entity entity = store.Create();
	store.Set(entity, Position{});
	store.Observe<Position>();
	store.Set(entity, Position{});
	switch (exposure) {
	case 0:
		(void)store.GetMutable<Position>(entity);
		break;
	case 1:
		(void)store.GetUnobserved<Position>(entity);
		break;
	case 2:
		store.Each<Position>([](Entity, Position &) {});
		break;
	case 3:
		store.EachBatch<Position>([](size_t, Position *) {});
		break;
	case 4:
		store.EachParallel<Position>([](Entity, Position &) {}, 1);
		break;
	case 5:
		store.EachChanged<Position>([](Entity, Position &) {});
		break;
	case 6:
		store.EachChangedBatch<Position>([](const Entity *, Position *, size_t) {});
		break;
	}
	REQUIRE(store.ComponentMutationEscaped(id));
	store.ClearChanges();
	store.Set(entity, Position{4, 5});
	CHECK(store.ComponentMutationEscaped(id));
}

TEST_CASE("empty mutable queries do not escape future storage", "[ecs][store]") {
	Store store("empty escape");
	const auto id = engine::ecs::Components::Of<Position>();
	store.Each<Position>([](Entity, Position &) {});
	CHECK(store.GetMutable<Position>(store.Create()) == nullptr);
	CHECK_FALSE(store.ComponentMutationEscaped(id));
}

TEST_CASE("layout revision follows membership handles and parents but not values", "[ecs][store]") {
	Store store("layout revision");
	const auto folder = engine::ecs::Classes::Register(
		"StoreLayoutRevisionFolder", engine::ecs::Classes::RegisterInstanceRoot(), {}
	);
	uint64_t revision = store.LayoutRevision();
	const auto moved = [&] {
		const uint64_t now = store.LayoutRevision();
		const bool changed = now != revision;
		revision = now;
		return changed;
	};

	const Entity entity = store.Create();
	store.Set(entity, Position{1, 2});
	CHECK(moved());
	store.Set(entity, Position{3, 4});
	store.GetMutable<Position>(entity)->X = 5;
	CHECK_FALSE(moved());
	store.Set(entity, Velocity{});
	CHECK(moved());
	store.Remove<Velocity>(entity);
	CHECK(moved());

	const Entity parent = store.CreateInstance(folder, "parent");
	const Entity child = store.CreateInstance(folder, "child");
	CHECK(moved());
	REQUIRE(store.SetParent(child, parent));
	CHECK(moved());
	(void)store.SetParent(child, parent);
	CHECK_FALSE(moved());
	REQUIRE(store.SetParent(child, NULL_ENTITY));
	CHECK(moved());

	Store replica("layout revision replica");
	replica.SetAdoptOnly(true);
	const Entity predicted = replica.CreatePredicted();
	replica.Set(predicted, Tag{1});
	const uint64_t beforePromotion = replica.LayoutRevision();
	REQUIRE(replica.Promote(predicted, store.Create()));
	CHECK(replica.LayoutRevision() != beforePromotion);

	(void)moved();
	store.Destroy(entity);
	CHECK(moved());
	store.Clear();
	CHECK(moved());
}

TEST_CASE("root lookups follow renames reparenting and destruction", "[ecs][store]") {
	Store store("root lookup");
	const auto folder = engine::ecs::Classes::Register(
		"StoreRootLookupFolder", engine::ecs::Classes::RegisterInstanceRoot(), {}
	);
	const Entity holder = store.CreateInstance(folder, "Holder");
	const Entity service = store.CreateInstance(folder, "Service");
	CHECK(store.FindFirstRoot("Service") == service);
	CHECK(store.FindFirstRoot("Service") == service);
	REQUIRE(store.SetInstanceName(service, "Renamed"));
	CHECK(store.FindFirstRoot("Service") == NULL_ENTITY);
	CHECK(store.FindFirstRoot("Renamed") == service);
	REQUIRE(store.SetInstanceName(service, "Service"));
	CHECK(store.FindFirstRoot("Service") == service);
	REQUIRE(store.SetParent(service, holder));
	CHECK(store.FindFirstRoot("Service") == NULL_ENTITY);
	REQUIRE(store.SetParent(service, NULL_ENTITY));
	CHECK(store.FindFirstRoot("Service") == service);
	const Entity second = store.CreateInstance(folder, "Service");
	CHECK(store.FindFirstRoot("Service") == (second.Id < service.Id ? second : service));
	store.DestroyInstance(service);
	CHECK(store.FindFirstRoot("Service") == second);

	// Component edits move rows between tables and leave the answer standing.
	store.Set(second, ecs_test::Visual{});
	CHECK(store.FindFirstRoot("Service") == second);
	store.Remove<ecs_test::Visual>(second);
	CHECK(store.FindFirstRoot("Service") == second);

	// A promotion moves a handle and writes neither a name nor a parent.
	const Entity predicted = store.CreatePredictedInstance(folder, "Guess");
	CHECK(store.FindFirstRoot("Guess") == predicted);
	const Entity authoritative{second.Id + 1000};
	REQUIRE(store.Promote(predicted, authoritative));
	CHECK(store.FindFirstRoot("Guess") == authoritative);

	store.Clear();
	CHECK(store.FindFirstRoot("Service") == NULL_ENTITY);
	CHECK(store.FindFirstRoot("Guess") == NULL_ENTITY);
}

TEST_CASE("immediate mutable access records the write without escaping the type", "[ecs][store]") {
	Store store("immediate mutable");
	const Entity entity = store.Create();
	store.Set(entity, Velocity{1, 2});
	store.Observe<Velocity>();
	store.ClearChanges();
	const auto id = engine::ecs::Components::Of<Velocity>();
	const uint64_t version = store.ComponentMutationVersion(id);
	Velocity *velocity = store.GetMutableImmediate<Velocity>(entity);
	REQUIRE(velocity != nullptr);
	velocity->X = 5;
	CHECK(store.ComponentMutationVersion(id) != version);
	CHECK(store.Changed<Velocity>(entity));
	CHECK_FALSE(store.ComponentMutationEscaped(id));
	(void)store.GetMutable<Velocity>(entity);
	CHECK(store.ComponentMutationEscaped(id));
}

TEST_CASE("MarkChangedWhere marks what MarkChanged on each kept row marks", "[ecs][store]") {
	const auto build = [](Store &store) {
		std::vector<Entity> entities;
		for (int index = 0; index < 12; index++) {
			const Entity entity = store.Create();
			store.Set(entity, Position{static_cast<float>(index), 0});
			if (index % 2 == 0) store.Set(entity, Velocity{1, 0});
			if (index % 3 == 0) store.Set(entity, Tag{index});
			entities.push_back(entity);
		}
		store.Observe<Position>();
		store.ClearChanges();
		return entities;
	};
	const auto keep = [](Entity entity) { return entity.Id % 5 != 0; };
	const auto positionId = engine::ecs::Components::Of<Position>();

	Store single("mark single");
	const std::vector<Entity> singleEntities = build(single);
	const uint64_t singleBefore = single.ComponentMutationVersion(positionId);
	single.Query<const Velocity>().Without<Tag>().Each([&](Entity entity, const Velocity &) {
		if (keep(entity)) single.MarkChanged<Position>(entity);
	});

	Store batched("mark batched");
	const std::vector<Entity> batchedEntities = build(batched);
	const uint64_t batchedBefore = batched.ComponentMutationVersion(positionId);
	batched.MarkChangedWhere<Position, Velocity, Tag>(keep);

	for (size_t index = 0; index < singleEntities.size(); index++)
		CHECK(
			single.Changed<Position>(singleEntities[index]) ==
			batched.Changed<Position>(batchedEntities[index])
		);
	const auto singleChanged = single.ChangedEntitiesOf<Position>();
	const auto batchedChanged = batched.ChangedEntitiesOf<Position>();
	CHECK(
		std::vector<Entity>(singleChanged.begin(), singleChanged.end()) ==
		std::vector<Entity>(batchedChanged.begin(), batchedChanged.end())
	);
	CHECK(
		single.ComponentMutationVersion(positionId) - singleBefore ==
		batched.ComponentMutationVersion(positionId) - batchedBefore
	);
	CHECK(single.ChangeVersion() == batched.ChangeVersion());
}

TEST_CASE("TagEach and UntagEach leave what Set and Remove on each leave", "[ecs][store]") {
	const auto build = [](Store &store) {
		std::vector<Entity> entities;
		for (int index = 0; index < 40; index++) {
			const Entity entity = store.Create();
			store.Set(entity, Position{static_cast<float>(index), 0});
			if (index % 4 == 0) store.Set(entity, Velocity{1, 0});
			entities.push_back(entity);
		}
		store.Observe<Position>();
		store.Observe<Flag>();
		store.ClearChanges();
		// A dirty bit that has to survive its row changing table.
		store.Set(entities[1], Position{-1, 0});
		return entities;
	};
	// Every Position-only row, a whole table, and half the Velocity rows, a
	// partial one, with one entity listed twice.
	std::vector<size_t> picked;
	for (size_t index = 0; index < 40; index++)
		if (index % 4 != 0 || index % 8 == 0) picked.push_back(index);
	picked.push_back(2);

	const auto compare = [&](Store &single,
							 const std::vector<Entity> &singleEntities,
							 Store &batched,
							 const std::vector<Entity> &batchedEntities) {
		for (size_t index = 0; index < singleEntities.size(); index++) {
			const Entity one = singleEntities[index];
			const Entity other = batchedEntities[index];
			CHECK(single.Has<Flag>(one) == batched.Has<Flag>(other));
			CHECK(single.Has<Velocity>(one) == batched.Has<Velocity>(other));
			CHECK(single.Get<Position>(one)->X == batched.Get<Position>(other)->X);
			CHECK(single.Changed<Position>(one) == batched.Changed<Position>(other));
			CHECK(single.Changed<Flag>(one) == batched.Changed<Flag>(other));
		}
		const auto sorted = [](std::span<const Entity> entities) {
			std::vector<uint64_t> ids;
			for (const Entity entity : entities)
				ids.push_back(entity.Id);
			std::sort(ids.begin(), ids.end());
			return ids;
		};
		CHECK(sorted(single.ChangedEntitiesOf<Flag>()) == sorted(batched.ChangedEntitiesOf<Flag>()));
		CHECK(single.ComponentMembershipVersion<Flag>() == batched.ComponentMembershipVersion<Flag>());
		const auto flag = engine::ecs::Components::Of<Flag>();
		CHECK(single.ComponentMutationVersion(flag) == batched.ComponentMutationVersion(flag));
		CHECK(single.LayoutRevision() == batched.LayoutRevision());
		CHECK(single.CountMatching<Flag>() == batched.CountMatching<Flag>());
	};

	Store single("tag single");
	const std::vector<Entity> singleEntities = build(single);
	for (const size_t index : picked)
		single.Set(singleEntities[index], Flag{});

	Store batched("tag batched");
	const std::vector<Entity> batchedEntities = build(batched);
	std::vector<Entity> listed;
	for (const size_t index : picked)
		listed.push_back(batchedEntities[index]);
	batched.TagEach<Flag>(listed);
	compare(single, singleEntities, batched, batchedEntities);

	single.ClearChanges();
	batched.ClearChanges();
	for (const size_t index : picked)
		single.Remove<Flag>(singleEntities[index]);
	batched.UntagEach<Flag>(listed);
	compare(single, singleEntities, batched, batchedEntities);
	CHECK(batched.CountMatching<Flag>() == 0);

	// Inside an iteration each one is deferred and lands when it ends.
	batched.Each<const Velocity>([&](Entity, const Velocity &) {
		batched.TagEach<Flag>(listed);
		CHECK(batched.CountMatching<Flag>() == 0);
	});
	CHECK(batched.CountMatching<Flag>() == picked.size() - 1);
}

TEST_CASE("AddEach and RemoveEach leave what Set and Remove on each leave", "[ecs][store]") {
	const auto build = [](Store &store) {
		std::vector<Entity> entities;
		for (int index = 0; index < 40; index++) {
			const Entity entity = store.Create();
			store.Set(entity, Position{static_cast<float>(index), 0});
			if (index % 4 == 0) store.Set(entity, Flag{});
			entities.push_back(entity);
		}
		store.Observe<Position>();
		store.Observe<Velocity>();
		store.ClearChanges();
		return entities;
	};
	Store single("add single");
	Store batched("add batched");
	const std::vector<Entity> singleEntities = build(single);
	const std::vector<Entity> batchedEntities = build(batched);
	// Every row without the flag, a whole table, and half of the ones with it.
	std::vector<Entity> listed;
	for (size_t index = 0; index < 40; index++) {
		if (index % 4 == 0 && index % 8 != 0) continue;
		single.Set(singleEntities[index], Velocity{});
		listed.push_back(batchedEntities[index]);
	}
	batched.AddEach<Velocity>(listed);

	const auto compare = [&] {
		for (size_t index = 0; index < 40; index++) {
			const Velocity *one = single.Get<Velocity>(singleEntities[index]);
			const Velocity *other = batched.Get<Velocity>(batchedEntities[index]);
			REQUIRE((one == nullptr) == (other == nullptr));
			if (one != nullptr) CHECK(one->X == other->X);
			CHECK(
				single.Get<Position>(singleEntities[index])->X ==
				batched.Get<Position>(batchedEntities[index])->X
			);
			CHECK(single.Has<Flag>(singleEntities[index]) == batched.Has<Flag>(batchedEntities[index]));
			CHECK(
				single.Changed<Velocity>(singleEntities[index]) ==
				batched.Changed<Velocity>(batchedEntities[index])
			);
		}
		CHECK(
			single.ComponentMembershipVersion<Velocity>() == batched.ComponentMembershipVersion<Velocity>()
		);
	};
	compare();

	for (size_t index = 0; index < 40; index++)
		single.Remove<Velocity>(singleEntities[index]);
	batched.RemoveEach<Velocity>(batchedEntities);
	compare();
	CHECK(batched.CountMatching<Velocity>() == 0);
}
