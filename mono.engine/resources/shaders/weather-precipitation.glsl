#ifndef WEATHER_PRECIPITATION_GLSL
#define WEATHER_PRECIPITATION_GLSL

// What falls through one point of a weather field, and the wind there. Mirrors `SampleConsumers`
// (procedural) and `SamplePhysicalField` (stateful) in weather/src, which stay the reference.
//
// Include weather-common.glsl and weather-precipitation-map.glsl first. A shader that also reads
// stateful weather names the resident solver storage before including this:
//
//   WEATHER_PHYSICAL_CELLS    `vec4` pairs: vapour, condensate, Celsius, pascals; then velocity
//   WEATHER_PHYSICAL_RAIN     `float` falling water, kg per cubic metre
//   WEATHER_PHYSICAL_TERRAIN  `uint` flags, bit 0 for solid
//   WEATHER_PHYSICAL_HAIL     `vec2` hail mass and stones per cubic metre

const uint WEATHER_FALL_STATEFUL = 1u;
// The solver grows hail, so its buffer holds every cell's mass and stones.
const uint WEATHER_FALL_SIMULATED_HAIL = 2u;
const uint WEATHER_FALL_PERIODIC_X = 4u;
const uint WEATHER_FALL_PERIODIC_Z = 8u;

// Physical meaning of the packed field, the authored rates and the solver grid. Mirrors
// `PrecipitationModel` in render/src/weather/PrecipitationGpu.hpp.
struct WeatherFallModel {
	// Cell size, vapour, temperature and pressure scales.
	vec4 Scales;
	// Wind scales, then the base pressure in hectopascals.
	vec4 Wind;
	// Base Celsius, lapse per kilometre, sounding levels, ground height.
	vec4 Air;
	// Altitude and Celsius of two sounding levels in each row.
	vec4 Levels[2];
	// Base height and thickness of the layer, authored rate in mm/h, rain evaporation.
	vec4 Layer;
	// Hail intensity, rain fall speed.
	vec4 Hail;
	// Solver cells along each axis, then `WEATHER_FALL` flags.
	uvec4 Grid;
	// Canonical coordinate of the first solver cell.
	ivec4 Origin;
};

struct WeatherFall {
	// Liquid, snow and hail in mm/h.
	vec3 Rates;
	float HailDiameterMetres;
	vec3 WindMetresPerSecond;
};

struct WeatherAir {
	float Celsius;
	float Hectopascals;
	float Vapour;
	float Ice;
	vec3 Wind;
};

const uint WEATHER_FALL_SAMPLES = 16u;

float WeatherSoundingCelsius(WeatherFallModel model, float altitude) {
	uint count = uint(model.Air.z);
	uint upper = 0u;
	vec2 rows[4] = vec2[4](model.Levels[0].xy, model.Levels[0].zw, model.Levels[1].xy, model.Levels[1].zw);
	while (upper < count && rows[upper].x <= altitude) ++upper;
	if (upper == 0u) return rows[0].y;
	vec2 low = rows[upper - 1u];
	if (upper == count) return low.y;
	vec2 high = rows[upper];
	return mix(low.y, high.y, (altitude - low.x) / (high.x - low.x));
}

// Mixing ratio that saturates air, or 0 where water cannot saturate it; mirrors `SaturationMixingRatio`.
float WeatherSaturation(float celsius, float hectopascals) {
	if (celsius < -100.0 || celsius > 60.0) return 0.0;
	float kelvin = celsius + 273.15, pressure = hectopascals * 100.0;
	float vapour = 611.21 * exp(17.502 * (kelvin - 273.16) / (kelvin - 32.19));
	return vapour < pressure ? 0.622 * vapour / (pressure - vapour) : 0.0;
}

// Mass fraction and mass-mean diameter that reach the ground; mirrors `MeltHail`.
vec2 WeatherMeltHail(float growth, float warmDegreeMetres) {
	if (growth <= 0.0) return vec2(0.0);
	const float ratios[4] = float[4](0.48587, 0.79329, 1.10369, 1.61715);
	float mean = 0.005 + 0.045 * min(growth, 1.0);
	float melted = 3.74e-9 * max(warmDegreeMetres, 0.0);
	vec2 result = vec2(0.0);
	for (uint index = 0u; index < 4u; ++index) {
		float aloft = mean * ratios[index];
		float remaining = pow(aloft, 1.75) - melted;
		if (remaining <= 0.0) continue;
		float ground = melted > 0.0 ? pow(remaining, 1.0 / 1.75) : aloft;
		float share = ground / aloft;
		float mass = share * share * share * 0.25;
		result += vec2(mass, mass * ground);
	}
	return result.x > 0.0 ? vec2(result.x, result.y / result.x) : vec2(0.0);
}

