// Layers as instances: properties, saved bytes, stored species and clearings.

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/vegetation/Biomes.hpp>
#include <engine/vegetation/Layer.hpp>

#include <catch2/catch_test_macros.hpp>
#include <spdlog/logger.h>
#include <spdlog/sinks/ringbuffer_sink.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.vegetation.layer")
TEST_DEPENDS("engine.vegetation.species")

using namespace engine::vegetation;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;

namespace {
	struct Garden {
		Store World;
		Entity Layer;

		explicit Garden(const char *name) : World(name) {
			RegisterVegetationClasses();
			engine::scene::InstallServices(World);
			Layer = World.CreateInstance(VegetationLayerClass(), "Meadow");
			World.SetParent(
				Layer, engine::scene::ServiceOf(World, engine::ecs::Classes::Find(Name("Workspace")))
			);
		}
	};

	template <class T> T ThroughBytes(const T &value) {
		const engine::ecs::TypeDescriptor &info =
			engine::ecs::Components::Describe(engine::ecs::Components::Of<T>());
		engine::core::ByteWriter writer;
		info.Write(writer, &value, 1);
		engine::core::ByteReader reader(writer.Bytes());
		T out;
		info.Read(reader, &out, 1);
		CHECK_FALSE(reader.Failed());
		CHECK(reader.Remaining() == 0);
		return out;
	}
}

TEST_CASE("a layer is saved whole and its settings are bounded", "[vegetation][layer]") {
	Garden garden("vegetation_layer.saved");
	VegetationLayer layer;
	layer.Mask = Name("vegetation_layer_test.Grass");
	layer.Biome = Name("Meadow");
	layer.Species = "Oak, Daisy";
	layer.Invented = 0.5f;
	layer.Strangeness = 0.25f;
	layer.Seed = -7;
	layer.Season = 0.5f;
	layer.Wind = 2.0f;
	layer.Bend = false;
	layer.BendStrength = 0.25f;
	layer.TrailSeconds = 45.0f;
	layer.CrownShade = 0.75f;
	layer.ColdColour = {0.1f, 0.2f, 0.3f};
	layer.Collide = false;
	CHECK(ThroughBytes(layer) == layer);

	// Leaves that shade each other by no number at all do not.
	CHECK(VegetationLayer{}.CrownShade == 0.0f);
	for (const auto &[held, read] :
		 {std::pair{std::nanf(""), 0.0f}, {INFINITY, 0.0f}, {-2.0f, 0.0f}, {9.0f, 1.0f}}) {
		VegetationLayer hostile;
		hostile.CrownShade = held;
		CHECK(ThroughBytes(hostile).CrownShade == read);
	}

	VegetationClearings clearings;
	clearings.Spheres = {{{1.0f, 2.0f, 3.0f}, 4.0f}, {{5.0f, 6.0f, 7.0f}, 8.0f}};
	CHECK(ThroughBytes(clearings).Spheres == clearings.Spheres);
	// Bytes from elsewhere may say anything.
	clearings.Spheres = {
		{{std::nanf(""), 0.0f, 0.0f}, 1.0f}, {{0.0f, 0.0f, 0.0f}, -1.0f}, {{0.0f, 0.0f, 0.0f}, 1e9f}
	};
	CHECK(ThroughBytes(clearings).Spheres.empty());

	layer.Density = std::nanf("");
	layer.Season = 7.75f;
	layer.Temperature = INFINITY;
	const PlacementSettings settings = PlacementOf(layer);
	CHECK(settings.Density == 1.0f);
	CHECK(settings.Season == 0.75f);
	CHECK(std::isfinite(settings.Climate.Temperature));
}

