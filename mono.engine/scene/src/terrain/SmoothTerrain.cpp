// See `engine/scene/terrain/SmoothTerrain.hpp`.

#include "../PropertyTags.hpp"
#include "../editable/SavedBlob.hpp"
#include "RiverGrowth.hpp"
#include "TerrainStreaming.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Profiling.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainSurface.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <functional>
#include <iterator>
#include <limits>
#include <string>
#include <utility>

namespace engine::scene {
	namespace {
		constexpr uint32_t REGION_FORMAT = 0x31475254; // "TRG1"
		constexpr uint32_t MAXIMUM_REGION_BYTES =
			64 + uint32_t(TERRAIN_REGION_BRICKS) * MAXIMUM_TERRAIN_BRICK_BYTES;
		constexpr std::string_view RAW_REGION = "atomic-terrain-raw-1:";
		constexpr std::string_view PACKED_REGION = "atomic-terrain-1:";
		// Regions further out than the lattice goes.
		constexpr int32_t MAXIMUM_REGION = (1 << 27) / (TERRAIN_BRICK * TERRAIN_REGION);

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
		constexpr std::array<float, 2> LAYER_TURF_HEIGHT{0.0f, 4.0f};
		constexpr std::array<float, 2> LAYER_TURF_SIZE{0.05f, 64.0f};
		//@}
		// Metres up and down a recipe may reach.
		constexpr float MAXIMUM_VERTICAL = 100000.0f;

		// A region as it was when the ground was last gathered.
		struct GatheredRegion {
			uint64_t Entity = 0;
			uint64_t Key = 0;
			std::array<int32_t, 3> Place{};
		};

		// What the regions came to when they were last gathered.
		struct TerrainGathered {
			std::shared_ptr<const TerrainVolume> Volume;
			std::shared_ptr<const std::vector<detail::TerrainEditedColumn>> Columns;
			// By entity.
			std::shared_ptr<const std::vector<GatheredRegion>> Regions;
			uint64_t Changes = 0;
			uint64_t Members = 0;
		};

		// The rivers of a world's ground: those it shows, and newer ones on their way.
		struct TerrainRivers {
			std::shared_ptr<detail::RiverGrowth> Shown, Next;
		};

		core::Name RegionName() {
			static const core::Name name("TerrainRegion");
			return name;
		}

		size_t BrickInRegion(const TerrainBrickKey &key) {
			return size_t(key.X & 1) + size_t(key.Y & 1) * 2 + size_t(key.Z & 1) * 4;
		}

		TerrainBrickKey BrickOfRegion(const TerrainRegion &region, size_t index) {
			return {
				region.X * TERRAIN_REGION + int32_t(index & 1),
				region.Y * TERRAIN_REGION + int32_t((index >> 1) & 1),
				region.Z * TERRAIN_REGION + int32_t((index >> 2) & 1)
			};
		}

		void Sign(TerrainRegion &region) {
			uint64_t key = TerrainMix(uint32_t(region.X), uint32_t(region.Y));
			key = TerrainMix(key, uint32_t(region.Z));
			for (const uint64_t part : region.Signatures)
				key = TerrainMix(key, part);
			region.Key = key == 0 ? 1 : key;
		}

		void WriteRegion(core::ByteWriter &writer, const TerrainRegion &region) {
			writer.WriteUInt32(REGION_FORMAT);
			writer.WriteInt32(region.X);
			writer.WriteInt32(region.Y);
			writer.WriteInt32(region.Z);
			uint8_t held = 0;
			for (size_t index = 0; index < TERRAIN_REGION_BRICKS; ++index)
				if (region.Bricks[index] != nullptr) held |= uint8_t(1u << index);
			writer.WriteUInt8(held);
			for (const auto &brick : region.Bricks)
				if (brick != nullptr) WriteTerrainBrick(writer, *brick);
		}