// One packed cell in physical units; mirrors `ToPhysical`.
WeatherAir WeatherAirOf(uvec2 cell, WeatherFallModel model, float altitude) {
	ivec4 scalars = ivec4((uvec4(cell.x) >> uvec4(0u, 8u, 16u, 24u)) & 255u);
	ivec4 flow = ivec4((uvec4(cell.y) >> uvec4(0u, 8u, 16u, 24u)) & 255u);
	WeatherAir air;
	float mean = model.Air.z > 0.0 ? WeatherSoundingCelsius(model, altitude)
		: model.Air.x - altitude * model.Air.y / 1000.0;
	air.Celsius = mean + float(scalars.y - 127) * model.Scales.z / 127.0;
	air.Hectopascals =
		max(1.0, model.Wind.w - altitude * 0.12 + float(scalars.w - 127) * model.Scales.w / 127.0);
	air.Vapour = float(scalars.z) * model.Scales.y / 255.0;
	air.Ice = float(flow.w) / 255.0;
	air.Wind = vec3(flow.xyz - 127) * model.Wind.xyz / 127.0;
	return air;
}

WeatherAir WeatherProceduralAir(WeatherField field, WeatherFallModel model, ivec2 column, float altitude) {
	ivec3 cell = ivec3(column.x, int(floor(altitude / model.Scales.x)), column.y);
	return WeatherAirOf(WeatherEvaluate(field, cell), model, altitude);
}

WeatherFall WeatherProceduralFall(WeatherField field, WeatherFallModel model, ivec2 column, float height) {
	WeatherFall fall = WeatherFall(vec3(0.0), 0.0, vec3(0.0));
	fall.WindMetresPerSecond = WeatherProceduralAir(field, model, column, height).Wind;
	float base = model.Layer.x, thickness = model.Layer.y;
	if (height >= base + thickness || height < model.Air.w) return fall;
	float rate = model.Layer.z * float(WeatherPrecipitationCode(field, column)) / 255.0;
	if (!(rate > 0.0)) return fall;

	float sourceHeight = base + thickness * 0.75;
	WeatherAir source = WeatherProceduralAir(field, model, column, sourceHeight);
	float step = max(0.0, sourceHeight - height) / float(WEATHER_FALL_SAMPLES);
	float warm = 0.0, dry = 0.0, ice = source.Ice, lift = max(0.0, source.Wind.y);
	for (uint index = 0u; index < WEATHER_FALL_SAMPLES; ++index) {
		WeatherAir air = WeatherProceduralAir(field, model, column, height + step * (float(index) + 0.5));
		warm += max(0.0, air.Celsius) * step;
		ice = max(ice, air.Ice);
		lift = max(lift, air.Wind.y);
		if (model.Layer.w > 0.0 && air.Celsius > 0.0) {
			float saturation = WeatherSaturation(air.Celsius, air.Hectopascals);
			if (saturation > 0.0) dry += max(0.0, 1.0 - air.Vapour / saturation) * step;
		}
	}
	float frozen = max(source.Ice, clamp(-source.Celsius / 5.0, 0.0, 1.0));
	float melting = 1.0 - exp(-warm / 1000.0);
	float aloft = model.Hail.x * ice * clamp(lift / 8.0, 0.0, 1.0);
	vec2 melt = WeatherMeltHail(aloft, warm);
	float hailShare = min(aloft, frozen);
	float hail = rate * hailShare * melt.x;
	float snow = rate * (frozen - hailShare) * (1.0 - melting);
	float liquid = max(0.0, rate - hail - snow);
	if (model.Layer.w > 0.0 && liquid > 0.0)
		liquid *= exp(-model.Layer.w * dry / 1300.0 * pow(5.0 / liquid, 0.4));
	fall.Rates = vec3(liquid, snow, hail);
	fall.HailDiameterMetres = hail > 0.0 ? melt.y : 0.0;
	return fall;
}

#ifdef WEATHER_PHYSICAL_CELLS
// Degrees the authored air cools between two heights, for the column beyond the solver's box.
float WeatherCooling(WeatherFallModel model, float from, float to) {
	return model.Air.z > 0.0 ? WeatherSoundingCelsius(model, from) - WeatherSoundingCelsius(model, to)
		: model.Air.y * (to - from) / 1000.0;
}