TEST_CASE("a layer from elsewhere is held to what its properties take", "[vegetation][layer]") {
	Garden garden("vegetation_layer.elsewhere");
	VegetationLayer sent;
	sent.ViewDistance = 1e7f;
	sent.GroundDistance = 1000.0f;
	sent.DetailScale = 0.0f;
	sent.Wind = std::nanf("");
	sent.ClimateScale = -INFINITY;
	sent.MossColour.G = std::nanf("");
	sent.Species = std::string(MAXIMUM_RECIPE_BYTES + 1, 'x');
	const auto sink = std::make_shared<spdlog::sinks::ringbuffer_sink_mt>(64);
	engine::core::Log::Logger().sinks().push_back(sink);
	const VegetationLayer held = ThroughBytes(sent);
	std::erase(engine::core::Log::Logger().sinks(), sink);
	size_t warned = 0;
	for (const std::string &line : sink->last_formatted())
		warned +=
			line.find("grows the plants of its biome: its own species are 65537 bytes") != std::string::npos
				? 1
				: 0;
	CHECK(warned == 1);
	CHECK(held == held);
	CHECK(held.ViewDistance == 1000.0f);
	CHECK(held.GroundDistance == 250.0f);
	CHECK(held.DetailScale == 0.1f);
	CHECK(held.Wind == VegetationLayer{}.Wind);
	CHECK(held.ClimateScale == VegetationLayer{}.ClimateScale);
	CHECK(held.MossColour == VegetationLayer{}.MossColour);
	CHECK(held.Species.empty());
	// The properties hold to the same numbers.
	garden.World.Set(garden.Layer, VegetationLayer{});
	for (const std::string_view name : {"Density",		  "ViewDistance",
										"GroundDistance", "DetailScale",
										"Temperature",	  "TemperatureVariation",
										"Moisture",		  "MoistureVariation",
										"Fertility",	  "FertilityVariation",
										"ClimateScale",	  "LapseRate",
										"WaterLevel",	  "Season",
										"Wind",			  "BendStrength",
										"TrailSeconds",	  "CrownShade",
										"Invented",		  "Strangeness"})
		for (const float value : {-1e9f, 1e9f}) {
			CAPTURE(name, value);
			REQUIRE(garden.World.SetProperty(garden.Layer, Name(name), &value, sizeof(value)));
			const VegetationLayer now = *garden.World.Get<VegetationLayer>(garden.Layer);
			CHECK(ThroughBytes(now) == now);
		}

	// Only as many names as a layer grows are looked at.
	std::string names;
	for (int index = 0; index < 40000; index++)
		names += "n" + std::to_string(index) + ",";
	const auto began = std::chrono::steady_clock::now();
	CHECK(SplitSpecies(names).size() == MAXIMUM_LAYER_SPECIES);
	CHECK(std::chrono::steady_clock::now() - began < std::chrono::milliseconds(500));
}

TEST_CASE("species are looked up over the built-in ones and stored by name", "[vegetation][layer]") {
	Garden garden("vegetation_layer.species");
	Store &store = garden.World;
	CHECK(SplitSpecies(" Oak ,, Daisy,Oak ,").size() == 2);

	VegetationLayer layer;
	CHECK(SpeciesOfLayer(store, layer).size() > 3);
	layer.Species = "Oak, Nobody, Daisy";
	REQUIRE(SpeciesOfLayer(store, layer).size() == 2);
	CHECK(SpeciesOfLayer(store, layer)[0].Name == "Oak");

	SpeciesRecipe giant = *FindBuiltInSpecies("Oak");
	giant.Height = 30.0f;
	const Entity held = StoreSpecies(store, giant);
	REQUIRE(held != engine::ecs::NULL_ENTITY);
	CHECK(StoreSpecies(store, giant) == held);
	CHECK(SpeciesOfLayer(store, layer)[0].Height == 30.0f);
	SpeciesRecipe fresh = giant;
	fresh.Name = "World Tree";
	REQUIRE(StoreSpecies(store, fresh) != engine::ecs::NULL_ENTITY);
	SpeciesRecipe found;
	CHECK(FindSpecies(store, "World Tree", found));
	CHECK(SpeciesNames(store).size() == BuiltInSpecies().size() + 1);
	fresh.Name = "no/such/name";
	CHECK(StoreSpecies(store, fresh) == engine::ecs::NULL_ENTITY);

	// A broken recipe says so and leaves the shipped one.
	store.Set(held, VegetationSpecies{"{\"Nonsense\": 1}"});
	std::string problem;
	CHECK(FindSpecies(store, "Oak", found, &problem));
	CHECK_FALSE(problem.empty());
	CHECK(found == *FindBuiltInSpecies("Oak"));
}

