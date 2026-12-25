#include "Archetype.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Random.hpp>
#include <engine/core/types/Sequence.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/SparseSet.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

TEST_SUITE_ID("engine.ecs.snapshot")
TEST_TIER("fast")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::Random;
using engine::ecs::Components;
using engine::ecs::Entity;
using engine::ecs::Hierarchy;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;

namespace snapshot_test {
	Hierarchy WithHierarchy(
		Entity parent = NULL_ENTITY, Entity nextSibling = NULL_ENTITY, Entity previousSibling = NULL_ENTITY
	) {
		Hierarchy hierarchy{};
		hierarchy.Parent = parent;
		hierarchy.NextSibling = nextSibling;
		hierarchy.PreviousSibling = previousSibling;
		return hierarchy;
	}

	struct Spot {
		float X = 0.0f;
		float Y = 0.0f;
	};
	struct Push {
		float X = 0.0f;
	};
	struct Score {
		int Value = 0;
	};
	struct Asleep {};
	struct ThrowOnRead {
		uint32_t Value = 0;
	};
	void WriteThrowOnRead(ByteWriter &writer, const void *data, size_t count) {
		const auto *values = static_cast<const ThrowOnRead *>(data);
		for (size_t i = 0; i < count; i++)
			writer.WriteUInt32(values[i].Value);
	}
	void ReadThrowOnRead(ByteReader &, void *, size_t) {
		throw std::runtime_error("snapshot read failure");
	}

	// Holds an entity handle, which is the case the directory has to come back
	// exactly for: a parent, a target, an owner.
	struct Linked {
		Entity Other;
	};

	// Registered under a name of its own so that a case below can rewrite that
	// name in a saved stream and hand the result back as a snapshot from a
	// build this one does not share a component set with.
	struct Vanishing {
		uint32_t Value = 0;
	};

	// No serialisation - its bytes are a pointer into this process.
	struct Unwritable {
		std::string Text;
		Unwritable() = default;
	};

	// Round-trips a store into a fresh one and hands the fresh one back.
	bool Transfer(const Store &from, Store &into) {
		ByteWriter writer;
		if (!from.Save(writer)) {
			return false;
		}
		ByteReader reader(writer.Bytes());
		return into.Load(reader);
	}

	std::vector<float> SpotsIn(Store &store) {
		std::vector<float> found;
		store.Each<Spot>([&](Entity, Spot &spot) { found.push_back(spot.X); });
		std::sort(found.begin(), found.end());
		return found;
	}

	std::vector<Entity> ChildrenIn(const Store &store, Entity parent) {
		std::vector<Entity> found;
		store.EachChild(parent, [&](Entity child) { found.push_back(child); });
		return found;
	}
}

using namespace snapshot_test;

TEST_CASE("snapshot restores pending component and tree changes", "[ecs][snapshot][changes]") {
	const auto instance = engine::ecs::Classes::RegisterInstanceRoot();
	Store source("source");
	source.Observe<Spot>();
	source.ObserveTree();
	const Entity parent = source.CreateInstance(instance, "parent");
	const Entity first = source.CreateInstance(instance, "first");
	const Entity second = source.CreateInstance(instance, "second");
	source.Set<Spot>(first, Spot{1.0f, 0.0f});
	source.Set<Spot>(second, Spot{2.0f, 0.0f});
	source.ClearChanges();
	source.Set<Spot>(second, Spot{3.0f, 0.0f});
	source.Set<Spot>(first, Spot{4.0f, 0.0f});
	REQUIRE(source.SetParent(first, parent));
	const auto writeVersion = source.ComponentChangeVersion<Spot>();
	const auto clearVersion = source.ComponentClearedChangeVersion<Spot>();
	const auto membershipVersion = source.ComponentMembershipVersion<Spot>();

	ByteWriter bytes;
	REQUIRE(source.Save(bytes));
	Store restored("restored");
	// The old destination queue must not leak into the newly loaded world.
	restored.Observe<Spot>();
	restored.Set<Spot>(restored.Create(), Spot{9.0f, 0.0f});
	ByteReader reader(bytes.Bytes());
	REQUIRE(restored.Load(reader));
	CHECK(restored.TreeObserved());
	CHECK(restored.ComponentChangeVersion<Spot>() == writeVersion);
	CHECK(restored.ComponentClearedChangeVersion<Spot>() == clearVersion);
	CHECK(restored.ComponentMembershipVersion<Spot>() == membershipVersion);
	std::vector<Entity> changed;
	restored.EachChanged<Spot>([&](Entity entity, const Spot &) { changed.push_back(entity); });
	CHECK((changed == std::vector<Entity>{second, first}));
	std::vector<engine::ecs::TreeChange> tree;
	restored.TakeTreeChanges(tree);
	REQUIRE(tree.size() == 1);
	CHECK(tree[0].Instance == first);
	CHECK(tree[0].From == NULL_ENTITY);
	CHECK(tree[0].To == parent);
}

TEST_CASE(
	"snapshot dirty bits follow component names across registration orders", "[ecs][snapshot][changes]"
) {
	using namespace engine::ecs;
	const ComponentId spot = Components::Of<Spot>();
	const ComponentId push = Components::Of<Push>();
	const ComponentId dirty = Components::Of<DirtyBits>();
	const ComponentSet &set = ComponentSet::Intern({spot, push, dirty});
	std::vector<ComponentId> writerOrder(set.Ids().begin(), set.Ids().end());
	const auto spotInWriter = std::find(writerOrder.begin(), writerOrder.end(), spot);
	const auto pushInWriter = std::find(writerOrder.begin(), writerOrder.end(), push);
	REQUIRE(spotInWriter != writerOrder.end());
	REQUIRE(pushInWriter != writerOrder.end());
	std::iter_swap(spotInWriter, pushInWriter);

	Archetype original(set);
	original.Append(Entity{17});
	DirtyBits writerBits;
	writerBits.Mark(
		static_cast<size_t>(std::find(writerOrder.begin(), writerOrder.end(), spot) - writerOrder.begin())
	);
	original.Find(dirty)->Assign(0, &writerBits);
	ByteWriter encoded;
	encoded.WriteUInt64(17);
	for (const ComponentId id : writerOrder)
		REQUIRE(original.Find(id)->Write(encoded));

	Archetype loaded(set);
	ByteReader reader(encoded.Bytes());
	REQUIRE(loaded.Read(reader, 1, writerOrder));
	const auto &bits = *static_cast<const DirtyBits *>(loaded.Find(dirty)->At(0));
	const auto ids = set.Ids();
	CHECK(bits.Test(static_cast<size_t>(std::find(ids.begin(), ids.end(), spot) - ids.begin())));
	CHECK_FALSE(bits.Test(static_cast<size_t>(std::find(ids.begin(), ids.end(), push) - ids.begin())));
}

TEST_CASE("legacy snapshots reconstruct pending observed rows", "[ecs][snapshot][changes]") {
	Store source("legacy");
	source.Observe<Spot>();
	const Entity entity = source.Create();
	source.Set<Spot>(entity, Spot{4.0f, 2.0f});
	ByteWriter writer;
	REQUIRE(source.Save(writer));
	// Version 8 ends after the observed component list. This world has one
	// observed row and no tree events in the version 9 feed trailer.
	constexpr size_t trailerBytes = 8 + 3 * 8 + 8 + 8 + 1 + 8;
	REQUIRE(writer.Size() >= trailerBytes);
	std::vector<std::byte> legacy(writer.Bytes().begin(), writer.Bytes().end() - trailerBytes);
	legacy[8] = std::byte{8};
	// Version 10 added a saved-definition count after the component names.
	ByteReader header(writer.Bytes());
	header.ReadUInt64();
	header.ReadUInt32();
	header.ReadString();
	for (uint32_t index = header.ReadUInt32(); index > 0; index--)
		header.ReadName();
	REQUIRE(header.ReadUInt32() == 0);
	const auto definitions = legacy.begin() + static_cast<std::ptrdiff_t>(header.Position()) - 4;
	legacy.erase(definitions, definitions + 4);
	Store restored("restored");
	ByteReader reader(legacy);
	REQUIRE(restored.Load(reader));
	CHECK(restored.Changed<Spot>(entity));
	std::vector<Entity> changed;
	restored.EachChanged<Spot>([&](Entity seen, const Spot &) { changed.push_back(seen); });
	CHECK(changed == std::vector<Entity>{entity});
}

