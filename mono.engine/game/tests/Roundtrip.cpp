// A game written out and read back is the same game.
//
// **One property, checked from several directions.** A save format has exactly
// one job and it is not "produces a plausible file" - it is that the thing you
// load is the thing you saved. Every case here writes a universe, loads it into
// a second one, and asks whether something specific survived: the tree, the
// values, the references, the script text, the world settings.

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Schema.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/game/Values.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/cameras/SurfaceCameras.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/characters/Controls.hpp>
#include <engine/scene/content/Shaders.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/deform/Cloth.hpp>
#include <engine/scene/editable/ImageGraph.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/LightingEffects.hpp>
#include <engine/scene/environment/RaytraceOptions.hpp>
#include <engine/scene/environment/Sunlight.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/scene/materials/Fur.hpp>
#include <engine/scene/materials/MaterialRef.hpp>
#include <engine/script/InstanceShim.hpp>
#include <engine/script/Instances.hpp>
#include <engine/script/SourceCache.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/vegetation/Streaming.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <spdlog/sinks/callback_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <new>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.game.roundtrip")
TEST_TIER("fast")

namespace {
	// Parses a forest and builds it under one parent, as a cell arrival does.
	bool ReadForest(
		engine::ecs::Store &store,
		std::string_view document,
		engine::ecs::Entity parent,
		std::string &error,
		std::vector<engine::ecs::Entity> &roots,
		std::vector<engine::game::InstanceDocumentIdentity> &identities
	) {
		roots.clear();
		identities.clear();
		engine::game::PreparedInstanceForest forest;
		return engine::game::PrepareInstanceForest(document, forest, error) &&
			   engine::game::RestoreInstanceForest(
				   store, forest, {&parent, 1}, false, error, roots, &identities
			   );
	}
}

using engine::core::CFrame;
using engine::core::Color3;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::NULL_ENTITY;
using engine::ecs::Store;
using engine::game::GameInfo;
using engine::game::LoadGame;
using engine::game::ParseXml;
using engine::game::SaveGame;
using engine::game::WriteGame;
using engine::game::XmlDocument;
using engine::game::XmlStatus;
using engine::world::Universe;
using engine::world::WorldId;
using engine::world::WorldSettings;

TEST_CASE("world documents reject duplicate instance identities", "[game][roundtrip]") {
	Universe worlds;
	std::string error;
	std::vector<engine::game::InstanceDocumentIdentity> identities;
	const std::string duplicate = "<World format=\"3\" name=\"Duplicate\">"
								  "<Item class=\"Part\" name=\"First\" id=\"1\"/>"
								  "<Item class=\"Part\" name=\"Second\" id=\"1\"/>"
								  "<Item class=\"SurfaceCamera\" name=\"Camera\" id=\"2\">"
								  "<Property name=\"CameraSubject\" type=\"ref\">1</Property></Item>"
								  "</World>";
	CHECK_FALSE(engine::game::ReadWorldDocument(worlds, duplicate, {}, error, &identities).IsValid());
	CHECK(error == "duplicate instance id 1 in world 'Duplicate'");
	CHECK(identities.empty());
	CHECK_FALSE(worlds.Find(Name("Duplicate")).IsValid());
	const std::string nested = "<World format=\"3\" name=\"Nested\">"
							   "<Item class=\"Part\" name=\"Parent\" id=\"1\">"
							   "<Item class=\"Part\" name=\"Child\" id=\"1\"/></Item></World>";
	CHECK_FALSE(engine::game::ReadWorldDocument(worlds, nested, {}, error, &identities).IsValid());
	CHECK_FALSE(worlds.Find(Name("Nested")).IsValid());
	const std::string prefix = "<World format=\"3\" name=\"Prefix\">"
							   "<Item class=\"Part\" id=\"1\"/><Item class=\"Part\" id=\"1x\"/></World>";
	CHECK_FALSE(engine::game::ReadWorldDocument(worlds, prefix, {}, error, &identities).IsValid());
	CHECK_FALSE(worlds.Find(Name("Prefix")).IsValid());

	const std::string legacy = "<World format=\"3\" name=\"Legacy\">"
							   "<Item class=\"Part\" name=\"First\"/>"
							   "<Item class=\"Part\" name=\"Second\" id=\"0\"/>"
							   "<Item class=\"Part\" name=\"Third\" id=\"0\"/>"
							   "</World>";
	CHECK(engine::game::ReadWorldDocument(worlds, legacy, {}, error, &identities).IsValid());
	const std::string ignored =
		"<World format=\"3\" name=\"Ignored\"><Other>"
		"<Item class=\"Part\" id=\"1\"/></Other><Item class=\"Part\" id=\"1\"/></World>";
	CHECK(engine::game::ReadWorldDocument(worlds, ignored, {}, error, &identities).IsValid());
	const std::string firstWorld =
		"<World format=\"3\" name=\"FirstWorld\"><Item class=\"Part\" name=\"Part\" id=\"1\"/></World>";
	const std::string secondWorld =
		"<World format=\"3\" name=\"SecondWorld\"><Item class=\"Part\" name=\"Part\" id=\"1\"/></World>";
	CHECK(engine::game::ReadWorldDocument(worlds, firstWorld, {}, error, &identities).IsValid());
	REQUIRE(identities.size() == 1);
	CHECK(identities.front().LocalId == 1);
	CHECK(engine::game::ReadWorldDocument(worlds, secondWorld, {}, error, &identities).IsValid());
	REQUIRE(identities.size() == 1);
	CHECK(identities.front().LocalId == 1);
	const std::string reference = "<World format=\"3\" name=\"Reference\">"
								  "<Item class=\"Part\" name=\"Target\" id=\"1\"/>"
								  "<Item class=\"SurfaceCamera\" name=\"Camera\" id=\"2\">"
								  "<Property name=\"CameraSubject\" type=\"ref\">1</Property></Item></World>";
	const WorldId referenceWorld = engine::game::ReadWorldDocument(worlds, reference, {}, error, &identities);
	REQUIRE(referenceWorld.IsValid());
	REQUIRE(identities.size() == 2);
	Entity target = NULL_ENTITY;
	Entity camera = NULL_ENTITY;
	for (const auto &identity : identities) {
		if (identity.LocalId == 1) target = identity.Instance;
		if (identity.LocalId == 2) camera = identity.Instance;
	}
	worlds.Enter(referenceWorld, [&](Store &store) {
		const auto *subject = store.Get<engine::scene::CameraSubject>(camera);
		REQUIRE(subject != nullptr);
		CHECK(subject->Target == target);
	});
}

TEST_CASE("duplicate instance identities are rejected before rebuilding", "[game][roundtrip]") {
	engine::game::RegisterGameClasses();
	Store store("duplicate identity");
	const Entity existing = store.CreateInstance(engine::scene::PartClass(), "Existing");
	engine::script::SourceCache cache;
	cache.Set(Name("keep.luau"), "original");
	store.SetResource(cache);
	const std::string document =
		"<Instance format=\"3\"><Sources><Source path=\"keep.luau\">replaced</Source></Sources>"
		"<Item class=\"Part\" name=\"Parent\" id=\"1\">"
		"<Item class=\"Part\" name=\"Child\" id=\"1\"/></Item></Instance>";
	std::string error;
	CHECK_FALSE(engine::game::ValidateInstanceDocument(document, error));
	CHECK(engine::game::ReadInstanceDocument(store, document, NULL_ENTITY, error) == NULL_ENTITY);
	size_t roots = 0;
	store.EachRoot([&](Entity) { ++roots; });
	CHECK(roots == 1);
	CHECK(store.Alive(existing));
	REQUIRE(store.Resource<engine::script::SourceCache>() != nullptr);
	REQUIRE(store.Resource<engine::script::SourceCache>()->Find(Name("keep.luau")) != nullptr);
	CHECK(*store.Resource<engine::script::SourceCache>()->Find(Name("keep.luau")) == "original");
}

TEST_CASE("instance reader preflights before changing the world", "[game][roundtrip]") {
	engine::game::RegisterGameClasses();
	Store store("instance preflight");
	const Entity existing = store.CreateInstance(engine::scene::PartClass(), "Existing");
	engine::script::SourceCache cache;
	cache.Set(Name("keep.luau"), "original");
	store.SetResource(cache);
	std::string child;
	SECTION("unknown class") {
		child = "<Item class=\"NoSuchClass\" name=\"Child\" id=\"2\"/>";
	}
	SECTION("malformed property") {
		child = "<Item class=\"Part\" name=\"Child\" id=\"2\">"
				"<Property name=\"Anchored\" type=\"bool\">invalid</Property></Item>";
	}
	const std::string document =
		"<Instance format=\"3\"><Sources><Source path=\"keep.luau\">replaced</Source></Sources>"
		"<Item class=\"Part\" name=\"Parent\" id=\"1\">" +
		child + "</Item></Instance>";
	std::string error;
	std::vector<engine::game::InstanceDocumentIdentity> identities;
	CHECK(
		engine::game::ReadInstanceDocument(store, document, NULL_ENTITY, error, &identities) == NULL_ENTITY
	);
	CHECK_FALSE(error.empty());
	CHECK(identities.empty());
	CHECK(store.Alive(existing));
	size_t roots = 0;
	store.EachRoot([&](Entity) { ++roots; });
	CHECK(roots == 1);
	const auto *after = store.Resource<engine::script::SourceCache>();
	REQUIRE(after);
	const auto *source = after->Find(Name("keep.luau"));
	REQUIRE(source);
	CHECK(*source == "original");
}

TEST_CASE("a saved planar Portal is refused by name and the rest of the world loads", "[game][roundtrip]") {
	engine::game::RegisterGameClasses();
	std::vector<std::string> warnings;
	const auto sink =
		std::make_shared<spdlog::sinks::callback_sink_mt>([&](const spdlog::details::log_msg &entry) {
			warnings.emplace_back(entry.payload.data(), entry.payload.size());
		});
	engine::core::Log::Logger().sinks().push_back(sink);
	Universe worlds;
	std::string error;
	const std::string document = "<World format=\"3\" name=\"OldPortals\">"
								 "<Item class=\"Part\" name=\"Pane\" id=\"1\">"
								 "<Item class=\"Portal\" name=\"Door\" id=\"2\">"
								 "<Property name=\"Destination\" type=\"ref\">3</Property>"
								 "<Item class=\"Part\" name=\"Inside\" id=\"4\"/></Item></Item>"
								 "<Item class=\"Part\" name=\"Exit\" id=\"3\"/>"
								 "</World>";
	CHECK(
		engine::game::ValidateInstanceDocument(
			"<Instance format=\"3\"><Item class=\"Part\" name=\"Pane\" id=\"1\">"
			"<Item class=\"Portal\" name=\"Door\" id=\"2\"/></Item></Instance>",
			error
		)
	);
	const WorldId loaded = engine::game::ReadWorldDocument(worlds, document, {}, error);
	std::erase(engine::core::Log::Logger().sinks(), sink);
	REQUIRE(loaded.IsValid());
	worlds.Enter(loaded, [&](Store &store) {
		size_t roots = 0;
		Entity pane = NULL_ENTITY;
		store.EachRoot([&](Entity root) {
			++roots;
			if (store.GetFullName(root) == "Pane") pane = root;
		});
		CHECK(roots == 2);
		REQUIRE(pane != NULL_ENTITY);
		CHECK(store.FindFirstChild(pane, "Door", true) == NULL_ENTITY);
		CHECK(store.FindFirstChild(pane, "Inside", true) == NULL_ENTITY);
	});
	CHECK(std::count_if(warnings.begin(), warnings.end(), [](const std::string &line) {
			  return line.find("Portal 'Door' was not loaded: planar portals were replaced by Wormhole") !=
					 std::string::npos;
		  }) == 1);
}

TEST_CASE("retired cloud class names load as CloudCompute", "[game][roundtrip][clouds]") {
	engine::game::RegisterGameClasses();
	const engine::ecs::ClassId cloudCompute = engine::ecs::Classes::Find(Name("CloudCompute"));
	const std::string legacy = GENERATE(std::string("Clouds"), std::string("CloudProcedural"));
	Store store("legacy clouds");
	const std::string document = "<Instance format=\"3\"><Item class=\"" + legacy +
								 "\" name=\"Sky\" id=\"1\">"
								 "<Property name=\"Color\" type=\"Color3\">0.25, 0.5, 0.75</Property>"
								 "<Property name=\"Cover\" type=\"float\">0.3</Property>"
								 "<Property name=\"Density\" type=\"float\">0.9</Property>"
								 "<Property name=\"WindSpeed\" type=\"float\">11</Property>"
								 "<Property name=\"Enabled\" type=\"bool\">false</Property>"
								 "</Item></Instance>";
	std::string error;
	const Entity cloud = engine::game::ReadInstanceDocument(store, document, NULL_ENTITY, error);
	INFO(error);
	REQUIRE(cloud != NULL_ENTITY);
	CHECK(store.ClassOf(cloud) == cloudCompute);
	const auto *look = store.Get<engine::scene::Clouds>(cloud);
	REQUIRE(look != nullptr);
	CHECK(look->Colour.G == Catch::Approx(0.5f));
	CHECK(look->Cover == Catch::Approx(0.3f));
	CHECK(look->Density == Catch::Approx(0.9f));
	CHECK(look->WindSpeed == Catch::Approx(11.0f));
	CHECK_FALSE(look->Enabled);
	// The shape it never authored is the class default.
	REQUIRE(store.Get<engine::scene::CloudCompute>(cloud) != nullptr);
	CHECK(store.Get<engine::scene::CloudCompute>(cloud)->Steps == engine::scene::CloudCompute{}.Steps);
}

TEST_CASE("a CloudShadows child of an old world becomes its cloud's shadows", "[game][roundtrip][clouds]") {
	engine::game::RegisterGameClasses();
	const std::string shadowItem = "<Item class=\"CloudShadows\" name=\"Weather Cloud Shadows\" id=\"3\">"
								   "<Property name=\"Strength\" type=\"float\">0.72</Property>"
								   "<Property name=\"DistanceMetres\" type=\"float\">2048</Property>"
								   "<Property name=\"Cascades\" type=\"int\">2</Property>";
	Universe worlds;
	std::string error;
	const std::string document = "<World format=\"3\" name=\"OldWeather\">"
								 "<Item class=\"WeatherCompute\" name=\"Weather\" id=\"1\">"
								 "<Item class=\"CloudShadows\" name=\"Own\" id=\"5\">"
								 "<Property name=\"Enabled\" type=\"bool\">false</Property></Item></Item>"
								 "<Item class=\"CloudCompute\" name=\"Layer\" id=\"2\">"
								 "<Property name=\"Source\" type=\"ref\">1</Property>" +
								 shadowItem +
								 "</Item></Item>"
								 "<Item class=\"CloudCompute\" name=\"Plain\" id=\"4\"/>"
								 "<Item class=\"CloudCompute\" name=\"Kept\" id=\"6\">"
								 "<Item class=\"CloudShadows\" name=\"Holder\" id=\"7\">"
								 "<Item class=\"Folder\" name=\"Inside\" id=\"8\"/></Item></Item>"
								 "<Item class=\"CloudCompute\" name=\"Untouched\" id=\"9\">"
								 "<Property name=\"Source\" type=\"ref\">1</Property>"
								 "<Item class=\"CloudShadows\" name=\"Defaults\" id=\"10\"/></Item>"
								 "</World>";
	const WorldId loaded = engine::game::ReadWorldDocument(worlds, document, {}, error);
	INFO(error);
	REQUIRE(loaded.IsValid());
	const auto named = [](Store &store, std::string_view name) {
		Entity found = NULL_ENTITY;
		store.EachRoot([&](Entity root) {
			if (store.InstanceNameOf(root) == Name(name)) found = root;
		});
		REQUIRE(found != NULL_ENTITY);
		return found;
	};
	const auto check = [&](Store &store) {
		const Entity layer = named(store, "Layer"), weather = named(store, "Weather");
		const auto *shadows = store.Get<engine::scene::CloudShadows>(layer);
		REQUIRE(shadows != nullptr);
		CHECK(shadows->Strength == Catch::Approx(0.72f));
		CHECK(shadows->DistanceMetres == 2048.0f);
		CHECK(shadows->Cascades == 2);
		CHECK(shadows->Enabled);
		CHECK(store.Get<engine::scene::CloudSource>(layer)->Source == weather);
		CHECK_FALSE(store.Get<engine::scene::WeatherCompute>(weather)->ShadowsEnabled);
		CHECK(store.FindFirstChild(layer, "Weather Cloud Shadows") == NULL_ENTITY);
		CHECK(store.FindFirstChild(weather, "Own") == NULL_ENTITY);
		CHECK_FALSE(store.Has<engine::scene::CloudShadows>(named(store, "Plain")));
		// Settings left at their defaults still count, over a weather that casts none.
		const auto *untouched = store.Get<engine::scene::CloudShadows>(named(store, "Untouched"));
		REQUIRE(untouched != nullptr);
		CHECK(*untouched == engine::scene::CloudShadows{});
		// One that holds something stays, and its cloud has its settings.
		const Entity kept = named(store, "Kept");
		CHECK(store.Has<engine::scene::CloudShadows>(kept));
		CHECK(store.FindFirstChild(store.FindFirstChild(kept, "Holder"), "Inside") != NULL_ENTITY);
	};
	worlds.Enter(loaded, check);
	// It is saved the new way, and reads back the same.
	const std::string saved = engine::game::WriteWorldDocument(worlds, loaded, error);
	CHECK(saved.find("ShadowStrength") != std::string::npos);
	CHECK(saved.find("Weather Cloud Shadows") == std::string::npos);
	Universe others;
	const WorldId again = engine::game::ReadWorldDocument(others, saved, {}, error);
	REQUIRE(again.IsValid());
	others.Enter(again, check);
}

TEST_CASE("a ClothGroup saved before Bounciness loads it unset", "[game][roundtrip]") {
	// cloth-remake.md U14: worlds hold properties by name, so a group written
	// before the row had Bounciness takes the unset -1 and keeps the Damping
	// it was saved with; a set one is written and read back.
	engine::game::RegisterGameClasses();
	Store store("cloth before Bounciness");
	const std::string old = "<Instance format=\"3\"><Item class=\"ClothGroup\" name=\"Net\" id=\"1\">"
							"<Property name=\"WindDrag\" type=\"float\">0.5</Property>"
							"<Property name=\"Damping\" type=\"float\">0.25</Property>"
							"<Property name=\"PushParts\" type=\"bool\">true</Property>"
							"</Item></Instance>";
	std::string error;
	const Entity group = engine::game::ReadInstanceDocument(store, old, NULL_ENTITY, error);
	INFO(error);
	REQUIRE(group != NULL_ENTITY);
	const auto *row = store.Get<engine::scene::ClothGroup>(group);
	REQUIRE(row != nullptr);
	CHECK(row->Bounciness == -1.0f);
	CHECK(row->Damping == 0.25f);
	CHECK(row->WindDrag == 0.5f);
	CHECK(row->PushParts);

	const float bounciness = 0.15f;
	REQUIRE(store.SetProperty(group, Name("Bounciness"), &bounciness, sizeof(bounciness)));
	const std::string saved = engine::game::WriteInstanceDocument(store, group);
	REQUIRE_FALSE(saved.empty());
	Store again("cloth with Bounciness");
	const Entity loaded = engine::game::ReadInstanceDocument(again, saved, NULL_ENTITY, error);
	REQUIRE(loaded != NULL_ENTITY);
	CHECK(again.Get<engine::scene::ClothGroup>(loaded)->Bounciness == bounciness);
	CHECK(again.Get<engine::scene::ClothGroup>(loaded)->Damping == 0.25f);
}

