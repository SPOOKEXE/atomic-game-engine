// A `SurfaceEffect` grade, and for physical particles a shader, carried by
// content that is not a surface camera: materials, particle fields and clouds.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/MakeDrawInstance.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/content/ContentEffect.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/PhysicalParticleField.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <vector>

TEST_SUITE_ID("engine.scene.contenteffect")

using engine::core::Name;
using engine::ecs::Classes;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::ContentEffect;
using engine::scene::ContentEffectOf;
using engine::scene::SurfaceAppearance;
using engine::scene::SurfaceEffect;

namespace {
	Store Fresh(const char *name) {
		engine::scene::RegisterSceneComponents();
		engine::scene::RegisterSceneClasses();
		return Store(name);
	}

	Entity Make(Store &store, const char *className, Entity parent = NULL_ENTITY) {
		const Entity made = store.CreateInstance(Classes::Find(Name(className)), className);
		REQUIRE(made != NULL_ENTITY);
		if (parent != NULL_ENTITY) REQUIRE(store.SetParent(made, parent));
		return made;
	}

	bool SetEffect(Store &store, Entity instance, const char *effect) {
		const Name value(effect);
		return store.SetProperty(instance, Name("Effect"), &value, sizeof(value));
	}

	Name EffectOf(Store &store, Entity instance) {
		Name value;
		REQUIRE(store.GetProperty(instance, Name("Effect"), &value, sizeof(value)));
		return value;
	}
}

TEST_CASE("graded content reads None until an effect is written", "[scene][effects]") {
	Store store = Fresh("contenteffect.property");
	for (const char *className : {"Material", "PhysicalParticleField", "GpuParticleField", "CloudCompute"}) {
		const Entity instance = Make(store, className);
		CHECK(store.Get<ContentEffect>(instance) == nullptr);
		CHECK(EffectOf(store, instance) == Name("None"));

		REQUIRE(SetEffect(store, instance, "Thermal"));
		CHECK(ContentEffectOf(store, instance) == SurfaceEffect::Thermal);
		CHECK(EffectOf(store, instance) == Name("Thermal"));
		CHECK_FALSE(SetEffect(store, instance, "Infrared"));
		CHECK(ContentEffectOf(store, instance) == SurfaceEffect::Thermal);
	}
}

TEST_CASE("a material's effect reaches the parts wearing it and leaves with it", "[scene][effects]") {
	Store store = Fresh("contenteffect.material");
	const Entity part = Make(store, "Part");
	const Entity material = Make(store, "Material", part);
	REQUIRE(SetEffect(store, material, "NightVision"));

	REQUIRE(engine::scene::ResolveMaterials(store) == 1);
	const SurfaceAppearance *appearance = store.Get<SurfaceAppearance>(part);
	REQUIRE(appearance != nullptr);
	CHECK(appearance->Effect == SurfaceEffect::NightVision);
	const engine::scene::DrawInstance graded =
		engine::scene::MakeDrawInstance({}, {}, {}, appearance, nullptr, 0);
	CHECK(graded.Effect == SurfaceEffect::NightVision);

	// The grade is part of what a cached surface image depends on.
	engine::scene::DrawInstance plain = graded;
	plain.Effect = SurfaceEffect::None;
	CHECK(engine::scene::SignatureOf({&plain, 1}) != engine::scene::SignatureOf({&graded, 1}));

	store.DestroyInstance(material);
	engine::scene::ResolveMaterials(store);
	CHECK(store.Get<SurfaceAppearance>(part)->Effect == SurfaceEffect::None);
}

TEST_CASE("physical particles wear their field's shader and grade", "[scene][effects][particles]") {
	Store store = Fresh("contenteffect.physical");
	const Entity field = Make(store, "PhysicalParticleField");
	REQUIRE(SetEffect(store, field, "Cctv"));
	const Name shader("HailSurface");
	REQUIRE(store.SetProperty(field, Name("Shader"), &shader, sizeof(shader)));

	engine::scene::PhysicalParticleRecord record;
	record.Field = field;
	record.Alpha = 1.0f;
	record.Particles.push_back({});
	store.SetResource(engine::scene::PhysicalParticleWorld{{record}});

	std::vector<engine::scene::DrawInstance> rows;
	engine::scene::AppendPhysicalParticleRows(store, rows);
	REQUIRE(rows.size() == 1);
	CHECK(rows.front().Shader == shader);
	CHECK(rows.front().Effect == SurfaceEffect::Cctv);

	// The library compiles what the field names, as it does for a material.
	std::vector<Name> demanded;
	engine::scene::DemandedSurfaceShaders(store, demanded);
	CHECK(std::find(demanded.begin(), demanded.end(), shader) != demanded.end());
}

TEST_CASE(
	"the drawn cloud's grade reaches the environment and survives a save", "[scene][effects][atmosphere]"
) {
	Store store = Fresh("contenteffect.clouds");
	engine::scene::InstallServices(store);
	const Entity lighting = store.FindFirstRoot("Lighting");
	REQUIRE(lighting != NULL_ENTITY);
	const Entity cloud = Make(store, "CloudCompute", lighting);
	CHECK(engine::scene::EnvironmentOf(store).CloudEffect == SurfaceEffect::None);

	REQUIRE(SetEffect(store, cloud, "Swirl"));
	CHECK(engine::scene::EnvironmentOf(store).CloudEffect == SurfaceEffect::Swirl);
	const Name hook("CloudHook");
	REQUIRE(store.SetProperty(cloud, Name("ContentShader"), &hook, sizeof(hook)));
	CHECK(engine::scene::EnvironmentOf(store).CloudShader == hook);

	engine::core::ByteWriter saved;
	REQUIRE(store.Save(saved));
	Store loaded("contenteffect.clouds_loaded");
	engine::core::ByteReader reader(saved.Bytes());
	REQUIRE(loaded.Load(reader));
	CHECK(engine::scene::EnvironmentOf(loaded).CloudEffect == SurfaceEffect::Swirl);
	CHECK(engine::scene::EnvironmentOf(loaded).CloudShader == hook);
}
