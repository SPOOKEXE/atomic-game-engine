// See `engine/scene/terrain/SmoothTerrain.hpp`.

#include "../PropertyTags.hpp"
#include "../editable/SavedBlob.hpp"
#include "EditedGround.hpp"
#include "GroundGrowth.hpp"
#include "LargeEdit.hpp"
#include "TerrainRegions.hpp"
#include "TerrainStreaming.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/DeltaProfile.hpp>
#include <engine/core/Log.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/environment/WaterBody.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/PlanetWait.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainSurface.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>

namespace engine::scene {
	namespace {
		constexpr std::string_view RAW_REGION = "atomic-terrain-raw-1:";
		constexpr std::string_view PACKED_REGION = "atomic-terrain-1:";

		// What a layer's numbers may be, from a script, a file or the wire.
		//@{
		constexpr std::array<float, 2> LAYER_COLOUR{
			std::numeric_limits<float>::lowest(), std::numeric_limits<float>::max()
		};
		constexpr std::array<float, 2> LAYER_ROUGHNESS{0.0f, 1.0f};
		constexpr std::array<float, 2> LAYER_SLOPE{0.0f, 180.0f};
		constexpr std::array<float, 2> LAYER_HEIGHT{-1.0e6f, 1.0e6f};
		constexpr std::array<float, 2> LAYER_SLOPE_BLEND{0.0f, 90.0f};
		constexpr std::array<float, 2> LAYER_HEIGHT_BLEND{0.0f, 100000.0f};
		constexpr std::array<float, 2> LAYER_FROM{0.0f, MAXIMUM_TERRAIN_HORIZON};
		constexpr std::array<float, 2> LAYER_TILE{0.05f, 100000.0f};
		constexpr std::array<float, 2> LAYER_CROWN{0.0f, 1024.0f};
		// A metre less than the network is sure to see, for the edge to fade over.
		constexpr std::array<float, 2> LAYER_NEAR_WATER{0.0f, RiverNetwork::SHORE - 1.0f};
		constexpr std::array<float, 2> LAYER_SHARE{0.0f, 1.0f};
		constexpr std::array<float, 2> LAYER_PATCH{1.0f, 4096.0f};
		constexpr std::array<float, 2> LAYER_TURF_HEIGHT{0.0f, 4.0f};
		constexpr std::array<float, 2> LAYER_TURF_SIZE{0.05f, 64.0f};
		constexpr std::array<float, 2> LAYER_TEMPERATURE{-1000.0f, 1000.0f};
		constexpr std::array<float, 2> LAYER_TEMPERATURE_BLEND{0.0f, 200.0f};
		//@}
		// Metres up and down a recipe may reach.
		constexpr float MAXIMUM_VERTICAL = 100000.0f;

		// Flat ground as it was worked out last, and what from. Scripts ask for the ground tens of
		// thousands of times in one frame, and to read every road for each is most of an answer.
		struct FlatGround {
			// Which world, and how often each component that has a say was written.
			std::array<uint64_t, 7> From{};
			// How often anything in the world came, went or moved.
			uint64_t Layout = 0;
			// The Terrain, and which islands, pads and roads stand under it.
			ecs::Entity Terrain;
			uint64_t Shapers = 0;
			core::Name Generator;
			TerrainHeightFunction Found = nullptr;
			// Without its volume, which `EditedGround` keeps.
			TerrainSnapshot Ground;
		};

		// The islands and rivers of a world's ground: those it shows, and newer ones on their
		// way.
		struct TerrainRivers {
			std::shared_ptr<detail::GroundGrowth> Shown, Next;
			// The roads and pads on the ground with this signature, made from numbers with that
			// one.
			std::shared_ptr<const TerrainWorks> Works;
			uint64_t WorksLand = 0, WorksOf = 0;
			// The land of its planets, made from numbers and maps with that signature.
			std::shared_ptr<const RoundGround> Round;
			uint64_t RoundOf = 0;
			// Those of them whose maps are on their way, and the ground and the painted water of
			// the others with what they were taken from.
			std::shared_ptr<const PlanetSet> Awaited;
			std::array<std::shared_ptr<const TerrainVolume>, 2> Whole, Decided;
			// Whether somebody was told that a planet leaves flat ground out.
			bool Refused = false;
			std::shared_ptr<FlatGround> Flat;
		};

		core::Name IslesName() {
			static const core::Name name("Isles");
			return name;
		}

		void WriteTerrainRegions(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *regions = static_cast<const TerrainRegion *>(source);
			for (size_t index = 0; index < count; ++index)
				detail::WriteHeldRegion(writer, regions[index]);
		}

		void ReadTerrainRegions(core::ByteReader &reader, void *destination, size_t count) {
			auto *regions = static_cast<TerrainRegion *>(destination);
			for (size_t index = 0; index < count; ++index)
				if (!detail::ReadHeldRegion(reader, regions[index])) {
					reader.Fail();
					return;
				}
		}

		uint64_t RegionRevision(const void *value) {
			return static_cast<const TerrainRegion *>(value)->Key;
		}

		void WriteLayers(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *layers = static_cast<const TerrainLayer *>(source);
			for (size_t index = 0; index < count; ++index) {
				const TerrainLayer &layer = layers[index];
				for (const float value :
					 {layer.Colour.R,
					  layer.Colour.G,
					  layer.Colour.B,
					  layer.Roughness,
					  layer.MinimumSlope,
					  layer.MaximumSlope,
					  layer.MinimumHeight,
					  layer.MaximumHeight,
					  layer.SlopeBlend,
					  layer.HeightBlend,
					  layer.From,
					  layer.CrownSize,
					  layer.TileSize,
					  layer.NearWater,
					  layer.TurfHeight,
					  layer.TurfFrom,
					  layer.TurfSize,
					  layer.TurfColour.R,
					  layer.TurfColour.G,
					  layer.TurfColour.B,
					  layer.Cover,
					  layer.PatchSize,
					  layer.UnderTrees,
					  layer.MinimumTemperature,
					  layer.MaximumTemperature,
					  layer.TemperatureBlend,
					  layer.MinimumMoisture,
					  layer.MaximumMoisture,
					  layer.MoistureBlend,
					  layer.MinimumRock,
					  layer.MaximumRock})
					writer.WriteFloat(value);
				writer.WriteUInt8(layer.Index);
				writer.WriteBool(layer.Grows);
				writer.WriteName(layer.Material);
			}
		}

		void ReadLayers(core::ByteReader &reader, void *destination, size_t count) {
			auto *layers = static_cast<TerrainLayer *>(destination);
			for (size_t index = 0; index < count; ++index) {
				TerrainLayer layer;
				struct Number {
					float *Value;
					std::array<float, 2> Range;
				};
				for (const auto &[value, range] :
					 {Number{&layer.Colour.R, LAYER_COLOUR},
					  Number{&layer.Colour.G, LAYER_COLOUR},
					  Number{&layer.Colour.B, LAYER_COLOUR},
					  Number{&layer.Roughness, LAYER_ROUGHNESS},
					  Number{&layer.MinimumSlope, LAYER_SLOPE},
					  Number{&layer.MaximumSlope, LAYER_SLOPE},
					  Number{&layer.MinimumHeight, LAYER_HEIGHT},
					  Number{&layer.MaximumHeight, LAYER_HEIGHT},
					  Number{&layer.SlopeBlend, LAYER_SLOPE_BLEND},
					  Number{&layer.HeightBlend, LAYER_HEIGHT_BLEND},
					  Number{&layer.From, LAYER_FROM},
					  Number{&layer.CrownSize, LAYER_CROWN},
					  Number{&layer.TileSize, LAYER_TILE},
					  Number{&layer.NearWater, LAYER_NEAR_WATER},
					  Number{&layer.TurfHeight, LAYER_TURF_HEIGHT},
					  Number{&layer.TurfFrom, LAYER_FROM},
					  Number{&layer.TurfSize, LAYER_TURF_SIZE},
					  Number{&layer.TurfColour.R, LAYER_COLOUR},
					  Number{&layer.TurfColour.G, LAYER_COLOUR},
					  Number{&layer.TurfColour.B, LAYER_COLOUR},
					  Number{&layer.Cover, LAYER_SHARE},
					  Number{&layer.PatchSize, LAYER_PATCH},
					  Number{&layer.UnderTrees, LAYER_SHARE},
					  Number{&layer.MinimumTemperature, LAYER_TEMPERATURE},
					  Number{&layer.MaximumTemperature, LAYER_TEMPERATURE},
					  Number{&layer.TemperatureBlend, LAYER_TEMPERATURE_BLEND},
					  Number{&layer.MinimumMoisture, LAYER_SHARE},
					  Number{&layer.MaximumMoisture, LAYER_SHARE},
					  Number{&layer.MoistureBlend, LAYER_SHARE},
					  Number{&layer.MinimumRock, LAYER_SHARE},
					  Number{&layer.MaximumRock, LAYER_SHARE}}) {
					const float read = reader.ReadFloat();
					// A number a script could not set is brought into its range, and one that
					// is none keeps the default, so the file still opens.
					if (std::isfinite(read)) *value = std::clamp(read, range[0], range[1]);
				}
				layer.Index = std::min<uint8_t>(reader.ReadUInt8(), MAXIMUM_TERRAIN_LAYERS - 1);
				layer.Grows = reader.ReadBool();
				layer.Material = reader.ReadName();
				if (reader.Failed()) return;
				layers[index] = layer;
			}
		}

