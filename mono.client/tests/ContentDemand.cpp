// Which content a world asks for.
//
// **Two failures, and neither said anything.** The client asked for every
// texture in the catalogue, `render::TextureTable` spent its 512 MB ceiling in
// manifest order, and the remaining 1,463 uploads were refused - so a part
// naming a texture drew untextured and the only trace was a warning per refusal
// in a log nobody reads. And it asked for every mesh and material by kind, which
// - because the unit that travels is a *bundle* - asks for essentially every
// bundle in the store, decompressed synchronously on the calling thread. On this
// repository's own store that is 6.9 GB on the frame the editor opens, which is
// what "the studio freezes when I open it" was.
//
// So what is pinned here is the list: every place a texture can be named. A row
// missing from it is a whole class of asset that never loads while everything
// else does, which reads as that asset being broken rather than as a name
// nobody asked for.

#include <engine/assets/Builtin.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/effects/Particles.hpp>
#include <engine/effects/ProjectedDecals.hpp>
#include <engine/effects/Registration.hpp>
#include <engine/effects/Ribbon.hpp>
#include <engine/gui/Components.hpp>
#include <engine/gui/Registration.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/RenderCameras.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/content/MeshCatalogue.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/editable/ImageGraph.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/BouncedLight.hpp>
#include <engine/scene/environment/ReflectionProbe.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/scene/materials/Materials.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <client/ContentDemand.hpp>
#include <cstddef>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("client.contentdemand")

using engine::core::Name;
using engine::ecs::Entity;
using engine::ecs::Store;

namespace {
	engine::scene::Visual Drawn(Name mesh) {
		engine::scene::Visual visual;
		visual.Mesh = mesh;
		return visual;
	}

	Store Fresh(const char *name) {
		engine::scene::RegisterSceneComponents();
		engine::gui::RegisterGuiComponents();
		engine::effects::RegisterEffectComponents();
		return Store(name);
	}

	bool Holds(const std::vector<Name> &names, const char *text) {
		const Name wanted(text);
		return std::find(names.begin(), names.end(), wanted) != names.end();
	}
}

