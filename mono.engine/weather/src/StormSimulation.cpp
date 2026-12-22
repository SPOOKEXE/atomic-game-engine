#include "StormSimulation.hpp"

#include "SimulationGrid.hpp"

#include <engine/weather/Consumers.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

// The resident GPU solver mirrors the constants and formulas below in `weather-evolve.comp`.
namespace engine::weather::detail {
	namespace {
		constexpr float GRAVITY = STORM_MAXIMUM_BUOYANCY;
		constexpr float DRY_GAS_CONSTANT = 287.05f;
		constexpr float VIRTUAL_VAPOUR = 0.61f;
		constexpr float KELVIN = static_cast<float>(KELVIN_OFFSET);
		// Reference air is never saturated, so a uniform sky stays clear until something lifts it.
		constexpr float REFERENCE_HUMIDITY = 0.95f;
		constexpr float PRESSURE_STEP_METRES = 250;
		constexpr float FUSION_HEAT = static_cast<float>(FUSION_HEAT_JOULES_PER_KILOGRAM);

		// A front is full depth near the ground and gone above the cold dome.
		constexpr float FRONT_FULL_METRES = 1500;
		constexpr float FRONT_TOP_METRES = 4500;

		// Bubbles live in the first part of a cell's life and relax air towards their target.
		constexpr double TRIGGER_LIFE_SHARE = 0.25;
		constexpr float TRIGGER_RELAXATION_PER_SECOND = 1.0f / 60;
		constexpr float TRIGGER_SPACING_SHARE = 0.2f;
		constexpr float TRIGGER_MAXIMUM_RADIUS_METRES = 5000;
		constexpr float TRIGGER_MAXIMUM_HEIGHT_METRES = 1500;
		constexpr float TRIGGER_MAXIMUM_LIFT_METRES = 1500;
		constexpr float TRIGGER_MAXIMUM_CELSIUS = 10;
		constexpr uint32_t TRIGGER_MINIMUM_PITCH_CELLS = 4;

		// Kessler collection: 1 g/m^3 of rain sweeps up this share of the cloud it falls through each second.
		constexpr float RAIN_COLLECTION_PER_SECOND = 0.0052f;
		constexpr float RAIN_COLLECTION_EXPONENT = 0.875f;
		// Kessler-scale ventilation: at 1 g/m^3 of rain this share of the wet-bulb deficit closes each
		// second.
		constexpr float RAIN_EVAPORATION_PER_SECOND = 0.0015f;
		constexpr float RAIN_EVAPORATION_EXPONENT = 0.65f;
		constexpr float RAIN_REFERENCE = 0.001f;

		constexpr float HAIL_ICE_DENSITY = 917;
		constexpr float HAIL_EMBRYO_METRES = 0.005f;
		constexpr float HAIL_MAXIMUM_METRES = 0.1f;
		constexpr float HAIL_MINIMUM_METRES = 0.001f;
		constexpr float HAIL_MINIMUM_CONCENTRATION = 1e-9f;
		constexpr float HAIL_EMBRYOS_PER_SECOND = 0.00003f;
		constexpr float HAIL_RETENTION_UPDRAFT_METRES_PER_SECOND = 8;
		// Cloud drops stay liquid, thinning out, down to this temperature.
		constexpr float HOMOGENEOUS_FREEZING_CELSIUS = -40;

		float SaturationRatio(float temperature, float pressure) {
			const float kelvin = temperature + KELVIN;
			const float vapour = std::min(
				0.5f * pressure, 611.21f * std::exp(17.502f * (kelvin - 273.16f) / (kelvin - 32.19f))
			);
			return 0.622f * vapour / (pressure - vapour);
		}

		// Vapour that must condense, negative to evaporate, for the air to end exactly saturated after its
		// own latent heating. Newton steps approach the root from the supersaturated side when condensing
		// and from the dry side when evaporating, so evaporation never overshoots saturation.
		float SaturationTransfer(float vapour, float temperature, float pressure, float heatScale) {
			float transfer = 0;
			for (uint32_t iteration = 0; iteration < 4; ++iteration) {
				const float warmed = temperature + heatScale * transfer;
				const float ratio = SaturationRatio(warmed, pressure);
				const float denominator = warmed + KELVIN - 32.19f;
				const float slope =
					ratio * (1 + ratio / 0.622f) * 17.502f * 240.97f / (denominator * denominator);
				transfer += (vapour - transfer - ratio) / (1 + heatScale * slope);
			}
			return transfer;
		}

		float StoneKilograms(float diameter) {
			return HAIL_ICE_DENSITY * std::numbers::pi_v<float> / 6 * diameter * diameter * diameter;
		}

		StormLevel LevelAt(const StormDefinition &storm, float altitude) {
			uint32_t upper = 0;
			while (upper < storm.LevelCount && storm.Levels[upper].AltitudeMetres <= altitude)
				++upper;
			StormLevel level = storm.Levels[upper == 0 ? 0 : upper - 1];
			if (upper == 0 || upper == storm.LevelCount) return level;
			const StormLevel &next = storm.Levels[upper];
			const float share =
				(altitude - level.AltitudeMetres) / (next.AltitudeMetres - level.AltitudeMetres);
			level.TemperatureCelsius += (next.TemperatureCelsius - level.TemperatureCelsius) * share;
			level.VapourKilogramsPerKilogram +=
				(next.VapourKilogramsPerKilogram - level.VapourKilogramsPerKilogram) * share;
			for (size_t axis = 0; axis < 2; ++axis)
				level.WindMetresPerSecond[axis] +=
					(next.WindMetresPerSecond[axis] - level.WindMetresPerSecond[axis]) * share;
			return level;
		}

