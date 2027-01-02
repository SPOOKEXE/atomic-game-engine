#pragma once

// The rivers and ponds of a generated land.
//
// They come from the land's own height function: where rain on it would gather and
// which way it would run. One network answers for all of it, so the bed that is cut
// into the ground and the water that lies in it are of one line. It is worked out once
// for a seed and never changes, so any thread may read it.
//
// Every machine works it out for itself and gets the same bits.
//
// @tier L7 · shared

#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/terrain/TerrainIsles.hpp>
#include <engine/scene/terrain/TerrainSurface.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace engine::parallel {
	class TaskScope;
	template <class T> class Task;
}

namespace engine::scene {
	// What a network is worked out from.
	struct RiverRecipe {
		// A land round the world's zero with sea all about it: below zero is sea.
		TerrainHeightFunction Height = nullptr;
		// The land in its place, with streams of a scale to fit, or null.
		std::shared_ptr<const TerrainIsles> Isles;
		uint64_t Seed = 0;
		// Metres that a height of one stands for.
		float VerticalExtent = 0.0f;
		// Square kilometres of land that make a stream when their rain comes together.
		float Catchment = 2.0f;

		// Islands are the same when they grew from the same numbers.
		bool operator==(const RiverRecipe &other) const {
			return Height == other.Height && (Isles == nullptr) == (other.Isles == nullptr) &&
				   (Isles == nullptr || Isles->Signature() == other.Isles->Signature()) &&
				   Seed == other.Seed && VerticalExtent == other.VerticalExtent &&
				   Catchment == other.Catchment;
		}
	};

	// How far from the world's zero, along x and z, rivers are looked for, in metres.
	inline constexpr double RIVER_LAND = 75'008.0;

	// Metres from the eye for each metre of a river's width at which it is painted on the
	// ground and has no water of its own any more: where the cells of the ground have become
	// as wide as it is, and hold no bed for it. Along the widest of the three axes.
	// `river-switch.glsl` has the rest of the rule. What belongs to the water, such as its
	// spray, ends there too.
	//
	// @param detail `SmoothTerrain::Detail`, by which the ground picks its cells.
	constexpr float RiverSwitchMetres(float detail) {
		return 1.05f * float(TERRAIN_CHUNK_CELLS) * detail;
	}

	// One point in the middle of a stream, in metres from the world's zero.
	//
	// Between two points of a stretch the middle runs along
	// `core::CatmullRomPoint` of the four points round it, taken in plan with their Y
	// at zero, and mirrored past the ends: `2 * end - next`. The other values run
	// straight between the points by the same share. The bed is round:
	// `Depth * (1 - side * side)` under the surface, `side` -1 to 1 across `Width` times
	// `RiverNetwork::NarrowingAt`.
	struct RiverPoint {
		float X = 0.0f;
		// Of the surface of the water. Never above that of the point before.
		float Y = 0.0f;
		float Z = 0.0f;
		float Width = 0.0f;
		float Depth = 0.0f;
		// Metres a second towards the next point.
		float Speed = 0.0f;

		bool operator==(const RiverPoint &) const = default;
	};

	// Points in a row from a spring to the sea, a pond or a larger stream. The larger of
	// two streams that meet runs on through the junction, and the last point of the other
	// has the place and the height of a point of it.
	struct RiverStretch {
		static constexpr uint32_t NOWHERE = ~uint32_t(0);

		uint32_t First = 0;
		uint32_t Count = 0;
		// The point of the larger stream it runs into, or `NOWHERE`.
		uint32_t Into = NOWHERE;

		bool operator==(const RiverStretch &) const = default;
	};

	// Still water in a hollow that no stream leaves: an ellipse with a round bed,
	// `Depth * (1 - r * r)` under its surface.
	struct RiverPond {
		float X = 0.0f;
		float Y = 0.0f;
		float Z = 0.0f;
		// Metres from the middle to the edge, along its own x and z.
		float HalfX = 0.0f;
		float HalfZ = 0.0f;
		// Where its own x points in the world, of length one.
		float TurnX = 1.0f;
		float TurnZ = 0.0f;
		float Depth = 0.0f;

		bool operator==(const RiverPond &) const = default;
	};