TEST_CASE("every place content can be named is collected", "[client][contentdemand]") {
	Store store = Fresh("contentdemand.all");

	const Entity part = store.Create();
	store.Set(
		part,
		engine::scene::SurfaceAppearance{
			.ColourMap = Name("part.atex"),
			.NormalMap = Name("part-normal.atex"),
			.RoughnessMap = Name("part-roughness.atex"),
			.OcclusionMap = Name("part-occlusion.atex"),
			.HeightMap = Name("part-height.atex"),
			.MetalnessMap = Name("part-metalness.atex"),
			.EmissiveMap = Name("part-emissive.atex"),
		}
	);

	const Entity label = store.Create();
	engine::gui::Picture badge;
	badge.Image = Name("label.atex");
	badge.HoverImage = Name("label-hover.atex");
	badge.PressedImage = Name("label-pressed.atex");
	store.Set(label, badge);

	const Entity emitter = store.Create();
	engine::effects::ParticleEmitter spark;
	spark.Texture = Name("spark.atex");
	store.Set(emitter, spark);
	engine::effects::ParticleMesh shard;
	shard.Mesh = Name("shard.amesh");
	shard.FarMesh = Name("shard-far.amesh");
	store.Set(emitter, shard);

	const Entity beam = store.Create();
	engine::effects::Beam bolt;
	bolt.Texture = Name("bolt.atex");
	store.Set(beam, bolt);

	const Entity trail = store.Create();
	engine::effects::Trail swoosh;
	swoosh.Texture = Name("swoosh.atex");
	store.Set(trail, swoosh);

	const Entity decal = store.Create();
	engine::effects::Decal sign;
	sign.Image = Name("sign.atex");
	store.Set(decal, sign);

	const Entity scorch = store.Create();
	engine::effects::ProjectedDecal burn;
	burn.ColourMap = Name("burn.atex");
	burn.NormalMap = Name("burn-normal.atex");
	burn.RoughnessMap = Name("burn-roughness.atex");
	burn.MetalnessMap = Name("burn-metalness.atex");
	burn.EmissiveMap = Name("burn-emissive.atex");
	store.Set(scorch, burn);

	const Entity texture = store.Create();
	engine::effects::Texture tiles;
	tiles.Image = Name("tiles.atex");
	store.Set(texture, tiles);

	// **The kinds that used to be fetched by kind**, which is what the freeze
	// was: a mesh and a material are named by a world exactly as a texture is,
	// and asking for all of them instead pulled the whole store.
	const Entity meshPart = store.Create();
	engine::scene::Visual visual;
	visual.Mesh = Name("model.amesh");
	store.Set(meshPart, visual);

	const Entity material = store.Create();
	store.Set(material, engine::scene::MaterialRef{.Asset = Name("oak.amat")});

	const Entity speaker = store.Create();
	engine::scene::Sound sound;
	sound.SoundId = Name("theme.mp3");
	store.Set(speaker, sound);

	const Entity animation = store.Create();
	store.Set(animation, engine::scene::AnimationClip{Name("walk.aanim"), {}});

	const Entity lake = store.Create();
	store.Set(lake, engine::scene::WaterCaustics{.Map = Name("lines.atex")});

	const Entity probes = store.Create();
	engine::scene::LightProbes baked;
	baked.Baked = Name("light/hall.atex");
	store.Set(probes, baked);

	const Entity mirrored = store.Create();
	engine::scene::ReflectionProbe round;
	round.Baked = Name("light/hall-round.atex");
	store.Set(mirrored, round);

	const Entity planet = store.Create();
	store.Set(planet, engine::scene::TerrainPlanet{.Map = Name("planets/rust.planet")});

	std::vector<Name> wanted;
	client::CollectWantedContent(store, wanted);

	CHECK(Holds(wanted, "part.atex"));
	CHECK(Holds(wanted, "part-normal.atex"));
	CHECK(Holds(wanted, "part-roughness.atex"));
	CHECK(Holds(wanted, "part-occlusion.atex"));
	CHECK(Holds(wanted, "part-height.atex"));
	CHECK(Holds(wanted, "part-metalness.atex"));
	CHECK(Holds(wanted, "part-emissive.atex"));
	CHECK(Holds(wanted, "label.atex"));
	CHECK(Holds(wanted, "label-hover.atex"));
	CHECK(Holds(wanted, "label-pressed.atex"));
	CHECK(Holds(wanted, "spark.atex"));
	CHECK(Holds(wanted, "shard.amesh"));
	CHECK(Holds(wanted, "shard-far.amesh"));
	CHECK(Holds(wanted, "bolt.atex"));
	CHECK(Holds(wanted, "swoosh.atex"));
	CHECK(Holds(wanted, "sign.atex"));
	CHECK(Holds(wanted, "tiles.atex"));
	CHECK(Holds(wanted, "burn.atex"));
	CHECK(Holds(wanted, "burn-normal.atex"));
	CHECK(Holds(wanted, "burn-roughness.atex"));
	CHECK(Holds(wanted, "burn-metalness.atex"));
	CHECK(Holds(wanted, "burn-emissive.atex"));

	CHECK(Holds(wanted, "model.amesh"));
	CHECK(Holds(wanted, "oak.amat"));
	CHECK(Holds(wanted, "theme.mp3"));
	CHECK(Holds(wanted, "walk.aanim"));
	CHECK(Holds(wanted, "lines.atex"));
	CHECK(Holds(wanted, "light/hall.atex"));
	CHECK(Holds(wanted, "light/hall-round.atex"));
	CHECK(Holds(wanted, "planets/rust.planet"));
}

TEST_CASE(
	"scrollbar and LOD image references join demand and change its revision", "[client][contentdemand]"
) {
	Store store = Fresh("contentdemand.additional.images");
	const auto scroll = store.Create();
	engine::gui::Scrolling scrolling;
	scrolling.TopImage = Name("imagegraph://scroll.aimagegraph#top");
	scrolling.MidImage = Name("imagegraph://scroll.aimagegraph#middle");
	scrolling.BottomImage = Name("imagegraph://scroll.aimagegraph#bottom");
	store.Set(scroll, scrolling);
	const auto automatic = store.Create();
	engine::scene::LODAuto generated;
	generated.Billboard = Name("imagegraph://lod.aimagegraph#automatic");
	store.Set(automatic, generated);
	const auto custom = store.Create();
	engine::scene::LODCustom authored;
	authored.Billboard = Name("imagegraph://lod.aimagegraph#custom");
	store.Set(custom, authored);
	std::vector<Name> wanted;
	client::CollectWantedContent(store, wanted);
	CHECK(wanted.size() == 5);
	CHECK(Holds(wanted, "imagegraph://scroll.aimagegraph#top"));
	CHECK(Holds(wanted, "imagegraph://scroll.aimagegraph#middle"));
	CHECK(Holds(wanted, "imagegraph://scroll.aimagegraph#bottom"));
	CHECK(Holds(wanted, "imagegraph://lod.aimagegraph#automatic"));
	CHECK(Holds(wanted, "imagegraph://lod.aimagegraph#custom"));
	const auto before = client::WantedContentRevision(store);
	store.GetMutable<engine::gui::Scrolling>(scroll)->MidImage = Name("replacement.atex");
	const auto changed = client::WantedContentRevision(store);
	CHECK(changed != before);
	store.GetMutable<engine::scene::LODCustom>(custom)->Billboard = Name("replacement-lod.atex");
	CHECK(client::WantedContentRevision(store) != changed);
}

