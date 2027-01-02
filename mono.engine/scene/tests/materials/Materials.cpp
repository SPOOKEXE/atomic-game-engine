// What a part is made of, once a material is content rather than a word.
//
// **The failure this exists to prevent is the one the enum had for four
// versions and nothing reported.** `part.Material = "Wood"` was accepted,
// round-tripped, saved and replicated, and no renderer sampled anything
// different for it - a property that looked like it worked, on the most obvious
// control in the properties panel. So what is pinned here is the whole of what
// replaces it: an instance names an asset, a catalogue says what that asset
// resolves to, and one pass puts the answer where the draw path already looks.

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/DrawInstance.hpp>
#include <engine/scene/MakeDrawInstance.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scene.materials")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::scene::ColourMapOf;
using engine::scene::MaterialBinding;
using engine::scene::MaterialClass;
using engine::scene::MaterialMaps;
using engine::scene::MaterialOf;
using engine::scene::MaterialRef;
using engine::scene::RecordMaterial;
using engine::scene::ResolveMaterials;
using engine::scene::SurfaceAppearance;
using engine::scene::SyncMaterials;

namespace {
	// **Registered before the store exists**, for `TextureCatalogue`'s reason in
	// full: `MaterialsOf` sets a resource, `SetResource` keys on a component id,
	// and an id minted before the explicit registration lands takes the
	// compiler's spelling of the type.
	Store Fresh(const char *name) {
		engine::scene::RegisterSceneComponents();
		engine::scene::RegisterSceneClasses();
		return Store(name);
	}

	// A part with a `Material` child naming `asset`, and the child's entity.
	Entity Dress(Store &store, Entity part, const Name &asset) {
		const Entity material = store.CreateInstance(MaterialClass(), "Material");
		REQUIRE(material != NULL_ENTITY);
		REQUIRE(store.SetParent(material, part));

		MaterialRef *ref = store.GetMutable<MaterialRef>(material);
		REQUIRE(ref != nullptr);
		ref->Asset = asset;
		return material;
	}

	Entity Make(Store &store, const char *klass, const char *name) {
		const Entity made = store.CreateInstance(engine::ecs::Classes::Find(Name(klass)), name);
		REQUIRE(made != NULL_ENTITY);
		return made;
	}

	bool Bind(Store &store, Entity part, Entity material) {
		return store.SetProperty(part, Name("MaterialInstance"), &material, sizeof(material));
	}

	Entity Bound(const Store &store, Entity part) {
		Entity held = part;
		REQUIRE(store.GetProperty(part, Name("MaterialInstance"), &held, sizeof(held)));
		return held;
	}

	Name ColourOf(Store &store, Entity part) {
		return store.Get<SurfaceAppearance>(part)->ColourMap;
	}

	uint64_t Writes(const Store &store) {
		return store.ComponentChangeVersion<SurfaceAppearance>();
	}
}

TEST_CASE("the material class is an instance rather than a part", "[scene][materials]") {
	Fresh("materials.class");

	const engine::ecs::ClassId material = MaterialClass();
	REQUIRE(material.IsValid());

	// **Not a `PVInstance`, for `Attachment`'s reason.** A `PVInstance` carries
	// a `Transform` - a world-space placement - and a material has no place of
	// its own. Two of those on one row is two opinions about where a thing is.
	CHECK(engine::ecs::Classes::IsA(material, engine::ecs::Classes::Find(Name("Instance"))));
	CHECK_FALSE(engine::ecs::Classes::IsA(material, engine::ecs::Classes::Find(Name("PVInstance"))));
}

