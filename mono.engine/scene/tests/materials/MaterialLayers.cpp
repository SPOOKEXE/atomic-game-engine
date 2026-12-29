#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/content/ContentEffect.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/content/TileSets.hpp>
#include <engine/scene/environment/SurfaceWetness.hpp>
#include <engine/scene/materials/MaterialLayers.hpp>
#include <engine/scene/materials/MaterialLayout.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <random>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.scene.materiallayers")

using namespace engine;
using namespace engine::scene;

namespace {
	struct World {
		ecs::Store Store{"layers"};
		ecs::Entity Part;
		World() {
			RegisterSceneComponents();
			RegisterSceneClasses();
			Part = Store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")), "body");
		}
		void Module(const char *name, const char *code) {
			const auto module = Store.CreateInstance(ShaderModuleClass(), name);
			REQUIRE(SetShaderSource(Store, module, code));
		}
		ecs::Entity Layer(const char *shader, int32_t order) {
			const auto layer = Store.CreateInstance(MaterialLayerClass(), shader);
			auto *held = Store.GetMutable<MaterialLayer>(layer);
			held->Shader = core::Name(shader);
			held->Order = order;
			REQUIRE(Store.SetParent(layer, Part));
			return layer;
		}
		core::Name Shader() {
			(void)ResolveMaterials(Store);
			return Store.Get<SurfaceAppearance>(Part)->Shader;
		}
		std::string Source() {
			return ShaderTextOf(Store, Shader()).Code;
		}
	};
	const char *const MUD = "#pragma parameter float dirt = 0.5\n#pragma texture masks\n"
							"void Layer(SurfaceInput i, inout SurfaceOutput o) { o.Roughness = dirt; }\n";
	const char *const PAINT =
		"void Layer(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(1, 0, 0); }\n";
}

TEST_CASE("layers compose in order and removing them restores the part", "[scene][material]") {
	World world;
	world.Module("mud", MUD);
	world.Module("paint", PAINT);
	CHECK_FALSE(world.Shader().IsValid());
	const auto mud = world.Layer("mud", 5);
	const auto paint = world.Layer("paint", 1);
	const core::Name stacked = world.Shader();
	REQUIRE(stacked.IsValid());
	const std::string first = world.Source();
	CHECK(first.find("#include \"paint\"") < first.find("#include \"mud\""));
	world.Store.GetMutable<MaterialLayer>(paint)->Order = 9;
	const std::string second = world.Source();
	CHECK(second.find("#include \"mud\"") < second.find("#include \"paint\""));

	// A demanded shader, and one a save does not hold.
	std::vector<core::Name> demanded;
	DemandedShaders(world.Store, demanded);
	CHECK(std::find(demanded.begin(), demanded.end(), world.Shader()) != demanded.end());
	core::ByteWriter image;
	CHECK(world.Store.Save(image));

	world.Store.Destroy(mud);
	world.Store.Destroy(paint);
	CHECK_FALSE(world.Shader().IsValid());
	DemandedShaders(world.Store, demanded);
	CHECK(demanded.empty());
}

TEST_CASE("opacity moves a parameter and not the shader", "[scene][material]") {
	World world;
	world.Module("paint", PAINT);
	const auto layer = world.Layer("paint", 0);
	const core::Name before = world.Shader();
	const auto row = [&] { return *world.Store.Get<SurfaceAppearance>(world.Part); };
	CHECK(row().SharedParameterMask == 1);
	CHECK(row().SharedParameters[0] == 1.0f);
	world.Store.GetMutable<MaterialLayer>(layer)->Opacity = 0.25f;
	CHECK(world.Shader() == before);
	CHECK(row().SharedParameters[0] == 0.25f);
	// The part's own values are the author's and stay empty.
	CHECK(FormatMaterialParameters(row()).empty());
}

