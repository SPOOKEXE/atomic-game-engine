#include <engine/testing/Suite.hpp>
#include <engine/weather/Consumers.hpp>
#include <engine/weather/Simulation.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

TEST_SUITE_ID("engine.weather.simulation")
TEST_DEPENDS("engine.weather.weather")
TEST_TIER("fast")

using namespace engine::weather;
using Catch::Approx;

namespace {
	SimulationDefinition PassiveDefinition() {
		SimulationDefinition definition;
		definition.Grid.Cells = {4, 4, 4};
		definition.Grid.CellSizeMetres = 8;
		definition.Grid.Boundaries.fill(SolverBoundary::Periodic);
		definition.DiffusionSquareMetresPerSecond = 0;
		definition.PhaseRelaxationPerSecond = 0;
		definition.PrecipitationPerSecond = 0;
		definition.BuoyancyMetresPerSecondSquaredPerCelsius = 0;
		definition.MaximumVelocityMetresPerSecond = 32;
		return definition;
	}

	void Rebaseline(SimulationState &state) {
		state.Budget.InitialWaterKilograms = SimulationWaterKilograms(state);
		state.Budget.InitialEnthalpyJoules = SimulationEnthalpyJoules(state);
	}

	constexpr float DRY_LAPSE_PER_METRE = 9.80665f / 1005;

	// Storm dynamics over a straight sounding that starts at `surface` and cools by `lapse` per metre, dry
	// and calm, in a box with a closed floor and roof. One tick is one second.
	SimulationDefinition SoundingDefinition(
		std::array<uint32_t, 3> cells, float cellSize, float surface, float lapse = DRY_LAPSE_PER_METRE
	) {
		SimulationDefinition definition;
		definition.Grid.Cells = cells;
		definition.Grid.CellSizeMetres = cellSize;
		definition.Grid.Boundaries = {
			SolverBoundary::Periodic, SolverBoundary::Closed, SolverBoundary::Periodic
		};
		definition.TickRate = 1;
		definition.MaximumVelocityMetresPerSecond = 64;
		definition.DiffusionSquareMetresPerSecond = 0;
		definition.PhaseRelaxationPerSecond = 0;
		definition.PrecipitationPerSecond = 0;
		auto &storm = definition.Storm;
		storm.Enabled = true;
		storm.SurfacePressurePascals = 100000;
		storm.LevelCount = 2;
		const float top = static_cast<float>(cells[1] + 1) * cellSize;
		storm.Levels[0] = {0, surface, 0, {}};
		storm.Levels[1] = {top, surface - lapse * top, 0, {}};
		return definition;
	}

	// Residuals close against the water and the heat that moved, not against the whole atmosphere.
	void CheckBudgets(const SimulationState &state) {
		const double water =
			std::max({1.0, SimulationWaterKilograms(state), state.Budget.InitialWaterKilograms});
		CHECK(std::abs(state.Budget.WaterResidualKilograms) < 0.00001 * water);
		CHECK(std::abs(state.Budget.EnthalpyResidualJoules) < 0.000002 * SimulationEnthalpyJoules(state));
		CHECK(std::abs(state.Budget.DivergenceEnthalpyJoules) < 0.00005 * SimulationEnthalpyJoules(state));
	}

	void Advance(SimulationState &state, uint32_t ticks) {
		SimulationWorkspace workspace;
		for (uint32_t tick = 0; tick < ticks; ++tick)
			REQUIRE(StepSimulation(state, workspace) == SimulationStatus::Success);
	}
}

TEST_CASE("fixed grid conserves both water species under constant velocity", "[weather][simulation]") {
	auto definition = PassiveDefinition();
	SolverCell initial;
	initial.VelocityMetresPerSecond = {16, 0, 0};
	auto state = CreateSimulation(definition, initial);
	REQUIRE(state);
	for (size_t index = 0; index < state->Cells.size(); ++index) {
		state->Cells[index].VapourKilogramsPerKilogram = index % 4 == 0 ? 0.024f : 0.004f;
		state->Cells[index].CondensateKilogramsPerCubicMetre = index % 4 == 2 ? 0.002f : 0;
		state->Cells[index].TemperatureCelsius = static_cast<float>(index % 4) * 2;
	}
	Rebaseline(*state);
	const double originalWater = SimulationWaterKilograms(*state);
	const double originalHeat = SimulationEnthalpyJoules(*state);
	for (uint32_t tick = 0; tick < 20; ++tick)
		REQUIRE(StepSimulation(*state) == SimulationStatus::Success);
	CHECK(state->Tick == 20);
	CHECK(SimulationWaterKilograms(*state) == Approx(originalWater).epsilon(0.00001));
	CHECK(SimulationEnthalpyJoules(*state) == Approx(originalHeat).epsilon(0.00001));
	CHECK(state->Budget.SourceWaterKilograms == 0);
	CHECK(state->Budget.BoundaryWaterKilograms == 0);
	for (const auto &cell : state->Cells) {
		CHECK(cell.VapourKilogramsPerKilogram >= 0);
		CHECK(cell.CondensateKilogramsPerCubicMetre >= 0);
		CHECK(cell.VelocityMetresPerSecond[0] == Approx(16));
	}
}

