// The replication seam: applying authoritative state to a world that is
// already running.
//
// This seam was reserved early and built as nothing more. A client
// holding a replica receives state every tick and reconciles against what it
// already has - same entity, new values, no destroy-and-recreate, because
// recreating would reset everything the client predicted and turn every
// correction into a visible pop.

#include <engine/core/Bytes.hpp>
#include <engine/core/Random.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <map>
#include <vector>

TEST_SUITE_ID("engine.ecs.replication")
TEST_TIER("fast")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::Random;
using engine::ecs::ApplyMode;
using engine::ecs::Entity;
using engine::ecs::Store;

namespace replication_test {
	struct Spot {
		float X = 0.0f;
	};
	struct Drift {
		float X = 0.0f;
	};
	struct Owned {
		int Value = 0;
	};

	// A handle stored inside a component, which is the case the directory has
	// to be reproduced exactly for.
	struct Target {
		Entity Other;
	};

	std::vector<std::byte> SnapshotOf(Store &store) {
		ByteWriter writer;
		REQUIRE(store.Save(writer));
		return {writer.Bytes().begin(), writer.Bytes().end()};
	}

	bool ApplyTo(Store &store, const std::vector<std::byte> &bytes, ApplyMode mode) {
		ByteReader reader(bytes);
		return store.Apply(reader, mode);
	}

	std::map<uint64_t, float> SpotsIn(Store &store) {
		std::map<uint64_t, float> found;
		store.Each<const Spot>([&found](Entity entity, const Spot &spot) {
			found.emplace(entity.Id, spot.X);
		});
		return found;
	}
}

using namespace replication_test;

TEST_CASE("an authoritative apply brings a world across and corrects it in place", "[ecs]") {
	Store authority("authority");
	for (int index = 0; index < 12; index++) {
		authority.Set<Spot>(authority.Create(), Spot{static_cast<float>(index)});
	}
	const Entity first = authority.Create();
	const Entity second = authority.Create();
	authority.Set<Spot>(first, Spot{1.0f});
	authority.Set<Spot>(second, Spot{2.0f});
	authority.Set<Target>(first, Target{second});
	authority.AdvanceTick(1.0f / 60.0f);
	authority.AdvanceTick(1.0f / 60.0f);
	authority.AdvanceTick(1.0f / 60.0f);

	Store replica("replica");
	const std::vector<std::byte> snapshot = SnapshotOf(authority);
	REQUIRE(ApplyTo(replica, snapshot, ApplyMode::Authoritative));
	REQUIRE(SpotsIn(replica) == SpotsIn(authority));

	// The clock comes across, so a replica knows which tick it holds.
	REQUIRE(replica.Time().Tick == 3);
	REQUIRE(replica.Time().Elapsed == authority.Time().Elapsed);

	// Idempotence. A replica that received a duplicate packet must not drift.
	REQUIRE(ApplyTo(replica, snapshot, ApplyMode::Authoritative));
	REQUIRE(SpotsIn(replica) == SpotsIn(authority));

	// The property the whole seam exists for. A destroy-and-recreate would give
	// the entity a new generation, and every handle the client held - including
	// ones inside its own components - would go stale on every correction.
	for (int correction = 0; correction < 10; correction++) {
		authority.GetMutable<Spot>(second)->X = static_cast<float>(100 + correction);
		REQUIRE(ApplyTo(replica, SnapshotOf(authority), ApplyMode::Authoritative));

		const Entity pointed = replica.Get<Target>(first)->Other;
		REQUIRE(pointed == second);
		REQUIRE(replica.Alive(pointed));
		REQUIRE(replica.Get<Spot>(pointed)->X == static_cast<float>(100 + correction));
	}
}