TEST_CASE("the catalogue resolves what was recorded and nothing else", "[scene][materials]") {
	Store store = Fresh("materials.catalogue");

	// **The pass leaves an untouched world untouched.** `ColourMapOf` is the
	// non-creating reader precisely so this holds, and the resolved set is
	// recorded only when there is something to remember, so a world with no
	// materials acquires no catalogue.
	const Entity plain = store.CreateInstance(engine::ecs::Classes::Find(Name("Part")), "Plain");
	REQUIRE(plain != NULL_ENTITY);
	CHECK(ResolveMaterials(store) == 0);
	CHECK_FALSE(ColourMapOf(store, Name("materials/nothing.amat")).IsValid());
	CHECK_FALSE(store.HasResource<engine::scene::MaterialCatalogue>());

	const Name material("materials/ambientcg/Bricks075A.amat");
	const Name colour("materials/ambientcg/Bricks075A_Color.atex");
	REQUIRE(RecordMaterial(store, material, MaterialMaps{.Colour = colour}));
	CHECK(ColourMapOf(store, material).Colour == colour);

	// **An unknown material and an untextured one give the same answer on
	// purpose.** Neither is something to sample, and the renderer draws its own
	// default either way.
	CHECK_FALSE(ColourMapOf(store, Name("materials/nothing.amat")).IsValid());
	REQUIRE(RecordMaterial(store, Name("materials/blank.amat"), MaterialMaps{.Colour = Name()}));
	CHECK_FALSE(ColourMapOf(store, Name("materials/blank.amat")).IsValid());
}

TEST_CASE("every PBR map resolves onto the surface appearance", "[scene][materials]") {
	Store store = Fresh("materials.pbr");

	const Name asset("materials/pbr.amat");
	const MaterialMaps maps{
		.Colour = Name("pbr-colour"),
		.Normal = Name("pbr-normal"),
		.Roughness = Name("pbr-roughness"),
		.Occlusion = Name("pbr-occlusion"),
		.Height = Name("pbr-height"),
		.Metalness = Name("pbr-metalness"),
		.Emissive = Name("pbr-emissive"),
		.SpecularFactor = 0.35f,
		.TransmissionFactor = 0.2f,
		.IndexOfRefraction = 2.4f,
		.Thickness = 1.25f,
	};
	REQUIRE(RecordMaterial(store, asset, maps));

	const Entity part = store.CreateInstance(engine::ecs::Classes::Find(Name("Part")), "PBR");
	REQUIRE(part != NULL_ENTITY);
	Dress(store, part, asset);
	REQUIRE(ResolveMaterials(store) == 1);

	const SurfaceAppearance *appearance = store.Get<SurfaceAppearance>(part);
	REQUIRE(appearance != nullptr);
	CHECK(appearance->ColourMap == maps.Colour);
	CHECK(appearance->NormalMap == maps.Normal);
	CHECK(appearance->RoughnessMap == maps.Roughness);
	CHECK(appearance->OcclusionMap == maps.Occlusion);
	CHECK(appearance->HeightMap == maps.Height);
	CHECK(appearance->MetalnessMap == maps.Metalness);
	CHECK(appearance->EmissiveMap == maps.Emissive);
	CHECK(appearance->SpecularFactor == maps.SpecularFactor);
	CHECK(appearance->TransmissionFactor == maps.TransmissionFactor);
	CHECK(appearance->IndexOfRefraction == maps.IndexOfRefraction);
	CHECK(appearance->Thickness == maps.Thickness);

	CHECK(MaterialMaps{.Emissive = maps.Emissive}.IsValid());
	CHECK(MaterialMaps{.Metalness = maps.Metalness}.IsValid());

	// A packed map retains only the channels it selects; the rest read as
	// unused (255).
	const MaterialMaps packed{
		.PackedPbr = Name("pbr-orm"),
		.RoughnessChannel = 1,
		.OcclusionChannel = 0,
		.MetalnessChannel = 2,
	};
	const Name packedAsset("materials/packed.amat");
	REQUIRE(RecordMaterial(store, packedAsset, packed));
	const Entity packedPart = store.CreateInstance(engine::ecs::Classes::Find(Name("Part")), "Packed");
	Dress(store, packedPart, packedAsset);
	REQUIRE(ResolveMaterials(store) == 2);
	const SurfaceAppearance *packedAppearance = store.Get<SurfaceAppearance>(packedPart);
	REQUIRE(packedAppearance != nullptr);
	CHECK(packedAppearance->PackedPbrMap == packed.PackedPbr);
	CHECK(packedAppearance->RoughnessChannel == 1);
	CHECK(packedAppearance->OcclusionChannel == 0);
	CHECK(packedAppearance->MetalnessChannel == 2);
	CHECK(packedAppearance->HeightChannel == 255);
}

