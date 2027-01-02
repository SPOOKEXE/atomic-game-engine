#pragma once

// Rain that cuts valleys over a whole ball, and the rivers and lakes that are left.
//
// @tier L7 · shared

#include "Grid.hpp"

#include <cstdint>
#include <vector>

namespace engine::scene::bake {
	// The land at one size of map, by cell. Heights are metres over the sea, below 0 in it.
	struct Land {
		// What the plates gave, which the rain wears down from and never adds to.
		std::vector<float> Given;
		// What is left.
		std::vector<float> Height;
		// Metres of water a year that run off.
		std::vector<float> Runs;
		// 0 to 1, how hard the rock is, and how steep a slope may stand.
		std::vector<float> Rock, Steep;
		// `PlanetCell::Fold`.
		std::vector<uint8_t> Fold;

		bool IsSea(size_t cell) const {
			return Given[cell] < 0.0f;
		}
	};

	// Works out the way of the water from the sea up, on heights with hollows in them.
	class Drainage {
	  public:
		explicit Drainage(const Grid &grid) : Cells(grid) {}

		static constexpr uint8_t NOWHERE = PlanetCell::NOWHERE;
		// Cells of land, each after the one its water runs to.
		std::vector<uint32_t> Order;
		// By cell: the way its water runs, and how high it stands before it can run off.
		std::vector<uint8_t> Down;
		std::vector<float> Level;
		// Cubic metres a year that come by, on a ball of radius one metre, its own among them.
		std::vector<float> Water;

		// @param ends  Whether water that comes to a cell is gone, as in the sea.
		// @param rise  Metres that the water stands higher from cell to cell over a hollow. Zero
		//              makes it level.
		// @return False when it was stopped, and then nothing here is whole.
		bool Flood(
			const std::vector<float> &height,
			const std::vector<uint8_t> &ends,
			double rise,
			uint64_t seed,
			const Watch &watch
		);
		// Sends each cell's water the steepest way in place of the way the flood came.
		void Steepen(uint64_t seed);
		// Leaves no two ways that cross over a corner: both go to the lower of their two ends.
		void Uncross();
		void Gather(const std::vector<float> &runs);

	  private:
		const Grid &Cells;
	};

	// Rains on land for some rounds.
	//
	// @param kilometres The radius of the ball.
	// @param from       How much of the step is done before, and `to` after.
	void WearDown(
		Land &land,
		const Grid &grid,
		double kilometres,
		uint64_t seed,
		int rounds,
		const Watch &watch,
		double from,
		double to
	);
}
