// A world's collision groups: every edit moves the colliders with the table,
// and the table survives a snapshot beside the bits it explains.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/CollisionGroups.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scene.collisiongroups")
TEST_TIER("fast")

using namespace engine::scene;
using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::spatial::LayerMask;

namespace {
	bool Join(Store &store, Entity part, std::string_view group) {
		return SetCollisionGroup(CollisionGroupsOf(store), *store.GetMutable<Collider>(part), Name(group)) ==
			   CollisionGroupStatus::Ok;
	}

	// The broad phase's question, asked of two parts.
	bool Meet(const Store &store, Entity first, Entity second) {
		const Collider &a = *store.Get<Collider>(first);
		const Collider &b = *store.Get<Collider>(second);
		return a.Mask.Overlaps(b.Layer) && b.Mask.Overlaps(a.Layer);
	}

	Name GroupOf(const Store &store, Entity part) {
		return CollisionGroupOf(store, *store.Get<Collider>(part));
	}
}

TEST_CASE("a group edit carries its colliders in one step", "[scene][groups]") {
	RegisterSceneClasses();
	Store store("groups");
	const Entity player = MakePart(store, PartDesc{});
	const Entity arrow = MakePart(store, PartDesc{});
	const Entity wall = MakePart(store, PartDesc{});
	const Entity ghost = MakePart(store, PartDesc{});
	REQUIRE(RegisterCollisionGroup(store, "Players") == CollisionGroupStatus::Ok);
	REQUIRE(RegisterCollisionGroup(store, "Arrows") == CollisionGroupStatus::Ok);
	REQUIRE(Join(store, player, "Players"));
	REQUIRE(Join(store, arrow, "Arrows"));
	REQUIRE(Join(store, ghost, "Players"));
	store.GetMutable<Collider>(ghost)->Mask = LayerMask::None();
	CHECK(Meet(store, player, arrow));

	store.Observe<Collider>();
	store.ClearChanges();
	REQUIRE(SetCollisionGroupsCollidable(store, "Arrows", "Players", false) == CollisionGroupStatus::Ok);
	CHECK_FALSE(Meet(store, player, arrow));
	CHECK(Meet(store, player, wall));
	// Only the colliders whose mask moved are marked, which is what physics rebuilds from.
	CHECK(store.Changed<Collider>(player));
	CHECK(store.Changed<Collider>(arrow));
	CHECK_FALSE(store.Changed<Collider>(wall));
	// A mask a system took over stays its own.
	CHECK(store.Get<Collider>(ghost)->Mask == LayerMask::None());

	REQUIRE(RemoveCollisionGroup(store, "Arrows") == CollisionGroupStatus::Ok);
	CHECK(GroupOf(store, arrow) == Name("Default"));
	CHECK(Meet(store, player, arrow));
	CHECK(GroupOf(store, player) == Name("Players"));

	// The freed index serves a new group with no trace of the old one's row.
	REQUIRE(RegisterCollisionGroup(store, "Pickups") == CollisionGroupStatus::Ok);
	REQUIRE(Join(store, arrow, "Pickups"));
	CHECK(Meet(store, player, arrow));
	REQUIRE(RenameCollisionGroup(store, "Pickups", "Coins") == CollisionGroupStatus::Ok);
	CHECK(GroupOf(store, arrow) == Name("Coins"));

	CHECK(RemoveCollisionGroup(store, "Default") == CollisionGroupStatus::Reserved);
	CHECK(RemoveCollisionGroup(store, "Arrows") == CollisionGroupStatus::Unknown);
	CHECK(RenameCollisionGroup(store, "Coins", "Players") == CollisionGroupStatus::Taken);
	CHECK(RegisterCollisionGroup(store, "") == CollisionGroupStatus::InvalidName);
	CHECK(RegisterCollisionGroup(store, std::string(101, 'x')) == CollisionGroupStatus::InvalidName);
	for (int index = 3; index < 32; index++)
		REQUIRE(RegisterCollisionGroup(store, "G" + std::to_string(index)) == CollisionGroupStatus::Ok);
	CHECK(RegisterCollisionGroup(store, "One too many") == CollisionGroupStatus::Full);
}

TEST_CASE("a saved world keeps its groups beside the bits they name", "[scene][groups]") {
	RegisterSceneClasses();
	Store source("groups.source");
	const Entity part = MakePart(source, PartDesc{});
	RegisterCollisionGroup(source, "Removed");
	RegisterCollisionGroup(source, "Kept");
	SetCollisionGroupsCollidable(source, "Kept", "Kept", false);
	RemoveCollisionGroup(source, "Removed");
	REQUIRE(Join(source, part, "Kept"));

	engine::core::ByteWriter writer;
	REQUIRE(source.Save(writer));
	Store restored("groups.restored");
	engine::core::ByteReader reader(writer.Bytes());
	REQUIRE(restored.Load(reader));
	CHECK(CollisionGroupsOf(restored) == CollisionGroupsOf(source));
	CHECK(GroupOf(restored, part) == Name("Kept"));
	CHECK_FALSE(Meet(restored, part, part));

	// Bytes that do not describe a table are refused instead of half read.
	const auto &type =
		engine::ecs::Components::Describe(engine::ecs::Components::Find(Name("scene.CollisionGroups")));
	engine::core::ByteWriter hostile;
	for (int slot = 0; slot < 32; slot++) {
		hostile.WriteName(Name("Same"));
		hostile.WriteUInt32(0);
	}
	engine::core::ByteReader hostileReader(hostile.Bytes());
	engine::spatial::CollisionGroups table;
	type.Read(hostileReader, &table, 1);
	CHECK(hostileReader.Failed());
	CHECK(table == engine::spatial::CollisionGroups{});
}