TEST_CASE("authoritative mode removes what the sender no longer has", "[ecs]") {
	// The sender is saying "this is the whole world", so anything else the
	// receiver believes is stale - whole entities and single components alike.
	Store authority("authority");
	std::vector<Entity> entities;
	for (int index = 0; index < 8; index++) {
		const Entity entity = authority.Create();
		authority.Set<Spot>(entity, Spot{static_cast<float>(index)});
		authority.Set<Drift>(entity, Drift{2.0f});
		entities.push_back(entity);
	}

	const Entity bare = authority.Create();
	const Entity gone = authority.Create();

	Store replica("replica");
	REQUIRE(ApplyTo(replica, SnapshotOf(authority), ApplyMode::Authoritative));
	REQUIRE(replica.CountMatching<Spot>() == 8);
	// Their creation arrived and none of their rows did.
	REQUIRE(replica.CreateAt(bare));
	REQUIRE(replica.CreateAt(gone));
	authority.Destroy(gone);

	// Otherwise a replica accumulates state the authority no longer believes
	// in, and nothing ever removes it.
	authority.Destroy(entities[3]);
	authority.Remove<Drift>(entities[5]);

	// Matched by index *and* generation. Matching on the index alone would let
	// a recycled slot arrive wearing the old entity's identity.
	const Entity replacement = authority.Create(); // reuses the index
	authority.Set<Spot>(replacement, Spot{30.0f});
	REQUIRE(replacement != entities[3]);

	REQUIRE(ApplyTo(replica, SnapshotOf(authority), ApplyMode::Authoritative));
	REQUIRE(replica.CountMatching<Spot>() == 8);
	REQUIRE_FALSE(replica.Alive(entities[3]));
	REQUIRE(replica.Alive(replacement));
	// Bare ones are part of the world as well.
	REQUIRE_FALSE(replica.Alive(gone));
	REQUIRE(replica.Alive(bare));
	REQUIRE(replica.Get<Spot>(replacement)->X == 30.0f);
	REQUIRE_FALSE(replica.Has<Drift>(replacement));
	REQUIRE(replica.Has<Spot>(entities[5]));
	REQUIRE_FALSE(replica.Has<Drift>(entities[5]));
	REQUIRE(replica.Has<Drift>(entities[4]));
}

// Builds a snapshot that mentions only some of a world's entities, the way a
// delta or an interest-filtered update would. Loading and then destroying keeps
// every surviving entity's index and generation exactly as the authority has
// them, which is the property that makes the result a *partial view of that
// world* rather than a different world.
static std::vector<std::byte>
PartialOf(Store &authority, const std::vector<Entity> &all, const std::vector<Entity> &keep) {
	Store partial("partial");
	const std::vector<std::byte> whole = SnapshotOf(authority);
	ByteReader reader(whole);
	REQUIRE(partial.Load(reader));

	for (const Entity entity : all) {
		if (std::find(keep.begin(), keep.end(), entity) == keep.end()) {
			partial.Destroy(entity);
		}
	}
	return SnapshotOf(partial);
}

TEST_CASE("overlay leaves what a partial snapshot did not mention and authoritative empties it", "[ecs]") {
	// For a delta, or the slice of a world one client can perceive. Removing
	// everything outside the part that was sent is the failure overlay mode
	// exists to avoid. The mode is the whole difference, on identical bytes:
	// sending a delta and reading it as full state is the mistake `ApplyMode`
	// exists to make impossible to commit silently.
	Store authority("authority");
	std::vector<Entity> entities;
	for (int index = 0; index < 5; index++) {
		const Entity entity = authority.Create();
		authority.Set<Spot>(entity, Spot{static_cast<float>(index)});
		entities.push_back(entity);
	}

	Store replica("replica");
	REQUIRE(ApplyTo(replica, SnapshotOf(authority), ApplyMode::Authoritative));
	REQUIRE(replica.CountMatching<Spot>() == 5);

	// One entity moved. That is all the sender says.
	authority.GetMutable<Spot>(entities[2])->X = 42.0f;
	const std::vector<std::byte> partial = PartialOf(authority, entities, {entities[2]});

	REQUIRE(ApplyTo(replica, partial, ApplyMode::Overlay));
	REQUIRE(replica.CountMatching<Spot>() == 5);
	REQUIRE(replica.Get<Spot>(entities[2])->X == 42.0f);
	REQUIRE(replica.Get<Spot>(entities[0])->X == 0.0f);
	REQUIRE(replica.Get<Spot>(entities[4])->X == 4.0f);

	REQUIRE(ApplyTo(replica, partial, ApplyMode::Authoritative));
	REQUIRE(replica.CountMatching<Spot>() == 1);
	REQUIRE(replica.Alive(entities[2]));
	REQUIRE_FALSE(replica.Alive(entities[0]));
}