TEST_CASE("a layer on flat ground gives a part of its biome to species of its seed", "[vegetation][layer]") {
	Garden garden("vegetation_layer.invented");
	Store &store = garden.World;
	VegetationLayer layer;
	layer.Biome = Name("Temperate Forest");
	layer.Strangeness = 1.0f;
	const std::vector<SpeciesRecipe> plain = SpeciesOfLayer(store, layer);
	const Biome &biome = *FindBiome("Temperate Forest");
	REQUIRE(plain.size() == biome.Species.size());
	for (size_t index = 0; index < plain.size(); ++index)
		CHECK(plain[index] == *FindBuiltInSpecies(biome.Species[index]));

	// Who leaves for half of it has left for all of it as well, and grass and dead wood never leave.
	std::vector<bool> left(plain.size());
	for (const float share : {0.5f, 1.0f}) {
		layer.Invented = share;
		store.Set(garden.Layer, layer);
		const std::vector<SpeciesRecipe> half = SpeciesOfLayer(store, layer);
		REQUIRE(half.size() == plain.size());
		size_t strangers = 0;
		for (size_t index = 0; index < plain.size(); ++index) {
			const SpeciesRecipe &recipe = half[index], &before = plain[index];
			CHECK(recipe.Layer == before.Layer);
			if (left[index]) CHECK_FALSE(recipe == before);
			left[index] = !(recipe == before);
			if (!left[index]) continue;
			++strangers;
			CHECK(recipe.Abundance == before.Abundance);
			CHECK(before.Form != PlantForm::Grass);
			CHECK(before.Name != "Dead Tree");
			// Scripts and the editor find it by the name that `PlantsNear` gives.
			SpeciesRecipe found;
			REQUIRE(FindSpecies(store, recipe.Name, found));
			CHECK(found == recipe);
		}
		CHECK(strangers >= (share < 1.0f ? 5 : 12));
		CHECK(SpeciesNames(store).size() == BuiltInSpecies().size() + strangers);
	}
	const std::vector<SpeciesRecipe> own = SpeciesOfLayer(store, layer);
	++layer.Seed;
	CHECK_FALSE(SpeciesOfLayer(store, layer) == own);
	--layer.Seed;

	// None asks for more room than the plants of its stratum do, or placing them takes seconds.
	std::array<float, STRATUM_COUNT> widest{};
	for (const SpeciesRecipe &recipe : BuiltInSpecies()) {
		float &most = widest[static_cast<size_t>(recipe.Layer)];
		most = std::max(most, recipe.Spacing);
	}
	for (const Biome &other : BuiltInBiomes()) {
		VegetationLayer strange = layer;
		strange.Biome = Name(other.Name);
		for (strange.Seed = 0; strange.Seed < 40; ++strange.Seed)
			for (const SpeciesRecipe &recipe : SpeciesOfLayer(store, strange)) {
				INFO(other.Name << " " << strange.Seed << " " << recipe.Name);
				CHECK(recipe.Spacing <= widest[static_cast<size_t>(recipe.Layer)]);
			}
	}

	// One of them that is stored under its name is what grows from then on.
	const size_t tree = static_cast<size_t>(std::ranges::find(left, true) - left.begin());
	SpeciesRecipe taller = own[tree];
	taller.Height *= 1.5f;
	REQUIRE(StoreSpecies(store, taller) != engine::ecs::NULL_ENTITY);
	// Its text has 8 bits for a colour.
	CHECK(WriteSpecies(SpeciesOfLayer(store, layer)[tree]) == WriteSpecies(taller));
	// Named species are what was asked for.
	layer.Species = "Oak, Daisy, No One";
	CHECK(SpeciesOfLayer(store, layer)[0] == *FindBuiltInSpecies("Oak"));
}