TEST_CASE(
	"a material dresses its parent part and undresses it when cleared, moved or deleted", "[scene][materials]"
) {
	Store store = Fresh("materials.lifecycle");

	const Name asset("materials/oak.amat");
	const Name colour("materials/oak_Color.atex");
	REQUIRE(RecordMaterial(store, asset, MaterialMaps{.Colour = colour}));

	const engine::ecs::ClassId partClass = engine::ecs::Classes::Find(Name("Part"));
	const Entity first = store.CreateInstance(partClass, "First");
	const Entity second = store.CreateInstance(partClass, "Second");
	REQUIRE(first != NULL_ENTITY);
	const Entity material = Dress(store, first, asset);

	// **`SurfaceAppearance::ColourMap` and not a field of its own**, because
	// that is what the draw-list pass already reads - `engine::render::CollectInstances`
	// is a batched parallel loop over a fixed signature and cannot follow a
	// child. `scene/Materials.hpp` carries the argument.
	CHECK(ResolveMaterials(store) == 1);
	CHECK(store.Get<SurfaceAppearance>(first)->ColourMap == colour);

	// **The case that makes `None` mean something.** The pass writes even when
	// it resolves to nothing, so setting a material back to none goes back to
	// the engine's default rather than leaving whatever it last pointed at.
	store.GetMutable<MaterialRef>(material)->Asset = Name();
	CHECK(ResolveMaterials(store) == 1);
	CHECK_FALSE(store.Get<SurfaceAppearance>(first)->ColourMap.IsValid());
	store.GetMutable<MaterialRef>(material)->Asset = asset;
	CHECK(ResolveMaterials(store) == 1);
	CHECK(store.Get<SurfaceAppearance>(first)->ColourMap == colour);

	// **The case a destruction hook would not catch**, and why the clear is a
	// difference between passes rather than a hook on the row leaving. Nothing
	// was destroyed: the row is alive and names a different parent.
	REQUIRE(store.SetParent(material, second));
	CHECK(ResolveMaterials(store) == 1);
	CHECK_FALSE(store.Get<SurfaceAppearance>(first)->ColourMap.IsValid());
	CHECK(store.Get<SurfaceAppearance>(second)->ColourMap == colour);

	// **D00032: deleting the material clears the part, and the pass never
	// visits the part directly.** The clear comes from the difference between
	// what this pass wrote and what the last one did, so it costs the number of
	// materials rather than the number of parts.
	store.DestroyInstance(material);
	CHECK(ResolveMaterials(store) == 0);
	CHECK_FALSE(store.Get<SurfaceAppearance>(second)->ColourMap.IsValid());

	// A `Material` at the root of a world is legal - an author drags one in
	// before deciding where it goes - and resolves onto nothing rather than
	// raising. Counted as unresolved, because nothing was written.
	const Entity loose = store.CreateInstance(MaterialClass(), "Loose");
	REQUIRE(loose != NULL_ENTITY);
	store.GetMutable<MaterialRef>(loose)->Asset = asset;
	CHECK(ResolveMaterials(store) == 0);
}

