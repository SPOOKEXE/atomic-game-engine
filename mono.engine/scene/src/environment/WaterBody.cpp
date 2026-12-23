#include "../PropertyTags.hpp"
#include "../deform/EnumField.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/environment/WaterBody.hpp>

#include <array>
#include <string_view>

namespace engine::scene {
	namespace {
		const core::Name &WaterShapeEnum() {
			static const core::Name name("WaterShape");
			return name;
		}

		const core::Name &WaterWaveModelEnum() {
			static const core::Name name("WaterWaveModel");
			return name;
		}

		void RegisterBodyProperties(ecs::ClassId body) {
			using Classes = ecs::Classes;
			Classes::Computed(
				body, deform_detail::EnumField<WaterBody, &WaterBody::Shape, WaterShapeEnum>("Shape")
			);
			Classes::Property<&WaterBody::Size>(body, "Size");
			Classes::Property<&WaterBody::Flow>(body, "Flow");
			Classes::ClampedProperty<&WaterBody::Level, -10000.0f, 10000.0f>(body, "Level");
			Classes::ClampedProperty<&WaterBody::Density, 0.01f, 20000.0f>(body, "Density");
			Classes::ClampedProperty<&WaterBody::FormDrag, 0.0f, 10.0f>(body, "FormDrag");
			Classes::ClampedProperty<&WaterBody::LinearDrag, 0.0f, 100.0f>(body, "LinearDrag");
			Classes::ClampedProperty<&WaterBody::AngularDrag, 0.0f, 100.0f>(body, "AngularDrag");
			Classes::ClampedProperty<&WaterBody::ShoreFade, 0.0f, 10000.0f>(body, "ShoreFade");
			Classes::Property<&WaterBody::Enabled>(body, "Enabled");

			Classes::Computed(
				body,
				deform_detail::EnumField<WaterWaves, &WaterWaves::Model, WaterWaveModelEnum>("WaveModel")
			);
			Classes::ClampedProperty<&WaterWaves::Height, 0.0f, 40.0f>(body, "WaveHeight");
			Classes::ClampedProperty<&WaterWaves::Length, 0.25f, 2000.0f>(body, "WaveLength");
			Classes::ClampedProperty<&WaterWaves::Direction, -360.0f, 360.0f>(body, "WaveDirection");
			Classes::ClampedProperty<&WaterWaves::Spread, 0.0f, 180.0f>(body, "WaveSpread");
			Classes::ClampedProperty<&WaterWaves::Steepness, 0.0f, 1.0f>(body, "WaveSteepness");
			Classes::Property<&WaterWaves::Count>(body, "WaveCount");
			Classes::Property<&WaterWaves::Seed>(body, "WaveSeed");
			Classes::ClampedProperty<&WaterWaves::WindSpeed, 0.0f, 100.0f>(body, "WindSpeed");
			Classes::ClampedProperty<&WaterWaves::WindInfluence, 0.0f, 10.0f>(body, "WindInfluence");
			Classes::ClampedProperty<&WaterWaves::Fetch, 0.01f, 2000.0f>(body, "Fetch");

			Classes::Property<&WaterBalance::Dynamic>(body, "DynamicLevel");
			Classes::ClampedProperty<&WaterBalance::Catchment, 0.0f, 1.0e10f>(body, "Catchment");
			Classes::ClampedProperty<&WaterBalance::Inflow, -1.0e6f, 1.0e6f>(body, "Inflow");
			Classes::ClampedProperty<&WaterBalance::Evaporation, 0.0f, 1000.0f>(body, "Evaporation");
			Classes::ClampedProperty<&WaterBalance::OverflowLevel, -10000.0f, 10000.0f>(
				body, "OverflowLevel"
			);
			Classes::ClampedProperty<&WaterBalance::LowestLevel, -10000.0f, 10000.0f>(body, "LowestLevel");

			Classes::ClampedProperty<&WaterCells::CellSize, 0.05f, 100.0f>(body, "CellSize");
			Classes::ClampedProperty<&WaterCells::Headroom, 0.0f, 10000.0f>(body, "Headroom");
			Classes::ClampedProperty<&WaterCells::Roughness, 0.0f, 1.0f>(body, "BedRoughness");
			Classes::ClampedProperty<&WaterCells::Calming, 0.0f, 10.0f>(body, "Calming");
			Classes::ClampedProperty<&WaterCells::Soak, 0.0f, 100000.0f>(body, "Soak");
			Classes::ClampedProperty<&WaterCells::RainScale, 0.0f, 1000.0f>(body, "RainScale");
			Classes::Property<&WaterCells::OpenEdges>(body, "OpenEdges");
			Classes::Property<&WaterCells::Filled>(body, "Filled");

			Classes::Property<&WaterAppearance::Colour>(body, "Color");
			Classes::Property<&WaterAppearance::Absorption>(body, "Absorption");
			Classes::Property<&WaterAppearance::FoamColour>(body, "FoamColor");
			Classes::ClampedProperty<&WaterAppearance::Turbidity, 0.0f, 1.0f>(body, "Turbidity");
			Classes::ClampedProperty<&WaterAppearance::Foam, 0.0f, 2.0f>(body, "Foam");
			Classes::ClampedProperty<&WaterAppearance::ShoreFoamDepth, 0.0f, 100.0f>(body, "ShoreFoamDepth");
			Classes::ClampedProperty<&WaterAppearance::Refraction, 0.0f, 1.0f>(body, "Refraction");
			Classes::ClampedProperty<&WaterAppearance::Roughness, 0.0f, 1.0f>(body, "Roughness");
			Classes::ClampedProperty<&WaterAppearance::Ripples, 0.0f, 2.0f>(body, "Ripples");
			Classes::ClampedProperty<&WaterAppearance::WetShore, 0.0f, 10.0f>(body, "WetShore");
		}

