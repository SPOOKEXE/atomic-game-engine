#pragma once

// The rivers of one round body, from their first cubic metre to the sea or a lake.
//
// The map of a planet says for each of its cells where its water runs and how much. That is a
// river from cell to cell, whose water never rises on the way. All of them make one net for the
// whole ball, so no part of it ends at an edge, and what is asked about a place depends on that
// place alone: a server, its clients and a mesh far off find the same bed.
//
// The ground takes its valleys and beds from here, `PlanetGround::HeightAt`, and the water its
// surfaces.
//
// @tier L7 · shared

#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/Planets.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace engine::scene {
	class PlanetMap;

	// A river at the place of its middle that is nearest to somewhere.
	struct PlanetRiver {
		// Metres from the edge of the water, below zero in it.
		double Away = 0.0;
		// Of the water at rest and of the ground under it there, in metres over the `Radius`.
		//@{
		double Surface = 0.0;
		double Bed = 0.0;
		//@}
		// The way the water runs, of length one, and in metres a second how fast.
		//@{
		PlanetPlace Along{};
		double Speed = 0.0;
		//@}
		// Metres from the middle to an edge, and from the surface to the bed in the middle.
		//@{
		double Half = 0.0;
		double Depth = 0.0;
		//@}
		// The level of the lake it has just come out of, or far under everything.
		double Source = -1.0e9;
	};

	// See the top of the file.
	class PlanetRivers {
	  public:
		// Cubic metres a second from which on water is a river.
		static constexpr double LEAST_FLOW = 0.5;
		// Points of a river for each cell of the map it goes through.
		static constexpr uint32_t POINTS = 16;
		static constexpr uint32_t NOWHERE = ~uint32_t(0);
		// Parts of a course that each fall as the land does: one for each of its points.
		static constexpr uint32_t LEVELS = POINTS;

		// Where a river goes through a cell, or ends in one of the sea or of a lake.
		struct Node {
			PlanetPlace Way{};
			// Metres over the `Radius` of the water, where it ends, and of the still water it all runs
			// to.
			float Level = 0.0f, Ends = 0.0f, Floor = 0.0f;
			// As `PlanetRiver::Source`.
			float Source = -1.0e9f;
			float Width = 0.0f, Depth = 0.0f, Speed = 0.0f;
			// Metres from its water that its valley ends at.
			float Reach = 0.0f;
			// Of the map.
			uint32_t Cell = 0;
			// The next node down, and the largest that runs into this one, or `NOWHERE`.
			uint32_t Next = NOWHERE, Main = NOWHERE;
			// The river it runs into before it is at `Next`, or `NOWHERE`: how far down its own course
			// that is, and how far down the other's, 0 to 1.
			//@{
			uint32_t Into = NOWHERE;
			float End = 1.0f, There = 1.0f;
			//@}
			// Metres its end is moved by to be in the middle of the other.
			std::array<float, 3> Shift{};
			// What is left of the fall from `Level` to `Ends` after each part of its course but the
			// last, 255 for all of it.
			std::array<uint8_t, LEVELS - 1> Down{};
			// How far it swings, less where it is steep.
			float Swing = 1.0f;
		};
		// One point in the middle of a river.
		struct Point {
			PlanetPlace Way{};
			double Level = 0.0, Width = 0.0, Depth = 0.0, Speed = 0.0;
		};

		// @param radius Metres of the ball the map lies on.
		// @param seed   Of `detail::PlacesSeed`, by which the land asks the map beside each place.
		// @param land   The height of a place without rivers, in metres over the `Radius`. Called by
		//               many threads at once.
		// @return Null for a map without a river.
		// @threadsafe
		static std::shared_ptr<const PlanetRivers> Make(
			const PlanetMap &map,
			double radius,
			uint64_t seed,
			const std::function<double(const PlanetPlace &)> &land
		);

		// Whether `Carve` changes anything at the places of a cell of the map.
		bool RunsBy(uint32_t cell) const {
			return !Beside(cell).empty();
		}

		// The ground with valleys and beds in it.
		//
		// @param way  From the middle to the place, of length one.
		// @param cell The place's, `PlanetMap::CellAt`.
		// @param land  Its height without rivers, in metres over the `Radius`.
		// @param rock  Of the map, 0 to 1. A river cuts a gorge where it is hard and steep, and has
		//              a plain where the land is level.
		// @param steep How the map rises there.
		// @param lake  The lake round it. No river but its own cuts through what holds it.
		// @threadsafe
		double Carve(
			const PlanetPlace &way,
			uint32_t cell,
			double land,
			double rock,
			double steep,
			const PlanetLake &lake
		) const;

		// The river whose water a place is in, or nearest to.
		//
		// @param within Metres from the edge of the water up to which to look, at most `Reach`.
		// @return False when there is none.
		// @threadsafe
		bool At(const PlanetPlace &way, uint32_t cell, double within, PlanetRiver &out) const;

		// Metres from its water that the widest valley ends at.
		double Reach() const {
			return Widest;
		}

		std::span<const Node> Nodes() const {
			return Held;
		}
		// The points from a node to the next one, or to the river it runs into before that.
		//
		// @param node One that has a `Next`.
		// @threadsafe
		std::array<Point, POINTS + 1> PointsFrom(uint32_t node) const;

		// What it holds, in bytes.
		size_t Bytes() const;

	  private:
		struct Course;
		struct Near;
		const Course &CourseOf(uint32_t node) const;
		void Trace(uint32_t node, Course &out) const;
		// How far down its drawn course a river is as low as where it ends.
		double FallsOf(uint32_t node) const;
		// Of its water, `share` of the way down its drawn course.
		double LevelAt(uint32_t node, double share) const;
		// Where one first comes into the water of another, or over to its other side.
		struct Meeting;
		bool Meet(const Course &mine, const Course &other, Meeting &out) const;
		// Ends every river where it comes into the water of another, so none cross.
		//@{
		void JoinAtNodes();
		void JoinAcross(const PlanetMap &map);
		//@}
		// The rivers that end at each node are those of `ending` from `first` of it on.
		void Endings(std::vector<uint32_t> &first, std::vector<uint32_t> &ending) const;
		// Calls `with` with the nearest place of each river that may matter `within` metres off.
		template <class F>
		void EachNear(const PlanetPlace &way, uint32_t cell, double within, F &&with) const;
		std::span<const uint32_t> Beside(uint32_t cell) const;

		std::vector<Node> Held;
		// By cell of the map: whether a river is near, 64 to a word, how many such cells came before
		// each word, and by those the nodes whose rivers they are.
		//@{
		std::vector<uint64_t> Wet;
		std::vector<uint32_t> Before, First, Items;
		//@}
		double Radius = 1.0, Cell = 1.0, Widest = 0.0, Sea = -1.0e9;
		uint64_t Seed = 0;
		// Of this net and no other of the process, for what threads keep of it.
		uint64_t Name = 0;
	};
}