TEST_CASE("what a material gives is never in a save, and a load resolves it again", "[scene][materials]") {
	Store store = Fresh("materials.saved");
	const Entity brick = Make(store, "Material", "Brick");
	MaterialRef &ref = *store.GetMutable<MaterialRef>(brick);
	ref.ColourMap = Name("brick");
	ref.Shader = Name("toon");
	ref.Thickness = 4.0f;
	const Entity part = Make(store, "Part", "Wall");
	REQUIRE(Bind(store, part, brick));
	store.GetMutable<SurfaceAppearance>(part)->EmissiveStrength = 2.0f;

	engine::core::ByteWriter after;
	const auto bytesOf = [&] {
		const auto id = engine::ecs::Components::Of<SurfaceAppearance>();
		engine::core::ByteWriter row;
		engine::ecs::Components::Describe(id).Write(row, store.GetComponent(part, id), 1);
		return std::vector<std::byte>(row.Bytes().begin(), row.Bytes().end());
	};
	const auto unresolved = bytesOf();
	REQUIRE(ResolveMaterials(store) == 1);
	REQUIRE(ColourOf(store, part) == Name("brick"));
	CHECK(bytesOf() == unresolved);

	REQUIRE(store.Save(after));
	Store loaded = Fresh("materials.loaded");
	engine::core::ByteReader reader(after.Bytes());
	REQUIRE(loaded.Load(reader));
	CHECK_FALSE(ColourOf(loaded, part).IsValid());
	CHECK(loaded.Get<SurfaceAppearance>(part)->EmissiveStrength == 2.0f);
	SyncMaterials(loaded);
	CHECK(*loaded.Get<SurfaceAppearance>(part) == *store.Get<SurfaceAppearance>(part));
}

TEST_CASE("one part's look is worked out without writing a row", "[scene][materials]") {
	Store store = Fresh("materials.read");
	const Entity brick = Make(store, "Material", "Brick");
	store.GetMutable<MaterialRef>(brick)->ColourMap = Name("brick");
	const Entity part = Make(store, "Part", "Wall");
	REQUIRE(Bind(store, part, brick));
	store.GetMutable<SurfaceAppearance>(part)->EmissiveStrength = 2.0f;
	const auto look = [&] { return engine::scene::ResolvedAppearance(store, part); };
	CHECK(look().ColourMap == Name("brick"));
	CHECK(look().EmissiveStrength == 2.0f);
	CHECK_FALSE(ColourOf(store, part).IsValid());

	// A row resolved earlier is not trusted either.
	ResolveMaterials(store);
	store.GetMutable<MaterialRef>(brick)->ColourMap = Name("tile");
	CHECK(look().ColourMap == Name("tile"));
	REQUIRE(Bind(store, part, NULL_ENTITY));
	CHECK_FALSE(look().ColourMap.IsValid());
	CHECK(ColourOf(store, part) == Name("brick"));
}

TEST_CASE("a copied part that drops its material is cleared", "[scene][materials]") {
	Store store = Fresh("materials.copied");
	const Entity brick = Make(store, "Material", "Brick");
	store.GetMutable<MaterialRef>(brick)->ColourMap = Name("brick");
	const Entity part = Make(store, "Part", "Wall");
	REQUIRE(Bind(store, part, brick));
	ResolveMaterials(store);
	const Entity copy = store.CloneInstance(part);
	REQUIRE(Bind(store, copy, NULL_ENTITY));
	CHECK(ResolveMaterials(store) == 1);
	CHECK_FALSE(ColourOf(store, copy).IsValid());
	CHECK(ColourOf(store, part) == Name("brick"));
}

