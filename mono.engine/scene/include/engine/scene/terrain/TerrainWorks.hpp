#pragma once

// What people made of the land: level places to build on and roads between them.
//
// A `TerrainPad` levels a place and a `TerrainRoad` cuts and fills a way through the
// ground, both under `Workspace.Terrain`. They are numbers of the recipe and not edits:
// the ground is worked where its height is asked for, at whatever detail that is, so two
// kilometres of road cost no brick of voxels, and taking the road away gives the hill
// back.
//
// They are applied after rivers, and leave the water and its banks alone. A road that
// comes to a stream stops short of it and goes on behind it, at a height for a bridge.
//
// @tier L7 · shared

#include <engine/core/types/Vector2.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/scene/terrain/RiverNetwork.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// Ground levelled for a building.
	struct TerrainPad {
		// Its middle, in metres from the world's zero. Y is its height where it does not
		// follow the ground.
		core::Vector3 Position;
		// Metres along its own x and z.
		core::Vector2 Size{20.0f, 20.0f};
		// Degrees about Y.
		float Turn = 0.0f;
		// Metres of the radius of its corners. Half its size makes it round.
		float Rounding = 3.0f;
		// Metres round it over which the ground comes back to what it was. Where that is far
		// above or below, the bank is wider.
		float Blend = 6.0f;
		// 0 is a cover with a clean edge, 1 one that plants grow into.
		float Wear = 0.5f;
		// The `TerrainLayer` that covers it, or -1 for none.
		int32_t Layer = -1;
		// It lies at the mean height of the ground under it.
		bool FollowsGround = true;

		bool operator==(const TerrainPad &) const = default;
	};

	// A way worn or built through the ground.
	struct TerrainRoad {
		// What it runs through, in order, along x and z in metres from the world's zero. It
		// bends smoothly between them.
		std::vector<core::Vector2> Points;
		float Width = 4.0f;
		// Metres beside it over which the ground comes back to what it was, and more where
		// it cuts deep.
		float Blend = 3.0f;
		// The most it climbs, in metres for each metre along.
		float Grade = 0.16f;
		// 0 is paved. 1 is two wheel tracks with plants between them, or one path when
		// it is too narrow for wheels.
		float Wear = 0.7f;
		// The `TerrainLayer` that covers it, or -1 for none.
		int32_t Layer = -1;

		bool operator==(const TerrainRoad &) const = default;
	};

	// The least and most of their numbers. A script and a file are held to the same.
	//@{
	inline constexpr std::array<float, 2> WORK_PLACE{-75'000.0f, 75'000.0f};
	inline constexpr std::array<float, 2> WORK_HEIGHT{-1'000.0f, 4'000.0f};
	inline constexpr std::array<float, 2> PAD_SIZE{1.0f, 1'000.0f};
	inline constexpr std::array<float, 2> WORK_BLEND{0.5f, 100.0f};
	inline constexpr std::array<float, 2> ROAD_WIDTH{0.5f, 60.0f};
	inline constexpr std::array<float, 2> ROAD_GRADE{0.01f, 1.0f};
	inline constexpr size_t MAXIMUM_TERRAIN_PADS = 1024;
	inline constexpr size_t MAXIMUM_TERRAIN_ROADS = 256;
	// Of one road.
	inline constexpr size_t MAXIMUM_ROAD_POINTS = 1024;
	//@}

	// The same with every number in its range, and the default for one that is none.
	//@{
	TerrainPad SanitizedPad(TerrainPad pad);
	// Also without points that are no numbers, or lie on the one before.
	TerrainRoad SanitizedRoad(TerrainRoad road);
	//@}

	// The points of a road as text, `x,z;x,z`, and back. Reading gives the same numbers.
	//@{
	std::string WriteRoadPoints(std::span<const core::Vector2> points);
	// False when the text is something else, or has too many of them.
	bool ReadRoadPoints(std::string_view text, std::vector<core::Vector2> &out);
	//@}

	// See the top of the file. Made once for its numbers and never changed.
	class TerrainWorks {
	  public:
		// The ground without works, in metres: land and rivers.
		using Ground = float (*)(const void *context, double x, double z);

		// A place in the middle of a road, `STEP` metres or less from the next.
		struct Point {
			float X = 0.0f, Y = 0.0f, Z = 0.0f;
			// Metres that it cuts into the ground or stands over it, near there.
			float Cut = 0.0f;
			// The share of the road's width that is covered here. A worn road that ends in
			// the open gets narrow there.
			float Covered = 1.0f;
		};
		// The points of one road, in a row.
		struct Road {
			uint32_t First = 0, Count = 0;
			float Half = 0.0f, Blend = 0.0f, Wear = 0.0f;
			int32_t Layer = -1;
		};
		// A pad with the height it lies at.
		struct Pad {
			float X = 0.0f, Y = 0.0f, Z = 0.0f;
			float HalfX = 0.0f, HalfZ = 0.0f, Rounding = 0.0f;
			// Where its own x points in the world, of length one.
			float TurnX = 1.0f, TurnZ = 0.0f;
			float Blend = 0.0f, Wear = 0.0f, Cut = 0.0f;
			int32_t Layer = -1;
		};
		// Where a road stops for water: the last place on one side and the first on the
		// other, at the height of the road.
		struct Gap {
			uint32_t Road = 0;
			core::Vector3 From, To;
			// The surface of the water.
			float Water = 0.0f;
		};
		// What covers a place.
		struct Cover {
			// How much of the ground the road or pad takes from plants, 0 to 1.
			float Share = 0.0f;
			// Metres from the edge of the nearest, below zero on it. Large for none near.
			float Away = 1.0e9f;
		};
		// What is near each square of the ground, those of one road together: the point a piece
		// of it starts at, or past the last point a pad.
		struct Squares {
			double LowX = 0.0, LowZ = 0.0, Side = 32.0;
			int32_t Across = 0, Down = 0;
			// Where the items of each square begin, and one more that ends the last.
			std::vector<uint32_t> Start, Items;

			std::span<const uint32_t> At(double x, double z) const;
		};
		static constexpr double STEP = 4.0;
		// How far from an edge `CoverAt` finds it, at least, in metres.
		static constexpr float COVER = 6.0f;

		// @param pads,roads In any order: it makes no difference.
		// @param ground     Must be the same on every machine. Asked only while this runs.
		// @param rivers     May be null.
		// @return Null for no works.
		static std::shared_ptr<const TerrainWorks> Make(
			std::span<const TerrainPad> pads,
			std::span<const TerrainRoad> roads,
			Ground ground,
			const void *context,
			std::shared_ptr<const RiverNetwork> rivers
		);

		// @param height Of the ground there without works, in metres.
		// @threadsafe
		float Shape(double x, double z, float height) const;
		// @threadsafe
		Cover CoverAt(double x, double z) const;

		std::span<const Point> Points() const {
			return Line;
		}
		// The wider before the narrower.
		std::span<const Road> Roads() const {
			return Ways;
		}
		std::span<const Pad> Pads() const {
			return Places;
		}
		std::span<const Gap> Gaps() const {
			return Waters;
		}
		// By square, all whose edge is `COVER` metres away or less.
		Squares CoverSquares() const {
			return File(false);
		}
		// Which of `Roads` was made of the road with this signature, or -1.
		int32_t RoadOf(uint64_t signature) const;

		// Of all of them.
		uint64_t Signature() const {
			return Hash;
		}
		// Of those that shape the ground in a box, zero for none: who keeps something of a
		// place keeps it until this changes.
		uint64_t SignatureOver(const std::array<double, 2> &low, const std::array<double, 2> &high) const;

	  private:
		// A run of points or one pad.
		struct Part {
			std::array<double, 2> Low{}, High{};
			uint64_t Hash = 0;
		};
		struct Near;

		void Trace(std::span<const TerrainRoad> roads);
		// @param banks With those whose banks alone reach a square.
		Squares File(bool banks) const;
		void Grade(size_t road, const TerrainRoad &numbers, Ground ground, const void *context);
		void FindGaps(size_t road);
		void Taper(size_t road);
		void Sign();
		float LevelOf(double x, double z, float height, std::span<const uint32_t> near, uint32_t roads) const;

		std::vector<Point> Line;
		// By point: the road it is of.
		std::vector<uint32_t> Of;
		std::vector<Road> Ways;
		std::vector<uint64_t> WayKeys;
		std::vector<Pad> Places;
		std::vector<Gap> Waters;
		std::vector<Part> Parts;
		Squares Table;
		std::shared_ptr<const RiverNetwork> Rivers;
		uint64_t Hash = 0;
	};

	// The pads and roads under a world's `Terrain`, sanitized.
	void TerrainWorksOf(ecs::Store &store, std::vector<TerrainPad> &pads, std::vector<TerrainRoad> &roads);
	uint64_t TerrainRoadSignature(const TerrainRoad &road);
	// Of a world's pads and roads, whatever their order. Zero for none.
	uint64_t TerrainWorksSignature(ecs::Store &store);

	void RegisterTerrainWorkComponents();
	void RegisterTerrainWorkClasses(ecs::ClassId instance);
}