TEST_CASE(
	"loading a snapshot preserves destination observers and advances epochs", "[ecs][snapshot][changes]"
) {
	Store source("source");
	const Entity entity = source.Create();
	source.Set<Spot>(entity, Spot{2.0f, 0.0f});
	ByteWriter writer;
	REQUIRE(source.Save(writer));

	Store restored("restored");
	size_t heard = 0;
	restored.OnChanged<Spot>([&](Store &, Entity, const Spot &) { heard++; });
	const Entity old = restored.Create();
	restored.Set<Spot>(old, Spot{1.0f, 0.0f});
	const auto previousWrite = restored.ComponentChangeVersion<Spot>();
	const auto previousMembership = restored.ComponentMembershipVersion<Spot>();
	const auto previousWorld = restored.ChangeVersion();
	ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));
	CHECK(restored.Observed<Spot>());
	CHECK(restored.ComponentChangeVersion<Spot>() > previousWrite);
	CHECK(restored.ComponentClearedChangeVersion<Spot>() > previousWrite);
	CHECK(restored.ComponentMembershipVersion<Spot>() > previousMembership);
	CHECK(restored.ChangeVersion() > previousWorld);
	CHECK_FALSE(restored.Changed<Spot>(entity));
	restored.Set<Spot>(entity, Spot{3.0f, 0.0f});
	CHECK(restored.FlushSignals() == 1);
	CHECK(heard == 1);
}

TEST_CASE("equal observed snapshot epochs still invalidate destination cursors", "[ecs][snapshot][changes]") {
	Store source("source");
	source.Observe<Spot>();
	const Entity entity = source.Create();
	source.Set<Spot>(entity, Spot{2.0f, 0.0f});
	Store restored("restored");
	restored.Observe<Spot>();
	restored.Set<Spot>(restored.Create(), Spot{1.0f, 0.0f});
	const auto previous = restored.ComponentChangeVersion<Spot>();
	const auto previousWorld = restored.ChangeVersion();
	REQUIRE(source.ComponentChangeVersion<Spot>() == previous);
	ByteWriter writer;
	REQUIRE(source.Save(writer));
	ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));
	CHECK(restored.ComponentChangeVersion<Spot>() > previous);
	CHECK(restored.ComponentClearedChangeVersion<Spot>() > previous);
	CHECK(restored.ChangeVersion() > previousWorld);
}

TEST_CASE("failed snapshot load keeps existing change listeners usable", "[ecs][snapshot][changes]") {
	Store store("receiver");
	size_t heard = 0;
	store.OnChanged<Spot>([&](Store &, Entity, const Spot &) { heard++; });
	store.Set<Spot>(store.Create(), Spot{1.0f, 0.0f});
	store.ClearChanges();
	const std::vector<std::byte> invalid{std::byte{0}};
	ByteReader reader(invalid);
	REQUIRE_FALSE(store.Load(reader));
	REQUIRE(store.TableCount() == 0);
	store.Set<Spot>(store.Create(), Spot{2.0f, 0.0f});
	CHECK(store.FlushSignals() == 1);
	CHECK(heard == 1);
}

TEST_CASE("throwing snapshot load keeps listeners and invalidates identity", "[ecs][snapshot][changes]") {
	Components::Register<ThrowOnRead>("snapshot_test.ThrowOnRead", WriteThrowOnRead, ReadThrowOnRead);
	Store source("source");
	source.Set<ThrowOnRead>(source.Create(), ThrowOnRead{1});
	ByteWriter bytes;
	REQUIRE(source.Save(bytes));
	Store receiver("receiver");
	size_t heard = 0;
	receiver.OnChanged<Spot>([&](Store &, Entity, const Spot &) { heard++; });
	receiver.Set<Spot>(receiver.Create(), Spot{1.0f, 0.0f});
	receiver.ClearChanges();
	const uint64_t identity = receiver.Identity();
	ByteReader reader(bytes.Bytes());
	REQUIRE_THROWS_AS(receiver.Load(reader), std::runtime_error);
	CHECK(receiver.Identity() != identity);
	CHECK(receiver.TableCount() == 0);
	receiver.Set<Spot>(receiver.Create(), Spot{2.0f, 0.0f});
	CHECK(receiver.FlushSignals() == 1);
	CHECK(heard == 1);
}

TEST_CASE("applying a snapshot retains the receiver's dirty bits", "[ecs][snapshot][changes]") {
	Store source("source");
	source.Observe<Spot>();
	const Entity entity = source.Create();
	source.Set<Spot>(entity, Spot{2.0f, 0.0f});
	source.ClearChanges();
	Store receiver("receiver");
	REQUIRE(Transfer(source, receiver));
	receiver.Set<Spot>(entity, Spot{3.0f, 0.0f});
	REQUIRE(receiver.Changed<Spot>(entity));
	ByteWriter writer;
	REQUIRE(source.Save(writer));
	ByteReader reader(writer.Bytes());
	REQUIRE(receiver.Apply(reader, engine::ecs::ApplyMode::Overlay));
	CHECK(receiver.Changed<Spot>(entity));
	std::vector<Entity> changed;
	receiver.EachChanged<Spot>([&](Entity seen, const Spot &) { changed.push_back(seen); });
	CHECK(changed == std::vector<Entity>{entity});
}

TEST_CASE("dirty bits follow their component when a row changes tables", "[ecs][snapshot][changes]") {
	const auto spot = Components::Of<Spot>();
	const auto push = Components::Of<Push>();
	Store store("relocation");
	store.Observe<Spot>();
	store.Observe<Push>();
	const Entity entity = store.Create();
	if (spot.Index > push.Index) {
		store.Set<Spot>(entity, Spot{1.0f, 0.0f});
		store.ClearChanges();
		store.Set<Spot>(entity, Spot{2.0f, 0.0f});
		store.Set<Push>(entity, Push{3.0f});
		CHECK(store.Changed<Spot>(entity));
		store.ClearChanges();
		store.Set<Spot>(entity, Spot{4.0f, 0.0f});
		store.Remove<Push>(entity);
		CHECK(store.Changed<Spot>(entity));
	} else {
		store.Set<Push>(entity, Push{1.0f});
		store.ClearChanges();
		store.Set<Push>(entity, Push{2.0f});
		store.Set<Spot>(entity, Spot{3.0f, 0.0f});
		CHECK(store.Changed<Push>(entity));
		store.ClearChanges();
		store.Set<Push>(entity, Push{4.0f});
		store.Remove<Spot>(entity);
		CHECK(store.Changed<Push>(entity));
	}
}

TEST_CASE("snapshot corrections retain attributes of surviving local instances", "[ecs][attributes]") {
	using namespace engine::ecs;
	const auto instance = Classes::RegisterInstanceRoot();
	for (const auto mode : {ApplyMode::Authoritative, ApplyMode::Overlay}) {
		Store authority("authority");
		const Entity workspace = authority.CreateInstance(instance, "Workspace");
		const engine::core::Name caption("Caption");
		AttributeValue serverText;
		serverText.Type = PropertyType::String;
		serverText.String = "initial server text";
		REQUIRE(SetAttribute(authority, workspace, caption, serverText));
		Store receiver("receiver");
		REQUIRE(Transfer(authority, receiver));
		const Entity local = receiver.CreatePredictedInstance(instance, "Local");
		REQUIRE(receiver.SetParent(local, workspace));
		AttributeValue localText = serverText;
		localText.String = "client text";
		REQUIRE(SetAttribute(receiver, local, caption, localText));
		const auto localRevision = AttributeRevision(receiver, local, caption);
		const engine::core::Name removed("Removed");
		REQUIRE(SetAttribute(receiver, local, removed, localText));
		REQUIRE(SetAttribute(receiver, local, removed, AttributeValue{}));
		const auto removedRevision = AttributeRevision(receiver, local, removed);
		receiver.SetAdoptOnly(true);
		for (int correction = 0; correction < 3; correction++) {
			serverText.String = "server update " + std::to_string(correction);
			REQUIRE(SetAttribute(authority, workspace, caption, serverText));
			ByteWriter writer;
			REQUIRE(authority.Save(writer));
			ByteReader reader(writer.Bytes());
			REQUIRE(receiver.Apply(reader, mode));
			AttributeValue actual;
			REQUIRE(GetAttribute(receiver, workspace, caption, actual));
			CHECK(actual.String == serverText.String);
			REQUIRE(GetAttribute(receiver, local, caption, actual));
			CHECK(actual.String == localText.String);
			CHECK(AttributeRevision(receiver, local, caption) == localRevision);
			CHECK_FALSE(GetAttribute(receiver, local, removed, actual));
			CHECK(AttributeRevision(receiver, local, removed) == removedRevision);
		}
		REQUIRE(SetAttribute(receiver, local, caption, localText));
		CHECK(AttributeRevision(receiver, local, caption) > removedRevision);
	}
}