TEST_CASE("world document output limit preserves the source world", "[game][roundtrip]") {
	engine::game::RegisterGameClasses();
	Universe worlds;
	WorldSettings settings;
	settings.Name = Name("Bounded");
	const WorldId world = worlds.Create(settings);
	Entity part = NULL_ENTITY;
	worlds.Enter(world, [&](Store &store) {
		part = store.CreateInstance(engine::scene::PartClass(), "Part");
	});
	std::string error;
	const std::string unlimited = engine::game::WriteWorldDocument(worlds, world, error);
	REQUIRE_FALSE(unlimited.empty());
	std::vector<engine::game::InstanceDocumentIdentity> identities;
	CHECK(engine::game::WriteWorldDocument(worlds, world, error, &identities, unlimited.size()) == unlimited);
	REQUIRE_FALSE(identities.empty());
	CHECK(engine::game::WriteWorldDocument(worlds, world, error, &identities, unlimited.size() - 1).empty());
	CHECK_FALSE(error.empty());
	CHECK(identities.empty());
	CHECK(worlds.Enter(world, [&](Store &store) {
		CHECK(store.Alive(part));
	}) == engine::world::WorldStatus::Ok);
}

TEST_CASE("world document capture preserves unrelated length errors", "[game][roundtrip]") {
	engine::game::RegisterGameClasses();
	const auto klass =
		engine::ecs::Classes::Register("test.ThrowingDocumentProperty", engine::scene::PartClass(), {});
	engine::ecs::PropertyDescriptor descriptor;
	descriptor.Name = Name("ThrowingDocumentProperty");
	descriptor.Type = engine::ecs::PropertyType::Float;
	descriptor.Size = sizeof(float);
	descriptor.Get = [](const Store &, Entity, void *) -> bool {
		throw std::length_error("property getter failure");
	};
	engine::ecs::Classes::Computed(klass, descriptor);
	Universe worlds;
	WorldSettings settings;
	settings.Name = Name("Throwing");
	const WorldId world = worlds.Create(settings);
	worlds.Enter(world, [&](Store &store) { REQUIRE(store.CreateInstance(klass, "Part") != NULL_ENTITY); });
	std::string error;
	try {
		(void)engine::game::WriteWorldDocument(worlds, world, error);
		FAIL("expected the property getter to throw");
	} catch (const engine::game::XmlOutputLimit &) {
		FAIL("unrelated property error was treated as an XML output limit");
	} catch (const std::length_error &exception) {
		CHECK(std::string_view(exception.what()) == "property getter failure");
	}
	CHECK(worlds.Enter(world, [](Store &) {}) == engine::world::WorldStatus::Ok);
}

TEST_CASE("instance document preflight preserves reader exceptions", "[game][roundtrip]") {
	engine::game::RegisterGameClasses();
	std::string document;
	SECTION("unknown properties are ignored") {
		document = "<Instance format=\"3\"><Item id=\"1\" class=\"Part\" name=\"Part\">"
				   "<Property name=\"RemovedProperty\" type=\"bool\">invalid</Property></Item></Instance>";
	}
	SECTION("explicit terrain overrides legacy fields") {
		document = "<Instance format=\"3\"><Item id=\"1\" class=\"Workspace\" name=\"Workspace\">"
				   "<Property name=\"TerrainSeed\">invalid</Property>"
				   "<Item id=\"2\" class=\"Terrain\" name=\"Terrain\"/></Item></Instance>";
	}
	std::string error;
	REQUIRE(engine::game::ValidateInstanceDocument(document, error));
	Store store("preflight acceptance");
	CHECK(engine::game::ReadInstanceDocument(store, document, NULL_ENTITY, error) != NULL_ENTITY);
}

TEST_CASE("a saved world holds the recipe of its ground and none of the chunks", "[game][roundtrip]") {
	engine::game::RegisterGameClasses();
	Universe worlds;
	WorldSettings settings;
	settings.Name = Name("Ground");
	const WorldId source = worlds.Create(settings);
	const auto stream = [](Store &store) {
		const Entity eye = store.Create();
		store.Set(eye, engine::scene::Transform{});
		store.SetResource(engine::scene::ActiveCamera{eye});
		(void)engine::scene::StreamTerrain(store, 1000);
	};
	const auto count = [](Store &store) { return store.Query<const engine::scene::TerrainChunk>().Count(); };
	size_t streamed = 0;
	worlds.Enter(source, [&](Store &store) {
		engine::scene::Terrain &recipe = engine::scene::TerrainOf(store);
		recipe.Generator = Name("Hills");
		recipe.ViewDistance = 100.0f;
		recipe.Enabled = true;
		stream(store);
		streamed = count(store);
	});
	REQUIRE(streamed > 0);

	std::string error;
	const std::string document = engine::game::WriteWorldDocument(worlds, source, error);
	REQUIRE_FALSE(document.empty());
	CHECK(document.find("TerrainChunk") == std::string::npos);
	REQUIRE(worlds.Destroy(source) == engine::world::WorldStatus::Ok);
	const WorldId loaded = engine::game::ReadWorldDocument(worlds, document, {}, error);
	INFO(error);
	REQUIRE(loaded.IsValid());
	worlds.Enter(loaded, [&](Store &store) {
		CHECK(count(store) == 0);
		stream(store);
		CHECK(count(store) == streamed);
		// Physics on an authority takes in only chunks that carry the mark.
		size_t marked = 0;
		store.Each<const engine::scene::TerrainChunk, const engine::scene::HostDerived>(
			[&](Entity, const engine::scene::TerrainChunk &, const engine::scene::HostDerived &) { marked++; }
		);
		CHECK(marked == streamed);
	});
}

TEST_CASE(
	"a saved world holds the recipe of its plants, what was taken and none of the plants", "[game][roundtrip]"
) {
	using namespace engine::vegetation;
	engine::game::RegisterGameClasses();
	Universe worlds;
	WorldSettings settings;
	settings.Name = Name("Garden");
	const WorldId source = worlds.Create(settings);
	const auto rows = [](Store &store) { return store.Query<const VegetationRow>().Count(); };
	// As an editor grows it: the trunks, and the fields that are drawn.
	const auto grow = [](Store &store, Entity layer) {
		const Entity eye = store.Create();
		store.Set(eye, engine::scene::Transform{});
		store.SetResource(engine::scene::ActiveCamera{eye});
		for (int tick = 0; tick < 4000; tick++) {
			store.AdvanceTick(1.0f / 60.0f);
			(void)engine::scene::StreamTerrain(store, 1000);
			StreamVegetation(store, VegetationRole::Presented);
			if (tick > 12 && StatsOf(store, layer).Waiting == 0) break;
			std::this_thread::sleep_for(std::chrono::microseconds(200));
		}
		return StatsOf(store, layer);
	};
	const Vector3 taken{4.0f, 0.0f, -3.0f};
	VegetationStats grown;
	SpeciesRecipe birch = *FindBuiltInSpecies("Birch");
	birch.Name = "Garden Birch";
	birch.Height = 7.5f;
	worlds.Enter(source, [&](Store &store) {
		engine::scene::Terrain &ground = engine::scene::TerrainOf(store);
		ground.Generator = Name("Hills");
		ground.ViewDistance = 100.0f;
		ground.Enabled = true;
		REQUIRE(StoreSpecies(store, birch) != NULL_ENTITY);
		const Entity layer = store.CreateInstance(VegetationLayerClass(), "Copse");
		REQUIRE(store.SetParent(layer, engine::scene::WorkspaceOf(store)));
		VegetationLayer &recipe = *store.GetMutable<VegetationLayer>(layer);
		recipe.Species = "Garden Birch";
		recipe.Seed = 9;
		recipe.Density = 3.0f;
		recipe.ViewDistance = 48.0f;
		REQUIRE(ClearVegetation(store, layer, taken, 5.0f));
		grown = grow(store, layer);
		CHECK(store.Query<const engine::scene::FoliageField>().Count() == grown.Fields);
	});
	REQUIRE(grown.Trunks > 0);
	REQUIRE(grown.Fields > 0);

	std::string error;
	const std::string document = engine::game::WriteWorldDocument(worlds, source, error);
	REQUIRE_FALSE(document.empty());
	for (const char *grew :
		 {"VegetationTrunk", "VegetationField", "VegetationKind", "VegetationMesh", "FoliageField", "Plants"})
		CHECK(document.find(grew) == std::string::npos);
	REQUIRE(worlds.Destroy(source) == engine::world::WorldStatus::Ok);
	const WorldId loaded = engine::game::ReadWorldDocument(worlds, document, {}, error);
	INFO(error);
	REQUIRE(loaded.IsValid());
	worlds.Enter(loaded, [&](Store &store) {
		CHECK(rows(store) == 0);
		const Entity layer = store.FindFirstChild(engine::scene::WorkspaceOf(store), "Copse");
		REQUIRE(layer != NULL_ENTITY);
		CHECK(store.Get<VegetationLayer>(layer)->Seed == 9);
		CHECK(store.Get<VegetationLayer>(layer)->Density == 3.0f);
		REQUIRE(store.Get<VegetationClearings>(layer) != nullptr);
		CHECK(IsCleared(*store.Get<VegetationClearings>(layer), taken));
		SpeciesRecipe held;
		REQUIRE(FindSpecies(store, "Garden Birch", held));
		CHECK(held.Height == 7.5f);
		const VegetationStats again = grow(store, layer);
		CHECK(again.Trunks == grown.Trunks);
		CHECK(again.Trees == grown.Trees);
		CHECK(again.Fields == grown.Fields);
	});
}

TEST_CASE("instance document identities follow emitted items across a rebuild", "[game][roundtrip]") {
	engine::game::RegisterGameClasses();
	Store source("identity source");
	const Entity root = source.CreateInstance(engine::scene::PartClass(), "Root");
	const Entity first = source.CreateInstance(engine::scene::PartClass(), "Repeated");
	const Entity second = source.CreateInstance(engine::scene::PartClass(), "Repeated");
	const Entity nested = source.CreateInstance(engine::scene::PartClass(), "Nested");
	const Entity transient = source.CreateInstance(engine::scene::PartClass(), "Transient");
	REQUIRE(source.SetParent(first, root));
	REQUIRE(source.SetParent(second, root));
	REQUIRE(source.SetParent(nested, second));
	REQUIRE(source.SetParent(transient, root));
	source.Set(transient, engine::scene::TransientComponent{});

	std::vector<engine::game::InstanceDocumentIdentity> before;
	const std::string document = engine::game::WriteInstanceDocument(source, root, &before);
	REQUIRE_FALSE(document.empty());
	CHECK(document == engine::game::WriteInstanceDocument(source, root));
	REQUIRE(before.size() == 4);
	CHECK(std::none_of(before.begin(), before.end(), [&](const auto &row) {
		return row.Instance == transient;
	}));

	Store target("identity target");
	std::vector<engine::game::InstanceDocumentIdentity> after;
	std::string error;
	const Entity copy = engine::game::ReadInstanceDocument(target, document, NULL_ENTITY, error, &after);
	INFO(error);
	REQUIRE(target.Alive(copy));
	REQUIRE(after.size() == before.size());
	const auto restored = [&](Entity original) {
		const auto found = std::find_if(before.begin(), before.end(), [&](const auto &row) {
			return row.Instance == original;
		});
		if (found == before.end()) return NULL_ENTITY;
		const auto match = std::find_if(after.begin(), after.end(), [&](const auto &row) {
			return row.LocalId == found->LocalId;
		});
		return match == after.end() ? NULL_ENTITY : match->Instance;
	};
	CHECK(restored(root) == copy);
	REQUIRE(restored(first) != NULL_ENTITY);
	REQUIRE(restored(second) != NULL_ENTITY);
	CHECK(restored(first) != restored(second));
	CHECK(target.ParentOf(restored(first)) == copy);
	CHECK(target.ParentOf(restored(second)) == copy);
	CHECK(target.ParentOf(restored(nested)) == restored(second));
	CHECK(engine::game::ReadInstanceDocument(target, "bad", NULL_ENTITY, error, &after) == NULL_ENTITY);
	CHECK(after.empty());
}

TEST_CASE(
	"a world restored over itself keeps its instances' handles and never reissues others", "[game][roundtrip]"
) {
	engine::game::RegisterGameClasses();
	Universe worlds;
	WorldSettings settings;
	settings.Name = Name("Restored");
	WorldId world = worlds.Create(settings);
	Entity workspace = NULL_ENTITY;
	Entity kept = NULL_ENTITY;
	Entity lost = NULL_ENTITY;
	worlds.Enter(world, [&](Store &store) {
		workspace = engine::scene::InstallServices(store);
		kept = store.CreateInstance(engine::scene::PartClass(), "Kept");
		lost = store.CreateInstance(engine::scene::PartClass(), "Lost");
		REQUIRE(store.SetParent(kept, workspace));
		REQUIRE(store.SetParent(lost, workspace));
	});

	std::string error;
	std::vector<engine::game::InstanceDocumentIdentity> written;
	const std::string document = engine::game::WriteWorldDocument(worlds, world, error, &written);
	INFO(error);
	REQUIRE_FALSE(document.empty());

	// What a run does between the snapshot and the restore: it destroys one
	// written instance, mints others, and one of them recycles that index.
	engine::game::WorldDocumentRestore restore;
	std::vector<Entity> issued;
	worlds.Enter(world, [&](Store &store) {
		store.DestroyInstance(lost);
		for (int index = 0; index < 6; ++index)
			issued.push_back(store.CreateInstance(engine::scene::PartClass(), "Minted"));
		for (const auto &identity : written) {
			issued.push_back(identity.Instance);
			if (store.Alive(identity.Instance)) restore.Keep.push_back(identity);
		}
		restore.Previous = store.Lineage();
	});
	issued.push_back(lost);
	worlds.Destroy(world);

	std::vector<engine::game::InstanceDocumentIdentity> restored;
	world = engine::game::ReadWorldDocument(worlds, document, Name{}, error, &restored, &restore);
	REQUIRE(world.IsValid());
	REQUIRE(restored.size() == written.size());
	worlds.Enter(world, [&](Store &store) {
		// Every instance still alive at the restore is back at its own handle.
		CHECK(store.InstanceNameOf(kept).Text() == "Kept");
		CHECK(store.ParentOf(kept) == workspace);
		CHECK(store.InstanceNameOf(workspace).Text() == "Workspace");
		CHECK_FALSE(store.Alive(lost));

		// The one destroyed during the run is back under a handle nobody held.
		const Entity relost = store.FindFirstChild(workspace, "Lost");
		REQUIRE(relost != NULL_ENTITY);
		CHECK(std::find(issued.begin(), issued.end(), relost) == issued.end());
		for (int index = 0; index < 16; ++index) {
			const Entity fresh = store.CreateInstance(engine::scene::PartClass(), "Fresh");
			CHECK(std::find(issued.begin(), issued.end(), fresh) == issued.end());
		}
	});
}

TEST_CASE("single-node documents expose references to surviving children", "[game][roundtrip]") {
	using namespace engine;
	game::RegisterGameClasses();
	Store source("node-source");
	const Entity camera = source.CreateInstance(ecs::Classes::Find(Name("SurfaceCamera")), "Camera");
	const Entity child = source.CreateInstance(scene::PartClass(), "Subject");
	REQUIRE(source.SetParent(child, camera));
	REQUIRE(source.SetProperty(camera, Name("CameraSubject"), &child, sizeof(child)));
	std::vector<game::InstanceDocumentExternalReference> external;
	std::vector<game::InstanceDocumentIdentity> identities;
	const std::string document = game::WriteInstanceNodeDocument(source, camera, external, &identities);
	REQUIRE_FALSE(document.empty());
	REQUIRE(identities.size() == 1);
	CHECK(identities.front().Instance == camera);
	REQUIRE(external.size() == 1);
	CHECK(external.front().Property == Name("CameraSubject"));
	CHECK(external.front().Target == child);
	Store target("node-target");
	std::string error;
	const Entity rebuilt = game::ReadInstanceDocument(target, document, NULL_ENTITY, error);
	INFO(error);
	REQUIRE(rebuilt != NULL_ENTITY);
	CHECK_FALSE(target.HasChildren(rebuilt));
	const auto *subject = target.Get<scene::CameraSubject>(rebuilt);
	REQUIRE(subject != nullptr);
	CHECK(subject->Target == NULL_ENTITY);
	REQUIRE(source.SetProperty(camera, Name("CameraSubject"), &camera, sizeof(camera)));
	const std::string selfDocument = game::WriteInstanceNodeDocument(source, camera, external);
	REQUIRE_FALSE(selfDocument.empty());
	CHECK(external.empty());
	const Entity selfCopy = game::ReadInstanceDocument(target, selfDocument, NULL_ENTITY, error);
	REQUIRE(selfCopy != NULL_ENTITY);
	const auto *selfSubject = target.Get<scene::CameraSubject>(selfCopy);
	REQUIRE(selfSubject != nullptr);
	CHECK(selfSubject->Target == selfCopy);

	const Entity rootScript = script::MakeScript(source, "Scripts/root.luau", "RootScript");
	const Entity nested = script::MakeScript(source, "Scripts/child.luau", "ChildScript");
	REQUIRE(source.SetParent(nested, rootScript));
	script::SourceCache cache;
	cache.Set(Name("Scripts/root.luau"), "print('root')");
	cache.Set(Name("Scripts/child.luau"), "print('child')");
	source.SetResource(cache);
	const std::string scriptDocument =
		game::WriteInstanceNodeDocument(source, rootScript, external, &identities);
	REQUIRE_FALSE(scriptDocument.empty());
	CHECK(scriptDocument.find("Scripts/root.luau") != std::string::npos);
	CHECK(scriptDocument.find("Scripts/child.luau") == std::string::npos);
	CHECK(external.empty());
	REQUIRE(identities.size() == 1);
	CHECK(identities.front().Instance == rootScript);

	CHECK(game::WriteInstanceNodeDocument(source, NULL_ENTITY, external, &identities).empty());
	CHECK(external.empty());
	CHECK(identities.empty());
}