		// Hydrostatic pressure, integrated from altitude zero in bounded steps.
		float PressureAt(const StormDefinition &storm, float altitude) {
			double pressure = storm.SurfacePressurePascals;
			const auto steps = static_cast<uint32_t>(std::ceil(std::abs(altitude) / PRESSURE_STEP_METRES));
			if (steps == 0) return static_cast<float>(pressure);
			const double step = static_cast<double>(altitude) / steps;
			for (uint32_t index = 0; index < steps; ++index) {
				const StormLevel level = LevelAt(storm, static_cast<float>((index + 0.5) * step));
				const double virtualKelvin = (level.TemperatureCelsius + KELVIN_OFFSET) *
											 (1 + VIRTUAL_VAPOUR * level.VapourKilogramsPerKilogram);
				pressure *= std::exp(-GRAVITY * step / (DRY_GAS_CONSTANT * virtualKelvin));
			}
			return static_cast<float>(pressure);
		}

		// Buoyant acceleration about the reference row, with every suspended and falling particle's weight.
		float Buoyancy(const SolverCell &cell, float falling, const StormRow &row, float airDensity) {
			const float buoyancy =
				(cell.TemperatureCelsius - row.TemperatureCelsius) / (row.TemperatureCelsius + KELVIN) +
				VIRTUAL_VAPOUR * (cell.VapourKilogramsPerKilogram - row.VapourKilogramsPerKilogram) -
				(cell.CondensateKilogramsPerCubicMetre + falling) / airDensity;
			return GRAVITY * std::clamp(buoyancy, -1.0f, 1.0f);
		}

		float FallingWater(const SimulationState &state, size_t index) {
			return state.FallingCondensateKilogramsPerCubicMetre[index] +
				   (state.HailKilogramsPerCubicMetre.empty() ? 0 : state.HailKilogramsPerCubicMetre[index]);
		}

		// The target excess of every bubble over one cell: temperature in kelvin and a 0..1 moisture share.
		std::array<float, 2> TriggerTarget(
			const StormFrame &frame, const SimulationGrid &grid, const std::array<float, 3> &centre
		) {
			float amount = 0;
			for (const StormTrigger &trigger : frame.Triggers) {
				std::array<float, 2> away{centre[0] - trigger.CentreX, centre[2] - trigger.CentreZ};
				for (size_t axis = 0; axis < 2; ++axis)
					if (grid.Boundaries[axis * 2] == SolverBoundary::Periodic) {
						const float extent = static_cast<float>(grid.Cells[axis * 2]) * grid.CellSizeMetres;
						away[axis] -= extent * std::floor(away[axis] / extent + 0.5f);
					}
				const float up = (centre[1] - trigger.BaseY) / (0.5f * frame.TriggerHeightMetres) - 1;
				const float radius = frame.TriggerRadiusMetres;
				const float shape = 1 - (away[0] * away[0] + away[1] * away[1]) / (radius * radius) - up * up;
				amount = std::max(amount, trigger.Amount * shape);
			}
			return {frame.TriggerTemperatureCelsius * amount, amount};
		}

		// Grows hail from supercooled cloud in an updraft, then melts it in warm air.
		void ConvertHail(
			SolverCell &cell,
			float &falling,
			float &mass,
			float &stones,
			float updraft,
			const SimulationDefinition &definition,
			float seconds
		) {
			const float air = definition.DryAirKilogramsPerCubicMetre;
			const float fusionScale = FUSION_HEAT / (definition.HeatCapacityJoulesPerKilogramCelsius * air);
			if (cell.TemperatureCelsius < 0 && cell.CondensateKilogramsPerCubicMetre > 0) {
				const float supercooled =
					std::max(0.0f, 1 - cell.TemperatureCelsius / HOMOGENEOUS_FREEZING_CELSIUS);
				const float retention =
					std::clamp(updraft / HAIL_RETENTION_UPDRAFT_METRES_PER_SECOND, 0.0f, 1.0f);
				const float diameter = HailMeanDiameter(mass, stones);
				const float embryoRate = HAIL_EMBRYOS_PER_SECOND * retention;
				const float sweptRate = diameter < HAIL_MAXIMUM_METRES
											? stones * std::numbers::pi_v<float> / 4 * diameter * diameter *
												  HailFallSpeed(diameter)
											: 0;
				const float rate = embryoRate + sweptRate;
				// The heat that takes the air to freezing bounds how much may freeze.
				const float frozen = std::min(
					cell.CondensateKilogramsPerCubicMetre *
						std::min(1.0f, seconds * definition.Storm.HailIntensity * supercooled * rate),
					-cell.TemperatureCelsius / fusionScale
				);
				if (frozen > 0) {
					stones += frozen * (embryoRate / rate) / StoneKilograms(HAIL_EMBRYO_METRES);
					mass += frozen;
					cell.CondensateKilogramsPerCubicMetre -= frozen;
					cell.TemperatureCelsius += fusionScale * frozen;
				}
			}
			if (mass <= 0) return;
			float melted = mass < HAIL_MINIMUM_CONCENTRATION ? mass : 0;
			if (cell.TemperatureCelsius > 0 && melted == 0) {
				// `MeltHail` per second of fall: D^1.25 falls linearly with time at a constant temperature.
				const float diameter = HailMeanDiameter(mass, stones);
				const float remaining = std::pow(diameter, 1.25f) - 1.25f / 1.75f *
																		HAIL_MELT_PER_DEGREE_METRE *
																		HAIL_FALL_SPEED_PER_ROOT_METRE *
																		cell.TemperatureCelsius * seconds;
				const float left = remaining > 0 ? std::pow(remaining, 0.8f) : 0;
				const float share = left < HAIL_MINIMUM_METRES ? 0 : left / diameter;
				melted = std::min(mass * (1 - share * share * share), cell.TemperatureCelsius / fusionScale);
			}
			mass -= melted;
			falling += melted;
			cell.TemperatureCelsius -= fusionScale * melted;
			if (mass <= 0) mass = stones = 0;
		}
	}

	float HailMeanDiameter(float mass, float stones) {
		if (mass <= 0 || stones <= 0) return 0;
		return std::min(
			HAIL_MAXIMUM_METRES,
			std::cbrt(mass / (stones * (HAIL_ICE_DENSITY * std::numbers::pi_v<float> / 6)))
		);
	}

	float MaximumHailFallSpeed() {
		return HailFallSpeed(HAIL_MAXIMUM_METRES);
	}