TEST_CASE("shader values come from the asset, then the material, then the part", "[scene][materials]") {
	Store store = Fresh("materials.values");
	const Name asset("materials/skin.amat");
	MaterialMaps maps{.Shader = Name("skin"), .Texture0 = Name("asset.t0"), .Texture1 = Name("asset.t1")};
	maps.Parameters[0] = 1.0f;
	maps.Parameters[1] = 2.0f;
	maps.Parameters[2] = 3.0f;
	maps.ParameterMask = 0b111;
	REQUIRE(RecordMaterial(store, asset, maps));
	const Entity part = store.CreateInstance(engine::ecs::Classes::Find(Name("MeshPart")), "Body");
	const Entity material = Dress(store, part, asset);
	ResolveMaterials(store);
	const auto draw = [&] {
		return engine::scene::MakeDrawInstance({}, {}, {}, store.Get<SurfaceAppearance>(part), nullptr, 1);
	};
	// The asset alone names the shader and every value.
	auto drawn = draw();
	CHECK(store.Get<SurfaceAppearance>(part)->Shader == Name("skin"));
	CHECK(drawn.MaterialTexture0 == Name("asset.t0"));
	CHECK(drawn.MaterialParameters[2] == 3.0f);
	CHECK(drawn.MaterialParameterMask == 0b111);

	// The material instance overrides what it sets.
	auto *ref = store.GetMutable<MaterialRef>(material);
	ref->MaterialTexture1 = Name("material.t1");
	ref->Parameters[1] = 20.0f;
	ref->Parameters[3] = 40.0f;
	ref->ParameterMask = 0b1010;
	ResolveMaterials(store);
	drawn = draw();
	CHECK(drawn.MaterialTexture0 == Name("asset.t0"));
	CHECK(drawn.MaterialTexture1 == Name("material.t1"));
	CHECK(drawn.MaterialParameters[0] == 1.0f);
	CHECK(drawn.MaterialParameters[1] == 20.0f);
	CHECK(drawn.MaterialParameters[3] == 40.0f);
	CHECK(drawn.MaterialParameterMask == 0b1111);

	// The part's own values win, and are left as they were authored.
	auto *own = store.GetMutable<SurfaceAppearance>(part);
	own->MaterialParameters[1] = 200.0f;
	own->MaterialParameterMask = 0b10;
	own->MaterialTexture0 = Name("part.t0");
	ResolveMaterials(store);
	drawn = draw();
	CHECK(drawn.MaterialParameters[1] == 200.0f);
	CHECK(drawn.MaterialParameters[3] == 40.0f);
	CHECK(drawn.MaterialTexture0 == Name("part.t0"));
	CHECK(store.Get<SurfaceAppearance>(part)->MaterialParameterMask == 0b10);

	// Without the material, only the part's own remain.
	store.Destroy(material);
	ResolveMaterials(store);
	drawn = draw();
	CHECK(drawn.MaterialParameterMask == 0b10);
	CHECK(drawn.MaterialTexture1 == Name());
	CHECK_FALSE(store.Get<SurfaceAppearance>(part)->Shader.IsValid());
}

