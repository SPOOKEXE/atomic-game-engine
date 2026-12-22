#pragma once

// Storm dynamics of the canonical solver: perturbation buoyancy, momentum transport, storm scalars and
// microphysics. `Simulation.cpp` runs these only for a definition whose storm block is enabled.

#include <engine/weather/Simulation.hpp>

namespace engine::weather::detail {
	// Bound of storm buoyancy, one gravity either way, in metres per second squared.
	inline constexpr float STORM_MAXIMUM_BUOYANCY = 9.80665f;
	// Heat that melting ice takes up. Liquid water and cloud have zero enthalpy, so ice holds less than none.
	inline constexpr double FUSION_HEAT_JOULES_PER_KILOGRAM = 334000;
	// Diameter in metres of the mean stone of a mass and count per cubic metre, zero without hail.
	[[nodiscard]] float HailMeanDiameter(float mass, float stones);
	// Largest speed any hailstone falls at, which the substep schedule must cover.
	[[nodiscard]] float MaximumHailFallSpeed();
	// Whether the storm block is canonical and bounded. A disabled block must be all zero.
	[[nodiscard]] bool ValidStorm(const SimulationDefinition &definition);
	// The storm block of validated authored controls; disabled while every storm control is off.
	[[nodiscard]] StormDefinition
	MakeStorm(const scene::WeatherCompute &controls, const SimulationGrid &grid);
	// Replaces the initial temperature, vapour, pressure and horizontal wind with the frame's air.
	void FillStormAir(SimulationState &state, const StormFrame &frame);
	// Momentum transport, buoyancy with condensate loading and wind relaxation into `ForcedCells`.
	void AdvanceStormMomentum(
		const SimulationState &state,
		SimulationWorkspace &workspace,
		const SimulationForcing &forcing,
		float seconds
	);
	// Moves hail with the projected air less each cell's own fall speed. False when a cell would lose
	// more hail than it holds.
	[[nodiscard]] bool TransportHail(
		SimulationState &state,
		SimulationWorkspace &workspace,
		const SimulationForcing &forcing,
		float seconds
	);
	// Transports vapour, cloud and heat into `NextCells`, then solves triggers, condensation, rain
	// evaporation and hail against the transported reservoirs.
	void AdvanceStormScalars(
		SimulationState &state,
		SimulationWorkspace &workspace,
		const SimulationForcing &forcing,
		float seconds
	);
	[[nodiscard]] StormDiagnostics
	DiagnoseStorm(const SimulationState &state, const SimulationWorkspace &workspace);
}
