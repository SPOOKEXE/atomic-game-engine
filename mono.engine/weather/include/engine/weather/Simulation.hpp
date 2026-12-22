#pragma once

// Fixed canonical constant-density moist-air solver. Full precision state survives cosmetic packing.
// Positive-face velocities form a MAC-style grid; projection pressure is separate from atmospheric pressure.
// @tier L8 shared

#include <engine/weather/Weather.hpp>

#include <array>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace engine::weather {
	// A missing collision-ground sample is explicit, rather than an invented sea-level surface.
	inline constexpr float NO_TERRAIN_HEIGHT = -std::numeric_limits<float>::max();

	// Each axis uses paired periodic, impermeable or prescribed open boundaries.
	enum class SolverBoundary : uint8_t {
		// Identical lattice values meet across opposite faces.
		Periodic,
		// Both exterior faces are impermeable.
		Closed,
		// Both exterior faces use open pressure, a prescribed velocity target and copied inflow scalars.
		Open,
		// The vertical ground is closed; the top uses open pressure, air and scalar boundary conditions.
		GroundOpen
	};
	// The first solver version keeps a bounded uniform grid independent of all viewers.
	struct SimulationGrid {
		// Fixed lattice geometry in cells and metres, with per-axis boundary policy.
		//@{
		std::array<uint32_t, 3> Cells{8, 8, 8};
		std::array<int32_t, 3> Origin{};
		float CellSizeMetres = 64.0f;
		std::array<SolverBoundary, 3> Boundaries{
			SolverBoundary::Periodic, SolverBoundary::Closed, SolverBoundary::Periodic
		};
		// Compares every semantic field for checkpoint and replay verification.
		bool operator==(const SimulationGrid &) const = default;
		//@}
	};
	// Eight FP32 values per canonical cell. Velocities belong to the cell's positive axis faces.
	struct SolverCell {
		// Physical water and thermal values; face velocity and pressure retain full precision.
		//@{
		float VapourKilogramsPerKilogram = 0.012f;
		float CondensateKilogramsPerCubicMetre = 0.0f;
		float TemperatureCelsius = 15.0f;
		float AtmosphericPressurePascals = 101325.0f;
		std::array<float, 3> VelocityMetresPerSecond{};
		float ProjectionPressurePascals = 0.0f;
		// Compares every semantic field for checkpoint and replay verification.
		bool operator==(const SolverCell &) const = default;
		//@}
	};
	static_assert(sizeof(SolverCell) == 32);
	// Tick-stamped external sources and boundary conditions. Records are applied before their tick.
	struct SimulationForcing {
		// Accepted tick, physical forcing rates and exterior reference state.
		//@{
		uint64_t Tick = 0;
		std::array<float, 3> AccelerationMetresPerSecondSquared{};
		std::array<float, 3> OpenVelocityMetresPerSecond{};
		std::array<float, 3> WindTargetMetresPerSecond{};
		float WindRelaxationPerSecond = 0;
		float VapourSourcePerSecond = 0.0f;
		float CondensateSourceKilogramsPerCubicMetrePerSecond = 0.0f;
		float CoolingCelsiusPerSecond = 0.0f;
		SolverCell Inflow;
		// Compares every semantic field for checkpoint and replay verification.
		bool operator==(const SimulationForcing &) const = default;
		//@}
	};
	// Reference air at one altitude, interpolated linearly between levels and held beyond the ends.
	struct StormLevel {
		float AltitudeMetres = 0;
		float TemperatureCelsius = 0;
		float VapourKilogramsPerKilogram = 0;
		// Horizontal X and Z wind, used when `StormDefinition::WindFromLevels` is set.
		std::array<float, 2> WindMetresPerSecond{};
		// Compares every semantic field for checkpoint and replay verification.
		bool operator==(const StormLevel &) const = default;
	};
	// Optional storm dynamics: perturbation buoyancy about a sounding, momentum transport, dry adiabatic
	// cooling, triggered cells, a front, rain evaporation and hail. Disabled, every other field is zero
	// and the solver is the plain moist-air model. A parameter whose strength is zero is zero too.
	struct StormDefinition {
		bool Enabled = false;
		// Whether `Levels` also carry the wind target; otherwise the forcing's uniform target applies.
		bool WindFromLevels = false;
		// Ascending reference profile and its hydrostatic pressure at altitude zero.
		//@{
		uint32_t LevelCount = 0;
		std::array<StormLevel, scene::MAX_WEATHER_LEVELS> Levels{};
		float SurfacePressurePascals = 0;
		//@}
		// Warm, moist bubbles that start storm cells, 0..1 in strength.
		//@{
		float CellStrength = 0;
		float CellSpacingMetres = 0;
		float CellLifetimeSeconds = 0;
		float CellUpdraftMetresPerSecond = 0;
		//@}
		// Temperature drop behind a straight front that stands at the offset along its heading at tick zero.
		//@{
		float FrontDropCelsius = 0;
		float FrontHeadingDegrees = 0;
		float FrontOffsetMetres = 0;
		float FrontSpeedMetresPerSecond = 0;
		float FrontWidthMetres = 0;
		//@}
		// Rate scales of rain evaporation and hail growth, 0..1.
		//@{
		float RainEvaporation = 0;
		float HailIntensity = 0;
		//@}
		// Compares every semantic field for checkpoint and replay verification.
		bool operator==(const StormDefinition &) const = default;
	};
	// Declared numerical model and resource ceilings, including transactional scratch storage.
	struct SimulationDefinition {
		// Versioned identity, canonical geometry, resource ceilings and SI model parameters.
		//@{
		std::string AlgorithmName = "constant-density-moist-air";
		std::string LayerName = "weather";
		uint32_t AlgorithmVersion = 1;
		uint32_t Revision = 1;
		uint32_t Seed = 1;
		// Exact initialization recipe words, retained so checkpoint compatibility includes authored physics.
		std::array<uint32_t, 16> InitializationRecipe{};
		uint64_t WorldEpoch = 1;
		SimulationGrid Grid;
		uint32_t TickRate = 20;
		uint32_t MaximumSubsteps = 128;
		uint32_t ProjectionIterations = 128;
		uint64_t MaximumStateBytes = 32 * 1024 * 1024;
		float DryAirKilogramsPerCubicMetre = 1.225f;
		float DiffusionSquareMetresPerSecond = 0.5f;
		float ReferenceTemperatureCelsius = 15.0f;
		float SaturationVapourRatio = 0.012f;
		float SaturationSlopePerCelsius = 0.06f;
		float PhaseRelaxationPerSecond = 1.0f;
		float LatentHeatJoulesPerKilogram = 2500000.0f;
		float HeatCapacityJoulesPerKilogramCelsius = 1005.0f;
		float BuoyancyMetresPerSecondSquaredPerCelsius = 0.034f;
		float PrecipitationThresholdKilogramsPerCubicMetre = 0.001f;
		float PrecipitationPerSecond = 0.1f;
		float MaximumVelocityMetresPerSecond = 256.0f;
		float MaximumPressureGradientPascalsPerMetre = 64.0f;
		float MaximumDivergencePerSecond = 0.002f;
		uint32_t TerrainRevision = 1;
		float GroundVapourFluxKilogramsPerSquareMetreSecond = 0;
		float RainFallSpeedMetresPerSecond = 10;
		StormDefinition Storm{};
		// Compares every semantic field for checkpoint and replay verification.
		bool operator==(const SimulationDefinition &) const = default;
		//@}
	};
	// Cumulative physical budgets in SI units. Residuals measure error rather than hiding it with a clamp.
	struct SimulationBudget {
		// Initial totals, external changes and measured numerical residuals in SI units.
		//@{
		double InitialWaterKilograms = 0;
		double SourceWaterKilograms = 0;
		double BoundaryWaterKilograms = 0;
		double PrecipitationWaterKilograms = 0;
		double WaterResidualKilograms = 0;
		double InitialEnthalpyJoules = 0;
		double ExternalEnthalpyJoules = 0;
		double EnthalpyResidualJoules = 0;
		// Water and moist enthalpy that storm cell triggers added.
		//@{
		double TriggerWaterKilograms = 0;
		double TriggerEnthalpyJoules = 0;
		//@}
		// Hail that reached the ground, apart from the liquid in `PrecipitationWaterKilograms`.
		double HailWaterKilograms = 0;
		// Fusion heat left in the air by hail that reached the ground.
		double HailEnthalpyJoules = 0;
		// Heat the air gained by sinking or, negative, spent by rising through gravity.
		double LiftWorkJoules = 0;
		// Heat the reference profile gained where projection left divergence, a measured numerical error.
		double DivergenceEnthalpyJoules = 0;
		// Compares every semantic field for checkpoint and replay verification.
		bool operator==(const SimulationBudget &) const = default;
		//@}
	};
	// Diagnostics of the last completed storm tick; all zero without storm dynamics.
	struct StormDiagnostics {
		// Strongest updraft at a cell centre.
		float MaximumUpdraftMetresPerSecond = 0;
		// Largest density-current speed sqrt(max(0, -2 * integral(B dz))) over the negatively buoyant
		// air resting on the ground. A diagnostic, never an added acceleration.
		float ColdPoolSpeedMetresPerSecond = 0;
		// Ground covered by air at least one degree colder than the reference.
		float ColdPoolAreaSquareMetres = 0;
		// Ground under a cloudy updraft of at least 3 m/s.
		float CellAreaSquareMetres = 0;
		// Largest mean hail diameter in one cell.
		float MaximumHailDiameterMetres = 0;
		// Compares every semantic field for checkpoint and replay verification.
		bool operator==(const StormDiagnostics &) const = default;
	};
	// Complete authoritative checkpoint state. Only this state, not encoded cells, is replayable.
	struct SimulationState {
		// Complete current grid, retained forcing history and completed-tick diagnostics.
		//@{
		SimulationDefinition Definition;
		uint64_t Tick = 0;
		std::vector<SolverCell> Cells;
		// Accepted column heights use x+Nx*z; solid bits use the same cell order as Cells.
		std::vector<float> GroundHeightMetres;
		std::vector<uint8_t> SolidMask;
		// Falling liquid remains in the water inventory until it reaches terrain or an exterior sink.
		// Liquid sensible heat is omitted from the declared first dry-air/vapour enthalpy model.
		std::vector<float> FallingCondensateKilogramsPerCubicMetre;
		// Hail ice mass and stone count per cubic metre, whose ratio is the mean stone. Both are empty
		// unless the definition grows hail.
		//@{
		std::vector<float> HailKilogramsPerCubicMetre;
		std::vector<float> HailStonesPerCubicMetre;
		//@}
		std::vector<SimulationForcing> ForcingHistory;
		SimulationBudget Budget;
		uint32_t LastSubsteps = 0;
		float LastMaximumDivergencePerSecond = 0;
		StormDiagnostics LastStorm;
		// Compares every semantic field for checkpoint and replay verification.
		bool operator==(const SimulationState &) const = default;
		//@}
	};
	// Reference air at one lattice row, derived from a definition.
	struct StormRow {
		float TemperatureCelsius = 0;
		float VapourKilogramsPerKilogram = 0;
		float PressurePascals = 0;
		// Share of a front's temperature drop that reaches this height.
		float FrontShare = 0;
		std::array<float, 2> WindMetresPerSecond{};
	};
	// One active warm bubble. Its base rests on the ground beneath its centre.
	struct StormTrigger {
		float CentreX = 0;
		float BaseY = 0;
		float CentreZ = 0;
		// Strength times life envelope, 0..1.
		float Amount = 0;
	};
	// Everything one storm tick reads that does not depend on physical cells. The resident GPU solver
	// uploads the same values.
	struct StormFrame {
		bool Active = false;
		// One row per lattice level, then the row above the top.
		std::vector<StormRow> Rows;
		std::vector<StormTrigger> Triggers;
		float TriggerRadiusMetres = 0;
		float TriggerHeightMetres = 0;
		float TriggerTemperatureCelsius = 0;
		// Unit heading, distance along it at this tick, inverse width, drop and cold-air speed.
		//@{
		float FrontCos = 1;
		float FrontSin = 0;
		float FrontDistanceMetres = 0;
		float FrontWidthMetres = 1;
		float FrontDropCelsius = 0;
		float FrontSpeedMetresPerSecond = 0;
		//@}
	};
	// Air of the reference profile, with the colder side of a front blended in.
	struct StormAir {
		float TemperatureCelsius = 0;
		float VapourKilogramsPerKilogram = 0;
		std::array<float, 2> WindMetresPerSecond{};
	};
	// Reusable transactional scratch. Published physical authority remains in SimulationState.
	struct SimulationWorkspace {
		// Derived adjacency and reusable numerical buffers, reset rather than serialized.
		//@{
		SimulationGrid Grid;
		std::vector<std::array<uint32_t, 6>> Neighbors;
		std::vector<SolverCell> ForcedCells;
		std::vector<SolverCell> NextCells;
		std::vector<float> Pressure;
		std::vector<float> NextPressure;
		std::vector<float> Divergence;
		std::vector<uint8_t> TerrainFlags;
		std::vector<uint8_t> PressureNeighborCounts;
		std::vector<uint8_t> SolidMask;
		std::vector<float> GroundHeightMetres;
		std::vector<float> NextFallingCondensate;
		std::vector<float> NextHail;
		std::vector<float> NextHailStones;
		StormFrame Storm;
		SimulationState Trial;
		//@}
	};
	// Detailed refusal leaves the input state unchanged, including tick and budgets.
	enum class SimulationStatus : uint8_t {
		// The entire tick or replay was published.
		Success,
		// Input geometry, state, history or tick is incompatible.
		Invalid,
		// An allocation or bounded replay limit refused the operation.
		BudgetExceeded,
		// The stability schedule or evolved physical limits were exceeded.
		Unstable,
		// The bounded pressure solve did not meet its divergence tolerance.
		ProjectionFailed
	};
	// Validates geometry, finite physics and all replay metadata without allocating.
	[[nodiscard]] bool ValidateSimulation(const SimulationState &state);
	// Bit0 is solid, bit1 is a real ground-contact source face. No device layout is exposed.
	[[nodiscard]] uint32_t SimulationCellFlags(const SimulationState &state, size_t index);
	// Resolves the sounding, triggers and front for the tick that starts at `tick`. Inactive without storm
	// dynamics. Triggers are a pure function of the seed, world epoch and tick; the forcing's wind target
	// carries each one downwind from its birth.
	[[nodiscard]] StormFrame MakeStormFrame(
		const SimulationDefinition &definition,
		const SimulationForcing &forcing,
		uint64_t tick,
		std::span<const float> groundHeightMetres
	);
	// Reference air at a lattice cell; `axis` and `direction` in the second form step one cell outside.
	//@{
	[[nodiscard]] StormAir
	StormAirAt(const StormFrame &frame, const SimulationGrid &grid, const std::array<int32_t, 3> &cell);
	[[nodiscard]] StormAir StormAirOutside(
		const StormFrame &frame,
		const SimulationGrid &grid,
		const std::array<uint32_t, 3> &cell,
		size_t axis,
		int direction
	);
	//@}
	// Builds a validated fixed-domain state with uniform initial conditions. With storm dynamics the
	// sounding and front replace the initial temperature, vapour, pressure and horizontal wind.
	[[nodiscard]] std::optional<SimulationState> CreateSimulation(
		const SimulationDefinition &definition,
		const SolverCell &initial,
		const SimulationForcing &forcing = {},
		std::span<const float> groundHeightMetres = {}
	);
	// Converts authored stateful controls into the declared canonical solver, never a camera LOD.
	[[nodiscard]] std::optional<SimulationDefinition>
	MakeSimulationDefinition(const scene::WeatherCompute &controls, std::string layerName = "weather");
	// Adds bounded, ordered forcing history. Changes before the current tick are refused.
	[[nodiscard]] bool AddSimulationForcing(
		SimulationState &state, const SimulationForcing &forcing, bool replacePending = false
	);
	// Canonical stability schedule depends only on declared physical bounds and accepted forcing.
	[[nodiscard]] std::optional<uint32_t>
	SimulationSubsteps(const SimulationDefinition &definition, const SimulationForcing &forcing);
	// Evolves one fixed weather tick with conservative finite-volume transport and pressure projection.
	[[nodiscard]] SimulationStatus StepSimulation(SimulationState &state);
	// Reuses bounded topology and buffers on an authoritative host without publishing failed trial steps.
	[[nodiscard]] SimulationStatus StepSimulation(SimulationState &state, SimulationWorkspace &workspace);
	// Restores and replays at most maximumTicks. Failure never partially publishes the destination.
	[[nodiscard]] SimulationStatus ReplaySimulation(
		const SimulationState &checkpoint,
		uint64_t targetTick,
		uint32_t maximumTicks,
		SimulationState &destination
	);
	// Total physical water and moist enthalpy use the model's declared constant dry-air density.
	[[nodiscard]] double SimulationWaterKilograms(const SimulationState &state);
	// Includes latent energy stored in vapour, allowing phase conversion to conserve moist enthalpy.
	[[nodiscard]] double SimulationEnthalpyJoules(const SimulationState &state);
	// Temperature that a packed temperature anomaly counts from at one world altitude: the profile's
	// sounding, or its linear lapse without one.
	[[nodiscard]] float EncodingBackgroundCelsius(const EncodingProfile &profile, float altitudeMetres);
	// Quantizes a derived presentation copy; saturation here cannot modify authoritative physics.
	[[nodiscard]] std::optional<std::vector<EncodedCell>>
	PackSimulation(const SimulationState &state, const EncodingProfile &profile);
}