TEST_CASE(
	"phase conversion conserves water and moist enthalpy with latent heating", "[weather][simulation]"
) {
	auto definition = PassiveDefinition();
	definition.PhaseRelaxationPerSecond = 20;
	SolverCell initial;
	initial.VapourKilogramsPerKilogram = 0.03f;
	auto state = CreateSimulation(definition, initial);
	REQUIRE(state);
	const double water = SimulationWaterKilograms(*state);
	const double heat = SimulationEnthalpyJoules(*state);
	REQUIRE(StepSimulation(*state) == SimulationStatus::Success);
	CHECK(state->Cells[0].VapourKilogramsPerKilogram < initial.VapourKilogramsPerKilogram);
	CHECK(state->Cells[0].CondensateKilogramsPerCubicMetre > 0);
	CHECK(state->Cells[0].TemperatureCelsius > initial.TemperatureCelsius);
	CHECK(SimulationWaterKilograms(*state) == Approx(water).epsilon(0.000001));
	CHECK(SimulationEnthalpyJoules(*state) == Approx(heat).epsilon(0.000001));
	initial.VapourKilogramsPerKilogram = 0.001f;
	initial.CondensateKilogramsPerCubicMetre = 0.00001f;
	auto dry = CreateSimulation(definition, initial);
	REQUIRE(dry);
	const double dryWater = SimulationWaterKilograms(*dry);
	const double dryHeat = SimulationEnthalpyJoules(*dry);
	REQUIRE(StepSimulation(*dry) == SimulationStatus::Success);
	CHECK(dry->Cells[0].CondensateKilogramsPerCubicMetre < initial.CondensateKilogramsPerCubicMetre);
	CHECK(dry->Cells[0].VapourKilogramsPerKilogram > initial.VapourKilogramsPerKilogram);
	CHECK(dry->Cells[0].TemperatureCelsius < initial.TemperatureCelsius);
	CHECK(SimulationWaterKilograms(*dry) == Approx(dryWater).epsilon(0.000001));
	CHECK(SimulationEnthalpyJoules(*dry) == Approx(dryHeat).epsilon(0.000001));
}

TEST_CASE("external sources cooling and precipitation have explicit budgets", "[weather][simulation]") {
	auto definition = PassiveDefinition();
	definition.PrecipitationPerSecond = 2;
	definition.Grid.Boundaries[1] = SolverBoundary::Closed;
	SimulationForcing forcing;
	forcing.VapourSourcePerSecond = 0.0001f;
	forcing.CondensateSourceKilogramsPerCubicMetrePerSecond = 0.0002f;
	forcing.CoolingCelsiusPerSecond = 0.5f;
	SolverCell initial;
	initial.CondensateKilogramsPerCubicMetre = 0.005f;
	auto state = CreateSimulation(definition, initial, forcing);
	REQUIRE(state);
	for (uint32_t tick = 0; tick < 20; ++tick)
		REQUIRE(StepSimulation(*state) == SimulationStatus::Success);
	CHECK(state->Budget.SourceWaterKilograms > 0);
	CHECK(state->Budget.PrecipitationWaterKilograms > 0);
	CHECK(state->Cells[0].TemperatureCelsius == Approx(14.5f).margin(0.0001));
	CHECK(std::abs(state->Budget.WaterResidualKilograms) < 0.01);
	CHECK(std::abs(state->Budget.EnthalpyResidualJoules) / state->Budget.InitialEnthalpyJoules < 0.00001);
}

TEST_CASE(
	"terrain blocks transport and ground flux enters only real contact faces", "[weather][simulation]"
) {
	auto definition = PassiveDefinition();
	definition.Grid.Boundaries[1] = SolverBoundary::Closed;
	definition.GroundVapourFluxKilogramsPerSquareMetreSecond = 0.001f;
	definition.DiffusionSquareMetresPerSecond = 2;
	std::vector<float> heights(16, 8);
	auto state = CreateSimulation(definition, SolverCell{}, {}, heights);
	REQUIRE(state);
	for (size_t index = 0; index < 64; ++index) {
		const auto y = (index / 4) % 4;
		CHECK(SimulationCellFlags(*state, index) == (y == 0 ? 1 : y == 1 ? 2 : 0));
	}
	const double water = SimulationWaterKilograms(*state);
	const double heat = SimulationEnthalpyJoules(*state);
	REQUIRE(StepSimulation(*state) == SimulationStatus::Success);
	const double source = 16.0 * 8 * 8 * 0.001 / definition.TickRate;
	CHECK(state->Budget.SourceWaterKilograms == Approx(source).epsilon(0.000001));
	CHECK(SimulationWaterKilograms(*state) == Approx(water + source).epsilon(0.000001));
	CHECK(
		state->Budget.ExternalEnthalpyJoules ==
		Approx(source * definition.LatentHeatJoulesPerKilogram).epsilon(0.000001)
	);
	CHECK(
		SimulationEnthalpyJoules(*state) ==
		Approx(heat + state->Budget.ExternalEnthalpyJoules).epsilon(0.000001)
	);
	for (size_t index = 0; index < 64; ++index) {
		if (!(SimulationCellFlags(*state, index) & 1)) continue;
		CHECK(state->Cells[index].VapourKilogramsPerKilogram == 0);
		CHECK(state->Cells[index].CondensateKilogramsPerCubicMetre == 0);
		CHECK(state->Cells[index].VelocityMetresPerSecond == std::array<float, 3>{});
	}
	definition.Grid.Origin[1] = 4;
	auto detached = CreateSimulation(definition, SolverCell{}, {}, heights);
	REQUIRE(detached);
	REQUIRE(StepSimulation(*detached) == SimulationStatus::Success);
	CHECK(detached->Budget.SourceWaterKilograms == 0);
	auto noGround = CreateSimulation(definition, SolverCell{});
	REQUIRE(noGround);
	REQUIRE(StepSimulation(*noGround) == SimulationStatus::Success);
	CHECK(noGround->Budget.SourceWaterKilograms == 0);
}