TEST_CASE("a Fur is saved as the text of its style and comes back a Fur", "[game][roundtrip]") {
	engine::game::RegisterGameClasses();
	Store source("fur-source"), target("fur-target");
	const auto put = [&](Entity fur, const char *name, const auto &value) {
		REQUIRE(source.SetProperty(fur, Name(name), &value, sizeof(value)));
	};
	const Entity model = source.CreateInstance(engine::scene::ModelClass(), "Fox");
	const Entity fur = source.CreateInstance(engine::scene::FurClass(), "Coat");
	REQUIRE(source.SetParent(fur, model));
	put(fur, "Drawn", Name("Curves"));
	put(fur, "Layers", int32_t(14));
	put(fur, "Height", 0.05f);
	put(fur, "CoatMap", Name("fox-coat.atex"));
	const std::string document = engine::game::WriteInstanceDocument(source, model);
	CHECK(document.find("strand:drawn=Curves;layers=14") != std::string::npos);
	CHECK(document.find("\"Layers\"") == std::string::npos);

	const Entity parent = target.CreateInstance(engine::scene::ModelClass(), "Parent");
	std::vector<Entity> roots;
	std::vector<engine::game::InstanceDocumentIdentity> identities;
	std::string error;
	REQUIRE(ReadForest(target, document, parent, error, roots, identities));
	const Entity back = target.FindFirstChild(roots.at(0), "Coat");
	REQUIRE(target.IsA(back, engine::scene::FurClass()));
	for (const char *const name : {"Height", "RootWidth"}) {
		float was = 0.0f, is = 1.0f;
		REQUIRE(source.GetProperty(fur, Name(name), &was, sizeof(was)));
		REQUIRE(target.GetProperty(back, Name(name), &is, sizeof(is)));
		CHECK(was == is);
	}
	const auto &left = *source.Get<engine::scene::MaterialRef>(fur);
	const auto &right = *target.Get<engine::scene::MaterialRef>(back);
	CHECK(left.MaterialTexture0 == right.MaterialTexture0);
	CHECK(left.MaterialTexture1 == right.MaterialTexture1);
	CHECK(right.Shader == Name("engine.Fur"));
}

TEST_CASE("instance forests retain references and sources across roots", "[game][roundtrip]") {
	using namespace engine;
	game::RegisterGameClasses();
	Store source("forest-source");
	const Entity camera = source.CreateInstance(ecs::Classes::Find(Name("SurfaceCamera")), "Camera");
	const Entity model = source.CreateInstance(scene::ModelClass(), "Model");
	const Entity part = source.CreateInstance(scene::PartClass(), "Target");
	REQUIRE(source.SetParent(part, model));
	REQUIRE(source.SetProperty(camera, Name("CameraSubject"), &part, sizeof(part)));
	const Entity scriptInstance = script::MakeScript(source, "Scripts/forest.luau", "Script");
	script::SourceCache cache;
	cache.Set(Name("Scripts/forest.luau"), "print('forest')");
	cache.Set(Name("Scripts/unrelated.luau"), "print('other')");
	source.SetResource(cache);

	const std::array roots{camera, model, scriptInstance};
	std::vector<game::InstanceDocumentIdentity> before;
	const std::string document = game::WriteInstanceForestDocument(source, roots, &before);
	REQUIRE_FALSE(document.empty());
	CHECK(document.find("Scripts/unrelated.luau") == std::string::npos);
	CHECK(
		game::WriteInstanceForestDocument(source, std::span(&camera, 1)) ==
		game::WriteInstanceDocument(source, camera)
	);
	Store target("forest-target");
	const Entity parent = target.CreateInstance(scene::ModelClass(), "Parent");
	std::vector<Entity> restoredRoots;
	std::vector<game::InstanceDocumentIdentity> after;
	std::string error;
	REQUIRE(ReadForest(target, document, parent, error, restoredRoots, after));
	REQUIRE(restoredRoots.size() == roots.size());
	REQUIRE(before.size() == after.size());
	const auto restored = [&](Entity original) {
		const auto found = std::find_if(before.begin(), before.end(), [&](const auto &row) {
			return row.Instance == original;
		});
		if (found == before.end()) return NULL_ENTITY;
		const auto match = std::find_if(after.begin(), after.end(), [&](const auto &row) {
			return row.LocalId == found->LocalId;
		});
		return match == after.end() ? NULL_ENTITY : match->Instance;
	};
	for (size_t index = 0; index < roots.size(); ++index) {
		CHECK(restoredRoots[index] == restored(roots[index]));
		CHECK(target.ParentOf(restoredRoots[index]) == parent);
	}
	const auto *subject = target.Get<scene::CameraSubject>(restored(camera));
	REQUIRE(subject != nullptr);
	CHECK(subject->Target == restored(part));
	CHECK(target.ParentOf(restored(part)) == restored(model));
	const auto *restoredCache = target.Resource<script::SourceCache>();
	REQUIRE(restoredCache != nullptr);
	REQUIRE(restoredCache->Find(Name("Scripts/forest.luau")) != nullptr);
	CHECK(*restoredCache->Find(Name("Scripts/forest.luau")) == "print('forest')");
	CHECK(restoredCache->Find(Name("Scripts/unrelated.luau")) == nullptr);

	CHECK(game::WriteInstanceForestDocument(source, std::array{camera, camera}, &before).empty());
	CHECK(before.empty());
	CHECK(game::WriteInstanceForestDocument(source, std::array{model, part}).empty());
	CHECK(game::WriteInstanceForestDocument(source, {}).empty());
	CHECK_FALSE(ReadForest(
		target,
		"<Instance format=\"1\"><Item id=\"1\"/><Item id=\"1\"/></Instance>",
		parent,
		error,
		restoredRoots,
		after
	));
	CHECK(restoredRoots.empty());
	CHECK(after.empty());
	const Entity invalidParent = target.Create();
	CHECK_FALSE(ReadForest(target, document, invalidParent, error, restoredRoots, after));
	CHECK_FALSE(error.empty());
	CHECK(restoredRoots.empty());
	CHECK(after.empty());
	CHECK_FALSE(ReadForest(
		target,
		"<Instance format=\"1\"><Sources><Source path=\"Scripts/forest.luau\">changed</Source>"
		"</Sources><Item class=\"Part\" name=\"Partial\" id=\"1\" />"
		"<Item class=\"MissingClass\" name=\"Bad\" id=\"2\" /></Instance>",
		parent,
		error,
		restoredRoots,
		after
	));
	CHECK(restoredRoots.empty());
	CHECK(after.empty());
	CHECK(target.FindFirstChild(parent, "Partial") == NULL_ENTITY);
	const auto *unchangedCache = target.Resource<script::SourceCache>();
	REQUIRE(unchangedCache != nullptr);
	REQUIRE(unchangedCache->Find(Name("Scripts/forest.luau")) != nullptr);
	CHECK(*unchangedCache->Find(Name("Scripts/forest.luau")) == "print('forest')");
}

TEST_CASE(
	"authored Lighting effect children survive XML export and import", "[game][roundtrip][lighting-effects]"
) {
	using namespace engine;
	scene::RegisterSceneClasses();
	Store source("game.lighting-effects.source");
	scene::InstallServices(source);
	const Entity lighting = scene::ServiceOf(source, ecs::Classes::Find(Name("Lighting")));
	const auto add = [&]<typename Effect>(const char *className, Effect settings) {
		const Entity child = source.CreateInstance(ecs::Classes::Find(Name(className)), className);
		REQUIRE(source.SetParent(child, lighting));
		source.Set(child, settings);
	};
	add("BloomEffect", scene::BloomEffect{.Intensity = 0.7f, .Threshold = 1.5f, .Radius = 9.0f});
	add("DepthOfFieldEffect",
		scene::DepthOfFieldEffect{
			.Intensity = 0.4f, .FocusDistance = 32.0f, .FocusRange = 12.0f, .Radius = 7.0f
		});
	add("GodRaysEffect",
		scene::GodRaysEffect{.Intensity = 0.6f, .Threshold = 1.2f, .Radius = 64.0f, .Enabled = false});
	add(
		"FogEffect",
		scene::FogEffect{.Color = {0.1f, 0.2f, 0.3f}, .Start = 16.0f, .End = 96.0f, .HazeDistance = 4'000.0f}
	);
	const scene::RaytraceOptions traced{
		.SunSize = 2.5f,
		.ReflectionRays = 3,
		.HistoryFrames = 64,
		.Mode = scene::RaytraceMode::PathTraced,
		.Upscaler = scene::RaytraceUpscaler::Temporal,
		.GlobalIllumination = scene::RaytraceResolution::Quarter,
		.Enabled = true
	};
	add("RaytraceOptions", traced);
	const std::string document = game::WriteInstanceDocument(source, lighting);
	REQUIRE_FALSE(document.empty());
	Store restored("game.lighting-effects.restored");
	std::string error;
	const Entity copy = game::ReadInstanceDocument(restored, document, NULL_ENTITY, error);
	INFO(error);
	REQUIRE(copy != NULL_ENTITY);
	const auto childNamed = [&](const char *className) {
		Entity found = NULL_ENTITY;
		restored.EachChild(copy, [&](Entity child) {
			if (restored.ClassOf(child) == ecs::Classes::Find(Name(className))) found = child;
		});
		REQUIRE(found != NULL_ENTITY);
		return found;
	};
	const auto *bloom = restored.Get<scene::BloomEffect>(childNamed("BloomEffect"));
	REQUIRE(bloom != nullptr);
	CHECK(bloom->Intensity == 0.7f);
	CHECK(bloom->Threshold == 1.5f);
	CHECK(bloom->Radius == 9.0f);
	const auto *depth = restored.Get<scene::DepthOfFieldEffect>(childNamed("DepthOfFieldEffect"));
	REQUIRE(depth != nullptr);
	CHECK(depth->Intensity == 0.4f);
	CHECK(depth->FocusDistance == 32.0f);
	CHECK(depth->FocusRange == 12.0f);
	CHECK(depth->Radius == 7.0f);
	const auto *rays = restored.Get<scene::GodRaysEffect>(childNamed("GodRaysEffect"));
	REQUIRE(rays != nullptr);
	CHECK(rays->Intensity == 0.6f);
	CHECK(rays->Threshold == 1.2f);
	CHECK(rays->Radius == 64.0f);
	CHECK_FALSE(rays->Enabled);
	const auto *fog = restored.Get<scene::FogEffect>(childNamed("FogEffect"));
	REQUIRE(fog != nullptr);
	CHECK(fog->Color == Color3{0.1f, 0.2f, 0.3f});
	CHECK(fog->Start == 16.0f);
	CHECK(fog->End == 96.0f);
	CHECK(fog->HazeDistance == 4'000.0f);
	const auto *options = restored.Get<scene::RaytraceOptions>(childNamed("RaytraceOptions"));
	REQUIRE(options != nullptr);
	CHECK(*options == traced);
	CHECK(scene::RaytraceOptionsOf(restored) == traced);
	const auto resolved = scene::LightingOf(restored);
	CHECK(resolved.BloomIntensity == 0.7f);
	CHECK(resolved.DepthOfFieldIntensity == 0.4f);
	CHECK(resolved.GodRayIntensity == 0.0f);
	CHECK(resolved.FogColor == fog->Color);
}

TEST_CASE(
	"authored live image graph properties preserve typed overrides and references", "[game][imagegraph]"
) {
	engine::scene::RegisterSceneClasses();
	Store source("game.imagegraph.source");
	const auto entity = source.CreateInstance(engine::scene::ImageGraphClass(), "WeatherGraph");
	REQUIRE(engine::scene::SetImageGraphInstanceKey(source, entity, Name("weather")));
	REQUIRE(engine::scene::SetImageGraphAsset(source, entity, Name("graphs/weather.aimagegraph")));
	REQUIRE(engine::scene::SetImageGraphOutput(source, entity, Name("mask")));
	std::array<engine::scene::ImageGraphInput, 4> inputs;
	inputs[0].Name = Name("opacity");
	inputs[0].Number = .75;
	inputs[1].Name = Name("enabled");
	inputs[1].Kind = engine::scene::ImageGraphInputKind::Boolean;
	inputs[1].Boolean = true;
	inputs[2].Name = Name("tint");
	inputs[2].Kind = engine::scene::ImageGraphInputKind::Colour;
	inputs[2].Colour = {12, 34, 56, 78};
	inputs[3].Name = Name("source");
	inputs[3].Kind = engine::scene::ImageGraphInputKind::String;
	inputs[3].String = "textures/cloud.png";
	REQUIRE(engine::scene::SetImageGraphInputs(source, entity, inputs));
	const auto encoded = engine::game::WriteInstanceDocument(source, entity);
	CHECK(encoded.find("Inputs") != std::string::npos);
	Store restored("game.imagegraph.restored");
	std::string error;
	const auto reopened = engine::game::ReadInstanceDocument(restored, encoded, NULL_ENTITY, error);
	INFO(error);
	REQUIRE(reopened != NULL_ENTITY);
	REQUIRE(restored.Get<engine::scene::ImageGraph>(reopened) != nullptr);
	CHECK(
		restored.Get<engine::scene::ImageGraph>(reopened)->Inputs ==
		source.Get<engine::scene::ImageGraph>(entity)->Inputs
	);
	CHECK(
		engine::scene::ImageGraphContentName(restored, reopened).Text() ==
		"imagegraph-instance://weather#mask"
	);
	const auto duplicate = engine::game::ReadInstanceDocument(restored, encoded, NULL_ENTITY, error);
	CHECK(duplicate == NULL_ENTITY);
	CHECK(
		engine::scene::ImageGraphContentName(restored, reopened).Text() ==
		"imagegraph-instance://weather#mask"
	);
}

namespace {
	// Everything a document can name has to be registered before one is read,
	// which is what `game`'s dependency on `scene` and `script` is for.
	void RegisterEverything() {
		engine::scene::RegisterSceneClasses();
		engine::script::ScriptClass();
	}

	WorldId AddWorld(Universe &universe, std::string_view name, double tickRate = 60.0) {
		WorldSettings settings;
		settings.Name = Name(name);
		settings.TickRate = tickRate;
		return universe.Create(settings);
	}

	// A temporary path that does not collide between test cases.
	std::filesystem::path ScratchFile(std::string_view leaf) {
		return std::filesystem::temp_directory_path() / leaf;
	}

	std::filesystem::path ScratchDirectory(std::string_view leaf) {
		const std::filesystem::path directory = ScratchFile(leaf);
		std::error_code ignored;
		std::filesystem::remove_all(directory, ignored);
		std::filesystem::create_directories(directory);
		return directory;
	}

	Entity ChildNamed(const Store &store, Entity parent, std::string_view name) {
		return store.FindFirstChild(parent, name);
	}

	template <class Value> Value PropertyOf(const Store &store, Entity instance, std::string_view name) {
		Value value{};
		REQUIRE(store.GetProperty(instance, Name(name), &value, sizeof(value)));
		return value;
	}

	void AddPart(Universe &universe, WorldId world, std::string_view name) {
		universe.Enter(world, [name](Store &store) {
			store.CreateInstance(engine::scene::PartClass(), name);
		});
	}
}

TEST_CASE("a universe of worlds survives a save and a load", "[game][roundtrip]") {
	RegisterEverything();

	Universe source;
	const WorldId start = AddWorld(source, "Start", 30.0);
	AddWorld(source, "Lobby");

	source.Enter(start, [](Store &store) {
		const Entity model = store.CreateInstance(engine::scene::PartClass(), "Model");
		const Entity child = store.CreateInstance(engine::scene::PartClass(), "Child");
		store.SetParent(child, model);
	});

	const auto path = ScratchFile("engine-game-roundtrip.agame");
	std::string error;
	REQUIRE(SaveGame(source, Name("RoundTrip"), path, error));
	CHECK(error.empty());

	Universe loaded;
	GameInfo info;
	REQUIRE(LoadGame(loaded, path, info, error));
	CHECK(error.empty());

	CHECK(info.Name == Name("RoundTrip"));
	REQUIRE(info.Worlds.size() == 2);
	CHECK(info.Worlds[0] == Name("Start"));
	CHECK(info.Worlds[1] == Name("Lobby"));

	// **The worlds are worlds, not names in a list.** A loader that recorded
	// what the file said without creating anything would pass every check
	// above, which is why the handle is resolved and entered.
	const WorldId restored = loaded.Find(Name("Start"));
	REQUIRE(restored.IsValid());

	bool found = false;
	loaded.Enter(restored, [&](Store &store) {
		const Entity model = store.FindFirstRoot("Model");
		REQUIRE(model != NULL_ENTITY);
		found = ChildNamed(store, model, "Child") != NULL_ENTITY;
	});
	CHECK(found);

	std::filesystem::remove(path);
}

TEST_CASE(
	"workspace surface budgets survive a game save and a snapshot, and refuse negative reads",
	"[game][roundtrip][surfacebudget]"
) {
	// Workspace surface budgets survive a game save and load.
	{
		RegisterEverything();

		Universe source;
		const WorldId world = AddWorld(source, "SurfaceBudget");
		source.Enter(world, [](Store &store) {
			engine::scene::InstallServices(store);
			const Entity workspace = engine::scene::WorkspaceOf(store);
			int32_t panes = 320;
			int32_t bounces = 1;
			REQUIRE(store.SetProperty(workspace, Name("MaxSurfaces"), &panes, sizeof(panes)));
			REQUIRE(store.SetProperty(workspace, Name("SurfaceBounces"), &bounces, sizeof(bounces)));
		});

		const auto path = ScratchFile("engine-game-surface-budget.agame");
		std::string error;
		REQUIRE(SaveGame(source, Name("SurfaceBudget"), path, error));

		Universe loaded;
		GameInfo info;
		REQUIRE(LoadGame(loaded, path, info, error));
		const WorldId restored = loaded.Find(Name("SurfaceBudget"));
		REQUIRE(restored.IsValid());
		loaded.Enter(restored, [](Store &store) {
			engine::scene::InstallServices(store);
			const Entity workspace = engine::scene::WorkspaceOf(store);
			CHECK(PropertyOf<int32_t>(store, workspace, "MaxSurfaces") == 320);
			CHECK(PropertyOf<int32_t>(store, workspace, "SurfaceBounces") == 1);
		});
		std::filesystem::remove(path);
	}

	// Workspace surface resources survive an ECS snapshot.
	{
		RegisterEverything();
		Store source("game.surfacebudget.snapshot.source");
		source.SetResource(engine::scene::SurfaceLimit{320});
		source.SetResource(engine::scene::SurfaceBounces{1});
		engine::core::ByteWriter writer;
		REQUIRE(source.Save(writer));

		Store restored("game.surfacebudget.snapshot.restored");
		engine::core::ByteReader reader(writer.Bytes());
		REQUIRE(restored.Load(reader));
		REQUIRE(restored.Resource<engine::scene::SurfaceLimit>() != nullptr);
		REQUIRE(restored.Resource<engine::scene::SurfaceBounces>() != nullptr);
		CHECK(restored.Resource<engine::scene::SurfaceLimit>()->Panes == 320);
		CHECK(restored.Resource<engine::scene::SurfaceBounces>()->Levels == 1);
	}

	// Workspace surface resource readers reject negative values.
	{
		RegisterEverything();
		const auto checkRejected = [](engine::ecs::ComponentId component, void *value) {
			engine::core::ByteWriter writer;
			writer.WriteInt32(-1);
			engine::core::ByteReader reader(writer.Bytes());
			engine::ecs::Components::Describe(component).Read(reader, value, 1);
			CHECK(reader.Failed());
		};

		engine::scene::SurfaceLimit limit;
		engine::scene::SurfaceBounces bounces;
		checkRejected(engine::ecs::Components::Of<engine::scene::SurfaceLimit>(), &limit);
		checkRejected(engine::ecs::Components::Of<engine::scene::SurfaceBounces>(), &bounces);
	}
}

TEST_CASE("a multi-file universe restores authored settings and shader scripts", "[game][roundtrip]") {
	RegisterEverything();

	engine::world::UniverseSettings universeSettings;
	universeSettings.Mode = engine::world::ExecutionMode::WorldSerial;
	universeSettings.MaximumCatchUpTicks = 5;
	universeSettings.WorldParallelFloorMilliseconds = 0.125f;
	universeSettings.BusBudgetPerTick = 17;
	universeSettings.ChannelQueueLimit = 23;
	universeSettings.ChannelsPerWorld = 29;
	Universe source(universeSettings);

	WorldSettings worldSettings;
	worldSettings.Name = Name("Shader World");
	worldSettings.TickRate = 30.0;
	worldSettings.IdleTickRate = 3.0;
	worldSettings.PhysicsTickRate = 15.0;
	worldSettings.ScriptTickRate = 20.0;
	worldSettings.ReplicationTickRate = 10.0;
	worldSettings.GlobalSimulatedNetworkLatency = 12.5;
	worldSettings.IsolationLevel = engine::world::Isolation::Dedicated;
	worldSettings.FaultLimit = 7;
	worldSettings.RenderingProfile = Name("Cinematic");
	const WorldId world = source.Create(worldSettings);
	REQUIRE(world.IsValid());
	WorldSettings remoteSettings;
	remoteSettings.Name = Name("Match Host");
	remoteSettings.TickRate = 20.0;
	remoteSettings.IsolationLevel = engine::world::Isolation::Dedicated;
	REQUIRE(source.CreateRemote(remoteSettings, Name("host-1")).IsValid());

	const std::string shaderCode = "#version 450\nvoid main() { }";
	source.Enter(world, [&](Store &store) {
		const Entity shader = store.CreateInstance(engine::scene::ShaderScriptClass(), "Atmosphere");
		REQUIRE(shader != NULL_ENTITY);
		REQUIRE(engine::scene::SetShaderSource(store, shader, shaderCode));
	});

	const std::filesystem::path directory = ScratchDirectory("atomic-multifile-roundtrip");
	const std::filesystem::path manifest = directory / "cinematic.auniverse";
	std::string error;
	engine::game::UniverseFileOptions fileOptions;
	fileOptions.HttpEnabled = true;
	fileOptions.PublisherKey = "0123456789abcdef";
	fileOptions.Cdns = {
		engine::game::UniverseCdn{.Name = "primary", .Location = "cdn.example.test:9080"},
		engine::game::UniverseCdn{.Name = "fallback", .Location = "cdn-backup.example.test:9080"},
	};
	fileOptions.DataStore.Enabled = true;
	fileOptions.DataStore.Backend = "sqlite";
	fileOptions.DataStore.Root = "stores";
	REQUIRE(SaveUniverse(source, Name("Cinematic Game"), {}, manifest, fileOptions, error));
	CHECK(error.empty());
	CHECK(std::filesystem::is_regular_file(manifest));
	CHECK(std::filesystem::is_regular_file(directory / "cinematic.worlds/1-Shader_World.aworld"));
	CHECK(std::filesystem::is_directory(directory / "assets"));

	Universe loaded;
	GameInfo info;
	REQUIRE(LoadGame(loaded, manifest, info, error));
	CHECK(error.empty());
	CHECK(info.Name == Name("Cinematic Game"));
	CHECK(info.Assets == directory / "assets");
	CHECK(info.HttpEnabled);
	CHECK_FALSE(info.RecursiveWorldDiscovery);
	CHECK(info.PublisherKey == "0123456789abcdef");
	REQUIRE(info.Cdns.size() == 2);
	CHECK(info.Cdns[0].Name == "primary");
	CHECK(info.Cdns[0].Location == "cdn.example.test:9080");
	CHECK(info.Cdns[1].Name == "fallback");
	CHECK(info.DataStore.Enabled);
	CHECK(info.DataStore.Backend == "sqlite");
	CHECK(info.DataStore.Root == std::filesystem::path("stores"));
	CHECK(loaded.Settings().Mode == engine::world::ExecutionMode::WorldSerial);
	CHECK(loaded.Settings().MaximumCatchUpTicks == 5);
	CHECK(loaded.Settings().WorldParallelFloorMilliseconds == 0.125f);
	CHECK(loaded.Settings().BusBudgetPerTick == 17);
	CHECK(loaded.Settings().ChannelQueueLimit == 23);
	CHECK(loaded.Settings().ChannelsPerWorld == 29);

	const WorldId restored = loaded.Find(Name("Shader World"));
	REQUIRE(restored.IsValid());
	const WorldSettings restoredSettings = loaded.SettingsOf(restored);
	CHECK(restoredSettings.TickRate == 30.0);
	CHECK(restoredSettings.IdleTickRate == 3.0);
	CHECK(restoredSettings.PhysicsTickRate == 15.0);
	CHECK(restoredSettings.ScriptTickRate == 20.0);
	CHECK(restoredSettings.ReplicationTickRate == 10.0);
	CHECK(restoredSettings.GlobalSimulatedNetworkLatency == 12.5);
	CHECK(restoredSettings.IsolationLevel == engine::world::Isolation::Dedicated);
	CHECK(restoredSettings.FaultLimit == 7);
	CHECK(restoredSettings.RenderingProfile == Name("Cinematic"));
	loaded.Enter(restored, [&](Store &store) {
		const engine::scene::ShaderText shader = engine::scene::ShaderTextOf(store, Name("Atmosphere"));
		REQUIRE(shader.Found);
		CHECK(shader.Code == shaderCode);
	});
	const WorldId restoredRemote = loaded.Find(Name("Match Host"));
	REQUIRE(restoredRemote.IsValid());
	CHECK(loaded.IsRemote(restoredRemote));
	CHECK(loaded.HostOf(restoredRemote) == Name("host-1"));
	CHECK(loaded.SettingsOf(restoredRemote).TickRate == 20.0);
	CHECK(loaded.SettingsOf(restoredRemote).IsolationLevel == engine::world::Isolation::Dedicated);

	std::filesystem::remove_all(directory);
}

TEST_CASE("recursive universe discovery is ordered and does not walk links", "[game][roundtrip]") {
	RegisterEverything();

	const std::filesystem::path directory = ScratchDirectory("atomic-multifile-discovery");
	const std::filesystem::path nested = directory / "nested";
	std::filesystem::create_directories(nested);

	Universe source;
	const WorldId alpha = AddWorld(source, "Alpha");
	std::string error;
	REQUIRE(engine::game::ExportWorld(source, alpha, nested / "alpha.aworld", error));

	const std::filesystem::path outside = ScratchDirectory("atomic-multifile-outside");
	Universe hiddenSource;
	const WorldId hidden = AddWorld(hiddenSource, "Hidden");
	REQUIRE(engine::game::ExportWorld(hiddenSource, hidden, outside / "hidden.aworld", error));
	std::error_code linkError;
	std::filesystem::create_directory_symlink(outside, directory / "linked", linkError);

	const std::filesystem::path manifest = directory / "discovery.auniverse";
	{
		std::ofstream file(manifest, std::ios::binary);
		file << R"(<?xml version="1.0"?>
<UniverseManifest format="1" name="Discovery" recursive="true" />
)";
	}

	Universe loaded;
	GameInfo info;
	REQUIRE(LoadGame(loaded, manifest, info, error));
	REQUIRE(info.Worlds.size() == 1);
	CHECK(info.Worlds[0] == Name("Alpha"));
	CHECK(loaded.Find(Name("Alpha")).IsValid());
	CHECK_FALSE(loaded.Find(Name("Hidden")).IsValid());

	std::filesystem::remove_all(directory);
	std::filesystem::remove_all(outside);
}

TEST_CASE(
	"a universe manifest cannot point a world or a DataStore outside its directory", "[game][roundtrip]"
) {
	// A universe world reference cannot escape its directory.
	{
		RegisterEverything();

		const std::filesystem::path directory = ScratchDirectory("atomic-multifile-contained");
		const std::filesystem::path manifest = directory / "unsafe.auniverse";
		{
			std::ofstream file(manifest, std::ios::binary);
			file << R"(<?xml version="1.0"?>
<UniverseManifest format="1" name="Unsafe" recursive="false">
	<WorldFile path="../outside.aworld" />
</UniverseManifest>
)";
		}

		Universe loaded;
		AddWorld(loaded, "Existing");
		GameInfo info;
		std::string error;
		CHECK_FALSE(LoadGame(loaded, manifest, info, error));
		CHECK(error.find("leaves the universe directory") != std::string::npos);
		CHECK(loaded.Count() == 0);

		std::filesystem::remove_all(directory);
	}

	// A NUL hides the name the file system would open from the extension check.
	{
		const std::filesystem::path directory = ScratchDirectory("atomic-multifile-nul");
		const std::filesystem::path manifest = directory / "unsafe.auniverse";
		std::ofstream(directory / "private.txt", std::ios::binary) << "private";
		std::ofstream(manifest, std::ios::binary) << R"(<?xml version="1.0"?>
<UniverseManifest format="1" name="Unsafe" recursive="false">
	<WorldFile path="private.txt&#0;.aworld" />
</UniverseManifest>
)";
		Universe loaded;
		GameInfo info;
		std::string error;
		CHECK_FALSE(LoadGame(loaded, manifest, info, error));
		CHECK(error.find("invalid universe-relative path") != std::string::npos);
		std::filesystem::remove_all(directory);
	}

	// A universe DataStore path cannot escape its directory.
	{
		RegisterEverything();

		const std::filesystem::path directory = ScratchDirectory("atomic-datastore-contained");
		const std::filesystem::path manifest = directory / "unsafe.auniverse";
		{
			std::ofstream file(manifest, std::ios::binary);
			file << R"(<?xml version="1.0"?>
<UniverseManifest format="1" name="Unsafe" recursive="false">
	<DataStore backend="binary" path="../outside" />
</UniverseManifest>
)";
		}

		Universe loaded;
		AddWorld(loaded, "Existing");
		GameInfo info;
		std::string error;
		CHECK_FALSE(LoadGame(loaded, manifest, info, error));
		CHECK(error.find("leaves the universe directory") != std::string::npos);
		CHECK(loaded.Count() == 0);

		std::filesystem::remove_all(directory);
	}
}