TEST_CASE("a wetness that nothing reads wears the stock Wet layer", "[scene][material]") {
	World world;
	const auto shader = [&] {
		(void)SyncMaterials(world.Store);
		return world.Store.Get<SurfaceAppearance>(world.Part)->Shader;
	};
	const auto wets = [&] {
		const std::string code = shader().IsValid() ? world.Source() : std::string();
		size_t count = 0;
		for (size_t at = code.find("#include \"Wet\""); at != std::string::npos;
			 at = code.find("#include \"Wet\"", at + 1))
			count++;
		return count;
	};
	CHECK_FALSE(shader().IsValid());
	const auto wetness = world.Store.CreateInstance(SurfaceWetnessClass(), "Wetness");
	REQUIRE(world.Store.SetParent(wetness, world.Part));
	CHECK(wets() == 1);
	world.Store.GetMutable<SurfaceWetness>(wetness)->Enabled = false;
	CHECK_FALSE(shader().IsValid());
	world.Store.GetMutable<SurfaceWetness>(wetness)->Enabled = true;
	CHECK(wets() == 1);

	// It lies over what the author put there, and one they put there themselves is the only one.
	world.Module("paint", PAINT);
	const auto paint = world.Layer("paint", 5);
	(void)shader();
	const std::string painted = world.Source();
	CHECK(painted.find("#include \"paint\"") < painted.find("#include \"Wet\""));
	const auto own = world.Layer("Wet", 1);
	CHECK(wets() == 1);
	const std::string under = world.Source();
	CHECK(under.find("#include \"Wet\"") < under.find("#include \"paint\""));

	world.Store.Destroy(own);
	world.Store.Destroy(paint);
	CHECK(wets() == 1);
	// Taken to another part, it leaves the first as it was.
	const auto other = world.Store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")), "other");
	REQUIRE(world.Store.SetParent(wetness, other));
	CHECK_FALSE(shader().IsValid());
	CHECK(world.Store.Get<SurfaceAppearance>(other)->Shader.IsValid());
	world.Store.Destroy(wetness);
	(void)shader();
	CHECK_FALSE(world.Store.Get<SurfaceAppearance>(other)->Shader.IsValid());
}

TEST_CASE("equal stacks share a shader and an edited module makes a new one", "[scene][material]") {
	World world;
	world.Module("paint", PAINT);
	(void)world.Layer("paint", 0);
	const core::Name first = world.Shader();
	const auto twin = world.Store.CreateInstance(ecs::Classes::Find(core::Name("MeshPart")), "twin");
	const auto layer = world.Store.CreateInstance(MaterialLayerClass(), "paint");
	world.Store.GetMutable<MaterialLayer>(layer)->Shader = core::Name("paint");
	REQUIRE(world.Store.SetParent(layer, twin));
	CHECK(world.Shader() == first);
	CHECK(world.Store.Get<SurfaceAppearance>(twin)->Shader == first);
	// Blend and channels are part of the text.
	world.Store.GetMutable<MaterialLayer>(layer)->Blend = LayerBlend::Multiply;
	(void)world.Shader();
	CHECK(world.Store.Get<SurfaceAppearance>(twin)->Shader != first);
}

TEST_CASE("a layer's declarations follow the base's and masks must be declared", "[scene][material]") {
	const LayerSource mud{"mud", MUD, "masks.g"};
	const auto composed = ComposeLayers(
		"#pragma parameter vec3 tint = 1, 1, 1\nvoid Surface(SurfaceInput i, inout SurfaceOutput o) {}\n",
		std::span(&mud, 1)
	);
	REQUIRE(composed.Error.empty());
	const auto layout = ParseMaterialLayout(composed.Source);
	REQUIRE(layout.Error.empty());
	CHECK(layout.Find("tint")->Offset == 0);
	CHECK(layout.Find("dirt")->Offset == 3);
	CHECK(layout.FindTexture("masks") == 0);
	for (const char *mask : {"nope.r", "masks.x", "masks.rg"}) {
		const LayerSource bad{"mud", MUD, mask};
		CHECK_FALSE(ComposeLayers("", std::span(&bad, 1)).Error.empty());
	}
	// No float left: the opacity is written in.
	const LayerSource plain{"paint", PAINT, "", 0.5f};
	const auto full = ComposeLayers(
		"#pragma parameter vec4 a\n#pragma parameter vec4 b\n#pragma parameter vec4 c\n#pragma parameter "
		"vec4 d\n"
		"void Surface(SurfaceInput i, inout SurfaceOutput o) {}\n",
		std::span(&plain, 1)
	);
	REQUIRE(full.Error.empty());
	CHECK(full.Opacities.front().empty());
	CHECK(full.Source.find("5e-01") != std::string::npos);
}