TEST_CASE("falling water moves downward before becoming a terrain sink", "[weather][simulation]") {
	auto definition = PassiveDefinition();
	definition.Grid.Boundaries[1] = SolverBoundary::Closed;
	definition.RainFallSpeedMetresPerSecond = 8;
	definition.MaximumVelocityMetresPerSecond = 1;
	std::vector<float> heights(16, 8);
	auto state = CreateSimulation(definition, SolverCell{}, {}, heights);
	REQUIRE(state);
	state->FallingCondensateKilogramsPerCubicMetre[8] = 0.01f;
	Rebaseline(*state);
	const double water = SimulationWaterKilograms(*state);
	REQUIRE(StepSimulation(*state) == SimulationStatus::Success);
	REQUIRE(state->LastSubsteps == 1);
	CHECK(state->FallingCondensateKilogramsPerCubicMetre[8] < 0.01f);
	CHECK(state->FallingCondensateKilogramsPerCubicMetre[4] > 0);
	CHECK(state->FallingCondensateKilogramsPerCubicMetre[0] == 0);
	CHECK(state->Budget.PrecipitationWaterKilograms == 0);
	CHECK(SimulationWaterKilograms(*state) == Approx(water).epsilon(0.000001));
	REQUIRE(StepSimulation(*state) == SimulationStatus::Success);
	CHECK(state->Budget.PrecipitationWaterKilograms > 0);
	CHECK(
		SimulationWaterKilograms(*state) + state->Budget.PrecipitationWaterKilograms ==
		Approx(water).epsilon(0.000001)
	);
	CHECK(state->Budget.BoundaryWaterKilograms == 0);
}

TEST_CASE(
	"precipitation conversion is an internal transfer until falling water exits", "[weather][simulation]"
) {
	auto definition = PassiveDefinition();
	definition.PrecipitationPerSecond = 2;
	SolverCell initial;
	initial.CondensateKilogramsPerCubicMetre = 0.005f;
	auto state = CreateSimulation(definition, initial);
	REQUIRE(state);
	const double water = SimulationWaterKilograms(*state);
	const double heat = SimulationEnthalpyJoules(*state);
	REQUIRE(StepSimulation(*state) == SimulationStatus::Success);
	CHECK(state->Cells[0].CondensateKilogramsPerCubicMetre < initial.CondensateKilogramsPerCubicMetre);
	CHECK(state->FallingCondensateKilogramsPerCubicMetre[0] > 0);
	CHECK(state->Budget.PrecipitationWaterKilograms == 0);
	CHECK(SimulationWaterKilograms(*state) == Approx(water).epsilon(0.000001));
	CHECK(SimulationEnthalpyJoules(*state) == Approx(heat).epsilon(0.000001));
}

TEST_CASE(
	"mixed open terrain boundaries conserve escaped rain and pressure transport", "[weather][simulation]"
) {
	auto definition = PassiveDefinition();
	definition.Grid.Boundaries = {SolverBoundary::Open, SolverBoundary::Closed, SolverBoundary::Periodic};
	definition.RainFallSpeedMetresPerSecond = 0;
	SimulationForcing forcing;
	forcing.OpenVelocityMetresPerSecond[0] = 2;
	SolverCell initial;
	initial.VelocityMetresPerSecond[0] = 2;
	std::vector<float> heights(16, 8);
	auto cold = CreateSimulation(definition, initial, forcing, heights);
	REQUIRE(cold);
	std::fill(
		cold->FallingCondensateKilogramsPerCubicMetre.begin(),
		cold->FallingCondensateKilogramsPerCubicMetre.end(),
		0.01f
	);
	for (size_t index = 0; index < cold->Cells.size(); ++index)
		if (SimulationCellFlags(*cold, index) & 1) cold->FallingCondensateKilogramsPerCubicMetre[index] = 0;
	Rebaseline(*cold);
	const double water = SimulationWaterKilograms(*cold);
	auto warm = *cold;
	SimulationWorkspace workspace;
	for (uint32_t tick = 0; tick < 4; ++tick) {
		REQUIRE(StepSimulation(*cold) == SimulationStatus::Success);
		REQUIRE(StepSimulation(warm, workspace) == SimulationStatus::Success);
		CHECK(warm == *cold);
	}
	CHECK(cold->Budget.BoundaryWaterKilograms < 0);
	CHECK(cold->Budget.PrecipitationWaterKilograms == 0);
	CHECK(
		SimulationWaterKilograms(*cold) - cold->Budget.BoundaryWaterKilograms ==
		Approx(water).epsilon(0.00001)
	);
	CHECK(cold->LastMaximumDivergencePerSecond <= definition.MaximumDivergencePerSecond);
}

TEST_CASE(
	"terrain and falling-water validation refuses malformed state transactionally", "[weather][simulation]"
) {
	auto definition = PassiveDefinition();
	CHECK_FALSE(CreateSimulation(definition, SolverCell{}, {}, std::vector<float>(15, 0)));
	std::vector<float> invalidHeight(16, std::numeric_limits<float>::quiet_NaN());
	CHECK_FALSE(CreateSimulation(definition, SolverCell{}, {}, invalidHeight));
	auto state = CreateSimulation(definition, SolverCell{});
	REQUIRE(state);
	state->SolidMask[0] = 1;
	const auto malformed = *state;
	CHECK(StepSimulation(*state) == SimulationStatus::Invalid);
	CHECK(*state == malformed);
	state->SolidMask[0] = 0;
	state->FallingCondensateKilogramsPerCubicMetre[0] = -1;
	const auto negativeRain = *state;
	CHECK(StepSimulation(*state) == SimulationStatus::Invalid);
	CHECK(*state == negativeRain);
	definition.RainFallSpeedMetresPerSecond = 64;
	definition.MaximumSubsteps = 1;
	definition.Grid.CellSizeMetres = 1;
	definition.TickRate = 1;
	auto unstable = CreateSimulation(definition, SolverCell{});
	REQUIRE(unstable);
	const auto previous = *unstable;
	CHECK(StepSimulation(*unstable) == SimulationStatus::Unstable);
	CHECK(*unstable == previous);
}

