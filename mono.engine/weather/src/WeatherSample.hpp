#pragma once

// Shared scalar response and codec after either scalar or packed integer noise evaluation.

#include <engine/weather/Weather.hpp>

#include <algorithm>
#include <array>
#include <cstddef>

namespace engine::weather::detail {

	// How many bits to slow one noise purpose's evolution by. Each purpose
	// cross-fades between random lattices every `256 << shift` phase ticks.
	//
	// Real clouds keep their bodies for minutes and break up at the edges in
	// seconds, so the slow fields - fronts, the cloud body, moisture,
	// temperature and gusts - outlast the fast erosion detail. With one shared
	// rate the whole field re-randomised every 12.8 s at 20 Hz, and clouds
	// faded in and out in place instead of drifting and dissolving. Mirrored
	// by `WeatherEvolutionShift` in `weather-common.glsl`.
	inline uint32_t EvolutionShift(uint32_t purpose) {
		switch (purpose) {
		case 0x46524f4eu:
			return 6;	  // front
		case 0x4d4f4953u: // moisture
		case 0x424f4459u: // body
		case 0x54454d50u:
			return 4; // temperature
		case 0x45524f53u:
			return 0; // erosion detail
		default:
			return 3; // wind disturbance
		}
	}

	// The phase tick one purpose evolves on, after `EvolutionShift`.
	inline uint64_t EvolutionTick(uint64_t phaseTick, uint32_t purpose) {
		return phaseTick >> EvolutionShift(purpose);
	}

	// One of the two lattices a purpose fades between: its epoch, and how far the phase tick is
	// past that lattice's birth. The next epoch is not yet born, so its age is negative.
	struct NoiseEpoch {
		uint32_t Epoch = 0;
		int32_t Age = 0;
	};
	inline std::array<NoiseEpoch, 2> NoiseEpochs(uint64_t phaseTick, uint32_t purpose) {
		const uint32_t shift = EvolutionShift(purpose) + 8u;
		const uint32_t epoch = static_cast<uint32_t>(phaseTick >> shift);
		const int32_t age = static_cast<int32_t>(phaseTick & ((uint64_t{1} << shift) - 1u));
		return {NoiseEpoch{epoch, age}, NoiseEpoch{epoch + 1u, age - (1 << shift)}};
	}

	// How far one cell's material has moved from where uniform wind would have put it. Each noise
	// lattice leans with the wind over its own life rather than from tick zero, so shear tilts
	// and stretches cloud by a bounded amount however old the weather is.
	struct MaterialShift {
		// Drift relative to the steering wind in Q16 cells per phase tick, at most one cell.
		std::array<int32_t, 2> DriftQ16{};
		// Q8 cells an updraft has raised the material by.
		uint32_t RiseQ8 = 0;
	};
	inline uint32_t DriftQ8(int32_t driftQ16, int32_t age) {
		return static_cast<uint32_t>((driftQ16 * age) >> 8);
	}

	// A fixed rotation of one purpose's horizontal noise lattice, as integer
	// cosine and sine scaled by a Pythagorean hypotenuse (5 or 13), plus the
	// bits added to its shift to undo most of that scale. The lattice reads
	// `u = x * Cos + z * Sin` and `v = z * Cos - x * Sin` in modular uint32, so
	// wind displacement rotates the same way and the 24-bit torus still holds.
	// Unrotated value noise sits on the cell axes and its features read as
	// axis-aligned boxes; the body and the erosion detail turn by different
	// angles so neither lattice lines up with the cells or with the other.
	// Mirrored by `WeatherRotation` in `weather-common.glsl`.
	struct LatticeRotation {
		uint32_t Cos = 0;
		uint32_t Sin = 0;
		uint32_t ExtraShift = 0;
	};
	inline LatticeRotation PurposeRotation(uint32_t purpose) {
		return purpose == 0x45524f53u ? LatticeRotation{12u, 5u, 4u} : LatticeRotation{3u, 4u, 2u};
	}