	bool ValidStorm(const SimulationDefinition &definition) {
		const StormDefinition &storm = definition.Storm;
		if (!storm.Enabled) return storm == StormDefinition{};
		if (storm.LevelCount < 1 || storm.LevelCount > storm.Levels.size() ||
			!Bounded(storm.SurfacePressurePascals, 1000, 200000) || !Bounded(storm.CellStrength, 0, 1) ||
			!Bounded(storm.RainEvaporation, 0, 1) || !Bounded(storm.HailIntensity, 0, 1) ||
			!Bounded(storm.FrontDropCelsius, -30, 30))
			return false;
		for (uint32_t index = 0; index < storm.Levels.size(); ++index) {
			const StormLevel &level = storm.Levels[index];
			if (index >= storm.LevelCount) {
				if (level != StormLevel{}) return false;
				continue;
			}
			if (!Bounded(level.AltitudeMetres, -1e6f, 1e6f) || !Bounded(level.TemperatureCelsius, -100, 60) ||
				!Bounded(level.VapourKilogramsPerKilogram, 0, 0.1f) ||
				(index && level.AltitudeMetres < storm.Levels[index - 1].AltitudeMetres + 0.5f))
				return false;
			for (float wind : level.WindMetresPerSecond)
				if (!Bounded(
						wind,
						-definition.MaximumVelocityMetresPerSecond,
						definition.MaximumVelocityMetresPerSecond
					) ||
					(!storm.WindFromLevels && wind != 0))
					return false;
		}
		const std::array cells{
			storm.CellSpacingMetres, storm.CellLifetimeSeconds, storm.CellUpdraftMetresPerSecond
		};
		if (storm.CellStrength == 0) {
			if (cells != std::array<float, 3>{}) return false;
		} else if (!Bounded(cells[0], 1, 1048576) || !Bounded(cells[1], 1, 86400) ||
				   !Bounded(cells[2], 0, 64))
			return false;
		const std::array front{
			storm.FrontHeadingDegrees,
			storm.FrontOffsetMetres,
			storm.FrontSpeedMetresPerSecond,
			storm.FrontWidthMetres
		};
		if (storm.FrontDropCelsius == 0) return front == std::array<float, 4>{};
		return Bounded(front[0], -360, 360) && Bounded(front[1], -1048576, 1048576) &&
			   Bounded(front[2], 0, 64) && front[2] <= definition.MaximumVelocityMetresPerSecond &&
			   Bounded(front[3], 1, 262144);
	}

	StormDefinition MakeStorm(const scene::WeatherCompute &controls, const SimulationGrid &grid) {
		StormDefinition storm;
		storm.Enabled = controls.SoundingLevels > 0 || controls.CellStrength > 0 ||
						controls.FrontDropCelsius != 0 || controls.RainEvaporation > 0 ||
						controls.HailIntensity > 0;
		if (!storm.Enabled) return storm;
		storm.SurfacePressurePascals = controls.BasePressureHectopascals * 100;
		const scene::WeatherSounding sounding = scene::SoundingOf(controls);
		storm.WindFromLevels = sounding.Count > 0;
		storm.LevelCount = sounding.Count > 0 ? sounding.Count : 2;
		for (uint32_t index = 0; index < storm.LevelCount; ++index) {
			StormLevel &level = storm.Levels[index];
			if (sounding.Count > 0) {
				const scene::WeatherLevel &authored = sounding.Levels[index];
				level = {
					authored.AltitudeMetres,
					authored.TemperatureCelsius,
					authored.VapourMixingRatio,
					{authored.WindMetresPerSecond.X, authored.WindMetresPerSecond.Z}
				};
			} else {
				// The linear lapse needs only its two ends; the row above the top must stay inside them.
				level.AltitudeMetres =
					static_cast<float>(
						grid.Origin[1] + (index ? static_cast<int32_t>(grid.Cells[1]) + 1 : 0)
					) *
					grid.CellSizeMetres;
				level.TemperatureCelsius = std::clamp(
					controls.BaseTemperatureCelsius -
						controls.TemperatureLapseCelsiusPerKilometre * level.AltitudeMetres / 1000,
					-100.0f,
					60.0f
				);
				level.VapourKilogramsPerKilogram = controls.VapourMixingRatio;
			}
		}
		if (controls.CellStrength > 0) {
			storm.CellStrength = controls.CellStrength;
			storm.CellSpacingMetres = controls.CellSpacingMetres;
			storm.CellLifetimeSeconds = controls.CellLifetimeSeconds;
			storm.CellUpdraftMetresPerSecond = controls.CellUpdraftMetresPerSecond;
		}
		if (controls.FrontDropCelsius != 0) {
			storm.FrontDropCelsius = controls.FrontDropCelsius;
			storm.FrontHeadingDegrees = controls.FrontHeadingDegrees;
			storm.FrontOffsetMetres = controls.FrontOffsetMetres;
			storm.FrontSpeedMetresPerSecond = controls.FrontSpeedMetresPerSecond;
			storm.FrontWidthMetres = controls.FrontWidthMetres;
		}
		storm.RainEvaporation = controls.RainEvaporation;
		storm.HailIntensity = controls.HailIntensity;
		return storm;
	}

	void FillStormAir(SimulationState &state, const StormFrame &frame) {
		for (size_t index = 0; index < state.Cells.size(); ++index) {
			const auto position = Coordinate(index, state.Definition.Grid);
			const StormAir air = StormAirAt(
				frame,
				state.Definition.Grid,
				{static_cast<int32_t>(position[0]),
				 static_cast<int32_t>(position[1]),
				 static_cast<int32_t>(position[2])}
			);
			SolverCell &cell = state.Cells[index];
			cell.TemperatureCelsius = air.TemperatureCelsius;
			cell.VapourKilogramsPerKilogram = air.VapourKilogramsPerKilogram;
			cell.AtmosphericPressurePascals = frame.Rows[position[1]].PressurePascals;
			cell.VelocityMetresPerSecond[0] = air.WindMetresPerSecond[0];
			cell.VelocityMetresPerSecond[2] = air.WindMetresPerSecond[1];
		}
	}