TEST_CASE("a missing or future multi-file universe leaves no partial worlds", "[game][roundtrip]") {
	RegisterEverything();

	const std::filesystem::path directory = ScratchDirectory("atomic-multifile-invalid");
	const std::filesystem::path manifest = directory / "invalid.auniverse";
	{
		std::ofstream file(manifest, std::ios::binary);
		file << R"(<?xml version="1.0"?>
<UniverseManifest format="1" name="Missing" recursive="false">
	<WorldFile path="missing.aworld" />
</UniverseManifest>
)";
	}

	Universe loaded;
	AddWorld(loaded, "Existing");
	GameInfo info;
	std::string error;
	CHECK_FALSE(LoadGame(loaded, manifest, info, error));
	CHECK(error.find("missing.aworld") != std::string::npos);
	CHECK(loaded.Count() == 0);

	{
		std::ofstream file(manifest, std::ios::binary | std::ios::trunc);
		file << R"(<?xml version="1.0"?>
<UniverseManifest format="2" name="Future" recursive="false" />
)";
	}
	AddWorld(loaded, "Existing Again");
	CHECK_FALSE(LoadGame(loaded, manifest, info, error));
	CHECK(error.find("this build reads 1") != std::string::npos);
	CHECK(loaded.Count() == 1);

	std::filesystem::remove_all(directory);
}

TEST_CASE("a world's settings are an element and survive the trip", "[game][roundtrip]") {
	// **What `<WorldProperties>` is for, checked from both ends.** The settings
	// used to be attributes on `<World>` *and* were written from a
	// default-constructed `WorldSettings`, so every file claimed 60Hz whatever
	// the world was authored at. Moving them into an element is the visible
	// half; writing the world's real numbers is the half that was a bug.
	RegisterEverything();

	WorldSettings slowSettings;
	slowSettings.Name = Name("Slow");
	slowSettings.TickRate = 30.0;
	slowSettings.PhysicsTickRate = 15.0;
	slowSettings.ReplicationTickRate = 10.0;
	slowSettings.GlobalSimulatedNetworkLatency = 42.5;
	Universe configured;
	REQUIRE(configured.Create(slowSettings).IsValid());

	const std::string document = WriteGame(configured, Name("Settings"));

	// The element exists and the numbers are in it, not on `<World>`.
	XmlDocument parsed;
	REQUIRE(ParseXml(document, parsed) == XmlStatus::Ok);
	REQUIRE(parsed.Root() != nullptr);
	CHECK(parsed.Root()->Attribute("format") == "3");

	const engine::game::XmlElement *world = nullptr;
	for (const uint32_t index : parsed.Root()->Children) {
		const engine::game::XmlElement *child = parsed.At(index);
		if (child != nullptr && child->Name == "World") {
			world = child;
		}
	}
	REQUIRE(world != nullptr);
	CHECK(world->Attribute("name") == "Slow");
	CHECK(world->Attribute("tickRate").empty());

	const engine::game::XmlElement *properties = nullptr;
	for (const uint32_t index : world->Children) {
		const engine::game::XmlElement *child = parsed.At(index);
		if (child != nullptr && child->Name == "WorldProperties") {
			properties = child;
		}
	}
	REQUIRE(properties != nullptr);
	CHECK(properties->Attribute("tickRate") == "30");
	CHECK(properties->Attribute("idleTickRate") == "2");
	CHECK(properties->Attribute("physicsTickRate") == "15");
	CHECK(properties->Attribute("replicationTickRate") == "10");
	CHECK(properties->Attribute("globalSimulatedNetworkLatency") == "42.5");
	CHECK(properties->Attribute("faultLimit") == "3");
	CHECK(properties->Attribute("renderingProfile") == "DefaultPBR");

	// **The exported world document has the same section**, spelled out as
	// text rather than re-parsed. `scripts/Lobby.aworld` is checked in as the
	// worked example of this format, and a test that only parsed its own
	// output would let the two drift until somebody opened the file.
	std::string error;
	Universe plain;
	AddWorld(plain, "Lobby");
	plain.Enter(plain.Find(Name("Lobby")), [](Store &store) {
		const Entity workspace = engine::scene::InstallServices(store);
		const Entity baseplate = store.CreateInstance(engine::scene::PartClass(), "Baseplate");
		store.SetParent(baseplate, workspace);
	});

	const std::string exported = engine::game::WriteWorldDocument(plain, plain.Find(Name("Lobby")), error);

	CHECK(exported.find(R"(<World format="3" name="Lobby">)") != std::string::npos);

	// **No camera in the example either.** `scripts/Lobby.aworld` is the worked
	// example of this format and it carried one until the viewer's camera
	// stopped being content; a file with somebody's viewpoint in it is exactly
	// what a reader would copy.
	CHECK(exported.find(R"(class="Camera")") == std::string::npos);
	CHECK(exported.find(R"(class="Workspace")") != std::string::npos);
	CHECK(
		exported.find(
			"\t<WorldProperties tickRate=\"60\" idleTickRate=\"2\" "
			"physicsTickRate=\"0\" scriptTickRate=\"0\" replicationTickRate=\"0\" "
			"globalSimulatedNetworkLatency=\"0\" faultLimit=\"3\" "
			"isolation=\"Shared\" "
			"renderingProfile=\"DefaultPBR\" />"
		) != std::string::npos
	);

	// And it reads back as 30 rather than as the default, which is the whole
	// point of writing it.
	const auto path = ScratchFile("engine-game-settings.agame");
	REQUIRE(SaveGame(configured, Name("Settings"), path, error));

	Universe loaded;
	GameInfo info;
	REQUIRE(LoadGame(loaded, path, info, error));

	const WorldId restored = loaded.Find(Name("Slow"));
	REQUIRE(restored.IsValid());
	CHECK(loaded.SettingsOf(restored).TickRate == 30.0);
	CHECK(loaded.SettingsOf(restored).PhysicsTickRate == 15.0);
	CHECK(loaded.SettingsOf(restored).ReplicationTickRate == 10.0);
	CHECK(loaded.SettingsOf(restored).GlobalSimulatedNetworkLatency == 42.5);

	std::filesystem::remove(path);
}

TEST_CASE("authored universe tuning survives the game-file trip", "[game][roundtrip]") {
	RegisterEverything();

	engine::world::UniverseSettings settings;
	settings.Mode = engine::world::ExecutionMode::WorldSerial;
	settings.MaximumCatchUpTicks = 3;
	settings.WorldParallelFloorMilliseconds = 0.25f;
	settings.BusBudgetPerTick = 19;
	settings.ChannelQueueLimit = 7;
	settings.ChannelsPerWorld = 9;

	Universe source(settings);
	AddWorld(source, "Lobby");

	const auto path = ScratchFile("engine-game-universe-settings.agame");
	std::string error;
	REQUIRE(SaveGame(source, Name("Tuned"), path, error));

	Universe loaded;
	GameInfo info;
	REQUIRE(LoadGame(loaded, path, info, error));

	CHECK(loaded.Settings().Mode == engine::world::ExecutionMode::WorldSerial);
	CHECK(loaded.Settings().MaximumCatchUpTicks == 3);
	CHECK(loaded.Settings().WorldParallelFloorMilliseconds == 0.25f);
	CHECK(loaded.Settings().BusBudgetPerTick == 19);
	CHECK(loaded.Settings().ChannelQueueLimit == 7);
	CHECK(loaded.Settings().ChannelsPerWorld == 9);
	CHECK(info.Universe.Mode == engine::world::ExecutionMode::WorldSerial);
	CHECK(info.Universe.MaximumCatchUpTicks == 3);
	CHECK(info.Universe.WorldParallelFloorMilliseconds == 0.25f);
	CHECK(info.Universe.BusBudgetPerTick == 19);
	CHECK(info.Universe.ChannelQueueLimit == 7);
	CHECK(info.Universe.ChannelsPerWorld == 9);

	std::filesystem::remove(path);
}