	inline int32_t ClampSigned(int32_t value) {
		return std::clamp(value, -127, 127);
	}
	inline uint8_t ClampByte(int32_t value) {
		return static_cast<uint8_t>(std::clamp(value, 0, 255));
	}
	inline uint32_t VerticalEnvelope(const WeatherDefinition &definition, int32_t y) {
		const int64_t offset = static_cast<int64_t>(y) - definition.BaseCell;
		if (offset < 0 || static_cast<uint64_t>(offset) >= definition.ThicknessCells) return 0;
		const uint32_t fraction =
			(static_cast<uint32_t>(offset) * 2u + 1u) * 255u / (definition.ThicknessCells * 2u);
		return std::min(fraction * 2u, (255u - fraction) * 2u);
	}

	// Cloud envelope of a storm tower: full through the column, closing only near its ends.
	inline uint32_t StormEnvelope(uint32_t fraction) {
		return std::min({fraction * 8u, (255u - fraction) * 8u, 255u});
	}

	// Fraction of the way through the layer in codes, zero below it and 255 above it.
	inline uint32_t LayerFraction(const WeatherDefinition &definition, int32_t y) {
		const int64_t offset = static_cast<int64_t>(y) - definition.BaseCell;
		if (offset < 0) return 0;
		if (static_cast<uint64_t>(offset) >= definition.ThicknessCells) return 255;
		return (static_cast<uint32_t>(offset) * 2u + 1u) * 255u / (definition.ThicknessCells * 2u);
	}

	// The sounding at one altitude.
	struct LevelSample {
		std::array<int32_t, 2> DriftQ16{};
		std::array<int32_t, 3> Wind{};
		int32_t Vapour = 0;
		int32_t Saturation = 0;
	};

	inline int32_t MixCode(int32_t first, int32_t second, int32_t fractionQ8) {
		return first + (second - first) * fractionQ8 / 256;
	}

	// Interpolates the definition's levels; requires a nonzero count. The end levels extend beyond.
	inline LevelSample SampleLevels(const WeatherDefinition &definition, int32_t y) {
		uint32_t upper = 0;
		while (upper < definition.LevelCount && definition.Levels[upper].Cell <= y)
			++upper;
		const WeatherDefinitionLevel &first = definition.Levels[upper == 0 ? 0 : upper - 1];
		const WeatherDefinitionLevel &second =
			definition.Levels[upper == definition.LevelCount ? upper - 1 : upper];
		const int32_t fraction =
			second.Cell > first.Cell ? (y - first.Cell) * 256 / (second.Cell - first.Cell) : 0;
		LevelSample sample;
		for (uint32_t axis = 0; axis < 2; ++axis)
			sample.DriftQ16[axis] = MixCode(first.DriftQ16[axis], second.DriftQ16[axis], fraction);
		for (uint32_t axis = 0; axis < 3; ++axis)
			sample.Wind[axis] = MixCode(first.Wind[axis], second.Wind[axis], fraction);
		sample.Vapour =
			MixCode(static_cast<int32_t>(first.Vapour), static_cast<int32_t>(second.Vapour), fraction);
		sample.Saturation = MixCode(
			static_cast<int32_t>(first.Saturation), static_cast<int32_t>(second.Saturation), fraction
		);
		return sample;
	}

	// What the storm cell over one coordinate adds to the noise field, in codes.
	struct StormSample {
		// Cloud amount before noise erodes its edge, and rain in the column.
		uint32_t Cloud = 0;
		uint32_t Rain = 0;
		// Q8 cells the updraft has lifted the surrounding cloud by.
		uint32_t RiseQ8 = 0;
		int32_t Temperature = 0;
		int32_t Pressure = 0;
		std::array<int32_t, 3> Wind{};
	};

	// Linear rise of a 16-bit cell age from 0 at `start` to 255 at `end`.
	inline uint32_t AgeRamp(uint32_t age, uint32_t start, uint32_t end) {
		return (std::clamp(age, start, end) - start) * 255u / (end - start);
	}

	// Parabolic falloff from 255 at a centre to 0 at `radius`, from a squared distance.
	inline uint32_t RadialFalloff(uint32_t squared, uint32_t radius) {
		const uint32_t limit = radius * radius;
		return squared >= limit ? 0u : (limit - squared) * 255u / limit;
	}

	inline int32_t ScaleCode(int32_t value, uint32_t code) {
		return value * static_cast<int32_t>(code) / 255;
	}