TEST_CASE("open and ground top boundaries account for moisture transfer", "[weather][simulation]") {
	for (SolverBoundary boundary : {SolverBoundary::Open, SolverBoundary::GroundOpen}) {
		auto definition = PassiveDefinition();
		definition.Grid.Boundaries[1] = boundary;
		definition.DiffusionSquareMetresPerSecond = 2;
		SimulationForcing forcing;
		forcing.Inflow.VapourKilogramsPerKilogram = 0.05f;
		if (boundary == SolverBoundary::Open) forcing.OpenVelocityMetresPerSecond[1] = 1;
		auto state = CreateSimulation(definition, SolverCell{}, forcing);
		REQUIRE(state);
		for (uint32_t tick = 0; tick < 10; ++tick)
			REQUIRE(StepSimulation(*state) == SimulationStatus::Success);
		CHECK(state->Budget.BoundaryWaterKilograms > 0);
		CHECK(std::abs(state->Budget.WaterResidualKilograms) < 0.01);
		CHECK(state->Cells.back().VapourKilogramsPerKilogram > 0.012f);
	}
}

TEST_CASE(
	"escape top transports projected air moisture and falling water while ground stays closed",
	"[weather][simulation]"
) {
	auto definition = PassiveDefinition();
	definition.Grid.Boundaries = {SolverBoundary::Open, SolverBoundary::GroundOpen, SolverBoundary::Periodic};
	definition.RainFallSpeedMetresPerSecond = 0;
	SimulationForcing forcing;
	forcing.OpenVelocityMetresPerSecond = {2, 1, 0};
	forcing.Inflow.VapourKilogramsPerKilogram = 0.001f;
	SolverCell initial;
	initial.VapourKilogramsPerKilogram = 0.03f;
	initial.VelocityMetresPerSecond = {2, 1, 0};
	auto escaping = CreateSimulation(definition, initial, forcing);
	REQUIRE(escaping);
	std::fill(
		escaping->FallingCondensateKilogramsPerCubicMetre.begin(),
		escaping->FallingCondensateKilogramsPerCubicMetre.end(),
		0.002f
	);
	Rebaseline(*escaping);
	const double water = SimulationWaterKilograms(*escaping);
	definition.Grid.Boundaries[1] = SolverBoundary::Closed;
	auto closed = CreateSimulation(definition, initial, forcing);
	REQUIRE(closed);
	REQUIRE(StepSimulation(*escaping) == SimulationStatus::Success);
	REQUIRE(StepSimulation(*closed) == SimulationStatus::Success);
	float topOutflow = 0;
	for (uint32_t z = 0; z < 4; ++z)
		for (uint32_t x = 0; x < 4; ++x) {
			const size_t top = x + 4 * (3 + 4 * z);
			topOutflow += std::max(0.0f, escaping->Cells[top].VelocityMetresPerSecond[1]);
			CHECK(closed->Cells[top].VelocityMetresPerSecond[1] == 0);
		}
	CHECK(topOutflow > 0);
	CHECK(escaping->Budget.BoundaryWaterKilograms < 0);
	CHECK(escaping->Budget.PrecipitationWaterKilograms == 0);
	CHECK(
		SimulationWaterKilograms(*escaping) - escaping->Budget.BoundaryWaterKilograms ==
		Approx(water).epsilon(0.00001)
	);
	CHECK(escaping->LastMaximumDivergencePerSecond <= escaping->Definition.MaximumDivergencePerSecond);
}

TEST_CASE("projection pressure remains distinct from atmospheric pressure", "[weather][simulation]") {
	auto definition = PassiveDefinition();
	definition.BuoyancyMetresPerSecondSquaredPerCelsius = 0.034f;
	definition.Grid.Boundaries[1] = SolverBoundary::Closed;
	auto state = CreateSimulation(definition, SolverCell{});
	REQUIRE(state);
	state->Cells[0].TemperatureCelsius = 25;
	state->Cells[0].AtmosphericPressurePascals += 50;
	Rebaseline(*state);
	REQUIRE(StepSimulation(*state) == SimulationStatus::Success);
	CHECK(state->Cells[0].AtmosphericPressurePascals == 101375);
	CHECK(state->Cells[0].ProjectionPressurePascals == 0);
	CHECK(state->Cells[1].ProjectionPressurePascals != 0);
	CHECK(state->LastMaximumDivergencePerSecond <= definition.MaximumDivergencePerSecond);
}

