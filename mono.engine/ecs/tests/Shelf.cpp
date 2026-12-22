// Taking subtrees out of a world and putting them back under the same handles.

#include "ClassTree.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <vector>

TEST_SUITE_ID("engine.ecs.shelf")
TEST_DEPENDS("engine.ecs.instance")

using engine::core::ByteReader;
using engine::core::ByteWriter;
using engine::core::Name;
using engine::ecs::AttributeValue;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;

using namespace ecs_test;

namespace {
	std::vector<Entity> ChildrenOf(const Store &store, Entity parent) {
		std::vector<Entity> children;
		store.EachChild(parent, [&](Entity child) { children.push_back(child); });
		return children;
	}

	std::vector<std::byte> SavedWorld(const Store &store) {
		ByteWriter writer;
		REQUIRE(store.Save(writer));
		const auto bytes = writer.Bytes();
		return {bytes.begin(), bytes.end()};
	}
}

TEST_CASE("a shelved subtree comes back under its own handles, in its own place", "[ecs][shelf]") {
	Store store("shelf");
	const auto &tree = ClassTree();
	const Entity place = store.CreateInstance(tree.Model, "place");
	std::vector<Entity> models;
	for (const char *name : {"a", "b", "c", "d"}) {
		models.push_back(store.CreateInstance(tree.Model, name));
		REQUIRE(store.SetParent(models.back(), place));
	}
	std::vector<Entity> parts;
	for (int at = 0; at < 3; at++) {
		parts.push_back(store.CreateInstance(tree.Part, "part"));
		REQUIRE(store.SetParent(parts.back(), models[1]));
	}
	AttributeValue seven;
	seven.Type = engine::ecs::PropertyType::Double;
	seven.Double = 7.0;
	REQUIRE(engine::ecs::SetAttribute(store, parts[2], Name("Health"), seven));
	const auto before = ChildrenOf(store, place);

	std::vector<Entity> announced;
	store.OnDescendantRemoving([&](Entity, Entity subject) { announced.push_back(subject); });
	const std::array roots{models[1], models[2]};
	ByteWriter shelved;
	REQUIRE(store.Shelve(roots, shelved));
	CHECK_FALSE(announced.empty());
	CHECK(ChildrenOf(store, place) == std::vector<Entity>{models[0], models[3]});
	for (const Entity gone : {models[1], models[2], parts[0], parts[2]}) {
		CHECK(store.Alive(gone));
		CHECK_FALSE(store.ClassOf(gone).IsValid());
	}
	// Nothing new takes a shelved handle, here or in a world loaded from a save.
	const std::vector<std::byte> saved = SavedWorld(store);
	Store loaded("loaded");
	ByteReader savedReader(saved);
	REQUIRE(loaded.Load(savedReader));
	for (Store *world : {&store, &loaded}) {
		for (int at = 0; at < 16; at++) {
			const Entity fresh = world->CreateInstance(tree.Part, "fresh");
			for (const Entity gone : {models[1], models[2], parts[0], parts[1], parts[2]})
				CHECK(fresh != gone);
		}
		// Cut short, it is refused and nothing moves.
		for (size_t size = 0; size < shelved.Size(); size += 7) {
			ByteReader part(shelved.Bytes().first(size));
			std::vector<Entity> none;
			CHECK_FALSE(world->Unshelve(part, none));
		}
		CHECK_FALSE(world->ClassOf(models[1]).IsValid());

		ByteReader reader(shelved.Bytes());
		std::vector<Entity> back;
		REQUIRE(world->Unshelve(reader, back));
		CHECK(back == std::vector<Entity>{models[1], models[2]});
		CHECK(ChildrenOf(*world, place) == before);
		CHECK(ChildrenOf(*world, models[1]) == parts);
		CHECK(world->InstanceNameOf(models[1]) == Name("b"));
		CHECK(world->ClassOf(parts[0]) == tree.Part);
		AttributeValue health;
		REQUIRE(engine::ecs::GetAttribute(*world, parts[2], Name("Health"), health));
		CHECK(health.Double == 7.0);
		// What is already back is not put back twice.
		ByteReader again(shelved.Bytes());
		CHECK_FALSE(world->Unshelve(again, back));
	}
}

TEST_CASE("a subtree that may not leave stays whole", "[ecs][shelf]") {
	Store store("shelf-refused");
	const auto &tree = ClassTree();
	const Entity model = store.CreateInstance(tree.Model, "model");
	const Entity part = store.CreateInstance(tree.Part, "part");
	REQUIRE(store.SetParent(part, model));
	ByteWriter writer;
	const std::array nested{model, part};
	CHECK_FALSE(store.Shelve(nested, writer));
	store.Protect(part);
	const std::array whole{model};
	CHECK_FALSE(store.Shelve(whole, writer));
	CHECK(store.ParentOf(part) == model);
	CHECK(writer.Size() == 0);

	// A root whose parent left for good comes back on its own, and a discarded
	// handle does not come back at all.
	const Entity host = store.CreateInstance(tree.Model, "host");
	const Entity child = store.CreateInstance(tree.Part, "child");
	REQUIRE(store.SetParent(child, host));
	const std::array lone{child};
	REQUIRE(store.Shelve(lone, writer));
	store.DestroyInstance(host);
	std::vector<Entity> back;
	ByteReader reader(writer.Bytes());
	REQUIRE(store.Unshelve(reader, back));
	CHECK(store.ParentOf(child) == NULL_ENTITY);
	ByteWriter last;
	REQUIRE(store.Shelve(lone, last));
	store.DiscardShelved(lone);
	store.DiscardShelved(whole);
	CHECK_FALSE(store.Alive(child));
	CHECK(store.Alive(model));
	ByteReader dropped(last.Bytes());
	CHECK_FALSE(store.Unshelve(dropped, back));
}
