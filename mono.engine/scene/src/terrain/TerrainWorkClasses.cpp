// The pads and roads of a world: their ranges, their text and bytes, and their classes.
// `TerrainWorks.cpp` has what they do to the ground.

#include "../PropertyTags.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/scene/terrain/TerrainWorks.hpp>

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <utility>

namespace engine::scene {
	namespace {
		// Metres between two points of a road under which the second is left out.
		constexpr float SAME_POINT = 0.05f;

		float Within(float value, const std::array<float, 2> &range, float fallback) {
			return std::isfinite(value) ? std::clamp(value, range[0], range[1]) : fallback;
		}
		int32_t LayerWithin(int32_t layer) {
			return std::clamp(layer, -1, int32_t(MAXIMUM_TERRAIN_LAYERS) - 1);
		}

		uint64_t MixFloats(uint64_t key, std::initializer_list<float> values) {
			for (const float value : values)
				key = TerrainMix(key, std::bit_cast<uint32_t>(value == 0.0f ? 0.0f : value));
			return key;
		}

		void WritePads(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *pads = static_cast<const TerrainPad *>(source);
			for (size_t index = 0; index < count; ++index) {
				const TerrainPad &pad = pads[index];
				for (const float value :
					 {pad.Position.X,
					  pad.Position.Y,
					  pad.Position.Z,
					  pad.Size.X,
					  pad.Size.Y,
					  pad.Turn,
					  pad.Rounding,
					  pad.Blend,
					  pad.Wear})
					writer.WriteFloat(value);
				writer.WriteInt32(pad.Layer);
				writer.WriteBool(pad.FollowsGround);
			}
		}

		void ReadPads(core::ByteReader &reader, void *destination, size_t count) {
			auto *pads = static_cast<TerrainPad *>(destination);
			for (size_t index = 0; index < count; ++index) {
				TerrainPad pad;
				for (float *const value :
					 {&pad.Position.X,
					  &pad.Position.Y,
					  &pad.Position.Z,
					  &pad.Size.X,
					  &pad.Size.Y,
					  &pad.Turn,
					  &pad.Rounding,
					  &pad.Blend,
					  &pad.Wear})
					*value = reader.ReadFloat();
				pad.Layer = reader.ReadInt32();
				pad.FollowsGround = reader.ReadBool();
				if (reader.Failed()) return;
				pads[index] = SanitizedPad(pad);
			}
		}

		void WriteRoads(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *roads = static_cast<const TerrainRoad *>(source);
			for (size_t index = 0; index < count; ++index) {
				const TerrainRoad &road = roads[index];
				const size_t points = std::min(road.Points.size(), MAXIMUM_ROAD_POINTS);
				writer.WriteUInt32(uint32_t(points));
				for (const core::Vector2 &point : std::span(road.Points).first(points)) {
					writer.WriteFloat(point.X);
					writer.WriteFloat(point.Y);
				}
				for (const float value : {road.Width, road.Blend, road.Grade, road.Wear})
					writer.WriteFloat(value);
				writer.WriteInt32(road.Layer);
			}
		}

		void ReadRoads(core::ByteReader &reader, void *destination, size_t count) {
			auto *roads = static_cast<TerrainRoad *>(destination);
			for (size_t index = 0; index < count; ++index) {
				TerrainRoad road;
				const uint32_t points = reader.ReadUInt32();
				if (points > MAXIMUM_ROAD_POINTS || points * sizeof(float) * 2 > reader.Remaining())
					return reader.Fail();
				road.Points.resize(points);
				for (core::Vector2 &point : road.Points) {
					point.X = reader.ReadFloat();
					point.Y = reader.ReadFloat();
				}
				for (float *const value : {&road.Width, &road.Blend, &road.Grade, &road.Wear})
					*value = reader.ReadFloat();
				road.Layer = reader.ReadInt32();
				if (reader.Failed()) return;
				roads[index] = SanitizedRoad(std::move(road));
			}
		}