TEST_CASE("solver refusals never publish a partial tick", "[weather][simulation]") {
	auto definition = PassiveDefinition();
	CHECK_FALSE(
		CreateSimulation(SimulationDefinition{.Grid = SimulationGrid{.Cells = {128, 128, 128}}}, SolverCell{})
	);
	definition.MaximumStateBytes = 1;
	CHECK_FALSE(CreateSimulation(definition, SolverCell{}));
	definition = PassiveDefinition();
	auto state = CreateSimulation(definition, SolverCell{});
	REQUIRE(state);
	state->Tick = std::numeric_limits<uint64_t>::max();
	const auto overflow = *state;
	CHECK(StepSimulation(*state) == SimulationStatus::Invalid);
	CHECK(*state == overflow);
	state->Tick = 0;
	state->Definition.TickRate = 1;
	state->Definition.Grid.CellSizeMetres = 0.25f;
	state->Definition.MaximumSubsteps = 1;
	state->Definition.MaximumVelocityMetresPerSecond = 256;
	state->Cells[0].VelocityMetresPerSecond[0] = 256;
	const auto unstable = *state;
	CHECK(StepSimulation(*state) == SimulationStatus::Unstable);
	CHECK(*state == unstable);
	state->Cells[0].TemperatureCelsius = std::numeric_limits<float>::quiet_NaN();
	CHECK(StepSimulation(*state) == SimulationStatus::Invalid);

	// A projection that cannot meet its divergence bound publishes nothing either.
	definition.ProjectionIterations = 1;
	definition.MaximumDivergencePerSecond = 0.000001f;
	state = CreateSimulation(definition, SolverCell{});
	REQUIRE(state);
	state->Cells[0].VelocityMetresPerSecond[0] = 2;
	const auto unprojected = *state;
	CHECK(StepSimulation(*state) == SimulationStatus::ProjectionFailed);
	CHECK(*state == unprojected);
}

TEST_CASE("presentation packing retains authoritative physical state", "[weather][simulation]") {
	auto state = CreateSimulation(PassiveDefinition(), SolverCell{});
	REQUIRE(state);
	const auto physical = *state;
	const auto packed = PackSimulation(*state, EncodingProfile{});
	REQUIRE(packed);
	CHECK(packed->size() == state->Cells.size());
	CHECK(*state == physical);
	EncodingProfile invalidProfile;
	invalidProfile.VapourKilogramsPerKilogram = 0;
	CHECK_FALSE(PackSimulation(*state, invalidProfile));
}

TEST_CASE(
	"bounded diffusion mixes neighboring water without creating or deleting it", "[weather][simulation]"
) {
	auto definition = PassiveDefinition();
	definition.DiffusionSquareMetresPerSecond = 10;
	auto state = CreateSimulation(definition, SolverCell{});
	REQUIRE(state);
	state->Cells[0].VapourKilogramsPerKilogram = 0.05f;
	state->Cells[0].CondensateKilogramsPerCubicMetre = 0.005f;
	Rebaseline(*state);
	const double water = SimulationWaterKilograms(*state);
	for (uint32_t tick = 0; tick < 10; ++tick)
		REQUIRE(StepSimulation(*state) == SimulationStatus::Success);
	CHECK(state->Cells[0].VapourKilogramsPerKilogram < 0.05f);
	CHECK(state->Cells[1].VapourKilogramsPerKilogram > 0.012f);
	CHECK(state->Cells[1].CondensateKilogramsPerCubicMetre > 0);
	CHECK(SimulationWaterKilograms(*state) == Approx(water).epsilon(0.00001));
}

TEST_CASE("reused solver workspace preserves exact reference steps and refusal", "[weather][simulation]") {
	auto definition = PassiveDefinition();
	definition.Grid.Boundaries[1] = SolverBoundary::Closed;
	definition.DiffusionSquareMetresPerSecond = 2;
	auto cold = CreateSimulation(definition, SolverCell{});
	REQUIRE(cold);
	cold->Cells[0].VapourKilogramsPerKilogram = 0.04f;
	cold->Cells[0].AtmosphericPressurePascals += 50;
	Rebaseline(*cold);
	auto warm = *cold;
	SimulationWorkspace workspace;
	for (uint32_t tick = 0; tick < 12; ++tick) {
		REQUIRE(StepSimulation(*cold) == SimulationStatus::Success);
		REQUIRE(StepSimulation(warm, workspace) == SimulationStatus::Success);
		CHECK(warm == *cold);
	}
	warm.Definition.ProjectionIterations = 1;
	warm.Definition.MaximumDivergencePerSecond = 0.000001f;
	warm.Cells[0].VelocityMetresPerSecond[0] += 2;
	const auto published = warm;
	CHECK(StepSimulation(warm, workspace) == SimulationStatus::ProjectionFailed);
	CHECK(warm == published);
}

TEST_CASE(
	"storm definitions are canonical and refuse inputs the solver cannot honour", "[weather][simulation]"
) {
	const auto valid = SoundingDefinition({4, 4, 4}, 250, 20);
	const auto resting = CreateSimulation(valid, SolverCell{});
	REQUIRE(resting);
	// A resting atmosphere is in exact balance, however cold it is aloft.
	auto state = *resting;
	Advance(state, 8);
	for (size_t index = 0; index < state.Cells.size(); ++index)
		REQUIRE(state.Cells[index] == resting->Cells[index]);
	CHECK(state.LastStorm == StormDiagnostics{});
	CHECK(state.Cells[0].AtmosphericPressurePascals > state.Cells[4].AtmosphericPressurePascals);

	const auto refused = [&](auto edit) {
		auto definition = valid;
		edit(definition.Storm);
		return !CreateSimulation(definition, SolverCell{});
	};
	CHECK(refused([](StormDefinition &storm) { storm.Enabled = false; }));
	CHECK(refused([](StormDefinition &storm) { storm.LevelCount = 0; }));
	CHECK(refused([](StormDefinition &storm) { storm.LevelCount = 5; }));
	CHECK(refused([](StormDefinition &storm) { std::swap(storm.Levels[0], storm.Levels[1]); }));
	CHECK(refused([](StormDefinition &storm) { storm.Levels[2].TemperatureCelsius = 1; }));
	CHECK(refused([](StormDefinition &storm) { storm.Levels[0].WindMetresPerSecond[0] = 3; }));
	CHECK(refused([](StormDefinition &storm) { storm.SurfacePressurePascals = 0; }));
	CHECK(refused([](StormDefinition &storm) { storm.CellStrength = 1; }));
	CHECK(refused([](StormDefinition &storm) { storm.CellSpacingMetres = 1000; }));
	CHECK(refused([](StormDefinition &storm) { storm.FrontDropCelsius = 5; }));
	CHECK(refused([](StormDefinition &storm) { storm.FrontSpeedMetresPerSecond = 5; }));
	CHECK(refused([](StormDefinition &storm) { storm.RainEvaporation = 1.5f; }));
	CHECK(refused([](StormDefinition &storm) {
		storm.HailIntensity = std::numeric_limits<float>::quiet_NaN();
	}));

	auto hail = valid;
	hail.Storm.HailIntensity = 1;
	hail.MaximumStateBytes = 64 * 224 - 1;
	CHECK_FALSE(CreateSimulation(hail, SolverCell{}));
	hail.MaximumStateBytes = 64 * 224;
	auto stones = CreateSimulation(hail, SolverCell{});
	REQUIRE(stones);
	stones->HailKilogramsPerCubicMetre[0] = 0.001f;
	CHECK_FALSE(ValidateSimulation(*stones));
	stones->HailStonesPerCubicMetre[0] = 1;
	CHECK(ValidateSimulation(*stones));
	stones->HailStonesPerCubicMetre.pop_back();
	CHECK_FALSE(ValidateSimulation(*stones));
}