TEST_CASE("overlay preserves receiver dirty tracking", "[ecs]") {
	// DirtyBits is derived from the receiver's observed components. A sender
	// that does not observe Spot omits it from the snapshot, but that must not
	// turn the receiver's tracked table into a self-relocation.
	Store authority("authority");
	const Entity entity = authority.Create();
	authority.Set<Spot>(entity, Spot{1.0f});

	Store replica("replica");
	replica.Observe<Spot>();
	REQUIRE(ApplyTo(replica, SnapshotOf(authority), ApplyMode::Authoritative));
	REQUIRE(replica.Has<engine::ecs::DirtyBits>(entity));

	authority.Set<Spot>(entity, Spot{2.0f});
	REQUIRE(ApplyTo(replica, SnapshotOf(authority), ApplyMode::Overlay));

	REQUIRE(replica.Alive(entity));
	REQUIRE(replica.Has<engine::ecs::DirtyBits>(entity));
	REQUIRE(replica.Get<Spot>(entity)->X == 2.0f);
}

TEST_CASE("two stores allocate the same indices, and apply cannot tell them apart", "[ecs]") {
	// **A constraint the replication version has to solve, recorded here
	// rather than discovered later.**
	//
	// Entity identity is an index plus a generation, and two independently
	// built stores both start at index 0 generation 1. So an entity a replica
	// created for itself - a predicted projectile, say - can collide exactly
	// with one the authority created, and `Apply` is right to treat them as the
	// same entity: it has nothing to distinguish them by.
	//
	// The fix belongs with replication, not here: locally predicted entities
	// need an index range the authority never allocates from. `ecs/docs/TODO.md`
	// carries it with that trigger. This case pins the current behaviour so the
	// day it changes, something says so.
	//
	// **A replica does not have to walk into this.** `SetAdoptOnly` refuses an
	// authoritative mint, and `CreatePredicted` gives a replica a range of its
	// own - `engine.ecs.prediction` takes the same scenario that way. This case
	// reaches the collision by minting authoritatively in both stores, which is
	// what makes it the pinned behaviour of the storage rather than of a
	// replica.
	Store authority("authority");
	const Entity theirs = authority.Create();
	authority.Set<Spot>(theirs, Spot{1.0f});

	Store replica("replica");
	const Entity mine = replica.Create();
	replica.Set<Owned>(mine, Owned{7});

	// The same handle, from two stores that have never met.
	REQUIRE(mine == theirs);

	REQUIRE(ApplyTo(replica, SnapshotOf(authority), ApplyMode::Overlay));

	// The authority's version won, because as far as the storage is concerned
	// there was only ever one entity.
	REQUIRE(replica.Has<Spot>(mine));
	REQUIRE_FALSE(replica.Has<Owned>(mine));
}

TEST_CASE("a corrupt snapshot leaves the live world as it was", "[ecs]") {
	// A replica that lost its world to a bad packet would be worse off than one
	// that ignored it.
	Store replica("replica");
	const Entity kept = replica.Create();
	replica.Set<Spot>(kept, Spot{5.0f});

	std::vector<std::byte> rubbish(64);
	for (size_t index = 0; index < rubbish.size(); index++) {
		rubbish[index] = static_cast<std::byte>(Random::Bits(1u, static_cast<uint32_t>(index)));
	}

	ByteReader reader(rubbish);
	REQUIRE_FALSE(replica.Apply(reader, ApplyMode::Authoritative));

	REQUIRE(replica.Alive(kept));
	REQUIRE(replica.Get<Spot>(kept)->X == 5.0f);
	REQUIRE(replica.CountMatching<Spot>() == 1);
}

TEST_CASE("a replica converges however far it has drifted", "[ecs][fuzz]") {
	// The reconciliation loop in miniature: the authority ticks, the replica
	// predicts something else, and one correction has to bring them level -
	// whatever the replica did in between.
	Store authority("authority");
	std::vector<Entity> entities;
	for (int index = 0; index < 64; index++) {
		const Entity entity = authority.Create();
		authority.Set<Spot>(entity, Spot{static_cast<float>(index)});
		entities.push_back(entity);
	}

	Store replica("replica");
	REQUIRE(ApplyTo(replica, SnapshotOf(authority), ApplyMode::Authoritative));

	size_t diverged = 0;
	for (uint32_t round = 0; round < 200; round++) {
		// The authority moves.
		authority.Each<Spot>([round](Entity, Spot &spot) { spot.X += static_cast<float>(round % 3); });

		// The replica predicts badly, and sometimes invents or destroys.
		replica.Each<Spot>([](Entity, Spot &spot) { spot.X *= 1.5f; });
		if (Random::Bits(round, 41) % 4 == 0) {
			replica.Set<Spot>(replica.Create(), Spot{-1.0f});
		}
		if (Random::Bits(round, 42) % 4 == 0 && !entities.empty()) {
			replica.Destroy(entities[Random::Bits(round, 43) % entities.size()]);
		}

		// One correction brings it level.
		if (!ApplyTo(replica, SnapshotOf(authority), ApplyMode::Authoritative)) {
			diverged++;
			continue;
		}
		if (SpotsIn(replica) != SpotsIn(authority)) {
			diverged++;
		}
	}

	REQUIRE(diverged == 0);
}