TEST_CASE("a world names nothing it does not use", "[client][contentdemand]") {
	// **The property the whole change rests on.** A store of two thousand assets
	// and a scene that uses three must ask for three - anything else is the
	// by-kind fetch wearing a different hat, and the unit that travels is a
	// bundle.
	Store store = Fresh("contentdemand.bounded");

	for (int index = 0; index < 50; index++) {
		const Entity part = store.Create();
		store.Set(part, engine::scene::SurfaceAppearance{});
		store.Set(part, engine::scene::Visual{});
	}

	const Entity used = store.Create();
	engine::scene::Visual visual;
	visual.Mesh = Name("the_one.amesh");
	store.Set(used, visual);

	std::vector<Name> wanted;
	client::CollectWantedContent(store, wanted);

	// One name from fifty-one entities: the invalid ones are not asked for.
	CHECK(wanted.size() == 1);
	CHECK(Holds(wanted, "the_one.amesh"));
}

TEST_CASE("a world naming nothing asks for nothing", "[client][contentdemand]") {
	// The case that makes demand loading worth anything: a scene with no
	// content fetches no content, whatever the store holds.
	Store store = Fresh("contentdemand.empty");

	const Entity part = store.Create();
	store.Set(part, engine::scene::SurfaceAppearance{});

	std::vector<Name> wanted;
	client::CollectWantedContent(store, wanted);
	CHECK(wanted.empty());
}

TEST_CASE("unchanged demand revisions ignore simulation and unrelated writes", "[client][contentdemand]") {
	Store store = Fresh("contentdemand.revision.steady");
	const Entity emitter = store.Create();
	engine::effects::ParticleEmitter particles;
	particles.Texture = Name("shared.atex");
	store.Set(emitter, particles);

	const uint64_t before = client::WantedContentRevision(store);
	store.AdvanceTick(1.0 / 60.0);
	const Entity unrelated = store.Create();
	store.Set(unrelated, engine::scene::Transform{});

	CHECK(client::WantedContentRevision(store) == before);
}

TEST_CASE("content property changes advance the precise demand revision", "[client][contentdemand]") {
	Store store = Fresh("contentdemand.revision.changed");
	const Entity emitter = store.Create();
	store.Set(emitter, engine::effects::ParticleEmitter{});
	const uint64_t before = client::WantedContentRevision(store);

	store.GetMutable<engine::effects::ParticleEmitter>(emitter)->Texture = Name("changed.atex");

	CHECK(client::WantedContentRevision(store) != before);
}

TEST_CASE("ImageButton state image changes advance content demand", "[client][contentdemand]") {
	Store store = Fresh("contentdemand.revision.button");
	const Entity button = store.Create();
	store.Set(button, engine::gui::Picture{});
	const uint64_t before = client::WantedContentRevision(store);
	store.GetMutable<engine::gui::Picture>(button)->HoverImage = Name("hover.atex");
	const uint64_t hovered = client::WantedContentRevision(store);
	CHECK(hovered != before);
	store.GetMutable<engine::gui::Picture>(button)->PressedImage = Name("pressed.atex");
	CHECK(client::WantedContentRevision(store) != hovered);
}

TEST_CASE("collecting demand does not dirty the references it reads", "[client][contentdemand]") {
	Store store = Fresh("contentdemand.revision.readonly");
	const Entity part = store.Create();
	engine::scene::Visual visual;
	visual.Mesh = Name("readonly.amesh");
	store.Set(part, visual);
	const uint64_t before = client::WantedContentRevision(store);

	std::vector<Name> wanted;
	client::CollectWantedContent(store, wanted);

	CHECK(client::WantedContentRevision(store) == before);
	REQUIRE(wanted.size() == 1);
}