	void AdvanceStormMomentum(
		const SimulationState &state,
		SimulationWorkspace &workspace,
		const SimulationForcing &forcing,
		float seconds
	) {
		const auto &definition = state.Definition;
		const auto &grid = definition.Grid;
		const auto &cells = state.Cells;
		const auto &frame = workspace.Storm;
		auto &next = workspace.ForcedCells;
		next = cells;
		const float projectionScale =
			seconds / (definition.DryAirKilogramsPerCubicMetre * grid.CellSizeMetres);
		// Projection overwrites its divergence row, so this pass borrows it for cell buoyancy.
		auto &buoyancy = workspace.Divergence;
		for (size_t index = 0; index < cells.size(); ++index)
			buoyancy[index] = workspace.TerrainFlags[index] & 1
								  ? 0
								  : Buoyancy(
										cells[index],
										FallingWater(state, index),
										frame.Rows[(index / grid.Cells[0]) % grid.Cells[1]],
										definition.DryAirKilogramsPerCubicMetre
									);
		const auto low = [&](size_t index, size_t axis) {
			return LowVelocity(index, axis, cells, workspace, forcing, projectionScale);
		};
		for (size_t index = 0; index < cells.size(); ++index) {
			const auto &velocity = cells[index].VelocityMetresPerSecond;
			const StormRow &row = frame.Rows[(index / grid.Cells[0]) % grid.Cells[1]];
			for (size_t axis = 0; axis < 3; ++axis) {
				const auto high = Neighbor(index, axis, 1, workspace);
				if (!high) {
					next[index].VelocityMetresPerSecond[axis] =
						Exterior(index, axis, 1, workspace) && OpenFace(grid, axis, 1)
							? OutsideVelocity(index, axis, 1, workspace, forcing)
							: 0;
					continue;
				}
				// Upwind fluxes through the control volume centred on this face.
				const float own = velocity[axis];
				float transport = 0;
				for (size_t across = 0; across < 3; ++across) {
					if (across == axis) {
						const float before = low(index, axis);
						const float after = cells[*high].VelocityMetresPerSecond[axis];
						const float lowSpeed = 0.5f * (before + own);
						const float highSpeed = 0.5f * (own + after);
						transport += highSpeed * (highSpeed >= 0 ? own : after) -
									 lowSpeed * (lowSpeed >= 0 ? before : own);
						continue;
					}
					const float lowSpeed = 0.5f * (low(index, across) + low(*high, across));
					const float highSpeed =
						0.5f * (velocity[across] + cells[*high].VelocityMetresPerSecond[across]);
					const auto beside = [&](int direction) {
						if (const auto neighbor = Neighbor(index, across, direction, workspace))
							return cells[*neighbor].VelocityMetresPerSecond[axis];
						if (axis == 1 || !Exterior(index, across, direction, workspace) ||
							!OpenFace(grid, across, direction))
							return own;
						return StormAirOutside(frame, grid, Coordinate(index, grid), across, direction)
							.WindMetresPerSecond[axis / 2];
					};
					transport += highSpeed * (highSpeed >= 0 ? own : beside(1)) -
								 lowSpeed * (lowSpeed >= 0 ? beside(-1) : own);
				}
				const float relaxation =
					axis == 1 ? 0
							  : forcing.WindRelaxationPerSecond * (row.WindMetresPerSecond[axis / 2] - own);
				const float lift = axis == 1 ? 0.5f * (buoyancy[index] + buoyancy[*high]) : 0;
				next[index].VelocityMetresPerSecond[axis] +=
					seconds * (forcing.AccelerationMetresPerSecondSquared[axis] + lift + relaxation -
							   transport / grid.CellSizeMetres);
			}
		}
	}

	bool TransportHail(
		SimulationState &state,
		SimulationWorkspace &workspace,
		const SimulationForcing &forcing,
		float seconds
	) {
		const auto &definition = state.Definition;
		const auto &grid = definition.Grid;
		const auto &projected = workspace.ForcedCells;
		const auto &mass = state.HailKilogramsPerCubicMetre;
		const auto &stones = state.HailStonesPerCubicMetre;
		const float courant = seconds / grid.CellSizeMetres;
		const float projectionScale =
			seconds / (definition.DryAirKilogramsPerCubicMetre * grid.CellSizeMetres);
		const double volume = std::pow(static_cast<double>(grid.CellSizeMetres), 3);
		const double fusion = FUSION_HEAT_JOULES_PER_KILOGRAM;
		const auto fall = [&](size_t index) {
			return mass[index] > 0 ? HailFallSpeed(HailMeanDiameter(mass[index], stones[index])) : 0;
		};
		for (size_t index = 0; index < mass.size(); ++index) {
			workspace.NextHail[index] = mass[index];
			workspace.NextHailStones[index] = stones[index];
			if (workspace.TerrainFlags[index] & 1) continue;
			const float ownFall = fall(index);
			float massChange = 0, stoneChange = 0, outgoing = 0;
			for (size_t axis = 0; axis < 3; ++axis)
				for (int direction : {-1, 1}) {
					const auto neighbor = Neighbor(index, axis, direction, workspace);
					const bool open =
						Exterior(index, axis, direction, workspace) && OpenFace(grid, axis, direction);
					const bool ground = axis == 1 && direction < 0 && !neighbor && !open;
					if (!neighbor && !open && !ground) continue;
					const float air =
						(direction > 0
							 ? projected[index].VelocityMetresPerSecond[axis]
							 : -LowVelocity(index, axis, projected, workspace, forcing, projectionScale));
					// Each cell's stones cross a face at their own speed, so both sides may exchange at once.
					const float leaving = std::max(0.0f, air - (axis == 1 ? direction * ownFall : 0));
					const float entering =
						neighbor && mass[*neighbor] > 0
							? std::max(0.0f, -(air - (axis == 1 ? direction * fall(*neighbor) : 0)))
							: 0;
					outgoing += leaving;
					const float lost = courant * leaving * mass[index];
					massChange -= lost;
					stoneChange -= courant * leaving * stones[index];
					if (neighbor) {
						massChange += courant * entering * mass[*neighbor];
						stoneChange += courant * entering * stones[*neighbor];
					} else if (ground) {
						state.Budget.HailWaterKilograms += volume * lost;
						state.Budget.HailEnthalpyJoules += volume * lost * fusion;
					} else {
						state.Budget.BoundaryWaterKilograms -= volume * lost;
						state.Budget.ExternalEnthalpyJoules += volume * lost * fusion;
					}
				}
			if (courant * outgoing > 1) return false;
			workspace.NextHail[index] = std::max(0.0f, mass[index] + massChange);
			workspace.NextHailStones[index] =
				workspace.NextHail[index] > 0 ? std::max(0.0f, stones[index] + stoneChange) : 0;
			if (workspace.NextHailStones[index] <= 0) workspace.NextHailStones[index] = 0;
		}
		return true;
	}

