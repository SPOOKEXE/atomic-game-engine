#pragma once

// The land of one round body: its height and its climate at a place on it.
//
// Both are pure functions of the planet's numbers, its map and the direction from its
// middle. They give the same bits on every machine, because servers and clients stand on them.
//
// @tier L7 · shared

#include <engine/scene/planets/Planets.hpp>

#include <cstdint>
#include <memory>
#include <span>

namespace engine::scene {
	// What the bake left: see `PlanetMap.hpp`.
	class PlanetMap;
	// See `PlanetRivers.hpp`.
	//@{
	class PlanetRivers;
	struct PlanetRiver;
	//@}

	namespace detail {
		struct LandNumbers;
	}

	// What grows and lies at a place.
	struct PlanetClimate {
		// Mean degrees Celsius.
		float Temperature = 15.0f;
		// 0 is a desert, 1 a rain forest.
		float Moisture = 0.5f;
		// 0 is soft sediment, 1 hard rock.
		float Rock = 0.5f;
	};

	// The lake round a place.
	struct PlanetLake {
		// 0 to 1, how much of what lies round it is this lake. Its shore runs near a half, and
		// ground that is no part of it stands over its level for as long as this is over zero.
		double Share = 0.0;
		// Of its water, in metres over the planet's `Radius`.
		double Level = 0.0;
	};

	// The land of one body, made once and never changed. Any thread may ask it.
	class PlanetGround {
	  public:
		// Lays the rivers of a map on the calling thread, a second or more for a large one, unless
		// `Ready` had them laid before.
		//
		// @param planet Sanitized by this call.
		// @param map    Of the land, or null for a ball of noise.
		// @threadsafe
		static std::shared_ptr<const PlanetGround>
		Make(const TerrainPlanet &planet, std::shared_ptr<const PlanetMap> map);

		// Whether `Make` has what it needs and takes no time. When it does not, this sets workers to
		// lay the rivers and says no until they are done. Without workers it lays them here.
		//
		// @threadsafe
		static bool Ready(const TerrainPlanet &planet, const std::shared_ptr<const PlanetMap> &map);

		// Metres over the planet's `Radius`, below zero under it.
		//
		// @param way From the middle to the place, of length one.
		// @threadsafe
		double HeightAt(const PlanetPlace &way) const;
		// The same without what is much finer than `cell`, for less: a mesh of cells that wide
		// cannot show it. It is off by less than a tenth of `cell`.
		//
		// @param cell Metres.
		// @threadsafe
		double HeightAt(const PlanetPlace &way, double cell) const;
		// The same for many places, to the same bits, eight of them for the time of about three.
		//
		// @param ways Best in groups of eight that lie together.
		// @param out  As many as `ways`.
		void HeightsAt(std::span<const PlanetPlace> ways, double cell, std::span<double> out) const;
		// @param height Metres over the planet's `Radius`.
		// @threadsafe
		PlanetClimate ClimateAt(const PlanetPlace &way, double height) const;
		// The same with the lake round the place, for no more than the climate alone.
		//
		// @param beside The lake also where its water has run out, see `RunsOut`.
		// @threadsafe
		PlanetClimate ClimateAt(const PlanetPlace &way, double height, PlanetLake &beside) const;
		// The temperature of `ClimateAt` by latitude and height alone, before its borders waver.
		// @threadsafe
		double EvenTemperatureAt(const PlanetPlace &way, double height) const;
		// Whether there is water is for `HeightAt` to say: where it is under the `Level`.
		// @threadsafe
		PlanetLake LakeAt(const PlanetPlace &way) const;
		// Whether the water of the lake beside a place ends before it, because a river that comes
		// out of the lake has begun to fall there. `LakeAt` has none then.
		// @threadsafe
		bool RunsOut(const PlanetPlace &way, const PlanetLake &beside) const;
		// The river whose water a place is in, or else the nearest one.
		//
		// `HeightAt` has its valley and its bed. A place is in its water where `Away` is below zero.
		//
		// @param within Metres from the edge of the water up to which to look. Less costs less, and
		//               past the end of its valley, some hundred metres, none is found.
		// @return False when there is none, and always for a ball of noise.
		// @threadsafe
		bool RiverAt(const PlanetPlace &way, double within, PlanetRiver &out) const;

		// No land is higher and none deeper, in metres over the `Radius`.
		double Highest() const {
			return Top;
		}
		double Lowest() const {
			return Bottom;
		}
		// Of the numbers and the map. Never zero.
		uint64_t Signature() const {
			return Key;
		}
		const TerrainPlanet &Planet() const {
			return Of;
		}
		const PlanetMap *Map() const {
			return Baked.get();
		}
		// All of them, or null where none run.
		const PlanetRivers *AllRivers() const {
			return Rivers.get();
		}

	  private:
		double BakedHeightAt(const PlanetPlace &way, double cell) const;
		detail::LandNumbers Numbers() const;
		// All of `Make` but the rivers.
		static std::shared_ptr<PlanetGround>
		WithoutRivers(const TerrainPlanet &planet, std::shared_ptr<const PlanetMap> map);
		static std::shared_ptr<const PlanetRivers> LayRivers(const PlanetGround &ground);

		// arch-waiver ecs-copy: the numbers this land was made from. It never changes once made, and
		// jobs read it while the store moves on.
		TerrainPlanet Of;
		std::shared_ptr<const PlanetMap> Baked;
		std::shared_ptr<const PlanetRivers> Rivers;
		uint64_t Key = 1;
		double Top = 0.0, Bottom = 0.0;
		// Metres that a cell of the map is wide in the middle of a face.
		double Cell = 1.0;
	};
}