		void TagBodyProperties(ecs::ClassId body) {
			TagDeclaredProperties(body, core::Name("Water"));
			for (const std::string_view property : {"Shape", "Size", "ShoreFade"})
				TagProperty(body, property, "Geometry");
			for (const std::string_view property : {"Density", "FormDrag", "LinearDrag", "AngularDrag"})
				TagProperty(body, property, "Physics");
			for (const std::string_view property :
				 {"Color",
				  "Absorption",
				  "FoamColor",
				  "Turbidity",
				  "Foam",
				  "ShoreFoamDepth",
				  "Refraction",
				  "Roughness",
				  "Ripples",
				  "WetShore"})
				TagProperty(body, property, "Rendering");
			for (const std::string_view property :
				 {"CellSize",
				  "Headroom",
				  "BedRoughness",
				  "Calming",
				  "Soak",
				  "RainScale",
				  "OpenEdges",
				  "Filled"})
				TagProperty(body, property, "Simulation");
			TagProperty(body, "Enabled", "Behavior");
		}

		constexpr ecs::PropertyDoc WATER_BODY_PROPERTY_DOCS[] = {
			{"Shape",
			 "What the surface covers: everywhere, a rectangle or ellipse of Size, a river through the "
			 "WaterPoint children, or whatever runs through a simulated box of Size."},
			{"Size", "Metres across (X, Z) and from the surface at rest down to the bed (Y)."},
			{"Flow", "Current in metres per second, in world axes; a river adds it to its own flow."},
			{"Level",
			 "Metres the surface stands above Position. Rain and inflow move it when DynamicLevel is on."},
			{"Density", "Kilograms per cubic metre: 1000 for fresh water, 1025 for the sea."},
			{"FormDrag", "Drag coefficient against a moving body's frontal area; a box is near 1."},
			{"LinearDrag", "Share of a submerged body's relative speed lost per second at any speed."},
			{"AngularDrag", "Share of a submerged body's spin lost per second."},
			{"ShoreFade", "Metres over which waves fade out toward the edge."},
			{"Enabled", "Whether the water exists, for physics and for the picture."},
			{"WaveModel",
			 "Calm is flat, Swell is one authored wave train, WindSea follows the weather's wind."},
			{"WaveHeight", "Metres from trough to crest of the highest third of a Swell's waves."},
			{"WaveLength", "Metres between crests of the longest wave."},
			{"WaveDirection", "The way the waves travel, in degrees from +X toward +Z."},
			{"WaveSpread", "Degrees either side of WaveDirection the waves spread over."},
			{"WaveSteepness", "0 is a rounded surface, 1 crests as sharp as water holds."},
			{"WaveCount", "Waves summed, 1 to 16."},
			{"WaveSeed", "Seed of the waves' directions and phases."},
			{"WindSpeed", "Metres per second that raise a WindSea where there is no weather."},
			{"WindInfluence", "Multiplies the weather's wind before a WindSea reads it."},
			{"Fetch", "Kilometres of open water the wind has blown over."},
			{"DynamicLevel", "Whether rain, Inflow, Evaporation and overflow move Level."},
			{"Catchment", "Square metres of land whose rain drains into the water."},
			{"Inflow", "Cubic metres a second from springs, less what is drawn off."},
			{"Evaporation", "Millimetres an hour lost to dry air at 20 degrees Celsius."},
			{"OverflowLevel", "The highest Level; water above it runs off."},
			{"LowestLevel", "The lowest Level the water dries to."},
			{"CellSize", "Simulated: metres along the side of a cell; at most 256 cells a side are made."},
			{"Headroom", "Simulated: metres above Position the ground is looked for from."},
			{"BedRoughness", "Simulated: Manning's number of the ground, 0.012 concrete to 0.1 a wood."},
			{"Calming", "Simulated: share of the water's speed lost a second to eddies."},
			{"Soak", "Simulated: millimetres an hour the wet ground drinks."},
			{"RainScale", "Simulated: multiplies the weather's rain on the box."},
			{"OpenEdges", "Simulated: whether water runs off at the sides of the box, or meets a wall."},
			{"Filled", "Simulated: whether the box starts full of water up to Level."},
			{"Color", "Light scattered back out of deep water."},
			{"Absorption", "Share of red, green and blue lost per metre of water crossed."},
			{"FoamColor", "Colour of the foam."},
			{"Turbidity", "How much of Color a metre of water adds, 0 clear to 1 murky."},
			{"Foam", "Foam at shores, crests, rapids and round moving bodies, 0 to 2."},
			{"ShoreFoamDepth", "Metres of water over the bed that still foam at the shore."},
			{"Refraction", "How far the bed shifts with the surface, 0 to 1."},
			{"Roughness", "Width of the sun's glitter, 0 mirror to 1 matt."},
			{"Ripples", "Strength of the ripples too small to be waves, 0 to 2."},
			{"WetShore", "Metres above the water line the shore stays wet."},
		};
	}