	// Storm cells live on a brick lattice that drifts with the steering wind. Each lattice square
	// hashes one cell per lifetime: whether it forms, how strong it is and where it stands. The
	// cell grows, rains, spreads a cold pool and decays as a pure function of the phase tick, and
	// leans with the sounding. Lengths are in 1/4096 of the lattice spacing, and every part stays
	// inside its own square, so one lookup is complete. Mirrored by `WeatherStorm` in
	// `weather-common.glsl`.
	inline StormSample SampleStorm(
		const WeatherDefinition &definition,
		const WeatherTime &time,
		CellCoordinate coordinate,
		const std::array<int32_t, 2> &driftQ16
	) {
		constexpr int32_t CENTRE = 2048;
		constexpr int32_t TILT_LIMIT = 512;
		constexpr int32_t CORE_RADIUS = 512;
		constexpr int32_t RAIN_RADIUS = 640;
		StormSample storm;
		if (definition.CellStrength == 0) return storm;
		const uint32_t shift = definition.CellShift;
		const uint32_t lattice = shift + 8u;
		const uint32_t localMask = (1u << lattice) - 1u;
		const uint32_t z = static_cast<uint32_t>(coordinate.Z) * 256u - time.DisplacementQ8[2];
		const uint32_t row = z >> lattice;
		const uint32_t x = static_cast<uint32_t>(coordinate.X) * 256u - time.DisplacementQ8[0] +
						   ((row & 1u) << (lattice - 1u));
		const uint32_t column = x >> lattice;
		const int32_t localX = static_cast<int32_t>((x & localMask) >> (shift - 4u));
		const int32_t localZ = static_cast<int32_t>((z & localMask) >> (shift - 4u));
		const uint32_t key = Hash(
			definition.Seed ^ Hash(definition.LayerKey) ^ 0x43454c4cu ^ (column * 0x9e3779b9u) ^
			(row * 0xc2b2ae35u)
		);
		const uint32_t lifetime = definition.CellLifetimeShift;
		const uint32_t phase =
			static_cast<uint32_t>(time.PhaseTick) + (Hash(key ^ 0x50484153u) & ((1u << lifetime) - 1u));
		const uint32_t ticks = phase & ((1u << lifetime) - 1u);
		const uint32_t age = lifetime >= 16u ? ticks >> (lifetime - 16u) : ticks << (16u - lifetime);
		const uint32_t random = Hash(key ^ Hash(phase >> lifetime));
		if ((random & 255u) >= 96u + definition.CellStrength / 2u) return storm;
		const uint32_t intensity = definition.CellStrength * (160u + ((random >> 8u) & 95u)) / 255u;
		const int32_t centreX = CENTRE + static_cast<int32_t>((random >> 16u) & 255u) * 2 - 256;
		const int32_t centreZ = CENTRE + static_cast<int32_t>(random >> 24u) * 2 - 256;

		// The sounding carries each height of the cell its own way for a sixteenth of its life.
		const int32_t tiltTicks = 1 << (std::min(lifetime, 18u) - 4u);
		const auto tilt = [&](int32_t drift) {
			return std::clamp((drift * tiltTicks) >> (shift + 4u), -TILT_LIMIT, TILT_LIMIT);
		};
		const int32_t dx = localX - centreX - tilt(driftQ16[0]);
		const int32_t dz = localZ - centreZ - tilt(driftQ16[1]);
		const uint32_t squared = static_cast<uint32_t>(dx * dx + dz * dz);
		const uint32_t fraction = LayerFraction(definition, coordinate.Y);
		const bool below = coordinate.Y < definition.BaseCell;
		const uint32_t ground = static_cast<uint32_t>(std::clamp(coordinate.Y, 0, 65535));

		const uint32_t updraftLife =
			std::min(AgeRamp(age, 0u, 16384u), 255u - AgeRamp(age, 28000u, 44000u)) * intensity / 255u;
		const uint32_t updraftHeight = below ? std::min(ground, 4u) * 16u
											 : std::min({fraction * 4u + 64u, (255u - fraction) * 4u, 255u});
		const uint32_t updraft =
			updraftLife * RadialFalloff(squared, CORE_RADIUS) / 255u * updraftHeight / 255u;
		storm.RiseQ8 = updraft * definition.ThicknessCells / 8u;

		// The tower flares into an anvil over its upper half.
		const uint32_t flare = fraction > 115u ? fraction - 115u : 0u;
		const uint32_t anvil = static_cast<uint32_t>(CORE_RADIUS) * flare * flare / 19600u;
		const uint32_t cloudLife =
			std::min(AgeRamp(age, 2000u, 20000u), 255u - AgeRamp(age, 48000u, 64000u)) * intensity / 255u;
		const uint32_t body = RadialFalloff(squared, static_cast<uint32_t>(CORE_RADIUS) + anvil);
		storm.Cloud = below ? 0u : cloudLife * body / 255u;

		const uint32_t rainLife =
			std::min(AgeRamp(age, 14000u, 24000u), 255u - AgeRamp(age, 44000u, 58000u)) * intensity / 255u;
		storm.Rain = rainLife * std::min(RadialFalloff(squared, RAIN_RADIUS) * 2u, 255u) / 255u;
		const uint32_t downdraft = fraction < 128u ? storm.Rain * (128u - fraction) / 256u : 0u;

		// The cold pool spreads on the ground around the untilted cell, fastest at its edge.
		const int32_t poolX = localX - centreX;
		const int32_t poolZ = localZ - centreZ;
		const int32_t poolRadius = 256 + 1280 * static_cast<int32_t>(AgeRamp(age, 16000u, 60000u)) / 255;
		const uint32_t poolHeight =
			ground < definition.ColdPoolCells ? 255u - ground * 255u / definition.ColdPoolCells : 0u;
		const uint32_t poolLife =
			std::min(AgeRamp(age, 16000u, 26000u), 255u - AgeRamp(age, 50000u, 65000u)) * intensity / 255u;
		const uint32_t pool = definition.ColdPool == 0
								  ? 0u
								  : poolLife *
										std::min(
											RadialFalloff(
												static_cast<uint32_t>(poolX * poolX + poolZ * poolZ),
												static_cast<uint32_t>(poolRadius)
											) * 3u,
											255u
										) /
										255u * poolHeight / 255u;
		// Warm air rides up over the leading edge, where the pool is neither absent nor deep.
		const uint32_t edge = std::min(pool * (255u - pool) / 64u, 255u);
		if (!below && fraction < 64u) storm.Cloud = std::min(storm.Cloud + edge / 2u, 255u);

		storm.Temperature =
			static_cast<int32_t>(updraft / 32u) - ScaleCode(static_cast<int32_t>(definition.ColdPool), pool);
		storm.Pressure = static_cast<int32_t>(pool / 32u) - static_cast<int32_t>(updraft / 24u);
		const int32_t gust = static_cast<int32_t>(definition.ColdPoolGust);
		const int32_t inflow = static_cast<int32_t>(definition.CellInflow);
		// Air converges on the tower below its middle and spreads from it above.
		const int32_t spread = (static_cast<int32_t>(fraction) - 128) * inflow / 128;
		const uint32_t flow = updraftLife * body / 255u;
		storm.Wind[0] =
			ScaleCode(gust * poolX / poolRadius, pool) + ScaleCode(spread * dx / (2 * CORE_RADIUS), flow);
		storm.Wind[2] =
			ScaleCode(gust * poolZ / poolRadius, pool) + ScaleCode(spread * dz / (2 * CORE_RADIUS), flow);
		storm.Wind[1] = static_cast<int32_t>(definition.CellUpdraft * (updraft + edge / 3u) / 255u) -
						static_cast<int32_t>(definition.CellUpdraft * downdraft / 255u);
		return storm;
	}