TEST_CASE("a material's own maps and factors win over its asset's", "[scene][materials]") {
	Store store = Fresh("materials.own");
	const Name asset("materials/base.amat");
	REQUIRE(RecordMaterial(
		store,
		asset,
		{.Colour = Name("asset.colour"),
		 .Normal = Name("asset.normal"),
		 .RoughnessChannel = 1,
		 .SpecularFactor = 0.25f,
		 .Thickness = 2.0f,
		 .Scatter = Name("asset.scatter"),
		 .Scattering = 0.5f,
		 .Sparkle = 0.25f}
	));
	const Entity part = Make(store, "Part", "Wall");
	const Entity material = Dress(store, part, asset);

	const Name colour("own.colour"), packed("own.packed");
	REQUIRE(store.SetProperty(material, Name("ColorMap"), &colour, sizeof(colour)));
	REQUIRE(store.SetProperty(material, Name("PackedPbrMap"), &packed, sizeof(packed)));
	const int32_t channel = 2, badChannel = 4;
	REQUIRE(store.SetProperty(material, Name("PackedMetalnessChannel"), &channel, sizeof(channel)));
	CHECK_FALSE(store.SetProperty(material, Name("PackedMetalnessChannel"), &badChannel, sizeof(badChannel)));
	const float specular = 0.75f, tooMuch = 1.5f;
	REQUIRE(store.SetProperty(material, Name("SpecularFactor"), &specular, sizeof(specular)));
	CHECK_FALSE(store.SetProperty(material, Name("SpecularFactor"), &tooMuch, sizeof(tooMuch)));
	const float sparkle = 0.75f, grains = 900.0f, tooMany = 9000.0f;
	REQUIRE(store.SetProperty(material, Name("Sparkle"), &sparkle, sizeof(sparkle)));
	CHECK_FALSE(store.SetProperty(material, Name("Sparkle"), &tooMuch, sizeof(tooMuch)));
	CHECK_FALSE(store.SetProperty(material, Name("Scattering"), &tooMuch, sizeof(tooMuch)));
	REQUIRE(store.SetProperty(material, Name("SparkleGrains"), &grains, sizeof(grains)));
	CHECK_FALSE(store.SetProperty(material, Name("SparkleGrains"), &tooMany, sizeof(tooMany)));
	bool named = false;
	for (const auto &property : engine::ecs::Classes::Describe(MaterialClass()).Properties)
		named =
			named || (property.Name == Name("ColorMap") && property.Type == engine::ecs::PropertyType::Name);
	CHECK(named);

	REQUIRE(ResolveMaterials(store) == 1);
	const SurfaceAppearance &row = *store.Get<SurfaceAppearance>(part);
	CHECK(row.ColourMap == colour);
	CHECK(row.NormalMap == Name("asset.normal"));
	CHECK(row.PackedPbrMap == packed);
	CHECK(row.MetalnessChannel == 2);
	CHECK(row.RoughnessChannel == 1);
	CHECK(row.SpecularFactor == 0.75f);
	CHECK(row.Thickness == 2.0f);
	CHECK(row.IndexOfRefraction == 1.5f);
	CHECK(row.ScatterMap == Name("asset.scatter"));
	CHECK(row.Scattering == 0.5f);
	CHECK(row.Sparkle == 0.75f);
	CHECK(row.SparkleGrains == 900.0f);

	// Back to the default is back to the asset's.
	const Name none;
	REQUIRE(store.SetProperty(material, Name("ColorMap"), &none, sizeof(none)));
	ResolveMaterials(store);
	CHECK(ColourOf(store, part) == Name("asset.colour"));

	// A shader with maps of its own gives them, and takes them back with it.
	MaterialRef &ref = *store.GetMutable<MaterialRef>(material);
	ref = {.Asset = {}, .Shader = Name("toon")};
	ref.NormalMap = Name("own.normal");
	ResolveMaterials(store);
	CHECK(store.Get<SurfaceAppearance>(part)->NormalMap == Name("own.normal"));
	CHECK_FALSE(ColourOf(store, part).IsValid());
	store.GetMutable<MaterialRef>(material)->NormalMap = {};
	ResolveMaterials(store);
	CHECK_FALSE(store.Get<SurfaceAppearance>(part)->NormalMap.IsValid());
	CHECK(store.Get<SurfaceAppearance>(part)->Shader == Name("toon"));
}