TEST_CASE("a layer of the ground wants its material, then what that names", "[client][contentdemand]") {
	Store store = Fresh("contentdemand.terrain");
	const Entity layer = store.Create();
	store.Set(layer, engine::scene::TerrainLayer{.Material = Name("rock.amaterial")});
	std::vector<Name> wanted;
	client::CollectWantedContent(store, wanted);
	REQUIRE(wanted.size() == 1);
	CHECK(wanted[0] == Name("rock.amaterial"));

	// The material arrives, and no component of the world changes for it.
	const uint64_t before = client::WantedContentRevision(store);
	engine::scene::RecordMaterial(
		store, Name("rock.amaterial"), {.Colour = Name("rock.atex"), .PackedPbr = Name("rock-pbr.atex")}
	);
	CHECK(client::WantedContentRevision(store) != before);
	wanted.clear();
	client::CollectWantedContent(store, wanted);
	CHECK(wanted == std::vector{Name("rock.amaterial"), Name("rock.atex"), Name("rock-pbr.atex")});
}

TEST_CASE(
	"only a changed name is new demand, and a frame reads the rows that moved", "[client][contentdemand]"
) {
	Store store = Fresh("contentdemand.revision.names");
	using engine::scene::ImageGraph;
	using engine::scene::MaterialRef;
	using engine::scene::SurfaceAppearance;
	using engine::scene::Visual;
	std::vector<Entity> parts;
	for (int index = 0; index < 300; index++) {
		const Entity part = store.Create();
		store.Set(part, Drawn(Name(index % 2 == 0 ? "even.amesh" : "odd.amesh")));
		SurfaceAppearance look;
		look.ColourMap = Name("shared.atex");
		store.Set(part, look);
		parts.push_back(part);
	}
	const Entity material = store.Create();
	store.Set(material, MaterialRef{.Asset = Name("oak.amat")});
	const Entity graph = store.Create();
	ImageGraph moving;
	moving.Graph = Name("waves.aimagegraph");
	moving.Inputs.resize(1);
	moving.Inputs[0].Name = Name("time");
	store.Set(graph, moving);
	const auto wantedNow = [&] {
		std::vector<Name> wanted;
		client::CollectWantedContent(store, wanted);
		return wanted;
	};

	const uint64_t settled = client::WantedContentRevision(store);
	CHECK(wantedNow().size() == 5);
	uint64_t read = client::ContentRowsRead(store);
	const auto readSince = [&] {
		return client::ContentRowsRead(store) - std::exchange(read, client::ContentRowsRead(store));
	};

	// What a film does to its things on every tick. The host looks once in between.
	for (int tick = 0; tick < 8; tick++) {
		store.ClearChanges();
		store.GetMutable<MaterialRef>(material)->Parameters[0] = static_cast<float>(tick);
		store.GetMutable<SurfaceAppearance>(parts[7])->SharedParameters[0] = static_cast<float>(tick);
		store.GetMutable<ImageGraph>(graph)->Inputs[0].Number = tick;
		store.GetMutable<Visual>(parts[9])->Transparency = 0.1f * static_cast<float>(tick);
		CHECK(client::WantedContentRevision(store) == settled);
	}
	// Four rows a tick of 602, and where the clear lists their entities once again
	// the six rows that those have.
	CHECK(readSince() <= 8 * 10);
	CHECK(client::WantedContentRevision(store) == settled);
	CHECK(readSince() == 0);

	// A part with names that others wear comes, moves to another table and goes.
	const Entity coming = store.Create();
	store.Set(coming, Drawn(Name("odd.amesh")));
	CHECK(client::WantedContentRevision(store) == settled);
	store.Set(coming, SurfaceAppearance{});
	(void)client::WantedContentRevision(store);
	store.Destroy(coming);
	(void)client::WantedContentRevision(store);
	CHECK(readSince() <= 8);
	CHECK(wantedNow().size() == 5);

	// A name nobody else has is wanted, though the marks were cleared before the look.
	uint64_t before = client::WantedContentRevision(store);
	store.GetMutable<Visual>(parts[9])->Mesh = Name("rare.amesh");
	store.ClearChanges();
	CHECK(client::WantedContentRevision(store) != before);
	CHECK(Holds(wantedNow(), "rare.amesh"));
	// And it is forgotten with the last row that says it.
	before = client::WantedContentRevision(store);
	store.Destroy(parts[9]);
	store.ClearChanges();
	CHECK(client::WantedContentRevision(store) != before);
	CHECK_FALSE(Holds(wantedNow(), "rare.amesh"));
	CHECK(wantedNow().size() == 5);

	// A world that is loaded is read once as a whole, and its number is its own. The
	// maps of a part are not saved, a material gives them back.
	engine::core::ByteWriter writer;
	REQUIRE(store.Save(writer));
	Store loaded = Fresh("contentdemand.revision.loaded");
	engine::core::ByteReader reader(writer.Bytes());
	REQUIRE(loaded.Load(reader));
	CHECK(client::WantedContentRevision(loaded) != client::WantedContentRevision(store));
	std::vector<Name> wanted;
	client::CollectWantedContent(loaded, wanted);
	CHECK(wanted.size() == 4);
	CHECK_FALSE(Holds(wanted, "shared.atex"));
}