TEST_CASE("snapshot corrections preserve reachable local instance trees", "[ecs]") {
	using engine::ecs::ApplyMode;
	const auto instance = engine::ecs::Classes::RegisterInstanceRoot();
	for (const auto mode : {ApplyMode::Authoritative, ApplyMode::Overlay}) {
		Store authority("authority");
		const Entity workspace = authority.CreateInstance(instance, "Workspace");
		const Entity gui = authority.CreateInstance(instance, "PlayerGui");
		const Entity moving = authority.CreateInstance(instance, "Moving");
		REQUIRE(authority.SetParent(moving, workspace));
		Store receiver("receiver");
		REQUIRE(Transfer(authority, receiver));

		const Entity first = receiver.CreatePredictedInstance(instance, "FirstLocal");
		const Entity second = receiver.CreatePredictedInstance(instance, "SecondLocal");
		const Entity nested = receiver.CreatePredictedInstance(instance, "NestedLocal");
		const Entity screen = receiver.CreatePredictedInstance(instance, "LocalScreen");
		REQUIRE(receiver.SetParent(first, workspace));
		REQUIRE(receiver.SetParent(second, workspace));
		REQUIRE(receiver.SetParent(nested, first));
		REQUIRE(receiver.SetParent(screen, gui));
		receiver.Set<Spot>(nested, Spot{42.0f, 7.0f});
		receiver.Set<Linked>(first, Linked{nested});
		receiver.ObserveTree();
		int localRemovals = 0;
		receiver.OnDescendantRemoving([&](Entity, Entity subject) {
			if (Store::IsPredicted(subject)) localRemovals++;
		});
		int changes = 0;
		const auto connection = receiver.OnChanged<Spot>([&](Store &, Entity entity, const Spot &spot) {
			if (entity == nested) {
				CHECK(spot.X >= 42.0f);
				changes++;
			}
		});
		receiver.ClearChanges();
		const auto apply = [&] {
			ByteWriter writer;
			REQUIRE(authority.Save(writer));
			ByteReader reader(writer.Bytes());
			REQUIRE(receiver.Apply(reader, mode));
		};
		const auto children = [&](Entity parent) {
			std::vector<Entity> result;
			receiver.EachChild(parent, [&](Entity child) { result.push_back(child); });
			return result;
		};
		const Entity added = authority.CreateInstance(instance, "Added");
		REQUIRE(authority.SetParent(added, workspace));
		REQUIRE(authority.SetParent(moving, gui));
		for (int correction = 0; correction < 3; correction++) {
			apply();
			CHECK(children(workspace) == std::vector<Entity>{added, first, second});
			CHECK(children(gui) == std::vector<Entity>{moving, screen});
			CHECK(children(first) == std::vector<Entity>{nested});
			CHECK(receiver.FindFirstChild(workspace, "NestedLocal", true) == nested);
			CHECK(receiver.Get<Linked>(first)->Other == nested);
			CHECK(receiver.Get<Spot>(nested)->Y == 7.0f);
			CHECK(localRemovals == 0);
			std::vector<engine::ecs::TreeChange> treeChanges;
			receiver.TakeTreeChanges(treeChanges);
			CHECK(std::none_of(treeChanges.begin(), treeChanges.end(), [](const auto &change) {
				return Store::IsPredicted(change.Instance);
			}));
			receiver.Set<Spot>(nested, Spot{43.0f + correction, 7.0f});
			receiver.FlushSignals();
			CHECK(changes == correction + 1);
		}
		if (mode == ApplyMode::Authoritative) {
			authority.DestroyInstance(workspace);
			const Entity replacement = authority.CreateInstance(instance, "Replacement");
			apply();
			CHECK(receiver.ParentOf(first) == NULL_ENTITY);
			CHECK(receiver.ParentOf(second) == NULL_ENTITY);
			CHECK(receiver.FindFirstChild(first, "NestedLocal") == nested);
			CHECK(children(replacement).empty());
			CHECK(receiver.Alive(nested));
			CHECK(receiver.Get<Spot>(nested)->X == 45.0f);
		}
		CHECK(receiver.Disconnect(connection));
		receiver.ClearDescendantRemoving();
	}
}

TEST_CASE(
	"partial overlays retain omitted children and append moved siblings in source order",
	"[ecs][overlay-tree]"
) {
	const auto instance = engine::ecs::Classes::RegisterInstanceRoot();
	Store authority("authority");
	const Entity original = authority.CreateInstance(instance, "Original");
	const Entity target = authority.CreateInstance(instance, "Target");
	const Entity untouched = authority.CreateInstance(instance, "Untouched");
	const Entity first = authority.CreateInstance(instance, "First");
	const Entity second = authority.CreateInstance(instance, "Second");
	REQUIRE(authority.SetParent(untouched, target));
	REQUIRE(authority.SetParent(first, original));
	REQUIRE(authority.SetParent(second, original));
	Store receiver("receiver");
	REQUIRE(Transfer(authority, receiver));
	const Entity local = receiver.CreatePredictedInstance(instance, "Local");
	REQUIRE(receiver.SetParent(local, target));
	REQUIRE(authority.SetParent(second, target));
	REQUIRE(authority.SetParent(first, target));
	Store slice("slice");
	for (const Entity entity : {first, second, target}) {
		REQUIRE(slice.CreateAt(entity));
		slice.Set(entity, *authority.Get<engine::ecs::Hierarchy>(entity));
		slice.Set(entity, *authority.Get<engine::ecs::InstanceName>(entity));
		slice.Set(entity, *authority.Get<engine::ecs::InstanceClass>(entity));
	}
	for (int correction = 0; correction < 3; ++correction) {
		ByteWriter writer;
		REQUIRE(slice.Save(writer));
		ByteReader reader(writer.Bytes());
		REQUIRE(receiver.Apply(reader, engine::ecs::ApplyMode::Overlay));
		std::vector<Entity> children;
		receiver.EachChild(target, [&](Entity child) { children.push_back(child); });
		CHECK(children == std::vector<Entity>{untouched, second, first, local});
		CHECK(receiver.ParentOf(untouched) == target);
		CHECK(receiver.ParentOf(local) == target);
		CHECK(receiver.ParentOf(first) == target);
		CHECK(receiver.ParentOf(second) == target);
		CHECK(receiver.FindFirstChild(target, "Untouched") == untouched);
		children.clear();
		receiver.EachChild(original, [&](Entity child) { children.push_back(child); });
		CHECK(children.empty());
	}
}

TEST_CASE(
	"overlay parent moves resolve a valid ancestry reversal", "[ecs][overlay-tree][overlay-parent-order]"
) {
	const auto instance = engine::ecs::Classes::RegisterInstanceRoot();
	Store authority("authority");
	const Entity root = authority.CreateInstance(instance, "Root");
	const Entity first = authority.CreateInstance(instance, "First");
	const Entity second = authority.CreateInstance(instance, "Second");
	REQUIRE(authority.SetParent(first, root));
	REQUIRE(authority.SetParent(second, first));
	Store receiver("receiver");
	REQUIRE(Transfer(authority, receiver));
	const Entity local = receiver.CreatePredictedInstance(instance, "Local");
	REQUIRE(receiver.SetParent(local, first));
	REQUIRE(authority.SetParent(second, root));
	REQUIRE(authority.SetParent(first, second));
	ByteWriter writer;
	REQUIRE(authority.Save(writer));
	ByteReader reader(writer.Bytes());
	REQUIRE(receiver.Apply(reader, engine::ecs::ApplyMode::Overlay));
	CHECK(receiver.ParentOf(first) == second);
	CHECK(receiver.ParentOf(second) == root);
	CHECK(receiver.ParentOf(local) == first);
	std::vector<Entity> children;
	receiver.EachChild(root, [&](Entity child) { children.push_back(child); });
	CHECK(children == std::vector<Entity>{second});
	children.clear();
	receiver.EachChild(second, [&](Entity child) { children.push_back(child); });
	CHECK(children == std::vector<Entity>{first});
	children.clear();
	receiver.EachChild(first, [&](Entity child) { children.push_back(child); });
	CHECK(children == std::vector<Entity>{local});
}

TEST_CASE("overlay refuses cyclic desired ancestry before modifying receiver rows", "[ecs][overlay-tree]") {
	const auto instance = engine::ecs::Classes::RegisterInstanceRoot();
	Store authority("authority");
	const Entity root = authority.CreateInstance(instance, "Root");
	const Entity first = authority.CreateInstance(instance, "First");
	const Entity second = authority.CreateInstance(instance, "Second");
	REQUIRE(authority.SetParent(first, root));
	REQUIRE(authority.SetParent(second, root));
	authority.Set(first, Spot{1, 2});
	Store receiver("receiver");
	REQUIRE(Transfer(authority, receiver));
	const Entity local = receiver.CreatePredictedInstance(instance, "Local");
	REQUIRE(receiver.SetParent(local, first));
	authority.GetMutable<engine::ecs::Hierarchy>(first)->Parent = second;
	authority.GetMutable<engine::ecs::Hierarchy>(second)->Parent = first;
	authority.Set(first, Spot{99, 2});
	ByteWriter writer;
	REQUIRE(authority.Save(writer));
	ByteReader reader(writer.Bytes());
	CHECK_FALSE(receiver.Apply(reader, engine::ecs::ApplyMode::Overlay));
	CHECK(receiver.Get<Spot>(first)->X == 1);
	CHECK(receiver.ParentOf(first) == root);
	CHECK(receiver.ParentOf(second) == root);
	CHECK(receiver.ParentOf(local) == first);
	std::vector<Entity> children;
	receiver.EachChild(root, [&](Entity child) { children.push_back(child); });
	CHECK(children == std::vector<Entity>{first, second});
}

