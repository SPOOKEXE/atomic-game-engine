// The numbers of round bodies, and which way is up near them.

#include "../PropertyTags.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Components.hpp>
#include <engine/ecs/Property.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/scene/terrain/TerrainIsles.hpp>
#include <engine/scene/terrain/TerrainVolume.hpp>
#include <engine/world/WorldOrigin.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>

namespace engine::scene {
	namespace {
		// `HasSea`, `HasAir`, what `LandState` is and whether its `Craters` follow, as bits of one byte in a
		// file.
		constexpr uint8_t SEA_BIT = 1, AIR_BIT = 2, AWAITED_BIT = 4, MISSING_BIT = 8, CRATERS_BIT = 16;

		float Within(float value, const std::array<float, 2> &range, float fallback) {
			return std::isfinite(value) ? std::clamp(value, range[0], range[1]) : fallback;
		}

		// Its floats, in the order of the file.
		template <class P> auto Floats(P &planet) {
			return std::array{
				&planet.Position.X,
				&planet.Position.Y,
				&planet.Position.Z,
				&planet.Radius,
				&planet.SeaLevel,
				&planet.Gravity,
				&planet.Relief,
				&planet.Temperature,
				&planet.LandShare,
				&planet.Age,
			};
		}

		void WritePlanets(core::ByteWriter &writer, const void *source, size_t count) {
			const auto *planets = static_cast<const TerrainPlanet *>(source);
			for (size_t index = 0; index < count; ++index) {
				const TerrainPlanet &planet = planets[index];
				for (const float *const value : Floats(planet))
					writer.WriteFloat(*value);
				writer.WriteUInt32(planet.Seed);
				writer.WriteUInt32(planet.Plates);
				writer.WriteUInt8(uint8_t(
					(planet.HasSea ? SEA_BIT : 0) | (planet.HasAir ? AIR_BIT : 0) |
					(planet.LandState == PlanetLandState::Awaited ? AWAITED_BIT : 0) |
					(planet.LandState == PlanetLandState::Missing ? MISSING_BIT : 0) |
					(planet.Craters != 0.0f ? CRATERS_BIT : 0)
				));
				writer.WriteName(planet.Map);
				if (planet.Craters != 0.0f) writer.WriteFloat(planet.Craters);
			}
		}

		void ReadPlanets(core::ByteReader &reader, void *destination, size_t count) {
			auto *planets = static_cast<TerrainPlanet *>(destination);
			for (size_t index = 0; index < count; ++index) {
				TerrainPlanet planet;
				for (float *const value : Floats(planet))
					*value = reader.ReadFloat();
				planet.Seed = reader.ReadUInt32();
				planet.Plates = reader.ReadUInt32();
				const uint8_t bits = reader.ReadUInt8();
				planet.HasSea = (bits & SEA_BIT) != 0;
				planet.HasAir = (bits & AIR_BIT) != 0;
				planet.LandState = (bits & MISSING_BIT) != 0   ? PlanetLandState::Missing
								   : (bits & AWAITED_BIT) != 0 ? PlanetLandState::Awaited
															   : PlanetLandState::Known;
				planet.Map = reader.ReadName();
				if ((bits & CRATERS_BIT) != 0) planet.Craters = reader.ReadFloat();
				if (reader.Failed()) return;
				planets[index] = SanitizedPlanet(planet);
			}
		}

