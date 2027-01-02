// The class table on its own, apart from the tree built on top of it.
//
// Split out of `Instance.cpp` at v0.19, which was 1,689 lines covering two
// public headers. A suite is one file and one file is what the runner re-runs,
// so a change to `Classes.hpp` used to re-run every hierarchy, clone and churn
// case as well. `control/tests/Marshalling.cpp` had already declared
// `TEST_DEPENDS("engine.ecs.classes")` against a suite that did not exist.

#include "ClassTree.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.ecs.classes")

using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::ClassId;
using engine::ecs::Components;
using engine::ecs::Entity;
using engine::ecs::PropertyType;
using engine::ecs::Store;

using namespace ecs_test;

TEST_CASE("a class is a name, a parent and a component set, and IsA walks its ancestry", "[ecs]") {
	const Tree &tree = ClassTree();

	REQUIRE(Classes::Describe(tree.Part).Name == Name("test.Part"));
	REQUIRE(Classes::Describe(tree.Part).Parent == tree.BasePart);
	REQUIRE(Classes::Find(Name("test.Part")) == tree.Part);
	REQUIRE(Classes::Register("test.Part", {}) == tree.Part);

	// Inheritance is set inclusion, which is what makes :IsA an ancestor test
	// and lets a query for the base match every derived instance.
	const auto &base = *Classes::Describe(tree.BasePart).Set;
	const auto &derived = *Classes::Describe(tree.Part).Set;
	REQUIRE(derived.ContainsAll(base.Ids()));
	REQUIRE(derived.Size() > base.Size());

	// Part declares two properties and gets four more from above it.
	REQUIRE(Classes::Describe(tree.Part).Properties.size() == 6);
	REQUIRE(Classes::Describe(tree.PVInstance).Properties.size() == 2);
	REQUIRE(Classes::Describe(tree.Instance).Properties.empty());

	REQUIRE(Classes::IsA(tree.Part, tree.Part));
	REQUIRE(Classes::IsA(tree.Part, tree.BasePart));
	REQUIRE(Classes::IsA(tree.Part, tree.PVInstance));
	REQUIRE(Classes::IsA(tree.Part, tree.Instance));

	// Not the other way, and not across a sibling branch.
	REQUIRE_FALSE(Classes::IsA(tree.BasePart, tree.Part));
	REQUIRE_FALSE(Classes::IsA(tree.Part, tree.Model));
	REQUIRE_FALSE(Classes::IsA(tree.Model, tree.BasePart));
	REQUIRE_FALSE(Classes::IsA(ClassId{}, tree.Part));
	REQUIRE_FALSE(Classes::IsA(tree.Part, ClassId{}));

	// An unregistered class describes as empty rather than crashing.
	REQUIRE(Classes::Describe(ClassId{}).Set == nullptr);
	REQUIRE(Classes::Describe(ClassId{0xFFFF'FFF0u}).Set == nullptr);
	REQUIRE_FALSE(Classes::Find(Name("test.never.registered")).IsValid());
}

TEST_CASE("creatability does not change virtual class ancestry", "[ecs]") {
	const Tree &tree = ClassTree();
	const ClassId virtualBase = Classes::Register("test.VirtualBase", tree.Instance, {});
	const ClassId concrete = Classes::Register("test.VirtualLeaf", virtualBase, {});

	Classes::SetCreatable(virtualBase, false);
	Classes::SetKind(virtualBase, engine::ecs::ClassKind::Abstract);
	Classes::SetStudioVisible(virtualBase, false);

	CHECK_FALSE(Classes::Describe(virtualBase).Creatable);
	CHECK_FALSE(Classes::Describe(virtualBase).StudioVisible);
	CHECK(Classes::Describe(virtualBase).Kind == engine::ecs::ClassKind::Abstract);
	CHECK(Classes::Describe(concrete).Creatable);
	CHECK(Classes::Describe(concrete).StudioVisible);
	CHECK(Classes::Describe(concrete).Kind == engine::ecs::ClassKind::Concrete);
	CHECK(Classes::IsA(concrete, virtualBase));
	CHECK(Classes::IsA(concrete, tree.Instance));

	// A retired class still makes instances, and only it carries the note.
	Classes::Retire(concrete, "Use test.VirtualBase.");
	CHECK(Classes::Describe(concrete).Retired == "Use test.VirtualBase.");
	CHECK_FALSE(Classes::Describe(concrete).StudioVisible);
	CHECK(Classes::Describe(concrete).Creatable);
	CHECK(Classes::Describe(virtualBase).Retired.empty());
	Classes::Retire(ClassId{}, "Nothing to retire.");
}

TEST_CASE("asking for a class again answers what the register says", "[ecs]") {
	const Tree &tree = ClassTree();

	// A name asked for too early gets its class once there is one.
	REQUIRE_FALSE(Classes::Find(Name("test.AskedEarly")).IsValid());
	const ClassId early = Classes::Register("test.AskedEarly", tree.Part, {});
	REQUIRE(Classes::Find(Name("test.AskedEarly")) == early);

	// More pairs than are remembered, each asked for twice.
	std::vector<ClassId> classes{tree.Instance, tree.PVInstance, tree.BasePart, tree.Part, tree.Model, early};
	for (int index = 0; index < 60; index++)
		classes.push_back(
			Classes::Register("test.Asked" + std::to_string(index), classes[static_cast<size_t>(index)], {})
		);
	for (int round = 0; round < 2; round++) {
		for (const ClassId derived : classes) {
			const auto &info = Classes::Describe(derived);
			REQUIRE(Classes::Find(info.Name) == derived);
			for (const ClassId base : classes)
				REQUIRE(Classes::IsA(derived, base) == (std::ranges::count(info.Ancestry, base) == 1));
		}
	}
}

TEST_CASE("a field property generates a conversion that reads and writes it", "[ecs]") {
	const Tree &tree = ClassTree();
	const auto properties = Classes::Describe(tree.Part).Properties;

	const auto find = [&properties](const char *name) {
		for (const auto &property : properties) {
			if (property.Name == Name(name)) {
				return property;
			}
		}
		FAIL("no property named " << name);
		return properties.front();
	};

	const auto x = find("X");
	REQUIRE(x.Type == PropertyType::Float);
	REQUIRE(x.Kind == engine::ecs::PropertyKind::Field);
	REQUIRE(x.Size == sizeof(float));

	// The components it touches are declared rather than inferred. v0.6's
	// per-instance `.Changed` needs this to fan one component write out to
	// every property name observing it.
	REQUIRE(x.Reads->Contains(Components::Of<Transform>()));
	REQUIRE(x.Writes->Contains(Components::Of<Transform>()));

	// This is the assertion that used to be `Offset == 0`, and it is a stronger
	// one: a generated conversion pointed at the wrong field passes an offset
	// check and fails this.
	Store store("test");
	const Entity part = store.CreateInstance(tree.Part);

	float read = -1.0f;
	REQUIRE(x.Get(store, part, &read));
	REQUIRE(read == 0.0f);

	const float written = 4.5f;
	REQUIRE(x.Set(store, part, &written));
	REQUIRE(store.Get<Transform>(part)->X == 4.5f);
	REQUIRE(store.Get<Transform>(part)->Y == 0.0f);
	const auto componentId = Components::Of<Transform>();
	const uint64_t version = store.ComponentMutationVersion(componentId);
	store.Each<const Transform>([&](Entity current, const Transform &) {
		const float immediate = 6.0f;
		REQUIRE(x.Set(store, current, &immediate));
		CHECK(store.Get<Transform>(current)->X == immediate);
	});
	CHECK(store.ComponentMutationVersion(componentId) > version);
	CHECK_FALSE(store.ComponentMutationEscaped(componentId));
	REQUIRE(x.Set(store, part, &written));

	// The other field of the same component, so a conversion that ignored its
	// member pointer and wrote the front of the struct would fail here.
	const auto y = find("Y");
	const float second = -2.25f;
	REQUIRE(y.Set(store, part, &second));
	REQUIRE(store.Get<Transform>(part)->Y == -2.25f);
	REQUIRE(store.Get<Transform>(part)->X == 4.5f);

	REQUIRE(find("Visible").Type == PropertyType::Bool);
	REQUIRE(find("Mesh").Type == PropertyType::Name);
}

TEST_CASE("property presentation tags follow inheritance and class-local overrides", "[ecs]") {
	const Tree &tree = ClassTree();
	const ClassId overrideClass = Classes::Register("test.TagOverride", tree.BasePart, {});
	const ClassId childClass = Classes::Register("test.TagOverrideChild", overrideClass, {});
	Classes::Property<&ecs_test::Bounds::HalfExtent>(overrideClass, "HalfExtent");

	const Name transformTag("Transform");
	const Name geometryTag("Geometry");
	CHECK(Classes::SetPropertiesTag(tree.BasePart, "HalfExtent", transformTag));

	const auto findTag = [](ClassId owner, std::string_view name) {
		const auto &properties = Classes::Describe(owner).Properties;
		const auto found = std::find_if(properties.begin(), properties.end(), [name](const auto &property) {
			return property.Spelling == name;
		});
		return found == properties.end() ? Name{} : found->PropertiesTag;
	};

	CHECK(findTag(tree.Part, "HalfExtent") == transformTag);
	CHECK(findTag(overrideClass, "HalfExtent") == transformTag);
	CHECK(findTag(childClass, "HalfExtent") == transformTag);
	CHECK_FALSE(Classes::SetPropertiesTag(tree.Part, "HalfExtent", geometryTag));

	CHECK(Classes::SetPropertiesTag(overrideClass, "HalfExtent", geometryTag));
	CHECK(findTag(tree.BasePart, "HalfExtent") == transformTag);
	CHECK(findTag(tree.Part, "HalfExtent") == transformTag);
	CHECK(findTag(overrideClass, "HalfExtent") == geometryTag);
	CHECK(findTag(childClass, "HalfExtent") == geometryTag);

	CHECK(Classes::SetPropertiesTag(overrideClass, "HalfExtent", Name{}));
	CHECK(findTag(overrideClass, "HalfExtent") == transformTag);
	CHECK(findTag(childClass, "HalfExtent") == transformTag);
}

TEST_CASE(
	"replica property writes require local ownership and an explicit allowance", "[ecs][local-property]"
) {
	const Tree &tree = ClassTree();
	auto allowed = engine::ecs::PropertyDescriptor{};
	for (const auto &property : Classes::Describe(tree.Part).Properties)
		if (property.Name == Name("X")) allowed = property;
	REQUIRE(allowed.Set);
	CHECK_FALSE(allowed.PredictedWritable);
	allowed.Name = Name("LocalX");
	allowed.PredictedWritable = true;
	const auto localClass = Classes::Register("test.LocalProperty", tree.Part, {});
	Classes::Computed(localClass, allowed);
	Store store("local-property");
	const Entity authority = store.CreateInstance(localClass);
	const Entity local = store.CreatePredictedInstance(localClass);
	const float written = 4.5f;
	store.SetAdoptOnly(true);
	CHECK_FALSE(store.SetProperty(local, Name("X"), &written, sizeof(written)));
	CHECK_FALSE(store.SetProperty(authority, Name("LocalX"), &written, sizeof(written)));
	CHECK(store.Get<Transform>(authority)->X == 0.0f);
	REQUIRE(store.SetProperty(local, Name("LocalX"), &written, sizeof(written)));
	CHECK(store.Get<Transform>(local)->X == written);
	CHECK_FALSE(store.SetProperty(local, allowed, &written, sizeof(written) - 1));
	store.Destroy(local);
	CHECK_FALSE(store.SetProperty(local, allowed, &written, sizeof(written)));
}

TEST_CASE("runtime locality belongs to an exact class and its owned tree", "[ecs]") {
	const Tree &tree = ClassTree();
	const ClassId viewer = Classes::Register("test.ViewerLocal", tree.Instance, {});
	const ClassId surface = Classes::Register("test.AuthoredSurface", viewer, {});
	Classes::SetRuntimeLocal(viewer, true);
	CHECK(Classes::Describe(viewer).RuntimeLocal);
	CHECK_FALSE(Classes::Describe(surface).RuntimeLocal);
	Store store("classes.runtime-local");
	const auto camera = store.CreateInstance(viewer, "Camera");
	REQUIRE(store.IsPredicted(camera));
	CHECK(store.Has<engine::ecs::ClientLocal>(camera));
	const auto descendant = store.CreateInstance(tree.Part, "Child");
	const auto authored = store.CreateInstance(surface, "Surface");
	CHECK_FALSE(store.IsPredicted(authored));
	REQUIRE(store.SetParent(descendant, camera));
	CHECK(engine::ecs::IsClientLocalInstance(store, camera));
	CHECK(engine::ecs::IsClientLocalInstance(store, descendant));
	CHECK_FALSE(engine::ecs::IsClientLocalInstance(store, authored));
	const auto local = store.CreatePredictedInstance(tree.Part, "Local");
	store.Set(local, engine::ecs::ClientLocal{});
	CHECK(engine::ecs::IsClientLocalInstance(store, local));
	store.SetAdoptOnly(true);
	const auto replicaCamera = store.CreateInstance(viewer, "Camera");
	REQUIRE(store.Alive(replicaCamera));
	CHECK(store.IsPredicted(replicaCamera));
	CHECK(store.Has<engine::ecs::ClientLocal>(replicaCamera));
	CHECK(store.CreateInstance(surface, "Surface") == engine::ecs::NULL_ENTITY);
}

namespace {
	struct CachedDefault {
		int Value = 0;
	};
}

TEST_CASE("a default set after a store created the class reaches later instances", "[ecs]") {
	// A store remembers each class's resolved defaults; setting a new one
	// must still reach the next instance it creates.
	const Tree &tree = ClassTree();
	const engine::ecs::ComponentId components[] = {Components::Of<CachedDefault>()};
	const ClassId id = Classes::Register("test.CachedDefault", tree.Instance, components);

	Store store("cached-defaults");
	const Entity first = store.CreateInstance(id);
	REQUIRE(store.Get<CachedDefault>(first) != nullptr);
	CHECK(store.Get<CachedDefault>(first)->Value == 0);

	Classes::Default(id, CachedDefault{7});
	const Entity second = store.CreateInstance(id);
	REQUIRE(store.Get<CachedDefault>(second) != nullptr);
	CHECK(store.Get<CachedDefault>(second)->Value == 7);
	CHECK(store.Get<CachedDefault>(first)->Value == 0);
}

TEST_CASE("property descriptions reach derived classes and refuse unknown names", "[ecs]") {
	const Tree &tree = ClassTree();
	const auto describe = [](ClassId owner, std::string_view name) {
		for (const auto &property : Classes::Describe(owner).Properties) {
			if (property.Spelling == name) {
				return property.Description;
			}
		}
		return std::string_view{};
	};

	const engine::ecs::PropertyDoc docs[] = {{"HalfExtent", "Half the size on each axis."}};
	CHECK(Classes::Document(tree.BasePart, docs));
	CHECK(describe(tree.BasePart, "HalfExtent") == "Half the size on each axis.");
	CHECK(describe(tree.Part, "HalfExtent") == "Half the size on each axis.");

	const engine::ecs::PropertyDoc typo[] = {{"HalfExtnet", "Misspelled."}};
	CHECK_FALSE(Classes::Document(tree.BasePart, typo));
}