TEST_CASE("a base that arrives under layers moves their opacities out of its floats", "[scene][material]") {
	World world;
	world.Module("paint", PAINT);
	(void)world.Layer("paint", 0);
	(void)world.Shader();
	const auto script = world.Store.CreateInstance(ShaderScriptClass(), "base");
	REQUIRE(SetShaderSource(
		world.Store,
		script,
		"#pragma parameter vec3 tint = 1, 1, 1\nvoid Surface(SurfaceInput i, inout SurfaceOutput o) {}\n"
	));
	const auto material = world.Store.CreateInstance(MaterialClass(), "Material");
	world.Store.GetMutable<MaterialRef>(material)->Shader = core::Name("base");
	REQUIRE(world.Store.SetParent(material, world.Part));
	// A value a script set before the stack was composed again stays.
	auto *appearance = world.Store.GetMutable<SurfaceAppearance>(world.Part);
	const float tint[]{0.2f, 0.3f, 0.4f};
	REQUIRE(SetMaterialParameter(
		*appearance, *ParseMaterialLayout("#pragma parameter vec3 tint").Find("tint"), tint, 3
	));
	(void)world.Shader();
	CHECK(world.Store.Get<SurfaceAppearance>(world.Part)->MaterialParameters[0] == 0.2f);
	REQUIRE(SetMaterialParameter(
		*world.Store.GetMutable<SurfaceAppearance>(world.Part),
		*ParseMaterialLayout("#pragma parameter vec3 tint").Find("tint"),
		nullptr,
		0
	));
	// Float 0 is the base's now and unset; the opacity is after it.
	const auto *row = world.Store.Get<SurfaceAppearance>(world.Part);
	CHECK(FormatMaterialParameters(*row).empty());
	CHECK(row->SharedParameterMask == 0b1000);
	CHECK(row->SharedParameters[3] == 1.0f);
}

TEST_CASE("a material's keywords make a variant and only declared ones", "[scene][material]") {
	World world;
	const auto script = world.Store.CreateInstance(ShaderScriptClass(), "base");
	REQUIRE(SetShaderSource(
		world.Store,
		script,
		"#pragma keyword COAT\n#pragma keyword FUZZ\nvoid Surface(SurfaceInput i, inout SurfaceOutput o) {}\n"
	));
	const auto material = world.Store.CreateInstance(MaterialClass(), "Material");
	world.Store.GetMutable<MaterialRef>(material)->Shader = core::Name("base");
	REQUIRE(world.Store.SetParent(material, world.Part));
	CHECK(world.Shader() == core::Name("base"));
	world.Store.GetMutable<MaterialRef>(material)->Keywords = core::Name("COAT, FUZZ");
	CHECK(world.Source().find("#define COAT 1\n#define FUZZ 1\n") != std::string::npos);
	// Another order or a repeat is the same permutation.
	const core::Name both = world.Shader();
	world.Store.GetMutable<MaterialRef>(material)->Keywords = core::Name("FUZZ,COAT,FUZZ");
	CHECK(world.Shader() == both);
	world.Store.GetMutable<MaterialRef>(material)->Keywords = core::Name("NOPE");
	CHECK(world.Source().find("#error") != std::string::npos);
	world.Store.GetMutable<MaterialRef>(material)->Keywords = core::Name{};
	CHECK(world.Shader() == core::Name("base"));
}

TEST_CASE("masks read the coordinates they name", "[scene][material]") {
	const auto composed = [](const char *mask) {
		const LayerSource layer{"mud", MUD, mask};
		return ComposeLayers("", std::span(&layer, 1));
	};
	CHECK(composed("masks.g@mesh").Source.find("i.MeshUV).g") != std::string::npos);
	CHECK(composed("masks.b@attribute2").Source.find("i.Attributes[2].xy).b") != std::string::npos);
	CHECK_FALSE(composed("masks.g@attribute4").Error.empty());
	CHECK_FALSE(composed("masks.g@nowhere").Error.empty());
}