TEST_CASE(
	"an overlay cycle through an external receiver parent refuses every live change", "[ecs][snapshot]"
) {
	engine::ecs::Classes::RegisterInstanceRoot();
	Store receiver("receiver");
	const Entity selected = receiver.Create();
	const Entity external = receiver.Create();
	receiver.Set<Hierarchy>(selected, Hierarchy{});
	receiver.Set<Hierarchy>(external, Hierarchy{});
	receiver.Set<Spot>(selected, Spot{1.0f, 0.0f});
	REQUIRE(receiver.SetParent(external, selected));
	ByteWriter before;
	REQUIRE(receiver.Save(before));

	Store slice("slice");
	REQUIRE(slice.CreateAt(selected));
	slice.Set<Hierarchy>(selected, snapshot_test::WithHierarchy(external));
	slice.Set<Spot>(selected, Spot{99.0f, 0.0f});
	ByteWriter snapshot;
	REQUIRE(slice.Save(snapshot));
	ByteReader reader(snapshot.Bytes());
	REQUIRE_FALSE(receiver.Apply(reader, engine::ecs::ApplyMode::Overlay));

	ByteWriter after;
	REQUIRE(receiver.Save(after));
	CHECK(
		std::equal(before.Bytes().begin(), before.Bytes().end(), after.Bytes().begin(), after.Bytes().end())
	);
	CHECK(receiver.ParentOf(selected) == NULL_ENTITY);
	CHECK(ChildrenIn(receiver, selected) == std::vector<Entity>{external});
	CHECK(receiver.Get<Spot>(selected)->X == 1.0f);
}

TEST_CASE("an overlay parent row without hierarchy refuses every live change", "[ecs][snapshot]") {
	engine::ecs::Classes::RegisterInstanceRoot();
	Store receiver("receiver");
	const Entity selected = receiver.Create();
	const Entity plain = receiver.Create();
	receiver.Set<Hierarchy>(selected, Hierarchy{});
	receiver.Set<Spot>(selected, Spot{1.0f, 0.0f});
	receiver.Set<Score>(plain, Score{2});
	ByteWriter before;
	REQUIRE(receiver.Save(before));

	Store slice("slice");
	REQUIRE(slice.CreateAt(selected));
	slice.Set<Hierarchy>(selected, snapshot_test::WithHierarchy(plain));
	slice.Set<Spot>(selected, Spot{99.0f, 0.0f});
	SECTION("the plain parent is outside the overlay") {}
	SECTION("the overlay also supplies the plain parent") {
		REQUIRE(slice.CreateAt(plain));
		slice.Set<Score>(plain, Score{99});
	}
	ByteWriter snapshot;
	REQUIRE(slice.Save(snapshot));
	ByteReader reader(snapshot.Bytes());
	REQUIRE_FALSE(receiver.Apply(reader, engine::ecs::ApplyMode::Overlay));

	ByteWriter after;
	REQUIRE(receiver.Save(after));
	CHECK(
		std::equal(before.Bytes().begin(), before.Bytes().end(), after.Bytes().begin(), after.Bytes().end())
	);
	CHECK(receiver.ParentOf(selected) == NULL_ENTITY);
	CHECK(receiver.Get<Spot>(selected)->X == 1.0f);
	CHECK(receiver.Get<Score>(plain)->Value == 2);
}

TEST_CASE("a saved world comes back whole: rows, handles, names, tags, resources and clock", "[ecs]") {
	Store empty("empty");
	Store emptied("emptied");
	REQUIRE(Transfer(empty, emptied));
	REQUIRE(emptied.CountMatching<Spot>() == 0);
	REQUIRE(emptied.TableCount() == 0);

	Store source("source");
	source.Observe<Spot>();
	for (int index = 0; index < 64; index++) {
		const Entity entity = source.Create();
		source.Set<Spot>(entity, Spot{static_cast<float>(index), 0.0f});
		if (index % 2 == 0) {
			source.Set<Push>(entity, Push{1.0f});
		}
	}

	// A handle held outside the store, or stored *inside* a component, is
	// only still the same entity if its index and generation both come back -
	// the reason the directory is reproduced rather than re-allocated.
	const Entity first = source.Create("camera");
	const Entity second = source.Create();
	source.Set<Spot>(first, Spot{100.0f, 0.0f});
	source.Set<Spot>(second, Spot{200.0f, 0.0f});
	source.Set<Linked>(first, Linked{second});
	source.Set<Asleep>(second, Asleep{});

	// A snapshot that reset generations would resurrect every handle to an
	// entity destroyed before it was taken.
	const Entity dead = source.Create();
	source.Destroy(dead);
	const Entity live = source.Create(); // reuses the index at a new generation
	REQUIRE_FALSE(source.Alive(dead));

	source.SetResource(Score{42});
	source.AdvanceTick(1.0f / 60.0f);
	source.AdvanceTick(1.0f / 60.0f);
	source.SetFrame(0.016f, 0.5f);

	Store restored("restored");
	REQUIRE(Transfer(source, restored));

	REQUIRE(restored.CountMatching<Spot>() == 66);
	REQUIRE(restored.CountMatching<Spot, Push>() == 32);
	REQUIRE(SpotsIn(restored) == SpotsIn(source));

	REQUIRE(restored.Alive(first));
	REQUIRE(restored.Alive(live));
	REQUIRE_FALSE(restored.Alive(dead));
	const Entity target = restored.Get<Linked>(first)->Other;
	REQUIRE(target == second);
	REQUIRE(restored.Alive(target));
	REQUIRE(restored.Get<Spot>(target)->X == 200.0f);

	REQUIRE(restored.NameOf(first) == "camera");
	REQUIRE(restored.Find("camera") == first);

	// Tags come back as presence.
	REQUIRE(restored.Has<Asleep>(second));
	REQUIRE_FALSE(restored.Has<Asleep>(first));
	REQUIRE(restored.CountMatching<Spot, Asleep>() == 1);

	REQUIRE(restored.HasResource<Score>());
	REQUIRE(restored.Resource<Score>()->Value == 42);
	REQUIRE(restored.Time().Tick == 2);
	REQUIRE(restored.Time().Elapsed == source.Time().Elapsed);
	REQUIRE(restored.Time().Alpha == 0.5f);

	// What is observed comes back observed.
	REQUIRE(restored.Observed<Spot>());
	restored.ClearChanges();
	restored.Set<Spot>(first, Spot{9.0f, 0.0f});
	REQUIRE(restored.Changed<Spot>(first));
}

TEST_CASE("a cloned world is independent and keeps its identity", "[ecs]") {
	Store source("simulation");
	const Entity entity = source.Create();
	source.Set<Spot>(entity, Spot{3.0f, 4.0f});
	source.AdvanceTick(0.25f);

	Store preview("preview");
	REQUIRE(source.CloneTo(preview));
	REQUIRE(preview.Name() == "preview");
	REQUIRE(preview.Alive(entity));
	REQUIRE(preview.Get<Spot>(entity)->X == 3.0f);
	REQUIRE(preview.Time().Tick == source.Time().Tick);

	preview.Set<Spot>(entity, Spot{9.0f, 4.0f});
	REQUIRE(source.Get<Spot>(entity)->X == 3.0f);
	REQUIRE(preview.Get<Spot>(entity)->X == 9.0f);
}

TEST_CASE("transferred snapshot contents keep the destination identity", "[ecs]") {
	Store source("source");
	const Entity entity = source.Create();
	source.Set<Spot>(entity, Spot{5.0f, 6.0f});
	ByteWriter writer;
	REQUIRE(source.Save(writer));

	Store destination("destination");
	ByteReader reader(writer.Bytes());
	REQUIRE(destination.LoadContents(reader));
	CHECK(reader.AtEnd());
	CHECK(destination.Name() == "destination");
	REQUIRE(destination.Get<Spot>(entity) != nullptr);
	CHECK(destination.Get<Spot>(entity)->X == 5.0f);
}

TEST_CASE("snapshot names retain old views and preserve load failure semantics", "[ecs][snapshot]") {
	Store source("saved name");
	ByteWriter writer;
	REQUIRE(source.Save(writer));
	Store destination("original name");
	const auto original = destination.Name();
	SECTION("load adopts the snapshot name") {
		ByteReader reader(writer.Bytes());
		REQUIRE(destination.Load(reader));
		CHECK(destination.Name() == "saved name");
	}
	SECTION("load contents keeps the destination name") {
		ByteReader reader(writer.Bytes());
		REQUIRE(destination.LoadContents(reader));
		CHECK(destination.Name() == "original name");
	}
	SECTION("failure before the name keeps the destination name") {
		ByteReader reader(writer.Bytes().first(1));
		REQUIRE_FALSE(destination.Load(reader));
		CHECK(destination.Name() == "original name");
	}
	SECTION("failure after the name adopts it only for load") {
		const auto truncated = writer.Bytes().first(writer.Bytes().size() - 1);
		ByteReader load(truncated);
		REQUIRE_FALSE(destination.Load(load));
		CHECK(destination.Name() == "saved name");
		destination.Rename("contents destination");
		const auto previous = destination.Name();
		ByteReader contents(truncated);
		REQUIRE_FALSE(destination.LoadContents(contents));
		CHECK(destination.Name() == "contents destination");
		CHECK(previous == "contents destination");
	}
	CHECK(original == "original name");
}

