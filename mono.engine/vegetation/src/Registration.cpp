#include "StreamState.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Log.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/scene/foliage/FoliageShade.hpp>
#include <engine/scene/foliage/Trample.hpp>
#include <engine/vegetation/Layer.hpp>
#include <engine/vegetation/Streaming.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace engine::vegetation {

	namespace {
		using ecs::Classes;
		using ecs::ClassId;
		using ecs::Components;
		using ecs::PropertyDescriptor;

		// A number of a layer and what its property is held to.
		struct LayerNumber {
			float VegetationLayer::*Member;
			float Low;
			float High;
		};
		// In file order, which is the format.
		constexpr LayerNumber LAYER_NUMBERS[] = {
			{&VegetationLayer::Density, 0.0f, 4.0f},
			{&VegetationLayer::ViewDistance, 0.0f, 1000.0f},
			{&VegetationLayer::GroundDistance, 0.0f, 250.0f},
			{&VegetationLayer::DetailScale, 0.1f, 8.0f},
			{&VegetationLayer::Temperature, -60.0f, 60.0f},
			{&VegetationLayer::TemperatureVariation, 0.0f, 60.0f},
			{&VegetationLayer::Moisture, 0.0f, 1.0f},
			{&VegetationLayer::MoistureVariation, 0.0f, 1.0f},
			{&VegetationLayer::Fertility, 0.0f, 1.0f},
			{&VegetationLayer::FertilityVariation, 0.0f, 1.0f},
			{&VegetationLayer::ClimateScale, 4.0f, 100000.0f},
			{&VegetationLayer::LapseRate, 0.0f, 100.0f},
			{&VegetationLayer::WaterLevel, -10000.0f, 10000.0f},
			{&VegetationLayer::Season, 0.0f, 1.0f},
			{&VegetationLayer::Wind, 0.0f, 4.0f},
			{&VegetationLayer::BendStrength, 0.0f, 1.0f},
			{&VegetationLayer::CrownShade, 0.0f, 1.0f},
			{&VegetationLayer::FarDistance, 0.0f, 4096.0f},
			{&VegetationLayer::TrailSeconds, 0.0f, scene::MAXIMUM_TRAIL_SECONDS},
			{&VegetationLayer::Invented, 0.0f, 1.0f},
			{&VegetationLayer::Strangeness, 0.0f, 1.0f},
		};
		constexpr core::Color3 VegetationLayer::*LAYER_COLOURS[] = {
			&VegetationLayer::LushColour,
			&VegetationLayer::DryColour,
			&VegetationLayer::MossColour,
			&VegetationLayer::ColdColour,
		};

		// Registers the property of one of the numbers with the range it has there.
		template <float VegetationLayer::*Member> void NumberProperty(ClassId layer, std::string_view name) {
			constexpr LayerNumber NUMBER = [] {
				for (const LayerNumber &number : LAYER_NUMBERS)
					if (number.Member == Member) return number;
				throw "not a number of a layer";
			}();
			Classes::ClampedProperty<Member, NUMBER.Low, NUMBER.High>(layer, name);
		}

		// Calls `field` with every number and colour of a layer, in file order.
		template <class Layer, class Field> void EachNumber(Layer &layer, Field field) {
			for (const LayerNumber &number : LAYER_NUMBERS)
				field(layer.*number.Member);
			for (const auto member : LAYER_COLOURS) {
				field((layer.*member).R);
				field((layer.*member).G);
				field((layer.*member).B);
			}
		}

		void WriteLayers(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *layers = static_cast<const VegetationLayer *>(source);
			for (size_t index = 0; index < count; ++index) {
				const VegetationLayer &layer = layers[index];
				writer.WriteName(layer.Mask);
				writer.WriteName(layer.Biome);
				writer.WriteString(layer.Species);
				writer.WriteInt32(layer.Seed);
				EachNumber(layer, [&](float value) { writer.WriteFloat(value); });
				writer.WriteBool(layer.Bend);
				writer.WriteBool(layer.Collide);
				writer.WriteBool(layer.Enabled);
			}
		}

		void ReadLayers(core::ByteReader &reader, void *destination, size_t count) {
			auto *layers = static_cast<VegetationLayer *>(destination);
			for (size_t index = 0; index < count; ++index) {
				VegetationLayer &layer = layers[index];
				layer.Mask = reader.ReadName();
				layer.Biome = reader.ReadName();
				layer.Species = reader.ReadString();
				layer.Seed = reader.ReadInt32();
				EachNumber(layer, [&](float &value) { value = reader.ReadFloat(); });
				layer.Bend = reader.ReadBool();
				layer.Collide = reader.ReadBool();
				layer.Enabled = reader.ReadBool();
				ClampLayer(layer);
				// More than its property takes.
				if (layer.Species.size() > MAXIMUM_RECIPE_BYTES) {
					ENGINE_WARN(
						"the vegetation layer over '{}' grows the plants of its biome: its own species are "
						"{} "
						"bytes of text and {} is the most",
						layer.Mask.Text(),
						layer.Species.size(),
						MAXIMUM_RECIPE_BYTES
					);
					layer.Species.clear();
				}
			}
		}

		void WriteClearings(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const VegetationClearings *>(source);
			for (size_t index = 0; index < count; ++index) {
				const auto held =
					static_cast<uint32_t>(std::min(rows[index].Spheres.size(), MAXIMUM_CLEARINGS));
				writer.WriteUInt32(held);
				for (uint32_t sphere = 0; sphere < held; ++sphere) {
					const VegetationClearing &clearing = rows[index].Spheres[sphere];
					writer.WriteFloat(clearing.Centre.X);
					writer.WriteFloat(clearing.Centre.Y);
					writer.WriteFloat(clearing.Centre.Z);
					writer.WriteFloat(clearing.Radius);
				}
			}
		}

		void ReadClearings(core::ByteReader &reader, void *destination, size_t count) {
			auto *rows = static_cast<VegetationClearings *>(destination);
			for (size_t index = 0; index < count; ++index) {
				rows[index].Spheres.clear();
				const uint32_t held = reader.ReadUInt32();
				// The count is read from a file or a peer, so it reserves nothing.
				for (uint32_t sphere = 0; sphere < held && !reader.Failed(); ++sphere) {
					VegetationClearing clearing;
					clearing.Centre.X = reader.ReadFloat();
					clearing.Centre.Y = reader.ReadFloat();
					clearing.Centre.Z = reader.ReadFloat();
					clearing.Radius = reader.ReadFloat();
					const bool usable = std::isfinite(clearing.Centre.X) &&
										std::isfinite(clearing.Centre.Y) &&
										std::isfinite(clearing.Centre.Z) && clearing.Radius > 0.0f &&
										clearing.Radius <= MAXIMUM_CLEARING_RADIUS;
					if (usable && rows[index].Spheres.size() < MAXIMUM_CLEARINGS && !reader.Failed())
						rows[index].Spheres.push_back(clearing);
				}
			}
		}

		void WriteSpeciesRows(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *rows = static_cast<const VegetationSpecies *>(source);
			for (size_t index = 0; index < count; ++index)
				writer.WriteString(rows[index].Recipe);
		}

		void ReadSpeciesRows(core::ByteReader &reader, void *destination, size_t count) {
			auto *rows = static_cast<VegetationSpecies *>(destination);
			for (size_t index = 0; index < count; ++index)
				rows[index].Recipe = reader.ReadString();
		}

		// Derived on every machine: nothing is written, and a load starts empty.
		template <class T> void RegisterDerived(std::string_view name) {
			Components::Register<T>(
				name,
				[](core::ByteWriter &, const void *, size_t) {},
				[](core::ByteReader &, void *destination, size_t count) {
					auto *rows = static_cast<T *>(destination);
					for (size_t index = 0; index < count; ++index)
						rows[index] = {};
				}
			);
		}

		constexpr ecs::ComponentDoc COMPONENT_DOCS[] = {
			{"vegetation.VegetationLayer",
			 "What grows on one painted mask: biome or species, seed, density, climate, season, wind and "
			 "view "
			 "distances. Every machine grows the plants from it."},
			{"vegetation.VegetationClearings",
			 "The spheres a layer's plants were removed from, by a harvest or an explosion."},
			{"vegetation.VegetationSpecies", "A plant species recipe as JSON, used by its instance's name."},
			{"vegetation.VegetationRow",
			 "Marks an instance vegetation streaming made, and which layer it belongs to. Local derived "
			 "state.",
			 true},
			{"vegetation.VegetationOnlookers",
			 "Per-world singleton an editor sets on a server it plays: the eyes outside the world that "
			 "plants are drawn for. Local derived state.",
			 true},
			{"vegetation.VegetationState",
			 "Per-world singleton holding grown plants, streamed chunks and work in flight. Local derived "
			 "state.",
			 true},
			{"vegetation.VegetationLog",
			 "Per-world singleton: the last things that happened to layers, for script signals. Local "
			 "derived state.",
			 true},
		};

		// A string property over one member of a component.
		template <class Component, auto Member> PropertyDescriptor TextProperty(std::string_view name) {
			PropertyDescriptor property;
			property.Name = core::Name(name);
			property.Type = ecs::PropertyType::String;
			property.Size = sizeof(std::string);
			property.Reads = &ecs::ComponentSet::Intern({Components::Of<Component>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const Component *held = store.Get<Component>(instance);
				if (held == nullptr) return false;
				*static_cast<std::string *>(out) = held->*Member;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				const auto &text = *static_cast<const std::string *>(value);
				if (text.size() > MAXIMUM_RECIPE_BYTES) return false;
				Component *held = store.GetMutable<Component>(instance);
				if (held == nullptr) return false;
				held->*Member = text;
				return true;
			};
			return property;
		}

		// Where plants were taken from, so that a saved world, a clone and an undo
		// remember it.
		PropertyDescriptor ClearingsProperty() {
			PropertyDescriptor property;
			property.Name = core::Name("Clearings");
			property.Type = ecs::PropertyType::String;
			property.Size = sizeof(std::string);
			property.Reads = &ecs::ComponentSet::Intern({Components::Of<VegetationClearings>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const auto *held = store.Get<VegetationClearings>(instance);
				if (held == nullptr) return false;
				*static_cast<std::string *>(out) =
					held->Spheres.empty() ? std::string() : WriteClearingText(*held);
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				if (!store.Has<VegetationLayer>(instance)) return false;
				const auto &text = *static_cast<const std::string *>(value);
				VegetationClearings next;
				if (!text.empty() && !ReadClearingText(text, next)) return false;
				store.Set(instance, std::move(next));
				return true;
			};
			return property;
		}

		constexpr ecs::PropertyDoc LAYER_DOCS[] = {
			{"Mask",
			 "The painted surface mask it grows on. Empty grows on the ground Workspace.Terrain generates."},
			{"Biome",
			 "The built-in set of species it grows. Empty is Temperate Forest. Planet grows every biome of a "
			 "planet where the planet has it."},
			{"Species",
			 "Species names separated by commas, grown in place of the biome's. On a planet each "
			 "biome may have a list: Savanna: Acacia, Sedge; Desert: Agave."},
			{"Invented",
			 "How much of a biome's wood is of species that are made up for this world, 0 to 1. They "
			 "come from the planet's Seed, on flat ground from the layer's."},
			{"Strangeness",
			 "How far invented species may be from those of Earth, 0 to 1. At 1 leaves have any colour."},
			{"Seed", "Picks where plants stand and which individuals grow."},
			{"Density", "How densely it grows, 0 to 4; 1 is what the species were made for."},
			{"ViewDistance", "How far from a viewer trees and shrubs are grown, in metres."},
			{"GroundDistance", "How far from a viewer grass and flowers are grown, in metres."},
			{"FarDistance",
			 "How far from a viewer the canopy's trees are drawn, in metres, when that is further than "
			 "ViewDistance."},
			{"DetailScale", "Scales the distances at which grass and flowers turn to coarser meshes."},
			{"CrownShade",
			 "How much light a plant's leaves stop, for each other and for what is under them: 1 as much as "
			 "they do, 0 none."},
			{"Temperature", "Temperature of level ground at height zero, in degrees Celsius."},
			{"TemperatureVariation", "How far the temperature map moves it either way, in degrees."},
			{"Moisture", "How wet the ground is, 0 desert to 1 swamp."},
			{"MoistureVariation", "How far the moisture map moves it either way."},
			{"Fertility", "How rich the soil is, 0 bare rock to 1 garden."},
			{"FertilityVariation", "How far the fertility map moves it either way."},
			{"ClimateScale", "Width of the warm and wet regions, in metres."},
			{"LapseRate", "Degrees Celsius lost for each 100 metres climbed."},
			{"WaterLevel", "Height of the water, which wets the ground just above it, in metres."},
			{"Season", "Time of year: 0 spring, 0.25 summer, 0.5 autumn, 0.75 winter."},
			{"Wind",
			 "How far the world's wind moves the plants; 1 is what a species is made for and 0 is still."},
			{"Bend", "Whether grass, ferns, flowers and shrubs give way to who walks through them."},
			{"BendStrength", "How far a character pushes them over, 0 to 1."},
			{"TrailSeconds",
			 "Seconds the way of whoever went through can still be seen, up to three times as long "
			 "where many went. 0 stands up again within a second."},
			{"LushColor", "Ground cover colour where it is mild and wet."},
			{"DryColor", "Ground cover colour where it is hot or dry."},
			{"MossColor", "Ground cover colour in damp shade."},
			{"ColdColor", "Ground cover colour where it is near freezing."},
			{"Collide", "Whether tree trunks stop characters and rays."},
			{"Clearings",
			 "The places plants were taken from, as [[x,y,z,radius],...]. VegetationService writes it."},
			{"Enabled", "Whether it grows. Turning it off removes its plants."},
		};
		constexpr ecs::PropertyDoc SPECIES_DOCS[] = {
			{"Recipe",
			 "The species as JSON. Fields left out come from the built-in species of the instance's name."},
		};

		struct Registered {
			ClassId Layer;
			ClassId Species;
		};

		Registered RegisterTree() {
			RegisterVegetationComponents();
			scene::EnsureClassTree();
			const ClassId instance = Classes::RegisterInstanceRoot();

			const ClassId layer = Classes::Register(
				"VegetationLayer",
				instance,
				std::array{Components::Of<VegetationLayer>(), Components::Of<VegetationClearings>()}
			);
			Classes::Property<&VegetationLayer::Mask>(layer, "Mask");
			Classes::Property<&VegetationLayer::Biome>(layer, "Biome");
			Classes::Computed(layer, TextProperty<VegetationLayer, &VegetationLayer::Species>("Species"));
			NumberProperty<&VegetationLayer::Invented>(layer, "Invented");
			NumberProperty<&VegetationLayer::Strangeness>(layer, "Strangeness");
			Classes::Property<&VegetationLayer::Seed>(layer, "Seed");
			NumberProperty<&VegetationLayer::Density>(layer, "Density");
			NumberProperty<&VegetationLayer::ViewDistance>(layer, "ViewDistance");
			NumberProperty<&VegetationLayer::GroundDistance>(layer, "GroundDistance");
			NumberProperty<&VegetationLayer::FarDistance>(layer, "FarDistance");
			NumberProperty<&VegetationLayer::DetailScale>(layer, "DetailScale");
			NumberProperty<&VegetationLayer::Temperature>(layer, "Temperature");
			NumberProperty<&VegetationLayer::TemperatureVariation>(layer, "TemperatureVariation");
			NumberProperty<&VegetationLayer::Moisture>(layer, "Moisture");
			NumberProperty<&VegetationLayer::MoistureVariation>(layer, "MoistureVariation");
			NumberProperty<&VegetationLayer::Fertility>(layer, "Fertility");
			NumberProperty<&VegetationLayer::FertilityVariation>(layer, "FertilityVariation");
			NumberProperty<&VegetationLayer::ClimateScale>(layer, "ClimateScale");
			NumberProperty<&VegetationLayer::LapseRate>(layer, "LapseRate");
			NumberProperty<&VegetationLayer::WaterLevel>(layer, "WaterLevel");
			NumberProperty<&VegetationLayer::Season>(layer, "Season");
			NumberProperty<&VegetationLayer::Wind>(layer, "Wind");
			Classes::Property<&VegetationLayer::Bend>(layer, "Bend");
			NumberProperty<&VegetationLayer::BendStrength>(layer, "BendStrength");
			NumberProperty<&VegetationLayer::TrailSeconds>(layer, "TrailSeconds");
			Classes::Computed(
				layer,
				scene::FoliageShadeProperty<VegetationLayer, &VegetationLayer::CrownShade>("CrownShade")
			);
			Classes::Property<&VegetationLayer::LushColour>(layer, "LushColor");
			Classes::Property<&VegetationLayer::DryColour>(layer, "DryColor");
			Classes::Property<&VegetationLayer::MossColour>(layer, "MossColor");
			Classes::Property<&VegetationLayer::ColdColour>(layer, "ColdColor");
			Classes::Property<&VegetationLayer::Collide>(layer, "Collide");
			Classes::Computed(layer, ClearingsProperty());
			Classes::Property<&VegetationLayer::Enabled>(layer, "Enabled");
			Classes::Document(layer, LAYER_DOCS);
			const auto tag = [&](std::string_view group, std::initializer_list<std::string_view> names) {
				for (const std::string_view name : names)
					(void)Classes::SetPropertiesTag(layer, name, core::Name(group));
			};
			tag("Vegetation",
				{"Mask", "Biome", "Species", "Invented", "Strangeness", "Seed", "Density", "Season"});
			tag("Climate",
				{"Temperature",
				 "TemperatureVariation",
				 "Moisture",
				 "MoistureVariation",
				 "Fertility",
				 "FertilityVariation",
				 "ClimateScale",
				 "LapseRate",
				 "WaterLevel"});
			tag("Appearance",
				{"LushColor",
				 "DryColor",
				 "MossColor",
				 "ColdColor",
				 "Wind",
				 "Bend",
				 "BendStrength",
				 "TrailSeconds"});
			tag("Rendering", {"ViewDistance", "GroundDistance", "FarDistance", "DetailScale", "CrownShade"});
			tag("Behavior", {"Enabled", "Collide", "Clearings"});

			const ClassId species = Classes::Register(
				"VegetationSpecies", instance, std::array{Components::Of<VegetationSpecies>()}
			);
			Classes::Computed(species, TextProperty<VegetationSpecies, &VegetationSpecies::Recipe>("Recipe"));
			(void)Classes::SetPropertiesTag(species, "Recipe", core::Name("Vegetation"));
			Classes::Document(species, SPECIES_DOCS);

			// What streaming makes: minted by each machine for itself, never saved,
			// sent or offered to an author.
			const auto local =
				[](std::string_view name, ClassId parent, std::span<const ecs::ComponentId> components) {
					const ClassId made = Classes::Register(name, parent, components);
					Classes::SetCreatable(made, false);
					Classes::SetStudioVisible(made, false);
					Classes::SetRuntimeLocal(made, true);
				};
			const ecs::ComponentId row = Components::Of<VegetationRow>();
			local("VegetationMesh", instance, std::array{Components::Of<scene::EditableMesh>(), row});
			local("VegetationKind", scene::FoliageSpeciesClass(), std::array{row});
			local("VegetationField", scene::FoliageFieldClass(), std::array{row});
			local(
				"VegetationTrunk",
				Classes::Find(core::Name("Part")),
				std::array{Components::Of<scene::HostDerived>(), row}
			);
			return {layer, species};
		}

		const Registered &Tree() {
			static const Registered registered = RegisterTree();
			return registered;
		}
	}

	void RegisterVegetationComponents() {
		static const bool registered = [] {
			scene::RegisterSceneComponents();
			// A recipe is up to 64 KiB and a list of clearings 16, so both cross a
			// link in pieces.
			constexpr auto SPECIES_BYTES = static_cast<uint32_t>(MAXIMUM_RECIPE_BYTES + 16);
			constexpr auto LAYER_BYTES = static_cast<uint32_t>(MAXIMUM_RECIPE_BYTES + 1024);
			constexpr auto CLEARING_BYTES = static_cast<uint32_t>(MAXIMUM_CLEARINGS * 16 + 4);
			Components::Register<VegetationLayer>(
				"vegetation.VegetationLayer", WriteLayers, ReadLayers, LAYER_BYTES
			);
			Components::Register<VegetationClearings>(
				"vegetation.VegetationClearings", WriteClearings, ReadClearings, CLEARING_BYTES
			);
			Components::Register<VegetationSpecies>(
				"vegetation.VegetationSpecies", WriteSpeciesRows, ReadSpeciesRows, SPECIES_BYTES
			);
			RegisterDerived<VegetationRow>("vegetation.VegetationRow");
			RegisterDerived<VegetationOnlookers>("vegetation.VegetationOnlookers");
			RegisterDerived<VegetationState>("vegetation.VegetationState");
			RegisterDerived<VegetationLog>("vegetation.VegetationLog");
			Components::Document(COMPONENT_DOCS);
			(void)world::RegisterOriginShift("vegetation", ShiftVegetation);
			(void)world::RegisterOriginPlace(
				core::Name("vegetation.VegetationClearings"), [](void *value, const core::Vector3 &delta) {
					for (VegetationClearing &clearing : static_cast<VegetationClearings *>(value)->Spheres)
						clearing.Centre = clearing.Centre + delta;
				}
			);
			return true;
		}();
		(void)registered;
	}

	void ClampLayer(VegetationLayer &layer) {
		static const VegetationLayer DEFAULTS;
		for (const LayerNumber &number : LAYER_NUMBERS) {
			float &value = layer.*number.Member;
			value =
				std::isfinite(value) ? std::clamp(value, number.Low, number.High) : DEFAULTS.*number.Member;
		}
		for (const auto member : LAYER_COLOURS) {
			const core::Color3 &colour = layer.*member;
			if (!std::isfinite(colour.R) || !std::isfinite(colour.G) || !std::isfinite(colour.B))
				layer.*member = DEFAULTS.*member;
		}
	}

	void RegisterVegetationClasses() {
		(void)Tree();
	}

	ecs::ClassId VegetationLayerClass() {
		return Tree().Layer;
	}

	ecs::ClassId VegetationSpeciesClass() {
		return Tree().Species;
	}
}