	void AdvanceStormScalars(
		SimulationState &state,
		SimulationWorkspace &workspace,
		const SimulationForcing &forcing,
		float seconds
	) {
		const auto &definition = state.Definition;
		const auto &grid = definition.Grid;
		const auto &cells = state.Cells;
		const auto &projected = workspace.ForcedCells;
		const auto &frame = workspace.Storm;
		const float size = grid.CellSizeMetres;
		const float air = definition.DryAirKilogramsPerCubicMetre;
		const float courant = seconds / size;
		const float projectionScale = seconds / (air * size);
		const float mixing = definition.DiffusionSquareMetresPerSecond / size;
		const float heatScale =
			definition.LatentHeatJoulesPerKilogram / definition.HeatCapacityJoulesPerKilogramCelsius;
		const float lapse = GRAVITY / definition.HeatCapacityJoulesPerKilogramCelsius;
		const float condensationShare = std::min(1.0f, seconds * definition.PhaseRelaxationPerSecond);
		const float precipitationShare = std::min(1.0f, seconds * definition.PrecipitationPerSecond);
		const float triggerShare = std::min(1.0f, seconds * TRIGGER_RELAXATION_PER_SECOND);
		const double volume = std::pow(static_cast<double>(size), 3);
		const double heat = volume * air * definition.HeatCapacityJoulesPerKilogramCelsius;
		const double latent = volume * air * definition.LatentHeatJoulesPerKilogram;
		const bool hail = !state.HailKilogramsPerCubicMetre.empty();
		auto &budget = state.Budget;
		auto &transported = workspace.NextCells;
		transported = cells;
		for (size_t index = 0; index < cells.size(); ++index) {
			if (workspace.TerrainFlags[index] & 1) continue;
			const auto position = Coordinate(index, grid);
			const StormRow &row = frame.Rows[position[1]];
			const float ownVapour = cells[index].VapourKilogramsPerKilogram;
			const float ownCloud = cells[index].CondensateKilogramsPerCubicMetre;
			const float ownHeat = cells[index].TemperatureCelsius - row.TemperatureCelsius;
			float vapourChange = 0, cloudChange = 0, heatChange = 0, liftChange = 0, divergence = 0;
			double boundaryVapour = 0, boundaryCloud = 0, boundaryHeat = 0;
			for (size_t axis = 0; axis < 3; ++axis)
				for (int direction : {-1, 1}) {
					const auto neighbor = Neighbor(index, axis, direction, workspace);
					const bool open = !neighbor && Exterior(index, axis, direction, workspace) &&
									  OpenFace(grid, axis, direction);
					// Positive speed leaves this cell through the face.
					const float speed =
						direction > 0
							? projected[index].VelocityMetresPerSecond[axis]
							: -LowVelocity(index, axis, projected, workspace, forcing, projectionScale);
					divergence += speed;
					if (!neighbor && !open) continue;
					const StormRow &other =
						axis != 1
							? row
							: frame.Rows
								  [direction > 0 ? position[1] + 1 : position[1] - (position[1] > 0 ? 1 : 0)];
					float vapour = 0, cloud = 0, temperature = 0;
					if (neighbor) {
						vapour = cells[*neighbor].VapourKilogramsPerKilogram;
						cloud = cells[*neighbor].CondensateKilogramsPerCubicMetre;
						temperature = cells[*neighbor].TemperatureCelsius;
					} else {
						const StormAir outside = StormAirOutside(frame, grid, position, axis, direction);
						vapour = outside.VapourKilogramsPerKilogram;
						cloud = forcing.Inflow.CondensateKilogramsPerCubicMetre;
						temperature = outside.TemperatureCelsius;
					}
					const float otherHeat = temperature - other.TemperatureCelsius;
					// Mixing acts on departures from the reference, so a resting sounding stays at rest.
					const float vapourFlux = speed * (speed >= 0 ? ownVapour : vapour) -
											 mixing * ((vapour - other.VapourKilogramsPerKilogram) -
													   (ownVapour - row.VapourKilogramsPerKilogram));
					const float cloudFlux =
						speed * (speed >= 0 ? ownCloud : cloud) - mixing * (cloud - ownCloud);
					const float heatFlux =
						speed * (speed >= 0 ? ownHeat : otherHeat) - mixing * (otherHeat - ownHeat);
					vapourChange -= courant * vapourFlux;
					cloudChange -= courant * cloudFlux;
					heatChange -= courant * heatFlux;
					if (axis == 1 && speed < 0) {
						// Entering air brings its reference temperature and works against gravity on the way.
						heatChange -= courant * speed * (other.TemperatureCelsius - row.TemperatureCelsius);
						const float work = -courant * speed * lapse * static_cast<float>(direction) * size;
						heatChange += work;
						liftChange += work;
					}
					if (open) {
						const double reference =
							(speed >= 0 ? row : other).TemperatureCelsius + KELVIN_OFFSET;
						boundaryVapour -= courant * static_cast<double>(vapourFlux);
						boundaryCloud -= courant * static_cast<double>(cloudFlux);
						boundaryHeat -= courant * (heatFlux + speed * reference);
					}
				}
			SolverCell &cell = transported[index];
			cell.VelocityMetresPerSecond = projected[index].VelocityMetresPerSecond;
			cell.ProjectionPressurePascals = projected[index].ProjectionPressurePascals;
			const float groundVapour =
				workspace.TerrainFlags[index] & 2
					? definition.GroundVapourFluxKilogramsPerSquareMetreSecond / (air * size)
					: 0;
			const float vapourSource = seconds * (forcing.VapourSourcePerSecond + groundVapour);
			const float cloudSource = seconds * forcing.CondensateSourceKilogramsPerCubicMetrePerSecond;
			const float cooling = seconds * forcing.CoolingCelsiusPerSecond;
			// Upwind shares sum to at most one, so only rounding can fall below zero.
			cell.VapourKilogramsPerKilogram = std::max(0.0f, ownVapour + vapourChange) + vapourSource;
			cell.CondensateKilogramsPerCubicMetre = std::max(0.0f, ownCloud + cloudChange) + cloudSource;
			cell.TemperatureCelsius += heatChange - cooling;
			budget.BoundaryWaterKilograms += volume * (air * boundaryVapour + boundaryCloud);
			budget.SourceWaterKilograms += volume * (air * static_cast<double>(vapourSource) + cloudSource);
			budget.ExternalEnthalpyJoules +=
				heat * (boundaryHeat - cooling) + latent * (boundaryVapour + vapourSource);
			budget.LiftWorkJoules += heat * liftChange;
			budget.DivergenceEnthalpyJoules +=
				heat * courant * divergence * (row.TemperatureCelsius + KELVIN_OFFSET);

			if (!frame.Triggers.empty()) {
				const auto target = TriggerTarget(
					frame,
					grid,
					{(static_cast<float>(grid.Origin[0]) + static_cast<float>(position[0]) + 0.5f) * size,
					 (static_cast<float>(grid.Origin[1]) + static_cast<float>(position[1]) + 0.5f) * size,
					 (static_cast<float>(grid.Origin[2]) + static_cast<float>(position[2]) + 0.5f) * size}
				);
				if (target[1] > 0) {
					const float warming =
						triggerShare *
						std::max(0.0f, row.TemperatureCelsius + target[0] - cell.TemperatureCelsius);
					const float moist =
						row.VapourKilogramsPerKilogram +
						target[1] * (REFERENCE_HUMIDITY *
										 SaturationRatio(row.TemperatureCelsius, row.PressurePascals) -
									 row.VapourKilogramsPerKilogram);
					const float wetting =
						triggerShare * std::max(0.0f, moist - cell.VapourKilogramsPerKilogram);
					cell.TemperatureCelsius += warming;
					cell.VapourKilogramsPerKilogram += wetting;
					budget.TriggerWaterKilograms += volume * air * wetting;
					budget.TriggerEnthalpyJoules += heat * warming + latent * wetting;
				}
			}

			const bool supersaturated = cell.VapourKilogramsPerKilogram >
										SaturationRatio(cell.TemperatureCelsius, row.PressurePascals);
			if (condensationShare > 0 && (supersaturated || cell.CondensateKilogramsPerCubicMetre > 0)) {
				const float transfer = condensationShare * SaturationTransfer(
															   cell.VapourKilogramsPerKilogram,
															   cell.TemperatureCelsius,
															   row.PressurePascals,
															   heatScale
														   );
				const float condensed = std::max(air * transfer, -cell.CondensateKilogramsPerCubicMetre);
				cell.CondensateKilogramsPerCubicMetre += condensed;
				cell.VapourKilogramsPerKilogram =
					std::max(0.0f, cell.VapourKilogramsPerKilogram - condensed / air);
				cell.TemperatureCelsius += heatScale * condensed / air;
			}
			float &falling = workspace.NextFallingCondensate[index];
			float rained =
				precipitationShare * std::max(
										 0.0f,
										 cell.CondensateKilogramsPerCubicMetre -
											 definition.PrecipitationThresholdKilogramsPerCubicMetre
									 );
			if (precipitationShare > 0 && falling > 0 && cell.CondensateKilogramsPerCubicMetre > 0) {
				const float exposure = seconds * RAIN_COLLECTION_PER_SECOND *
									   std::pow(falling / RAIN_REFERENCE, RAIN_COLLECTION_EXPONENT);
				rained += (cell.CondensateKilogramsPerCubicMetre - rained) * exposure / (1 + exposure);
			}
			rained = std::min(rained, 100 - falling);
			cell.CondensateKilogramsPerCubicMetre -= rained;
			falling += rained;
			if (definition.Storm.RainEvaporation > 0 && falling > 0 && !supersaturated) {
				const float deficit = -SaturationTransfer(
					cell.VapourKilogramsPerKilogram, cell.TemperatureCelsius, row.PressurePascals, heatScale
				);
				if (deficit > 0) {
					const float exposure = seconds * definition.Storm.RainEvaporation *
										   RAIN_EVAPORATION_PER_SECOND *
										   std::pow(falling / RAIN_REFERENCE, RAIN_EVAPORATION_EXPONENT);
					const float evaporated = std::min(falling, air * deficit * exposure / (1 + exposure));
					falling -= evaporated;
					cell.VapourKilogramsPerKilogram += evaporated / air;
					cell.TemperatureCelsius -= heatScale * evaporated / air;
				}
			}
			if (hail)
				ConvertHail(
					cell,
					falling,
					workspace.NextHail[index],
					workspace.NextHailStones[index],
					0.5f * (cell.VelocityMetresPerSecond[1] +
							LowVelocity(index, 1, projected, workspace, forcing, projectionScale)),
					definition,
					seconds
				);
		}
	}