	// The water nearest a place.
	struct RiverShore {
		// Metres from the edge of the water, below zero in it.
		float Away = 0.0f;
		// The height of the surface there.
		float Surface = 0.0f;
		// Whether it falls there, or is about to, or has just landed.
		bool Falls = false;
	};

	// See the top of the file.
	class RiverNetwork {
	  public:
		// How far from every edge `ShoreAt` finds the water, at least, in metres.
		static constexpr float SHORE = 6.0f;
		// The squares its water is filed under: metres along a side, and how many lie side by
		// side. The first begins at `-RIVER_LAND` on both axes, and rows run along x.
		static constexpr float SQUARE_METRES = 128.0f;
		static constexpr uint32_t SQUARES_ACROSS = uint32_t(2.0 * RIVER_LAND / SQUARE_METRES);

		std::span<const RiverPoint> Points() const {
			return Line;
		}
		// Each before the one it runs into.
		std::span<const RiverStretch> Stretches() const {
			return Runs;
		}
		std::span<const RiverPond> Ponds() const {
			return Still;
		}
		// Where the entries of each square begin in `SquareEntries`, and one more that ends
		// the last.
		std::span<const uint32_t> SquareStarts() const {
			return SquareStart;
		}
		// All water that is or shapes the land in a square: the point a piece of stream starts
		// at, or past the points a pond.
		std::span<const uint32_t> SquareEntries() const {
			return SquareItems;
		}

		// The ground with beds and banks in it.
		//
		// @param x,z    Metres from the world's zero.
		// @param height Of the land there without rivers, in metres.
		// @threadsafe
		float Carve(double x, double z, float height) const;

		// @return False when no water is near.
		// @threadsafe
		bool ShoreAt(double x, double z, RiverShore &out) const;

		// The share of its width that a stream or pond has at a place, 0.68 to 1. The
		// edge wanders in and out by it, so no bank is straight, and the bed is as if the
		// width were that much less. What draws the water may draw it at its whole width:
		// the rest lies under the bank.
		//
		// @threadsafe
		static double NarrowingAt(double x, double z);

		// Of every point, stretch and pond. The same on every machine.
		uint64_t Signature() const {
			return Hash;
		}
		// What it holds, in bytes.
		size_t Bytes() const;

	  private:
		friend class RiverGrower;

		// The line from one point to the next, from the point: `a t + b t^2 + c t^3`.
		struct Curve {
			std::array<float, 3> X{}, Z{};
			// How far it leaves the straight line, and how far the land is over the
			// water at its two ends.
			float Bulge = 0.0f, Cut = 0.0f, NextCut = 0.0f;
			uint32_t Stretch = 0;
		};
		struct Near {
			double Away, Surface, Bed, Cut, Half;
			// Metres of water that lie under the bank there.
			double Spare;
			// Which share of its width the water has there.
			double Narrow;
			// The point its curve starts at, `NO_POINT` for a pond, and how far along it is.
			uint32_t Point;
			double Along;
		};
		static constexpr uint32_t NO_POINT = ~uint32_t(0);
		// The nearest place of a curve that has `narrow` of its width there. False when
		// that is too far to matter.
		bool Nearest(uint32_t point, double x, double z, double narrow, Near &out) const;
		template <class F> void EachNear(double x, double z, F &&with) const;
		// Whether the water drops steeply at a place on a curve or a few metres from it.
		bool FallsAt(uint32_t point, double along) const;

		std::vector<RiverPoint> Line;
		std::vector<Curve> Curves; // By the point they start at.
		std::vector<RiverStretch> Runs;
		std::vector<RiverPond> Still;
		std::vector<float> StillCuts;
		// What is near each square of the land, those of one stretch together: a point,
		// or past the last point a pond.
		std::vector<uint32_t> SquareStart, SquareItems;
		uint64_t Hash = 0;
	};

	// Works a network out as tasks of `scope`, which must outlive it. A second of one
	// thread's time in each three or so, so not for a frame to wait on.
	//
	// @param recipe By value: the work goes on after the caller has returned.
	parallel::Task<std::shared_ptr<const RiverNetwork>>
	GrowRivers(parallel::TaskScope &scope, RiverRecipe recipe);
}