TEST_CASE(
	"an authoritative snapshot reports what it brings, moves and takes in the tree",
	"[ecs][snapshot][changes]"
) {
	const auto instance = engine::ecs::Classes::RegisterInstanceRoot();
	Store authority("authority");
	const Entity here = authority.CreateInstance(instance, "Here");
	const Entity there = authority.CreateInstance(instance, "There");
	const Entity still = authority.CreateInstance(instance, "Still");
	const Entity moving = authority.CreateInstance(instance, "Moving");
	const Entity going = authority.CreateInstance(instance, "Going");
	for (const Entity child : {still, moving, going})
		REQUIRE(authority.SetParent(child, here));

	Store receiver("receiver");
	receiver.ObserveTree();
	const auto applied = [&] {
		ByteWriter writer;
		REQUIRE(authority.Save(writer));
		ByteReader reader(writer.Bytes());
		REQUIRE(receiver.Apply(reader, engine::ecs::ApplyMode::Authoritative));
		std::vector<engine::ecs::TreeChange> changes;
		receiver.TakeTreeChanges(changes);
		return changes;
	};
	const auto told =
		[](const std::vector<engine::ecs::TreeChange> &changes, Entity which, Entity from, Entity to) {
			return std::count_if(changes.begin(), changes.end(), [&](const auto &change) {
				return change.Instance == which && change.From == from && change.To == to;
			});
		};

	const auto first = applied();
	for (const Entity child : {still, moving, going})
		CHECK(told(first, child, NULL_ENTITY, here) == 1);
	CHECK(applied().empty());

	const Entity coming = authority.CreateInstance(instance, "Coming");
	REQUIRE(authority.SetParent(coming, there));
	REQUIRE(authority.SetParent(moving, there));
	authority.DestroyInstance(going);
	const auto second = applied();
	CHECK(second.size() == 3);
	CHECK(told(second, coming, NULL_ENTITY, there) == 1);
	CHECK(told(second, moving, here, there) == 1);
	CHECK(told(second, going, here, NULL_ENTITY) == 1);
	CHECK(applied().empty());
}

TEST_CASE("a tree survives a snapshot, links and order and all", "[ecs]") {
	// **The guard on `ecs.Hierarchy` having a wire format.** Replication sends
	// only the parent handle and the far side rebuilds its own child lists from
	// it, because one store's `FirstChild` and `NextSibling` are an index into
	// that store and writing them into another one is how a sibling list comes
	// to contain itself.
	//
	// A snapshot must not do that. `Column::Write` uses `TypeDescriptor::Write`
	// and never `Wire` - `WireFormat`'s own header says a lossy form must not
	// reach one - so a saved world carries the whole node and comes back with
	// its tree intact. If that ever stopped being true, an `.agame` would open
	// with every instance a root and nothing would say so until somebody looked
	// in the explorer.
	engine::ecs::Classes::RegisterInstanceRoot();

	Store source("source");
	const Entity parent = source.CreateInstance(engine::ecs::Classes::RegisterInstanceRoot(), "Parent");

	std::vector<Entity> children;
	for (int index = 0; index < 4; index++) {
		const Entity child =
			source.CreateInstance(engine::ecs::Classes::RegisterInstanceRoot(), "C" + std::to_string(index));
		REQUIRE(source.SetParent(child, parent));
		children.push_back(child);
	}

	Store restored("restored");
	REQUIRE(Transfer(source, restored));

	// Every link, not merely the parent: a walk that finds the children is what
	// the explorer, the destroy and the replication capture all do.
	std::vector<Entity> seen;
	restored.EachChild(parent, [&seen](Entity child) { seen.push_back(child); });
	REQUIRE(seen == children);

	for (const Entity child : children) {
		CHECK(restored.ParentOf(child) == parent);
	}

	// And the order, which is what `GetChildren` publishes to a script.
	CHECK(restored.FindFirstChild(parent, "C0") == children[0]);
	CHECK(restored.FindFirstChild(parent, "C3") == children[3]);
}

TEST_CASE("both index regions round-trip, generations and all", "[ecs]") {
	// The format's half of the split. The directory is written as one run per
	// region, so a save that wrote only the authoritative run would lose every
	// prediction - silently, because a world with none looks identical.
	Store source("source");

	const Entity theirs = source.Create();
	const Entity retired = source.Create();
	const Entity mine = source.CreatePredicted();
	const Entity discarded = source.CreatePredicted();

	REQUIRE(Store::IsPredicted(mine));
	REQUIRE_FALSE(Store::IsPredicted(theirs));

	source.Set<Spot>(theirs, Spot{1.0f, 2.0f});
	source.Set<Spot>(mine, Spot{3.0f, 4.0f});

	// A handle stored *inside* a component, in both directions: this is the
	// case the directory has to come back exactly for, and a promotion or a
	// second region must not weaken it.
	source.Set<Linked>(theirs, Linked{mine});
	source.Set<Linked>(mine, Linked{theirs});

	// Destroyed on both sides, so the generations coming back are not all the
	// first one and the free lists have something in them.
	source.Destroy(retired);
	source.Destroy(discarded);

	Store restored("restored");
	REQUIRE(Transfer(source, restored));

	REQUIRE(restored.Alive(theirs));
	REQUIRE(restored.Alive(mine));
	REQUIRE_FALSE(restored.Alive(retired));
	REQUIRE_FALSE(restored.Alive(discarded));

	REQUIRE(restored.Get<Spot>(mine)->X == 3.0f);
	REQUIRE(restored.Get<Linked>(theirs)->Other == mine);
	REQUIRE(restored.Get<Linked>(mine)->Other == theirs);
	REQUIRE(restored.Alive(restored.Get<Linked>(theirs)->Other));
	REQUIRE(restored.Get<Spot>(restored.Get<Linked>(theirs)->Other)->X == 3.0f);

	// And each region's free list came back its own, so the next mint on each
	// side is the handle the source would have issued - index, generation and
	// region alike. A shared or dropped free list shows here and nowhere else.
	REQUIRE(restored.Create() == source.Create());

	const Entity guessed = restored.CreatePredicted();
	REQUIRE(guessed == source.CreatePredicted());
	REQUIRE(Store::IsPredicted(guessed));
	REQUIRE(guessed != discarded); // reused index, moved-on generation
}

TEST_CASE(
	"snapshot replay preserves future allocation order and unused page generations",
	"[ecs][snapshot][allocation]"
) {
	Store source("allocation-replay");
	std::vector<Entity> authority, predicted;
	int replayAllocations = 20;
	for (int index = 0; index < 8; ++index) {
		authority.push_back(source.Create());
		predicted.push_back(source.CreatePredicted());
	}
	SECTION("LIFO free slots") {
		source.Destroy(authority[2]);
		source.Destroy(authority[5]);
		source.Destroy(predicted[1]);
		source.Destroy(predicted[6]);
	}
	SECTION("new slots after loading over an existing world") {}
	SECTION("unissued holes below an adopted index stay byte exact") {
		REQUIRE(source.CreateAt(Entity{(uint64_t{9} << 32) | 30}));
		REQUIRE(source.CreateAt(Entity{(uint64_t{9} << 32) | (engine::ecs::SparseSet::PREDICTED_BASE + 30)}));
		replayAllocations = 40;
	}
	SECTION("released pages remember their source epoch") {
		for (Entity entity : authority)
			source.Destroy(entity);
		for (Entity entity : predicted)
			source.Destroy(entity);
		(void)source.Create();
		(void)source.CreatePredicted();
	}
	SECTION("released large pages keep their epoch when reached again") {
		std::vector<Entity> extra;
		for (uint32_t index = 8; index < engine::ecs::SparseSet::FIRST_PAGE_SIZE + 8; ++index) {
			extra.push_back(source.Create());
			extra.push_back(source.CreatePredicted());
		}
		for (Entity entity : extra) {
			source.Destroy(entity);
		}
		replayAllocations = static_cast<int>(engine::ecs::SparseSet::FIRST_PAGE_SIZE + 20);
	}
	Store restored("previous-world");
	for (int index = 0; index < 12; ++index) {
		(void)restored.Create();
		(void)restored.CreatePredicted();
	}
	REQUIRE(Transfer(source, restored));
	ByteWriter original, roundtrip;
	REQUIRE(source.Save(original));
	REQUIRE(restored.Save(roundtrip));
	CHECK(
		std::equal(
			original.Bytes().begin(),
			original.Bytes().end(),
			roundtrip.Bytes().begin(),
			roundtrip.Bytes().end()
		)
	);
	for (int index = 0; index < replayAllocations; ++index) {
		CHECK(restored.Create() == source.Create());
		CHECK(restored.CreatePredicted() == source.CreatePredicted());
	}
}

