// What `.Changed` says after one property is written: that property, and the ones that show the same value.

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Invariants.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/script/Changes.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.script.changes")
TEST_DEPENDS("engine.scene.part")

using namespace engine;

namespace {
	using Names = std::set<std::string_view>;

	// The properties whose write is news of another one too.
	const std::map<std::string_view, Names> SHOWN_TOGETHER{
		{"CFrame", {"Position"}},
		{"Position", {"CFrame"}},
		{"Orientation", {"CFrame"}},
		// A loose part has a mass.
		{"Anchored", {"Mass"}},
		{"Kinematic", {"Anchored", "Mass"}},
		{"Shape", {"CollisionShape"}},
		// Text that is worked out is not compared.
		{"MaskCellSize", {"SurfaceMasks", "SurfaceMaskNames"}},
	};

	Names Take(ecs::Store &store, script::ChangeQueue &changes) {
		store.FlushSignals();
		Names told;
		changes.Drain([&](ecs::Entity, core::Name name) { told.insert(name.Text()); });
		store.ClearChanges();
		return told;
	}

	template <class T> void Write(ecs::Store &store, ecs::Entity part, const char *name, const T &value) {
		REQUIRE(store.SetProperty(part, core::Name(name), &value, sizeof(value)));
	}

	void Paint(ecs::Store &store, ecs::Entity part, const core::Color3 &color) {
		Write(store, part, "Color", color);
	}
}

TEST_CASE("a write tells the listeners of what it changed and no others", "[script][changes]") {
	scene::RegisterSceneClasses();
	ecs::Store store("changes_test");
	for (const ecs::PropertyDescriptor &property : ecs::Classes::Describe(scene::PartClass()).Properties) {
		if (!property.Writable || property.Set == nullptr || property.Name == core::Name("Parent") ||
			property.Type == ecs::PropertyType::String)
			continue;
		INFO(property.Name.Text());
		const ecs::Entity part = store.CreateInstance(scene::PartClass(), "Part");
		script::ChangeQueue changes;
		changes.Watch(store, part);
		(void)Take(store, changes);

		std::vector<std::byte> held(property.Size);
		std::vector<std::byte> before(property.Size);
		(void)property.Get(store, part, before.data());
		if (property.Get(store, part, held.data()) && ecs::AnotherValue(property, held) &&
			property.Set(store, part, held.data())) {
			Names told = Take(store, changes);
			// The first of these adds their row, with a value for each.
			if (property.Name.Text().starts_with("AutoLod"))
				std::erase_if(told, [&](std::string_view name) {
					return name.starts_with("AutoLod") && name != property.Name.Text();
				});
			std::vector<std::byte> now(property.Size);
			REQUIRE(property.Get(store, part, now.data()));
			Names wanted;
			if (now != before) wanted.insert(property.Name.Text());
			if (const auto more = SHOWN_TOGETHER.find(property.Name.Text()); more != SHOWN_TOGETHER.end())
				wanted.insert(more->second.begin(), more->second.end());
			// Written so that a failure names them.
			std::string list;
			for (const std::string_view name : told)
				list += std::string(name) + " ";
			INFO("told: " << list);
			CHECK(told == wanted);

			REQUIRE(property.Get(store, part, held.data()));
			REQUIRE(property.Set(store, part, held.data()));
			CHECK(Take(store, changes).empty());
		}
		changes.Detach(store);
		store.DestroyInstance(part);
	}
}

TEST_CASE("a body that moves tells of its place and of nothing else", "[script][changes]") {
	scene::RegisterSceneClasses();
	ecs::Store store("changes_test");
	const ecs::Entity part = store.CreateInstance(scene::PartClass(), "Part");
	Write(store, part, "Anchored", false);
	script::ChangeQueue changes;
	changes.Watch(store, part);
	(void)Take(store, changes);

	store.Set(part, scene::Motion{core::Vector3(0.0f, -1.0f, 0.0f), core::Vector3()});
	CHECK(Take(store, changes).empty());
	store.Set(part, scene::Motion{core::Vector3(0.0f, -2.0f, 0.0f), core::Vector3()});
	store.Set(part, scene::Transform{core::CFrame(core::Vector3(0.0f, 5.0f, 0.0f))});
	CHECK(Take(store, changes) == Names{"CFrame", "Position"});
	Write(store, part, "Kinematic", true);
	CHECK(Take(store, changes).contains("Kinematic"));
	changes.Detach(store);
}

TEST_CASE("a change queue keeps what a listener of one property needs to know", "[script][changes]") {
	scene::RegisterSceneClasses();
	ecs::Store store("changes_test");
	const ecs::Entity part = store.CreateInstance(scene::PartClass(), "Part");
	script::ChangeQueue changes;
	changes.Watch(store, part, core::Name("Transparency"));
	(void)Take(store, changes);

	// A neighbour in the same component is no news of it.
	Paint(store, part, core::Color3(1.0f, 0.0f, 0.0f));
	CHECK(Take(store, changes).empty());
	Write(store, part, "Transparency", 0.5f);
	CHECK(Take(store, changes) == Names{"Transparency"});

	// Set and set back between two barriers: somebody wrote it, so it is told.
	Write(store, part, "Transparency", 0.75f);
	Write(store, part, "Transparency", 0.5f);
	CHECK(Take(store, changes) == Names{"Transparency"});

	// A second listener hears of its own from then on.
	changes.Watch(store, part, core::Name("Color"));
	Paint(store, part, core::Color3(0.0f, 1.0f, 0.0f));
	CHECK(Take(store, changes) == Names{"Color"});

	// Text is compared as text.
	changes.Watch(store, part, core::Name("Name"));
	Write(store, part, "Name", core::Name("Renamed"));
	CHECK(Take(store, changes) == Names{"Name"});
	changes.Unwatch(part);
	Paint(store, part, core::Color3(0.0f, 0.0f, 1.0f));
	CHECK(Take(store, changes).empty());
	changes.Detach(store);
}