	StormDiagnostics DiagnoseStorm(const SimulationState &state, const SimulationWorkspace &workspace) {
		constexpr float COLD_CELSIUS = 1;
		constexpr float CELL_UPDRAFT_METRES_PER_SECOND = 3;
		constexpr float CELL_CLOUD_KILOGRAMS_PER_CUBIC_METRE = 0.0001f;
		const auto &grid = state.Definition.Grid;
		const float size = grid.CellSizeMetres;
		StormDiagnostics result;
		float strongest = 0;
		uint32_t coldColumns = 0, cellColumns = 0;
		for (uint32_t z = 0; z < grid.Cells[2]; ++z)
			for (uint32_t x = 0; x < grid.Cells[0]; ++x) {
				float depth = 0;
				bool resting = true, ground = true, updraftColumn = false;
				for (uint32_t y = 0; y < grid.Cells[1]; ++y) {
					const size_t index = x + grid.Cells[0] * (y + static_cast<size_t>(grid.Cells[1]) * z);
					if (workspace.TerrainFlags[index] & 1) continue;
					const SolverCell &cell = state.Cells[index];
					const StormRow &row = workspace.Storm.Rows[y];
					if (ground && cell.TemperatureCelsius < row.TemperatureCelsius - COLD_CELSIUS)
						++coldColumns;
					ground = false;
					if (resting) {
						const float buoyancy = Buoyancy(
							cell,
							FallingWater(state, index),
							row,
							state.Definition.DryAirKilogramsPerCubicMetre
						);
						resting = buoyancy < 0;
						if (resting) depth -= 2 * buoyancy * size;
					}
					const auto below = Neighbor(index, 1, -1, workspace);
					const float updraft =
						0.5f * (cell.VelocityMetresPerSecond[1] +
								(below ? state.Cells[*below].VelocityMetresPerSecond[1] : 0));
					result.MaximumUpdraftMetresPerSecond =
						std::max(result.MaximumUpdraftMetresPerSecond, updraft);
					updraftColumn |=
						updraft >= CELL_UPDRAFT_METRES_PER_SECOND &&
						cell.CondensateKilogramsPerCubicMetre >= CELL_CLOUD_KILOGRAMS_PER_CUBIC_METRE;
					if (!state.HailKilogramsPerCubicMetre.empty())
						result.MaximumHailDiameterMetres = std::max(
							result.MaximumHailDiameterMetres,
							HailMeanDiameter(
								state.HailKilogramsPerCubicMetre[index], state.HailStonesPerCubicMetre[index]
							)
						);
				}
				strongest = std::max(strongest, depth);
				cellColumns += updraftColumn;
			}
		result.ColdPoolSpeedMetresPerSecond = std::sqrt(strongest);
		result.ColdPoolAreaSquareMetres = static_cast<float>(coldColumns) * size * size;
		result.CellAreaSquareMetres = static_cast<float>(cellColumns) * size * size;
		return result;
	}
}