TEST_CASE("a world's services are in the file like anything else", "[game][roundtrip]") {
	// **A service is an instance, so the format needed nothing added for it.**
	// That is the point of making them entities rather than a side table: they
	// are written by the same walk that writes a part, they resolve by the same
	// class lookup, and the only thing that had to be true was that
	// `RegisterGameClasses` reaches them - which it does, through
	// `RegisterSceneClasses`.
	RegisterEverything();

	Universe source;
	const WorldId world = AddWorld(source, "Lobby");
	source.Enter(world, [](Store &store) {
		const Entity workspace = engine::scene::InstallServices(store);
		const Entity camera = engine::scene::WorldCameraOf(store);
		REQUIRE(camera != NULL_ENTITY);
		store.GetMutable<engine::scene::Camera>(camera)->FieldOfViewRadians = 0.8f;
		store.GetMutable<engine::scene::Camera>(camera)->Type = engine::scene::CameraType::Scriptable;
		store.SetParent(store.CreateInstance(engine::scene::PartClass(), "Baseplate"), workspace);

		const Entity storage = store.FindFirstRoot("ServerStorage");
		const Name shared("Shared");
		REQUIRE(store.SetProperty(storage, Name("Scope"), &shared, sizeof(shared)));
	});

	const auto path = ScratchFile("engine-game-services.agame");
	std::string error;
	REQUIRE(SaveGame(source, Name("Serviced"), path, error));

	Universe loaded;
	GameInfo info;
	REQUIRE(LoadGame(loaded, path, info, error));

	const WorldId restored = loaded.Find(Name("Lobby"));
	REQUIRE(restored.IsValid());

	loaded.Enter(restored, [](Store &store) {
		const Entity workspace = store.FindFirstRoot("Workspace");
		REQUIRE(workspace != NULL_ENTITY);
		CHECK(ChildNamed(store, workspace, "Baseplate") != NULL_ENTITY);
		const Entity camera = ChildNamed(store, workspace, "Camera");
		REQUIRE(camera != NULL_ENTITY);
		CHECK(store.Get<engine::scene::Camera>(camera)->FieldOfViewRadians == Catch::Approx(0.8f));
		engine::scene::InstallServices(store);
		CHECK(engine::scene::WorldCameraOf(store) == camera);
		CHECK(store.Resource<engine::scene::ActiveCamera>()->Entity == camera);
		CHECK(store.Get<engine::scene::Camera>(camera)->Type == engine::scene::CameraType::Scriptable);

		const Entity starter = store.FindFirstRoot("StarterPlayer");
		REQUIRE(starter != NULL_ENTITY);
		CHECK(ChildNamed(store, starter, "StarterPlayerScripts") != NULL_ENTITY);

		// **An authored scope survives, and it is the one that would not have.** It is
		// a computed property over a `uint8_t`, so it is written as a word and
		// read back through a setter, the path a plain field never takes.
		const Entity storage = store.FindFirstRoot("ServerStorage");
		REQUIRE(storage != NULL_ENTITY);
		const auto *service = store.Get<engine::scene::ServiceComponent>(storage);
		REQUIRE(service != nullptr);
		CHECK(service->Scope == engine::scene::ServiceScope::Shared);

		const Entity scripts = store.FindFirstRoot("ServerScriptService");
		REQUIRE(scripts != NULL_ENTITY);
		CHECK(
			store.Get<engine::scene::ServiceComponent>(scripts)->Scope == engine::scene::ServiceScope::Server
		);
	});

	std::filesystem::remove(path);
}

TEST_CASE("SoundService's children and volume are in the file", "[game][roundtrip][sound]") {
	RegisterEverything();
	Universe source;
	const WorldId world = AddWorld(source, "Loud");
	source.Enter(world, [](Store &store) {
		engine::scene::InstallServices(store);
		const Entity service = engine::scene::SoundServiceOf(store);
		const auto make = [&](const char *kind, const char *name, Entity parent) {
			const Entity made = store.CreateInstance(engine::ecs::Classes::Find(Name(kind)), name);
			REQUIRE(store.SetParent(made, parent));
			return made;
		};
		const Entity group = make("SoundGroup", "Music", service);
		const Entity theme = make("Sound", "Theme", make("Folder", "Themes", service));
		REQUIRE(store.SetProperty(theme, Name("SoundGroup"), &group, sizeof(group)));
		const float volume = 0.25f;
		REQUIRE(store.SetProperty(service, Name("Volume"), &volume, sizeof(volume)));
	});

	const auto check = [](Store &store) {
		engine::scene::InstallServices(store);
		size_t services = 0;
		store.EachRoot([&](Entity root) {
			services += store.InstanceNameOf(root) == Name("SoundService") ? 1 : 0;
		});
		CHECK(services == 1);
		const Entity service = engine::scene::SoundServiceOf(store);
		REQUIRE(service != NULL_ENTITY);
		const Entity group = ChildNamed(store, service, "Music");
		const Entity themes = ChildNamed(store, service, "Themes");
		REQUIRE(group != NULL_ENTITY);
		REQUIRE(themes != NULL_ENTITY);
		const Entity theme = ChildNamed(store, themes, "Theme");
		REQUIRE(theme != NULL_ENTITY);
		CHECK(store.Get<engine::scene::Sound>(theme)->Group == group);
		float volume = 0.0f;
		REQUIRE(store.GetProperty(service, Name("Volume"), &volume, sizeof(volume)));
		CHECK(volume == 0.25f);
	};

	std::string error;
	const auto game = ScratchFile("engine-game-sound-service.agame");
	REQUIRE(SaveGame(source, Name("Loud"), game, error));
	Universe loaded;
	GameInfo info;
	REQUIRE(LoadGame(loaded, game, info, error));
	loaded.Enter(loaded.Find(Name("Loud")), check);

	const auto alone = ScratchFile("engine-game-sound-service.aworld");
	REQUIRE(engine::game::ExportWorld(source, world, alone, error));
	Universe imported;
	const WorldId single = engine::game::ImportWorld(imported, alone, Name{}, error);
	REQUIRE(single.IsValid());
	imported.Enter(single, check);
	std::filesystem::remove(game);
	std::filesystem::remove(alone);

	// A document from before the service was an instance names none, and gains
	// one when its host installs services.
	const std::string old = "<World format=\"3\" name=\"Old\"><Item class=\"Workspace\" name=\"Workspace\">"
							"<Item class=\"Part\" name=\"Floor\"/></Item></World>";
	const WorldId before = engine::game::ReadWorldDocument(imported, old, {}, error);
	REQUIRE(before.IsValid());
	imported.Enter(before, [](Store &store) {
		const Entity workspace = engine::scene::InstallServices(store);
		CHECK(ChildNamed(store, workspace, "Floor") != NULL_ENTITY);
		CHECK(engine::scene::SoundServiceOf(store) != NULL_ENTITY);
	});
}

TEST_CASE("an instance moves between two worlds", "[game][roundtrip]") {
	// **What the explorer's cross-world drag is made of.** An `ecs::Entity` is
	// an index into one store, so a subtree cannot be handed across - it is
	// described by the same writer a save file uses and rebuilt on the far
	// side. The properties, the children and the script text all have to come
	// with it, and the script text is the one that would not have: a `Script`
	// carries a *path*, and the program itself lives in the source world's
	// `SourceCache`.
	RegisterEverything();

	Universe universe;
	const WorldId from = AddWorld(universe, "From");
	const WorldId to = AddWorld(universe, "To");

	std::string document;
	universe.Enter(from, [&](Store &store) {
		const Entity model = store.CreateInstance(engine::scene::PartClass(), "Model");

		const Vector3 size{4.0f, 8.0f, 4.0f};
		store.SetProperty(model, Name("Size"), &size, sizeof(size));

		const Entity child = store.CreateInstance(engine::scene::PartClass(), "Child");
		store.SetParent(child, model);

		const Entity script = store.CreateInstance(engine::script::ScriptClass(), "Behaviour");
		store.SetParent(script, model);

		const Name path("scripts/behaviour.luau");
		store.SetProperty(script, Name("Source"), &path, sizeof(path));

		engine::script::SourceCache cache;
		cache.Set(path, "print('moved')");

		// A second program the move must *not* drag along: writing the whole
		// source cache would carry every script in the world across.
		cache.Set(Name("scripts/stays.luau"), "print('stays')");
		store.SetResource(cache);

		document = engine::game::WriteInstanceDocument(store, model);
	});

	REQUIRE_FALSE(document.empty());

	std::string error;
	Entity rebuilt = NULL_ENTITY;
	universe.Enter(to, [&](Store &store) {
		// The destination already has something in it, which is the case
		// `ReadWorldBody` refuses and this one has to allow.
		store.CreateInstance(engine::scene::PartClass(), "Existing");

		engine::script::SourceCache cache;
		cache.Set(Name("scripts/local.luau"), "print('local')");
		store.SetResource(cache);

		rebuilt = engine::game::ReadInstanceDocument(store, document, NULL_ENTITY, error);
	});

	REQUIRE(rebuilt != NULL_ENTITY);
	CHECK(error.empty());

	universe.Enter(to, [&](Store &store) {
		CHECK(store.InstanceNameOf(rebuilt) == Name("Model"));
		CHECK(ChildNamed(store, rebuilt, "Child") != NULL_ENTITY);
		CHECK(store.FindFirstRoot("Existing") != NULL_ENTITY);

		Vector3 size;
		REQUIRE(store.GetProperty(rebuilt, Name("Size"), &size, sizeof(size)));
		CHECK(size.Y == 8.0f);

		// **The destination's own scripts survive the merge.** `ReadSources`
		// replaces the resource outright, which is right for an empty world
		// and would have deleted this one.
		const auto *cache = store.Resource<engine::script::SourceCache>();
		REQUIRE(cache != nullptr);

		const std::string *local = cache->Find(Name("scripts/local.luau"));
		REQUIRE(local != nullptr);
		CHECK(*local == "print('local')");

		const std::string *moved = cache->Find(Name("scripts/behaviour.luau"));
		REQUIRE(moved != nullptr);
		CHECK(*moved == "print('moved')");

		// And the program that was not referenced stayed behind. A miss is a
		// null pointer here rather than an empty string, deliberately.
		CHECK(cache->Find(Name("scripts/stays.luau")) == nullptr);
	});
}

TEST_CASE("a viewer's own instances are not written into the file", "[game][roundtrip]") {
	// A temporary viewer is not part of the saved world camera.
	RegisterEverything();

	Universe universe;
	const WorldId world = AddWorld(universe, "Start");

	universe.Enter(world, [](Store &store) {
		const Entity workspace = engine::scene::InstallServices(store);

		// Content: stays.
		store.SetParent(store.CreateInstance(engine::scene::PartClass(), "Floor"), workspace);

		// The viewer's: goes.
		const Entity camera = store.CreateInstance(engine::scene::CameraClass(), "Viewer");
		store.SetParent(camera, workspace);
		store.Set(camera, engine::scene::TransientComponent{});

		// **A child of a transient instance is transient too**, without needing
		// its own mark: it belongs to the thing that owns it, and half a subtree
		// in the file would be a parent that does not exist.
		const Entity rig = store.CreateInstance(engine::scene::PartClass(), "CameraRig");
		store.SetParent(rig, camera);
	});

	std::string error;
	const std::string document = engine::game::WriteWorldDocument(universe, world, error);
	REQUIRE_FALSE(document.empty());

	CHECK(document.find("Floor") != std::string::npos);
	CHECK(document.find("name=\"Viewer\"") == std::string::npos);
	CHECK(document.find("CameraRig") == std::string::npos);

	// And it reads back without them, rather than with a hole where they were.
	const WorldId copy = engine::game::ReadWorldDocument(universe, document, Name("Copy"), error);
	REQUIRE(copy.IsValid());

	universe.Enter(copy, [](Store &store) {
		const Entity workspace = store.FindFirstRoot("Workspace");
		REQUIRE(workspace != NULL_ENTITY);
		CHECK(ChildNamed(store, workspace, "Floor") != NULL_ENTITY);
		CHECK(ChildNamed(store, workspace, "Camera") != NULL_ENTITY);
		CHECK(ChildNamed(store, workspace, "Viewer") == NULL_ENTITY);
	});
}

TEST_CASE("legacy viewer camera modes do not prevent loading", "[game][roundtrip][camera]") {
	RegisterEverything();
	Universe universe;
	std::string error;
	const WorldId world = engine::game::ReadWorldDocument(
		universe,
		R"(<World format="3" name="LegacyCamera"><Item class="Workspace" name="Workspace" id="1"><Item class="WorldCamera" name="Camera" id="2"><Property name="CameraType" type="enum">Scriptable</Property></Item></Item></World>)",
		Name("LegacyCamera"),
		error
	);
	INFO(error);
	REQUIRE(world.IsValid());
	universe.Enter(world, [](Store &store) {
		engine::scene::InstallServices(store);
		CHECK(engine::scene::WorldCameraOf(store) != NULL_ENTITY);
	});
}

TEST_CASE(
	"legacy Workspace terrain properties import onto Workspace.Terrain unless one is authored",
	"[game][roundtrip][terrain]"
) {
	// Legacy Workspace terrain properties import onto Workspace.Terrain.
	{
		RegisterEverything();
		Universe universe;
		const std::string legacy = R"(<World format="3" name="LegacyTerrain">
		<Item class="Workspace" name="Workspace" id="1">
			<Property name="TerrainEnabled" type="bool">true</Property>
			<Property name="TerrainGenerator" type="string">terrain_test.Legacy</Property>
			<Property name="TerrainSeed" type="int64">-7</Property>
			<Property name="TerrainChunkSize" type="float">48</Property>
			<Property name="TerrainViewDistance" type="float">900</Property>
		</Item>
	</World>)";
		std::string error;
		const WorldId world = engine::game::ReadWorldDocument(universe, legacy, Name("LegacyTerrain"), error);
		REQUIRE(world.IsValid());

		universe.Enter(world, [](Store &store) {
			const Entity workspace = engine::scene::WorkspaceOf(store);
			REQUIRE(workspace != NULL_ENTITY);
			engine::scene::InstallServices(store);
			Entity terrain = NULL_ENTITY;
			REQUIRE(store.GetProperty(workspace, Name("Terrain"), &terrain, sizeof(terrain)));
			REQUIRE(terrain != NULL_ENTITY);
			const auto *recipe = store.Get<engine::scene::Terrain>(terrain);
			REQUIRE(recipe != nullptr);
			CHECK(recipe->Enabled);
			CHECK(recipe->Generator == Name("terrain_test.Legacy"));
			CHECK(recipe->Seed == static_cast<uint64_t>(-7));
			CHECK(recipe->ChunkExtent == 48.0f);
			CHECK(recipe->ViewDistance == 900.0f);
			CHECK_FALSE(store.HasResource<engine::scene::Terrain>());
		});
	}

	// Explicit Workspace.Terrain wins over legacy Workspace terrain properties.
	{
		RegisterEverything();
		Universe universe;
		const std::string mixed = R"(<World format="3" name="MixedTerrain">
		<Item class="Workspace" name="Workspace" id="1">
			<Property name="TerrainEnabled" type="bool">true</Property>
			<Item class="Terrain" name="Terrain" id="2">
				<Property name="Enabled" type="bool">false</Property>
			</Item>
		</Item>
	</World>)";
		std::string error;
		const WorldId world = engine::game::ReadWorldDocument(universe, mixed, Name("MixedTerrain"), error);
		REQUIRE(world.IsValid());

		universe.Enter(world, [](Store &store) {
			const Entity workspace = engine::scene::WorkspaceOf(store);
			engine::scene::InstallServices(store);
			Entity terrain = NULL_ENTITY;
			REQUIRE(store.GetProperty(workspace, Name("Terrain"), &terrain, sizeof(terrain)));
			REQUIRE(terrain != NULL_ENTITY);
			CHECK_FALSE(store.Get<engine::scene::Terrain>(terrain)->Enabled);
			CHECK_FALSE(store.HasResource<engine::scene::Terrain>());
		});
	}
}

TEST_CASE("a format 1 file keeps its own settings", "[game][roundtrip]") {
	// **The compatibility that makes the move safe.** A file written before
	// the settings became an element has them on `<World>`, and a reader that
	// only looked in the child would load somebody's 30Hz scene at 60 without
	// saying anything. Read from the child when it is there and from the
	// element when it is not - no branch on the version number, because the
	// shape is what is being read.
	RegisterEverything();

	const auto path = ScratchFile("engine-game-format1.agame");
	{
		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		file << R"(<?xml version="1.0" encoding="UTF-8"?>
			<Game format="1" name="Old">
				<World name="Legacy" tickRate="15" idleTickRate="5" faultLimit="9">
					<Item class="Part" name="Survivor" />
				</World>
			</Game>)";
	}

	Universe loaded;
	GameInfo info;
	std::string error;
	REQUIRE(LoadGame(loaded, path, info, error));
	CHECK(error.empty());

	const WorldId world = loaded.Find(Name("Legacy"));
	REQUIRE(world.IsValid());

	const WorldSettings settings = loaded.SettingsOf(world);
	CHECK(settings.TickRate == 15.0);
	CHECK(settings.IdleTickRate == 5.0);
	CHECK(settings.FaultLimit == 9);

	// A file written before the two rates existed says nothing about them, and
	// zero is "follow the tick rate" and "publish every tick" - which is what
	// such a file meant.
	CHECK(settings.PhysicsTickRate == 0.0);
	CHECK(settings.ReplicationTickRate == 0.0);

	loaded.Enter(world, [](Store &store) { CHECK(store.FindFirstRoot("Survivor") != NULL_ENTITY); });

	std::filesystem::remove(path);
}

TEST_CASE("property values survive exactly", "[game][roundtrip]") {
	RegisterEverything();

	// Values chosen to have no short decimal form, because that is the case a
	// fixed-precision writer gets wrong: `%f` would write 0.1 + 0.2 as
	// "0.300000" and read back a different float, so loading and re-saving a
	// scene would move everything slightly and nobody would see it for months.
	const Vector3 size{4.4400001f, 1.0f, 2.7300003f};
	const Vector3 position{-13.370001f, 42.5f, 0.10000001f};
	const Color3 tint{0.30000001f, 0.60000002f, 0.90000004f};

	Universe source;
	const WorldId world = AddWorld(source, "Start");

	source.Enter(world, [&](Store &store) {
		const Entity part = store.CreateInstance(engine::scene::PartClass(), "Precise");
		REQUIRE(store.SetProperty(part, Name("Size"), &size, sizeof(size)));
		REQUIRE(store.SetProperty(part, Name("Position"), &position, sizeof(position)));
		REQUIRE(store.SetProperty(part, Name("Color"), &tint, sizeof(tint)));

		const bool anchored = true;
		REQUIRE(store.SetProperty(part, Name("Anchored"), &anchored, sizeof(anchored)));
	});

	const auto path = ScratchFile("engine-game-precise.agame");
	std::string error;
	REQUIRE(SaveGame(source, Name("Precise"), path, error));

	Universe loaded;
	GameInfo info;
	REQUIRE(LoadGame(loaded, path, info, error));

	loaded.Enter(loaded.Find(Name("Start")), [&](Store &store) {
		const Entity part = store.FindFirstRoot("Precise");
		REQUIRE(part != NULL_ENTITY);

		Vector3 readSize;
		REQUIRE(store.GetProperty(part, Name("Size"), &readSize, sizeof(readSize)));
		CHECK(readSize.X == size.X);
		CHECK(readSize.Y == size.Y);
		CHECK(readSize.Z == size.Z);

		Vector3 readPosition;
		REQUIRE(store.GetProperty(part, Name("Position"), &readPosition, sizeof(readPosition)));
		CHECK(readPosition.X == position.X);
		CHECK(readPosition.Y == position.Y);
		CHECK(readPosition.Z == position.Z);

		Color3 readTint;
		REQUIRE(store.GetProperty(part, Name("Color"), &readTint, sizeof(readTint)));
		CHECK(readTint.R == tint.R);
		CHECK(readTint.G == tint.G);
		CHECK(readTint.B == tint.B);

		bool anchored = false;
		REQUIRE(store.GetProperty(part, Name("Anchored"), &anchored, sizeof(anchored)));
		CHECK(anchored);
	});

	std::filesystem::remove(path);
}