TEST_CASE("a sounding's winds shear a cloud and carry its momentum along", "[weather][simulation]") {
	auto definition = SoundingDefinition({16, 4, 2}, 100, 20);
	definition.Storm.WindFromLevels = true;
	definition.Storm.Levels[0].WindMetresPerSecond = {0, 0};
	definition.Storm.Levels[1].WindMetresPerSecond = {10, 0};
	auto state = CreateSimulation(definition, SolverCell{});
	REQUIRE(state);
	for (uint32_t z = 0; z < 2; ++z)
		for (uint32_t y = 0; y < 4; ++y)
			state->Cells[4 + 16 * (y + 4 * z)].CondensateKilogramsPerCubicMetre = 0.0001f;
	Rebaseline(*state);
	const auto centre = [&](uint32_t y) {
		float moment = 0, mass = 0;
		for (uint32_t x = 0; x < 16; ++x) {
			const float cloud = state->Cells[x + 16 * y].CondensateKilogramsPerCubicMetre;
			moment += cloud * static_cast<float>(x);
			mass += cloud;
		}
		return 100 * (moment / mass - 4);
	};
	Advance(*state, 60);
	// The wind at each height is 2 m/s per hundred metres, so a minute leans the cloud by that times 60.
	for (uint32_t y = 0; y < 4; ++y)
		CHECK(centre(y) == Approx(60 * 2 * (static_cast<float>(y) + 0.5f)).margin(15));
	CheckBudgets(*state);

	// Momentum moves with the air: a gust blown along its own axis spreads downwind instead of standing.
	definition = SoundingDefinition({16, 2, 2}, 100, 20);
	definition.Storm.Levels[1].TemperatureCelsius = 20;
	auto gust = CreateSimulation(definition, SolverCell{});
	REQUIRE(gust);
	for (auto &cell : gust->Cells)
		cell.VelocityMetresPerSecond[0] = 10;
	for (uint32_t z = 0; z < 2; ++z)
		for (uint32_t y = 0; y < 2; ++y)
			gust->Cells[4 + 16 * (y + 2 * z)].VelocityMetresPerSecond[2] = 4;
	double before = 0, after = 0, origin = 0;
	for (const auto &cell : gust->Cells)
		before += cell.VelocityMetresPerSecond[2];
	Advance(*gust, 30);
	for (size_t index = 0; index < gust->Cells.size(); ++index) {
		after += gust->Cells[index].VelocityMetresPerSecond[2];
		if (index % 16 == 4) origin = std::max<double>(origin, gust->Cells[index].VelocityMetresPerSecond[2]);
	}
	CHECK(after == Approx(before).epsilon(0.001));
	CHECK(origin < 1);
	CHECK(gust->Cells[7].VelocityMetresPerSecond[2] > origin);
}

TEST_CASE(
	"rain evaporating into still air approaches the wet bulb and never passes it", "[weather][simulation]"
) {
	auto definition = SoundingDefinition({2, 2, 2}, 100, 25, 0);
	definition.Storm.RainEvaporation = 1;
	definition.Storm.Levels[0].VapourKilogramsPerKilogram = 0.006f;
	definition.Storm.Levels[1].VapourKilogramsPerKilogram = 0.006f;
	definition.RainFallSpeedMetresPerSecond = 0;
	auto state = CreateSimulation(definition, SolverCell{});
	REQUIRE(state);
	state->FallingCondensateKilogramsPerCubicMetre.assign(8, 0.02f);
	Rebaseline(*state);
	const auto start = state->Cells[0];
	const auto wetBulb = WetBulbTemperature(25, start.AtmosphericPressurePascals / 100, 0.006f);
	REQUIRE(wetBulb);
	float previous = start.TemperatureCelsius;
	SimulationWorkspace workspace;
	for (uint32_t tick = 0; tick < 900; ++tick) {
		REQUIRE(StepSimulation(*state, workspace) == SimulationStatus::Success);
		REQUIRE(state->Cells[0].TemperatureCelsius <= previous);
		previous = state->Cells[0].TemperatureCelsius;
	}
	const auto &cell = state->Cells[0];
	CHECK(cell.TemperatureCelsius == Approx(*wetBulb).margin(0.05));
	const auto saturation =
		SaturationMixingRatio(cell.TemperatureCelsius, cell.AtmosphericPressurePascals / 100);
	REQUIRE(saturation);
	CHECK(cell.VapourKilogramsPerKilogram <= *saturation * 1.0001f);
	const float gained = definition.DryAirKilogramsPerCubicMetre * (cell.VapourKilogramsPerKilogram - 0.006f);
	CHECK(0.02f - state->FallingCondensateKilogramsPerCubicMetre[0] == Approx(gained).epsilon(0.001));
	CheckBudgets(*state);
	CHECK(std::abs(state->Budget.LiftWorkJoules) < 0.0000001 * SimulationEnthalpyJoules(*state));
}