TEST_CASE("an adopt-only store refuses to mint and still adopts", "[ecs]") {
	// A replica may not mint an *authoritative* entity, because that index is
	// the authority's to hand out. `engine.ecs.prediction` covers the other half
	// - that minting a predicted one stays legal here.
	Store replica("replica");
	replica.SetAdoptOnly(true);
	REQUIRE(replica.AdoptOnly());

	REQUIRE(replica.Create() == engine::ecs::NULL_ENTITY);
	REQUIRE(replica.Create("named") == engine::ecs::NULL_ENTITY);

	// Adopting is the whole point and is untouched: this refuses minting, not
	// receiving.
	Store authority("authority");
	const Entity theirs = authority.Create();
	authority.Set<Spot>(theirs, Spot{4.0f});

	REQUIRE(replica.CreateAt(theirs));
	REQUIRE(replica.Alive(theirs));
	REQUIRE(ApplyTo(replica, SnapshotOf(authority), ApplyMode::Authoritative));
	REQUIRE(replica.Get<Spot>(theirs)->X == 4.0f);

	// A switch, not a one-way door: a world promoted out of being a replica -
	// single-player taking over a session, a test building a fixture - has to
	// be able to mint again.
	replica.SetAdoptOnly(false);
	const Entity minted = replica.Create();
	REQUIRE(minted != engine::ecs::NULL_ENTITY);
	REQUIRE(replica.Alive(minted));
}

TEST_CASE("creating many handles at once leaves what creating each leaves", "[ecs]") {
	// An authority that churns: it destroys some of what it made and makes
	// more, so its new handles reuse freed indices at new generations, extend
	// past the old mark and leave gaps.
	Store authority("authority");
	std::vector<Entity> first;
	for (int index = 0; index < 40; ++index)
		first.push_back(authority.Create());
	Store one("one");
	Store many("many");
	for (Store *replica : {&one, &many})
		for (const Entity entity : first)
			REQUIRE(replica->CreateAt(entity));
	for (size_t index = 0; index < first.size(); index += 3)
		authority.Destroy(first[index]);
	// Some old generations the replicas are told to retire first, as a
	// structure's destroy list does; the rest are replaced before retirement.
	for (Store *replica : {&one, &many})
		for (size_t index = 0; index < first.size(); index += 6)
			replica->Destroy(first[index]);
	std::vector<Entity> second;
	for (int index = 0; index < 30; ++index)
		second.push_back(authority.Create());
	for (int index = 0; index < 5; ++index)
		(void)authority.Create();
	for (int index = 0; index < 4; ++index)
		second.push_back(authority.Create());
	// Out of order, and one handle that is already live.
	std::reverse(second.begin(), second.end());
	second.push_back(first[1]);

	for (const Entity entity : second)
		(void)one.CreateAt(entity);
	many.CreateAt(second);

	for (const std::vector<Entity> *handles : {&first, &second})
		for (const Entity entity : *handles) {
			CAPTURE(entity.Id);
			REQUIRE(one.Alive(entity) == many.Alive(entity));
		}
	// The directories agree on what they hand out next, too.
	for (int index = 0; index < 20; ++index)
		REQUIRE(one.Create() == many.Create());
}

