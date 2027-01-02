#include "../PropertyTags.hpp"
#include "../deform/EnumField.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/environment/WaterBody.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>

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

		template <class T> struct RowOf;
		template <class Component, class Value> struct RowOf<Value Component::*> {
			using Row = Component;
			using Type = Value;
		};

		// One field of a water component: what a script may write in it and what a
		// file or another machine may. `Range` is the lowest and the highest value
		// of a `float`. A field without a name is no property.
		template <auto Member, ecs::Bound... Range> struct Field {
			using Row = typename RowOf<decltype(Member)>::Row;
			using Value = typename RowOf<decltype(Member)>::Type;

			std::string_view Name;

			void Declare(ecs::ClassId owner) const {
				if (Name.empty()) return;
				if constexpr (sizeof...(Range) == 0)
					ecs::Classes::Property<Member>(owner, Name);
				else
					ecs::Classes::ClampedProperty<Member, Range...>(owner, Name);
			}

			// Puts what was read back in range, as the setter does. False for what
			// is no number.
			static bool Settle(Row &row) {
				Value &value = row.*Member;
				if constexpr (sizeof...(Range) == 2) {
					constexpr std::array<ecs::Bound, 2> ENDS{Range...};
					if (std::isnan(value)) return false;
					value = std::clamp(value, ENDS[0].Value(), ENDS[1].Value());
				} else if constexpr (std::is_floating_point_v<Value>) {
					return std::isfinite(value);
				} else if constexpr (std::is_same_v<Value, core::Vector3>) {
					return std::isfinite(value.X) && std::isfinite(value.Y) && std::isfinite(value.Z);
				} else if constexpr (std::is_same_v<Value, core::Color3>) {
					return std::isfinite(value.R) && std::isfinite(value.G) && std::isfinite(value.B);
				} else if constexpr (std::is_same_v<Value, bool>) {
					uint8_t byte = 0;
					std::memcpy(&byte, &value, 1);
					return byte <= 1;
				}
				return true;
			}
		};

		// The same for a field that is an enum, whose last member is `Last`.
		template <auto Member, const core::Name &(*EnumName)(), auto Last> struct EnumOf {
			using Row = typename RowOf<decltype(Member)>::Row;

			std::string_view Name;

			void Declare(ecs::ClassId owner) const {
				ecs::Classes::Computed(owner, deform_detail::EnumField<Row, Member, EnumName>(Name));
			}

			static bool Settle(Row &row) {
				return row.*Member <= Last;
			}
		};

		// Every field of each component a file or another machine may bring.
		//@{
		constexpr std::tuple BODY_FIELDS{
			EnumOf<&WaterBody::Shape, WaterShapeEnum, WaterShape::Box>{"Shape"},
			Field<&WaterBody::Size>{"Size"},
			Field<&WaterBody::Flow>{"Flow"},
			Field<&WaterBody::Level, -10000.0f, 10000.0f>{"Level"},
			Field<&WaterBody::Displaced, 0.0f, 10000.0f>{},
			Field<&WaterBody::Density, 0.01f, 20000.0f>{"Density"},
			Field<&WaterBody::FormDrag, 0.0f, 10.0f>{"FormDrag"},
			Field<&WaterBody::LinearDrag, 0.0f, 100.0f>{"LinearDrag"},
			Field<&WaterBody::AngularDrag, 0.0f, 100.0f>{"AngularDrag"},
			Field<&WaterBody::ShoreFade, 0.0f, 10000.0f>{"ShoreFade"},
			Field<&WaterBody::Enabled>{"Enabled"},
			Field<&WaterBody::ShoreWaves>{"ShoreWaves"},
			Field<&WaterBody::ShoreFollowsViewer>{"ShoreFollowsViewer"},
		};
		constexpr std::tuple WAVE_FIELDS{
			EnumOf<&WaterWaves::Model, WaterWaveModelEnum, WaterWaveModel::WindSea>{"WaveModel"},
			Field<&WaterWaves::Height, 0.0f, 40.0f>{"WaveHeight"},
			Field<&WaterWaves::Length, 0.25f, 2000.0f>{"WaveLength"},
			Field<&WaterWaves::Direction, -360.0f, 360.0f>{"WaveDirection"},
			Field<&WaterWaves::Spread, 0.0f, 180.0f>{"WaveSpread"},
			Field<&WaterWaves::Steepness, 0.0f, 1.0f>{"WaveSteepness"},
			Field<&WaterWaves::Count>{"WaveCount"},
			Field<&WaterWaves::Seed>{"WaveSeed"},
			Field<&WaterWaves::WindSpeed, 0.0f, 100.0f>{"WindSpeed"},
			Field<&WaterWaves::WindInfluence, 0.0f, 10.0f>{"WindInfluence"},
			Field<&WaterWaves::Fetch, 0.01f, 2000.0f>{"Fetch"},
		};
		constexpr std::tuple BALANCE_FIELDS{
			Field<&WaterBalance::Dynamic>{"DynamicLevel"},
			Field<&WaterBalance::Catchment, 0.0f, 1.0e10f>{"Catchment"},
			Field<&WaterBalance::Inflow, -1.0e6f, 1.0e6f>{"Inflow"},
			Field<&WaterBalance::Evaporation, 0.0f, 1000.0f>{"Evaporation"},
			Field<&WaterBalance::OverflowLevel, -10000.0f, 10000.0f>{"OverflowLevel"},
			Field<&WaterBalance::LowestLevel, -10000.0f, 10000.0f>{"LowestLevel"},
		};
		constexpr std::tuple LEDGER_FIELDS{Field<&WaterLedger::PendingMetres>{}};
		constexpr std::tuple CELLS_FIELDS{
			Field<&WaterCells::CellSize, 0.05f, 100.0f>{"CellSize"},
			Field<&WaterCells::Headroom, 0.0f, 10000.0f>{"Headroom"},
			Field<&WaterCells::Roughness, 0.0f, 1.0f>{"BedRoughness"},
			Field<&WaterCells::Calming, 0.0f, 10.0f>{"Calming"},
			Field<&WaterCells::Soak, 0.0f, 100000.0f>{"Soak"},
			Field<&WaterCells::RainScale, 0.0f, 1000.0f>{"RainScale"},
			Field<&WaterCells::OpenEdges>{"OpenEdges"},
			Field<&WaterCells::Filled>{"Filled"},
		};
		constexpr std::tuple APPEARANCE_FIELDS{
			Field<&WaterAppearance::Colour>{"Color"},
			Field<&WaterAppearance::Absorption>{"Absorption"},
			Field<&WaterAppearance::FoamColour>{"FoamColor"},
			Field<&WaterAppearance::Turbidity, 0.0f, 1.0f>{"Turbidity"},
			Field<&WaterAppearance::Foam, 0.0f, 2.0f>{"Foam"},
			Field<&WaterAppearance::ShoreFoamDepth, 0.0f, 100.0f>{"ShoreFoamDepth"},
			Field<&WaterAppearance::Refraction, 0.0f, 1.0f>{"Refraction"},
			Field<&WaterAppearance::Roughness, 0.0f, 1.0f>{"Roughness"},
			Field<&WaterAppearance::Ripples, 0.0f, 2.0f>{"Ripples"},
			Field<&WaterAppearance::WetShore, 0.0f, 10.0f>{"WetShore"},
			Field<&WaterAppearance::Spray, 0.0f, 2.0f>{"Spray"},
			Field<&WaterAppearance::ShoreShine, 0.0f, 2.0f>{"ShoreShine"},
			Field<&WaterAppearance::ShoreDryTime, 1.0f, 86400.0f>{"ShoreDryTime"},
			Field<&WaterAppearance::Caustics, 0.0f, 2.0f>{"Caustics"},
		};
		constexpr std::tuple CAUSTICS_FIELDS{
			Field<&WaterCaustics::Size, 0.1f, 1000.0f>{"CausticsSize"},
			Field<&WaterCaustics::Speed, -20.0f, 20.0f>{"CausticsSpeed"},
			Field<&WaterCaustics::Lines, 0.0f, 1.0f>{"CausticsLines"},
		};
		constexpr std::tuple POINT_FIELDS{
			Field<&WaterPoint::Width, 0.1f, 10000.0f>{"Width"},
			Field<&WaterPoint::Depth, 0.01f, 1000.0f>{"Depth"},
			Field<&WaterPoint::Speed, -50.0f, 50.0f>{"Speed"},
		};
		constexpr std::tuple SOURCE_FIELDS{
			Field<&WaterSource::Rate, -1.0e6f, 1.0e6f>{"Rate"},
			Field<&WaterSource::Radius, 0.0f, 10000.0f>{"Radius"},
			Field<&WaterSource::Enabled>{"Enabled"},
		};
		constexpr std::tuple BUOYANCY_FIELDS{
			Field<&Buoyancy::VolumeScale, 0.0f, 1000.0f>{"VolumeScale"},
			Field<&Buoyancy::DragScale, 0.0f, 1000.0f>{"DragScale"},
			Field<&Buoyancy::Enabled>{"Enabled"},
		};
		//@}

		template <class... Fields>
		void DeclareFields(ecs::ClassId owner, const std::tuple<Fields...> &fields) {
			std::apply([&](const Fields &...field) { (field.Declare(owner), ...); }, fields);
		}

		// Starts the rows of a component that has grown. The first word of an older row is a
		// number, which is never this one.
		constexpr uint32_t GROWN_ROW_MARK = 0xFFFFFFFEu;

		// Registers a component whose object is its format, every field being a
		// number or an enum with named padding. What is read keeps to `ROW_FIELDS`:
		// a NaN level would take the lake off every machine it was sent to.
		//
		// @tparam ONCE Bytes of a row before the component grew, or none if it never did. An
		//              older row has the defaults for what came after them.
		template <class T, const auto &ROW_FIELDS, size_t ONCE = 0> void RegisterRow(const char *name) {
			static_assert(std::is_trivially_copyable_v<T>);
			ecs::Components::Register<T>(
				name,
				[](core::ByteWriter &writer, const void *source, size_t count) {
					if constexpr (ONCE > 0) {
						for (const T &row : std::span(static_cast<const T *>(source), count)) {
							writer.WriteUInt32(GROWN_ROW_MARK);
							writer.WriteRaw(&row, sizeof(T));
						}
					} else {
						writer.WriteRaw(source, count * sizeof(T));
					}
				},
				[](core::ByteReader &reader, void *destination, size_t count) {
					auto *rows = static_cast<T *>(destination);
					if constexpr (ONCE > 0) {
						for (T &row : std::span(rows, count)) {
							row = T{};
							auto *bytes = reinterpret_cast<std::byte *>(&row);
							const uint32_t first = reader.ReadUInt32();
							if (first == GROWN_ROW_MARK) {
								(void)reader.ReadRaw(bytes, sizeof(T));
							} else {
								std::memcpy(bytes, &first, sizeof(first));
								(void)reader.ReadRaw(bytes + sizeof(first), ONCE - sizeof(first));
							}
						}
						if (reader.Failed()) return;
					} else if (!reader.ReadRaw(rows, count * sizeof(T))) {
						return;
					}
					for (T &row : std::span(rows, count)) {
						const bool settled = std::apply(
							[&](const auto &...field) { return (field.Settle(row) && ...); }, ROW_FIELDS
						);
						if (settled) continue;
						std::fill_n(rows, count, T{});
						reader.Fail();
						return;
					}
				}
			);
		}

		void RegisterBodyProperties(ecs::ClassId body) {
			DeclareFields(body, BODY_FIELDS);
			DeclareFields(body, WAVE_FIELDS);
			DeclareFields(body, BALANCE_FIELDS);
			DeclareFields(body, CELLS_FIELDS);
			DeclareFields(body, APPEARANCE_FIELDS);
			ecs::Classes::Property<&WaterCaustics::Map>(body, "CausticsMap");
			DeclareFields(body, CAUSTICS_FIELDS);
		}

		void TagBodyProperties(ecs::ClassId body) {
			TagDeclaredProperties(body, core::Name("Water"));
			for (const std::string_view property : {"Shape", "Size", "ShoreFade"})
				TagProperty(body, property, "Geometry");
			for (const std::string_view property : {"ShoreWaves", "ShoreFollowsViewer"})
				TagProperty(body, property, "Simulation");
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
				  "WetShore",
				  "Spray",
				  "ShoreShine",
				  "ShoreDryTime",
				  "Caustics",
				  "CausticsMap",
				  "CausticsSize",
				  "CausticsSpeed",
				  "CausticsLines"})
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
			 "WaterPoint children, whatever runs through a simulated box of Size, the rivers and ponds "
			 "that the terrain's RiverCatchment makes, or a box of Size round Position with sides and a "
			 "bottom of its own."},
			{"Size",
			 "Metres across (X, Z) and from the surface at rest down to the bed (Y). An Ocean has no end: "
			 "X and Z are where its ShoreWaves look for a shore. A Box is Size high about Position."},
			{"Flow", "Current in metres per second, in world axes; a river adds it to its own flow."},
			{"Level",
			 "Metres the surface stands above Position. Rain and inflow move it when DynamicLevel is on."},
			{"Density", "Kilograms per cubic metre: 1000 for fresh water, 1025 for the sea."},
			{"FormDrag", "Drag coefficient against a moving body's frontal area; a box is near 1."},
			{"LinearDrag", "Share of a submerged body's relative speed lost per second at any speed."},
			{"AngularDrag", "Share of a submerged body's spin lost per second."},
			{"ShoreFade", "Metres over which waves fade out toward the edge."},
			{"Enabled", "Whether the water exists, for physics and for the picture."},
			{"ShoreWaves",
			 "Ocean: whether the ground in a box of Size bends, slows and breaks the waves, and they run up "
			 "the shore."},
			{"ShoreFollowsViewer",
			 "Ocean with ShoreWaves: whether that box moves along with the camera, for a coast longer than "
			 "one box. A server's goes along with one of its players."},
			{"WaveModel",
			 "Calm is flat, Swell is one authored wave train, WindSea follows the weather's wind."},
			{"WaveHeight", "Metres from trough to crest of the highest third of a Swell's waves."},
			{"WaveLength", "Metres between crests of the longest wave."},
			{"WaveDirection", "The way the waves travel, in degrees from +X toward +Z."},
			{"WaveSpread",
			 "Degrees either side of WaveDirection a Swell fans out over. Few make straight rows, and over "
			 "45 bring waves to the ShoreWaves of every coast."},
			{"WaveSteepness", "0 is a rounded surface, 1 crests as sharp as water holds."},
			{"WaveCount",
			 "Waves summed, 1 to 16. Fewer cost less for many floating bodies, more look less regular."},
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
			{"CellSize",
			 "Simulated and ShoreWaves: metres along the side of a cell; at most 256 cells a side are made, "
			 "and "
			 "512 for a shore."},
			{"Headroom", "Simulated and ShoreWaves: metres above Position the ground is looked for from."},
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
			{"ShoreFoamDepth",
			 "The most metres of water over the bed that foam at a shore. Less where waves and current are "
			 "too small to wash up that far."},
			{"Refraction", "How far the bed shifts with the surface, 0 to 1."},
			{"Roughness", "Width of the sun's glitter, 0 mirror to 1 matt."},
			{"Ripples", "Strength of the ripples too small to be waves, 0 to 2."},
			{"WetShore", "Metres above the water line the shore stays wet."},
			{"Spray",
			 "Drops and mist at the foot of a River's falls, and where the waves of an Ocean with ShoreWaves "
			 "strike steep ground, 0 for none to 2."},
			{"ShoreShine",
			 "How much of the sun and the sky sand mirrors that waves have just wetted, 0 dull to 2. It "
			 "fades "
			 "as the sand dries."},
			{"ShoreDryTime", "Seconds until ground is dry that waves have wetted."},
			{"Caustics", "The net of light the waves focus on what lies under them, 0 none to 2."},
			{"CausticsMap",
			 "A picture that repeats, or an Image Composer output, to use for that light in place of the "
			 "net. "
			 "White is most light."},
			{"CausticsSize", "Metres one copy of CausticsMap covers."},
			{"CausticsSpeed",
			 "Metres a second CausticsMap moves, the way the waves of a Swell run. Its left to right "
			 "is that way."},
			{"CausticsLines",
			 "How far bright lines under the crests of the body's own waves take the place of the net or "
			 "the picture, 0 to 1. A Calm body has none."},
		};
	}

	void RegisterWaterComponents() {
		RegisterRow<WaterBody, BODY_FIELDS>("scene.WaterBody");
		RegisterRow<WaterWaves, WAVE_FIELDS>("scene.WaterWaves");
		RegisterRow<WaterBalance, BALANCE_FIELDS>("scene.WaterBalance");
		RegisterRow<WaterLedger, LEDGER_FIELDS>("scene.WaterLedger");
		RegisterRow<WaterAppearance, APPEARANCE_FIELDS, offsetof(WaterAppearance, ShoreShine)>(
			"scene.WaterAppearance"
		);
		RegisterRow<WaterPoint, POINT_FIELDS>("scene.WaterPoint");
		RegisterRow<Buoyancy, BUOYANCY_FIELDS>("scene.Buoyancy");
		RegisterRow<WaterCells, CELLS_FIELDS>("scene.WaterCells");
		RegisterRow<WaterSource, SOURCE_FIELDS>("scene.WaterSource");
		// Every byte of a tile is a depth, and the water step checks its place.
		ecs::Components::Register<WaterTile>("scene.WaterTile");
		ecs::Components::Register<WaterShore>("scene.WaterShore");
	}

	void RegisterWaterCaustics() {
		// By hand, since a name is another number in each process.
		ecs::Components::Register<WaterCaustics>(
			"scene.WaterCaustics",
			[](core::ByteWriter &writer, const void *source, size_t count) {
				for (const WaterCaustics &row :
					 std::span(static_cast<const WaterCaustics *>(source), count)) {
					writer.WriteName(row.Map);
					writer.WriteFloat(row.Size);
					writer.WriteFloat(row.Speed);
					writer.WriteFloat(row.Lines);
				}
			},
			[](core::ByteReader &reader, void *destination, size_t count) {
				for (WaterCaustics &row : std::span(static_cast<WaterCaustics *>(destination), count)) {
					row.Map = reader.ReadName();
					row.Size = reader.ReadFloat();
					row.Speed = reader.ReadFloat();
					row.Lines = reader.ReadFloat();
					const bool settled = std::apply(
						[&](const auto &...field) { return (field.Settle(row) && ...); }, CAUSTICS_FIELDS
					);
					if (settled) continue;
					row = {};
					reader.Fail();
				}
			}
		);
	}

	void RegisterWaterClasses(ecs::ClassId pvInstance, ecs::ClassId instance) {
		ecs::EnumTable::Register(
			WaterShapeEnum().Text(),
			std::array<std::string_view, 7>{
				"Ocean", "Rectangle", "Ellipse", "River", "Simulated", "Terrain", "Box"
			}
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
			ecs::Components::Of<WaterCaustics>(),
		};
		const ecs::ClassId body = ecs::Classes::Register("WaterBody", pvInstance, components);
		RegisterBodyProperties(body);
		TagBodyProperties(body);
		ecs::Classes::Document(body, WATER_BODY_PROPERTY_DOCS);

		const ecs::ClassId point =
			ecs::Classes::Register("WaterPoint", pvInstance, std::array{ecs::Components::Of<WaterPoint>()});
		DeclareFields(point, POINT_FIELDS);
		TagDeclaredProperties(point, core::Name("Water"));
		constexpr ecs::PropertyDoc POINT_DOCS[] = {
			{"Width", "Metres from bank to bank here."},
			{"Depth", "Metres of water here at Level zero."},
			{"Speed", "Metres per second along the channel, toward the next point."},
		};
		ecs::Classes::Document(point, POINT_DOCS);

		const ecs::ClassId source =
			ecs::Classes::Register("WaterSource", pvInstance, std::array{ecs::Components::Of<WaterSource>()});
		DeclareFields(source, SOURCE_FIELDS);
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
		DeclareFields(buoyancy, BUOYANCY_FIELDS);
		TagDeclaredProperties(buoyancy, core::Name("Physics"));
		TagProperty(buoyancy, "Enabled", "Behavior");
		constexpr ecs::PropertyDoc BUOYANCY_DOCS[] = {
			{"VolumeScale", "Multiplies the volume of water the parent part pushes aside."},
			{"DragScale", "Multiplies the water's drag on the parent part."},
			{"Enabled", "Off, water passes through the parent part."},
		};
		ecs::Classes::Document(buoyancy, BUOYANCY_DOCS);
	}

	void RegisterWaterVolumeClass() {
		const ecs::ClassId volume = ecs::Classes::Register(
			"WaterVolume", ecs::Classes::Find(core::Name("WaterBody")), std::span<const ecs::ComponentId>{}
		);
		WaterBody body;
		body.Shape = WaterShape::Box;
		body.Size = {8.0f, 8.0f, 8.0f};
		body.ShoreFade = 1.0f;
		ecs::Classes::Default(volume, body);
		// Waves a pool a few metres across could have.
		WaterWaves waves;
		waves.Height = 0.04f;
		waves.Length = 2.5f;
		waves.Spread = 90.0f;
		waves.Steepness = 0.3f;
		ecs::Classes::Default(volume, waves);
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

	ecs::ClassId WaterVolumeClass() {
		EnsureClassTree();
		static const ecs::ClassId klass = ecs::Classes::Find(core::Name("WaterVolume"));
		return klass;
	}
}