WeatherFall WeatherStatefulFall(WeatherFallModel model, ivec2 column, float height) {
	WeatherFall fall = WeatherFall(vec3(0.0), 0.0, vec3(0.0));
	float size = model.Scales.x;
	ivec3 cells = ivec3(model.Grid.xyz);
	ivec3 local = ivec3(column.x, int(floor(height / size)), column.y) - model.Origin.xyz;
	bool inside = true;
	for (int axis = 0; axis < 3; axis += 2) {
		uint periodic = axis == 0 ? WEATHER_FALL_PERIODIC_X : WEATHER_FALL_PERIODIC_Z;
		if ((model.Grid.w & periodic) != 0u)
			local[axis] = ((local[axis] % cells[axis]) + cells[axis]) % cells[axis];
		else if (local[axis] < 0 || local[axis] >= cells[axis])
			inside = false;
	}
	if (!inside) return fall;
	bool insideHeight = local.y >= 0 && local.y < cells.y;
	int row = cells.x, plane = local.x + row * cells.y * local.z;
	int level = clamp(local.y, 0, cells.y - 1);
	// Air beside terrain is the first open cell above it.
	while (level + 1 < cells.y && (WEATHER_PHYSICAL_TERRAIN[plane + row * level] & 1u) != 0u) ++level;
	int index = plane + row * level;
	if ((WEATHER_PHYSICAL_TERRAIN[index] & 1u) != 0u) return fall;
	fall.WindMetresPerSecond = WEATHER_PHYSICAL_CELLS[index * 2 + 1].xyz;
	float top = float(model.Origin.y + cells.y) * size;
	if (height < model.Air.w || height >= top) return fall;

	bool surface = level == 0 || (WEATHER_PHYSICAL_TERRAIN[index - row] & 1u) != 0u;
	float lift = surface ? 0.0 : WEATHER_PHYSICAL_CELLS[(index - row) * 2 + 1].y;
	float rate = WEATHER_PHYSICAL_RAIN[index] * max(0.0, model.Hail.y - lift) * 3600.0;
	float celsius = WEATHER_PHYSICAL_CELLS[index * 2].z -
		(insideHeight ? 0.0 : WeatherCooling(model, (float(model.Origin.y + level) + 0.5) * size, height));
	float frozen = rate * clamp(-celsius / 20.0, 0.0, 1.0);

	float step = max(0.0, top - height) / float(WEATHER_FALL_SAMPLES);
	float warm = 0.0;
	for (uint index = 0u; index < WEATHER_FALL_SAMPLES; ++index) {
		float altitude = height + step * (float(index) + 0.5);
		int lattice = int(floor(altitude / size)) - model.Origin.y;
		int at = clamp(lattice, level, cells.y - 1);
		float air = WEATHER_PHYSICAL_CELLS[(plane + row * at) * 2].z;
		if (lattice < 0 || lattice >= cells.y)
			air -= WeatherCooling(model, (float(model.Origin.y + at) + 0.5) * size, altitude);
		warm += max(0.0, air) * step;
	}
	float melting = 1.0 - exp(-warm / 1000.0);

	float snow = frozen * (1.0 - melting);
	fall.Rates = vec3(rate - snow, snow, 0.0);
	if ((model.Grid.w & WEATHER_FALL_SIMULATED_HAIL) != 0u) {
		vec2 ice = WEATHER_PHYSICAL_HAIL[index];
		// Mirrors `HailMeanDiameter`: the sphere of 917 kg per cubic metre that a mean stone fills.
		float diameter = ice.x > 0.0 && ice.y > 0.0 ? min(0.1, pow(ice.x / (ice.y * 480.1401), 1.0 / 3.0)) : 0.0;
		fall.Rates.z = ice.x * max(0.0, WeatherHailSpeed(diameter) - lift) * 3600.0;
		fall.HailDiameterMetres = fall.Rates.z > 0.0 ? diameter : 0.0;
	}
	return fall;
}
#endif

// Precipitation and wind of the canonical column `column` at `height` metres.
WeatherFall WeatherFallAt(WeatherField field, WeatherFallModel model, ivec2 column, float height) {
#ifdef WEATHER_PHYSICAL_CELLS
	if ((model.Grid.w & WEATHER_FALL_STATEFUL) != 0u) return WeatherStatefulFall(model, column, height);
#endif
	return WeatherProceduralFall(field, model, column, height);
}

#endif