	void RegisterWaterComponents() {
		// Every field is a number or an enum with named padding, so the object
		// representation is the format.
		ecs::Components::Register<WaterBody>("scene.WaterBody");
		ecs::Components::Register<WaterWaves>("scene.WaterWaves");
		ecs::Components::Register<WaterBalance>("scene.WaterBalance");
		ecs::Components::Register<WaterLedger>("scene.WaterLedger");
		ecs::Components::Register<WaterAppearance>("scene.WaterAppearance");
		ecs::Components::Register<WaterPoint>("scene.WaterPoint");
		ecs::Components::Register<Buoyancy>("scene.Buoyancy");
		ecs::Components::Register<WaterCells>("scene.WaterCells");
		ecs::Components::Register<WaterSource>("scene.WaterSource");
		ecs::Components::Register<WaterTile>("scene.WaterTile");
	}

	void RegisterWaterClasses(ecs::ClassId pvInstance, ecs::ClassId instance) {
		ecs::EnumTable::Register(
			WaterShapeEnum().Text(),
			std::array<std::string_view, 5>{"Ocean", "Rectangle", "Ellipse", "River", "Simulated"}
		);
		ecs::EnumTable::Register(
			WaterWaveModelEnum().Text(), std::array<std::string_view, 3>{"Calm", "Swell", "WindSea"}
		);
		const std::array components{
			ecs::Components::Of<WaterBody>(),
			ecs::Components::Of<WaterWaves>(),
			ecs::Components::Of<WaterBalance>(),
			ecs::Components::Of<WaterLedger>(),
			ecs::Components::Of<WaterAppearance>(),
			ecs::Components::Of<WaterCells>(),
		};
		const ecs::ClassId body = ecs::Classes::Register("WaterBody", pvInstance, components);
		RegisterBodyProperties(body);
		TagBodyProperties(body);
		ecs::Classes::Document(body, WATER_BODY_PROPERTY_DOCS);

		const ecs::ClassId point =
			ecs::Classes::Register("WaterPoint", pvInstance, std::array{ecs::Components::Of<WaterPoint>()});
		ecs::Classes::ClampedProperty<&WaterPoint::Width, 0.1f, 10000.0f>(point, "Width");
		ecs::Classes::ClampedProperty<&WaterPoint::Depth, 0.01f, 1000.0f>(point, "Depth");
		ecs::Classes::ClampedProperty<&WaterPoint::Speed, -50.0f, 50.0f>(point, "Speed");
		TagDeclaredProperties(point, core::Name("Water"));
		constexpr ecs::PropertyDoc POINT_DOCS[] = {
			{"Width", "Metres from bank to bank here."},
			{"Depth", "Metres of water here at Level zero."},
			{"Speed", "Metres per second along the channel, toward the next point."},
		};
		ecs::Classes::Document(point, POINT_DOCS);

		const ecs::ClassId source =
			ecs::Classes::Register("WaterSource", pvInstance, std::array{ecs::Components::Of<WaterSource>()});
		ecs::Classes::ClampedProperty<&WaterSource::Rate, -1.0e6f, 1.0e6f>(source, "Rate");
		ecs::Classes::ClampedProperty<&WaterSource::Radius, 0.0f, 10000.0f>(source, "Radius");
		ecs::Classes::Property<&WaterSource::Enabled>(source, "Enabled");
		TagDeclaredProperties(source, core::Name("Water"));
		TagProperty(source, "Enabled", "Behavior");
		constexpr ecs::PropertyDoc SOURCE_DOCS[] = {
			{"Rate", "Cubic metres a second let in; below zero they are drawn off."},
			{"Radius", "Metres the water is spread over."},
			{"Enabled", "Whether it runs."},
		};
		ecs::Classes::Document(source, SOURCE_DOCS);

		// Made by the water step, so no menu and no script offers one.
		const ecs::ClassId tile =
			ecs::Classes::Register("WaterTile", instance, std::array{ecs::Components::Of<WaterTile>()});
		ecs::Classes::SetCreatable(tile, false);

		const ecs::ClassId buoyancy =
			ecs::Classes::Register("Buoyancy", instance, std::array{ecs::Components::Of<Buoyancy>()});
		ecs::Classes::ClampedProperty<&Buoyancy::VolumeScale, 0.0f, 1000.0f>(buoyancy, "VolumeScale");
		ecs::Classes::ClampedProperty<&Buoyancy::DragScale, 0.0f, 1000.0f>(buoyancy, "DragScale");
		ecs::Classes::Property<&Buoyancy::Enabled>(buoyancy, "Enabled");
		TagDeclaredProperties(buoyancy, core::Name("Physics"));
		TagProperty(buoyancy, "Enabled", "Behavior");
		constexpr ecs::PropertyDoc BUOYANCY_DOCS[] = {
			{"VolumeScale", "Multiplies the volume of water the parent part pushes aside."},
			{"DragScale", "Multiplies the water's drag on the parent part."},
			{"Enabled", "Off, water passes through the parent part."},
		};
		ecs::Classes::Document(buoyancy, BUOYANCY_DOCS);
	}

	ecs::ClassId WaterBodyClass() {
		EnsureClassTree();
		static const ecs::ClassId klass = ecs::Classes::Find(core::Name("WaterBody"));
		return klass;
	}

	ecs::ClassId WaterPointClass() {
		EnsureClassTree();
		static const ecs::ClassId klass = ecs::Classes::Find(core::Name("WaterPoint"));
		return klass;
	}

	ecs::ClassId WaterSourceClass() {
		EnsureClassTree();
		static const ecs::ClassId klass = ecs::Classes::Find(core::Name("WaterSource"));
		return klass;
	}

	ecs::ClassId WaterTileClass() {
		EnsureClassTree();
		static const ecs::ClassId klass = ecs::Classes::Find(core::Name("WaterTile"));
		return klass;
	}

	ecs::ClassId BuoyancyClass() {
		EnsureClassTree();
		static const ecs::ClassId klass = ecs::Classes::Find(core::Name("Buoyancy"));
		return klass;
	}
}