TEST_CASE("a stack past the live limit bakes everything under the top seven", "[scene][material]") {
	World world;
	world.Module("tint", "void Layer(SurfaceInput i, inout SurfaceOutput o) { o.Albedo = vec3(1, 0, 0); }\n");
	std::vector<ecs::Entity> layers;
	for (int32_t order = 0; order < 10; ++order)
		layers.push_back(world.Layer("tint", order));
	ResolveMaterialLayers(world.Store);
	std::vector<LayerBake> bakes;
	LayerBakesOf(world.Store, bakes);
	REQUIRE(bakes.size() == 1);
	CHECK(bakes.front().Part == world.Part);
	CHECK(bakes.front().Shader.Text().starts_with("bake/"));
	const auto *appearance = world.Store.Get<SurfaceAppearance>(world.Part);
	CHECK(IsLayerSet(appearance->BakedTexture.Text()));
	CHECK(ExpandLayerSet(appearance->BakedTexture.Text()).size() == 5);
	CHECK(appearance->BakedSlot == 0);
	const auto *shaders = world.Store.Resource<LayeredShaders>();
	const auto &bake = shaders->Surfaces.at(bakes.front().Shader.Id()).Source;
	const auto &live = shaders->Surfaces.at(appearance->Shader.Id()).Source;
	// The bake writes its three opacities in; the live stack reads the bake and keeps
	// a float for each of its seven.
	CHECK(bake.find("engineLayerOpacity") == std::string::npos);
	CHECK(live.find("engineBaked") != std::string::npos);
	CHECK(live.find("engineLayerOpacity6") != std::string::npos);
	CHECK(live.find("engineLayerOpacity7") == std::string::npos);
	// Back under the limit, nothing is baked.
	world.Store.Destroy(layers[0]);
	world.Store.Destroy(layers[1]);
	ResolveMaterialLayers(world.Store);
	LayerBakesOf(world.Store, bakes);
	CHECK(bakes.empty());
	CHECK_FALSE(world.Store.Get<SurfaceAppearance>(world.Part)->BakedTexture.IsValid());
}

TEST_CASE("parts sharing a keyworded material draw one surface", "[scene][material]") {
	World world;
	ecs::Store &store = world.Store;
	const auto base = store.CreateInstance(ShaderScriptClass(), "base");
	REQUIRE(SetShaderSource(
		store,
		base,
		"#pragma keyword COAT\nvoid Surface(SurfaceInput i, inout SurfaceOutput o) { o.Roughness = 0.1; }\n"
	));
	const auto material = store.CreateInstance(MaterialClass(), "Shared");
	store.GetMutable<MaterialRef>(material)->Shader = core::Name("base");
	store.GetMutable<MaterialRef>(material)->Keywords = core::Name("COAT");
	const auto other = store.CreateInstance(ecs::Classes::Find(core::Name("Part")), "other");
	store.Set(world.Part, MaterialBinding{material});
	store.Set(other, MaterialBinding{material});

	SyncMaterials(store);
	const core::Name shader = store.Get<SurfaceAppearance>(world.Part)->Shader;
	CHECK(shader.Text().starts_with("layers/base/"));
	CHECK(store.Get<SurfaceAppearance>(other)->Shader == shader);
	REQUIRE(store.Resource<LayeredShaders>()->Surfaces.size() == 1);
	CHECK(store.Resource<LayeredShaders>()->Surfaces.begin()->second.Uses == 2);

	// A still stack is not written again, and neither is its part.
	world.Module("paint", PAINT);
	const auto layer = world.Layer("paint", 1);
	SyncMaterials(store);
	const core::Name stacked = store.Get<SurfaceAppearance>(world.Part)->Shader;
	CHECK(stacked != shader);
	const uint64_t writes = store.ComponentChangeVersion<SurfaceAppearance>();
	ResolveMaterials(store);
	ResolveMaterials(store);
	CHECK(store.ComponentChangeVersion<SurfaceAppearance>() == writes);

	// New text for the base shows, though no part or material moved. The stack is the
	// same one, so it keeps its name and its text is a new revision.
	const uint32_t revision = ShaderTextOf(store, stacked).Revision;
	REQUIRE(SetShaderSource(
		store,
		base,
		"#pragma keyword COAT\nvoid Surface(SurfaceInput i, inout SurfaceOutput o) { o.Roughness = 0.9; }\n"
	));
	SyncMaterials(store);
	CHECK(store.Get<SurfaceAppearance>(world.Part)->Shader == stacked);
	CHECK(ShaderTextOf(store, stacked).Code.find("o.Roughness = 0.9") != std::string::npos);
	CHECK(ShaderTextOf(store, stacked).Revision > revision);

	// Without its layer and keywords each part draws the plain shader again.
	store.Destroy(layer);
	store.GetMutable<MaterialRef>(material)->Keywords = core::Name{};
	SyncMaterials(store);
	CHECK(store.Get<SurfaceAppearance>(world.Part)->Shader == core::Name("base"));
	CHECK(store.Get<SurfaceAppearance>(other)->Shader == core::Name("base"));
	CHECK(store.Resource<LayeredShaders>()->Surfaces.empty());
}