TEST_CASE("removing a content-bearing row advances demand revision", "[client][contentdemand]") {
	Store store = Fresh("contentdemand.revision.removed");
	const Entity emitter = store.Create();
	store.Set(emitter, engine::effects::ParticleEmitter{});
	const uint64_t before = client::WantedContentRevision(store);

	store.Remove<engine::effects::ParticleEmitter>(emitter);

	CHECK(client::WantedContentRevision(store) != before);
}

TEST_CASE("demand revisions cover destruction and equal-count replacement", "[client][contentdemand]") {
	Store store = Fresh("contentdemand.revision.membership");
	const Entity first = store.Create();
	engine::effects::ParticleEmitter settings;
	settings.Texture = Name("first.atex");
	store.Set(first, settings);
	const uint64_t initial = client::WantedContentRevision(store);
	const uint64_t writes = store.ComponentChangeVersion<engine::effects::ParticleEmitter>();
	store.Destroy(first);
	store.ClearChanges();
	CHECK(store.ComponentChangeVersion<engine::effects::ParticleEmitter>() == writes);
	CHECK(client::WantedContentRevision(store) != initial);
	std::vector<Name> wanted;
	client::CollectWantedContent(store, wanted);
	CHECK(wanted.empty());

	const Entity second = store.Create();
	store.Set(second, settings);
	const uint64_t restored = client::WantedContentRevision(store);
	const auto count = store.CountMatching<engine::effects::ParticleEmitter>();
	const Entity replacement = store.Create();
	settings.Texture = Name("replacement.atex");
	store.Remove<engine::effects::ParticleEmitter>(second);
	store.Set(replacement, settings);
	store.ClearChanges();
	REQUIRE(store.CountMatching<engine::effects::ParticleEmitter>() == count);
	CHECK(client::WantedContentRevision(store) != restored);
	client::CollectWantedContent(store, wanted);
	REQUIRE(wanted.size() == 1);
	CHECK(Holds(wanted, "replacement.atex"));
	CHECK_FALSE(Holds(wanted, "first.atex"));
	const uint64_t settled = client::WantedContentRevision(store);
	store.ClearChanges();
	CHECK(client::WantedContentRevision(store) == settled);
}

TEST_CASE("many emitters share one demanded texture name", "[client][contentdemand]") {
	Store store = Fresh("contentdemand.shared.texture");
	for (size_t index = 0; index < 4096; index++) {
		const Entity emitter = store.Create();
		engine::effects::ParticleEmitter particles;
		particles.Texture = Name("shared.atex");
		store.Set(emitter, particles);
	}

	std::vector<Name> wanted;
	client::CollectWantedContent(store, wanted);

	REQUIRE(wanted.size() == 1);
	CHECK(wanted.front() == Name("shared.atex"));
}

TEST_CASE("a material's texture is collected once it has resolved", "[client][contentdemand]") {
	// **The indirection that let materials stay out of the demand path.** A
	// material reaches a part through `ResolveMaterials`, which writes its
	// texture into that part's `SurfaceAppearance::ColourMap` - a field this
	// already reads. So nothing here knows what a material is, and fetching a
	// material's sheet on arrival is what had to be *removed*: every material in
	// a catalogue arrives whether anything uses it or not, so doing it there was
	// requesting every texture by kind again, one indirection later.
	Store store = Fresh("contentdemand.material");
	engine::scene::RegisterSceneClasses();

	REQUIRE(
		engine::scene::RecordMaterial(
			store, Name("oak.amat"), engine::scene::MaterialMaps{.Colour = Name("oak_Color.atex")}
		)
	);

	const Entity part = store.CreateInstance(engine::ecs::Classes::Find(Name("Part")), "Crate");
	REQUIRE(part != engine::ecs::NULL_ENTITY);

	const Entity material = store.CreateInstance(engine::scene::MaterialClass(), "Material");
	REQUIRE(store.SetParent(material, part));
	store.GetMutable<engine::scene::MaterialRef>(material)->Asset = Name("oak.amat");

	std::vector<Name> before;
	client::CollectWantedContent(store, before);
	CHECK_FALSE(Holds(before, "oak_Color.atex"));

	REQUIRE(engine::scene::ResolveMaterials(store) == 1);

	std::vector<Name> after;
	client::CollectWantedContent(store, after);
	CHECK(Holds(after, "oak_Color.atex"));
}