		ecs::PropertyDescriptor PointsProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("Points");
			property.Type = ecs::PropertyType::String;
			property.Size = sizeof(std::string);
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<TerrainRoad>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const auto *road = store.Get<TerrainRoad>(instance);
				if (road == nullptr) return false;
				*static_cast<std::string *>(out) = WriteRoadPoints(road->Points);
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				std::vector<core::Vector2> points;
				if (!ReadRoadPoints(*static_cast<const std::string *>(value), points)) return false;
				auto *const road = store.GetMutable<TerrainRoad>(instance);
				if (road == nullptr) return false;
				road->Points = std::move(points);
				return true;
			};
			return property;
		}

		// Which layer covers a work. Held in range, as a file and a script may say anything.
		template <class T> ecs::PropertyDescriptor LayerProperty() {
			ecs::PropertyDescriptor property;
			property.Name = core::Name("Layer");
			property.Type = ecs::PropertyType::Int32;
			property.Size = sizeof(int32_t);
			property.Reads = &ecs::ComponentSet::Intern({ecs::Components::Of<T>()});
			property.Writes = property.Reads;
			property.Get = [](const ecs::Store &store, ecs::Entity instance, void *out) -> bool {
				const auto *work = store.Get<T>(instance);
				if (work == nullptr) return false;
				*static_cast<int32_t *>(out) = work->Layer;
				return true;
			};
			property.Set = [](ecs::Store &store, ecs::Entity instance, const void *value) -> bool {
				auto *const work = store.GetMutable<T>(instance);
				if (work == nullptr) return false;
				work->Layer = LayerWithin(*static_cast<const int32_t *>(value));
				return true;
			};
			return property;
		}

		// Calls `with(component)` for those under the world's Terrain.
		template <class T, class F> void EachWork(ecs::Store &store, F &&with) {
			const ecs::Entity terrain = TerrainInstanceOf(store);
			if (terrain == ecs::NULL_ENTITY) return;
			store.Each<const T>([&](ecs::Entity entity, const T &work) {
				if (ShapesTerrain(store, entity, terrain)) with(work);
			});
		}
	}

	TerrainPad SanitizedPad(TerrainPad pad) {
		const TerrainPad plain;
		pad.Position = {
			Within(pad.Position.X, WORK_PLACE, 0.0f),
			Within(pad.Position.Y, WORK_HEIGHT, 0.0f),
			Within(pad.Position.Z, WORK_PLACE, 0.0f)
		};
		pad.Size = {Within(pad.Size.X, PAD_SIZE, plain.Size.X), Within(pad.Size.Y, PAD_SIZE, plain.Size.Y)};
		// One turn is enough, and keeps the sum exact.
		pad.Turn = std::isfinite(pad.Turn)
					   ? float(double(pad.Turn) - 360.0 * std::floor(double(pad.Turn) / 360.0))
					   : 0.0f;
		pad.Rounding = Within(pad.Rounding, {0.0f, std::min(pad.Size.X, pad.Size.Y) * 0.5f}, plain.Rounding);
		pad.Rounding = std::min(pad.Rounding, std::min(pad.Size.X, pad.Size.Y) * 0.5f);
		pad.Blend = Within(pad.Blend, WORK_BLEND, plain.Blend);
		pad.Wear = Within(pad.Wear, {0.0f, 1.0f}, plain.Wear);
		pad.Layer = LayerWithin(pad.Layer);
		return pad;
	}

	TerrainRoad SanitizedRoad(TerrainRoad road) {
		const TerrainRoad plain;
		std::vector<core::Vector2> points;
		for (core::Vector2 point : road.Points) {
			if (!std::isfinite(point.X) || !std::isfinite(point.Y)) continue;
			point = {Within(point.X, WORK_PLACE, 0.0f), Within(point.Y, WORK_PLACE, 0.0f)};
			if (!points.empty() && std::abs(point.X - points.back().X) < SAME_POINT &&
				std::abs(point.Y - points.back().Y) < SAME_POINT)
				continue;
			if (points.size() == MAXIMUM_ROAD_POINTS) break;
			points.push_back(point);
		}
		road.Points = std::move(points);
		road.Width = Within(road.Width, ROAD_WIDTH, plain.Width);
		road.Blend = Within(road.Blend, WORK_BLEND, plain.Blend);
		road.Grade = Within(road.Grade, ROAD_GRADE, plain.Grade);
		road.Wear = Within(road.Wear, {0.0f, 1.0f}, plain.Wear);
		road.Layer = LayerWithin(road.Layer);
		return road;
	}

	std::string WriteRoadPoints(std::span<const core::Vector2> points) {
		std::string text;
		text.reserve(points.size() * 16);
		const auto number = [&](float value) {
			std::array<char, 32> digits{};
			const auto end = std::to_chars(digits.data(), digits.data() + digits.size(), value);
			text.append(digits.data(), end.ptr);
		};
		for (const core::Vector2 &point : points) {
			if (!text.empty()) text += ';';
			number(point.X);
			text += ',';
			number(point.Y);
		}
		return text;
	}

	bool ReadRoadPoints(std::string_view text, std::vector<core::Vector2> &out) {
		std::vector<core::Vector2> points;
		const char *at = text.data();
		const char *const end = at + text.size();
		const auto blank = [&] {
			while (at != end && (*at == ' ' || *at == '\t' || *at == '\n' || *at == '\r'))
				++at;
		};
		const auto number = [&](float &value) {
			blank();
			const auto read = std::from_chars(at, end, value);
			if (read.ec != std::errc() || !std::isfinite(value)) return false;
			at = read.ptr;
			blank();
			return true;
		};
		for (blank(); at != end;) {
			core::Vector2 point;
			if (points.size() == MAXIMUM_ROAD_POINTS || !number(point.X)) return false;
			if (at == end || *at++ != ',' || !number(point.Y)) return false;
			points.push_back(point);
			if (at == end) break;
			if (*at++ != ';') return false;
			blank();
		}
		out = std::move(points);
		return true;
	}

	uint64_t TerrainRoadSignature(const TerrainRoad &road) {
		uint64_t key = MixFloats(0x70ad, {road.Width, road.Blend, road.Grade, road.Wear});
		key = TerrainMix(key, uint32_t(road.Layer));
		for (const core::Vector2 &point : road.Points)
			key = MixFloats(key, {point.X, point.Y});
		return key == 0 ? 1 : key;
	}

	uint64_t TerrainWorksSignature(ecs::Store &store) {
		uint64_t sum = 0;
		EachWork<TerrainPad>(store, [&](const TerrainPad &pad) {
			uint64_t key = MixFloats(
				0x9ad,
				{pad.Position.X,
				 pad.Position.Y,
				 pad.Position.Z,
				 pad.Size.X,
				 pad.Size.Y,
				 pad.Turn,
				 pad.Rounding,
				 pad.Blend,
				 pad.Wear}
			);
			sum += TerrainMix(key, uint64_t(uint32_t(pad.Layer)) << 1 | uint64_t(pad.FollowsGround));
		});
		EachWork<TerrainRoad>(store, [&](const TerrainRoad &road) {
			if (road.Points.size() >= 2) sum += TerrainRoadSignature(road);
		});
		return sum;
	}

	void TerrainWorksOf(ecs::Store &store, std::vector<TerrainPad> &pads, std::vector<TerrainRoad> &roads) {
		EachWork<TerrainPad>(store, [&](const TerrainPad &pad) { pads.push_back(SanitizedPad(pad)); });
		EachWork<TerrainRoad>(store, [&](const TerrainRoad &road) { roads.push_back(SanitizedRoad(road)); });
		// Those that are too many are the same ones on every machine.
		if (roads.size() > MAXIMUM_TERRAIN_ROADS) std::ranges::sort(roads, {}, TerrainRoadSignature);
		if (pads.size() > MAXIMUM_TERRAIN_PADS)
			std::ranges::sort(pads, {}, [](const TerrainPad &pad) {
				return std::array{pad.Position.X, pad.Position.Z, pad.Position.Y, pad.Size.X, pad.Size.Y};
			});
	}

	void RegisterTerrainWorkComponents() {
		ecs::Components::Register<TerrainPad>("scene.TerrainPad", WritePads, ReadPads);
		ecs::Components::Register<TerrainRoad>("scene.TerrainRoad", WriteRoads, ReadRoads);
	}

	void RegisterTerrainWorkClasses(ecs::ClassId instance) {
		using ecs::Classes;
		const ecs::ClassId pad =
			Classes::Register("TerrainPad", instance, std::array{ecs::Components::Of<TerrainPad>()});
		Classes::Property<&TerrainPad::Position>(pad, "Position");
		Classes::Property<&TerrainPad::FollowsGround>(pad, "FollowsGround");
		Classes::Property<&TerrainPad::Size>(pad, "Size");
		Classes::Property<&TerrainPad::Turn>(pad, "Turn");
		Classes::ClampedProperty<&TerrainPad::Rounding, 0.0f, PAD_SIZE[1]>(pad, "Rounding");
		Classes::ClampedProperty<&TerrainPad::Blend, WORK_BLEND[0], WORK_BLEND[1]>(pad, "Blend");
		Classes::ClampedProperty<&TerrainPad::Wear, 0.0f, 1.0f>(pad, "Wear");
		Classes::Computed(pad, LayerProperty<TerrainPad>());
		TagDeclaredProperties(pad, core::Name("Terrain"));
		constexpr ecs::PropertyDoc PAD_DOCS[] = {
			{"Position",
			 "Its middle, in metres from the world's zero. Y is its height when it does not follow the "
			 "ground."},
			{"FollowsGround", "Lays it at the mean height of the ground under it, whatever Y says."},
			{"Size", "Metres along its own x and z."},
			{"Turn", "Degrees it is turned about Y, as a part is."},
			{"Rounding", "Metres of the radius of its corners. Half its size makes it round."},
			{"Blend",
			 "Metres round it over which the ground comes back to what it was, and more where it cuts deep."},
			{"Wear", "0 is a cover with a clean edge, 1 one that plants grow into."},
			{"Layer",
			 "The Index of the TerrainLayer that covers it, or -1 for what covers the ground there."},
		};
		Classes::Document(pad, PAD_DOCS);

		const ecs::ClassId road =
			Classes::Register("TerrainRoad", instance, std::array{ecs::Components::Of<TerrainRoad>()});
		Classes::Computed(road, PointsProperty());
		Classes::ClampedProperty<&TerrainRoad::Width, ROAD_WIDTH[0], ROAD_WIDTH[1]>(road, "Width");
		Classes::ClampedProperty<&TerrainRoad::Blend, WORK_BLEND[0], WORK_BLEND[1]>(road, "Blend");
		Classes::ClampedProperty<&TerrainRoad::Grade, ROAD_GRADE[0], ROAD_GRADE[1]>(road, "Grade");
		Classes::ClampedProperty<&TerrainRoad::Wear, 0.0f, 1.0f>(road, "Wear");
		Classes::Computed(road, LayerProperty<TerrainRoad>());
		TagDeclaredProperties(road, core::Name("Terrain"));
		constexpr ecs::PropertyDoc ROAD_DOCS[] =
			{
				{"Points",
				 "What it runs through, in order, as text: x,z;x,z in metres from the world's zero. "
				 "SetPoints takes "
				 "a list."},
				{"Width", "Metres across."},
				{"Blend",
				 "Metres beside it over which the ground comes back to what it was, and more where it cuts "
				 "deep."},
				{"Grade",
				 "The most it climbs, in metres for each metre along. The ground is cut and filled for it."},
				{"Wear",
				 "0 is paved. 1 is two wheel tracks with plants between them, or one path when it is too "
				 "narrow."},
				{"Layer",
				 "The Index of the TerrainLayer that covers it, or -1 for what covers the ground there."},
			};
		Classes::Document(road, ROAD_DOCS);
	}
}