// A film animates a few materials in a world of many parts.
TEST_CASE("a changed material is resolved on the parts that wear it and no others", "[scene][material]") {
	World world;
	ecs::Store &store = world.Store;
	const auto base = store.CreateInstance(ShaderScriptClass(), "base");
	REQUIRE(SetShaderSource(
		store,
		base,
		"#pragma keyword COAT\nvoid Surface(SurfaceInput i, inout SurfaceOutput o) { o.Roughness = 0.1; }\n"
	));
	std::vector<ecs::Entity> materials;
	for (int index = 0; index < 10; index++) {
		const auto material = store.CreateInstance(MaterialClass(), "Shared");
		store.GetMutable<MaterialRef>(material)->Shader = core::Name("base");
		// Half of them draw a variant, which is a composed surface.
		if (index % 2 == 0) store.GetMutable<MaterialRef>(material)->Keywords = core::Name("COAT");
		materials.push_back(material);
	}
	std::vector<ecs::Entity> parts;
	for (int index = 0; index < 400; index++) {
		const auto part = store.CreateInstance(ecs::Classes::Find(core::Name("Part")), "part");
		store.Set(part, MaterialBinding{materials[size_t(index % 10)]});
		parts.push_back(part);
	}
	CHECK(SyncMaterials(store) == 400);

	const auto &catalogue = *store.Resource<MaterialCatalogue>();
	uint64_t seen = catalogue.PartsResolved;
	const auto resolved = [&] {
		CHECK(SyncMaterials(store) == 400);
		const uint64_t now = store.Resource<MaterialCatalogue>()->PartsResolved;
		return now - std::exchange(seen, now);
	};
	// Rows that were written since the last resolve are looked at once more when
	// anything moves, so a material that nobody wears moves to get them over with.
	const auto spare = store.CreateInstance(MaterialClass(), "Spare");
	const auto settle = [&] {
		for (int pass = 0; pass < 2; pass++) {
			store.ClearChanges();
			store.GetMutable<MaterialRef>(spare)->Parameters[0] += 1.0f;
			(void)resolved();
		}
	};
	settle();
	CHECK(resolved() == 0);

	for (const size_t moving : {size_t(0), size_t(1)}) {
		CAPTURE(moving);
		for (int tick = 1; tick <= 4; tick++) {
			store.ClearChanges();
			store.GetMutable<MaterialRef>(materials[moving])->Parameters[0] = float(tick);
			store.GetMutable<MaterialRef>(materials[moving])->ParameterMask = 1;
			// The 40 that wear it, and no part twice.
			CHECK(resolved() <= 40);
			CHECK(resolved() == 0);
			for (const auto part : parts) {
				const auto &row = *store.Get<SurfaceAppearance>(part);
				if (store.Get<MaterialBinding>(part)->Material == materials[moving])
					CHECK(row.SharedParameters[0] == float(tick));
			}
		}
		settle();
	}
	const core::Name plain = store.Get<SurfaceAppearance>(parts[1])->Shader;
	CHECK(plain == core::Name("base"));
	CHECK(store.Get<SurfaceAppearance>(parts[0])->Shader != plain);

	// Another tint of one part, and things that move in the tree, reach that part alone.
	store.GetMutable<SurfaceAppearance>(parts[3])->Colour = {1.0f, 0.0f, 0.0f};
	CHECK(resolved() <= 1);
	REQUIRE(store.SetParent(parts[5], parts[6]));
	CHECK(resolved() <= 3);
	// One that wears another from now on.
	store.Set(parts[7], MaterialBinding{materials[1]});
	CHECK(resolved() <= 2);
	CHECK(store.Get<SurfaceAppearance>(parts[7])->SharedParameters[0] == 4.0f);
}

