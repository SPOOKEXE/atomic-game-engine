#pragma once

// Lattice helpers shared by the base solver and its storm dynamics. Neighbour rows come from the
// prepared workspace, so every caller walks cells, axes and faces in the same order.

#include <engine/weather/Simulation.hpp>

#include <cmath>
#include <optional>

namespace engine::weather::detail {
	inline constexpr double KELVIN_OFFSET = 273.15;
	// Marks a face against terrain in `SimulationWorkspace::Neighbors`; `UINT32_MAX` marks an exterior face.
	inline constexpr uint32_t BLOCKED_NEIGHBOR = UINT32_MAX - 1;

	inline bool Bounded(float number, float minimum, float maximum) {
		return std::isfinite(number) && number >= minimum && number <= maximum;
	}

	inline std::array<uint32_t, 3> Coordinate(size_t index, const SimulationGrid &grid) {
		return {
			static_cast<uint32_t>(index % grid.Cells[0]),
			static_cast<uint32_t>((index / grid.Cells[0]) % grid.Cells[1]),
			static_cast<uint32_t>(index / (grid.Cells[0] * grid.Cells[1]))
		};
	}

	inline std::optional<size_t>
	Neighbor(size_t index, size_t axis, int direction, const SimulationGrid &grid) {
		auto coordinate = Coordinate(index, grid);
		const int shifted = static_cast<int>(coordinate[axis]) + direction;
		if (shifted < 0 || shifted >= static_cast<int>(grid.Cells[axis])) {
			if (grid.Boundaries[axis] != SolverBoundary::Periodic) return std::nullopt;
			coordinate[axis] = shifted < 0 ? grid.Cells[axis] - 1 : 0;
		} else
			coordinate[axis] = static_cast<uint32_t>(shifted);
		return coordinate[0] + grid.Cells[0] * (coordinate[1] + grid.Cells[1] * coordinate[2]);
	}

	inline std::optional<size_t>
	Neighbor(size_t index, size_t axis, int direction, const SimulationWorkspace &workspace) {
		const uint32_t neighbor = workspace.Neighbors[index][axis * 2 + (direction > 0 ? 1 : 0)];
		return neighbor >= BLOCKED_NEIGHBOR ? std::nullopt : std::optional<size_t>(neighbor);
	}
	inline bool Exterior(size_t index, size_t axis, int direction, const SimulationWorkspace &workspace) {
		return workspace.Neighbors[index][axis * 2 + (direction > 0 ? 1 : 0)] == UINT32_MAX;
	}
	inline bool OpenFace(const SimulationGrid &grid, size_t axis, int direction) {
		return grid.Boundaries[axis] == SolverBoundary::Open ||
			   (grid.Boundaries[axis] == SolverBoundary::GroundOpen && axis == 1 && direction > 0);
	}
	// Air velocity prescribed outside an open face, along its axis: the forcing, or with storm dynamics
	// the sounding and front at that point.
	inline float OutsideVelocity(
		size_t index,
		size_t axis,
		int direction,
		const SimulationWorkspace &workspace,
		const SimulationForcing &forcing
	) {
		if (!workspace.Storm.Active || axis == 1) return forcing.OpenVelocityMetresPerSecond[axis];
		return StormAirOutside(
				   workspace.Storm, workspace.Grid, Coordinate(index, workspace.Grid), axis, direction
		)
			.WindMetresPerSecond[axis / 2];
	}
	inline float LowVelocity(
		size_t index,
		size_t axis,
		const std::vector<SolverCell> &cells,
		const SimulationWorkspace &workspace,
		const SimulationForcing &forcing,
		float projectionScale = 0
	) {
		const auto &grid = workspace.Grid;
		const auto low = Neighbor(index, axis, -1, workspace);
		if (low) return cells[*low].VelocityMetresPerSecond[axis];
		return Exterior(index, axis, -1, workspace) && OpenFace(grid, axis, -1)
				   ? OutsideVelocity(index, axis, -1, workspace, forcing) -
						 projectionScale * cells[index].ProjectionPressurePascals
				   : 0;
	}
}