		bool ReadRegion(core::ByteReader &reader, TerrainRegion &out) {
			if (reader.ReadUInt32() != REGION_FORMAT) return false;
			TerrainRegion region;
			region.X = reader.ReadInt32();
			region.Y = reader.ReadInt32();
			region.Z = reader.ReadInt32();
			for (const int32_t part : {region.X, region.Y, region.Z})
				if (part < -MAXIMUM_REGION || part >= MAXIMUM_REGION) return false;
			const uint8_t held = reader.ReadUInt8();
			if (reader.Failed()) return false;
			for (size_t index = 0; index < TERRAIN_REGION_BRICKS; ++index) {
				if ((held >> index & 1) == 0) continue;
				auto brick = std::make_shared<TerrainBrick>();
				if (!ReadTerrainBrick(reader, *brick)) return false;
				region.Signatures[index] = TerrainBrickSignature(*brick);
				region.Bricks[index] = std::move(brick);
			}
			Sign(region);
			out = std::move(region);
			return true;
		}

		void WriteTerrainRegions(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *regions = static_cast<const TerrainRegion *>(source);
			for (size_t index = 0; index < count; ++index)
				WriteRegion(writer, regions[index]);
		}

		void ReadTerrainRegions(core::ByteReader &reader, void *destination, size_t count) {
			auto *regions = static_cast<TerrainRegion *>(destination);
			for (size_t index = 0; index < count; ++index)
				if (!ReadRegion(reader, regions[index])) {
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
					 {layer.Colour.R,	  layer.Colour.G,	  layer.Colour.B,	   layer.Roughness,
					  layer.MinimumSlope, layer.MaximumSlope, layer.MinimumHeight, layer.MaximumHeight,
					  layer.SlopeBlend,	  layer.HeightBlend,  layer.From,		   layer.CrownSize,
					  layer.TileSize,	  layer.NearWater,	  layer.TurfHeight,	   layer.TurfFrom,
					  layer.TurfSize,	  layer.TurfColour.R, layer.TurfColour.G,  layer.TurfColour.B})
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
					  Number{&layer.TurfColour.B, LAYER_COLOUR}}) {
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
				WriteRegion(writer, *region);
				*static_cast<std::string *>(out) = detail::EncodeSavedBlob(PACKED_REGION, writer.Bytes());
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				std::vector<std::byte> bytes;
				if (!detail::DecodeSavedBlob(
						*static_cast<const std::string *>(value),
						RAW_REGION,
						PACKED_REGION,
						MAXIMUM_REGION_BYTES,
						bytes
					))
					return false;
				core::ByteReader reader(bytes);
				TerrainRegion region;
				if (!ReadRegion(reader, region) || reader.Remaining() != 0) return false;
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
				auto *layer = store.GetMutable<TerrainLayer>(instance);
				if (layer == nullptr) return false;
				layer->Index = uint8_t(
					std::clamp(*static_cast<const int32_t *>(value), 0, int32_t(MAXIMUM_TERRAIN_LAYERS) - 1)
				);
				return true;
			};
			return property;
		}

		float GroundHeight(const void *context, double x, double z) {
			const auto &snapshot = *static_cast<const TerrainSnapshot *>(context);
			const float value = snapshot.Height(snapshot.Seed, x, z);
			const float land =
				std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) * snapshot.VerticalExtent : 0.0f;
			return snapshot.Rivers != nullptr ? snapshot.Rivers->Carve(x, z, land) : land;
		}

		// The squares of 32 voxels a brick reaches into, both ends included. A chunk
		// reads two corners past its own.
		//@{
		constexpr int32_t SquareBelow(int32_t corner) {
			constexpr int32_t SIDE = TERRAIN_CHUNK_CELLS;
			return corner >= 0 ? corner / SIDE : (corner + 1) / SIDE - 1;
		}
		constexpr int32_t FirstSquare(int32_t brick) {
			return SquareBelow(brick * TERRAIN_BRICK - 3);
		}
		constexpr int32_t LastSquare(int32_t brick) {
			return SquareBelow((brick + 1) * TERRAIN_BRICK + 1);
		}
		//@}

		// The columns of a world after some of its regions changed.
		//
		// @param bricks All of them.
		// @param before The columns before, of which those no place reaches stay.
		// @param places The regions that changed.
		std::vector<detail::TerrainEditedColumn> EditedColumns(
			std::span<const TerrainPlacedBrick> bricks,
			std::span<const detail::TerrainEditedColumn> before,
			std::span<const std::array<int32_t, 3>> places
		) {
			using Square = detail::GroundSquare;
			std::vector<Square> changed;
			for (const auto &place : places)
				for (int32_t x = FirstSquare(place[0] * 2); x <= LastSquare(place[0] * 2 + 1); ++x)
					for (int32_t z = FirstSquare(place[2] * 2); z <= LastSquare(place[2] * 2 + 1); ++z)
						changed.push_back({x, z});
			std::ranges::sort(changed);
			const auto twice = std::ranges::unique(changed);
			changed.erase(twice.begin(), twice.end());

			struct Work {
				uint64_t Signature = 1;
				std::vector<int32_t> Heights;
			};
			std::vector<Work> work(changed.size());
			for (const TerrainPlacedBrick &brick : bricks) {
				if (changed.empty() || LastSquare(brick.Key.X) < changed.front().X ||
					FirstSquare(brick.Key.X) > changed.back().X)
					continue;
				for (int32_t x = FirstSquare(brick.Key.X); x <= LastSquare(brick.Key.X); ++x)
					for (int32_t z = FirstSquare(brick.Key.Z); z <= LastSquare(brick.Key.Z); ++z) {
						const auto at = std::ranges::lower_bound(changed, Square{x, z});
						if (at == changed.end() || *at != Square{x, z}) continue;
						Work &column = work[size_t(at - changed.begin())];
						for (const int32_t height :
							 {SquareBelow((brick.Key.Y - 1) * TERRAIN_BRICK),
							  SquareBelow((brick.Key.Y + 1) * TERRAIN_BRICK)})
							// Sorted and thinned below: a search here would take a tall stack
							// the square of its bricks.
							if (column.Heights.empty() || column.Heights.back() != height)
								column.Heights.push_back(height);
						uint64_t key = TerrainMix(column.Signature, brick.Signature);
						key = TerrainMix(key, uint32_t(brick.Key.Y));
						key = TerrainMix(key, uint64_t(uint32_t(brick.Key.X)) << 32 | uint32_t(brick.Key.Z));
						column.Signature = key == 0 ? 1 : key;
					}
			}

			std::vector<detail::TerrainEditedColumn> out;
			out.reserve(before.size() + changed.size());
			auto old = before.begin();
			// Copies the old columns up to a square, and steps over one there.
			const auto upTo = [&](const Square &square) {
				const auto end =
					std::ranges::lower_bound(old, before.end(), square, {}, [](const auto &column) {
						return Square{column.X, column.Z};
					});
				out.insert(out.end(), old, end);
				old = end != before.end() && Square{end->X, end->Z} == square ? end + 1 : end;
			};
			for (size_t index = 0; index < changed.size(); ++index) {
				upTo(changed[index]);
				std::vector<int32_t> &heights = work[index].Heights;
				if (heights.empty()) continue;
				std::ranges::sort(heights);
				const auto repeats = std::ranges::unique(heights);
				heights.erase(repeats.begin(), repeats.end());
				detail::TerrainEditedColumn column{changed[index].X, changed[index].Z, work[index].Signature};
				column.Count = uint32_t(std::min(heights.size(), column.Lowest.size()));
				std::copy_n(heights.begin(), column.Count, column.Lowest.begin());
				out.push_back(column);
			}
			out.insert(out.end(), old, before.end());
			return out;
		}

		// The ground from its regions. Only what a changed region reaches is worked out
		// again, so a dab costs the same in a world with much built in it.
		TerrainGathered GatherTerrain(ecs::Store &store) {
			store.Observe<TerrainRegion>();
			const uint64_t changes = store.ComponentChangeVersion<TerrainRegion>();
			const uint64_t members = store.ComponentMembershipVersion<TerrainRegion>();
			TerrainGathered old;
			if (const auto *held = store.Resource<TerrainGathered>(); held != nullptr) old = *held;
			if (old.Volume != nullptr && old.Changes == changes && old.Members == members) return old;
			ENGINE_PROFILE_CAT("gather terrain", core::ProfileCategory::Terrain);
			// A full world may have left bricks out, which only all of them together say.
			if (old.Volume == nullptr || old.Volume->Bricks().size() >= MAX_TERRAIN_BRICKS)
				old = {
					std::make_shared<const TerrainVolume>(),
					std::make_shared<const std::vector<detail::TerrainEditedColumn>>(),
					std::make_shared<const std::vector<GatheredRegion>>()
				};

			struct Row {
				uint64_t Entity;
				const TerrainRegion *Region;
			};
			std::vector<Row> rows;
			store.Each<const TerrainRegion>([&](ecs::Entity entity, const TerrainRegion &region) {
				rows.push_back({entity.Id, &region});
			});
			std::ranges::sort(rows, {}, &Row::Entity);

			// Where a region came, went or has other bricks.
			using Place = std::array<int32_t, 3>;
			std::vector<Place> changed;
			auto regions = std::make_shared<std::vector<GatheredRegion>>();
			regions->reserve(rows.size());
			auto was = old.Regions->begin();
			for (const Row &row : rows) {
				for (; was != old.Regions->end() && was->Entity < row.Entity; ++was)
					changed.push_back(was->Place);
				const GatheredRegion now{
					row.Entity, row.Region->Key, {row.Region->X, row.Region->Y, row.Region->Z}
				};
				const bool known = was != old.Regions->end() && was->Entity == now.Entity;
				if (!known || was->Key != now.Key || was->Place != now.Place) {
					if (known) changed.push_back(was->Place);
					changed.push_back(now.Place);
				}
				if (known) ++was;
				regions->push_back(now);
			}
			for (; was != old.Regions->end(); ++was)
				changed.push_back(was->Place);
			std::ranges::sort(changed);
			const auto twice = std::ranges::unique(changed);
			changed.erase(twice.begin(), twice.end());

			if (changed.empty()) {
				old.Regions = std::move(regions);
				old.Changes = changes;
				old.Members = members;
				store.SetResource(TerrainGathered(old));
				return old;
			}

			// All regions at those places, because of two at one the first counts.
			std::vector<TerrainPlacedBrick> fresh, bricks;
			for (const Row &row : rows) {
				if (!std::ranges::binary_search(changed, Place{row.Region->X, row.Region->Y, row.Region->Z}))
					continue;
				for (size_t index = 0; index < TERRAIN_REGION_BRICKS; ++index)
					if (row.Region->Bricks[index] != nullptr)
						fresh.push_back(
							{BrickOfRegion(*row.Region, index),
							 row.Region->Bricks[index],
							 row.Region->Signatures[index]}
						);
			}
			std::ranges::stable_sort(fresh, {}, &TerrainPlacedBrick::Key);
			bricks.reserve(old.Volume->Bricks().size() + fresh.size());
			auto next = fresh.begin();
			for (const TerrainPlacedBrick &brick : old.Volume->Bricks()) {
				const Place place{brick.Key.X >> 1, brick.Key.Y >> 1, brick.Key.Z >> 1};
				if (place[0] >= changed.front()[0] && place[0] <= changed.back()[0] &&
					std::ranges::binary_search(changed, place))
					continue;
				for (; next != fresh.end() && next->Key < brick.Key; ++next)
					bricks.push_back(std::move(*next));
				bricks.push_back(brick);
			}
			std::ranges::move(next, fresh.end(), std::back_inserter(bricks));

			auto volume = std::make_shared<TerrainVolume>();
			volume->Assign(std::move(bricks));
			auto columns = std::make_shared<const std::vector<detail::TerrainEditedColumn>>(
				EditedColumns(volume->Bricks(), *old.Columns, changed)
			);
			TerrainGathered gathered{
				std::move(volume), std::move(columns), std::move(regions), changes, members
			};
			store.SetResource(TerrainGathered(gathered));
			return gathered;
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
	}

	TerrainField TerrainSnapshot::Field() const {
		return {Height != nullptr ? GroundHeight : nullptr, this, Volume.get(), VoxelSize, Rivers.get()};
	}

	std::array<double, 2> TerrainSnapshot::Heights() const {
		std::array<double, 2> range{0.0, 0.0};
		bool any = Height != nullptr;
		if (any) range = {-double(VerticalExtent), double(VerticalExtent)};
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
		// Gives the ground its rivers, or the ground of the rivers there were before while
		// new ones grow.
		void FindRivers(ecs::Store &store, float catchment, TerrainWait wait, TerrainSnapshot &snapshot) {
			const auto *held = store.Resource<TerrainRivers>();
			TerrainRivers rivers = held != nullptr ? *held : TerrainRivers{};
			const TerrainRivers before = rivers;
			const RiverRecipe wanted{snapshot.Height, snapshot.Seed, snapshot.VerticalExtent, catchment};
			if (rivers.Shown == nullptr || rivers.Shown->Recipe() != wanted) {
				const bool waits =
					wait == TerrainWait::Always || (wait == TerrainWait::Start && rivers.Shown == nullptr);
				// Letting go of rivers that are half grown waits for the task at work on them.
				// A seed that somebody drags along would stop every frame for that, so those
				// for a passed one are finished first.
				const bool passed = rivers.Next != nullptr && rivers.Next->Recipe() != wanted;
				if (rivers.Next == nullptr || (passed && (waits || rivers.Next->Take(false) != nullptr)))
					rivers.Next = detail::RiverGrowth::Of(wanted);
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
			const RiverRecipe &shown = rivers.Shown->Recipe();
			snapshot.Height = shown.Height;
			snapshot.Seed = shown.Seed;
			snapshot.VerticalExtent = shown.VerticalExtent;
			snapshot.Rivers = rivers.Shown->Take(false);
		}
	}

	TerrainSnapshot TerrainSnapshotOf(ecs::Store &store, TerrainWait wait) {
		const Terrain recipe = TerrainSettings(store);
		const SmoothTerrain settings = SmoothTerrainSettings(store);
		TerrainSnapshot snapshot;
		snapshot.Volume = GatherTerrain(store).Volume;
		snapshot.Height = recipe.Enabled ? FindTerrainGenerator(recipe.Generator) : nullptr;
		snapshot.Seed = recipe.Seed;
		snapshot.VerticalExtent = std::min(recipe.VerticalExtent, MAXIMUM_VERTICAL);
		snapshot.VoxelSize = settings.VoxelSize;
		if (snapshot.Height != nullptr && settings.RiverCatchment > 0.0f &&
			IsIslandGenerator(recipe.Generator))
			FindRivers(store, settings.RiverCatchment, wait, snapshot);
		uint64_t key = TerrainMix(snapshot.Seed, snapshot.Height != nullptr ? recipe.Generator.Id() : 0);
		key = TerrainMix(key, std::bit_cast<uint32_t>(snapshot.VerticalExtent));
		key = TerrainMix(key, std::bit_cast<uint32_t>(snapshot.VoxelSize));
		if (snapshot.Rivers != nullptr) key = TerrainMix(key, snapshot.Rivers->Signature());
		snapshot.Recipe = key == 0 ? 1 : key;
		return snapshot;
	}

	std::shared_ptr<const std::vector<detail::TerrainEditedColumn>>
	detail::TerrainEditedColumnsOf(ecs::Store &store) {
		return GatherTerrain(store).Columns;
	}

	bool SetTerrainBricks(ecs::Store &store, std::span<const TerrainPlacedBrick> bricks) {
		const ecs::Entity terrain = TerrainInstanceOf(store);
		const ecs::ClassId regionClass = ecs::Classes::Find(RegionName());
		if (terrain == ecs::NULL_ENTITY || !regionClass.IsValid() || store.AdoptOnly()) return false;
		if (bricks.empty()) return true;

		using Place = std::array<int32_t, 3>;
		// By region, and in one as they came: of two with one key the last counts.
		std::vector<std::pair<Place, const TerrainPlacedBrick *>> rows;
		rows.reserve(bricks.size());
		size_t more = 0;
		for (const TerrainPlacedBrick &brick : bricks) {
			const Place place{brick.Key.X >> 1, brick.Key.Y >> 1, brick.Key.Z >> 1};
			for (const int32_t part : place)
				if (part < -MAXIMUM_REGION || part >= MAXIMUM_REGION) return false;
			rows.emplace_back(place, &brick);
			more += brick.Brick != nullptr ? 1 : 0;
		}
		std::ranges::stable_sort(rows, {}, [](const auto &row) { return row.first; });
		struct Change {
			Place At{};
			// Its rows in `rows`.
			size_t First = 0, Last = 0;
			ecs::Entity Held = ecs::NULL_ENTITY;
		};
		std::vector<Change> changed;
		for (size_t index = 0; index < rows.size(); ++index) {
			if (changed.empty() || changed.back().At != rows[index].first)
				changed.push_back({rows[index].first, index});
			changed.back().Last = index + 1;
		}
		store.Each<const TerrainRegion>([&](ecs::Entity entity, const TerrainRegion &region) {
			const Place place{region.X, region.Y, region.Z};
			const auto at = std::ranges::lower_bound(changed, place, {}, &Change::At);
			if (at == changed.end() || at->At != place) return;
			// The one `GatherTerrain` reads.
			if (at->Held == ecs::NULL_ENTITY || entity.Id < at->Held.Id) at->Held = entity;
		});
		const auto volume = GatherTerrain(store).Volume;
		if (volume->Bricks().size() + more > MAX_TERRAIN_BRICKS) {
			for (const TerrainPlacedBrick &brick : bricks)
				if (brick.Brick != nullptr && volume->Find(brick.Key) != nullptr) --more;
			if (volume->Bricks().size() + more > MAX_TERRAIN_BRICKS) return false;
		}

		for (const auto &[place, begin, end, held] : changed) {
			const bool stands = held != ecs::NULL_ENTITY;
			TerrainRegion region;
			if (stands)
				region = *store.Get<TerrainRegion>(held);
			else
				region.X = place[0], region.Y = place[1], region.Z = place[2];
			for (size_t index = begin; index < end; ++index) {
				const TerrainPlacedBrick *const row = rows[index].second;
				const size_t slot = BrickInRegion(row->Key);
				region.Bricks[slot] = row->Brick;
				region.Signatures[slot] = row->Brick == nullptr ? 0
										  : row->Signature != 0 ? row->Signature
																: TerrainBrickSignature(*row->Brick);
			}
			Sign(region);
			const bool empty =
				std::ranges::all_of(region.Bricks, [](const auto &brick) { return brick == nullptr; });
			if (stands) {
				if (empty)
					store.DestroyInstance(held);
				else if (region.Key != store.Get<TerrainRegion>(held)->Key)
					store.Set(held, std::move(region));
				continue;
			}
			if (empty) continue;
			const ecs::Entity made = store.CreateInstance(regionClass, "TerrainRegion");
			if (made == ecs::NULL_ENTITY) return false;
			store.Set(made, std::move(region));
			store.SetParent(made, terrain);
		}
		return true;
	}

	bool EditTerrain(ecs::Store &store, const TerrainEdit &edit) {
		ENGINE_PROFILE_CAT("edit terrain", core::ProfileCategory::Terrain);
		const TerrainSnapshot snapshot = TerrainSnapshotOf(store);
		std::vector<TerrainPlacedBrick> made;
		return WorkOutTerrainEdit(snapshot.Field(), edit, made) && SetTerrainBricks(store, made);
	}

	void ChangedTerrainBricks(
		const TerrainVolume &before, const TerrainVolume &after, std::vector<TerrainBrickKey> &out
	) {
		out.clear();
		const auto old = before.Bricks(), now = after.Bricks();
		size_t left = 0, right = 0;
		while (left < old.size() || right < now.size()) {
			const bool gone = right == now.size() || (left < old.size() && old[left].Key < now[right].Key);
			const bool fresh = left == old.size() || (right < now.size() && now[right].Key < old[left].Key);
			if (gone)
				out.push_back(old[left++].Key);
			else if (fresh)
				out.push_back(now[right++].Key);
			else {
				if (old[left].Signature != now[right].Signature) out.push_back(now[right].Key);
				++left, ++right;
			}
		}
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
		if (rows.empty()) return PlainLayers(TerrainSettings(store).VerticalExtent);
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
			bool Any = false;

			void Hold(const TerrainField &field, int32_t x, int32_t z) {
				if (Any && Low[0] == x && Low[1] == z) return;
				Any = true;
				Low = {x, z};
				for (int32_t column = 0; column < 4; ++column)
					Heights[size_t(column)] = field.HeightAt(x + (column & 1), z + (column >> 1));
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
		columns.Hold(field, low[0], low[2]);
		std::array<float, 8> corners{};
		for (int32_t index = 0; index < 8; ++index) {
			const int32_t right = index & 1, back = index >> 2;
			corners[size_t(index)] = field.DistanceAt(
				low[0] + right,
				low[1] + ((index >> 1) & 1),
				low[2] + back,
				columns.Heights[size_t(right + 2 * back)]
			);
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

	namespace {
		// Whether a place in voxels can be told from the next one.
		bool InReach(double x, double z) {
			return std::abs(x) < double(1 << 27) && std::abs(z) < double(1 << 27);
		}
	}

	bool TerrainFootingAt(const TerrainSnapshot &ground, double x, double z, TerrainFooting &out) {
		const double voxel = ground.VoxelSize;
		if (!InReach(x / voxel, z / voxel)) return false;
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

	bool TerrainHit(
		const TerrainSnapshot &ground,
		const std::array<double, 3> &from,
		const core::Vector3 &direction,
		double reach,
		std::array<double, 3> &hit
	) {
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
			MAXIMUM_REGION_BYTES,
			RegionRevision
		);
		ecs::Components::Register<TerrainLayer>("scene.TerrainLayer", WriteLayers, ReadLayers);
		// Gathered again wherever it is needed, so a snapshot holds none of it.
		ecs::Components::Register<TerrainGathered>(
			"scene.TerrainGathered",
			[](core::ByteWriter &, const void *, size_t) {},
			[](core::ByteReader &, void *destination, size_t count) {
				auto *rows = static_cast<TerrainGathered *>(destination);
				for (size_t index = 0; index < count; ++index)
					rows[index] = {};
			}
		);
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
			 "Square kilometres of land that make a stream on a smooth Island, 0 for no rivers. Less "
			 "makes more streams."},
		};
		Classes::Document(terrain, TERRAIN_DOCS);

		const ecs::ClassId region =
			Classes::Register("TerrainRegion", instance, std::array{ecs::Components::Of<TerrainRegion>()});
		Classes::SetCreatable(region, false);
		Classes::SetStudioVisible(region, false);
		Classes::Computed(region, RegionBricksProperty());
		TagDeclaredProperties(region, core::Name("Terrain"));
		constexpr ecs::PropertyDoc REGION_DOCS[] = {
			{"Bricks", "The edited ground of one cube, 32 voxels a side, packed as text for a saved file."},
		};
		Classes::Document(region, REGION_DOCS);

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
		Classes::ClampedProperty<&TerrainLayer::TurfHeight, LAYER_TURF_HEIGHT[0], LAYER_TURF_HEIGHT[1]>(
			layer, "TurfHeight"
		);
		Classes::ClampedProperty<&TerrainLayer::TurfFrom, LAYER_FROM[0], LAYER_FROM[1]>(layer, "TurfFrom");
		Classes::ClampedProperty<&TerrainLayer::TurfSize, LAYER_TURF_SIZE[0], LAYER_TURF_SIZE[1]>(
			layer, "TurfSize"
		);
		Classes::Property<&TerrainLayer::TurfColour>(layer, "TurfColor");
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
			{"MinimumHeight", "Lowest ground it grows on, in metres above the world's zero."},
			{"MaximumHeight", "Highest ground it grows on, in metres above the world's zero."},
			{"SlopeBlend", "Degrees over which it fades out at the ends of its slopes."},
			{"HeightBlend", "Metres over which it fades out at the ends of its heights."},
			{"From",
			 "Metres from the eye at which it starts to show, for a forest that is trees near by; 0 always."},
			{"CrownSize", "Metres between the tree tops drawn on a layer with a From; 0 for an even cover."},
			{"NearWater",
			 "Metres from the edge of a river or pond of the ground that it covers, with the bed; 0 is "
			 "everywhere."},
			{"TurfHeight", "Metres its far grass stands: slices of the ground and no plants; 0 is none."},
			{"TurfFrom", "Metres from the eye at which that grass is whole, past the last real plant."},
			{"TurfSize", "Metres between the tufts of that grass."},
			{"TurfColor",
			 "What colour the blades of that grass are, times the colour of the ground under them."},
			{"Grows", "Whether it covers ground by itself; off leaves it to brushes and scripts."},
		};
		Classes::Document(layer, LAYER_DOCS);
	}
}