TEST_CASE("clearings swallow each other and stop at their limit", "[vegetation][layer]") {
	Garden garden("vegetation_layer.clearings");
	Store &store = garden.World;
	const auto count = [&] { return store.Get<VegetationClearings>(garden.Layer)->Spheres.size(); };
	CHECK(ClearVegetation(store, garden.Layer, {0.0f, 0.0f, 0.0f}, 5.0f));
	CHECK(ClearVegetation(store, garden.Layer, {1.0f, 0.0f, 0.0f}, 1.0f));
	CHECK(count() == 1);
	CHECK(ClearVegetation(store, garden.Layer, {20.0f, 0.0f, 0.0f}, 1.0f));
	CHECK(count() == 2);
	CHECK(ClearVegetation(store, garden.Layer, {10.0f, 0.0f, 0.0f}, 40.0f));
	CHECK(count() == 1);
	CHECK(IsCleared(*store.Get<VegetationClearings>(garden.Layer), {30.0f, 3.0f, 0.0f}));
	CHECK_FALSE(IsCleared(*store.Get<VegetationClearings>(garden.Layer), {51.0f, 0.0f, 0.0f}));

	CHECK_FALSE(ClearVegetation(store, garden.Layer, {std::nanf(""), 0.0f, 0.0f}, 5.0f));
	CHECK_FALSE(ClearVegetation(store, garden.Layer, {0.0f, 0.0f, 0.0f}, 0.0f));
	CHECK_FALSE(ClearVegetation(store, store.Create(), {0.0f, 0.0f, 0.0f}, 5.0f));
	// As a document, a clone and an undo carry them.
	std::string text;
	REQUIRE(store.GetProperty(garden.Layer, Name("Clearings"), &text, sizeof(text)));
	CHECK(text == "[[10.0,0.0,0.0,40.0]]");
	const Entity twin = store.CloneInstance(garden.Layer);
	REQUIRE(store.Get<VegetationClearings>(twin) != nullptr);
	CHECK(*store.Get<VegetationClearings>(twin) == *store.Get<VegetationClearings>(garden.Layer));
	const auto set = [&](const std::string &value) {
		return store.SetProperty(twin, Name("Clearings"), &value, sizeof(value));
	};
	const std::string thirds = "[[0.3333333432674408,-2.5,1e3,7],[1,2,3,0.5]]";
	CHECK(set(thirds));
	const VegetationClearings read = *store.Get<VegetationClearings>(twin);
	REQUIRE(read.Spheres.size() == 2);
	CHECK(read.Spheres[0] == VegetationClearing{{1.0f / 3.0f, -2.5f, 1000.0f}, 7.0f});
	VegetationClearings again;
	CHECK(ReadClearingText(WriteClearingText(read), again));
	CHECK(again == read);
	std::string many = "[[0,0,0,1]";
	for (size_t index = 0; index < MAXIMUM_CLEARINGS; ++index)
		many += ",[0,0,0,1]";
	for (const std::string &bad :
		 {std::string("["),
		  std::string("{}"),
		  std::string("[[1,2,3]]"),
		  std::string("[[1,2,3,0]]"),
		  std::string("[[1,2,3,257]]"),
		  std::string("[[1e300,2,3,4]]"),
		  std::string("[[1,2,\"3\",4]]"),
		  many + "]",
		  std::string(MAXIMUM_CLEARING_TEXT + 1, '[')}) {
		CAPTURE(bad.substr(0, 40));
		CHECK_FALSE(set(bad));
	}
	CHECK(*store.Get<VegetationClearings>(twin) == read);
	CHECK(set(""));
	CHECK(store.Get<VegetationClearings>(twin)->Spheres.empty());
	CHECK(RestoreVegetation(store, garden.Layer) == 1);
	CHECK(count() == 0);
	for (size_t index = 0; index < MAXIMUM_CLEARINGS; ++index)
		REQUIRE(ClearVegetation(store, garden.Layer, {static_cast<float>(index) * 10.0f, 0.0f, 0.0f}, 1.0f));
	CHECK_FALSE(ClearVegetation(store, garden.Layer, {-10.0f, 0.0f, 0.0f}, 1.0f));
	CHECK(count() == MAXIMUM_CLEARINGS);
}