	// What the moving front adds to one coordinate, in codes.
	struct FrontSample {
		// How far into the air behind the front, and how near to the boundary itself.
		uint32_t Behind = 0;
		uint32_t Band = 0;
	};

	// The front is a straight line carried along its heading by the phase tick, bent by the
	// large-scale front noise. The colder air forms a wedge under the warmer, so the boundary
	// leans two cells back per cell of height toward the cold side. Mirrored by `WeatherFront` in
	// `weather-common.glsl`.
	inline FrontSample SampleFront(
		const WeatherDefinition &definition, const WeatherTime &time, CellCoordinate coordinate, int32_t noise
	) {
		FrontSample front;
		if (definition.FrontDrop == 0) return front;
		const uint32_t travel = static_cast<uint32_t>((time.PhaseTick * definition.FrontSpeedQ20) >> 12u);
		const uint32_t along =
			static_cast<uint32_t>(coordinate.X) * static_cast<uint32_t>(definition.FrontCosQ8) +
			static_cast<uint32_t>(coordinate.Z) * static_cast<uint32_t>(definition.FrontSinQ8);
		const int32_t distance =
			static_cast<int32_t>(along - travel - static_cast<uint32_t>(definition.FrontOffsetQ8)) /
			static_cast<int32_t>(definition.FrontStepQ8);
		const int32_t height =
			std::clamp(coordinate.Y, 0, 65535) * 512 / static_cast<int32_t>(definition.FrontStepQ8);
		const int32_t lean = definition.FrontDrop > 0 ? height : -height;
		const int32_t position = std::clamp(distance, -(1 << 30), 1 << 30) + lean + noise;
		front.Behind = static_cast<uint32_t>(std::clamp((256 - position) / 2, 0, 255));
		front.Band = static_cast<uint32_t>(std::max(255 - std::abs(position), 0));
		return front;
	}

