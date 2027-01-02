#pragma once

// Shallow water on a grid of columns: the sums a flood is stepped with.
//
// Each cell holds metres of water over a bed, and each side between two cells
// holds the speed of the water crossing it. A step moves the speeds by the slope
// of the surface, by the momentum the water carries and by the drag of the bed,
// then moves the water by the speeds. What leaves one cell enters the next, so a
// closed basin keeps its volume, and a side takes at most a quarter of a cell a
// step, so no cell is ever asked for water it does not have.
//
// The scheme is the staggered one of Stelling and Duinmeijer (2003), whose
// momentum sum gives bores and dam breaks their right speed. `water-simulate.comp`
// does the same sums on a device, and `engine.render.water-cells-gpu` compares
// the two.
//
// @tier L9 · shared

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace engine::water {
	// Cells along one side of a grid.
	inline constexpr int32_t MAX_SHALLOW_CELLS = 256;
	// Sources and moving bodies one step reads.
	//@{
	inline constexpr size_t MAX_SHALLOW_SOURCES = 16;
	inline constexpr size_t MAX_SHALLOW_BODIES = 64;
	//@}
	// Water thinner than this, in metres, does not run.
	inline constexpr float SHALLOW_FILM = 1.0e-4f;
	// `ShallowGrid::Held` of a cell nothing holds.
	inline constexpr float SHALLOW_FREE = -1.0e9f;
	// `ShallowGrid::Bed` of a cell the water cannot enter.
	inline constexpr float SHALLOW_WALL = 1.0e6f;

	// Columns in rows along X, row after row along Z. Every height is in metres
	// from one datum the caller keeps, so a region may move as a whole.
	struct ShallowGrid {
		int32_t CellsX = 0;
		int32_t CellsZ = 0;
		float CellMetres = 0.5f;
		// The ground under each column.
		std::vector<float> Bed;
		// The surface another body of water holds the cell at, a lake's or a
		// river's, or `SHALLOW_FREE`. What such a cell gains or lends is that
		// body's.
		std::vector<float> Held;
		// Metres of water.
		std::vector<float> Water;
		// Metres per second across the side toward +X, and toward +Z.
		//@{
		std::vector<float> SpeedX;
		std::vector<float> SpeedZ;
		//@}
		// Metres the bodies floating in a column raise its surface by.
		std::vector<float> Raised;

		// Makes the grid dry over a bed at zero.
		void Resize(int32_t cellsX, int32_t cellsZ, float cellMetres);

		[[nodiscard]] size_t Index(int32_t x, int32_t z) const {
			return static_cast<size_t>(z) * static_cast<size_t>(CellsX) + static_cast<size_t>(x);
		}

		// Cubic metres of water in the cells nothing holds.
		[[nodiscard]] double Volume() const;
	};

	// Water let in or drawn off over a disc. Places are metres from the grid's
	// low corner.
	struct ShallowSource {
		float X = 0.0f;
		float Z = 0.0f;
		float Radius = 1.0f;
		// Cubic metres a second; below zero it drains.
		float Rate = 0.0f;
	};

	// A body in the water, which pushes `Volume` cubic metres of it aside.
	struct ShallowBody {
		float X = 0.0f;
		float Z = 0.0f;
		float Radius = 0.5f;
		float Volume = 0.0f;

		friend bool operator==(const ShallowBody &, const ShallowBody &) = default;
	};

	// What one step of a grid reads besides the grid itself.
	struct ShallowInput {
		float Seconds = 1.0f / 60.0f;
		float Gravity = 9.81f;
		// Manning's number of the bed: 0.012 for smooth concrete, 0.03 for a
		// stream, 0.1 for a wood.
		float Roughness = 0.03f;
		// Share of the water's speed lost a second whatever its depth, to the eddies
		// and small waves a cell is too big to hold.
		float Calming = 0.1f;
		// Metres of rain landing on every cell in this step, and of water the
		// ground drinks from each wet one. Give it in lumps of a hundredth of a
		// millimetre and more: less is lost beside a metre of water.
		//@{
		float Rain = 0.0f;
		float Soak = 0.0f;
		//@}
		std::span<const ShallowSource> Sources;
		std::span<const ShallowBody> Bodies;
	};

	// The numbers one piece of a step uses in every cell, worked out once and handed
	// to the processor's loop or to the shader's.
	struct ShallowPiece {
		// Pieces the step is cut into.
		int32_t Pieces = 1;
		float Seconds = 0.0f;
		// `Seconds` over the size of a cell.
		float PerCell = 0.0f;
		float Gravity = 0.0f;
		// Gravity times the square of the roughness.
		float Drag = 0.0f;
		// What `Calming` leaves of a speed, and the share a body in the water holds
		// back.
		//@{
		float Kept = 1.0f;
		float Hold = 0.0f;
		//@}
		// Metres per second, the most a side may run at.
		float Fastest = 0.0f;
	};

	// What one step did, for the water that is accounted for outside the grid.
	struct ShallowReport {
		// Cubic metres that came in as rain and from sources, and that the ground
		// and the drains took.
		//@{
		double Added = 0.0;
		double Removed = 0.0;
		//@}
		// Cubic metres the held cells gained, which their bodies are owed.
		double Lent = 0.0;
		// Metres per second, the fastest side.
		float FastestSpeed = 0.0f;
		float DeepestWater = 0.0f;
		int32_t Steps = 0;
	};

	// Share of the water a body pushes aside that its mound holds. A mound lifts
	// the bodies on it, which then push less aside, a tick later. With all of it, a
	// raft of crates lifts itself by as much as it sank and never comes to rest.
	inline constexpr float SHALLOW_MOUND_SHARE = 0.3f;

	// Cuts a step so that a wave on water `deepest` metres deep crosses no more than
	// an eighth of a cell in a piece, in at most 8. The front of a dam break runs at
	// twice that, which is the most a side may carry. Past eight the wave is slowed
	// instead, by less gravity.
	[[nodiscard]] ShallowPiece PieceOf(const ShallowInput &input, float cellMetres, float deepest);

	// The mound a body raises the surface by: a paraboloid, `Metres` high in the
	// middle. The water runs off it until the surface is level again, and a body
	// that moves leaves waves behind it.
	struct ShallowMound {
		float Radius = 0.0f;
		float Metres = 0.0f;
	};
	[[nodiscard]] ShallowMound MoundOf(const ShallowBody &body, float cellMetres);

	// A source spread over the cells whose middles it covers, as metres a second
	// on each. None when it covers no cell.
	struct ShallowPour {
		float X = 0.0f;
		float Z = 0.0f;
		float Radius = 0.0f;
		float Metres = 0.0f;
	};
	[[nodiscard]] ShallowPour PourOf(const ShallowGrid &grid, const ShallowSource &source);

	// Steps the grid. A held cell is filled to its level first, whose water is not
	// counted: a level that moves is its body's own business.
	//
	// @param gained When not null, one entry a cell. The cubic metres each held
	//               cell gained are added to its own.
	ShallowReport
	StepShallow(ShallowGrid &grid, const ShallowInput &input, std::vector<float> *gained = nullptr);
}
