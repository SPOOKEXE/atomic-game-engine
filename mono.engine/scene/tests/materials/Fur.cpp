// A `Fur` is a Material with a typed property for every number of its strand style, and the one
// Material that a whole model may wear.

#include <engine/core/types/Color3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/materials/Fur.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/StrandStyle.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <string>

TEST_SUITE_ID("engine.scene.fur")

using namespace engine::scene;
using engine::core::Color3;
using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::PropertyDescriptor;
using engine::ecs::PropertyType;
using engine::ecs::Store;

namespace {
	template <class T> bool Put(Store &store, Entity coat, const char *name, const T &value) {
		return store.SetProperty(coat, Name(name), &value, sizeof(value));
	}
	template <class T> T Read(const Store &store, Entity coat, const char *name) {
		T value{};
		INFO(name);
		REQUIRE(store.GetProperty(coat, Name(name), &value, sizeof(value)));
		return value;
	}
	const PropertyDescriptor &Property(const char *name) {
		const auto properties = Classes::Describe(FurClass()).Properties;
		const auto found =
			std::ranges::find(properties, std::string_view(name), &PropertyDescriptor::Spelling);
		INFO(name);
		REQUIRE(found != properties.end());
		return *found;
	}
}

TEST_CASE("a Fur has a property for every number of its style", "[scene][materials][fur]") {
	RegisterSceneClasses();
	Store store("fur.properties");
	const Entity coat = store.CreateInstance(FurClass(), "Coat");
	REQUIRE(coat != NULL_ENTITY);
	CHECK(store.IsA(coat, MaterialClass()));
	const auto row = [&]() -> const MaterialRef & { return *store.Get<MaterialRef>(coat); };
	CHECK(row().Shader == Name("engine.Fur"));

	// A new one looks as the shader does by itself.
	const StrandStyle usual;
	CHECK(Read<Name>(store, coat, "Drawn") == Name("Strands"));
	CHECK(Read<float>(store, coat, "RootWidth") == usual.RootWidth);
	CHECK(Read<int32_t>(store, coat, "Layers") == 32);
	CHECK_FALSE(Read<bool>(store, coat, "Lying"));
	CHECK(Read<Color3>(store, coat, "TipColor") == usual.Tip);
	CHECK(Read<float>(store, coat, "Size") == 1.0f);
	CHECK(Read<float>(store, coat, "Height") == 0.1f);
	CHECK(Read<std::string>(store, coat, "Style") == "strand:");

	// Every property is explained, grouped and left out of a document, which holds the text.
	size_t own = 0;
	for (const PropertyDescriptor &property : Classes::Describe(FurClass()).Properties) {
		const auto inherited = Classes::Describe(MaterialClass()).Properties;
		if (std::ranges::find(inherited, property.Name, &PropertyDescriptor::Name) != inherited.end())
			continue;
		INFO(property.Spelling);
		++own;
		CHECK_FALSE(property.Description.empty());
		CHECK(property.PropertiesTag.IsValid());
		CHECK_FALSE(property.DocumentWritable);
	}
	// Four numbers of the shader, the picture and the text.
	CHECK(own == StrandFields().size() + 6);
	CHECK(Property("ColorAt").Type == PropertyType::Float);
	CHECK(Property("Drawn").EnumName == Name("StrandDrawing"));

	// The properties and the text are one thing.
	CHECK(Put(store, coat, "Drawn", Name("Curves")));
	CHECK(Put(store, coat, "Lying", true));
	CHECK(Put(store, coat, "Layers", int32_t(14)));
	CHECK(Put(store, coat, "Clump", -0.5f));
	CHECK(Put(store, coat, "RootColor", Color3{0.5f, 0.25f, 2.0f}));
	CHECK(row().MaterialTexture1 == Name("strand:drawn=Curves;lying=1;clump=-0.5;root=0.5,0.25,2;layers=14"));
	CHECK(Put(store, coat, "Style", std::string("strand:drawn=Both;ground=0.3")));
	CHECK(Read<Name>(store, coat, "Drawn") == Name("Both"));
	CHECK(Read<float>(store, coat, "Ground") == 0.3f);
	CHECK(Read<int32_t>(store, coat, "Layers") == 32);

	// A value out of range moves into it, and one that means nothing is refused.
	CHECK(Put(store, coat, "Strands", 1e6f));
	CHECK(Read<float>(store, coat, "Strands") == 1200.0f);
	const Name before = row().MaterialTexture1;
	CHECK_FALSE(Put(store, coat, "Drawn", Name("Feathers")));
	CHECK_FALSE(Put(store, coat, "Style", std::string("strand:feathers=1")));
	CHECK_FALSE(Put(store, coat, "Comb", std::numeric_limits<float>::quiet_NaN()));
	CHECK_FALSE(Put(store, coat, "Size", std::numeric_limits<float>::infinity()));
	CHECK(row().MaterialTexture1 == before);

	// An inspector shows only what the drawing reads.
	const auto shown = [&](const char *name) { return Property(name).Applies(store, coat); };
	CHECK(shown("Ground"));
	CHECK_FALSE(shown("Path1"));
	CHECK(Put(store, coat, "Drawn", Name("Curves")));
	CHECK_FALSE(shown("Ground"));
	CHECK(shown("Path1"));

	// The numbers of the shader and the picture go where a Material keeps them.
	CHECK(Put(store, coat, "Height", 0.05f));
	CHECK(row().Parameters[FurLayout().Find("height")->Offset] == 0.05f);
	CHECK(row().ParameterMask == 1u << FurLayout().Find("height")->Offset);
	CHECK(Put(store, coat, "CoatMap", Name("coat.atex")));
	CHECK(row().MaterialTexture0 == Name("coat.atex"));

	// Writing what is there already draws nothing again.
	store.Observe<MaterialRef>();
	const uint64_t writes = store.ComponentChangeVersion<MaterialRef>();
	CHECK(Put(store, coat, "Height", 0.05f));
	CHECK(Put(store, coat, "Drawn", Name("Curves")));
	CHECK(Put(store, coat, "CoatMap", Name("coat.atex")));
	CHECK(store.ComponentChangeVersion<MaterialRef>() == writes);
}