		// The bricks of a region as saved text, for a document. Scripts have the
		// voxel methods instead.
		ecs::PropertyDescriptor RegionBricksProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("Bricks");
			property.Type = ecs::PropertyType::String;
			property.Size = sizeof(std::string);
			property.Scriptable = false;
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<TerrainRegion>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const auto *region = store.Get<TerrainRegion>(instance);
				if (region == nullptr) return false;
				core::ByteWriter writer;
				detail::WriteRegion(writer, *region);
				*static_cast<std::string *>(out) = detail::EncodeSavedBlob(PACKED_REGION, writer.Bytes());
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				std::vector<std::byte> bytes;
				if (!detail::DecodeSavedBlob(
						*static_cast<const std::string *>(value),
						RAW_REGION,
						PACKED_REGION,
						detail::MAXIMUM_REGION_BYTES,
						bytes
					))
					return false;
				core::ByteReader reader(bytes);
				TerrainRegion region;
				if (!detail::ReadRegion(reader, region) || reader.Remaining() != 0) return false;
				store.Set(instance, std::move(region));
				return true;
			};
			return property;
		}

		ecs::PropertyDescriptor LayerIndexProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("Index");
			property.Type = ecs::PropertyType::Int32;
			property.Size = sizeof(int32_t);
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<TerrainLayer>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const auto *layer = store.Get<TerrainLayer>(instance);
				if (layer == nullptr) return false;
				*static_cast<int32_t *>(out) = layer->Index;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				return ecs::WriteField<&TerrainLayer::Index>(
					store,
					instance,
					uint8_t(
						std::clamp(
							*static_cast<const int32_t *>(value), 0, int32_t(MAXIMUM_TERRAIN_LAYERS) - 1
						)
					)
				);
			};
			return property;
		}

		float GroundHeight(const void *context, double x, double z) {
			const auto &snapshot = *static_cast<const TerrainSnapshot *>(context);
			const float land = snapshot.LandAt(x, z);
			return snapshot.Rivers != nullptr ? snapshot.Rivers->Carve(x, z, land) : land;
		}

		float WorkedHeight(const void *context, double x, double z) {
			return static_cast<const TerrainSnapshot *>(context)->Works->Shape(
				x, z, GroundHeight(context, x, z)
			);
		}

		// What an untouched world is made of: turf, with rock where it is steep,
		// sand by the water and snow high up.
		std::vector<TerrainLayer> PlainLayers(float vertical) {
			std::vector<TerrainLayer> layers(4);
			layers[0].Colour = {0.21f, 0.33f, 0.11f};
			layers[1].Colour = {0.72f, 0.63f, 0.44f};
			layers[1].MaximumHeight = 3.0f;
			layers[1].HeightBlend = 2.0f;
			layers[2].Colour = {0.86f, 0.89f, 0.94f};
			layers[2].Roughness = 0.6f;
			layers[2].MinimumHeight = vertical * 0.75f;
			layers[2].HeightBlend = std::max(vertical * 0.08f, 1.0f);
			layers[3].Colour = {0.36f, 0.34f, 0.32f};
			layers[3].Roughness = 0.8f;
			layers[3].MinimumSlope = 38.0f;
			layers[3].SlopeBlend = 8.0f;
			for (size_t index = 0; index < layers.size(); ++index)
				layers[index].Index = uint8_t(index);
			return layers;
		}

		// What a planet is made of whose game says nothing: by its climate, as seen from space
		// and from its ground. The first lies under all the others.
		std::vector<TerrainLayer> PlanetLayers(const TerrainPlanet &planet) {
			std::vector<TerrainLayer> layers;
			const auto add = [&](const core::Color3 &colour, float roughness = 0.9f) -> TerrainLayer & {
				TerrainLayer &layer = layers.emplace_back();
				layer.Index = uint8_t(layers.size() - 1);
				layer.Colour = colour;
				layer.Roughness = roughness;
				return layer;
			};
			const auto from = [](TerrainLayer &layer, float moisture, float blend) {
				layer.MinimumMoisture = moisture, layer.MoistureBlend = blend;
			};
			// A moon is dust all over, and what it is lighter and darker by its picture has.
			if (planet.Craters > 0.0f && !planet.HasAir && !planet.Map.IsValid()) {
				add({0.30f, 0.29f, 0.28f}, 1.0f);
				return layers;
			}
			// Short pale grass, which is under all the others.
			add({0.36f, 0.32f, 0.17f});
			TerrainLayer &savanna = add({0.44f, 0.33f, 0.11f});
			savanna.MinimumTemperature = 20.0f, savanna.TemperatureBlend = 6.0f;
			TerrainLayer &desert = add({0.60f, 0.45f, 0.27f});
			desert.MaximumMoisture = 0.08f, desert.MoistureBlend = 0.24f;
			desert.MinimumTemperature = 10.0f;
			TerrainLayer &meadow = add({0.17f, 0.21f, 0.07f});
			from(meadow, 0.32f, 0.2f);
			meadow.MaximumTemperature = 21.0f;
			// The floors of a wood in the north, in the middle, and in the hot belt where it is dry for
			// half of the year and where it never is.
			TerrainLayer &needles = add({0.07f, 0.08f, 0.04f});
			from(needles, 0.58f, 0.28f);
			TerrainLayer &leaves = add({0.075f, 0.10f, 0.035f});
			from(leaves, 0.6f, 0.28f);
			leaves.MinimumTemperature = 9.0f, leaves.TemperatureBlend = 8.0f;
			TerrainLayer &red = add({0.22f, 0.13f, 0.075f});
			from(red, 0.5f, 0.22f);
			red.MinimumTemperature = 23.0f, red.TemperatureBlend = 6.0f;
			TerrainLayer &jungle = add({0.04f, 0.085f, 0.022f});
			from(jungle, 0.74f, 0.2f);
			jungle.MinimumTemperature = 23.0f, jungle.TemperatureBlend = 6.0f;
			TerrainLayer &tundra = add({0.20f, 0.19f, 0.10f});
			tundra.MaximumTemperature = -4.0f, tundra.TemperatureBlend = 8.0f;
			if (planet.HasSea) {
				TerrainLayer &beach = add({0.55f, 0.46f, 0.31f});
				beach.MaximumHeight = planet.SeaLevel + 2.5f, beach.HeightBlend = 3.0f;
				// Mud of the shelf and of the deep.
				TerrainLayer &shelf = add({0.15f, 0.20f, 0.19f});
				shelf.MaximumHeight = planet.SeaLevel - 25.0f, shelf.HeightBlend = 25.0f;
				TerrainLayer &deep = add({0.025f, 0.045f, 0.075f});
				deep.MaximumHeight = planet.SeaLevel - 1'500.0f, deep.HeightBlend = 1'400.0f;
			}
			// Slopes bare of all that grows: earth and rubble where the rock is soft.
			TerrainLayer &rubble = add({0.30f, 0.23f, 0.16f});
			rubble.MinimumSlope = 34.0f, rubble.SlopeBlend = 12.0f;
			rubble.MaximumRock = 0.45f;
			TerrainLayer &stone = add({0.24f, 0.215f, 0.19f}, 0.8f);
			stone.MinimumSlope = 32.0f, stone.SlopeBlend = 12.0f;
			stone.MinimumRock = 0.5f;
			TerrainLayer &snow = add({0.86f, 0.90f, 0.95f}, 0.6f);
			snow.MaximumTemperature = -13.0f, snow.TemperatureBlend = 6.0f;
			snow.MaximumSlope = 48.0f, snow.SlopeBlend = 12.0f;
			TerrainLayer &ice = add({0.66f, 0.79f, 0.90f}, 0.35f);
			ice.MaximumTemperature = -34.0f, ice.TemperatureBlend = 10.0f;
			return layers;
		}
	}

	float TerrainSnapshot::LandAt(double x, double z) const {
		if (Isles != nullptr) return Isles->HeightAt(x, z);
		const float value = Height(Seed, x, z);
		return std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) * VerticalExtent : 0.0f;
	}

	TerrainField TerrainSnapshot::Field() const {
		const auto height = Works != nullptr ? WorkedHeight : GroundHeight;
		return {
			Height != nullptr ? height : nullptr, this, Volume.get(), VoxelSize, Rivers.get(), Round.get()
		};
	}

	uint64_t
	TerrainSnapshot::RecipeOver(const std::array<double, 2> &low, const std::array<double, 2> &high) const {
		const uint64_t works = Works != nullptr ? Works->SignatureOver(low, high) : 0;
		if (works == 0) return Land;
		const uint64_t key = TerrainMix(Land, works);
		return key == 0 ? 1 : key;
	}

	std::array<double, 2> TerrainSnapshot::Heights() const {
		std::array<double, 2> range{0.0, 0.0};
		bool any = Height != nullptr;
		if (any) range = {-double(VerticalExtent), double(VerticalExtent)};
		if (Round != nullptr)
			for (const RoundGround::Body &body : Round->Bodies()) {
				const double low = body.Middle[1] - body.Outer, high = body.Middle[1] + body.Outer;
				range = {any ? std::min(range[0], low) : low, any ? std::max(range[1], high) : high};
				any = true;
			}
		if (Volume == nullptr) return range;
		const double side = double(VoxelSize) * TERRAIN_BRICK;
		for (const TerrainPlacedBrick &brick : Volume->Bricks()) {
			const double low = brick.Key.Y * side, high = low + side;
			range[0] = any ? std::min(range[0], low) : low;
			range[1] = any ? std::max(range[1], high) : high;
			any = true;
		}
		return range;
	}

	SmoothTerrain SmoothTerrainSettings(const ecs::Store &store) {
		const ecs::Entity terrain = TerrainInstanceOf(store);
		const auto *held = terrain == ecs::NULL_ENTITY ? nullptr : store.Get<SmoothTerrain>(terrain);
		if (held == nullptr) return {};
		SmoothTerrain out = *held;
		const auto keep = [](float value, float low, float high, float fallback) {
			return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
		};
		out.VoxelSize = keep(out.VoxelSize, MINIMUM_VOXEL_SIZE, MAXIMUM_VOXEL_SIZE, 1.0f);
		out.Horizon = keep(out.Horizon, 16.0f, MAXIMUM_TERRAIN_HORIZON, 4096.0f);
		out.Detail = keep(out.Detail, 1.0f, 16.0f, 3.0f);
		if (!(out.RiverCatchment > 0.0f))
			out.RiverCatchment = 0.0f;
		else
			out.RiverCatchment =
				std::clamp(out.RiverCatchment, MINIMUM_RIVER_CATCHMENT, MAXIMUM_RIVER_CATCHMENT);
		return out;
	}

	bool HasSmoothTerrain(const ecs::Store &store) {
		return SmoothTerrainSettings(store).Smooth;
	}

	namespace {
		// Gives the ground its islands and rivers, or the ground of those there were before
		// while new ones grow.
		void FindGrown(
			ecs::Store &store, const detail::GroundRecipe &wanted, TerrainWait wait, TerrainSnapshot &snapshot
		) {
			const auto *held = store.Resource<TerrainRivers>();
			TerrainRivers rivers = held != nullptr ? *held : TerrainRivers{};
			const TerrainRivers before = rivers;
			if (rivers.Shown == nullptr || rivers.Shown->Recipe() != wanted) {
				const bool waits =
					wait == TerrainWait::Always || (wait == TerrainWait::Start && rivers.Shown == nullptr);
				// Letting go of rivers that are half grown waits for the task at work on them.
				// A seed that somebody drags along would stop every frame for that, so those
				// for a passed one are finished first.
				const bool passed = rivers.Next != nullptr && rivers.Next->Recipe() != wanted;
				if (rivers.Next == nullptr || (passed && (waits || rivers.Next->Take(false) != nullptr)))
					rivers.Next = detail::GroundGrowth::Of(wanted);
				if (rivers.Next->Recipe() == wanted && rivers.Next->Take(waits) != nullptr)
					rivers.Shown = std::exchange(rivers.Next, nullptr);
				else
					snapshot.Growing = true;
			}
			if (rivers.Shown != before.Shown || rivers.Next != before.Next)
				store.SetResource(TerrainRivers(rivers));
			if (rivers.Shown == nullptr) {
				snapshot.Height = nullptr;
				return;
			}
			const RiverRecipe &shown = rivers.Shown->Recipe().Rivers;
			const detail::GrownGround *const grown = rivers.Shown->Take(false);
			snapshot.Height = shown.Height;
			snapshot.Seed = shown.Seed;
			snapshot.VerticalExtent = shown.VerticalExtent;
			if (grown == nullptr) return;
			snapshot.Isles = grown->Isles;
			snapshot.Rivers = grown->Rivers;
			if (grown->Isles != nullptr) snapshot.VerticalExtent = grown->Isles->Extent();
		}

		// Works the roads and pads of a world into its ground. Those of a changed one are made
		// at once: that takes some milliseconds for kilometres of road.
		void FindWorks(ecs::Store &store, TerrainSnapshot &snapshot) {
			const uint64_t wanted = TerrainWorksSignature(store);
			if (wanted == 0) return;
			const auto *held = store.Resource<TerrainRivers>();
			if (held != nullptr && held->WorksLand == snapshot.Land && held->WorksOf == wanted) {
				snapshot.Works = held->Works;
				return;
			}
			std::vector<TerrainPad> pads;
			std::vector<TerrainRoad> roads;
			TerrainWorksOf(store, pads, roads);
			snapshot.Works = TerrainWorks::Make(pads, roads, GroundHeight, &snapshot, snapshot.Rivers);
			TerrainRivers now = held != nullptr ? *held : TerrainRivers{};
			now.Works = snapshot.Works;
			now.WorksLand = snapshot.Land;
			now.WorksOf = wanted;
			store.SetResource(std::move(now));
		}
	}

	namespace {
		// The round ground of a world's planets, and those it does not know yet. Nothing without any.
		void FindRound(ecs::Store &store, const Terrain &recipe, float voxel, TerrainSnapshot &snapshot) {
			const PlanetSet planets = PlanetsOf(store);
			if (!planets.Any()) return;
			uint64_t key = std::bit_cast<uint32_t>(voxel);
			std::vector<PlanetLand> known;
			for (const PlanetSet::Body &body : planets.All()) {
				known.push_back(PlanetLandOf(store, body.Planet));
				const PlanetLand &land = known.back();
				key = TerrainMix(key, PlanetSignature(body.Planet));
				key = TerrainMix(key, land.Map != nullptr ? land.Map->Signature() : 0);
				if (land.State == PlanetLandState::Awaited) key = TerrainMix(key, 1);
			}
			const auto *held = store.Resource<TerrainRivers>();
			const bool flat = recipe.Enabled || store.CountMatching<TerrainIsland>() != 0 ||
							  store.CountMatching<TerrainPad>() != 0 ||
							  store.CountMatching<TerrainRoad>() != 0;
			const bool tells = flat && (held == nullptr || !held->Refused);
			if (held != nullptr && held->RoundOf == key && !tells) {
				snapshot.Round = held->Round;
				snapshot.Awaited = held->Awaited;
				return;
			}
			TerrainRivers now = held != nullptr ? *held : TerrainRivers{};
			if (tells) {
				ENGINE_WARN(
					"terrain: a world with a TerrainPlanet has no flat ground, islands, roads or pads"
				);
				now.Refused = true;
			}
			if (now.RoundOf != key) {
				PlanetSet reached, awaited;
				std::vector<std::shared_ptr<const PlanetGround>> lands;
				for (size_t index = 0; index < planets.Count; ++index) {
					const PlanetSet::Body &body = planets.Bodies[index];
					if (known[index].State == PlanetLandState::Awaited) {
						awaited.Bodies[awaited.Count++] = body;
						continue;
					}
					auto land = PlanetGround::Make(body.Planet, std::move(known[index].Map));
					double furthest = 0.0;
					for (const double part : body.Middle)
						furthest =
							std::max(furthest, std::abs(part) + double(body.Planet.Radius) + land->Highest());
					if (!(furthest < double(1 << 27) * voxel)) {
						ENGINE_WARN(
							"terrain: a planet reaches past the lattice of its VoxelSize and has no ground"
						);
						continue;
					}
					reached.Bodies[reached.Count++] = body;
					lands.push_back(std::move(land));
				}
				now.Round = RoundGround::Make(reached, lands);
				now.Awaited = awaited.Any() ? std::make_shared<const PlanetSet>(awaited) : nullptr;
				now.Whole = now.Decided = {};
				now.RoundOf = key;
			}
			snapshot.Round = now.Round;
			snapshot.Awaited = now.Awaited;
			store.SetResource(std::move(now));
		}

		// Leaves out of a snapshot what was built or poured on planets that still wait: without
		// their ground it would hang in the air.
		void LeaveOutAwaited(ecs::Store &store, TerrainMatter matter, TerrainSnapshot &snapshot) {
			if (snapshot.Awaited == nullptr || snapshot.Volume->Empty()) return;
			if (snapshot.Round == nullptr) {
				static const auto none = std::make_shared<const TerrainVolume>();
				snapshot.Volume = none;
				return;
			}
			auto &held = *store.ResourceMutable<TerrainRivers>();
			const size_t slot = matter == TerrainMatter::Ground ? 0 : 1;
			if (held.Whole[slot] != snapshot.Volume) {
				std::vector<TerrainPlacedBrick> kept;
				for (const TerrainPlacedBrick &brick : snapshot.Volume->Bricks()) {
					const auto middle = [&](int32_t at) {
						return (double(at) + 0.5) * TERRAIN_BRICK * snapshot.VoxelSize;
					};
					if (!AwaitsGroundAt(
							*snapshot.Awaited, {middle(brick.Key.X), middle(brick.Key.Y), middle(brick.Key.Z)}
						))
						kept.push_back(brick);
				}
				auto decided = std::make_shared<TerrainVolume>();
				decided->Assign(std::move(kept));
				held.Whole[slot] = snapshot.Volume;
				held.Decided[slot] = std::move(decided);
			}
			snapshot.Volume = held.Decided[slot];
		}
	}

	namespace {
		// What `FlatGround::From` is now, or nothing while somebody may write one of those
		// components without a word.
		std::optional<std::array<uint64_t, 7>> FlatGroundFrom(const ecs::Store &store) {
			const std::array read{
				ecs::Components::Of<Terrain>(),
				ecs::Components::Of<SmoothTerrain>(),
				ecs::Components::Of<TerrainIsland>(),
				ecs::Components::Of<TerrainPad>(),
				ecs::Components::Of<TerrainRoad>(),
				ecs::Components::Of<TerrainPlanet>()
			};
			std::array<uint64_t, 7> from{store.Identity()};
			for (size_t index = 0; index < read.size(); ++index) {
				if (store.ComponentMutationEscaped(read[index])) return std::nullopt;
				from[index + 1] = store.ComponentMutationVersion(read[index]);
			}
			return from;
		}

		// Another number when an island, a pad or a road is put under the Terrain or taken from it,
		// alone or with its folder.
		uint64_t ShapersOf(ecs::Store &store, ecs::Entity terrain) {
			uint64_t sum = 0;
			const auto add = [&](ecs::Entity entity, const auto &) {
				if (ShapesTerrain(store, entity, terrain)) sum += TerrainMix(entity.Id, 1);
			};
			store.Each<const TerrainIsland>(add);
			store.Each<const TerrainPad>(add);
			store.Each<const TerrainRoad>(add);
			return sum;
		}

		// The ground that was worked out last, or null when it may be another by now.
		const TerrainSnapshot *
		KeptFlatGround(ecs::Store &store, const std::optional<std::array<uint64_t, 7>> &from) {
			const auto *held = store.Resource<TerrainRivers>();
			if (!from || held == nullptr || held->Flat == nullptr || held->Flat->From != *from)
				return nullptr;
			FlatGround &flat = *held->Flat;
			if (flat.Layout != store.LayoutRevision()) {
				if (TerrainInstanceOf(store) != flat.Terrain ||
					ShapersOf(store, flat.Terrain) != flat.Shapers)
					return nullptr;
				flat.Layout = store.LayoutRevision();
			}
			return FindTerrainGenerator(flat.Generator) == flat.Found ? &flat.Ground : nullptr;
		}
	}

	TerrainSnapshot TerrainSnapshotOf(ecs::Store &store, TerrainWait wait) {
		const std::optional from = FlatGroundFrom(store);
		if (const TerrainSnapshot *const kept = KeptFlatGround(store, from)) {
			TerrainSnapshot snapshot = *kept;
			snapshot.Volume = detail::EditedGround::Of(store).Volume(store, TerrainMatter::Ground);
			return snapshot;
		}
		ENGINE_DELTA("scene.terrain.ground.find");
		const Terrain recipe = TerrainSettings(store);
		const SmoothTerrain settings = SmoothTerrainSettings(store);
		TerrainSnapshot snapshot;
		snapshot.Volume = detail::EditedGround::Of(store).Volume(store, TerrainMatter::Ground);
		snapshot.Height = recipe.Enabled ? FindTerrainGenerator(recipe.Generator) : nullptr;
		snapshot.Seed = recipe.Seed;
		snapshot.VerticalExtent = std::min(recipe.VerticalExtent, MAXIMUM_VERTICAL);
		snapshot.VoxelSize = settings.VoxelSize;
		if (settings.Smooth) FindRound(store, recipe, settings.VoxelSize, snapshot);
		LeaveOutAwaited(store, TerrainMatter::Ground, snapshot);
		// While its planets wait a world has no ground, and not the flat one it would have
		// without them.
		if (snapshot.Round != nullptr || snapshot.Awaited != nullptr) {
			snapshot.Height = nullptr;
			snapshot.VerticalExtent = 0.0f;
			const uint64_t round = TerrainMix(
				snapshot.Round != nullptr ? snapshot.Round->Signature() : 0,
				std::bit_cast<uint32_t>(snapshot.VoxelSize)
			);
			snapshot.Recipe = snapshot.Land = round == 0 ? 1 : round;
			return snapshot;
		}
		const bool grows = recipe.Generator == IslesName();
		if (snapshot.Height != nullptr &&
			(grows || (settings.RiverCatchment > 0.0f && IsIslandGenerator(recipe.Generator)))) {
			detail::GroundRecipe wanted;
			wanted.Rivers = {
				snapshot.Height, nullptr, snapshot.Seed, snapshot.VerticalExtent, settings.RiverCatchment
			};
			if (grows) {
				// Its heights are metres, so the recipe's extent has no say.
				wanted.Rivers.VerticalExtent = ISLES_EXTENT;
				wanted.Islands = TerrainIslandsOf(store);
				wanted.Isles = TerrainIslesSignature(wanted.Islands, snapshot.Seed);
			}
			FindGrown(store, wanted, wait, snapshot);
		}
		uint64_t key = TerrainMix(snapshot.Seed, snapshot.Height != nullptr ? recipe.Generator.Id() : 0);
		key = TerrainMix(key, std::bit_cast<uint32_t>(snapshot.VerticalExtent));
		key = TerrainMix(key, std::bit_cast<uint32_t>(snapshot.VoxelSize));
		if (snapshot.Isles != nullptr) key = TerrainMix(key, snapshot.Isles->Signature());
		if (snapshot.Rivers != nullptr) key = TerrainMix(key, snapshot.Rivers->Signature());
		snapshot.Recipe = snapshot.Land = key == 0 ? 1 : key;
		// A grid has no ground between its steps for them.
		if (snapshot.Height != nullptr && settings.Smooth) FindWorks(store, snapshot);
		if (snapshot.Works != nullptr) {
			key = TerrainMix(snapshot.Land, snapshot.Works->Signature());
			snapshot.Recipe = key == 0 ? 1 : key;
		}
		const ecs::Entity terrain = TerrainInstanceOf(store);
		if (from && snapshot.Height != nullptr && !snapshot.Growing && terrain != ecs::NULL_ENTITY &&
			store.CountMatching<TerrainPlanet>() == 0) {
			auto flat = std::make_shared<FlatGround>();
			*flat = {
				*from,
				store.LayoutRevision(),
				terrain,
				ShapersOf(store, terrain),
				recipe.Generator,
				FindTerrainGenerator(recipe.Generator),
				snapshot
			};
			flat->Ground.Volume.reset();
			if (!store.HasResource<TerrainRivers>()) store.SetResource(TerrainRivers{});
			store.ResourceMutable<TerrainRivers>()->Flat = std::move(flat);
		}
		return snapshot;
	}

	TerrainSnapshot PaintedWaterOf(ecs::Store &store) {
		TerrainSnapshot snapshot;
		const SmoothTerrain settings = SmoothTerrainSettings(store);
		snapshot.Volume = settings.Smooth
							  ? detail::EditedGround::Of(store).Volume(store, TerrainMatter::Water)
							  : std::make_shared<const TerrainVolume>();
		snapshot.VoxelSize = settings.VoxelSize;
		if (settings.Smooth) {
			FindRound(store, TerrainSettings(store), settings.VoxelSize, snapshot);
			LeaveOutAwaited(store, TerrainMatter::Water, snapshot);
			// It never says on what ground it lies.
			snapshot.Round = nullptr;
			snapshot.Awaited = nullptr;
		}
		const uint64_t key =
			TerrainMix(uint64_t(TerrainMatter::Water), std::bit_cast<uint32_t>(snapshot.VoxelSize));
		snapshot.Recipe = snapshot.Land = key == 0 ? 1 : key;
		return snapshot;
	}

	bool
	SetTerrainBricks(ecs::Store &store, std::span<const TerrainPlacedBrick> bricks, TerrainMatter matter) {
		if (bricks.empty())
			return !store.AdoptOnly() && TerrainInstanceOf(store) != ecs::NULL_ENTITY &&
				   ecs::Classes::Find(core::Name("TerrainRegion")).IsValid();
		// By region, and in one as they came: of two with one key the last counts.
		std::vector<std::pair<TerrainRegionKey, const TerrainPlacedBrick *>> rows;
		rows.reserve(bricks.size());
		for (const TerrainPlacedBrick &brick : bricks) {
			rows.emplace_back(detail::RegionOf(brick.Key, matter), &brick);
			if (!detail::InLattice(rows.back().first)) return false;
		}
		std::ranges::stable_sort(rows, {}, [](const auto &row) { return row.first; });
		if (store.CountMatching<TerrainLateEdits>() != 0) {
			const float voxel = SmoothTerrainSettings(store).VoxelSize;
			for (const TerrainPlacedBrick &brick : bricks) {
				const std::array<int32_t, 3> key{brick.Key.X, brick.Key.Y, brick.Key.Z};
				std::array<double, 3> low{}, high{};
				for (size_t axis = 0; axis < 3; ++axis) {
					low[axis] = double(key[axis]) * TERRAIN_BRICK * voxel;
					high[axis] = low[axis] + double(TERRAIN_BRICK) * voxel;
				}
				detail::LandEditsIn(store, low, high);
			}
		}
		detail::EditedGround &edits = detail::EditedGround::Of(store);
		// The other bricks of those regions have to be there to be kept.
		if (!edits.Packs.empty() && !store.AdoptOnly()) {
			std::vector<TerrainRegionKey> places;
			for (const auto &[place, row] : rows)
				places.push_back(place);
			detail::BringRegions(store, edits, places);
		}
		std::vector<TerrainRegion> regions;
		for (const auto &[place, row] : rows) {
			if (regions.empty() || detail::PlaceOf(regions.back()) != place) {
				TerrainRegion &region = regions.emplace_back();
				if (const ecs::Entity held = edits.StandingAt(place); held != ecs::NULL_ENTITY)
					region = *store.Get<TerrainRegion>(held);
				else
					region.X = place.X, region.Y = place.Y, region.Z = place.Z, region.Matter = matter;
			}
			TerrainRegion &region = regions.back();
			const size_t slot = detail::BrickInRegion(row->Key);
			region.Bricks[slot] = row->Brick;
			region.Signatures[slot] = row->Brick == nullptr ? 0
									  : row->Signature != 0 ? row->Signature
															: TerrainBrickSignature(*row->Brick);
		}
		for (TerrainRegion &region : regions)
			detail::SignRegion(region);
		return detail::PutRegions(store, std::move(regions), true) == nullptr;
	}

	namespace {
		// Adds to an edit of the water that bricks go which have none left in or beside them, so
		// that nothing stays of what was drained.
		void DropDryBricks(const TerrainVolume &held, std::vector<TerrainPlacedBrick> &made) {
			std::map<TerrainBrickKey, const TerrainBrick *> after;
			for (const TerrainPlacedBrick &brick : made)
				after[brick.Key] = brick.Brick.get();
			std::unordered_map<const TerrainBrick *, bool> known;
			const auto isWet = [&](const TerrainBrickKey &key) {
				const auto edited = after.find(key);
				const TerrainBrick *const brick = edited != after.end() ? edited->second : held.Find(key);
				if (brick == nullptr) return false;
				const auto [found, fresh] = known.try_emplace(brick, false);
				if (fresh)
					found->second =
						std::ranges::any_of(brick->Distance, [](int8_t distance) { return distance < 0; });
				return found->second;
			};
			// Runs `with(key)` for a brick and the 26 round it, until it says true.
			const auto anyRound = [](const TerrainBrickKey &key, const auto &with) {
				for (int32_t near = 0; near < 27; ++near)
					if (with(
							TerrainBrickKey{
								key.X + near % 3 - 1, key.Y + near / 3 % 3 - 1, key.Z + near / 9 - 1
							}
						))
						return true;
				return false;
			};
			std::set<TerrainBrickKey> drops;
			for (const auto &edited : after)
				anyRound(edited.first, [&](const TerrainBrickKey &key) {
					const bool there = after.contains(key) || held.Find(key) != nullptr;
					if (there && !drops.contains(key) && !anyRound(key, isWet)) drops.insert(key);
					return false;
				});
			std::erase_if(made, [&](const TerrainPlacedBrick &brick) { return drops.contains(brick.Key); });
			for (const TerrainBrickKey &key : drops)
				made.push_back({key, nullptr});
		}
	}

	namespace {
		// Has the ground an edit reads in the world, on a planet where nobody may be near it.
		void BringEditedBox(ecs::Store &store, const TerrainEdit &edit) {
			const float voxel = SmoothTerrainSettings(store).VoxelSize;
			std::array<int32_t, 3> from{}, to{};
			if (!TerrainEditReach(edit, voxel, from, to)) return;
			std::array<double, 3> low{}, high{};
			for (size_t axis = 0; axis < 3; ++axis) {
				low[axis] = double(from[axis] - TERRAIN_BRICK) * voxel;
				high[axis] = double(to[axis] + TERRAIN_BRICK) * voxel;
			}
			BringTerrainEdits(store, low, high);
		}
	}

	bool EditTerrain(ecs::Store &store, const TerrainEdit &edit, TerrainMatter matter) {
		ENGINE_PROFILE_CAT("edit terrain", core::ProfileCategory::Terrain);
		// Nothing says what is there to be dug or built on yet.
		if (AwaitsGroundAt(
				AwaitedPlanetsOf(store), edit.Centre, double(edit.Extent.Magnitude()) + double(edit.Blend)
			))
			return false;
		BringEditedBox(store, edit);
		const TerrainSnapshot snapshot =
			matter == TerrainMatter::Ground ? TerrainSnapshotOf(store) : PaintedWaterOf(store);
		std::vector<TerrainPlacedBrick> made;
		if (!WorkOutTerrainEdit(snapshot.Field(), edit, made)) return false;
		if (matter == TerrainMatter::Water) DropDryBricks(*snapshot.Volume, made);
		if (!SetTerrainBricks(store, made, matter)) return false;
		// Behind the ticks, and never two at a time: a crowd that digs would only push out what
		// was read for the others.
		if (parallel::TaskScope &tasks = detail::EditedGround::Of(store).Late.Scope();
			snapshot.Round != nullptr && matter == TerrainMatter::Ground &&
			parallel::Jobs::WorkerCount() != 0 && tasks.Outstanding() == 0 &&
			detail::IsDugByHand(edit, snapshot.VoxelSize))
			(void)tasks.Start("terrain.read-beside", [ground = snapshot, edit] {
				detail::GrowBeside(ground, edit);
			});
		return true;
	}

	void ChangedTerrainBricks(
		const TerrainVolume &before, const TerrainVolume &after, std::vector<TerrainBrickKey> &out
	) {
		out.clear();
		EachTerrainDifference(
			before, after, [&](const TerrainPlacedBrick *old, const TerrainPlacedBrick *now) {
				out.push_back(old != nullptr ? old->Key : now->Key);
			}
		);
	}

	bool ChangedTerrainArea(
		const TerrainVolume &before,
		const TerrainVolume &after,
		float voxelSize,
		std::array<double, 2> &low,
		std::array<double, 2> &high
	) {
		std::vector<TerrainBrickKey> changed;
		ChangedTerrainBricks(before, after, changed);
		if (changed.empty()) return false;
		// A slope is read from the samples two voxels to each side.
		constexpr double ROUND = 2.0;
		low = {1.0e300, 1.0e300};
		high = {-1.0e300, -1.0e300};
		for (const TerrainBrickKey &key : changed)
			for (size_t axis = 0; axis < 2; ++axis) {
				const double first = double(axis == 0 ? key.X : key.Z) * TERRAIN_BRICK;
				low[axis] = std::min(low[axis], (first - ROUND) * voxelSize);
				high[axis] = std::max(high[axis], (first + TERRAIN_BRICK + ROUND) * voxelSize);
			}
		return true;
	}

	bool ChangedTerrainBox(
		const TerrainVolume &before,
		const TerrainVolume &after,
		float voxelSize,
		std::array<double, 3> &low,
		std::array<double, 3> &high
	) {
		std::vector<TerrainBrickKey> changed;
		ChangedTerrainBricks(before, after, changed);
		if (changed.empty()) return false;
		// As in `ChangedTerrainArea`.
		constexpr double ROUND = 2.0;
		low = {1.0e300, 1.0e300, 1.0e300};
		high = {-1.0e300, -1.0e300, -1.0e300};
		for (const TerrainBrickKey &key : changed) {
			const std::array<int32_t, 3> at{key.X, key.Y, key.Z};
			for (size_t axis = 0; axis < 3; ++axis) {
				const double first = double(at[axis]) * TERRAIN_BRICK;
				low[axis] = std::min(low[axis], (first - ROUND) * voxelSize);
				high[axis] = std::max(high[axis], (first + TERRAIN_BRICK + ROUND) * voxelSize);
			}
		}
		return true;
	}

	std::vector<TerrainLayer> TerrainLayersOf(ecs::Store &store) {
		struct Row {
			uint8_t Index;
			uint64_t Entity;
			TerrainLayer Layer;
		};
		std::vector<Row> rows;
		store.Each<const TerrainLayer>([&](ecs::Entity entity, const TerrainLayer &layer) {
			rows.push_back({layer.Index, entity.Id, layer});
		});
		if (rows.empty()) {
			if (const PlanetSet planets = PlanetsOf(store); planets.Any())
				return PlanetLayers(planets.Bodies[0].Planet);
			const Terrain recipe = TerrainSettings(store);
			// No island of a few hundred metres has snow.
			return PlainLayers(recipe.Generator == IslesName() ? ISLAND_HEIGHT[1] : recipe.VerticalExtent);
		}
		std::ranges::sort(rows, [](const Row &a, const Row &b) {
			return a.Index != b.Index ? a.Index < b.Index : a.Entity < b.Entity;
		});
		std::vector<TerrainLayer> layers;
		for (const Row &row : rows)
			if (layers.empty() || layers.back().Index != row.Index) layers.push_back(row.Layer);
		return layers;
	}

	namespace {
		// The heights of the four columns round the last place asked for. A line that is
		// followed stays in them for many steps, one straight down for all of them, and a
		// height is most of what a distance costs.
		struct HeldColumns {
			std::array<int32_t, 2> Low{};
			std::array<float, 4> Heights{};
			// A bit for each that was read.
			uint32_t Known = 0;

			void Hold(int32_t x, int32_t z) {
				if (Low[0] == x && Low[1] == z) return;
				Low = {x, z};
				Known = 0;
			}

			float At(const TerrainField &field, int32_t right, int32_t back) {
				const auto column = size_t(right + 2 * back);
				if ((Known >> column & 1u) == 0) {
					Known |= 1u << column;
					Heights[column] = field.HeightAt(Low[0] + right, Low[1] + back);
				}
				return Heights[column];
			}
		};
	}

	static float
	DistanceIn(const TerrainField &field, const std::array<double, 3> &place, HeldColumns &columns) {
		std::array<int32_t, 3> low{};
		std::array<float, 3> part{};
		for (size_t axis = 0; axis < 3; ++axis) {
			const double at = place[axis] / field.VoxelSize;
			if (!(std::abs(at) < double(1 << 27))) return 0.0f;
			const double whole = std::floor(at);
			low[axis] = int32_t(whole);
			part[axis] = float(at - whole);
		}
		columns.Hold(low[0], low[2]);
		std::array<float, 8> corners{};
		for (int32_t index = 0; index < 8; ++index) {
			const int32_t right = index & 1, up = (index >> 1) & 1, back = index >> 2;
			// A place on a whole number has nothing of the corner past it, and a height is dear.
			if ((right != 0 && part[0] == 0.0f) || (up != 0 && part[1] == 0.0f) ||
				(back != 0 && part[2] == 0.0f))
				continue;
			corners[size_t(index)] =
				field.DistanceAt(low[0] + right, low[1] + up, low[2] + back, columns.At(field, right, back));
		}
		const auto across = [&](size_t first) {
			return std::lerp(
				std::lerp(corners[first], corners[first + 1], part[0]),
				std::lerp(corners[first + 2], corners[first + 3], part[0]),
				part[1]
			);
		};
		return std::lerp(across(0), across(4), part[2]);
	}

	float TerrainDistanceAt(const TerrainField &field, const std::array<double, 3> &place) {
		HeldColumns columns;
		return DistanceIn(field, place, columns);
	}

	bool
	TerrainDistanceTo(const TerrainSnapshot &ground, const std::array<double, 3> &place, float &distance) {
		distance = TerrainDistanceAt(ground.Field(), place);
		if (ground.Awaited == nullptr) return true;
		if (ground.Round == nullptr) return false;
		// The nearest that ground may turn out to be which nobody knows yet.
		return !AwaitsGroundAt(*ground.Awaited, place, std::max(double(distance), 0.0));
	}

	namespace {
		// Whether a place in voxels can be told from the next one.
		bool InReach(double x, double z) {
			return std::abs(x) < double(1 << 27) && std::abs(z) < double(1 << 27);
		}
	}

	bool TerrainFootingAt(const TerrainSnapshot &ground, double x, double z, TerrainFooting &out) {
		const double voxel = ground.VoxelSize;
		if (ground.Round != nullptr || !InReach(x / voxel, z / voxel)) return false;
		const TerrainField field = ground.Field();
		const int32_t lowX = int32_t(std::floor(x / voxel)), lowZ = int32_t(std::floor(z / voxel));
		std::array<float, 4> heights{};
		for (int32_t column = 0; column < 4; ++column)
			heights[size_t(column)] = field.HeightAt(lowX + (column & 1), lowZ + (column >> 1));
		return TerrainFootingAt(ground, x, z, heights, out);
	}

	bool TerrainFootingAt(
		const TerrainSnapshot &ground,
		double x,
		double z,
		const std::array<float, 4> &heights,
		TerrainFooting &out
	) {
		if (ground.Round != nullptr) return false;
		const TerrainField field = ground.Field();
		const double voxel = ground.VoxelSize;
		const std::array<double, 2> at{x / voxel, z / voxel};
		if (!InReach(at[0], at[1])) return false;
		const std::array<int32_t, 2> low{int32_t(std::floor(at[0])), int32_t(std::floor(at[1]))};
		const float across = float(at[0] - low[0]), along = float(at[1] - low[1]);
		const auto blend = [&](const std::array<float, 4> &four) {
			return std::lerp(std::lerp(four[0], four[1], across), std::lerp(four[2], four[3], across), along);
		};
		const auto facing = [](float dx, float dy, float dz) {
			const float length = std::sqrt(dx * dx + dy * dy + dz * dz);
			return length > 1.0e-6f ? core::Vector3{dx / length, dy / length, dz / length}
									: core::Vector3{0.0f, 1.0f, 0.0f};
		};
		const auto slopeX = [&](const std::array<float, 4> &four) {
			return std::lerp(four[1] - four[0], four[3] - four[2], along) / ground.VoxelSize;
		};
		const auto slopeZ = [&](const std::array<float, 4> &four) {
			return std::lerp(four[2] - four[0], four[3] - four[1], across) / ground.VoxelSize;
		};
		const bool edited =
			ground.Volume != nullptr && ground.Volume->Signature(low, {low[0] + 1, low[1] + 1}) != 0;
		if (!edited) {
			if (ground.Height == nullptr) return false;
			out = {double(blend(heights)), facing(-slopeX(heights), 1.0f, -slopeZ(heights)), TERRAIN_NATURAL};
			return true;
		}

		// Down from the highest thing in the columns, a corner at a time. Between
		// two bricks with only air there is nothing to look at.
		std::vector<int32_t> bands;
		for (int32_t bx = low[0] >> 4; bx <= (low[0] + 1) >> 4; ++bx)
			for (int32_t bz = low[1] >> 4; bz <= (low[1] + 1) >> 4; ++bz)
				ground.Volume->Column(bx, bz, bands);
		std::ranges::sort(bands, std::greater{});
		bands.erase(std::ranges::unique(bands).begin(), bands.end());
		const float highest = *std::ranges::max_element(heights);
		const float lowest = *std::ranges::min_element(heights);
		const bool grown = ground.Height != nullptr;
		const int32_t grownTop = grown ? int32_t(std::floor(highest / voxel)) + 1 : INT32_MIN;
		const int32_t grownEnd = grown ? int32_t(std::floor(lowest / voxel)) : INT32_MAX;
		const int32_t start = std::max(grownTop, bands.front() * TERRAIN_BRICK + TERRAIN_BRICK);
		const int32_t end = std::min(grownEnd, bands.back() * TERRAIN_BRICK) - 1;
		const auto layer = [&](int32_t y) {
			std::array<float, 4> four{};
			for (int32_t column = 0; column < 4; ++column)
				four[size_t(column)] = field.DistanceAt(
					low[0] + (column & 1), y, low[1] + (column >> 1), heights[size_t(column)]
				);
			return four;
		};
		std::array<float, 4> above = layer(start);
		for (int32_t y = start - 1; y >= end; --y) {
			if (y >= grownTop && !std::ranges::binary_search(bands, y >> 4, std::greater{})) {
				// The next brick down, or where the height function's ground starts.
				const auto next = std::ranges::upper_bound(bands, y >> 4, std::greater{});
				const int32_t brick = next == bands.end() ? INT32_MIN : (*next + 1) * TERRAIN_BRICK;
				y = std::min(y, std::max(brick, std::max(grownTop, end)));
				above = layer(y);
				continue;
			}
			const std::array<float, 4> below = layer(y);
			const float over = blend(above), under = blend(below);
			if (over >= 0.0f && under < 0.0f) {
				const float up = under / (under - over);
				std::array<float, 4> middle{};
				for (size_t column = 0; column < 4; ++column)
					middle[column] = std::lerp(below[column], above[column], up);
				out.Height = (double(y) + up) * voxel;
				out.Normal = facing(slopeX(middle), (over - under) / ground.VoxelSize, slopeZ(middle));
				out.Material =
					field.MaterialAt(low[0] + (across >= 0.5f ? 1 : 0), y, low[1] + (along >= 0.5f ? 1 : 0));
				return true;
			}
			above = below;
		}
		return false;
	}

	namespace {
		// Mixes the painted water of four columns round a vertical line, a corner at a time.
		struct WaterLine {
			const TerrainVolume &Volume;
			std::array<int32_t, 2> Low;
			std::array<float, 2> Part;
			// The bricks of the four columns at one height.
			std::array<const TerrainBrick *, 4> Bricks{};
			int32_t Height = INT32_MIN;

			// Voxels to the surface at the four corners of height `y`, below zero in the water.
			std::array<float, 4> Corners(int32_t y) {
				if (y >> 4 != Height) {
					Height = y >> 4;
					for (int32_t column = 0; column < 4; ++column)
						Bricks[size_t(column)] =
							Volume.Find(TerrainBrickOf(Low[0] + (column & 1), y, Low[1] + (column >> 1)));
				}
				std::array<float, 4> four{};
				for (int32_t column = 0; column < 4; ++column) {
					const TerrainBrick *const brick = Bricks[size_t(column)];
					const size_t corner = TerrainCornerOf(Low[0] + (column & 1), y, Low[1] + (column >> 1));
					four[size_t(column)] =
						(brick != nullptr ? float(brick->Distance[corner]) : 127.0f) / TERRAIN_DISTANCE_STEPS;
				}
				return four;
			}
			float Mix(const std::array<float, 4> &four) const {
				return std::lerp(
					std::lerp(four[0], four[1], Part[0]), std::lerp(four[2], four[3], Part[0]), Part[1]
				);
			}
			float At(int32_t y) {
				return Mix(Corners(y));
			}
		};
	}

	bool
	PaintedWaterAt(const TerrainSnapshot &water, const std::array<double, 3> &place, PaintedWaterSpan &out) {
		if (water.Volume == nullptr || water.Volume->Empty()) return false;
		const double voxel = water.VoxelSize;
		const std::array<double, 3> at{place[0] / voxel, place[1] / voxel, place[2] / voxel};
		if (!InReach(at[0], at[2]) || !(std::abs(at[1]) < double(1 << 27))) return false;
		const std::array<int32_t, 2> low{int32_t(std::floor(at[0])), int32_t(std::floor(at[2]))};
		// The heights of the bricks round the line. Between two of them is air.
		static thread_local std::vector<int32_t> bands;
		bands.clear();
		for (int32_t x = low[0] >> 4; x <= (low[0] + 1) >> 4; ++x)
			for (int32_t z = low[1] >> 4; z <= (low[1] + 1) >> 4; ++z)
				water.Volume->Column(x, z, bands);
		if (bands.empty()) return false;
		const auto [lowest, highest] = std::ranges::minmax(bands);
		const int32_t first = lowest * TERRAIN_BRICK - 1, last = (highest + 1) * TERRAIN_BRICK;

		WaterLine line{*water.Volume, low, {float(at[0] - low[0]), float(at[2] - low[1])}};
		const double start = std::clamp(at[1], double(first), double(last));
		int32_t y = std::min(int32_t(std::floor(start)), last - 1);
		const float under = line.At(y), over = line.At(y + 1);
		if (std::lerp(under, over, float(start - y)) < 0.0f) {
			// In water: up to its top. The corner over the place may be out of it already.
			if (over < 0.0f)
				for (++y; y < last && line.At(y + 1) < 0.0f;)
					++y;
		} else {
			while (y >= first && line.At(y) >= 0.0f)
				--y;
			if (y < first) return false;
		}
		const std::array<float, 4> inside = line.Corners(y), outside = line.Corners(y + 1);
		const float below = line.Mix(inside), above = line.Mix(outside);
		const float up = std::clamp(below / (below - above), 0.0f, 1.0f);
		std::array<float, 4> top{};
		for (size_t corner = 0; corner < 4; ++corner)
			top[corner] = std::lerp(inside[corner], outside[corner], up);
		out.Top = (double(y) + up) * voxel;
		// The slope of the field, which points out of the water.
		out.Normal =
			core::Vector3{
				std::lerp(top[1] - top[0], top[3] - top[2], line.Part[1]),
				above - below,
				std::lerp(top[2] - top[0], top[3] - top[1], line.Part[0])
			}
				.Unit();
		while (y >= first && line.At(y) < 0.0f)
			--y;
		const float dry = line.At(y), wet = line.At(y + 1);
		out.Bottom = (double(y) + std::clamp(dry / (dry - wet), 0.0f, 1.0f)) * voxel;
		return out.Top > out.Bottom;
	}

	bool PaintedWaterBounds(
		const TerrainSnapshot &water, std::array<double, 3> &low, std::array<double, 3> &high
	) {
		if (water.Volume == nullptr || water.Volume->Empty()) return false;
		const TerrainVolume::Range bricks = water.Volume->Bricks();
		TerrainBrickKey least = bricks.front().Key, most = least;
		for (const TerrainPlacedBrick &brick : bricks) {
			least = {
				std::min(least.X, brick.Key.X), std::min(least.Y, brick.Key.Y), std::min(least.Z, brick.Key.Z)
			};
			most = {
				std::max(most.X, brick.Key.X), std::max(most.Y, brick.Key.Y), std::max(most.Z, brick.Key.Z)
			};
		}
		const double side = double(water.VoxelSize) * TERRAIN_BRICK;
		low = {least.X * side, least.Y * side, least.Z * side};
		high = {(most.X + 1) * side, (most.Y + 1) * side, (most.Z + 1) * side};
		return true;
	}

	uint64_t TerrainEditSignature(
		const TerrainSnapshot &ground, const std::array<double, 2> &low, const std::array<double, 2> &high
	) {
		if (ground.Volume == nullptr || ground.Volume->Empty()) return 0;
		const auto corner = [&](double at, int32_t round) {
			constexpr double REACH = double(1 << 27);
			return int32_t(std::clamp(std::floor(at / ground.VoxelSize), -REACH, REACH)) + round;
		};
		return ground.Volume->Signature(
			{corner(low[0], 0), corner(low[1], 0)}, {corner(high[0], 1), corner(high[1], 1)}
		);
	}

	uint64_t TerrainEditSignatureInBox(
		const TerrainSnapshot &ground, const std::array<double, 3> &low, const std::array<double, 3> &high
	) {
		if (ground.Volume == nullptr || ground.Volume->Empty()) return 0;
		std::array<int32_t, 3> from{}, to{};
		for (size_t axis = 0; axis < 3; ++axis) {
			constexpr double REACH = double(1 << 27);
			const auto corner = [&](double at) {
				return int32_t(std::clamp(std::floor(at / ground.VoxelSize), -REACH, REACH));
			};
			from[axis] = corner(low[axis]);
			to[axis] = corner(high[axis]) + 1;
		}
		return ground.Volume->SignatureInBox(from, to);
	}

	namespace {
		using Stretch = RoundGround::Stretch;

		// How far along a line of length one it is to the first planet that waits, at most
		// `reach`. Less than nothing from inside one.
		double BeforeAwaited(
			const PlanetSet &awaited, const PlanetPlace &from, const core::Vector3 &direction, double reach
		) {
			if (AwaitsGroundAt(awaited, from)) return -1.0;
			const PlanetPlace way{direction.X, direction.Y, direction.Z};
			for (const PlanetSet::Body &body : awaited.All()) {
				double along = 0.0, square = 0.0;
				for (size_t axis = 0; axis < 3; ++axis) {
					const double off = body.Middle[axis] - from[axis];
					along += off * way[axis];
					square += off * off;
				}
				const double radius = PlanetReach(body.Planet);
				const double half = radius * radius - (square - along * along);
				if (along > 0.0 && half > 0.0) reach = std::min(reach, along - std::sqrt(half));
			}
			return reach;
		}

		// `TerrainHit` on round ground.
		bool RoundHit(
			const TerrainSnapshot &ground,
			const PlanetPlace &from,
			const core::Vector3 &direction,
			double reach,
			PlanetPlace &hit
		) {
			const PlanetPlace way{direction.X, direction.Y, direction.Z};
			const TerrainField field = ground.Field();
			const double voxel = ground.VoxelSize;
			if (TerrainDistanceAt(field, from) < 0.0f) return false;
			// Where the line is near what somebody changed. An arch is only known four voxels
			// round it, so no step may be longer there.
			std::vector<Stretch> edits, open;
			if (ground.Volume != nullptr)
				for (const TerrainPlacedBrick &brick : ground.Volume->Bricks()) {
					const std::array<int32_t, 3> key{brick.Key.X, brick.Key.Y, brick.Key.Z};
					double first = 0.0, last = reach;
					for (size_t axis = 0; axis < 3 && first <= last; ++axis) {
						const double low = (double(key[axis]) * TERRAIN_BRICK - 5.0) * voxel - from[axis];
						const double high = low + (TERRAIN_BRICK + 10.0) * voxel;
						if (std::abs(way[axis]) < 1.0e-9) {
							if (low > 0.0 || high < 0.0) last = -1.0;
							continue;
						}
						const double one = low / way[axis], other = high / way[axis];
						first = std::max(first, std::min(one, other));
						last = std::min(last, std::max(one, other));
					}
					if (first <= last) edits.push_back({first, last});
				}
			const auto join = [](std::vector<Stretch> &parts) {
				std::ranges::sort(parts, {}, &Stretch::From);
				size_t kept = 0;
				for (const Stretch &part : parts) {
					if (kept != 0 && part.From <= parts[kept - 1].To)
						parts[kept - 1].To = std::max(parts[kept - 1].To, part.To);
					else
						parts[kept++] = part;
				}
				parts.resize(kept);
			};
			join(edits);
			ground.Round->Cross(from, way, reach, open);
			open.insert(open.end(), edits.begin(), edits.end());
			join(open);

			const auto place = [&](double along) {
				return PlanetPlace{
					from[0] + way[0] * along, from[1] + way[1] * along, from[2] + way[2] * along
				};
			};
			HeldColumns columns;
			auto edit = edits.begin();
			for (const Stretch &part : open) {
				double before = part.From, last = part.From;
				bool starts = true;
				while (before <= part.To) {
					while (edit != edits.end() && edit->To < before)
						++edit;
					const bool edited = edit != edits.end() && edit->From <= before;
					// Between the samples as it is drawn, but only near it: that takes eight heights.
					double away = edited ? 0.0 : ground.Round->DistanceAt(place(before));
					if (std::abs(away) < voxel * 3.0)
						away = double(DistanceIn(field, place(before), columns));
					if (away < 0.0) {
						// It began inside, or came out of nothing: a body is solid under its ground.
						if (starts) {
							if (before <= 0.0) return false;
							hit = place(before);
							return true;
						}
						double inside = before, outside = last;
						while (inside - outside > voxel * 0.01) {
							const double middle = (outside + inside) * 0.5;
							(double(DistanceIn(field, place(middle), columns)) < 0.0 ? inside : outside) =
								middle;
						}
						hit = place(outside);
						return true;
					}
					starts = false;
					last = before;
					if (before >= part.To) break;
					// A distance goes straight down, which is a few times the way to a steep slope.
					double step = std::max(away * 0.3, voxel * 0.5);
					if (edited)
						step = std::min(step, voxel * 4.0);
					else if (edit != edits.end())
						step = std::min(step, std::max(edit->From - before, voxel * 0.5));
					before = std::min(before + step, part.To);
				}
			}
			return false;
		}
	}

	bool RoundFootingAt(const TerrainSnapshot &ground, const PlanetPlace &place, RoundFooting &out) {
		if (ground.Round == nullptr || (ground.Awaited != nullptr && AwaitsGroundAt(*ground.Awaited, place)))
			return false;
		const RoundGround::Body &body = ground.Round->Nearest(place);
		const PlanetPlace up = ground.Round->UpAt(place);
		const double voxel = ground.VoxelSize;
		const auto at = [&](double over) {
			PlanetPlace here{};
			for (size_t axis = 0; axis < 3; ++axis)
				here[axis] = body.Middle[axis] + up[axis] * (body.Radius + over);
			return here;
		};
		const TerrainField field = ground.Field();
		out.Up = {float(up[0]), float(up[1]), float(up[2])};
		out.Material = TERRAIN_NATURAL;
		out.Altitude = body.Land->HeightAt(up);
		const double highest = body.Outer - body.Radius + ROUND_FOOTING_ABOVE * voxel;
		const bool edited = [&] {
			if (ground.Volume == nullptr || ground.Volume->Empty()) return false;
			const PlanetPlace foot = at(out.Altitude), top = at(highest);
			std::array<int32_t, 3> low{}, high{};
			for (size_t axis = 0; axis < 3; ++axis) {
				low[axis] = int32_t(std::floor(std::min(foot[axis], top[axis]) / voxel)) - 2;
				high[axis] = int32_t(std::ceil(std::max(foot[axis], top[axis]) / voxel)) + 2;
			}
			return ground.Volume->Touches(low, high);
		}();
		PlanetPlace foot = at(out.Altitude);
		if (edited) {
			const core::Vector3 down{-out.Up.X, -out.Up.Y, -out.Up.Z};
			if (!RoundHit(ground, at(highest), down, body.Radius + highest, foot)) return false;
			double length = 0.0;
			for (size_t axis = 0; axis < 3; ++axis)
				length += (foot[axis] - body.Middle[axis]) * (foot[axis] - body.Middle[axis]);
			out.Altitude = std::sqrt(length) - body.Radius;
			// The corner just inside the ground.
			std::array<int32_t, 3> corner{};
			for (size_t axis = 0; axis < 3; ++axis)
				corner[axis] = int32_t(std::floor((foot[axis] - up[axis] * voxel * 0.5) / voxel + 0.5));
			out.Material = field.MaterialAt(corner[0], corner[1], corner[2]);
		}
		out.Place = foot;
		std::array<double, 3> slope{};
		const double here = edited ? 0.0 : ground.Round->DistanceAt(foot);
		for (size_t axis = 0; axis < 3; ++axis) {
			PlanetPlace next = foot, back = foot;
			next[axis] += voxel;
			back[axis] -= voxel;
			slope[axis] =
				edited ? double(TerrainDistanceAt(field, next)) - double(TerrainDistanceAt(field, back))
					   : ground.Round->DistanceAt(next) - here;
		}
		const double steep = std::sqrt(slope[0] * slope[0] + slope[1] * slope[1] + slope[2] * slope[2]);
		out.Normal =
			steep > 1.0e-9
				? core::Vector3{float(slope[0] / steep), float(slope[1] / steep), float(slope[2] / steep)}
				: out.Up;
		return true;
	}

	bool TerrainHit(
		const TerrainSnapshot &ground,
		const std::array<double, 3> &from,
		const core::Vector3 &direction,
		double reach,
		std::array<double, 3> &hit
	) {
		// Where nobody knows the ground yet the line ends, for what is behind may be hidden by it.
		if (ground.Awaited != nullptr) reach = BeforeAwaited(*ground.Awaited, from, direction, reach);
		if (ground.Round != nullptr) return reach >= 0.0 && RoundHit(ground, from, direction, reach, hit);
		const std::array<float, 3> way{direction.X, direction.Y, direction.Z};
		const TerrainField field = ground.Field();
		const auto place = [&](double along) {
			return std::array{from[0] + way[0] * along, from[1] + way[1] * along, from[2] + way[2] * along};
		};
		HeldColumns columns;
		const auto distance = [&](double along) { return DistanceIn(field, place(along), columns); };
		// Only the part of the line at heights the ground can have.
		const std::array<double, 2> heights = ground.Heights();
		const double low = heights[0] - ground.VoxelSize, high = heights[1] + ground.VoxelSize;
		double near = 0.0, far = std::min(reach, double(MAXIMUM_TERRAIN_HORIZON));
		if (std::abs(way[1]) > 1.0e-6f) {
			const double first = (low - from[1]) / way[1], second = (high - from[1]) / way[1];
			near = std::max(near, std::min(first, second));
			far = std::min(far, std::max(first, second));
		} else if (from[1] < low || from[1] > high) {
			return false;
		}
		if (!(near <= far)) return false;
		float open = distance(near);
		if (open < 0.0f) return false;
		// The height function gives the way straight down, which is up to a few
		// times the way to a steep slope, so a step is only part of it. Somebody's
		// arch is only known four voxels round it, so with edits no step is longer.
		const double shortest = ground.VoxelSize * 0.5;
		const bool edited = ground.Volume != nullptr && !ground.Volume->Empty();
		const double longest = edited ? ground.VoxelSize * 4.0 : far;
		double before = near;
		while (before < far) {
			const double after =
				std::min(far, before + std::clamp(open * 0.3, shortest, std::max(shortest, longest)));
			open = distance(after);
			if (open < 0.0f) {
				double outside = before, inside = after;
				while (inside - outside > ground.VoxelSize * 0.01) {
					const double middle = (outside + inside) * 0.5;
					(distance(middle) < 0.0f ? inside : outside) = middle;
				}
				hit = place(outside);
				return true;
			}
			before = after;
		}
		return false;
	}

	void RegisterTerrainComponents() {
		ecs::Components::Register<SmoothTerrain>("scene.SmoothTerrain");
		ecs::Components::Register<TerrainRegion>(
			"scene.TerrainRegion",
			WriteTerrainRegions,
			ReadTerrainRegions,
			detail::MAXIMUM_HELD_REGION_BYTES + 8,
			RegionRevision
		);
		ecs::Components::Register<TerrainLayer>("scene.TerrainLayer", WriteLayers, ReadLayers);
		RegisterTerrainPackComponent();
		RegisterEditsAroundComponent();
		RegisterLateTerrainEditsComponent();
		detail::RegisterEditedGround();
		detail::RegisterTerrainHeights();
	}

	void RegisterTerrainRivers() {
		// A second's work for a seed, and of no use to another program.
		ecs::Components::Register<TerrainRivers>(
			"scene.TerrainRivers",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *rows = static_cast<TerrainRivers *>(destination);
				for (size_t index = 0; index < count; ++index)
					rows[index] = {};
			}
		);
	}

	void RegisterTerrainClasses(ecs::ClassId instance, ecs::ClassId terrain) {
		using ecs::Classes;
		RegisterTerrainIslandClass(instance);
		RegisterTerrainWorkClasses(instance);
		RegisterTerrainPlanetClass(instance);
		Classes::Property<&SmoothTerrain::Smooth>(terrain, "Smooth");
		Classes::ClampedProperty<&SmoothTerrain::VoxelSize, MINIMUM_VOXEL_SIZE, MAXIMUM_VOXEL_SIZE>(
			terrain, "VoxelSize"
		);
		Classes::ClampedProperty<&SmoothTerrain::Horizon, 16.0f, MAXIMUM_TERRAIN_HORIZON>(terrain, "Horizon");
		Classes::ClampedProperty<&SmoothTerrain::Detail, 1.0f, 16.0f>(terrain, "Detail");
		Classes::ClampedProperty<&SmoothTerrain::RiverCatchment, 0.0f, MAXIMUM_RIVER_CATCHMENT>(
			terrain, "RiverCatchment"
		);
		for (const std::string_view property : {"Smooth", "VoxelSize", "Horizon", "Detail", "RiverCatchment"})
			TagProperty(terrain, property, property == "Smooth" ? "Behavior" : "Terrain");
		constexpr ecs::PropertyDoc TERRAIN_DOCS[] = {
			{"Smooth", "Makes the ground a field that scripts and brushes edit in place, not a grid."},
			{"VoxelSize",
			 "Metres between two samples of smooth ground. Edits are kept at it and stretch with it."},
			{"Horizon", "Metres from the camera that smooth ground is drawn."},
			{"Detail", "How many of its own widths away smooth ground is still drawn at full detail."},
			{"RiverCatchment",
			 "Square kilometres of land that make a stream on smooth islands, 0 for no rivers. Less "
			 "makes more streams: 0.1 or so suits an island of a few kilometres."},
		};
		Classes::Document(terrain, TERRAIN_DOCS);

		const ecs::ClassId region =
			Classes::Register("TerrainRegion", instance, std::array{ecs::Components::Of<TerrainRegion>()});
		Classes::SetCreatable(region, false);
		Classes::SetStudioVisible(region, false);
		Classes::Computed(region, RegionBricksProperty());
		TagDeclaredProperties(region, core::Name("Terrain"));
		constexpr ecs::PropertyDoc REGION_DOCS[] = {
			{"Bricks",
			 "The edited ground or painted water of one cube, 32 voxels a side, packed as text for a saved "
			 "file."},
		};
		Classes::Document(region, REGION_DOCS);
		RegisterTerrainPackClass(instance);

		const ecs::ClassId layer =
			Classes::Register("TerrainLayer", instance, std::array{ecs::Components::Of<TerrainLayer>()});
		Classes::Computed(layer, LayerIndexProperty());
		Classes::Property<&TerrainLayer::Material>(layer, "MaterialId");
		Classes::ClampedProperty<&TerrainLayer::TileSize, LAYER_TILE[0], LAYER_TILE[1]>(layer, "TileSize");
		Classes::Property<&TerrainLayer::Colour>(layer, "Color");
		Classes::ClampedProperty<&TerrainLayer::Roughness, LAYER_ROUGHNESS[0], LAYER_ROUGHNESS[1]>(
			layer, "Roughness"
		);
		Classes::ClampedProperty<&TerrainLayer::MinimumSlope, LAYER_SLOPE[0], LAYER_SLOPE[1]>(
			layer, "MinimumSlope"
		);
		Classes::ClampedProperty<&TerrainLayer::MaximumSlope, LAYER_SLOPE[0], LAYER_SLOPE[1]>(
			layer, "MaximumSlope"
		);
		Classes::ClampedProperty<&TerrainLayer::MinimumHeight, LAYER_HEIGHT[0], LAYER_HEIGHT[1]>(
			layer, "MinimumHeight"
		);
		Classes::ClampedProperty<&TerrainLayer::MaximumHeight, LAYER_HEIGHT[0], LAYER_HEIGHT[1]>(
			layer, "MaximumHeight"
		);
		Classes::ClampedProperty<&TerrainLayer::SlopeBlend, LAYER_SLOPE_BLEND[0], LAYER_SLOPE_BLEND[1]>(
			layer, "SlopeBlend"
		);
		Classes::ClampedProperty<&TerrainLayer::HeightBlend, LAYER_HEIGHT_BLEND[0], LAYER_HEIGHT_BLEND[1]>(
			layer, "HeightBlend"
		);
		Classes::ClampedProperty<&TerrainLayer::From, LAYER_FROM[0], LAYER_FROM[1]>(layer, "From");
		Classes::ClampedProperty<&TerrainLayer::CrownSize, LAYER_CROWN[0], LAYER_CROWN[1]>(
			layer, "CrownSize"
		);
		Classes::ClampedProperty<&TerrainLayer::NearWater, LAYER_NEAR_WATER[0], LAYER_NEAR_WATER[1]>(
			layer, "NearWater"
		);
		Classes::ClampedProperty<&TerrainLayer::Cover, LAYER_SHARE[0], LAYER_SHARE[1]>(layer, "Cover");
		Classes::ClampedProperty<&TerrainLayer::PatchSize, LAYER_PATCH[0], LAYER_PATCH[1]>(
			layer, "PatchSize"
		);
		Classes::ClampedProperty<&TerrainLayer::UnderTrees, LAYER_SHARE[0], LAYER_SHARE[1]>(
			layer, "UnderTrees"
		);
		Classes::ClampedProperty<&TerrainLayer::TurfHeight, LAYER_TURF_HEIGHT[0], LAYER_TURF_HEIGHT[1]>(
			layer, "TurfHeight"
		);
		Classes::ClampedProperty<&TerrainLayer::TurfFrom, LAYER_FROM[0], LAYER_FROM[1]>(layer, "TurfFrom");
		Classes::ClampedProperty<&TerrainLayer::TurfSize, LAYER_TURF_SIZE[0], LAYER_TURF_SIZE[1]>(
			layer, "TurfSize"
		);
		Classes::Property<&TerrainLayer::TurfColour>(layer, "TurfColor");
		Classes::
			ClampedProperty<&TerrainLayer::MinimumTemperature, LAYER_TEMPERATURE[0], LAYER_TEMPERATURE[1]>(
				layer, "MinimumTemperature"
			);
		Classes::
			ClampedProperty<&TerrainLayer::MaximumTemperature, LAYER_TEMPERATURE[0], LAYER_TEMPERATURE[1]>(
				layer, "MaximumTemperature"
			);
		Classes::ClampedProperty<
			&TerrainLayer::TemperatureBlend,
			LAYER_TEMPERATURE_BLEND[0],
			LAYER_TEMPERATURE_BLEND[1]>(layer, "TemperatureBlend");
		Classes::ClampedProperty<&TerrainLayer::MinimumMoisture, LAYER_SHARE[0], LAYER_SHARE[1]>(
			layer, "MinimumMoisture"
		);
		Classes::ClampedProperty<&TerrainLayer::MaximumMoisture, LAYER_SHARE[0], LAYER_SHARE[1]>(
			layer, "MaximumMoisture"
		);
		Classes::ClampedProperty<&TerrainLayer::MoistureBlend, LAYER_SHARE[0], LAYER_SHARE[1]>(
			layer, "MoistureBlend"
		);
		Classes::ClampedProperty<&TerrainLayer::MinimumRock, LAYER_SHARE[0], LAYER_SHARE[1]>(
			layer, "MinimumRock"
		);
		Classes::ClampedProperty<&TerrainLayer::MaximumRock, LAYER_SHARE[0], LAYER_SHARE[1]>(
			layer, "MaximumRock"
		);
		Classes::Property<&TerrainLayer::Grows>(layer, "Grows");
		TagDeclaredProperties(layer, core::Name("Terrain"));
		constexpr ecs::PropertyDoc LAYER_DOCS[] = {
			{"Index", "Which of the ground's 16 layers it is. A higher one lies over a lower one."},
			{"MaterialId", "Published material whose maps cover it; empty for a plain colour."},
			{"TileSize", "Metres of ground that one copy of the material's maps covers."},
			{"Color", "What colour it is, times the material's colour map."},
			{"Roughness", "Surface roughness, 0 to 1, where the material has no map of it."},
			{"MinimumSlope", "Flattest ground it grows on, in degrees from level."},
			{"MaximumSlope", "Steepest ground it grows on, in degrees from level; past 90 is an overhang."},
			{"MinimumHeight",
			 "Lowest ground it grows on, in metres above the world's zero or a planet's Radius."},
			{"MaximumHeight",
			 "Highest ground it grows on, in metres above the world's zero or a planet's Radius."},
			{"SlopeBlend", "Degrees over which it fades out at the ends of its slopes."},
			{"HeightBlend", "Metres over which it fades out at the ends of its heights."},
			{"From",
			 "Metres from the eye at which it starts to show, for a forest that is trees near by; 0 always."},
			{"CrownSize", "Metres between the tree tops drawn on a layer with a From; 0 for an even cover."},
			{"NearWater",
			 "Metres from the edge of a river or pond of the ground that it covers, with the bed; 0 is "
			 "everywhere."},
			{"Cover", "Share of the ground in its ranges that it covers, in patches; 1 is all of it."},
			{"PatchSize", "Metres across one of those patches, taken to the nearest power of two."},
			{"UnderTrees",
			 "How much of the light from above tree crowns have to stop for it to lie there, 0 to 1; 0 needs "
			 "no trees."},
			{"TurfHeight", "Metres its far grass stands: slices of the ground and no plants; 0 is none."},
			{"TurfFrom", "Metres from the eye at which that grass is whole, past the last real plant."},
			{"TurfSize", "Metres between the tufts of that grass."},
			{"TurfColor",
			 "What colour the blades of that grass are, times the colour of the ground under them."},
			{"MinimumTemperature",
			 "Coldest ground of a planet it grows on, in mean degrees Celsius. Flat ground has no climate."},
			{"MaximumTemperature",
			 "Warmest ground of a planet it grows on, in mean degrees Celsius. Flat ground has no climate."},
			{"TemperatureBlend", "Degrees over which it fades out at the ends of its temperatures."},
			{"MinimumMoisture",
			 "Driest ground of a planet it grows on: 0 is a desert, 1 a rain forest. Flat ground has no "
			 "climate."},
			{"MaximumMoisture",
			 "Wettest ground of a planet it grows on: 0 is a desert, 1 a rain forest. Flat ground has no "
			 "climate."},
			{"MoistureBlend", "How much moisture it takes to fade out at the ends of its range."},
			{"MinimumRock",
			 "Softest rock of a planet it lies on, 0 to 1. It fades out over a fifth. Not for flat ground."},
			{"MaximumRock",
			 "Hardest rock of a planet it lies on, 0 to 1. It fades out over a fifth. Not for flat ground."},
			{"Grows", "Whether it covers ground by itself; off leaves it to brushes and scripts."},
		};
		Classes::Document(layer, LAYER_DOCS);
	}
}