TEST_CASE("a lake keeps the waves it was given and else has the default", "[game][roundtrip][water]") {
	RegisterEverything();
	Universe source;
	source.Enter(AddWorld(source, "Start"), [&](Store &store) {
		store.CreateInstance(engine::scene::WaterBodyClass(), "Plain");
		const Entity few = store.CreateInstance(engine::scene::WaterBodyClass(), "Few");
		const int32_t count = 8;
		REQUIRE(store.SetProperty(few, Name("WaveCount"), &count, sizeof(count)));
	});
	const auto path = ScratchFile("engine-game-water.agame");
	std::string error;
	REQUIRE(SaveGame(source, Name("Water"), path, error));
	Universe loaded;
	GameInfo info;
	REQUIRE(LoadGame(loaded, path, info, error));
	loaded.Enter(loaded.Find(Name("Start")), [&](Store &store) {
		const auto count = [&](const char *name) {
			return store.Get<engine::scene::WaterWaves>(store.FindFirstRoot(name))->Count;
		};
		CHECK(count("Few") == 8);
		CHECK(count("Plain") == engine::scene::WaterWaves{}.Count);
	});
	std::filesystem::remove(path);
}

TEST_CASE("container LOD policy survives a save even at its defaults", "[game][roundtrip][lod]") {
	RegisterEverything();
	Universe source;
	const WorldId world = AddWorld(source, "Start");
	source.Enter(world, [&](Store &store) {
		const Entity model = store.CreateInstance(engine::ecs::Classes::Find(Name("Model")), "Grove");
		const Entity folder = store.CreateInstance(engine::ecs::Classes::Find(Name("Folder")), "Rocks");
		const Entity part = store.CreateInstance(engine::ecs::Classes::Find(Name("MeshPart")), "Rock");
		REQUIRE(store.SetParent(part, folder));
		const bool enabled = true;
		REQUIRE(store.SetProperty(model, Name("AutoLodEnabled"), &enabled, sizeof(enabled)));
		const float distance = 250.0f;
		REQUIRE(store.SetProperty(folder, Name("LODHideDistance"), &distance, sizeof(distance)));
		REQUIRE(store.SetProperty(model, Name("AutoLodImpostorDistance"), &distance, sizeof(distance)));
		const float ratio = 0.3f;
		REQUIRE(store.SetProperty(part, Name("AutoLod1Ratio"), &ratio, sizeof(ratio)));
	});

	const auto path = ScratchFile("engine-game-lod.agame");
	std::string error;
	REQUIRE(SaveGame(source, Name("Lod"), path, error));
	Universe loaded;
	GameInfo info;
	REQUIRE(LoadGame(loaded, path, info, error));
	loaded.Enter(loaded.Find(Name("Start")), [&](Store &store) {
		const Entity model = store.FindFirstRoot("Grove");
		const Entity folder = store.FindFirstRoot("Rocks");
		REQUIRE(model != NULL_ENTITY);
		REQUIRE(folder != NULL_ENTITY);
		CHECK(store.Get<engine::scene::LODAuto>(model) != nullptr);
		const auto *hider = store.Get<engine::scene::LODHider>(folder);
		REQUIRE(hider != nullptr);
		CHECK(hider->Distance == 250.0f);
		const auto *impostor = store.Get<engine::scene::LODImpostor>(model);
		REQUIRE(impostor != nullptr);
		CHECK(impostor->Distance == 250.0f);
		const Entity part = store.FindFirstChild(folder, "Rock");
		REQUIRE(part != NULL_ENTITY);
		const auto *policy = store.Get<engine::scene::LODAuto>(part);
		REQUIRE(policy != nullptr);
		CHECK(policy->Ratios[0] == 0.3f);
	});
	std::filesystem::remove(path);
}

TEST_CASE("a script's text is in the file, not a path to it", "[game][roundtrip]") {
	RegisterEverything();

	// The whole reason `script::SourceCache` exists. A game file that carried
	// paths would be a game file that does not contain the game - send it to
	// somebody and they get a universe of empty scripts.
	const std::string program = "print('hello') -- <&> and a ]]> for good measure";

	Universe source;
	const WorldId world = AddWorld(source, "Start");

	source.Enter(world, [&](Store &store) {
		engine::script::MakeScript(store, "Scripts/Main.luau", "Main");

		engine::script::SourceCache cache;
		cache.Set(Name("Scripts/Main.luau"), program);
		store.SetResource(cache);
	});

	const auto path = ScratchFile("engine-game-scripts.agame");
	std::string error;
	REQUIRE(SaveGame(source, Name("Scripted"), path, error));

	Universe loaded;
	GameInfo info;
	REQUIRE(LoadGame(loaded, path, info, error));

	loaded.Enter(loaded.Find(Name("Start")), [&](Store &store) {
		const auto *cache = store.Resource<engine::script::SourceCache>();
		REQUIRE(cache != nullptr);

		const std::string *text = cache->Find(Name("Scripts/Main.luau"));
		REQUIRE(text != nullptr);
		CHECK(*text == program);

		// And the instance that names it, because the text without the script
		// is a table nothing reads.
		const Entity script = store.FindFirstRoot("Main");
		REQUIRE(script != NULL_ENTITY);

		// The active container's path - a `.luau` file lands in the Luau one and
		// the selector follows it, which `script::SetSourcePath` decides once.
		CHECK(engine::script::ActiveSourceOf(store, script) == Name("Scripts/Main.luau"));
		CHECK(engine::script::ActiveLanguageOf(store, script) == engine::script::Language::Luau);
	});

	std::filesystem::remove(path);
}

TEST_CASE(
	"game files preserve both script languages and an implicit selector", "[game][roundtrip][scripts]"
) {
	RegisterEverything();
	Universe source;
	const WorldId world = AddWorld(source, "Start");
	source.Enter(world, [&](Store &store) {
		const Entity dual = engine::script::MakeScript(store, "Scripts/active.js", "Dual");
		store.Set(dual, engine::script::LuaSourceContainer{.Path = Name("Scripts/inactive.luau")});
		const Entity implicit = engine::script::MakeScript(store, "Scripts/placeholder.luau", "Implicit");
		store.Set(implicit, engine::script::LuaSourceContainer{.Path = Name("Scripts/implicit.js")});
		store.Remove<engine::script::CodeSourceContainerSelector>(implicit);
		engine::script::SourceCache cache;
		cache.Set(Name("Scripts/active.js"), "active javascript");
		cache.Set(Name("Scripts/inactive.luau"), "inactive luau");
		cache.Set(Name("Scripts/implicit.js"), "implicit luau");
		store.SetResource(cache);
	});

	const auto path = ScratchFile("engine-game-script-languages.agame");
	std::string error;
	REQUIRE(SaveGame(source, Name("Languages"), path, error));
	Universe loaded;
	GameInfo info;
	REQUIRE(LoadGame(loaded, path, info, error));
	loaded.Enter(loaded.Find(Name("Start")), [&](Store &store) {
		const Entity dual = store.FindFirstRoot("Dual");
		const Entity implicit = store.FindFirstRoot("Implicit");
		REQUIRE(dual != NULL_ENTITY);
		REQUIRE(implicit != NULL_ENTITY);
		const auto *lua = store.Get<engine::script::LuaSourceContainer>(dual);
		const auto *javascript = store.Get<engine::script::JavaScriptSourceContainer>(dual);
		REQUIRE(lua != nullptr);
		REQUIRE(javascript != nullptr);
		CHECK(lua->Path == Name("Scripts/inactive.luau"));
		CHECK(javascript->Path == Name("Scripts/active.js"));
		CHECK(engine::script::ActiveLanguageOf(store, dual) == engine::script::Language::JavaScript);
		CHECK(engine::script::ActiveLanguageOf(store, implicit) == engine::script::Language::Luau);
		CHECK(engine::script::ActiveSourceOf(store, implicit) == Name("Scripts/implicit.js"));
		CHECK(store.Get<engine::script::JavaScriptSourceContainer>(implicit) == nullptr);
	});
	std::filesystem::remove(path);
}

TEST_CASE(
	"instance documents preserve script language while reading legacy source", "[game][roundtrip][scripts]"
) {
	RegisterEverything();
	Store source("script-source");
	const Entity script = engine::script::MakeScript(source, "Scripts/original.luau", "Implicit");
	source.Set(script, engine::script::LuaSourceContainer{.Path = Name("Scripts/implicit.js")});
	source.Remove<engine::script::CodeSourceContainerSelector>(script);
	const std::string document = engine::game::WriteInstanceDocument(source, script);
	CHECK(document.find("name=\"Source\"") == std::string::npos);
	Store restored("script-restored");
	std::string error;
	const Entity copy = engine::game::ReadInstanceDocument(restored, document, NULL_ENTITY, error);
	INFO(error);
	REQUIRE(copy != NULL_ENTITY);
	CHECK(engine::script::ActiveLanguageOf(restored, copy) == engine::script::Language::Luau);
	CHECK(engine::script::ActiveSourceOf(restored, copy) == Name("Scripts/implicit.js"));
	CHECK(restored.Get<engine::script::JavaScriptSourceContainer>(copy) == nullptr);

	const Entity legacy = engine::game::ReadInstanceDocument(
		restored,
		R"(<Instance format="3"><Item class="Script" name="Legacy" id="1"><Property name="Source">Scripts/legacy.js</Property></Item></Instance>)",
		NULL_ENTITY,
		error
	);
	INFO(error);
	REQUIRE(legacy != NULL_ENTITY);
	CHECK(engine::script::ActiveLanguageOf(restored, legacy) == engine::script::Language::JavaScript);
	CHECK(engine::script::ActiveSourceOf(restored, legacy) == Name("Scripts/legacy.js"));
	const Entity mixed = engine::game::ReadInstanceDocument(
		restored,
		R"(<Instance format="3"><Item class="Script" name="Mixed" id="1"><Property name="LuaSource">Scripts/implicit.js</Property><Property name="Source">Scripts/implicit.js</Property></Item></Instance>)",
		NULL_ENTITY,
		error
	);
	INFO(error);
	REQUIRE(mixed != NULL_ENTITY);
	CHECK(engine::script::ActiveLanguageOf(restored, mixed) == engine::script::Language::Luau);
	CHECK(engine::script::ActiveSourceOf(restored, mixed) == Name("Scripts/implicit.js"));
	CHECK(restored.Get<engine::script::JavaScriptSourceContainer>(mixed) == nullptr);
	const Entity legacyJavaScript = engine::game::ReadInstanceDocument(
		restored,
		R"(<Instance format="3"><Item class="Script" id="1"><Property name="JavaScriptSource">Scripts/active.js</Property><Property name="Source">Scripts/active.js</Property></Item></Instance>)",
		NULL_ENTITY,
		error
	);
	INFO(error);
	REQUIRE(legacyJavaScript != NULL_ENTITY);
	CHECK(
		engine::script::ActiveLanguageOf(restored, legacyJavaScript) == engine::script::Language::JavaScript
	);
	CHECK(engine::script::ActiveSourceOf(restored, legacyJavaScript) == Name("Scripts/active.js"));
	const Entity ambiguous = engine::game::ReadInstanceDocument(
		restored,
		R"(<Instance format="3"><Item class="Script" id="1"><Property name="LuaSource">Scripts/shared.js</Property><Property name="JavaScriptSource">Scripts/shared.js</Property><Property name="Source">Scripts/shared.js</Property></Item></Instance>)",
		NULL_ENTITY,
		error
	);
	INFO(error);
	REQUIRE(ambiguous != NULL_ENTITY);
	CHECK(engine::script::ActiveLanguageOf(restored, ambiguous) == engine::script::Language::Luau);
	const Entity explicitJavaScript = engine::game::ReadInstanceDocument(
		restored,
		R"(<Instance format="3"><Item class="Script" id="1"><Property name="LuaSource">Scripts/shared.js</Property><Property name="Source">Scripts/shared.js</Property><Property name="Language">JavaScript</Property></Item></Instance>)",
		NULL_ENTITY,
		error
	);
	INFO(error);
	REQUIRE(explicitJavaScript != NULL_ENTITY);
	CHECK(
		engine::script::ActiveLanguageOf(restored, explicitJavaScript) == engine::script::Language::JavaScript
	);
	CHECK(engine::script::ActiveSourceOf(restored, explicitJavaScript) == Name("Scripts/shared.js"));
	for (const std::string_view explicitLanguage : {
			 R"(<Instance format="3"><Item class="Script" id="1"><Property name="Language">Luau</Property><Property name="Source">Scripts/active.js</Property><Property name="LuaSource">Scripts/other.luau</Property></Item></Instance>)",
			 R"(<Instance format="3"><Item class="Script" id="1"><Property name="Source">Scripts/active.js</Property><Property name="LuaSource">Scripts/other.luau</Property><Property name="Language">Luau</Property></Item></Instance>)"
		 }) {
		const Entity selected =
			engine::game::ReadInstanceDocument(restored, explicitLanguage, NULL_ENTITY, error);
		INFO(error);
		REQUIRE(selected != NULL_ENTITY);
		CHECK(engine::script::ActiveLanguageOf(restored, selected) == engine::script::Language::Luau);
		CHECK(engine::script::ActiveSourceOf(restored, selected) == Name("Scripts/other.luau"));
	}
	for (const std::string_view legacyMixed : {
			 R"(<Instance format="3"><Item class="Script" id="1"><Property name="LuaSource">Scripts/old.luau</Property><Property name="Source">Scripts/active.js</Property></Item></Instance>)",
			 R"(<Instance format="3"><Item class="Script" id="1"><Property name="Source">Scripts/active.js</Property><Property name="LuaSource">Scripts/old.luau</Property></Item></Instance>)"
		 }) {
		const Entity distinct = engine::game::ReadInstanceDocument(restored, legacyMixed, NULL_ENTITY, error);
		INFO(error);
		REQUIRE(distinct != NULL_ENTITY);
		CHECK(engine::script::ActiveLanguageOf(restored, distinct) == engine::script::Language::JavaScript);
		CHECK(engine::script::ActiveSourceOf(restored, distinct) == Name("Scripts/active.js"));
		const auto *lua = restored.Get<engine::script::LuaSourceContainer>(distinct);
		REQUIRE(lua != nullptr);
		CHECK(lua->Path == Name("Scripts/old.luau"));
	}

	const Entity dual = engine::script::MakeScript(source, "Scripts/active.js", "Dual");
	source.Set(dual, engine::script::LuaSourceContainer{.Path = Name("Scripts/inactive.luau")});
	engine::script::SourceCache cache;
	cache.Set(Name("Scripts/active.js"), "active javascript");
	cache.Set(Name("Scripts/inactive.luau"), "inactive luau");
	source.SetResource(cache);
	const std::string dualDocument = engine::game::WriteInstanceDocument(source, dual);
	const Entity dualCopy = engine::game::ReadInstanceDocument(restored, dualDocument, NULL_ENTITY, error);
	INFO(error);
	REQUIRE(dualCopy != NULL_ENTITY);
	const auto *restoredCache = restored.Resource<engine::script::SourceCache>();
	REQUIRE(restoredCache != nullptr);
	const std::string *activeText = restoredCache->Find(Name("Scripts/active.js"));
	const std::string *inactiveText = restoredCache->Find(Name("Scripts/inactive.luau"));
	REQUIRE(activeText != nullptr);
	REQUIRE(inactiveText != nullptr);
	CHECK(*activeText == "active javascript");
	CHECK(*inactiveText == "inactive luau");
}

TEST_CASE(
	"legacy script aliases retain document validation and source containers", "[game][roundtrip][scripts]"
) {
	RegisterEverything();
	Store restored("legacy-script");
	std::string error;

	SECTION("a superseded alias with an invalid type is rejected") {
		const Entity copy = engine::game::ReadInstanceDocument(
			restored,
			R"(<Instance format="3"><Item class="Script" id="1"><Property name="Source" type="float">Scripts/shared.js</Property><Property name="LuaSource" type="string">Scripts/shared.js</Property></Item></Instance>)",
			NULL_ENTITY,
			error
		);
		CHECK(copy == NULL_ENTITY);
		CHECK(error.find("Source") != std::string::npos);
	}

	SECTION("a canonical JavaScript source does not create a Luau source") {
		const Entity copy = engine::game::ReadInstanceDocument(
			restored,
			R"(<Instance format="3"><Item class="Script" id="1"><Property name="JavaScriptSource">Scripts/active.luau</Property><Property name="Source">Scripts/active.luau</Property><Property name="Language">JavaScript</Property></Item></Instance>)",
			NULL_ENTITY,
			error
		);
		INFO(error);
		REQUIRE(copy != NULL_ENTITY);
		CHECK(engine::script::ActiveLanguageOf(restored, copy) == engine::script::Language::JavaScript);
		CHECK(engine::script::ActiveSourceOf(restored, copy) == Name("Scripts/active.luau"));
		const auto *lua = restored.Get<engine::script::LuaSourceContainer>(copy);
		CHECK((lua == nullptr || !lua->Path.IsValid()));
	}
}

TEST_CASE("a reference pointing forward in the tree resolves", "[game][roundtrip]") {
	RegisterEverything();

	// **The case a one-pass loader silently drops.** A camera naming a part
	// declared after it is ordinary content, and resolving references as they
	// are read would leave every forward one at its default - which looks like
	// the property was never set rather than like a loader bug.
	Universe source;
	const WorldId world = AddWorld(source, "Start");

	source.Enter(world, [&](Store &store) {
		const Entity holder = store.CreateInstance(engine::scene::PartClass(), "Holder");
		const Entity target = store.CreateInstance(engine::scene::PartClass(), "Target");

		// Parented under the holder, so the target is written *after* the
		// property that names it.
		store.SetParent(target, holder);
	});

	const std::string document = WriteGame(source, Name("Referencing"));

	XmlDocument parsed;
	REQUIRE(ParseXml(document, parsed) == XmlStatus::Ok);

	// The structural half is what this format guarantees today: a parent is the
	// nesting and never a property. Asserted here so that a future change which
	// starts writing `Parent` as a value fails loudly - two answers to one
	// question is the drift rule 2 is about.
	CHECK(document.find("name=\"Parent\"") == std::string::npos);
	CHECK(document.find("name=\"Target\"") != std::string::npos);
}

TEST_CASE("defaults are not written and are restored anyway", "[game][roundtrip]") {
	RegisterEverything();

	Universe source;
	const WorldId world = AddWorld(source, "Start");

	source.Enter(world, [](Store &store) { store.CreateInstance(engine::scene::PartClass(), "Untouched"); });

	const std::string document = WriteGame(source, Name("Sparse"));

	// A part nobody edited writes no property elements at all. This is what
	// makes a scene of a thousand parts a file somebody can read a diff of.
	CHECK(document.find("<Property") == std::string::npos);
	CHECK(document.find("name=\"Untouched\"") != std::string::npos);

	const auto path = ScratchFile("engine-game-sparse.agame");
	std::string error;
	REQUIRE(SaveGame(source, Name("Sparse"), path, error));

	Universe loaded;
	GameInfo info;
	REQUIRE(LoadGame(loaded, path, info, error));

	loaded.Enter(loaded.Find(Name("Start")), [](Store &store) {
		const Entity part = store.FindFirstRoot("Untouched");
		REQUIRE(part != NULL_ENTITY);

		// The class default, arrived at by not being written rather than by
		// being written and read.
		Vector3 size;
		REQUIRE(store.GetProperty(part, Name("Size"), &size, sizeof(size)));
		CHECK(size.X > 0.0f);
	});

	std::filesystem::remove(path);
}