TEST_CASE("a Fur in a model is worn by what has no Material there", "[scene][materials][fur]") {
	RegisterSceneClasses();
	Store store("fur.models");
	InstallServices(store);
	const Entity workspace = WorkspaceOf(store);
	const auto make = [&](engine::ecs::ClassId type, const char *name, Entity parent) {
		const Entity made = store.CreateInstance(type, name);
		REQUIRE(store.SetParent(made, parent));
		return made;
	};
	const auto look = [&](Entity fur, const char *text) {
		store.GetMutable<MaterialRef>(fur)->MaterialTexture1 = Name(text);
	};
	const Entity fox = make(ModelClass(), "Fox", workspace), legs = make(ModelClass(), "Legs", fox);
	const Entity body = make(PartClass(), "Body", fox), leg = make(PartClass(), "Leg", legs);
	const Entity eye = make(PartClass(), "Eye", fox), stone = make(PartClass(), "Stone", workspace);
	const Entity glass = make(MaterialClass(), "Glass", eye);

	// What a frame wrote, what a host that resolves nothing works out, and what is asked for agree.
	const auto wears = [&](Entity part, Entity material) {
		INFO(store.InstanceNameOf(part).Text());
		CHECK(MaterialOf(store, part) == material);
		const SurfaceAppearance held = *store.Get<SurfaceAppearance>(part);
		CHECK(held.SharedTexture1 == MaterialLook(store, material).SharedTexture1);
		CHECK(held.Shader == MaterialLook(store, material).Shader);
		CHECK(held.Dressed == (material != NULL_ENTITY));
		CHECK(ResolvedAppearance(store, part) == held);
	};
	SyncMaterials(store);
	wears(body, NULL_ENTITY);

	const Entity red = make(FurClass(), "Red", fox);
	look(red, "strand:layers=8");
	SyncMaterials(store);
	wears(body, red);
	wears(leg, red);
	wears(eye, glass);
	wears(stone, NULL_ENTITY);

	// From here on only what moved is worked out again.
	const auto resolved = [&] { return MaterialsOf(store).PartsResolved; };
	look(red, "strand:layers=9");
	uint64_t before = resolved();
	SyncMaterials(store);
	wears(body, red);
	wears(leg, red);
	CHECK(resolved() - before <= 4);

	// The nearest model wins, and the last Fur in it.
	const Entity sock = make(FurClass(), "Sock", legs), last = make(FurClass(), "Last", legs);
	look(sock, "strand:layers=10");
	look(last, "strand:layers=11");
	SyncMaterials(store);
	wears(leg, last);
	wears(body, red);
	store.DestroyInstance(last);
	SyncMaterials(store);
	wears(leg, sock);

	// A model that is moved takes what it holds with it, though only the model was written.
	REQUIRE(store.SetParent(sock, fox));
	SyncMaterials(store);
	wears(leg, sock);
	wears(body, sock);
	before = resolved();
	REQUIRE(store.SetParent(legs, workspace));
	SyncMaterials(store);
	wears(leg, NULL_ENTITY);
	REQUIRE(store.SetParent(legs, fox));
	SyncMaterials(store);
	wears(leg, sock);
	CHECK(resolved() - before <= 8);

	// A part that loses its own Material falls back to the model's, and one may be pointed at any Fur.
	store.DestroyInstance(glass);
	SyncMaterials(store);
	wears(eye, sock);
	REQUIRE(Put(store, stone, "MaterialInstance", red));
	SyncMaterials(store);
	wears(stone, red);

	// The world itself is no model that wears a coat.
	REQUIRE(store.SetParent(sock, workspace));
	REQUIRE(store.SetParent(red, workspace));
	SyncMaterials(store);
	wears(body, NULL_ENTITY);
	wears(leg, NULL_ENTITY);
	wears(stone, red);

	// Keywords compose a surface, for a whole model too.
	REQUIRE(store.SetParent(red, fox));
	store.GetMutable<MaterialRef>(red)->Keywords = Name("LONG");
	SyncMaterials(store);
	CHECK(store.Get<SurfaceAppearance>(body)->Shader != Name("engine.Fur"));
	CHECK(store.Get<SurfaceAppearance>(body)->Shader == store.Get<SurfaceAppearance>(leg)->Shader);
}