namespace engine::weather {
	StormFrame MakeStormFrame(
		const SimulationDefinition &definition,
		const SimulationForcing &forcing,
		uint64_t tick,
		std::span<const float> groundHeightMetres
	) {
		using namespace detail;
		StormFrame frame;
		const StormDefinition &storm = definition.Storm;
		if (!storm.Enabled) return frame;
		frame.Active = true;
		const auto &grid = definition.Grid;
		const float size = grid.CellSizeMetres;
		const float bottom = static_cast<float>(grid.Origin[1]) * size;
		frame.Rows.reserve(grid.Cells[1] + 1);
		for (uint32_t y = 0; y <= grid.Cells[1]; ++y) {
			const float above = (static_cast<float>(y) + 0.5f) * size;
			const StormLevel level = LevelAt(storm, bottom + above);
			StormRow row;
			row.TemperatureCelsius = level.TemperatureCelsius;
			row.PressurePascals = PressureAt(storm, bottom + above);
			row.VapourKilogramsPerKilogram = std::min(
				level.VapourKilogramsPerKilogram,
				REFERENCE_HUMIDITY * SaturationRatio(row.TemperatureCelsius, row.PressurePascals)
			);
			row.FrontShare =
				std::clamp((FRONT_TOP_METRES - above) / (FRONT_TOP_METRES - FRONT_FULL_METRES), 0.0f, 1.0f);
			row.WindMetresPerSecond =
				storm.WindFromLevels
					? level.WindMetresPerSecond
					: std::array{forcing.WindTargetMetresPerSecond[0], forcing.WindTargetMetresPerSecond[2]};
			frame.Rows.push_back(row);
		}
		const double seconds = static_cast<double>(tick) / definition.TickRate;
		if (storm.FrontDropCelsius != 0) {
			const double radians = storm.FrontHeadingDegrees * std::numbers::pi / 180;
			frame.FrontCos = static_cast<float>(std::cos(radians));
			frame.FrontSin = static_cast<float>(std::sin(radians));
			frame.FrontDistanceMetres = static_cast<float>(
				std::min(1e8, storm.FrontOffsetMetres + storm.FrontSpeedMetresPerSecond * seconds)
			);
			frame.FrontWidthMetres = storm.FrontWidthMetres;
			frame.FrontDropCelsius = storm.FrontDropCelsius;
			frame.FrontSpeedMetresPerSecond = storm.FrontSpeedMetresPerSecond;
		}
		if (storm.CellStrength == 0) return frame;
		// The trigger lattice spans the domain exactly, so even a domain smaller than the authored
		// spacing grows one cell at a time.
		std::array<uint32_t, 2> sites{};
		std::array<float, 2> pitch{};
		for (size_t axis = 0; axis < 2; ++axis) {
			const float extent = static_cast<float>(grid.Cells[axis * 2]) * size;
			sites[axis] = std::clamp(
				static_cast<uint32_t>(std::min(128.0f, extent / storm.CellSpacingMetres + 0.5f)),
				1u,
				std::max(1u, grid.Cells[axis * 2] / TRIGGER_MINIMUM_PITCH_CELLS)
			);
			pitch[axis] = extent / static_cast<float>(sites[axis]);
		}
		const float thickness = static_cast<float>(grid.Cells[1]) * size;
		frame.TriggerRadiusMetres = std::max(
			1.5f * size,
			std::min(TRIGGER_MAXIMUM_RADIUS_METRES, TRIGGER_SPACING_SHARE * std::min(pitch[0], pitch[1]))
		);
		frame.TriggerHeightMetres =
			std::max(2 * size, std::min(TRIGGER_MAXIMUM_HEIGHT_METRES, 0.25f * thickness));
		// The warmth that lifts air from rest to the mature updraft over twice the bubble's own depth, when
		// half of it is spent on the air around. Latent heat carries the cell on from there.
		const float updraft = storm.CellUpdraftMetresPerSecond;
		frame.TriggerTemperatureCelsius = std::min(
			TRIGGER_MAXIMUM_CELSIUS,
			updraft * updraft * (frame.Rows[0].TemperatureCelsius + KELVIN) /
				(GRAVITY * std::min(TRIGGER_MAXIMUM_LIFT_METRES, thickness))
		);
		const uint32_t era = Hash(
			definition.Seed ^ Hash(static_cast<uint32_t>(definition.WorldEpoch)) ^
			Hash(static_cast<uint32_t>(definition.WorldEpoch >> 32) ^ 0x43454c4cu)
		);
		for (uint32_t z = 0; z < sites[1]; ++z)
			for (uint32_t x = 0; x < sites[0]; ++x) {
				const uint32_t site = Hash(era ^ (x * 0x9e3779b9u) ^ (z * 0xc2b2ae35u));
				const double life = seconds / storm.CellLifetimeSeconds + (site >> 16) / 65536.0;
				const double cycle = std::floor(life);
				const double age = life - cycle;
				if (age >= TRIGGER_LIFE_SHARE) continue;
				const auto turn = static_cast<uint64_t>(cycle);
				const uint32_t born = Hash(
					site ^ Hash(static_cast<uint32_t>(turn)) ^ Hash(static_cast<uint32_t>(turn >> 32) ^ 1u)
				);
				const float envelope = static_cast<float>(age / TRIGGER_LIFE_SHARE);
				const float drift = static_cast<float>(age * storm.CellLifetimeSeconds);
				StormTrigger trigger;
				const auto place = [&](size_t axis, uint32_t lattice, uint32_t random) {
					return static_cast<float>(grid.Origin[axis * 2]) * size +
						   (static_cast<float>(lattice) + 0.25f + 0.5f * static_cast<float>(random) / 65536) *
							   pitch[axis] +
						   forcing.WindTargetMetresPerSecond[axis * 2] * drift;
				};
				trigger.CentreX = place(0, x, born & 65535);
				trigger.CentreZ = place(1, z, born >> 16);
				trigger.Amount = storm.CellStrength * std::min(1.0f, 4 * envelope * (1 - envelope));
				trigger.BaseY = bottom;
				std::array<uint32_t, 2> column{};
				const std::array centre{trigger.CentreX, trigger.CentreZ};
				for (size_t axis = 0; axis < 2; ++axis) {
					const float cells = static_cast<float>(grid.Cells[axis * 2]);
					float local = std::floor(centre[axis] / size) - static_cast<float>(grid.Origin[axis * 2]);
					if (grid.Boundaries[axis * 2] == SolverBoundary::Periodic)
						local -= cells * std::floor(local / cells);
					column[axis] = static_cast<uint32_t>(std::clamp(local, 0.0f, cells - 1));
				}
				const size_t ground = column[0] + static_cast<size_t>(grid.Cells[0]) * column[1];
				if (ground < groundHeightMetres.size() && groundHeightMetres[ground] != NO_TERRAIN_HEIGHT)
					trigger.BaseY = std::max(trigger.BaseY, groundHeightMetres[ground]);
				frame.Triggers.push_back(trigger);
			}
		return frame;
	}