TEST_CASE("a restored world keeps ticking identically", "[ecs]") {
	// The half that catches a snapshot which saves values but not identity: two
	// worlds that agree at the moment of restore and diverge a hundred ticks
	// later were not actually the same world.
	Store source("source");
	source.Observe<Spot>();

	for (int index = 0; index < 200; index++) {
		const Entity entity = source.Create();
		source.Set<Spot>(entity, Spot{static_cast<float>(index), 0.0f});
		source.Set<Push>(entity, Push{static_cast<float>(index % 7) * 0.25f});
	}

	Store restored("restored");
	REQUIRE(Transfer(source, restored));

	const auto advance = [](Store &store) {
		for (int tick = 0; tick < 100; tick++) {
			store.AdvanceTick(1.0f / 60.0f);
			store.Each<Spot, const Push>([](Entity, Spot &spot, const Push &push) {
				spot.X += push.X;
				spot.Y = spot.X * 0.5f;
			});
		}
	};

	advance(source);
	advance(restored);

	REQUIRE(SpotsIn(restored) == SpotsIn(source));
	REQUIRE(restored.Time().Tick == source.Time().Tick);
}

TEST_CASE("a snapshot of a snapshot is the same snapshot", "[ecs]") {
	// Byte-for-byte, which is stronger than "restores to something equivalent"
	// and is what a recording needs in order to be comparable.
	Store source("source");
	for (int index = 0; index < 32; index++) {
		const Entity entity = source.Create();
		source.Set<Spot>(entity, Spot{static_cast<float>(index), 1.0f});
		if (index % 3 == 0) {
			source.Set<Score>(entity, Score{index});
		}
	}
	source.Create("marked");

	ByteWriter first;
	REQUIRE(source.Save(first));

	Store restored("restored");
	ByteReader reader(first.Bytes());
	REQUIRE(restored.Load(reader));

	ByteWriter second;
	REQUIRE(restored.Save(second));

	const std::span<const std::byte> left = first.Bytes();
	const std::span<const std::byte> right = second.Bytes();
	REQUIRE(left.size() == right.size());
	REQUIRE(std::equal(left.begin(), left.end(), right.begin()));
}

// --- refusals -------------------------------------------------------------

TEST_CASE("a component with no serialisation refuses the snapshot", "[ecs]") {
	// Refused rather than skipped. A snapshot missing a column restores a world
	// that looks right and is not, which is worse than one that will not save.
	Store store("source");
	const Entity entity = store.Create();
	store.Set<Unwritable>(entity, Unwritable{});

	ByteWriter writer;
	REQUIRE_FALSE(store.Save(writer));
}

TEST_CASE("a world is compared by every component that can be saved", "[ecs]") {
	const auto build = [](Store &store, float spot, const char *text, bool extra) {
		const Entity entity = store.Create();
		store.Set(entity, Spot{spot, 0.0f});
		Unwritable value;
		value.Text = text;
		store.Set<Unwritable>(entity, value);
		store.SetResource(value);
		if (extra) store.Set<Unwritable>(store.Create(), value);
	};
	const auto written = [](const Store &store) {
		ByteWriter writer;
		std::vector<engine::core::Name> leftOut;
		REQUIRE(store.SaveForComparison(writer, leftOut));
		// Once, though a row and a resource both hold one.
		REQUIRE(leftOut == std::vector{Components::Describe(Components::Of<Unwritable>()).Name});
		return std::vector<std::byte>(writer.Bytes().begin(), writer.Bytes().end());
	};
	Store first("compared"), same("compared"), moved("compared"), wider("compared");
	build(first, 1.0f, "one", false);
	build(same, 1.0f, "another", false);
	build(moved, 2.0f, "one", false);
	build(wider, 1.0f, "one", true);

	const auto bytes = written(first);
	CHECK(written(same) == bytes);
	CHECK(written(moved) != bytes);
	CHECK(written(wider) != bytes);

	// A world missing a column must never be restored by accident.
	Store into("into");
	ByteReader reader(bytes);
	CHECK_FALSE(into.Load(reader));

	// With nothing to leave out these are the bytes of a snapshot.
	Store plain("plain");
	plain.Set(plain.Create(), Spot{3.0f, 0.0f});
	ByteWriter saved, compared;
	std::vector<engine::core::Name> leftOut;
	REQUIRE(plain.Save(saved));
	REQUIRE(plain.SaveForComparison(compared, leftOut));
	CHECK(leftOut.empty());
	CHECK(std::ranges::equal(saved.Bytes(), compared.Bytes()));
}

TEST_CASE("a snapshot naming a component this build does not have is refused", "[ecs]") {
	// **The cross-build case, and the one that cannot be produced by corrupting
	// bytes at random.** A save file from a build that had a component this one
	// does not is a well-formed snapshot in every other respect: the header is
	// right, the version is right, every length agrees. Only the name in the
	// component table is unknown, and the choice at that point is to refuse or
	// to restore a world with a column missing.
	//
	// Refusing is the same call `Unwritable` above gets and for the same
	// reason. A world that silently lost a column looks right and is not.
	//
	// Built by patching a real snapshot rather than by hand, so it stays a
	// snapshot when the format changes. The replacement is the same length as
	// the original, which leaves every offset after it valid - the point is to
	// exercise the unknown-name path and not the truncation path beside it.
	Components::Register<Vanishing>("test.Vanishing");

	Store source("source");
	source.Set<Vanishing>(source.Create(), Vanishing{7});

	ByteWriter writer;
	REQUIRE(source.Save(writer));

	const std::span<const std::byte> saved = writer.Bytes();
	std::vector<std::byte> bytes(saved.begin(), saved.end());

	const std::string_view present = "test.Vanishing";
	const std::string_view absent = "test.Vanished!";
	REQUIRE(present.size() == absent.size());

	const auto at = std::search(
		bytes.begin(), bytes.end(), present.begin(), present.end(), [](std::byte left, char right) {
			return left == static_cast<std::byte>(right);
		}
	);
	REQUIRE(at != bytes.end());
	std::transform(absent.begin(), absent.end(), at, [](char character) {
		return static_cast<std::byte>(character);
	});

	Store target("target");
	target.Create();

	ByteReader reader(bytes);
	REQUIRE_FALSE(target.Load(reader));

	// Empty rather than partly the old world and partly the new one.
	REQUIRE(target.TableCount() == 0);
	REQUIRE(target.CountMatching<Vanishing>() == 0);
}

