// See `TerrainMethods.hpp`.

#include "TerrainMethods.hpp"

#include "ArgumentScratch.hpp"

#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainEdits.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace engine::script {
	namespace {
		constexpr const char *TERRAIN_CLASS = "Terrain";
		// What one `FillHeights` reads at most.
		//@{
		constexpr double MOST_HEIGHT_COLUMNS = 4096.0;
		constexpr size_t MOST_HEIGHTS = size_t(1) << 21;
		//@}

		void RequireTerrain(ScriptCall &call) {
			if (call.World().Get<scene::Terrain>(call.Subject()) == nullptr)
				call.Raise("only a Terrain has ground");
		}

		// The ground replicates, so only the machine that owns the world edits it.
		void RequireOwnGround(ScriptCall &call, const char *why = "client scripts cannot change the ground") {
			RequireTerrain(call);
			if ((call.Role().Client && !call.Role().Server) || call.World().AdoptOnly()) call.Raise(why);
		}

		core::Vector3 VectorArgument(ScriptCall &call, size_t index, const char *what) {
			ecs::AttributeValue &value = ArgumentScratch();
			call.ReadAttribute(index, value);
			const core::Vector3 vector =
				value.Type == ecs::PropertyType::Vector3 ? value.Vector3 : core::Vector3{NAN, NAN, NAN};
			if (!std::isfinite(vector.X) || !std::isfinite(vector.Y) || !std::isfinite(vector.Z))
				call.Raise(what);
			return vector;
		}

		std::array<double, 3> PlaceArgument(ScriptCall &call, size_t index) {
			const world::WorldPoint point = world::WorldPointOf(
				call.World(), VectorArgument(call, index, "the ground needs a finite Vector3 position")
			);
			return {point.X, point.Y, point.Z};
		}

		// An optional number, held in a range.
		float NumberOr(ScriptCall &call, size_t index, float fallback, float low, float high) {
			if (call.IsNil(index)) return fallback;
			const double value = call.AsNumber(index);
			if (!(value >= low) || !(value <= high)) call.Raise("a terrain number is out of its range");
			return static_cast<float>(value);
		}

		uint8_t LayerOr(ScriptCall &call, size_t index) {
			if (call.IsNil(index)) return scene::TERRAIN_NATURAL;
			const double layer = call.AsNumber(index);
			if (!(layer >= 0.0) || layer >= double(scene::MAXIMUM_TERRAIN_LAYERS) ||
				layer != std::floor(layer))
				call.Raise("a terrain layer is a whole number from 0 to 15");
			return static_cast<uint8_t>(layer);
		}

		// The place and the size, which every change starts with.
		template <scene::TerrainEditKind Kind, scene::TerrainBrushShape Shape>
		scene::TerrainEdit ReadEdit(ScriptCall &call) {
			RequireOwnGround(call);
			scene::TerrainEdit edit;
			edit.Kind = Kind;
			edit.Shape = Shape;
			edit.Centre = PlaceArgument(call, 0);
			if constexpr (Shape == scene::TerrainBrushShape::Ball) {
				const double radius = call.AsNumber(1);
				if (!(radius > 0.0) || !std::isfinite(radius)) call.Raise("a ball needs a positive radius");
				edit.Extent = core::Vector3{float(radius), float(radius), float(radius)};
			} else {
				const core::Vector3 size = VectorArgument(call, 1, "a block needs a finite Vector3 size");
				if (!(size.X > 0.0f) || !(size.Y > 0.0f) || !(size.Z > 0.0f))
					call.Raise("a block needs a positive size");
				edit.Extent = core::Vector3{size.X * 0.5f, size.Y * 0.5f, size.Z * 0.5f};
			}
			return edit;
		}

		void Apply(
			ScriptCall &call,
			const scene::TerrainEdit &edit,
			scene::TerrainMatter matter = scene::TerrainMatter::Ground
		) {
			call.ReturnBoolean(
				scene::HasSmoothTerrain(call.World()) && scene::EditTerrainSoon(call.World(), edit, matter)
			);
		}

		template <scene::TerrainBrushShape Shape> void Fill(ScriptCall &call) {
			scene::TerrainEdit edit = ReadEdit<scene::TerrainEditKind::Add, Shape>(call);
			edit.Material = LayerOr(call, 2);
			edit.Blend = NumberOr(call, 3, 0.0f, 0.0f, 1.0e4f);
			Apply(call, edit);
		}

		template <scene::TerrainBrushShape Shape> void Dig(ScriptCall &call) {
			scene::TerrainEdit edit = ReadEdit<scene::TerrainEditKind::Subtract, Shape>(call);
			edit.Blend = NumberOr(call, 2, 0.0f, 0.0f, 1.0e4f);
			Apply(call, edit);
		}

		// `FillWaterBall`, `FillWaterBlock`, `DrainBall` and `DrainBlock`.
		template <scene::TerrainEditKind Kind, scene::TerrainBrushShape Shape> void Pour(ScriptCall &call) {
			scene::TerrainEdit edit = ReadEdit<Kind, Shape>(call);
			edit.Blend = NumberOr(call, 2, 0.0f, 0.0f, 1.0e4f);
			Apply(call, edit, scene::TerrainMatter::Water);
		}

		// A block whose top is a list of heights, over the floor at `corner`.
		void FillHeights(ScriptCall &call) {
			RequireOwnGround(call);
			const std::array<double, 3> corner = PlaceArgument(call, 0);
			const double spacing = call.AsNumber(1), columns = call.AsNumber(2);
			if (!(spacing > 0.0) || !std::isfinite(spacing)) call.Raise("heights need a positive spacing");
			if (!(columns >= 2.0) || columns > MOST_HEIGHT_COLUMNS || columns != std::floor(columns))
				call.Raise("heights need 2 to 4096 columns");
			const std::vector<std::byte> bytes = call.AsBytes(3, MOST_HEIGHTS * sizeof(float));
			std::vector<float> heights(bytes.size() / sizeof(float));
			std::memcpy(heights.data(), bytes.data(), heights.size() * sizeof(float));
			const auto across = static_cast<size_t>(columns);
			if (bytes.size() % sizeof(float) != 0 || heights.size() % across != 0 ||
				heights.size() < across * 2)
				call.Raise("heights are float32, whole rows of them, and at least two rows");
			float highest = 0.0f;
			for (const float metres : heights) {
				if (!std::isfinite(metres)) call.Raise("a height is a finite number");
				highest = std::max(highest, metres);
			}
			scene::TerrainEdit edit;
			edit.Kind = scene::TerrainEditKind::Add;
			edit.Shape = scene::TerrainBrushShape::Heights;
			edit.Material = LayerOr(call, 4);
			edit.Blend = NumberOr(call, 5, 0.0f, 0.0f, 1.0e4f);
			// Nothing over the floor is nothing to add.
			if (!(highest > 0.0f)) return call.ReturnBoolean(scene::HasSmoothTerrain(call.World()));
			edit.Extent = {
				float(spacing * (columns - 1.0) * 0.5),
				highest * 0.5f,
				float(spacing * double(heights.size() / across - 1) * 0.5)
			};
			edit.Centre = {corner[0] + edit.Extent.X, corner[1] + edit.Extent.Y, corner[2] + edit.Extent.Z};
			edit.Heights = heights;
			edit.HeightColumns = int32_t(columns);
			Apply(call, edit);
		}

		// `SmoothBall` and `FlattenBall`.
		template <scene::TerrainEditKind Kind> void Even(ScriptCall &call) {
			scene::TerrainEdit edit = ReadEdit<Kind, scene::TerrainBrushShape::Ball>(call);
			edit.Strength = NumberOr(call, 2, 1.0f, 0.0f, 1.0f);
			Apply(call, edit);
		}

		void PaintBall(ScriptCall &call) {
			scene::TerrainEdit edit =
				ReadEdit<scene::TerrainEditKind::Paint, scene::TerrainBrushShape::Ball>(call);
			edit.Material = LayerOr(call, 2);
			Apply(call, edit);
		}

		void GetDistance(ScriptCall &call) {
			RequireTerrain(call);
			const std::array<double, 3> place = PlaceArgument(call, 0);
			scene::BringTerrainEdits(call.World(), place, place);
			const scene::TerrainSnapshot ground = scene::TerrainSnapshotOf(call.World());
			float distance = 0.0f;
			if (!scene::TerrainDistanceTo(ground, place, distance)) return call.ReturnNil();
			call.ReturnNumber(distance);
		}

		void FindGround(ScriptCall &call) {
			RequireTerrain(call);
			const std::array<double, 3> from = PlaceArgument(call, 0);
			const core::Vector3 line = VectorArgument(call, 1, "FindGround needs a finite Vector3 direction");
			const double length =
				std::sqrt(double(line.X) * line.X + double(line.Y) * line.Y + double(line.Z) * line.Z);
			if (!(length > 0.0)) return call.ReturnNil();
			const core::Vector3 way{float(line.X / length), float(line.Y / length), float(line.Z / length)};
			scene::BringTerrainEditsAlong(call.World(), from, way, length);
			std::array<double, 3> hit{};
			if (!scene::TerrainHit(scene::TerrainSnapshotOf(call.World()), from, way, length, hit))
				return call.ReturnNil();
			ecs::AttributeValue place;
			place.Type = ecs::PropertyType::Vector3;
			place.Vector3 = world::LocalPositionOf(call.World(), {hit[0], hit[1], hit[2]});
			call.ReturnAttribute(place);
		}

		constexpr const char *SERVER_KNOWS = "only the server knows what of the ground was edited";

		void GetEditedRegions(ScriptCall &call) {
			RequireOwnGround(call, SERVER_KNOWS);
			std::vector<std::string> names;
			for (const scene::TerrainRegionKey &key : scene::EditedTerrainRegions(call.World()))
				names.push_back(scene::TerrainRegionName(key));
			call.ReturnStrings(std::vector<std::string_view>(names.begin(), names.end()));
		}

		scene::TerrainRegionKey RegionArgument(ScriptCall &call) {
			const auto key = scene::ParseTerrainRegionName(call.AsString(0));
			if (!key) call.Raise("that is no key of a terrain region");
			return *key;
		}

		void ReadRegion(ScriptCall &call) {
			RequireOwnGround(call, SERVER_KNOWS);
			std::vector<std::byte> bytes;
			if (!scene::ReadTerrainRegion(call.World(), RegionArgument(call), bytes)) return call.ReturnNil();
			call.ReturnBytes(bytes);
		}

		// The bytes may come from a data store, so they are looked through before anything changes.
		void WriteRegion(ScriptCall &call) {
			RequireOwnGround(call);
			const scene::TerrainRegionKey key = RegionArgument(call);
			const std::vector<std::byte> bytes = call.AsBytes(1, scene::MAXIMUM_TERRAIN_REGION_BYTES);
			if (const char *const fault = scene::WriteTerrainRegion(call.World(), key, bytes))
				call.Raise((std::string("WriteRegion: ") + fault).c_str());
			call.ReturnNil();
		}
	}

	void ClearTerrain(ScriptCall &call) {
		RequireOwnGround(call);
		ecs::Store &store = call.World();
		const bool ground = scene::ClearTerrainEdits(store, scene::TerrainMatter::Ground);
		const bool water = scene::ClearTerrainEdits(store, scene::TerrainMatter::Water);
		call.ReturnBoolean(ground || water);
	}

	std::span<const InstanceMethod> TerrainInstanceMethods() {
		using enum scene::TerrainBrushShape;
		using enum scene::TerrainEditKind;
		static constexpr InstanceMethod METHODS[] = {
			{"FillBall", Fill<Ball>, TERRAIN_CLASS},
			{"FillBlock", Fill<Box>, TERRAIN_CLASS},
			{"FillHeights", FillHeights, TERRAIN_CLASS},
			{"DigBall", Dig<Ball>, TERRAIN_CLASS},
			{"DigBlock", Dig<Box>, TERRAIN_CLASS},
			{"FillWaterBall", Pour<Add, Ball>, TERRAIN_CLASS},
			{"FillWaterBlock", Pour<Add, Box>, TERRAIN_CLASS},
			{"DrainBall", Pour<Subtract, Ball>, TERRAIN_CLASS},
			{"DrainBlock", Pour<Subtract, Box>, TERRAIN_CLASS},
			{"SmoothBall", Even<Smooth>, TERRAIN_CLASS},
			{"FlattenBall", Even<Flatten>, TERRAIN_CLASS},
			{"PaintBall", PaintBall, TERRAIN_CLASS},
			{"GetDistance", GetDistance, TERRAIN_CLASS},
			{"FindGround", FindGround, TERRAIN_CLASS},
			{"GetEditedRegions", GetEditedRegions, TERRAIN_CLASS},
			{"ReadRegion", ReadRegion, TERRAIN_CLASS},
			{"WriteRegion", WriteRegion, TERRAIN_CLASS},
		};
		return METHODS;
	}
}