// Whatever happens to a world between two looks, the rows are those of a full pass:
// one that is made right after finds nothing to write.
TEST_CASE("a resolve of what moved leaves the rows of a full one", "[scene][material]") {
	World world;
	ecs::Store &store = world.Store;
	const auto base = store.CreateInstance(ShaderScriptClass(), "base");
	REQUIRE(SetShaderSource(
		store,
		base,
		"#pragma keyword COAT\nvoid Surface(SurfaceInput i, inout SurfaceOutput o) { o.Roughness = 0.1; }\n"
	));
	world.Module("paint", PAINT);
	std::mt19937 random(20261227);
	const auto below = [&](size_t count) { return size_t(random() % count); };
	std::vector<ecs::Entity> parts;
	std::vector<ecs::Entity> materials;
	std::vector<ecs::Entity> layers;
	const auto pick = [&](std::vector<ecs::Entity> &from) {
		return from.empty() ? ecs::NULL_ENTITY : from[below(from.size())];
	};
	const auto forget = [&](std::vector<ecs::Entity> &from) {
		std::erase_if(from, [&](ecs::Entity entity) { return !store.Alive(entity); });
	};
	for (int step = 0; step < 3000; step++) {
		const int changes = 1 + int(below(3));
		for (int change = 0; change < changes; change++) {
			const ecs::Entity part = pick(parts);
			const ecs::Entity material = pick(materials);
			switch (below(17)) {
			case 0:
				if (parts.size() < 24)
					parts.push_back(store.CreateInstance(ecs::Classes::Find(core::Name("Part")), "part"));
				break;
			case 1:
			case 2:
				if (materials.size() < 10) {
					materials.push_back(store.CreateInstance(MaterialClass(), "material"));
					store.GetMutable<MaterialRef>(materials.back())->ColourMap =
						core::Name("map" + std::to_string(below(4)));
				}
				break;
			case 3:
			case 4:
				if (part != ecs::NULL_ENTITY && material != ecs::NULL_ENTITY)
					store.Set(part, MaterialBinding{material});
				break;
			case 5:
				if (part != ecs::NULL_ENTITY && store.Has<MaterialBinding>(part))
					store.Remove<MaterialBinding>(part);
				break;
			case 6:
			case 7:
				if (material != ecs::NULL_ENTITY) (void)store.SetParent(material, part);
				break;
			case 8:
			case 9:
				if (material != ecs::NULL_ENTITY)
					store.GetMutable<MaterialRef>(material)->ColourMap =
						core::Name("map" + std::to_string(below(4)));
				break;
			case 10:
				if (material != ecs::NULL_ENTITY)
					store.GetMutable<MaterialRef>(material)->Shader =
						below(2) == 0 ? core::Name{} : core::Name("base");
				break;
			case 11:
				if (material != ecs::NULL_ENTITY)
					store.GetMutable<MaterialRef>(material)->Keywords =
						below(2) == 0 ? core::Name{} : core::Name("COAT");
				break;
			case 12:
				if (part != ecs::NULL_ENTITY && below(3) == 0) store.Destroy(part);
				break;
			case 13:
				if (material != ecs::NULL_ENTITY && below(2) == 0) store.Destroy(material);
				break;
			case 14:
				if (material != ecs::NULL_ENTITY)
					store.Set(material, ContentEffect{.Effect = SurfaceEffect(below(2))});
				break;
			case 15:
				if (below(8) == 0 && layers.size() < 2)
					layers.push_back(world.Layer("paint", 1));
				else if (!layers.empty())
					(void)store.SetParent(pick(layers), part);
				break;
			case 16:
				if (!layers.empty() && below(3) == 0) store.Destroy(pick(layers));
				break;
			}
			forget(parts);
			forget(materials);
			forget(layers);
			if (below(5) == 0) store.ClearChanges();
		}
		if (below(4) == 0) continue;
		const size_t worn = SyncMaterials(store);
		const uint64_t writes = store.ComponentChangeVersion<SurfaceAppearance>();
		size_t expected = 0;
		store.Each<const SurfaceAppearance>([&](ecs::Entity part, const SurfaceAppearance &) {
			expected += MaterialOf(store, part) != ecs::NULL_ENTITY ? 1 : 0;
		});
		const size_t whole = ResolveMaterials(store);
		CAPTURE(step, worn, whole, expected);
		REQUIRE(worn == expected);
		REQUIRE(whole == expected);
		REQUIRE(store.ComponentChangeVersion<SurfaceAppearance>() == writes);
	}
	// The world went through both ways of resolving.
	CHECK(store.Resource<MaterialCatalogue>()->PartsResolved > 1000);
}