TEST_CASE("a material asks for the textures set on it", "[client][contentdemand]") {
	Store store = Fresh("contentdemand.material.own");
	const Entity material = store.Create();
	engine::scene::MaterialRef ref{.Asset = Name("oak.amat")};
	ref.ColourMap = Name("colour.atex");
	ref.NormalMap = Name("normal.atex");
	ref.RoughnessMap = Name("roughness.atex");
	ref.OcclusionMap = Name("occlusion.atex");
	ref.HeightMap = Name("height.atex");
	ref.MetalnessMap = Name("metalness.atex");
	ref.EmissiveMap = Name("emissive.atex");
	ref.PackedPbrMap = Name("packed.atex");
	ref.MaterialTexture0 = Name("first.atex");
	ref.MaterialTexture1 = Name("second.atex");
	store.Set(material, ref);
	std::vector<Name> wanted;
	client::CollectWantedContent(store, wanted);
	CHECK(wanted.size() == 11);

	const uint64_t revision = client::WantedContentRevision(store);
	store.GetMutable<engine::scene::MaterialRef>(material)->ColourMap = Name("repainted.atex");
	CHECK(client::WantedContentRevision(store) != revision);
	wanted.clear();
	client::CollectWantedContent(store, wanted);
	CHECK(Holds(wanted, "repainted.atex"));
}

TEST_CASE("a selected skybox asks only for faces it names", "[client][contentdemand][skybox]") {
	Store store = Fresh("contentdemand.skybox");
	engine::scene::RegisterSceneClasses();
	engine::scene::InstallServices(store);
	const Entity lighting = store.FindFirstRoot("Lighting");
	REQUIRE(lighting != engine::ecs::NULL_ENTITY);

	const Entity selected =
		store.CreateInstance(engine::ecs::Classes::Find(Name("SkyboxTextures")), "Selected");
	REQUIRE(store.SetParent(selected, lighting));
	auto *faces = store.GetMutable<engine::scene::SkyboxTextures>(selected);
	REQUIRE(faces != nullptr);
	faces->Front = Name("sky/front.atex");
	faces->Up = Name("sky/up.atex");

	const Entity ignored =
		store.CreateInstance(engine::ecs::Classes::Find(Name("SkyboxTextures")), "Ignored");
	REQUIRE(store.SetParent(ignored, lighting));
	store.GetMutable<engine::scene::SkyboxTextures>(ignored)->Front = Name("sky/ignored.atex");

	std::vector<Name> wanted;
	client::CollectWantedContent(store, wanted);
	CHECK(wanted.size() == 2);
	CHECK(Holds(wanted, "sky/front.atex"));
	CHECK(Holds(wanted, "sky/up.atex"));
	CHECK_FALSE(Holds(wanted, "sky/ignored.atex"));
}

TEST_CASE(
	"cooked material shader names join content demand without fetching builtins", "[client][contentdemand]"
) {
	Store store = Fresh("contentdemand.cooked-shaders");
	const auto material = store.Create();
	store.Set(material, engine::scene::MaterialRef{.Asset = {}, .Shader = Name("material.ashader")});
	const auto builtin = store.Create();
	store.Set(builtin, engine::scene::MaterialRef{.Asset = {}, .Shader = Name("unlit")});
	std::vector<Name> wanted;
	client::CollectWantedContent(store, wanted);
	REQUIRE(wanted.size() == 1);
	CHECK(Holds(wanted, "material.ashader"));
	CHECK_FALSE(Holds(wanted, "unlit"));
	const auto revision = client::WantedContentRevision(store);
	store.GetMutable<engine::scene::MaterialRef>(material)->Shader = Name("replacement.ashader");
	CHECK(client::WantedContentRevision(store) != revision);
	wanted.clear();
	client::CollectWantedContent(store, wanted);
	CHECK(Holds(wanted, "replacement.ashader"));
	CHECK_FALSE(Holds(wanted, "material.ashader"));
}

