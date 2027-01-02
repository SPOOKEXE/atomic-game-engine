// Procedural vegetation for scripts: `VegetationService`.
//
// Every method is a call into `engine/vegetation`, which is also what Studio's
// panel calls. A recipe is a table with the fields of a species, as
// `docs/engine/VEGETATION.md` lists them.
//
// Recipes and clearings belong to the server: a client's would be overwritten by
// the next thing the server sends, so it is refused. Asking works on both sides.
//
// @tier L9 · shared

#include "Json.hpp"
#include "OptionTable.hpp"

#include <engine/core/Name.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/PropertyType.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/foliage/Trample.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/script/ServiceSurface.hpp>
#include <engine/script/VegetationService.hpp>
#include <engine/vegetation/Authoring.hpp>
#include <engine/vegetation/Biomes.hpp>
#include <engine/vegetation/Invented.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/vegetation/Streaming.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {
	namespace {
		// The most plants one question answers.
		constexpr size_t MAXIMUM_ANSWERS = 65536;

		[[noreturn]] void RefuseVegetation(ScriptCall &call, const std::string &message) {
			call.Raise(message.c_str());
			std::abort();
		}

		// Whether what this call makes belongs to one player's side alone.
		bool OnClient(ScriptCall &call) {
			return call.World().AdoptOnly() || (call.Role().Client && !call.Role().Server);
		}

		// Raises on a client, whose edit the server would overwrite.
		void RequireGardener(ScriptCall &call) {
			if (OnClient(call)) call.Raise("VegetationService can only change plants on the server");
		}

		// A layer argument, or null for every layer when it may be left out.
		ecs::Entity LayerAt(ScriptCall &call, size_t index, bool optional = true) {
			if (optional && call.IsNil(index)) return ecs::NULL_ENTITY;
			const ecs::Entity layer = call.AsInstance(index);
			if (!call.World().Has<vegetation::VegetationLayer>(layer))
				call.Raise("expected a VegetationLayer");
			return layer;
		}

		core::Vector3 PlaceAt(ScriptCall &call, size_t index, const char *what) {
			core::Vector3 value;
			if (!call.ReadProperty(index, ecs::PropertyType::Vector3, {}, &value))
				RefuseVegetation(call, std::string(what) + " must be a Vector3");
			return value;
		}

		core::Vector3 NormalAt(ScriptCall &call, size_t index) {
			if (call.IsNil(index)) return {0.0f, 1.0f, 0.0f};
			const core::Vector3 normal = PlaceAt(call, index, "the normal");
			const float length = normal.Magnitude();
			if (!(length > 1e-6f) || !std::isfinite(length)) call.Raise("the normal must not be zero");
			return normal * (1.0f / length);
		}

		float RadiusAt(ScriptCall &call, size_t index, float most) {
			const double radius = call.AsNumber(index);
			if (!(radius > 0.0) || !(radius <= most))
				RefuseVegetation(
					call, "the radius must be above 0 and at most " + std::to_string(static_cast<int>(most))
				);
			return static_cast<float>(radius);
		}

		vegetation::SpeciesRecipe RecipeAt(ScriptCall &call, size_t index) {
			vegetation::SpeciesRecipe recipe;
			const std::string name = call.AsBoundedString(index, 256);
			if (!vegetation::FindSpecies(call.World(), name, recipe))
				RefuseVegetation(call, "there is no plant species named '" + name + "'");
			return recipe;
		}

		ScriptValue PlainText(std::string_view value) {
			ScriptValue text{ValueTag::String};
			text.Text = std::string(value);
			return text;
		}
		ScriptValue PlainNumber(double value) {
			ScriptValue number{ValueTag::Number};
			number.Number = value;
			return number;
		}
		ScriptValue PlainVector(const core::Vector3 &value) {
			ScriptValue vector{ValueTag::Vector3};
			vector.Vector = value;
			return vector;
		}
		ScriptValue PlainInstance(ecs::Entity value) {
			ScriptValue instance{ValueTag::Instance};
			instance.Instance = value;
			return instance;
		}

		void ReturnNames(ScriptCall &call, const std::vector<std::string> &names) {
			const std::vector<std::string_view> views(names.begin(), names.end());
			call.ReturnStrings(views);
		}

		// `VegetationService:GetSpecies()` -> `{ string }`, built in and stored.
		void ServiceGetSpecies(ScriptCall &call) {
			ReturnNames(call, vegetation::SpeciesNames(call.World()));
		}

		// `VegetationService:GetBiomes()` -> `{ [biome]: { species } }`
		void ServiceGetBiomes(ScriptCall &call) {
			ScriptValue biomes{ValueTag::Map};
			for (const vegetation::Biome &biome : vegetation::BuiltInBiomes()) {
				ScriptValue species{ValueTag::Array};
				for (const std::string_view name : biome.Species)
					species.Items.push_back(PlainText(name));
				biomes.Entries.emplace_back(std::string(biome.Name), std::move(species));
			}
			call.ReturnValue(biomes);
		}

		void ReturnRecipe(ScriptCall &call, const vegetation::SpeciesRecipe &recipe) {
			ScriptValue table;
			std::string failure;
			if (!ReadJsonText(vegetation::WriteSpecies(recipe), table, failure))
				RefuseVegetation(call, failure);
			call.ReturnValue(table);
		}

		// `VegetationService:GetRecipe(species)` -> table
		void ServiceGetRecipe(ScriptCall &call) {
			ReturnRecipe(call, RecipeAt(call, 0));
		}

		// `VegetationService:InventRecipe(biome, { Seed?, Number?, Strangeness? })` -> table
		//
		// Nothing is stored: `SetRecipe` does that, under the recipe's own `Name` or any other.
		void ServiceInventRecipe(ScriptCall &call) {
			const std::string biome = call.AsBoundedString(0, 256);
			OptionTable options(call, 1);
			const uint64_t seed = options.Whole("Seed", 0), number = options.Whole("Number", 0);
			const float strangeness = options.Number("Strangeness", 0.0f);
			options.Finish();
			if (number > 1000000) call.Raise("the option 'Number' must be at most 1000000");
			if (!(strangeness >= 0.0f && strangeness <= 1.0f))
				call.Raise("the option 'Strangeness' must be from 0 to 1");
			const auto recipe =
				vegetation::InventSpecies(seed, biome, static_cast<uint32_t>(number), strangeness);
			if (!recipe) RefuseVegetation(call, "nothing grows in a biome named '" + biome + "'");
			ReturnRecipe(call, *recipe);
		}

		// `VegetationService:SetRecipe(species, recipe)` -> `VegetationSpecies`
		//
		// Fields left out keep what the species has now, or the defaults of a new
		// one. Layers that grow it change at once. A client can store species of its
		// own, and none that the engine or the server has: its layers would show other
		// plants than the server grows.
		void ServiceSetRecipe(ScriptCall &call) {
			const std::string name = call.AsBoundedString(0, 256);
			if (OnClient(call)) {
				const ecs::Entity now = vegetation::SpeciesInstance(call.World(), name);
				vegetation::SpeciesRecipe known;
				if (now != ecs::NULL_ENTITY ? !ecs::IsClientLocalInstance(call.World(), now)
											: vegetation::FindSpecies(call.World(), name, known))
					RequireGardener(call);
			}
			if (!vegetation::IsSpeciesName(name))
				RefuseVegetation(call, "'" + name + "' cannot name a species");
			ScriptValue table;
			CodecStatus why = CodecStatus::Ok;
			if (!call.ReadBoundedValue(1, table, why, vegetation::MAXIMUM_RECIPE_BYTES))
				RefuseVegetation(call, "the recipe " + call.Refused(why, "cannot be a recipe"));
			std::string text;
			// An empty table is an empty list to the codec.
			if (table.Tag == ValueTag::Array && table.Items.empty()) table.Tag = ValueTag::Map;
			if (table.Tag != ValueTag::Map) call.Raise("the recipe must be a table of named fields");
			if (std::string failure = WriteJsonText(table, text); !failure.empty())
				RefuseVegetation(call, failure);
			vegetation::SpeciesRecipe recipe;
			(void)vegetation::FindSpecies(call.World(), name, recipe);
			if (const std::string wrong = vegetation::ReadSpecies(text, recipe); !wrong.empty())
				RefuseVegetation(call, wrong);
			recipe.Name = name;
			const ecs::Entity held = vegetation::StoreSpecies(call.World(), recipe, OnClient(call));
			if (held == ecs::NULL_ENTITY) call.Raise("this world cannot store a species");
			call.ReturnInstance(held);
		}

		vegetation::PlantOptions PlantOptionsAt(ScriptCall &call, size_t index, size_t *level) {
			OptionTable options(call, index);
			vegetation::PlantOptions plant;
			plant.PlayersOwn = OnClient(call);
			plant.Seed = options.Whole("Seed", plant.Seed);
			plant.Age = std::clamp(options.Number("Age", plant.Age), 0.0f, 1.0f);
			plant.Season = options.Number("Season", plant.Season);
			if (level != nullptr) {
				*level = options.Whole("Level", 0);
				if (*level >= vegetation::PLANT_LEVELS) call.Raise("the option 'Level' must be from 0 to 3");
			} else {
				plant.Frame = options.Frame("CFrame").value_or(core::CFrame{});
				plant.Collide = options.Flag("Collide", true);
			}
			options.Finish();
			return plant;
		}

		// `VegetationService:CreatePlant(species, options?)` -> `Model`
		void ServiceCreatePlant(ScriptCall &call) {
			const vegetation::SpeciesRecipe recipe = RecipeAt(call, 0);
			const ecs::Entity plant =
				vegetation::MakePlant(call.World(), recipe, PlantOptionsAt(call, 1, nullptr));
			if (plant == ecs::NULL_ENTITY) call.Raise("this world cannot make instances");
			call.ReturnInstance(plant);
		}

		// `VegetationService:CreatePlantMesh(species, options?)` -> `EditableMesh`
		void ServiceCreatePlantMesh(ScriptCall &call) {
			const vegetation::SpeciesRecipe recipe = RecipeAt(call, 0);
			size_t level = 0;
			const vegetation::PlantOptions options = PlantOptionsAt(call, 1, &level);
			const ecs::Entity mesh = vegetation::MakePlantMesh(call.World(), recipe, options, level);
			if (mesh == ecs::NULL_ENTITY) call.Raise("this world cannot make instances");
			call.ReturnInstance(mesh);
		}

		// The options of `GetPlantsNear` and `Harvest`. Only the first may ask for `Standing`.
		struct NearQuestion {
			ecs::Entity Layer;
			bool Ground = true;
			bool Standing = false;
			std::string Species;
			size_t Most = MAXIMUM_ANSWERS;
		};
		NearQuestion QuestionAt(ScriptCall &call, size_t index, bool standing) {
			NearQuestion question;
			question.Layer = LayerAt(call, index);
			OptionTable options(call, index + 1);
			question.Ground = options.Flag("Ground", true);
			if (standing) question.Standing = options.Flag("Standing", false);
			question.Species = options.Text("Species");
			question.Most = std::min<uint64_t>(options.Whole("MaxPlants", MAXIMUM_ANSWERS), MAXIMUM_ANSWERS);
			options.Finish();
			return question;
		}

		std::vector<vegetation::PlantNear>
		Answer(ScriptCall &call, const core::Vector3 &position, float radius, const NearQuestion &question) {
			std::vector<vegetation::PlantNear> plants =
				question.Standing
					? vegetation::StandingPlantsNear(
						  call.World(), position, radius, question.Layer, question.Ground
					  )
					: vegetation::PlantsNear(call.World(), position, radius, question.Layer, question.Ground);
			if (!question.Species.empty())
				std::erase_if(plants, [&](const auto &plant) { return plant.Species != question.Species; });
			if (plants.size() > question.Most) plants.resize(question.Most);
			return plants;
		}

		void ReturnPlants(ScriptCall &call, const std::vector<vegetation::PlantNear> &plants) {
			ScriptValue list{ValueTag::Array};
			list.Items.reserve(plants.size());
			for (const vegetation::PlantNear &plant : plants) {
				ScriptValue entry{ValueTag::Map};
				entry.Entries = {
					{"Layer", PlainInstance(plant.Layer)},
					{"Species", PlainText(plant.Species)},
					{"Position", PlainVector(plant.Plant.Position)},
					{"Up", PlainVector(plant.Plant.Up)},
					{"Height", PlainNumber(plant.Height)},
					{"Distance", PlainNumber(plant.Distance)},
				};
				list.Items.push_back(std::move(entry));
			}
			call.ReturnValue(list);
		}

		// `VegetationService:GetPlantsNear(position, radius, layer?, options?)`
		// -> `{ {Layer, Species, Position, Up, Height, Distance} }`, nearest first
		void ServiceGetPlantsNear(ScriptCall &call) {
			const core::Vector3 position = PlaceAt(call, 0, "the position");
			const float radius = RadiusAt(call, 1, vegetation::MAXIMUM_QUERY_RADIUS);
			ReturnPlants(call, Answer(call, position, radius, QuestionAt(call, 2, true)));
		}

		// `VegetationService:Harvest(position, radius, layer?, options?)`, answered
		// as `GetPlantsNear` with the plants it removed.
		//
		// Each plant is cleared by itself, so grass stays around a picked flower.
		void ServiceHarvest(ScriptCall &call) {
			RequireGardener(call);
			// Wide enough to take the plant and nothing that has its own root.
			constexpr float ONE_PLANT = 0.02f;
			// More than this and the whole circle is cleared instead.
			constexpr size_t MOST_APART = 32;
			const core::Vector3 position = PlaceAt(call, 0, "the position");
			const float radius = RadiusAt(call, 1, vegetation::MAXIMUM_QUERY_RADIUS);
			const NearQuestion question = QuestionAt(call, 2, false);
			const std::vector<vegetation::PlantNear> plants = Answer(call, position, radius, question);
			const bool everything =
				question.Species.empty() && question.Ground && question.Most == MAXIMUM_ANSWERS;
			if (!everything && plants.size() > MOST_APART)
				call.Raise("at most 32 chosen plants at once; set 'MaxPlants', or leave the options out");
			std::vector<vegetation::PlantNear> taken;
			std::vector<ecs::Entity> refused;
			for (const vegetation::PlantNear &plant : plants) {
				if (std::ranges::find(refused, plant.Layer) != refused.end()) continue;
				const bool cleared =
					everything ? vegetation::ClearVegetation(call.World(), plant.Layer, position, radius)
							   : vegetation::ClearVegetation(
									 call.World(), plant.Layer, plant.Plant.Position, ONE_PLANT
								 );
				if (cleared)
					taken.push_back(plant);
				else
					refused.push_back(plant.Layer);
			}
			if (taken.empty() && !refused.empty())
				call.Raise("the layer already remembers 1024 clearings; Restore some first");
			ReturnPlants(call, taken);
		}

		std::vector<ecs::Entity> LayersOf(ScriptCall &call, ecs::Entity which) {
			if (which != ecs::NULL_ENTITY) return {which};
			std::vector<ecs::Entity> layers;
			call.World().Each<const vegetation::VegetationLayer>(
				[&](ecs::Entity entity, const vegetation::VegetationLayer &) { layers.push_back(entity); }
			);
			std::ranges::sort(layers, {}, &ecs::Entity::Id);
			return layers;
		}

		// `VegetationService:Clear(position, radius, layer?)` -> boolean
		void ServiceClearPlants(ScriptCall &call) {
			RequireGardener(call);
			const core::Vector3 position = PlaceAt(call, 0, "the position");
			const float radius = RadiusAt(call, 1, vegetation::MAXIMUM_CLEARING_RADIUS);
			bool cleared = true;
			for (const ecs::Entity layer : LayersOf(call, LayerAt(call, 2)))
				cleared &= vegetation::ClearVegetation(call.World(), layer, position, radius);
			call.ReturnBoolean(cleared);
		}

		// `VegetationService:Restore(layer?)` -> number of clearings forgotten
		void ServiceRestore(ScriptCall &call) {
			RequireGardener(call);
			size_t forgotten = 0;
			for (const ecs::Entity layer : LayersOf(call, LayerAt(call, 0)))
				forgotten += vegetation::RestoreVegetation(call.World(), layer);
			call.ReturnNumber(static_cast<double>(forgotten));
		}

		// `VegetationService:Trample(position, radius, strength?)`
		//
		// On the server every player sees it, and on a client its own does.
		void ServiceTrample(ScriptCall &call) {
			const core::Vector3 position = PlaceAt(call, 0, "the position");
			const float radius = RadiusAt(call, 1, scene::MAXIMUM_TRAMPLE_RADIUS);
			const double strength = call.IsNil(2) ? 1.0 : call.AsNumber(2);
			if (!(strength >= 0.0 && strength <= 1.0)) call.Raise("the strength must be from 0 to 1");
			if (!std::isfinite(position.X + position.Y + position.Z))
				call.Raise("the position must be finite");
			scene::PressTrample(call.World(), position, radius, static_cast<float>(strength));
			call.ReturnNil();
		}

		// `VegetationService:GetTrample(position)` -> 0 to 1
		void ServiceGetTrample(ScriptCall &call) {
			call.ReturnNumber(scene::TrampleAt(call.World(), PlaceAt(call, 0, "the position")));
		}

		// `VegetationService:SampleClimate(layer, position, normal?)`
		// -> `{Temperature, Moisture, Fertility, Slope, WaterDistance}`
		void ServiceSampleClimate(ScriptCall &call) {
			const ecs::Entity layer = LayerAt(call, 0, false);
			const core::Vector3 position = PlaceAt(call, 1, "the position");
			const vegetation::ClimateSample climate =
				vegetation::ClimateAt(call.World(), layer, position, NormalAt(call, 2));
			ScriptValue out{ValueTag::Map};
			out.Entries = {
				{"Temperature", PlainNumber(climate.Temperature)},
				{"Moisture", PlainNumber(climate.Moisture)},
				{"Fertility", PlainNumber(climate.Fertility)},
				{"Slope", PlainNumber(climate.Slope)},
				{"WaterDistance", PlainNumber(climate.WaterDistance)},
			};
			call.ReturnValue(out);
		}

		// `VegetationService:GetGroundColor(layer, position, normal?)` -> `Color3`
		void ServiceGetGroundColor(ScriptCall &call) {
			const ecs::Entity layer = LayerAt(call, 0, false);
			const core::Vector3 position = PlaceAt(call, 1, "the position");
			ScriptValue colour{ValueTag::Color3};
			colour.Colour = vegetation::GroundColourAt(call.World(), layer, position, NormalAt(call, 2));
			call.ReturnValue(colour);
		}

		// `VegetationService:Refresh(layer?)`
		void ServiceRefresh(ScriptCall &call) {
			vegetation::RefreshVegetation(call.World(), LayerAt(call, 0));
			call.ReturnNil();
		}

		// `VegetationService:GetStats(layer)`
		void ServiceGetStats(ScriptCall &call) {
			const vegetation::VegetationStats stats =
				vegetation::StatsOf(call.World(), LayerAt(call, 0, false));
			ScriptValue out{ValueTag::Map};
			const auto count = [&](const char *name, size_t value) {
				out.Entries.emplace_back(name, PlainNumber(static_cast<double>(value)));
			};
			count("Chunks", stats.Chunks);
			count("Tiles", stats.Tiles);
			count("Waiting", stats.Waiting);
			out.Entries.emplace_back("NearestMissing", PlainNumber(stats.NearestMissing));
			count("Trees", stats.Trees);
			count("GroundPlants", stats.GroundPlants);
			count("Trunks", stats.Trunks);
			count("Undrawn", stats.Undrawn);
			count("Individuals", stats.Individuals);
			count("Triangles", stats.Triangles);
			count("MeshBytes", stats.MeshBytes);
			count("PlantBytes", stats.PlantBytes);
			out.Entries.emplace_back("PlaceMilliseconds", PlainNumber(stats.MeanPlaceMilliseconds));
			out.Entries.emplace_back("GrowMilliseconds", PlainNumber(stats.MeanGrowMilliseconds));
			call.ReturnValue(out);
		}

		constexpr std::array<ServiceMethod, 17> VEGETATION_METHODS{{
			{"GetSpecies", ServiceGetSpecies},
			{"GetBiomes", ServiceGetBiomes},
			{"GetRecipe", ServiceGetRecipe},
			{"InventRecipe", ServiceInventRecipe},
			{"SetRecipe", ServiceSetRecipe},
			{"CreatePlant", ServiceCreatePlant},
			{"CreatePlantMesh", ServiceCreatePlantMesh},
			{"GetPlantsNear", ServiceGetPlantsNear},
			{"Harvest", ServiceHarvest},
			{"Clear", ServiceClearPlants},
			{"Restore", ServiceRestore},
			{"Trample", ServiceTrample},
			{"GetTrample", ServiceGetTrample},
			{"SampleClimate", ServiceSampleClimate},
			{"GetGroundColor", ServiceGetGroundColor},
			{"Refresh", ServiceRefresh},
			{"GetStats", ServiceGetStats},
		}};

		constexpr std::array<ServiceSignal, 3> VEGETATION_SIGNALS{{
			{"PlantsCleared", SignalKind::Vegetation, "PlantsCleared"},
			{"PlantsRestored", SignalKind::Vegetation, "PlantsRestored"},
			{"LayerGrown", SignalKind::Vegetation, "LayerGrown"},
		}};
	}

	core::Name VegetationSignalName(vegetation::VegetationEvent::Kind kind) {
		switch (kind) {
		case vegetation::VegetationEvent::Kind::Cleared:
			return core::Name("PlantsCleared");
		case vegetation::VegetationEvent::Kind::Restored:
			return core::Name("PlantsRestored");
		case vegetation::VegetationEvent::Kind::Grown:
			return core::Name("LayerGrown");
		}
		return {};
	}

	ScriptValue VegetationEventPayload(const vegetation::VegetationEvent &event) {
		ScriptValue out{ValueTag::Map};
		if (event.What != vegetation::VegetationEvent::Kind::Grown)
			out.Entries = {{"Position", PlainVector(event.Position)}, {"Radius", PlainNumber(event.Radius)}};
		return out;
	}

	const ServiceSurface &VegetationServiceSurface() {
		static const ServiceSurface SURFACE = [] {
			ServiceSurface surface;
			surface.Name = "VegetationService";
			surface.Methods = VEGETATION_METHODS;
			surface.Signals = VEGETATION_SIGNALS;
			return surface;
		}();
		return SURFACE;
	}
}
