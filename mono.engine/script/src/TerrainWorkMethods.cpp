// See `TerrainWorkMethods.hpp`.

#include "TerrainWorkMethods.hpp"

#include <engine/core/Log.hpp>
#include <engine/ecs/Attributes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainWorks.hpp>
#include <engine/script/Codec.hpp>
#include <engine/script/ScriptCall.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace engine::script {
	namespace {
		constexpr const char *WORKED_TERRAIN_CLASS = "Terrain";
		constexpr const char *ROAD_CLASS = "TerrainRoad";
		// What one call reads at most, as `FillHeights` has it.
		//@{
		constexpr double MOST_COLUMNS = 4096.0;
		constexpr double MOST_PLACES = double(1 << 21);
		//@}

		// A grid of places along the ground.
		struct Places {
			double X = 0.0, Z = 0.0, Spacing = 1.0;
			size_t Columns = 0, Rows = 0;
		};

		Places PlacesOf(ScriptCall &call) {
			if (call.World().Get<scene::Terrain>(call.Subject()) == nullptr)
				call.Raise("only a Terrain has ground");
			ecs::AttributeValue corner;
			call.ReadAttribute(0, corner);
			if (corner.Type != ecs::PropertyType::Vector3 || !std::isfinite(corner.Vector3.X) ||
				!std::isfinite(corner.Vector3.Z))
				call.Raise("reading the ground needs a finite Vector3 corner");
			const double spacing = call.AsNumber(1), columns = call.AsNumber(2), rows = call.AsNumber(3);
			if (!(spacing > 0.0) || !std::isfinite(spacing))
				call.Raise("reading the ground needs a positive spacing");
			for (const double count : {columns, rows})
				if (!(count >= 1.0) || count > MOST_COLUMNS || count != std::floor(count))
					call.Raise("reading the ground needs 1 to 4096 columns and rows");
			if (columns * rows > MOST_PLACES)
				call.Raise("reading the ground takes 2097152 places at the most");
			const world::WorldPoint point =
				world::WorldPointOf(call.World(), {corner.Vector3.X, 0.0f, corner.Vector3.Z});
			return {point.X, point.Z, spacing, size_t(columns), size_t(rows)};
		}

		// Fills a float for each place, row by row on every thread there is.
		template <class F> void ReturnPlaces(ScriptCall &call, const Places &places, const F &valueAt) {
			std::vector<float> values(places.Columns * places.Rows);
			parallel::Jobs::For(places.Rows, 1, [&](size_t begin, size_t end) {
				for (size_t row = begin; row < end; ++row)
					for (size_t column = 0; column < places.Columns; ++column)
						values[row * places.Columns + column] = valueAt(
							places.X + double(column) * places.Spacing,
							places.Z + double(row) * places.Spacing
						);
			});
			call.ReturnBytes(std::as_bytes(std::span(values)));
		}

		// Tells once for a world that a grid along x and z says nothing on a planet.
		void RefuseRound(ScriptCall &call, const scene::TerrainSnapshot &ground) {
			static std::atomic<const void *> told = nullptr;
			if (ground.Round != nullptr && told.exchange(&call.World()) != &call.World())
				ENGINE_WARN(
					"terrain: ReadHeights and ReadWater read flat ground, so on a planet they give nothing: "
					"use FindGround"
				);
		}

		void ReadHeights(ScriptCall &call) {
			const Places places = PlacesOf(call);
			const scene::TerrainSnapshot ground = scene::TerrainSnapshotOf(call.World());
			RefuseRound(call, ground);
			const scene::TerrainField field = ground.Field();
			// Of the height that a script calls zero.
			const double zero = world::WorldPointOf(call.World(), {}).Y;
			ReturnPlaces(call, places, [&](double x, double z) {
				return field.Ground != nullptr ? float(field.Ground(field.Context, x, z) - zero) : 0.0f;
			});
		}

		void ReadWater(ScriptCall &call) {
			const Places places = PlacesOf(call);
			const scene::TerrainSnapshot ground = scene::TerrainSnapshotOf(call.World());
			RefuseRound(call, ground);
			ReturnPlaces(call, places, [&](double x, double z) {
				scene::RiverShore shore;
				const bool near = ground.Rivers != nullptr && ground.Rivers->ShoreAt(x, z, shore);
				return near ? std::min(shore.Away, scene::RiverNetwork::SHORE) : scene::RiverNetwork::SHORE;
			});
		}

		ScriptValue PlaceValue(ScriptCall &call, double x, double y, double z) {
			ScriptValue value{ValueTag::Vector3};
			value.Vector = world::LocalPositionOf(call.World(), {x, y, z});
			return value;
		}

		const scene::TerrainRoad &RoadOf(ScriptCall &call) {
			const auto *const road = call.World().Get<scene::TerrainRoad>(call.Subject());
			if (road == nullptr) call.Raise("only a TerrainRoad has points");
			return *road;
		}

		// The works of the ground and which of its roads the subject is, or -1.
		std::pair<std::shared_ptr<const scene::TerrainWorks>, int32_t> FinishedRoad(ScriptCall &call) {
			const uint64_t signature = scene::TerrainRoadSignature(scene::SanitizedRoad(RoadOf(call)));
			const ecs::Entity terrain = scene::TerrainInstanceOf(call.World());
			if (!scene::ShapesTerrain(call.World(), call.Subject(), terrain)) return {nullptr, -1};
			auto works = scene::TerrainSnapshotOf(call.World()).Works;
			const int32_t road = works != nullptr ? works->RoadOf(signature) : -1;
			return {std::move(works), road};
		}

		void GetPath(ScriptCall &call) {
			ScriptValue out{ValueTag::Array};
			const auto [works, index] = FinishedRoad(call);
			if (index >= 0) {
				const scene::TerrainWorks::Road &road = works->Roads()[size_t(index)];
				for (const scene::TerrainWorks::Point &point :
					 works->Points().subspan(road.First, road.Count))
					out.Items.push_back(PlaceValue(call, point.X, point.Y, point.Z));
			}
			call.ReturnValue(out);
		}

		void GetBridges(ScriptCall &call) {
			ScriptValue out{ValueTag::Array};
			const auto [works, index] = FinishedRoad(call);
			if (index >= 0)
				for (const scene::TerrainWorks::Gap &gap : works->Gaps()) {
					if (int32_t(gap.Road) != index) continue;
					ScriptValue width{ValueTag::Number}, water{ValueTag::Number};
					width.Number = works->Roads()[size_t(index)].Half * 2.0;
					water.Number = PlaceValue(call, gap.From.X, gap.Water, gap.From.Z).Vector.Y;
					ScriptValue row{ValueTag::Map};
					row.Entries = {
						{"From", PlaceValue(call, gap.From.X, gap.From.Y, gap.From.Z)},
						{"To", PlaceValue(call, gap.To.X, gap.To.Y, gap.To.Z)},
						{"Width", width},
						{"Water", water},
					};
					out.Items.push_back(std::move(row));
				}
			call.ReturnValue(out);
		}

		void SetPoints(ScriptCall &call) {
			(void)RoadOf(call);
			std::vector<core::Vector3> given;
			call.ReadVectors(0, given);
			if (given.size() > scene::MAXIMUM_ROAD_POINTS) call.Raise("a road has 1024 points at the most");
			std::vector<core::Vector2> points;
			points.reserve(given.size());
			for (const core::Vector3 &point : given) {
				if (!std::isfinite(point.X) || !std::isfinite(point.Z))
					call.Raise("a road runs through finite points");
				const world::WorldPoint place = world::WorldPointOf(call.World(), {point.X, 0.0f, point.Z});
				points.push_back({float(place.X), float(place.Z)});
			}
			call.World().GetMutableImmediate<scene::TerrainRoad>(call.Subject())->Points = std::move(points);
			call.ReturnNil();
		}

		void GetPoints(ScriptCall &call) {
			ScriptValue out{ValueTag::Array};
			const double zero = world::WorldPointOf(call.World(), {}).Y;
			for (const core::Vector2 &point : RoadOf(call).Points)
				out.Items.push_back(PlaceValue(call, point.X, zero, point.Y));
			call.ReturnValue(out);
		}
	}

	std::span<const InstanceMethod> TerrainWorkInstanceMethods() {
		static constexpr InstanceMethod METHODS[] = {
			{"ReadHeights", ReadHeights, WORKED_TERRAIN_CLASS},
			{"ReadWater", ReadWater, WORKED_TERRAIN_CLASS},
			{"SetPoints", SetPoints, ROAD_CLASS},
			{"GetPoints", GetPoints, ROAD_CLASS},
			{"GetPath", GetPath, ROAD_CLASS},
			{"GetBridges", GetBridges, ROAD_CLASS},
		};
		return METHODS;
	}
}