TEST_CASE("many parts wear the material they are pointed at", "[scene][materials]") {
	Store store = Fresh("materials.shared");
	const Entity oak = Make(store, "Material", "Oak");
	const Entity pine = Make(store, "Material", "Pine");
	store.GetMutable<MaterialRef>(oak)->ColourMap = Name("oak");
	store.GetMutable<MaterialRef>(pine)->ColourMap = Name("pine");
	const Entity first = Make(store, "Part", "First");
	const Entity second = Make(store, "MeshPart", "Second");
	const Entity cloth = Make(store, "ClothLattice", "Cloth");

	CHECK(Bound(store, first) == NULL_ENTITY);
	CHECK_FALSE(store.Has<MaterialBinding>(first));
	CHECK_FALSE(Bind(store, first, second));
	for (const Entity part : {first, second, cloth})
		REQUIRE(Bind(store, part, oak));
	CHECK(Bound(store, first) == oak);
	REQUIRE(SyncMaterials(store) == 3);
	for (const Entity part : {first, second, cloth})
		CHECK(ColourOf(store, part) == Name("oak"));

	// Nothing moved, so nothing is written and nothing distrusts the column.
	const uint64_t still = Writes(store);
	CHECK(SyncMaterials(store) == 3);
	CHECK(ResolveMaterials(store) == 3);
	CHECK(Writes(store) == still);

	// One rebind writes one row.
	REQUIRE(Bind(store, second, pine));
	SyncMaterials(store);
	CHECK(ColourOf(store, second) == Name("pine"));
	CHECK(Writes(store) == still + 1);

	// A live change shows on every part that shares it.
	store.GetMutable<MaterialRef>(oak)->ColourMap = Name("oak.worn");
	SyncMaterials(store);
	CHECK(ColourOf(store, first) == Name("oak.worn"));
	CHECK(ColourOf(store, cloth) == Name("oak.worn"));
	CHECK(ColourOf(store, second) == Name("pine"));

	// A binding wins over a child, which shows once the binding has gone.
	const Entity child = Make(store, "Material", "Child");
	store.GetMutable<MaterialRef>(child)->ColourMap = Name("child");
	REQUIRE(store.SetParent(child, first));
	SyncMaterials(store);
	CHECK(MaterialOf(store, first) == oak);
	CHECK(ColourOf(store, first) == Name("oak.worn"));
	store.DestroyInstance(oak);
	SyncMaterials(store);
	CHECK(Bound(store, first) == NULL_ENTITY);
	CHECK(MaterialOf(store, first) == child);
	CHECK(ColourOf(store, first) == Name("child"));
	CHECK_FALSE(ColourOf(store, cloth).IsValid());

	// A child moved to another part takes its look along.
	REQUIRE(store.SetParent(child, cloth));
	SyncMaterials(store);
	CHECK_FALSE(ColourOf(store, first).IsValid());
	CHECK(ColourOf(store, cloth) == Name("child"));

	REQUIRE(Bind(store, second, NULL_ENTITY));
	CHECK_FALSE(store.Has<MaterialBinding>(second));
	SyncMaterials(store);
	CHECK_FALSE(ColourOf(store, second).IsValid());
}

TEST_CASE("a resolve follows a reloaded asset and a row that arrived from a server", "[scene][materials]") {
	Store store = Fresh("materials.arrivals");
	const Name asset("materials/live.amat");
	const Entity material = Make(store, "Material", "Live");
	store.GetMutable<MaterialRef>(material)->Asset = asset;
	const Entity part = Make(store, "Part", "Wall");
	REQUIRE(Bind(store, part, material));
	SyncMaterials(store);
	CHECK_FALSE(ColourOf(store, part).IsValid());

	REQUIRE(RecordMaterial(store, asset, {.Colour = Name("first")}));
	SyncMaterials(store);
	CHECK(ColourOf(store, part) == Name("first"));
	REQUIRE(RecordMaterial(store, asset, {.Colour = Name("second")}));
	SyncMaterials(store);
	CHECK(ColourOf(store, part) == Name("second"));

	// The server sends its whole row, with what it authored and no maps.
	SurfaceAppearance arrived;
	arrived.EmissiveStrength = 3.0f;
	store.Set(part, arrived);
	SyncMaterials(store);
	CHECK(ColourOf(store, part) == Name("second"));
	CHECK(store.Get<SurfaceAppearance>(part)->EmissiveStrength == 3.0f);

	// After the change marks were cleared between frames too.
	store.Set(part, arrived);
	store.ClearChanges();
	SyncMaterials(store);
	CHECK(ColourOf(store, part) == Name("second"));
}

TEST_CASE("a copy shares an outside material and keeps its own inside one", "[scene][materials]") {
	Store store = Fresh("materials.clone");
	const Entity shared = Make(store, "Material", "Shared");
	const Entity model = Make(store, "Model", "House");
	const Entity wall = Make(store, "Part", "Wall");
	const Entity roof = Make(store, "Part", "Roof");
	const Entity tiles = Make(store, "Material", "Tiles");
	for (const Entity child : {wall, roof, tiles})
		REQUIRE(store.SetParent(child, model));
	REQUIRE(Bind(store, wall, shared));
	REQUIRE(Bind(store, roof, tiles));

	const Entity copy = store.CloneInstance(model);
	REQUIRE(copy != NULL_ENTITY);
	const Entity copiedTiles = store.FindFirstChild(copy, "Tiles");
	REQUIRE(copiedTiles != tiles);
	CHECK(Bound(store, store.FindFirstChild(copy, "Wall")) == shared);
	CHECK(Bound(store, store.FindFirstChild(copy, "Roof")) == copiedTiles);
	CHECK(Bound(store, roof) == tiles);
}