TEST_CASE("rain evaporation alone makes a shower's cold pool", "[weather][simulation]") {
	// The same cold shaft of rain falls through the same warm dry air with and without evaporation.
	const auto shower = [](float evaporation) {
		auto definition = SoundingDefinition({10, 8, 10}, 250, 30);
		definition.Storm.RainEvaporation = evaporation;
		for (auto *level : {&definition.Storm.Levels[0], &definition.Storm.Levels[1]})
			level->VapourKilogramsPerKilogram = 0.004f;
		auto state = CreateSimulation(definition, SolverCell{});
		REQUIRE(state);
		for (uint32_t z = 4; z < 6; ++z)
			for (uint32_t y = 4; y < 8; ++y)
				for (uint32_t x = 4; x < 6; ++x)
					state->FallingCondensateKilogramsPerCubicMetre[x + 10 * (y + 8 * z)] = 0.003f;
		Rebaseline(*state);
		Advance(*state, 300);
		CheckBudgets(*state);
		return *state;
	};
	const auto dry = shower(0), evaporating = shower(1);
	const size_t under = 4 + 10 * 8 * 4;
	const float reference = 30 - DRY_LAPSE_PER_METRE * 125;
	CHECK(dry.Cells[under].TemperatureCelsius == Approx(reference).margin(0.1));
	CHECK(evaporating.Cells[under].TemperatureCelsius < reference - 1);
	CHECK(evaporating.Cells[under].VapourKilogramsPerKilogram > 0.0042f);
	CHECK(evaporating.Budget.PrecipitationWaterKilograms < 0.95 * dry.Budget.PrecipitationWaterKilograms);
	// Outflow leaves the shaft on both sides along the ground. Face 6 is its downwind side, face 4 the other.
	CHECK(evaporating.Cells[under + 1].VelocityMetresPerSecond[0] > 1);
	CHECK(evaporating.Cells[under - 1].VelocityMetresPerSecond[0] < -1);
	CHECK(
		evaporating.Cells[under + 1].VelocityMetresPerSecond[0] >
		2 * std::abs(dry.Cells[under + 1].VelocityMetresPerSecond[0])
	);
	CHECK(dry.LastStorm.ColdPoolAreaSquareMetres == 0);
	CHECK(evaporating.LastStorm.ColdPoolAreaSquareMetres >= 4 * 250 * 250);
	CHECK(evaporating.LastStorm.ColdPoolSpeedMetresPerSecond > 3);
}

TEST_CASE("hail grows in cold updrafts and only large stones outlast warm air", "[weather][simulation]") {
	// Cloud blown steadily upwards through an isothermal box.
	const auto grow = [](float temperature, float updraft) {
		auto definition = SoundingDefinition({2, 8, 2}, 100, temperature, 0);
		definition.Grid.Boundaries[1] = SolverBoundary::Open;
		definition.Storm.HailIntensity = 1;
		SimulationForcing forcing;
		forcing.OpenVelocityMetresPerSecond[1] = updraft;
		forcing.Inflow.CondensateKilogramsPerCubicMetre = 0.003f;
		SolverCell initial;
		initial.CondensateKilogramsPerCubicMetre = 0.003f;
		initial.VelocityMetresPerSecond[1] = updraft;
		auto state = CreateSimulation(definition, initial, forcing);
		REQUIRE(state);
		Advance(*state, 120);
		CheckBudgets(*state);
		float hail = 0;
		for (float ice : state->HailKilogramsPerCubicMetre)
			hail = std::max(hail, ice);
		CHECK((hail > 0) == (state->LastStorm.MaximumHailDiameterMetres > 0));
		return hail;
	};
	CHECK(grow(-15, 10) > 0.000001f);
	CHECK(grow(-15, 0) == 0);
	CHECK(grow(10, 10) == 0);

	// The same mass of small and of large stones falls through four kilometres of 20 degree air.
	const auto fall = [](float diameter) {
		auto definition = SoundingDefinition({2, 18, 2}, 250, 20, 0);
		definition.Storm.HailIntensity = 1;
		definition.RainFallSpeedMetresPerSecond = 10;
		auto state = CreateSimulation(definition, SolverCell{});
		REQUIRE(state);
		for (size_t index = 0; index < state->Cells.size(); ++index)
			if ((index / 2) % 18 == 16) {
				state->HailKilogramsPerCubicMetre[index] = 0.001f;
				state->HailStonesPerCubicMetre[index] =
					0.001f / (917 * 3.14159265f / 6 * diameter * diameter * diameter);
			}
		Rebaseline(*state);
		const double initial = state->Budget.InitialWaterKilograms;
		Advance(*state, 900);
		CheckBudgets(*state);
		CHECK(state->Budget.HailEnthalpyJoules == Approx(334000 * state->Budget.HailWaterKilograms));
		CHECK(
			state->Budget.HailWaterKilograms + state->Budget.PrecipitationWaterKilograms ==
			Approx(initial).epsilon(0.01)
		);
		return state->Budget.HailWaterKilograms / initial;
	};
	CHECK(fall(0.04f) > 0.75);
	CHECK(fall(0.008f) < 0.05);
}