	// Everything about one cell that does not come from noise. Evaluated first, because it also
	// says where the noise is read.
	struct CellBackground {
		// Zero without a sounding.
		LevelSample Levels;
		StormSample Storm;
		MaterialShift Material;
	};
	inline CellBackground SampleBackground(
		const WeatherDefinition &definition, const WeatherTime &time, CellCoordinate coordinate
	) {
		CellBackground background;
		if (definition.LevelCount != 0) background.Levels = SampleLevels(definition, coordinate.Y);
		background.Storm = SampleStorm(definition, time, coordinate, background.Levels.DriftQ16);
		background.Material = {background.Levels.DriftQ16, background.Storm.RiseQ8};
		return background;
	}

	// Combines noise with the sounding, storm cell and front into one encoded cell.
	inline EncodedCell FinishWeatherSample(
		const WeatherDefinition &definition,
		const WeatherTime &time,
		CellCoordinate coordinate,
		const std::array<uint32_t, 8> &noise,
		const CellBackground &background
	) {
		const LevelSample &levels = background.Levels;
		const StormSample &storm = background.Storm;
		const bool sounding = definition.LevelCount != 0;
		const int32_t front = static_cast<int32_t>(noise[0]) - 127;
		const int32_t moisture = static_cast<int32_t>(noise[1]) - 127;
		const uint32_t body = noise[2];
		const uint32_t detail = noise[3];
		const int32_t temperature = static_cast<int32_t>(noise[4]) - 127;
		uint32_t envelope = VerticalEnvelope(definition, coordinate.Y);
		const int32_t frontAmount = front * static_cast<int32_t>(definition.FrontContrast) / 255;
		const int32_t meanVapour = sounding ? levels.Vapour : static_cast<int32_t>(definition.Vapour);
		uint8_t vapour = ClampByte(meanVapour + moisture / 4 + frontAmount / 4);
		const uint32_t shape = static_cast<uint32_t>(
			std::clamp(static_cast<int32_t>((body * 3u + detail) / 4u) + frontAmount / 3, 0, 255)
		);
		const uint32_t threshold = 255u - std::min(definition.Coverage, 255u);
		uint32_t covered =
			shape > threshold ? (shape - threshold) * 255u / std::max(definition.Coverage, 1u) : 0u;
		uint32_t growth = 255u - definition.Growth + definition.Growth * body / 255u;
		const int32_t temperatureAnomaly = ClampSigned(
			(temperature - frontAmount / 2) * static_cast<int32_t>(definition.TemperatureVariation) / 127
		);
		// Clamp layer-local height before the bounded signed product, also outside the layer.
		const int32_t altitude = static_cast<int32_t>(
			std::clamp(static_cast<int64_t>(coordinate.Y) - definition.BaseCell, int64_t{0}, int64_t{65536})
		);
		const int32_t altitudeResponse = altitude * (definition.SaturationLapseQ8 / 256) +
										 altitude * (definition.SaturationLapseQ8 % 256) / 256;
		const int32_t saturation = std::clamp(
			(sounding ? levels.Saturation : definition.SaturationBase - altitudeResponse) +
				temperatureAnomaly * static_cast<int32_t>(definition.TemperatureSaturationQ8) / 256,
			0,
			255
		);
		uint32_t excess = vapour > saturation ? static_cast<uint32_t>(vapour - saturation) : 0u;
		const FrontSample weatherFront = SampleFront(definition, time, coordinate, front / 2);
		const uint32_t fraction = LayerFraction(definition, coordinate.Y);
		// Lifted air brings the low-level moisture up, so storms and the front condense where the
		// ambient air would not. Noise erodes their edges as it does any cloud.
		const uint32_t frontCloud =
			fraction < 200u
				? weatherFront.Band *
					  std::min(static_cast<uint32_t>(std::abs(definition.FrontDrop)) * 8u, 255u) / 255u
				: 0u;
		const uint32_t raised = std::min(storm.Cloud + frontCloud, 255u);
		const uint32_t eroded =
			static_cast<uint32_t>(std::clamp(static_cast<int32_t>((raised + shape) * 2u) - 320, 0, 255));
		const uint32_t lifted = eroded * std::min(raised * 4u, 255u) / 255u;
		if (lifted > 0 && envelope > 0) {
			const uint32_t tower = StormEnvelope(fraction);
			if (tower > envelope) envelope += (tower - envelope) * lifted / 255u;
			covered += (255u - covered) * lifted / 255u;
			growth += (255u - growth) * lifted / 255u;
			excess = std::max(excess, definition.Vapour * 3u / 4u * lifted / 255u);
			vapour = std::max(vapour, static_cast<uint8_t>(definition.Vapour * lifted / 255u));
		}
		const uint32_t condensate = covered * envelope / 255u * growth / 255u * excess / 255u;
		CellValues values;
		values.Condensate = static_cast<uint8_t>(condensate);
		values.Vapour = vapour;
		values.TemperatureAnomaly = static_cast<int16_t>(ClampSigned(
			temperatureAnomaly + storm.Temperature - ScaleCode(definition.FrontDrop, weatherFront.Behind)
		));
		values.PressureAnomaly = static_cast<int16_t>(ClampSigned(
			front * static_cast<int32_t>(definition.PressureVariation) / 127 + storm.Pressure +
			ScaleCode(definition.FrontDrop, weatherFront.Behind) / 2
		));
		const int32_t frontGust = ScaleCode(static_cast<int32_t>(definition.FrontGust), weatherFront.Behind);
		const std::array<int32_t, 3> frontWind{
			frontGust * definition.FrontCosQ8 / 256,
			ScaleCode(static_cast<int32_t>(definition.FrontGust), weatherFront.Band),
			frontGust * definition.FrontSinQ8 / 256
		};
		for (uint32_t axis = 0; axis < 3; axis++) {
			const int32_t disturbance = static_cast<int32_t>(noise[5u + axis]) - 127;
			const int32_t altitudeShear =
				axis != 1u && !sounding ? static_cast<int32_t>(envelope) * definition.Shear / 255 : 0;
			const int32_t lift = axis == 1u ? static_cast<int32_t>(condensate) * definition.Lift / 255 : 0;
			values.Wind[axis] = static_cast<int16_t>(ClampSigned(
				(sounding ? levels.Wind[axis] : definition.WindCodes[axis]) +
				disturbance * static_cast<int32_t>(definition.Turbulence) / 127 + altitudeShear + lift +
				storm.Wind[axis] + frontWind[axis]
			));
		}
		// A sounding knows where cloud freezes; otherwise the authored fraction holds everywhere.
		const int32_t frozen = sounding ? std::clamp(
											  (coordinate.Y - definition.IceCell) * 255 /
												  static_cast<int32_t>(definition.IceSpanCells),
											  0,
											  255
										  )
										: 0;
		values.Ice = static_cast<uint8_t>(std::max(static_cast<int32_t>(definition.Ice), frozen));
		return *Encode(values);
	}

	size_t EvaluatePackedCells(
		const WeatherDefinition &definition,
		const WeatherTime &time,
		std::span<const CellCoordinate> coordinates,
		std::span<EncodedCell> output
	);
}