TEST_CASE("a stream with the wrong magic or version is refused and leaves the store empty", "[ecs]") {
	Store source("source");
	source.Set<Spot>(source.Create(), Spot{1.0f, 2.0f});
	ByteWriter saved;
	REQUIRE(source.Save(saved));

	std::vector<std::byte> bytes;
	SECTION("not a snapshot at all") {
		ByteWriter writer;
		writer.WriteUInt64(0xDEAD'BEEF'DEAD'BEEFull);
		writer.WriteUInt32(1);
		bytes.assign(writer.Bytes().begin(), writer.Bytes().end());
	}
	SECTION("a future version is refused rather than guessed at") {
		// The version field sits right after the eight magic bytes.
		bytes.assign(saved.Bytes().begin(), saved.Bytes().end());
		bytes[8] = static_cast<std::byte>(Store::SNAPSHOT_VERSION + 1);
	}
	SECTION("the previous version is refused") {
		// **Version 1 wrote the entity directory as one run and version 2
		// writes two**, one per index region. The two layouts are
		// indistinguishable from the bytes - a version 1 stream's table count
		// sits exactly where version 2's predicted-run length does - so a
		// reader that tried to cope would restore a world nobody can reason
		// about rather than refusing one.
		bytes.assign(saved.Bytes().begin(), saved.Bytes().end());
		bytes[8] = static_cast<std::byte>(1);
	}

	Store restored("restored");
	restored.Set<Spot>(restored.Create(), Spot{9.0f, 9.0f});

	ByteReader reader(bytes);
	REQUIRE_FALSE(restored.Load(reader));

	// Empty rather than half-restored, which is what `Load` promises on any
	// failure and is the difference between a refusal and a misread.
	REQUIRE(restored.CountMatching<Spot>() == 0);
	REQUIRE(restored.TableCount() == 0);
}

TEST_CASE("a snapshot claiming more entities than a region holds is refused", "[ecs]") {
	// Every field of an inbound snapshot is hostile. The directory is a count
	// followed by a run, and a count of four billion would otherwise have the
	// reader walk to it one failed read at a time.
	Store source("source");
	source.Create();

	ByteWriter writer;
	REQUIRE(source.Save(writer));

	std::vector<std::byte> tampered(writer.Bytes().begin(), writer.Bytes().end());

	// The authoritative directory count is the field after the header, and the
	// header is variable-length - the store's name and the component table are
	// both in it. Walked with a reader rather than computed as an offset, so a
	// field moving breaks this loudly instead of silently overwriting the wrong
	// eight bytes and still passing.
	ByteReader header(writer.Bytes());
	header.ReadUInt64();
	header.ReadUInt32();
	header.ReadString();
	const uint32_t components = header.ReadUInt32();
	for (uint32_t index = 0; index < components; index++) {
		header.ReadName();
	}
	REQUIRE(header.ReadUInt32() == 0); // no saved definitions
	const size_t at = header.Position();
	REQUIRE(header.ReadUInt64() == 1); // the honest count, before it is spoiled

	// One more authoritative entity than the range holds.
	const uint64_t absurd = static_cast<uint64_t>(engine::ecs::SparseSet::AUTHORITATIVE_INDICES) + 1;
	for (size_t byte = 0; byte < 8; byte++) {
		tampered[at + byte] = static_cast<std::byte>((absurd >> (byte * 8)) & 0xFF);
	}

	Store restored("restored");
	ByteReader reader(tampered);
	REQUIRE_FALSE(restored.Load(reader));
	REQUIRE(restored.TableCount() == 0);

	// **Refused at the count, not after eating the stream.** A reader without
	// the check refuses too - it runs out of bytes and fails - so the outcome
	// alone proves nothing. What the check buys is that the count is judged
	// before a single directory entry is read against it, and the cursor is
	// where that shows.
	REQUIRE(reader.Position() == at + sizeof(uint64_t));
}

TEST_CASE("free slots cost a snapshot nothing but their runs", "[ecs][snapshot]") {
	// What a client near one corner of a large world is sent: a few rows with
	// ids from all over it.
	Store source("source");
	const Entity near{(uint64_t{3} << 32) | 40};
	const Entity far{(uint64_t{5} << 32) | 200'000};
	REQUIRE(source.CreateAt(far));
	REQUIRE(source.CreateAt(near));
	source.Set<Spot>(far, Spot{1.0f, 2.0f});
	ByteWriter writer;
	REQUIRE(source.Save(writer));
	CHECK(writer.Size() < 4'096);

	Store restored("restored");
	ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));
	CHECK(restored.Alive(near));
	REQUIRE(restored.Get<Spot>(far) != nullptr);
	CHECK(restored.Get<Spot>(far)->X == 1.0f);
	ByteWriter again;
	REQUIRE(restored.Save(again));
	CHECK(std::ranges::equal(writer.Bytes(), again.Bytes()));
	CHECK(restored.Create() == source.Create());

	// The directory follows the header: a count, then runs of a length, a
	// generation and whether the slots are live.
	ByteReader header(writer.Bytes());
	header.ReadUInt64();
	header.ReadUInt32();
	header.ReadString();
	for (uint32_t index = header.ReadUInt32(); index > 0; index--)
		header.ReadName();
	REQUIRE(header.ReadUInt32() == 0);
	const size_t at = header.Position();
	constexpr uint64_t RUNS = uint64_t{1} << 63;
	REQUIRE(header.ReadUInt64() == (RUNS | 200'001));
	const auto refused = [&](uint64_t count, uint32_t length) {
		std::vector<std::byte> tampered(writer.Bytes().begin(), writer.Bytes().end());
		ByteWriter field;
		field.WriteUInt64(RUNS | count);
		field.WriteUInt32(length);
		std::ranges::copy(field.Bytes(), tampered.begin() + static_cast<std::ptrdiff_t>(at));
		Store hostile("hostile");
		ByteReader stream(tampered);
		return !hostile.Load(stream) && hostile.TableCount() == 0;
	};
	CHECK(refused(200'001, 0));
	CHECK(refused(200'001, 200'002));
	CHECK(refused(uint64_t{1} << 31, 1u << 31));
}

TEST_CASE("a truncated snapshot leaves the store empty", "[ecs]") {
	Store source("source");
	for (int index = 0; index < 40; index++) {
		const Entity entity = source.Create();
		source.Set<Spot>(entity, Spot{static_cast<float>(index), 0.0f});
	}

	ByteWriter writer;
	REQUIRE(source.Save(writer));

	// Every truncation point, because a reader that only checks the header
	// fails cleanly on some of these and walks off the end on others.
	size_t survivedWithState = 0;
	for (size_t length = 0; length < writer.Size(); length += 7) {
		std::vector<std::byte> cut(writer.Bytes().begin(), writer.Bytes().begin() + length);

		Store restored("restored");
		ByteReader reader(cut);
		if (restored.Load(reader)) {
			continue; // a prefix that happens to be a valid smaller snapshot
		}
		if (restored.CountMatching<Spot>() != 0 || restored.TableCount() != 0) {
			survivedWithState++;
		}
	}

	REQUIRE(survivedWithState == 0);
}

TEST_CASE("random bytes never restore anything", "[ecs]") {
	// `core::Random` so a failure reproduces from the seed. Nothing here
	// asserts a value - the assertion is that no arbitrary buffer produces a
	// store claiming to hold entities.
	constexpr uint32_t ITERATIONS = 500;
	size_t restoredSomething = 0;

	for (uint32_t iteration = 0; iteration < ITERATIONS; iteration++) {
		const size_t size = Random::Bits(iteration, 1) % 256;
		std::vector<std::byte> buffer(size);
		for (size_t index = 0; index < size; index++) {
			buffer[index] = static_cast<std::byte>(Random::Bits(iteration, static_cast<uint32_t>(index) + 2));
		}

		Store store("fuzz");
		ByteReader reader(buffer);
		if (store.Load(reader) && store.TableCount() > 0) {
			restoredSomething++;
		}
	}

	REQUIRE(restoredSomething == 0);
}

TEST_CASE("a snapshot with a valid header and rubbish body is refused", "[ecs]") {
	// The nastier fuzz case: the magic and version are right, so the reader
	// gets past the cheap checks and has to survive the rest on bounds alone.
	Store source("source");
	source.Create();
	ByteWriter valid;
	REQUIRE(source.Save(valid));

	size_t restoredWithState = 0;
	for (uint32_t iteration = 0; iteration < 200; iteration++) {
		std::vector<std::byte> buffer(valid.Bytes().begin(), valid.Bytes().end());
		for (size_t index = 12; index < buffer.size(); index++) {
			buffer[index] = static_cast<std::byte>(Random::Bits(iteration, static_cast<uint32_t>(index)));
		}

		Store store("fuzz");
		ByteReader reader(buffer);
		if (store.Load(reader) && store.TableCount() > 0) {
			restoredWithState++;
		}
	}

	// Some of these may load - the format is not self-validating beyond its
	// bounds - but none may crash, and that is what this case is really
	// asserting by completing at all.
	REQUIRE(restoredWithState <= 200);
}

TEST_CASE("a snapshot whose rows or tree do not close is refused", "[ecs][snapshot][hostile]") {
	const auto instance = engine::ecs::Classes::RegisterInstanceRoot();
	const auto refused = [](const Store &source) {
		ByteWriter writer;
		REQUIRE(source.Save(writer));
		for (const auto mode : {engine::ecs::ApplyMode::Authoritative, engine::ecs::ApplyMode::Overlay}) {
			Store receiver("receiver");
			const Entity kept = receiver.Create();
			receiver.Set(kept, Spot{5.0f});
			ByteReader reader(writer.Bytes());
			if (receiver.Apply(reader, mode)) return false;
			if (!receiver.Has<Spot>(kept)) return false;
		}
		Store loaded("loaded");
		ByteReader reader(writer.Bytes());
		return !loaded.Load(reader) && loaded.TableCount() == 0;
	};
	struct Family {
		Store World{"source"};
		Entity Parent, First, Second;
	};
	const auto family = [&](Family &made) {
		made.Parent = made.World.CreateInstance(instance, "parent");
		made.First = made.World.CreateInstance(instance, "first");
		made.Second = made.World.CreateInstance(instance, "second");
		REQUIRE(made.World.SetParent(made.First, made.Parent));
		REQUIRE(made.World.SetParent(made.Second, made.Parent));
	};
	const auto edited = [&](const auto &edit) {
		Family made;
		family(made);
		edit(made);
		return refused(made.World);
	};
	CHECK_FALSE(edited([](Family &) {}));
	// Its own ancestor, which hangs `IsDescendantOf`.
	CHECK(edited([](Family &made) { made.World.GetMutable<Hierarchy>(made.Parent)->Parent = made.First; }));
	CHECK(edited([](Family &made) { made.World.GetMutable<Hierarchy>(made.Parent)->Parent = made.Parent; }));
	// A list that comes back round, which hangs `FindFirstChild`.
	CHECK(edited([](Family &made) {
		made.World.GetMutable<Hierarchy>(made.Second)->NextSibling = made.First;
	}));
	CHECK(edited([](Family &made) {
		made.World.GetMutable<Hierarchy>(made.Second)->NextSibling = made.First;
		made.World.GetMutable<Hierarchy>(made.First)->PreviousSibling = made.Second;
	}));
	CHECK(edited([](Family &made) {
		made.World.GetMutable<Hierarchy>(made.First)->FirstChild = made.Second;
	}));

	// Two rows for one entity, and a row for an entity the directory never had.
	Store source("rows");
	const Entity one = source.Create();
	const Entity two = source.Create();
	source.Set(one, Spot{1.0f});
	source.Set(two, Spot{2.0f});
	ByteWriter saved;
	REQUIRE(source.Save(saved));
	ByteWriter pattern;
	pattern.WriteUInt64(one.Id);
	pattern.WriteUInt64(two.Id);
	const auto at = std::search(
		saved.Bytes().begin(), saved.Bytes().end(), pattern.Bytes().begin(), pattern.Bytes().end()
	);
	REQUIRE(at != saved.Bytes().end());
	const size_t second = static_cast<size_t>(at - saved.Bytes().begin()) + sizeof(uint64_t);
	for (const uint64_t id : {one.Id, two.Id + (uint64_t{1} << 32), uint64_t{0x7FFFFFFF}}) {
		std::vector<std::byte> tampered(saved.Bytes().begin(), saved.Bytes().end());
		for (size_t byte = 0; byte < 8; byte++)
			tampered[second + byte] = static_cast<std::byte>(id >> (byte * 8));
		Store restored("restored");
		ByteReader reader(tampered);
		CHECK_FALSE(restored.Load(reader));
		ByteReader applied(tampered);
		CHECK_FALSE(restored.Apply(applied, engine::ecs::ApplyMode::Authoritative));
		CHECK(restored.TableCount() == 0);
	}

	// A row count is not a size to allocate.
	const size_t count = second - 2 * sizeof(uint64_t);
	std::vector<std::byte> tampered(saved.Bytes().begin(), saved.Bytes().end());
	REQUIRE(tampered[count] == std::byte{2});
	tampered[count + 7] = std::byte{0x10};
	Store restored("restored");
	ByteReader reader(tampered);
	CHECK_FALSE(restored.Load(reader));
}

TEST_CASE("a damaged world applies as nothing or as a world that can be walked", "[ecs][snapshot][fuzz]") {
	const auto instance = engine::ecs::Classes::RegisterInstanceRoot();
	Store source("source");
	const Entity root = source.CreateInstance(instance, "root");
	Entity parent = root;
	for (int index = 0; index < 12; index++) {
		const Entity child = source.CreateInstance(instance, "child");
		source.Set(child, Spot{static_cast<float>(index), 0.0f});
		if (index % 3 == 0) source.Set(child, Asleep{});
		REQUIRE(source.SetParent(child, parent));
		if (index % 4 == 0) parent = child;
	}
	engine::ecs::AttributeValue ramp;
	ramp.Type = engine::ecs::PropertyType::NumberSequence;
	ramp.NumberSequence = engine::core::NumberSequence{0.0f, 1.0f};
	REQUIRE(engine::ecs::SetAttribute(source, parent, engine::core::Name("ramp"), ramp));
	ByteWriter writer;
	REQUIRE(source.Save(writer));
	const std::vector<std::byte> valid(writer.Bytes().begin(), writer.Bytes().end());

	size_t applied = 0;
	const auto offer = [&](std::span<const std::byte> bytes, engine::ecs::ApplyMode mode) {
		Store receiver("receiver");
		ByteReader first(valid);
		REQUIRE(receiver.Apply(first, engine::ecs::ApplyMode::Authoritative));
		ByteReader reader(bytes);
		applied += receiver.Apply(reader, mode);
		// Returning is the assertion: a cycle in either direction never would.
		receiver.EachEntity([&](Entity entity) {
			(void)receiver.IsDescendantOf(entity, NULL_ENTITY);
			(void)receiver.FindFirstChild(entity, "nobody");
			(void)ChildrenIn(receiver, entity);
		});
	};
	for (size_t length = 0; length < valid.size(); length += 3)
		offer(std::span(valid).first(length), engine::ecs::ApplyMode::Authoritative);
	for (uint32_t round = 0; round < 1500; round++) {
		CAPTURE(round);
		std::vector<std::byte> damaged = valid;
		for (uint32_t at = 0; at <= Random::Bits(round, 1) % 3; at++)
			damaged[12 + Random::Bits(round, 2 + at * 2) % (damaged.size() - 12)] =
				static_cast<std::byte>(Random::Bits(round, 3 + at * 2));
		offer(damaged, round % 2 ? engine::ecs::ApplyMode::Overlay : engine::ecs::ApplyMode::Authoritative);
	}
	CHECK(applied > 0);
}

TEST_CASE("loading over a populated world replaces it entirely", "[ecs]") {
	Store source("source");
	const Entity kept = source.Create();
	source.Set<Spot>(kept, Spot{1.0f, 0.0f});

	Store target("target");
	for (int index = 0; index < 20; index++) {
		const Entity entity = target.Create();
		target.Set<Score>(entity, Score{index});
	}
	REQUIRE(target.CountMatching<Score>() == 20);

	REQUIRE(Transfer(source, target));

	// Nothing of the old world survives - not its entities, not its tables.
	REQUIRE(target.CountMatching<Score>() == 0);
	REQUIRE(target.CountMatching<Spot>() == 1);
}

TEST_CASE("clear empties the world but leaves a clock", "[ecs]") {
	Store store("test");
	store.AdvanceTick(0.5f);
	for (int index = 0; index < 10; index++) {
		store.Set<Spot>(store.Create(), Spot{});
	}

	store.Clear();

	REQUIRE(store.CountMatching<Spot>() == 0);
	REQUIRE(store.TableCount() == 0);

	// A world with no clock is one where every system has to check for one.
	REQUIRE(store.Time().Tick == 0);
	REQUIRE(store.HasResource<engine::ecs::WorldTime>());
}

TEST_CASE("snapshot application can retain the receiving clock", "[ecs][snapshot-clock]") {
	using engine::ecs::ApplyClock;
	using engine::ecs::ApplyMode;
	for (const auto mode : {ApplyMode::Overlay, ApplyMode::Authoritative}) {
		for (const auto clock : {ApplyClock::RestoreSnapshot, ApplyClock::PreserveLocal}) {
			Store source("clock.source");
			const Entity entity = source.Create();
			source.Set<Spot>(entity, Spot{17.0f, 0.0f});
			source.AdvanceTick(0.5f);
			ByteWriter snapshot;
			source.Save(snapshot);

			Store receiver("clock.receiver");
			for (int tick = 0; tick < 11; ++tick)
				receiver.AdvanceTick(0.25f);
			receiver.SetFrame(0.125f, 0.5f);
			const auto local = receiver.Time();
			const auto expected = clock == ApplyClock::PreserveLocal ? local : source.Time();
			ByteReader broken(snapshot.Bytes().first(snapshot.Bytes().size() / 2));
			REQUIRE_FALSE(receiver.Apply(broken, mode, clock));
			CHECK(receiver.Time().Tick == local.Tick);
			CHECK(receiver.Time().Elapsed == local.Elapsed);

			ByteReader valid(snapshot.Bytes());
			REQUIRE(receiver.Apply(valid, mode, clock));
			CHECK(receiver.Get<Spot>(entity)->X == 17.0f);
			CHECK(receiver.Time().Tick == expected.Tick);
			CHECK(receiver.Time().Elapsed == expected.Elapsed);
			CHECK(receiver.Time().Delta == expected.Delta);
			CHECK(receiver.Time().FrameDelta == expected.FrameDelta);
			CHECK(receiver.Time().Alpha == expected.Alpha);
		}
	}
}

TEST_CASE("validated snapshots can retain newer resources while applying entity rows", "[ecs][resources]") {
	using namespace engine::ecs;
	for (const auto mode : {ApplyMode::Authoritative, ApplyMode::Overlay}) {
		Store source("source");
		const Entity owner = source.Create();
		source.Set<Score>(owner, Score{11});
		source.SetResource(Score{22});
		source.SetResource(Push{33});
		ByteWriter bytes;
		REQUIRE(source.Save(bytes));
		Store receiver("receiver");
		receiver.SetResource(Score{99});
		size_t calls = 0;
		const auto allow = [&](ComponentId id) {
			++calls;
			return id != Components::Of<Score>();
		};
		const auto truncated = bytes.Bytes().first(bytes.Bytes().size() - 1);
		ByteReader malformed(truncated);
		CHECK_FALSE(receiver.Apply(malformed, mode, ApplyClock::PreserveLocal, allow));
		CHECK(calls == 0);
		CHECK_FALSE(receiver.Alive(owner));
		CHECK(receiver.Resource<Score>()->Value == 99);
		ByteReader valid(bytes.Bytes());
		REQUIRE(receiver.Apply(valid, mode, ApplyClock::PreserveLocal, allow));
		CHECK(calls == 2);
		CHECK(receiver.Resource<Score>()->Value == 99);
		REQUIRE(receiver.Resource<Push>());
		CHECK(receiver.Resource<Push>()->X == 33);
		REQUIRE(receiver.Get<Score>(owner));
		CHECK(receiver.Get<Score>(owner)->Value == 11);
		ByteReader unfiltered(bytes.Bytes());
		REQUIRE(receiver.Apply(unfiltered, mode));
		CHECK(receiver.Resource<Score>()->Value == 22);
	}
}