TEST_CASE("a snapshot import moves the revision of a changed attribute", "[ecs][attributes]") {
	// A replica listener polls revisions. An import renumbers them from one, so
	// without carrying them a changed value would land on its old revision.
	engine::ecs::RegisterAttributeComponents();
	Store authority("authority");
	Store replica("replica");
	const Entity holder = authority.Create();
	const engine::core::Name kept("Kept");
	const engine::core::Name moved("Moved");
	engine::ecs::AttributeValue value;
	value.Type = engine::ecs::PropertyType::String;
	value.String = "one";
	REQUIRE(engine::ecs::SetAttribute(authority, holder, kept, value));
	REQUIRE(engine::ecs::SetAttribute(authority, holder, moved, value));
	REQUIRE(ApplyTo(replica, SnapshotOf(authority), ApplyMode::Authoritative));
	const uint64_t keptBefore = engine::ecs::AttributeRevision(replica, holder, kept);
	const uint64_t movedBefore = engine::ecs::AttributeRevision(replica, holder, moved);

	value.String = "two";
	REQUIRE(engine::ecs::SetAttribute(authority, holder, moved, value));
	REQUIRE(ApplyTo(replica, SnapshotOf(authority), ApplyMode::Authoritative));
	CHECK(engine::ecs::AttributeRevision(replica, holder, kept) == keptBefore);
	CHECK(engine::ecs::AttributeRevision(replica, holder, moved) != movedBefore);
}

TEST_CASE("rows copied from another store are the ones set a component at a time", "[ecs]") {
	Store source("source");
	const Entity target = source.Create();
	std::vector<Entity> chosen;
	// Holes in the indices, handles that were used before, and every mix of
	// components, with some entities that have none.
	for (int index = 0; index < 900; index++) {
		const Entity entity = source.Create();
		if (Random::Bits(index, 1) % 4 == 0) {
			source.Destroy(entity);
			continue;
		}
		const uint32_t mix = Random::Bits(index, 2) % 16;
		if ((mix & 1u) != 0) source.Set<Spot>(entity, Spot{static_cast<float>(index)});
		if ((mix & 2u) != 0) source.Set<Drift>(entity, Drift{static_cast<float>(-index)});
		if ((mix & 4u) != 0) source.Set<Target>(entity, Target{target});
		if ((mix & 8u) != 0) source.Set<Owned>(entity, Owned{index});
		if (Random::Bits(index, 3) % 3 != 0) chosen.push_back(entity);
	}
	chosen.push_back(chosen.front());
	const Entity dead = source.Create();
	source.Destroy(dead);

	using engine::ecs::ComponentId;
	using engine::ecs::Components;
	const std::vector<ComponentId> kept{
		Components::Of<Target>(), Components::Of<Spot>(), Components::Of<Drift>(), ComponentId{}
	};
	const auto doubled = [](ComponentId id, Entity, const void *from, void *to) {
		if (id != Components::Of<Drift>()) return false;
		static_cast<Drift *>(to)->X = static_cast<const Drift *>(from)->X * 2.0f;
		return true;
	};

	Store one("copy");
	for (const Entity entity : chosen) {
		one.CreateAt(entity);
		if (const auto *value = source.Get<Spot>(entity)) one.Set<Spot>(entity, *value);
		if (const auto *value = source.Get<Drift>(entity)) one.Set<Drift>(entity, Drift{value->X * 2.0f});
		if (const auto *value = source.Get<Target>(entity)) one.Set<Target>(entity, *value);
	}
	Store many("copy");
	many.CopyRowsFrom(source, chosen, kept, doubled);

	CHECK(many.CountMatching<Owned>() == 0);
	CHECK(SpotsIn(many) == SpotsIn(one));
	for (const Entity entity : chosen) {
		REQUIRE(many.Alive(entity));
		REQUIRE(many.Has<Drift>(entity) == one.Has<Drift>(entity));
		REQUIRE(many.Has<Target>(entity) == one.Has<Target>(entity));
		if (one.Has<Drift>(entity)) REQUIRE(many.Get<Drift>(entity)->X == one.Get<Drift>(entity)->X);
		if (one.Has<Target>(entity)) REQUIRE(many.Get<Target>(entity)->Other == target);
	}

	// A second copy leaves the rows that are here, and a copy without a
	// converter takes every value as it is.
	many.CopyRowsFrom(source, chosen, kept);
	CHECK(SpotsIn(many) == SpotsIn(one));
	Store plain("plain");
	plain.CopyRowsFrom(source, chosen, kept);
	for (const Entity entity : chosen)
		if (const auto *value = source.Get<Drift>(entity)) REQUIRE(plain.Get<Drift>(entity)->X == value->X);

	Store loaded("loaded");
	REQUIRE(ApplyTo(loaded, SnapshotOf(many), ApplyMode::Authoritative));
	CHECK(SpotsIn(loaded) == SpotsIn(one));
	for (int index = 0; index < 20; ++index)
		REQUIRE(one.Create() == many.Create());
}