		struct Offset {
			PlanetPlace Way{};
			double Length = 0.0;
		};
		Offset From(const PlanetPlace &middle, const PlanetPlace &place) {
			const PlanetPlace way{place[0] - middle[0], place[1] - middle[1], place[2] - middle[2]};
			return {way, std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2])};
		}
	}

	TerrainPlanet SanitizedPlanet(TerrainPlanet planet) {
		const TerrainPlanet plain;
		planet.Radius = Within(planet.Radius, PLANET_RADIUS, plain.Radius);
		planet.Position = {
			Within(planet.Position.X, PLANET_PLACE, plain.Position.X),
			Within(planet.Position.Y, PLANET_PLACE, plain.Position.Y),
			Within(planet.Position.Z, PLANET_PLACE, plain.Position.Z)
		};
		const float most = planet.Radius * PLANET_RELIEF_SHARE;
		planet.SeaLevel = std::clamp(Within(planet.SeaLevel, PLANET_SEA, plain.SeaLevel), -most, most);
		planet.Gravity = Within(planet.Gravity, PLANET_GRAVITY, plain.Gravity);
		planet.Relief = std::min(Within(planet.Relief, PLANET_RELIEF, plain.Relief), most);
		planet.Craters = Within(planet.Craters, {0.0f, 1.0f}, plain.Craters);
		planet.Temperature = Within(planet.Temperature, PLANET_TEMPERATURE, plain.Temperature);
		planet.LandShare = Within(planet.LandShare, {0.0f, 1.0f}, plain.LandShare);
		planet.Age = Within(planet.Age, PLANET_AGE, plain.Age);
		planet.Plates = std::clamp(planet.Plates, PLANET_PLATES[0], PLANET_PLATES[1]);
		if (planet.LandState > PlanetLandState::Missing) planet.LandState = PlanetLandState::Known;
		planet.Reserved = {};
		return planet;
	}

	uint64_t PlanetSignature(const TerrainPlanet &planet) {
		uint64_t key = 0x91a2e7;
		for (const float *const value : Floats(planet))
			key = TerrainMix(key, std::bit_cast<uint32_t>(*value == 0.0f ? 0.0f : *value));
		key = TerrainMix(key, planet.Seed);
		key = TerrainMix(key, planet.Plates);
		key = TerrainMix(key, uint64_t(planet.HasSea) | uint64_t(planet.HasAir) << 1);
		if (planet.Craters > 0.0f) key = TerrainMix(key, std::bit_cast<uint32_t>(planet.Craters));
		// The text and not the number of the name, which another run numbers otherwise.
		for (const char letter : planet.Map.Text())
			key = TerrainMix(key, uint8_t(letter));
		return key == 0 ? 1 : key;
	}

	const PlanetSet::Body *PlanetSet::Nearest(const PlanetPlace &place) const {
		const Body *best = nullptr;
		double least = 0.0;
		for (const Body &body : All()) {
			const double away = From(body.Middle, place).Length - double(body.Planet.Radius);
			if (best == nullptr || away < least) best = &body, least = away;
		}
		return best;
	}

	core::Vector3 PlanetSet::UpAt(const PlanetPlace &place) const {
		const Body *const body = Nearest(place);
		if (body == nullptr) return core::Vector3::YAxis;
		const Offset out = From(body->Middle, place);
		// In the very middle every way is out.
		if (!(out.Length > 1.0e-6)) return core::Vector3::YAxis;
		return {
			float(out.Way[0] / out.Length), float(out.Way[1] / out.Length), float(out.Way[2] / out.Length)
		};
	}

	core::Vector3 PlanetSet::GravityAt(const PlanetPlace &place, const core::Vector3 &flat) const {
		if (!Any()) return flat;
		PlanetPlace sum{};
		for (const Body &body : All()) {
			const Offset out = From(body.Middle, place);
			if (!(out.Length > 1.0e-6)) continue;
			const double radius = double(body.Planet.Radius), share = radius / out.Length;
			// Over the ground as the square of the distance, and under it straight down to none.
			const double pull = double(body.Planet.Gravity) * (share < 1.0 ? share * share : 1.0 / share);
			for (size_t axis = 0; axis < 3; ++axis)
				sum[axis] -= out.Way[axis] / out.Length * pull;
		}
		return {float(sum[0]), float(sum[1]), float(sum[2])};
	}

	double PlanetSet::AltitudeAt(const PlanetPlace &place) const {
		const Body *const body = Nearest(place);
		return body == nullptr ? place[1] : From(body->Middle, place).Length - double(body->Planet.Radius);
	}

	PlanetSet PlanetsOf(const ecs::Store &held) {
		PlanetSet set;
		// Walks keep their plans in the store, and so are not const.
		auto &store = const_cast<ecs::Store &>(held);
		// Asked every tick, and most worlds have none.
		if (store.Query<const TerrainPlanet>().Count() == 0) return set;
		const ecs::Entity terrain = TerrainInstanceOf(store);
		if (terrain == ecs::NULL_ENTITY) return set;
		const auto before = [](const TerrainPlanet &a, const TerrainPlanet &b) {
			const auto left = Floats(a), right = Floats(b);
			for (size_t index = 0; index < left.size(); ++index)
				if (*left[index] != *right[index]) return *left[index] < *right[index];
			return a.Seed != b.Seed ? a.Seed < b.Seed : a.Craters < b.Craters;
		};
		store.Each<const TerrainPlanet>([&](ecs::Entity entity, const TerrainPlanet &row) {
			if (!ShapesTerrain(store, entity, terrain)) return;
			const TerrainPlanet planet = SanitizedPlanet(row);
			// By their numbers, for a client need not have made them in the server's order.
			size_t at = set.Count;
			while (at > 0 && before(planet, set.Bodies[at - 1].Planet))
				--at;
			if (at == MAXIMUM_PLANETS) return;
			set.Count = std::min(set.Count + 1, MAXIMUM_PLANETS);
			for (size_t index = set.Count - 1; index > at; --index)
				set.Bodies[index] = set.Bodies[index - 1];
			set.Bodies[at] = {{planet.Position.X, planet.Position.Y, planet.Position.Z}, planet};
		});
		return set;
	}

	PlanetSet LocalPlanetsOf(const ecs::Store &store) {
		PlanetSet set = PlanetsOf(store);
		if (!set.Any()) return set;
		const world::WorldPoint zero = world::WorldPointOf(store, core::Vector3::Zero);
		for (PlanetSet::Body &body : std::span(set.Bodies).first(set.Count))
			body.Middle = {body.Middle[0] - zero.X, body.Middle[1] - zero.Y, body.Middle[2] - zero.Z};
		return set;
	}

	PlanetPlace PlanetWay(double latitude, double longitude) {
		constexpr double DEGREE = std::numbers::pi / 180.0;
		const double ring = std::cos(latitude * DEGREE);
		return {
			ring * std::sin(longitude * DEGREE),
			std::sin(latitude * DEGREE),
			ring * std::cos(longitude * DEGREE)
		};
	}

	PlanetPlace PlanetWindAxis(double x, double z) {
		const double much = std::sqrt(z * z + x * x);
		if (!(much > 1e-6) || !std::isfinite(much)) return {0.0, 1.0, 0.0};
		return {z / much, x / much, 0.0};
	}

	void RegisterTerrainPlanetComponent() {
		ecs::Components::Register<TerrainPlanet>("scene.TerrainPlanet", WritePlanets, ReadPlanets);
	}

	void RegisterTerrainPlanetClass(ecs::ClassId instance) {
		using ecs::Classes;
		const ecs::ClassId planet =
			Classes::Register("TerrainPlanet", instance, std::array{ecs::Components::Of<TerrainPlanet>()});
		Classes::Property<&TerrainPlanet::Map>(planet, "Map");
		Classes::Property<&TerrainPlanet::Seed>(planet, "Seed");
		Classes::Property<&TerrainPlanet::Position>(planet, "Position");
		Classes::ClampedProperty<&TerrainPlanet::Radius, PLANET_RADIUS[0], PLANET_RADIUS[1]>(
			planet, "Radius"
		);
		Classes::ClampedProperty<&TerrainPlanet::SeaLevel, PLANET_SEA[0], PLANET_SEA[1]>(planet, "SeaLevel");
		Classes::ClampedProperty<&TerrainPlanet::Gravity, PLANET_GRAVITY[0], PLANET_GRAVITY[1]>(
			planet, "Gravity"
		);
		Classes::ClampedProperty<&TerrainPlanet::Relief, PLANET_RELIEF[0], PLANET_RELIEF[1]>(
			planet, "Relief"
		);
		Classes::ClampedProperty<&TerrainPlanet::Craters, 0.0f, 1.0f>(planet, "Craters");
		Classes::ClampedProperty<&TerrainPlanet::Temperature, PLANET_TEMPERATURE[0], PLANET_TEMPERATURE[1]>(
			planet, "Temperature"
		);
		Classes::ClampedProperty<&TerrainPlanet::LandShare, 0.0f, 1.0f>(planet, "LandShare");
		Classes::ClampedProperty<&TerrainPlanet::Age, PLANET_AGE[0], PLANET_AGE[1]>(planet, "Age");
		Classes::Property<&TerrainPlanet::Plates>(planet, "Plates");
		Classes::Property<&TerrainPlanet::HasSea>(planet, "HasSea");
		Classes::Property<&TerrainPlanet::HasAir>(planet, "HasAir");
		TagDeclaredProperties(planet, core::Name("Terrain"));
		constexpr ecs::PropertyDoc DOCS[] = {
			{"Map", "The baked map of its land. Empty is a ball of noise."},
			{"Seed", "What makes two planets with the same numbers different."},
			{"Position",
			 "Its middle, in metres from the world's zero. By default the world's zero lies on its "
			 "surface."},
			{"Radius", "Metres from its middle to its zero height, 250 to 10,000,000."},
			{"SeaLevel", "Metres of its sea over its zero height."},
			{"Gravity",
			 "Its pull at Radius in metres per second squared. Falls with the square of the distance."},
			{"Relief", "Metres of the highest land without a map. At most a fifth of the radius."},
			{"Craters",
			 "How thick craters lie on a body without a map, 0 to 1. With any it is the ground of a moon, "
			 "and "
			 "a small body is a lump and no ball."},
			{"Temperature", "Mean degrees Celsius at sea level. The poles are colder and the middle warmer."},
			{"LandShare", "The share of its surface that a bake makes land, 0 to 1."},
			{"Age", "For how many million years a bake moves its plates."},
			{"Plates", "How many plates a bake begins with, 2 to 64."},
			{"HasSea", "Whether it has a sea at `SeaLevel`. Lakes and rivers come with the `Map`."},
			{"HasAir", "Whether it has a sky and clouds."},
		};
		Classes::Document(planet, DOCS);
	}
}