TEST_CASE("a world exports and imports on its own", "[game][roundtrip]") {
	RegisterEverything();

	const Vector3 size{8.0f, 3.0f, 2.0f};
	const Vector3 position{12.0f, 4.0f, -7.0f};
	const Color3 tint{0.25f, 0.5f, 0.75f};
	const float transparency = 0.625f;
	Universe source;
	const WorldId world = AddWorld(source, "Start");
	source.Enter(world, [&](Store &store) {
		const Entity part = store.CreateInstance(engine::scene::PartClass(), "Exported");
		REQUIRE(store.SetProperty(part, Name("Size"), &size, sizeof(size)));
		REQUIRE(store.SetProperty(part, Name("Position"), &position, sizeof(position)));
		REQUIRE(store.SetProperty(part, Name("Color"), &tint, sizeof(tint)));
		REQUIRE(store.SetProperty(part, Name("Transparency"), &transparency, sizeof(transparency)));
	});

	const auto checkComponents = [&](Store &store) {
		const Entity part = store.FindFirstRoot("Exported");
		REQUIRE(part != NULL_ENTITY);
		const auto *bounds = store.Get<engine::scene::Bounds>(part);
		const auto *collider = store.Get<engine::scene::Collider>(part);
		const auto *visual = store.Get<engine::scene::Visual>(part);
		const auto *transform = store.Get<engine::scene::Transform>(part);
		REQUIRE(bounds != nullptr);
		REQUIRE(collider != nullptr);
		REQUIRE(visual != nullptr);
		REQUIRE(transform != nullptr);
		CHECK(bounds->HalfExtent == size * 0.5f);
		CHECK(collider->Extent == size * 0.5f);
		CHECK(visual->Tint == tint);
		CHECK(visual->Transparency == transparency);
		CHECK(transform->Frame.Position == position);
	};

	const auto path = ScratchFile("engine-game-world.aworld");
	std::string error;
	REQUIRE(engine::game::ExportWorld(source, world, path, error));

	// Imported back into the *same* universe under a new name, which is the
	// case `rename` exists for: importing a world twice is a real thing an
	// author does and two worlds cannot share a name.
	const WorldId copy = engine::game::ImportWorld(source, path, Name("StartCopy"), error);
	REQUIRE(copy.IsValid());
	CHECK(error.empty());

	source.Enter(copy, checkComponents);

	engine::game::PreparedWorldImport prepared;
	std::vector<engine::game::WorldImportPhase> phases;
	REQUIRE(
		engine::game::PrepareWorldImport(
			path, prepared, error, [&](engine::game::WorldImportPhase phase, float) {
				phases.push_back(phase);
			}
		)
	);
	CHECK(prepared.Settings.Name == Name("Start"));
	CHECK_FALSE(prepared.Snapshot.empty());
	CHECK(std::find(phases.begin(), phases.end(), engine::game::WorldImportPhase::Decode) != phases.end());
	CHECK(std::find(phases.begin(), phases.end(), engine::game::WorldImportPhase::Build) != phases.end());
	const WorldId preparedCopy =
		engine::game::CommitWorldImport(source, prepared, Name("StartPrepared"), error);
	REQUIRE(preparedCopy.IsValid());
	source.Enter(preparedCopy, checkComponents);

	// And refused without one, because the name is taken.
	const WorldId clash = engine::game::ImportWorld(source, path, Name{}, error);
	CHECK_FALSE(clash.IsValid());
	CHECK_FALSE(error.empty());

	std::filesystem::remove(path);
}

TEST_CASE("a standalone world imports Roblox face images", "[game][roundtrip]") {
	// The porting boundary is the document loader. `Texture` and `Decal` have
	// already registered rendering semantics in `effects`; this proves the
	// loader registers that tree itself rather than relying on a client to have
	// done so before importing a `.aworld` file.
	const auto path = ScratchFile("engine-game-face-images.aworld");
	{
		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		file << R"(<?xml version="1.0" encoding="UTF-8"?>
			<World format="3" name="Face images">
				<Item class="Part" name="Wall" id="1">
					<Item class="Texture" name="Tiles" id="2">
						<Property name="Color3" type="Color3">0.25, 0.5, 0.75</Property>
						<Property name="Texture" type="string">rbxassetid://tiles</Property>
						<Property name="Transparency" type="float">0.25</Property>
						<Property name="StudsPerTileU" type="float">4</Property>
						<Property name="StudsPerTileV" type="float">6</Property>
						<Property name="OffsetStudsU" type="float">1.5</Property>
						<Property name="OffsetStudsV" type="float">-2</Property>
						<Property name="Face" type="enum">Top</Property>
					</Item>
					<Item class="Decal" name="Sign" id="3">
						<Property name="Color3" type="Color3">1, 0.5, 0.25</Property>
						<Property name="Texture" type="string">rbxassetid://sign</Property>
						<Property name="Transparency" type="float">0.5</Property>
						<Property name="ZIndex" type="int">3</Property>
						<Property name="Face" type="enum">Front</Property>
					</Item>
				</Item>
			</World>)";
	}

	Universe universe;
	std::string error;
	const WorldId imported = engine::game::ImportWorld(universe, path, Name{}, error);
	REQUIRE(imported.IsValid());
	CHECK(error.empty());

	universe.Enter(imported, [](Store &store) {
		const Entity wall = store.FindFirstRoot("Wall");
		REQUIRE(wall != NULL_ENTITY);

		const Entity tiles = ChildNamed(store, wall, "Tiles");
		REQUIRE(tiles != NULL_ENTITY);
		CHECK(store.IsA(tiles, engine::ecs::Classes::Find(Name("Texture"))));
		CHECK((PropertyOf<Color3>(store, tiles, "Color3") == Color3{0.25f, 0.5f, 0.75f}));
		CHECK(PropertyOf<Name>(store, tiles, "Texture") == Name("rbxassetid://tiles"));
		CHECK(PropertyOf<float>(store, tiles, "Transparency") == 0.25f);
		CHECK(PropertyOf<float>(store, tiles, "StudsPerTileU") == 4.0f);
		CHECK(PropertyOf<float>(store, tiles, "StudsPerTileV") == 6.0f);
		CHECK(PropertyOf<float>(store, tiles, "OffsetStudsU") == 1.5f);
		CHECK(PropertyOf<float>(store, tiles, "OffsetStudsV") == -2.0f);
		CHECK(PropertyOf<Name>(store, tiles, "Face") == Name("Top"));

		const Entity sign = ChildNamed(store, wall, "Sign");
		REQUIRE(sign != NULL_ENTITY);
		CHECK(store.IsA(sign, engine::ecs::Classes::Find(Name("Decal"))));
		CHECK((PropertyOf<Color3>(store, sign, "Color3") == Color3{1.0f, 0.5f, 0.25f}));
		CHECK(PropertyOf<Name>(store, sign, "Texture") == Name("rbxassetid://sign"));
		CHECK(PropertyOf<float>(store, sign, "Transparency") == 0.5f);
		CHECK(PropertyOf<int32_t>(store, sign, "ZIndex") == 3);
		CHECK(PropertyOf<Name>(store, sign, "Face") == Name("Front"));
	});

	std::filesystem::remove(path);
}

TEST_CASE("a game document is refused as a world and the reverse", "[game][roundtrip]") {
	RegisterEverything();

	Universe source;
	AddWorld(source, "Start");

	const auto gamePath = ScratchFile("engine-game-confusion.agame");
	std::string error;
	REQUIRE(SaveGame(source, Name("Confusion"), gamePath, error));

	// Opening a game as a world would otherwise produce a world with nothing in
	// it - the root element is `<Game>`, its children are `<World>`, and a
	// world reader looking for `<Item>` finds none. Silently succeeding at that
	// is a lost afternoon.
	Universe other;
	CHECK_FALSE(engine::game::ImportWorld(other, gamePath, Name{}, error).IsValid());
	CHECK_FALSE(error.empty());

	const auto worldPath = ScratchFile("engine-game-confusion.aworld");
	REQUIRE(engine::game::ExportWorld(source, source.Find(Name("Start")), worldPath, error));

	GameInfo info;
	CHECK_FALSE(LoadGame(other, worldPath, info, error));
	CHECK_FALSE(error.empty());

	std::filesystem::remove(gamePath);
	std::filesystem::remove(worldPath);
}

TEST_CASE("a load that fails leaves the universe empty", "[game][roundtrip]") {
	RegisterEverything();

	// `ecs::Store::Load`'s rule, one layer up: a universe that is partly one
	// game and partly another looks like it works, right up until two scripts
	// named the same thing disagree about which world they are in.
	Universe universe;
	AddWorld(universe, "Existing");
	REQUIRE(universe.Count() == 1);

	const auto path = ScratchFile("engine-game-broken.agame");
	{
		std::ofstream file(path, std::ios::binary);
		file << R"(<?xml version="1.0"?>
			<Game format="1" name="Broken">
				<World name="Good"><Item class="Part" name="Fine" /></World>
				<World name="Bad"><Item class="NoSuchClassExists" /></World>
			</Game>)";
	}

	GameInfo info;
	std::string error;
	CHECK_FALSE(LoadGame(universe, path, info, error));
	CHECK_FALSE(error.empty());
	CHECK(universe.Count() == 0);

	std::filesystem::remove(path);
}

TEST_CASE("world document identities follow authored instances across a copy", "[game][roundtrip]") {
	RegisterEverything();
	Universe universe;
	const WorldId source = AddWorld(universe, "Identities");
	Entity first;
	Entity second;
	Entity transient;
	universe.Enter(source, [&](Store &store) {
		first = store.CreateInstance(engine::scene::PartClass(), "Repeated");
		second = store.CreateInstance(engine::scene::PartClass(), "Repeated");
		transient = store.CreateInstance(engine::scene::PartClass(), "Transient");
		store.Set(transient, engine::scene::TransientComponent{});
		REQUIRE(store.SetParent(second, first));
	});
	std::string error;
	std::vector<engine::game::InstanceDocumentIdentity> before;
	const std::string document = engine::game::WriteWorldDocument(universe, source, error, &before);
	REQUIRE_FALSE(document.empty());
	CHECK(document == engine::game::WriteWorldDocument(universe, source, error));
	CHECK(std::none_of(before.begin(), before.end(), [&](const auto &row) {
		return row.Instance == transient;
	}));
	const auto firstRow =
		std::find_if(before.begin(), before.end(), [&](const auto &row) { return row.Instance == first; });
	const auto secondRow =
		std::find_if(before.begin(), before.end(), [&](const auto &row) { return row.Instance == second; });
	REQUIRE(firstRow != before.end());
	REQUIRE(secondRow != before.end());
	std::vector<engine::game::InstanceDocumentIdentity> after;
	const WorldId copy =
		engine::game::ReadWorldDocument(universe, document, Name("Identities copy"), error, &after);
	REQUIRE(copy.IsValid());
	const auto restoredFirst = std::find_if(after.begin(), after.end(), [&](const auto &row) {
		return row.LocalId == firstRow->LocalId;
	});
	const auto restoredSecond = std::find_if(after.begin(), after.end(), [&](const auto &row) {
		return row.LocalId == secondRow->LocalId;
	});
	REQUIRE(restoredFirst != after.end());
	REQUIRE(restoredSecond != after.end());
	universe.Enter(copy, [&](Store &store) {
		CHECK(store.ParentOf(restoredSecond->Instance) == restoredFirst->Instance);
		CHECK(store.InstanceNameOf(restoredSecond->Instance) == Name("Repeated"));
	});
	CHECK_FALSE(
		engine::game::ReadWorldDocument(universe, document, Name("Identities"), error, &after).IsValid()
	);
	CHECK(after.empty());
}

TEST_CASE(
	"a world copies and renames in memory, keeping a renamed world's handle and place", "[game][roundtrip]"
) {
	// A world copies and renames without touching a disk.
	{
		// **What the studio's Duplicate and Rename are made of.** Both are a write
		// followed by a read, and going through a temporary file to do them would
		// make two ordinary editor actions depend on somewhere being writable.
		RegisterEverything();

		Universe universe;
		const WorldId original = AddWorld(universe, "Arena");
		AddPart(universe, original, "Pillar");

		std::string error;
		const std::string document = engine::game::WriteWorldDocument(universe, original, error);
		REQUIRE_FALSE(document.empty());
		CHECK(error.empty());

		// Duplicate: the same document, read back under a free name.
		const WorldId copy = engine::game::ReadWorldDocument(universe, document, Name("Arena 2"), error);
		REQUIRE(copy.IsValid());
		CHECK(universe.Count() == 2);

		universe.Enter(copy, [](Store &store) { CHECK(store.FindFirstRoot("Pillar") != NULL_ENTITY); });

		// The original is untouched. A copy that moved what it copied would be a
		// rename wearing a duplicate's name.
		universe.Enter(original, [](Store &store) { CHECK(store.FindFirstRoot("Pillar") != NULL_ENTITY); });

		// Reading it back under a name already in use is refused rather than
		// producing two worlds nothing can tell apart.
		CHECK_FALSE(engine::game::ReadWorldDocument(universe, document, Name("Arena"), error).IsValid());
		CHECK_FALSE(error.empty());
	}

	// A renamed world keeps its handle and its place.
	{
		// **The property that stops a rename reordering the save file.** The studio
		// renames by destroying the world and reading it straight back;
		// `Universe::Adopt` reuses the hole a destroyed world leaves, so the scene
		// keeps its `WorldId` and its position among the others. Checked here
		// because it is a fact about `world::Universe` that the editor depends on
		// and neither module states in code.
		RegisterEverything();

		Universe universe;
		AddWorld(universe, "First");
		const WorldId middle = AddWorld(universe, "Middle");
		AddWorld(universe, "Last");

		std::string error;
		const std::string document = engine::game::WriteWorldDocument(universe, middle, error);
		REQUIRE_FALSE(document.empty());

		universe.Destroy(middle);
		const WorldId renamed = engine::game::ReadWorldDocument(universe, document, Name("Centre"), error);

		REQUIRE(renamed.IsValid());
		CHECK(renamed == middle);

		const auto worlds = universe.Worlds();
		REQUIRE(worlds.size() == 3);
		CHECK(universe.NameOf(worlds[0]) == Name("First"));
		CHECK(universe.NameOf(worlds[1]) == Name("Centre"));
		CHECK(universe.NameOf(worlds[2]) == Name("Last"));
	}
}

TEST_CASE(
	"imported ordinary cameras stay local while surface cameras remain authored",
	"[game][roundtrip][camera-local]"
) {
	RegisterEverything();
	Store store("imported-local-camera");
	std::string error;
	const Entity rig = engine::game::ReadInstanceDocument(
		store,
		R"(<Instance format="3"><Item class="Model" name="Rig" id="1">
<Item class="Camera" name="Camera" id="2"><Item class="Part" name="LocalChild" id="3" /></Item>
<Item class="SurfaceCamera" name="Surface" id="4" />
</Item></Instance>)",
		NULL_ENTITY,
		error
	);
	INFO(error);
	REQUIRE(store.Alive(rig));
	const Entity camera = store.FindFirstChild(rig, "Camera");
	const Entity surface = store.FindFirstChild(rig, "Surface");
	REQUIRE(store.IsPredicted(camera));
	CHECK(store.Has<engine::ecs::ClientLocal>(camera));
	const Entity localChild = store.FindFirstChild(camera, "LocalChild");
	REQUIRE(store.IsPredicted(localChild));
	CHECK(store.Has<engine::ecs::ClientLocal>(localChild));
	const auto *placement = engine::script::ScriptableProperty(store, localChild, "CFrame");
	REQUIRE(placement != nullptr);
	const CFrame pose(Vector3{2.0f, 3.0f, 4.0f});
	REQUIRE(engine::script::WriteInstanceProperty(store, localChild, *placement, &pose, sizeof(pose), true));
	CFrame observed;
	REQUIRE(store.GetProperty(localChild, *placement, &observed, sizeof(observed)));
	CHECK(observed.Position == pose.Position);
	REQUIRE(store.Alive(surface));
	CHECK_FALSE(store.IsPredicted(surface));
	CHECK_FALSE(engine::ecs::IsClientLocalInstance(store, surface));

	const std::string authored = engine::game::WriteInstanceDocument(store, rig);
	CHECK(authored.find("class=\"Camera\"") == std::string::npos);
	CHECK(authored.find("LocalChild") == std::string::npos);
	CHECK(authored.find("class=\"SurfaceCamera\"") != std::string::npos);

	Store restored("restored-surface-camera");
	const Entity reopened = engine::game::ReadInstanceDocument(restored, authored, NULL_ENTITY, error);
	INFO(error);
	REQUIRE(restored.Alive(reopened));
	CHECK(restored.FindFirstChild(reopened, "Camera") == NULL_ENTITY);
	const Entity retained = restored.FindFirstChild(reopened, "Surface");
	REQUIRE(restored.Alive(retained));
	CHECK(restored.ClassOf(retained) == engine::ecs::Classes::Find(Name("SurfaceCamera")));
}