TEST_CASE("a material graph's bake joins content demand", "[client][contentdemand]") {
	Store store = Fresh("contentdemand.baked-graph");
	const auto graph = store.Create();
	const auto before = client::WantedContentRevision(store);
	store.Set(graph, engine::scene::BakedShader{Name("Dissolve.ashader")});
	CHECK(client::WantedContentRevision(store) != before);
	std::vector<Name> wanted;
	client::CollectWantedContent(store, wanted);
	REQUIRE(wanted.size() == 1);
	CHECK(Holds(wanted, "Dissolve.ashader"));
}

TEST_CASE("mesh submesh image references survive reconstruction of demand", "[client][contentdemand]") {
	Store store = Fresh("contentdemand.mesh.images");
	const auto entity = store.Create();
	engine::scene::Visual visual;
	visual.Mesh = Name("mesh.amesh");
	store.Set(entity, visual);
	const Name sheet("imagegraph://material.aimagegraph#image");
	REQUIRE(engine::scene::RecordMesh(store, visual.Mesh, 2, std::span(&sheet, 1)));
	std::vector<Name> wanted;
	client::CollectWantedContent(store, wanted);
	CHECK(Holds(wanted, "imagegraph://material.aimagegraph#image"));
	wanted.clear();
	client::CollectWantedContent(store, wanted);
	CHECK(Holds(wanted, "imagegraph://material.aimagegraph#image"));
}

TEST_CASE(
	"image graph source assets and wires to other graphs invalidate demand, and input values do not",
	"[client][contentdemand]"
) {
	Store store = Fresh("contentdemand.graph.instance");
	const auto entity = store.Create();
	engine::scene::ImageGraph graph;
	graph.InstanceKey = Name("instance");
	graph.Graph = Name("live.aimagegraph");
	store.Set(entity, graph);
	std::vector<Name> wanted;
	client::CollectWantedContent(store, wanted);
	CHECK(Holds(wanted, "live.aimagegraph"));
	const auto before = client::WantedContentRevision(store);
	graph.Inputs.push_back(
		{.Name = Name("opacity"),
		 .Kind = engine::scene::ImageGraphInputKind::Number,
		 .Number = 0.25,
		 .Boolean = false,
		 .Colour = {},
		 .String = {}}
	);
	store.Set(entity, graph);
	CHECK(graph.Revision == 0);
	// The host of the graphs sees a new value for itself. No asset is named by it.
	CHECK(client::WantedContentRevision(store) == before);
	graph.Document = R"({"source": "imagegraph-instance://other#image"})";
	store.Set(entity, graph);
	CHECK(client::WantedContentRevision(store) != before);
	// Nobody shows this graph, so nothing has to be drawn for it to read.
	wanted.clear();
	client::CollectWantedContent(store, wanted);
	CHECK_FALSE(Holds(wanted, "imagegraph-instance://other#image"));

	// A picture shows it, and with it the whole chain behind it.
	const auto other = store.Create();
	engine::scene::ImageGraph behind;
	behind.InstanceKey = Name("other");
	behind.Document = R"({"source": "imagegraph-instance://last#image"})";
	store.Set(other, behind);
	const auto picture = store.Create();
	engine::gui::Picture shown;
	shown.Image = Name("imagegraph-instance://instance#main");
	store.Set(picture, shown);
	wanted.clear();
	client::CollectWantedContent(store, wanted);
	CHECK(Holds(wanted, "imagegraph-instance://instance#main"));
	CHECK(Holds(wanted, "imagegraph-instance://other#image"));
	CHECK(Holds(wanted, "imagegraph-instance://last#image"));

	// It is taken away again, and the chain goes with it.
	store.Destroy(picture);
	wanted.clear();
	client::CollectWantedContent(store, wanted);
	CHECK_FALSE(Holds(wanted, "imagegraph-instance://other#image"));
	CHECK_FALSE(Holds(wanted, "imagegraph-instance://last#image"));
	CHECK(Holds(wanted, "live.aimagegraph"));
}