TEST_CASE("a material and its users survive a snapshot", "[scene][materials]") {
	Store store = Fresh("materials.snapshot");
	const Entity material = Make(store, "Material", "Brick");
	MaterialRef &ref = *store.GetMutable<MaterialRef>(material);
	ref.Asset = Name("brick.amat");
	ref.Shader = Name("toon");
	ref.HeightMap = Name("brick.height");
	ref.HeightChannel = 3;
	ref.IndexOfRefraction = 2.0f;
	ref.ScatterMap = Name("brick.scatter");
	ref.Scattering = 0.5f;
	ref.Sparkle = 0.25f;
	ref.SparkleGrains = 700.0f;
	const Entity part = Make(store, "Part", "Wall");
	REQUIRE(Bind(store, part, material));

	engine::core::ByteWriter writer;
	REQUIRE(store.Save(writer));
	Store loaded = Fresh("materials.snapshot.loaded");
	engine::core::ByteReader reader(writer.Bytes());
	REQUIRE(loaded.Load(reader));
	CHECK(Bound(loaded, part) == material);
	const MaterialRef &held = *loaded.Get<MaterialRef>(material);
	CHECK(held.Asset == Name("brick.amat"));
	CHECK(held.HeightMap == Name("brick.height"));
	CHECK(held.HeightChannel == 3);
	CHECK(held.IndexOfRefraction == 2.0f);
	CHECK(held.ScatterMap == Name("brick.scatter"));
	CHECK(held.Scattering == 0.5f);
	CHECK(held.Sparkle == 0.25f);
	CHECK(held.SparkleGrains == 700.0f);

	// A row with maps from before a material scattered ends where those values begin.
	{
		const auto &type = engine::ecs::Components::Describe(engine::ecs::Components::Of<MaterialRef>());
		MaterialRef plain = held;
		plain.ScatterMap = {};
		engine::core::ByteWriter row, tail;
		type.Write(row, &plain, 1);
		tail.WriteName(Name());
		std::vector<std::byte> bytes(row.Bytes().begin(), row.Bytes().end());
		bytes.resize(bytes.size() - tail.Bytes().size() - 3 * sizeof(float));
		std::fill_n(bytes.begin(), 4, std::byte{0xFF});
		engine::core::ByteReader input(bytes);
		MaterialRef read = held;
		type.Read(input, &read, 1);
		CHECK_FALSE(input.Failed());
		CHECK(input.Remaining() == 0);
		CHECK(read.HeightMap == Name("brick.height"));
		CHECK(read.Scattering == 0.0f);
		CHECK(read.Sparkle == 0.0f);
	}

	// A row from before a material held maps opens with its asset's name.
	engine::core::ByteWriter older;
	older.WriteName(Name("old.amat"));
	older.WriteName(Name("old.shader"));
	for (int name = 0; name < 3; ++name)
		older.WriteName(Name());
	older.WriteUInt16(1);
	for (int value = 0; value < 16; ++value)
		older.WriteFloat(4.0f);
	engine::core::ByteReader old(older.Bytes());
	MaterialRef read;
	engine::ecs::Components::Describe(engine::ecs::Components::Of<MaterialRef>()).Read(old, &read, 1);
	CHECK_FALSE(old.Failed());
	CHECK(old.Remaining() == 0);
	CHECK(read.Asset == Name("old.amat"));
	CHECK(read.Shader == Name("old.shader"));
	CHECK(read.Parameters[15] == 4.0f);
	CHECK(read.SpecularFactor == 1.0f);
}