TEST_CASE("a front crosses an open domain as one line of cold air", "[weather][simulation]") {
	auto definition = SoundingDefinition({32, 12, 2}, 500, 25, 0.006f);
	definition.Grid.Origin = {-16, 0, 0};
	definition.Grid.Boundaries = {SolverBoundary::Open, SolverBoundary::GroundOpen, SolverBoundary::Periodic};
	definition.DiffusionSquareMetresPerSecond = 1;
	definition.Storm.FrontDropCelsius = 8;
	definition.Storm.FrontOffsetMetres = -4000;
	definition.Storm.FrontSpeedMetresPerSecond = 10;
	definition.Storm.FrontWidthMetres = 2000;
	auto state = CreateSimulation(definition, SolverCell{});
	REQUIRE(state);
	const float reference = 25 - 0.006f * 250;
	// The line is where surface air is half the drop colder than the sounding.
	const auto line = [&] {
		uint32_t crossings = 0, at = 0;
		for (uint32_t x = 0; x + 1 < 32; ++x)
			if ((state->Cells[x].TemperatureCelsius < reference - 4) !=
				(state->Cells[x + 1].TemperatureCelsius < reference - 4)) {
				++crossings;
				at = x;
			}
		REQUIRE(crossings == 1);
		return (static_cast<float>(at) - 15) * 500;
	};
	CHECK(line() == Approx(-4000).margin(500));
	Advance(*state, 400);
	// The line keeps up with its imposed speed or runs ahead as a density current.
	CHECK(line() >= -1000);
	CHECK(line() <= 5000);
	CHECK(state->Cells[0].TemperatureCelsius < reference - 7);
	CHECK(state->Cells[31].TemperatureCelsius > reference - 1);
	// Warm air climbs over the cold dome.
	CHECK(state->LastStorm.MaximumUpdraftMetresPerSecond > 1);
	CHECK(state->LastStorm.ColdPoolSpeedMetresPerSecond > 10);
	CheckBudgets(*state);
}

// Deep moist air over a box that holds one trigger site, with evaporation and hail on.
static SimulationDefinition TriggeredDefinition() {
	auto definition = SoundingDefinition({14, 18, 14}, 500, 26);
	definition.Grid.Origin = {-7, 0, -7};
	definition.DiffusionSquareMetresPerSecond = 0.5f;
	definition.PhaseRelaxationPerSecond = 1;
	definition.PrecipitationPerSecond = 0.01f;
	definition.Seed = 3;
	auto &storm = definition.Storm;
	storm.LevelCount = 3;
	storm.Levels = {{{0, 26, 0.015f, {}}, {1500, 15, 0.01f, {}}, {10000, -45, 0.0001f, {}}, {}}};
	storm.CellStrength = 1;
	storm.CellSpacingMetres = 7000;
	storm.CellLifetimeSeconds = 1800;
	storm.CellUpdraftMetresPerSecond = 16;
	storm.RainEvaporation = 1;
	storm.HailIntensity = 1;
	return definition;
}

TEST_CASE(
	"storm triggers follow the seed, the epoch, the wind and the terrain alone", "[weather][simulation]"
) {
	auto definition = TriggeredDefinition();
	SimulationForcing wind;
	wind.WindTargetMetresPerSecond = {6, 0, 0};
	uint64_t active = 0;
	for (bool idle : {false, true})
		while (MakeStormFrame(definition, wind, active, {}).Triggers.empty() == idle)
			++active;
	const auto trigger = [&](uint64_t tick, std::span<const float> ground = {}) {
		const auto frame = MakeStormFrame(definition, wind, tick, ground);
		REQUIRE(frame.Triggers.size() == 1);
		return frame.Triggers[0];
	};
	const auto born = trigger(active + 10), later = trigger(active + 70);
	CHECK(later.CentreX - born.CentreX == Approx(360).margin(2));
	CHECK(later.CentreZ == born.CentreZ);
	CHECK(later.Amount > born.Amount);
	CHECK(trigger(active + 10, std::vector<float>(196, 700)).BaseY == 700);
	CHECK(trigger(active + 10 + 1800).CentreZ != born.CentreZ);
	++definition.WorldEpoch;
	const auto otherEpoch = MakeStormFrame(definition, wind, active + 10, {});
	CHECK((otherEpoch.Triggers.empty() || otherEpoch.Triggers[0].CentreZ != born.CentreZ));
}

TEST_CASE("triggered cells grow into storms with closed budgets", "[weather][simulation][slow]") {
	const auto definition = TriggeredDefinition();
	uint64_t active = 0;
	while (MakeStormFrame(definition, {}, active, {}).Triggers.empty())
		++active;
	auto state = CreateSimulation(definition, SolverCell{});
	REQUIRE(state);
	state->Tick = active;
	state->ForcingHistory.front().Tick = active;
	float updraft = 0, hail = 0, area = 0;
	SimulationWorkspace workspace;
	for (uint32_t tick = 0; tick < 1100; ++tick) {
		REQUIRE(StepSimulation(*state, workspace) == SimulationStatus::Success);
		updraft = std::max(updraft, state->LastStorm.MaximumUpdraftMetresPerSecond);
		hail = std::max(hail, state->LastStorm.MaximumHailDiameterMetres);
		area = std::max(area, state->LastStorm.CellAreaSquareMetres);
	}
	CHECK(updraft > 10);
	CHECK(updraft < 60);
	CHECK(hail > 0.005f);
	CHECK(area >= 4 * 500 * 500);
	CHECK(state->Budget.TriggerWaterKilograms > 0);
	CHECK(state->Budget.TriggerEnthalpyJoules > 0);
	CHECK(state->Budget.PrecipitationWaterKilograms > 0);
	CheckBudgets(*state);
}