TEST_CASE("a name made in this process is not asked of a source", "[client][contentdemand]") {
	// Vegetation names a mesh like the first for every plant it grows, thousands of them.
	CHECK(client::IsMadeHere("editable-mesh://5"));
	CHECK(client::IsMadeHere("editable-image://5"));
	CHECK(client::IsMadeHere(std::string(engine::scene::RENDER_CAMERA_PREFIX) + "5"));
	CHECK(client::IsMadeHere(engine::assets::BuiltinName(engine::assets::BuiltinMesh::Cube)));
	CHECK(client::IsMadeHere(engine::assets::BuiltinName(engine::assets::BuiltinTexture::Checker)));

	CHECK_FALSE(client::IsMadeHere("meshes/rock.amesh"));
	CHECK_FALSE(client::IsMadeHere("textures/editable-mesh.atex"));
	CHECK_FALSE(client::IsMadeHere(""));
}

TEST_CASE("demand after random edits is what a first look finds", "[client][contentdemand]") {
	using engine::effects::ParticleEmitter;
	using engine::scene::MaterialRef;
	using engine::scene::Visual;
	Store store = Fresh("contentdemand.random");
	std::mt19937 random(24);
	const auto below = [&random](size_t end) { return static_cast<size_t>(random() % end); };
	const std::array names{
		Name("a.amesh"), Name("b.amesh"), Name("c.amesh"), Name("d.atex"), Name("e.amat"), Name{}
	};
	const auto name = [&] { return names[below(names.size())]; };
	const auto wantedNow = [&store] {
		std::vector<Name> wanted;
		client::CollectWantedContent(store, wanted);
		std::set<uint32_t> ids;
		for (const Name &each : wanted)
			ids.insert(each.Id());
		return ids;
	};
	std::vector<Entity> rows;
	(void)client::WantedContentRevision(store);

	for (int round = 0; round < 300; round++) {
		const uint64_t revision = client::WantedContentRevision(store);
		const std::set<uint32_t> before = wantedNow();

		const size_t edits = below(5) + 1;
		for (size_t edit = 0; edit < edits; edit++) {
			if (rows.size() < 40 || below(6) == 0) rows.push_back(store.Create());
			const size_t at = below(rows.size());
			const Entity row = rows[at];
			switch (below(6)) {
			case 0:
				store.Set(row, Drawn(name()));
				break;
			case 1:
				store.Set(row, MaterialRef{.Asset = name()});
				break;
			case 2: {
				ParticleEmitter emitter;
				emitter.Texture = name();
				store.Set(row, emitter);
				break;
			}
			case 3:
				store.Remove<Visual>(row);
				break;
			case 4:
				store.Remove<MaterialRef>(row);
				break;
			default:
				store.Destroy(row);
				rows.erase(rows.begin() + static_cast<std::ptrdiff_t>(at));
			}
			// A host may clear between a write and the next look, and may look
			// between two writes of one row.
			if (below(3) == 0) store.ClearChanges();
			if (below(3) == 0) (void)client::WantedContentRevision(store);
		}

		const std::set<uint32_t> found = wantedNow();
		std::set<uint32_t> expected;
		const auto expect = [&expected](Name each) {
			if (each.IsValid()) expected.insert(each.Id());
		};
		for (const Entity row : rows) {
			if (const auto *visual = store.Get<Visual>(row)) expect(visual->Mesh);
			if (const auto *material = store.Get<MaterialRef>(row)) expect(material->Asset);
			if (const auto *emitter = store.Get<ParticleEmitter>(row)) expect(emitter->Texture);
		}
		INFO("round " << round);
		REQUIRE(found == expected);
		// Another list is always new demand.
		if (found != before) CHECK(client::WantedContentRevision(store) != revision);
	}
}

TEST_CASE("a planet stops waiting only for a map that cannot come", "[client][contentdemand][planet]") {
	const Name late("planets/late.planet"), shipped("demoassets/moon.planet");
	for (const bool replica : {false, true}) {
		INFO("replica: " << replica);
		Store store("content.planetmaps");
		for (const Name map : {late, shipped})
			store.Set(store.Create(), engine::scene::TerrainPlanet{.Map = map});
		store.SetAdoptOnly(replica);
		const auto waits = [&](Name map) {
			return engine::scene::PlanetLandOf(store, engine::scene::TerrainPlanet{.Map = map}).State ==
				   engine::scene::PlanetLandState::Awaited;
		};
		// A source may still have it.
		client::RefusePlanetMaps(store, {}, true);
		CHECK(waits(late));
		CHECK(waits(shipped));
		// With none left only what ships with the program can come. A server's word stands above that.
		client::RefusePlanetMaps(store, {}, false);
		CHECK(waits(late) == replica);
		CHECK(waits(shipped));
		client::RefusePlanetMaps(store, std::array{shipped}, true);
		CHECK(waits(shipped) == replica);
	}
}