	StormAir
	StormAirAt(const StormFrame &frame, const SimulationGrid &grid, const std::array<int32_t, 3> &cell) {
		using namespace detail;
		const StormRow &row = frame.Rows[static_cast<size_t>(
			std::clamp(cell[1], 0, static_cast<int32_t>(frame.Rows.size()) - 1)
		)];
		StormAir air{row.TemperatureCelsius, row.VapourKilogramsPerKilogram, row.WindMetresPerSecond};
		if (frame.FrontDropCelsius == 0 || row.FrontShare == 0) return air;
		const float x =
			static_cast<float>(grid.Origin[0] + cell[0]) * grid.CellSizeMetres + 0.5f * grid.CellSizeMetres;
		const float z =
			static_cast<float>(grid.Origin[2] + cell[2]) * grid.CellSizeMetres + 0.5f * grid.CellSizeMetres;
		const float ahead = x * frame.FrontCos + z * frame.FrontSin - frame.FrontDistanceMetres;
		const float behind = std::clamp(0.5f - ahead / frame.FrontWidthMetres, 0.0f, 1.0f);
		const float share = behind * behind * (3 - 2 * behind) * row.FrontShare;
		if (share == 0) return air;
		air.TemperatureCelsius -= frame.FrontDropCelsius * share;
		air.VapourKilogramsPerKilogram = std::min(
			air.VapourKilogramsPerKilogram,
			REFERENCE_HUMIDITY * SaturationRatio(air.TemperatureCelsius, row.PressurePascals)
		);
		// The air behind moves along the heading at the front's speed and keeps its crosswind.
		const float push =
			share * (frame.FrontSpeedMetresPerSecond - air.WindMetresPerSecond[0] * frame.FrontCos -
					 air.WindMetresPerSecond[1] * frame.FrontSin);
		air.WindMetresPerSecond[0] += push * frame.FrontCos;
		air.WindMetresPerSecond[1] += push * frame.FrontSin;
		return air;
	}

	StormAir StormAirOutside(
		const StormFrame &frame,
		const SimulationGrid &grid,
		const std::array<uint32_t, 3> &cell,
		size_t axis,
		int direction
	) {
		std::array<int32_t, 3> outside{
			static_cast<int32_t>(cell[0]), static_cast<int32_t>(cell[1]), static_cast<int32_t>(cell[2])
		};
		outside[axis] += direction;
		return StormAirAt(frame, grid, outside);
	}
}