TEST_CASE(
	"surface camera follow selection survives documents and internal clone remapping",
	"[game][roundtrip][camera-subject]"
) {
	const bool humanoidTarget = GENERATE(false, true);
	RegisterEverything();
	Universe universe;
	const WorldId world = AddWorld(universe, "CameraSelection");
	universe.Enter(world, [humanoidTarget](Store &store) {
		const Entity workspace = engine::scene::InstallServices(store);
		const Entity group = store.CreateInstance(engine::scene::ModelClass(), "Rig");
		store.SetParent(group, workspace);
		const Entity root = store.CreateInstance(engine::scene::PartClass(), "Root");
		store.SetParent(root, group);
		const Entity subject =
			humanoidTarget ? store.CreateInstance(engine::scene::HumanoidClass(), "Subject") : root;
		if (humanoidTarget) {
			store.SetParent(subject, group);
			REQUIRE(store.SetProperty(subject, Name("RootPart"), &root, sizeof(root)));
		}
		for (const bool automatic : {false, true}) {
			for (const bool selected : {false, true}) {
				const std::string name =
					std::string(automatic ? "Automatic" : "Explicit") + (selected ? "Target" : "Nil");
				const Entity camera =
					store.CreateInstance(engine::ecs::Classes::Find(Name("SurfaceCamera")), name);
				store.SetParent(camera, group);
				const Entity target = selected ? subject : NULL_ENTITY;
				REQUIRE(store.SetProperty(camera, Name("CameraSubject"), &target, sizeof(target)));
				REQUIRE(
					store.SetProperty(camera, Name("CameraSubjectAutomatic"), &automatic, sizeof(automatic))
				);
			}
		}
		std::string restoreError;
		const Entity documentCopy = engine::game::ReadInstanceDocument(
			store, engine::game::WriteInstanceDocument(store, group), workspace, restoreError
		);
		REQUIRE(documentCopy != NULL_ENTITY);
		for (const Entity clone : {store.CloneInstance(group), documentCopy}) {
			REQUIRE(clone != NULL_ENTITY);
			const Entity clonedRoot = ChildNamed(store, clone, "Root");
			const Entity clonedSubject = humanoidTarget ? ChildNamed(store, clone, "Subject") : clonedRoot;
			for (const bool automatic : {false, true}) {
				for (const bool selected : {false, true}) {
					const std::string name =
						std::string(automatic ? "Automatic" : "Explicit") + (selected ? "Target" : "Nil");
					const auto *selection =
						store.Get<engine::scene::CameraSubject>(ChildNamed(store, clone, name));
					REQUIRE(selection != nullptr);
					CHECK(selection->Automatic == automatic);
					CHECK(selection->Target == (selected ? clonedSubject : NULL_ENTITY));
					CHECK(
						engine::scene::CameraSubjectRoot(store, ChildNamed(store, clone, name)) ==
						(selected ? clonedRoot : NULL_ENTITY)
					);
				}
			}
			store.DestroyInstance(clone);
		}
	});
	std::string error;
	const std::string document = engine::game::WriteWorldDocument(universe, world, error);
	REQUIRE_FALSE(document.empty());
	const WorldId copy = engine::game::ReadWorldDocument(universe, document, Name("Copy"), error);
	REQUIRE(copy.IsValid());
	universe.Enter(copy, [humanoidTarget](Store &store) {
		const Entity group = ChildNamed(store, store.FindFirstRoot("Workspace"), "Rig");
		const Entity root = ChildNamed(store, group, "Root");
		REQUIRE(root != NULL_ENTITY);
		const Entity subject = humanoidTarget ? ChildNamed(store, group, "Subject") : root;
		for (const bool automatic : {false, true}) {
			for (const bool selected : {false, true}) {
				const std::string name =
					std::string(automatic ? "Automatic" : "Explicit") + (selected ? "Target" : "Nil");
				const auto *selection =
					store.Get<engine::scene::CameraSubject>(ChildNamed(store, group, name));
				REQUIRE(selection != nullptr);
				CHECK(selection->Automatic == automatic);
				CHECK(selection->Target == (selected ? subject : NULL_ENTITY));
				CHECK(
					engine::scene::CameraSubjectRoot(store, ChildNamed(store, group, name)) ==
					(selected ? root : NULL_ENTITY)
				);
			}
		}
	});
}

TEST_CASE(
	"documents refuse known reference properties with invalid target types",
	"[game][roundtrip][camera-subject]"
) {
	RegisterEverything();
	for (const bool camera : {false, true}) {
		const std::string className = camera ? "Camera" : "Humanoid";
		const std::string propertyName = camera ? "CameraSubject" : "RootPart";
		const std::string body =
			"<Item class=\"Model\" name=\"Rig\" id=\"1\"><Item class=\"" + className +
			"\" name=\"Subject\" id=\"2\"><Property name=\"" + propertyName +
			"\">3</Property></Item><Item class=\"Instance\" name=\"InvalidTarget\" id=\"3\" /></Item>";
		std::string error;
		Store store("invalid-reference");
		CHECK(
			engine::game::ReadInstanceDocument(
				store, "<Instance format=\"3\">" + body + "</Instance>", NULL_ENTITY, error
			) == NULL_ENTITY
		);
		CHECK(error.find(className + "." + propertyName) != std::string::npos);
		CHECK(error.find("refused") != std::string::npos);
		Universe universe;
		error.clear();
		CHECK_FALSE(
			engine::game::ReadWorldDocument(
				universe, "<World format=\"3\" name=\"Invalid\">" + body + "</World>", Name("Invalid"), error
			)
				.IsValid()
		);
		CHECK(error.find(className + "." + propertyName) != std::string::npos);
		CHECK(error.find("refused") != std::string::npos);
		CHECK(universe.Count() == 0);
		// A missing document-local id is still recoverable and keeps the default.
		std::string dangling = body;
		const size_t targetId = dangling.find("id=\"3\"");
		REQUIRE(targetId != std::string::npos);
		dangling.replace(targetId, 6, "id=\"4\"");
		error.clear();
		CHECK(
			engine::game::ReadInstanceDocument(
				store, "<Instance format=\"3\">" + dangling + "</Instance>", NULL_ENTITY, error
			) != NULL_ENTITY
		);
		CHECK(error.empty());
		CHECK(
			engine::game::ReadWorldDocument(
				universe,
				"<World format=\"3\" name=\"Dangling\">" + dangling + "</World>",
				Name("Dangling"),
				error
			)
				.IsValid()
		);
		CHECK(error.empty());
	}
}

namespace {
	// Declares a script component the way `World:DeclareComponent` does, once
	// per process, with `tags`. Names are this file's so no other case collides.
	engine::ecs::ComponentId DeclareScriptComponent(
		const std::string &name,
		std::span<const engine::ecs::FieldSpec> fields,
		std::span<const std::string_view> tags
	) {
		const auto result = engine::ecs::Schemas::Register(name, fields);
		REQUIRE(result.Why == engine::ecs::Schemas::Status::Ok);
		engine::ecs::Schemas::SetTags(result.Id, tags);
		return result.Id;
	}

	// Adds a described component at its default value, as a script's
	// `SetComponent(name, {})` does.
	void AddDefault(Store &store, Entity entity, engine::ecs::ComponentId component) {
		const engine::ecs::Schema &schema = *engine::ecs::Schemas::Of(component);
		const engine::ecs::TypeDescriptor &type = engine::ecs::Components::Describe(component);
		void *bytes = ::operator new(schema.Size(), std::align_val_t(schema.Alignment()));
		type.DefaultConstruct(bytes, 1);
		store.SetComponent(entity, component, bytes);
		type.Destruct(bytes, 1);
		::operator delete(bytes, std::align_val_t(schema.Alignment()));
	}

	// Writes one field of a described component through its schema.
	template <typename Value>
	void SetField(
		Store &store, Entity entity, engine::ecs::ComponentId component, const char *field, Value value
	) {
		const auto *descriptor = engine::ecs::Schemas::Of(component)->Find(std::string_view(field));
		REQUIRE(descriptor != nullptr);
		void *data = store.GetComponentMutable(entity, component);
		REQUIRE(data != nullptr);
		*reinterpret_cast<Value *>(static_cast<std::byte *>(data) + descriptor->Offset) = value;
	}

	template <typename Value>
	Value GetField(const Store &store, Entity entity, engine::ecs::ComponentId component, const char *field) {
		const auto *descriptor = engine::ecs::Schemas::Of(component)->Find(std::string_view(field));
		REQUIRE(descriptor != nullptr);
		const void *data = store.GetComponent(entity, component);
		REQUIRE(data != nullptr);
		return *reinterpret_cast<const Value *>(static_cast<const std::byte *>(data) + descriptor->Offset);
	}
}

TEST_CASE(
	"saved script components and attributes survive a game save and load", "[game][roundtrip][components]"
) {
	using engine::ecs::FieldSpec;
	using engine::ecs::PropertyType;
	RegisterEverything();

	const std::array<FieldSpec, 3> bodyFields{{
		{.Name = "Genome", .Type = PropertyType::String},
		{.Name = "Revision", .Type = PropertyType::Int32},
		{.Name = "Anchor", .Type = PropertyType::Reference},
	}};
	const std::array<std::string_view, 2> savedTags{"replicated", "saved"};
	const auto body = DeclareScriptComponent("engine.game.roundtrip.Body", bodyFields, savedTags);
	const std::array<FieldSpec, 1> scratchFields{{{.Name = "Value", .Type = PropertyType::Int32}}};
	const auto scratch = DeclareScriptComponent("engine.game.roundtrip.Scratch", scratchFields, {});

	// 22 KiB, the size of a real genome, with every character XML escapes.
	std::string genome;
	while (genome.size() < 22 * 1024)
		genome += "<a b=\"c\">&'\n";

	Universe source;
	const WorldId start = AddWorld(source, "Start");
	source.Enter(start, [&](Store &store) {
		const Entity subject = store.CreateInstance(engine::scene::PartClass(), "Subject");
		const Entity anchor = store.CreateInstance(engine::scene::PartClass(), "Anchor");
		store.SetParent(anchor, subject);
		AddDefault(store, subject, body);
		SetField(store, subject, body, "Genome", genome);
		SetField(store, subject, body, "Revision", int32_t{7});
		SetField(store, subject, body, "Anchor", anchor);
		AddDefault(store, subject, scratch);
		engine::ecs::AttributeValue label;
		label.Type = PropertyType::String;
		label.String = "torso";
		REQUIRE(engine::ecs::SetAttribute(store, subject, Name("Label"), label));
		engine::ecs::AttributeValue weight;
		weight.Type = PropertyType::Double;
		weight.Double = 0.25;
		REQUIRE(engine::ecs::SetAttribute(store, anchor, Name("Weight"), weight));
	});

	const auto path = ScratchFile("engine-game-saved-components.agame");
	std::string error;
	REQUIRE(SaveGame(source, Name("Saved"), path, error));
	const std::string written = WriteGame(source, Name("Saved"));
	// Untagged still saves: an instance carrying a script component writes it.
	CHECK(written.find("engine.game.roundtrip.Scratch") != std::string::npos);
	CHECK(written.find("<ComponentDefinitions>") != std::string::npos);

	Universe loaded;
	GameInfo info;
	REQUIRE(LoadGame(loaded, path, info, error));
	loaded.Enter(loaded.Find(Name("Start")), [&](Store &store) {
		const Entity subject = store.FindFirstRoot("Subject");
		REQUIRE(subject != NULL_ENTITY);
		const Entity anchor = ChildNamed(store, subject, "Anchor");
		REQUIRE(anchor != NULL_ENTITY);
		REQUIRE(store.HasComponent(subject, body));
		CHECK(store.HasComponent(subject, scratch));
		CHECK(GetField<std::string>(store, subject, body, "Genome") == genome);
		CHECK(GetField<int32_t>(store, subject, body, "Revision") == 7);
		CHECK(GetField<Entity>(store, subject, body, "Anchor") == anchor);
		engine::ecs::AttributeValue value;
		REQUIRE(engine::ecs::GetAttribute(store, subject, Name("Label"), value));
		CHECK(value.String == "torso");
		REQUIRE(engine::ecs::GetAttribute(store, anchor, Name("Weight"), value));
		CHECK(value.Double == 0.25);
	});
	std::filesystem::remove(path);

	// A process that never declared the component, as a Studio whose plugin
	// has not loaded yet: the file's definition registers it with its tags.
	std::string fresh = engine::game::WriteWorldDocument(source, start, error);
	for (size_t at = fresh.find("roundtrip.Body"); at != std::string::npos; at = fresh.find("roundtrip.Body"))
		fresh.replace(at, 14, "roundtrip.Late");
	Universe late;
	const WorldId restored = engine::game::ReadWorldDocument(late, fresh, {}, error);
	REQUIRE(restored.IsValid());
	const auto declared = engine::ecs::Components::Find(Name("engine.game.roundtrip.Late"));
	REQUIRE(declared.IsValid());
	CHECK(engine::ecs::Schemas::Tags(declared) == std::vector<std::string>{"replicated", "saved"});
	late.Enter(restored, [&](Store &store) {
		const Entity subject = store.FindFirstRoot("Subject");
		REQUIRE(subject != NULL_ENTITY);
		CHECK(GetField<std::string>(store, subject, declared, "Genome") == genome);
	});
}

TEST_CASE(
	"a saved component whose definition disagrees loads its instance without it",
	"[game][roundtrip][components]"
) {
	using engine::ecs::FieldSpec;
	using engine::ecs::PropertyType;
	RegisterEverything();

	const std::array<FieldSpec, 1> declared{{{.Name = "Count", .Type = PropertyType::Int32}}};
	const std::array<FieldSpec, 1> other{{{.Name = "Count", .Type = PropertyType::String}}};
	const std::array<std::string_view, 1> savedTags{"saved"};
	const auto kept = DeclareScriptComponent("engine.game.roundtrip.Kept", declared, savedTags);
	const auto foreign = DeclareScriptComponent("engine.game.roundtrip.Foreign", other, savedTags);

	Universe source;
	const WorldId world = AddWorld(source, "Mismatch");
	source.Enter(world, [&](Store &store) {
		const Entity subject = store.CreateInstance(engine::scene::PartClass(), "Subject");
		AddDefault(store, subject, kept);
		SetField(store, subject, kept, "Count", int32_t{3});
	});
	std::string error;
	std::string document = engine::game::WriteWorldDocument(source, world, error);
	REQUIRE_FALSE(document.empty());

	// The file now declares `Kept` with `Foreign`'s layout, as a file from a
	// plugin build whose field changed type would.
	const auto hexOf = [](engine::ecs::ComponentId component) {
		engine::core::ByteWriter bytes;
		REQUIRE(engine::ecs::Schemas::WriteDefinition(component, bytes));
		std::string text;
		for (const std::byte value : bytes.Bytes()) {
			constexpr char HEX[] = "0123456789abcdef";
			text += HEX[std::to_integer<int>(value) >> 4];
			text += HEX[std::to_integer<int>(value) & 15];
		}
		return text;
	};
	const std::string mine = hexOf(kept);
	const size_t at = document.find(mine);
	REQUIRE(at != std::string::npos);
	document.replace(at, mine.size(), hexOf(foreign));

	Universe loaded;
	const WorldId restored = engine::game::ReadWorldDocument(loaded, document, {}, error);
	REQUIRE(restored.IsValid());
	loaded.Enter(restored, [&](Store &store) {
		const Entity subject = store.FindFirstRoot("Subject");
		REQUIRE(subject != NULL_ENTITY);
		CHECK_FALSE(store.HasComponent(subject, kept));
	});
}

TEST_CASE("an instance that repeats a superseded property is refused", "[game][roundtrip]") {
	engine::game::RegisterGameClasses();
	const auto refusal = [](size_t copies) {
		std::string document = R"(<Instance format="3"><Item class="Script" name="Main" id="1">)";
		for (size_t copy = 0; copy < copies; copy++) {
			document += R"(<Property name="Source" type="name">main.luau</Property>)";
		}
		document += "</Item></Instance>";
		Store store("repeated alias");
		std::string error;
		const Entity read = engine::game::ReadInstanceDocument(store, document, NULL_ENTITY, error);
		return read == NULL_ENTITY ? error : std::string();
	};
	CHECK(refusal(1).empty());
	CHECK(refusal(64).empty());
	CHECK(refusal(65).find("repeats property 'Source' too many times") != std::string::npos);
}

TEST_CASE("a loaded SoftBody starts hidden for its viewer", "[game][roundtrip][deform]") {
	engine::game::RegisterGameClasses();
	Store store("loaded soft body");
	const std::string document = "<Instance format=\"3\"><Item class=\"SoftBody\" name=\"Blob\" id=\"1\">"
								 "<Property name=\"Transparency\" type=\"float\">0</Property>"
								 "</Item></Instance>";
	std::string error;
	const Entity body = engine::game::ReadInstanceDocument(store, document, NULL_ENTITY, error);
	INFO(error);
	REQUIRE(body != NULL_ENTITY);
	// LocalTransparency is never saved, so a loaded body keeps the class
	// default and draws no default cube before its first step.
	CHECK(engine::scene::LocalTransparencyOf(store, body) == Catch::Approx(1.0f));
}

// A world file may hold 512 MiB, and a game that holds such a world has to open
// again after it is saved.
TEST_CASE("a game as large as a world may be opens again", "[game][roundtrip]") {
	RegisterEverything();
	Universe source;
	AddWorld(source, "Start");
	const auto path = ScratchFile("engine-game-large.agame");
	std::string error;
	REQUIRE(SaveGame(source, Name("Large"), path, error));
	std::ofstream(path, std::ios::binary | std::ios::app) << std::string(65u * 1024u * 1024u, '\n');

	Universe loaded;
	GameInfo info;
	const bool opened = LoadGame(loaded, path, info, error);
	std::filesystem::remove(path);
	INFO(error);
	REQUIRE(opened);
	CHECK(loaded.Find(Name("Start")).IsValid());
}

TEST_CASE("Lighting's ray tracing settings are saved with it", "[game][roundtrip][raytrace]") {
	using namespace engine;
	game::RegisterGameClasses();
	const auto lightingOf = [](const Store &store) {
		return scene::ServiceOf(store, ecs::Classes::Find(Name("Lighting")));
	};
	const auto write = [](Store &store, Entity instance, const char *name, auto value) {
		REQUIRE(store.SetProperty(instance, Name(name), &value, sizeof(value)));
	};
	const auto reload = [](Store &source, Store &restored, Entity instance) {
		const std::string document = game::WriteInstanceDocument(source, instance);
		REQUIRE_FALSE(document.empty());
		std::string error;
		const Entity copy = game::ReadInstanceDocument(restored, document, NULL_ENTITY, error);
		INFO(error);
		REQUIRE(copy != NULL_ENTITY);
		return document;
	};
	Store source("game.raytrace.source");
	scene::InstallServices(source);
	const Entity lighting = lightingOf(source);

	SECTION("a profile with one setting changed") {
		write(source, lighting, "RaytraceProfile", Name("Performance"));
		write(source, lighting, "RaytraceBounces", int32_t(5));
		Store restored("game.raytrace.restored");
		const std::string document = reload(source, restored, lighting);
		// The settings are written, not the name of the profile.
		CHECK(document.find("RaytraceBounces") != std::string::npos);
		CHECK(document.find("RaytraceProfile") == std::string::npos);
		CHECK(scene::RaytraceOptionsOf(source));
		CHECK(scene::RaytraceOptionsOf(restored) == scene::RaytraceOptionsOf(source));
	}
	SECTION("settings that are switched off") {
		write(source, lighting, "RaytraceProfile", Name("PathTraced"));
		write(source, lighting, "RaytraceEnabled", false);
		Store restored("game.raytrace.off");
		(void)reload(source, restored, lighting);
		CHECK_FALSE(scene::RaytraceOptionsOf(restored));
		REQUIRE(restored.Get<scene::RaytraceOptions>(lightingOf(restored)) != nullptr);
		CHECK(
			*restored.Get<scene::RaytraceOptions>(lightingOf(restored)) ==
			*source.Get<scene::RaytraceOptions>(lighting)
		);
	}
	SECTION("an old child stays the only one that has them") {
		const Entity rays = source.CreateInstance(ecs::Classes::Find(Name("RaytraceOptions")), "Rays");
		REQUIRE(source.SetParent(rays, lighting));
		write(source, lighting, "RaytraceProfile", Name("Balanced"));
		REQUIRE(scene::RaytraceOptionsOf(source));
		Store restored("game.raytrace.child");
		(void)reload(source, restored, lighting);
		const Entity copy = lightingOf(restored);
		CHECK(scene::RaytraceOptionsOf(restored) == scene::RaytraceOptionsOf(source));
		CHECK_FALSE(restored.Has<scene::RaytraceOptions>(copy));
		restored.DestroyInstance(restored.FindFirstChild(copy, "Rays"));
		CHECK_FALSE(scene::RaytraceOptionsOf(restored));
	}
}
