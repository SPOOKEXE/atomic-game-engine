#ifndef WEATHER_COMMON_GLSL
#define WEATHER_COMMON_GLSL

struct WeatherField {
	uvec4 Grid;
	ivec4 Origin;
	uvec4 Identity;
	uvec4 Shape;
	uvec4 Moisture;
	ivec4 Dynamics;
	ivec4 Wind;
	uvec4 Time;
	uvec4 Phase;
	uvec4 Bricks;
	ivec4 Thermodynamics;
	// Sounding levels: cell, X and Z drift in Q16 cells per tick, then biased X/Y/Z wind and
	// vapour bytes. `Sounding` is the level count, the four saturation bytes, and the first
	// freezing cell with the span to all ice. A zero count has no sounding.
	ivec4 Levels[4];
	ivec4 Sounding;
	// Cell strength, spacing and lifetime shifts, then updraft, inflow, cold pool and gust bytes.
	uvec4 Storm;
	// Heading cosine and sine in Q8, Q8 offset and Q20 speed in cells.
	ivec4 Front;
	// Q8 length of 1/256 of the half width, signed drop, gust, and the cold pool depth in cells.
	ivec4 FrontBand;
};

uint WeatherCellIndex(uvec3 point, uvec3 dimensions) {
	return point.x + dimensions.x * (point.y + dimensions.y * point.z);
}

uint WeatherBrickIndex(uvec3 point, uvec3 dimensions) {
	return point.x + dimensions.x * (point.y + dimensions.y * point.z);
}

uint WeatherHash(uint value) {
	value ^= value >> 16u;
	value *= 0x7feb352du;
	value ^= value >> 15u;
	value *= 0x846ca68bu;
	return value ^ (value >> 16u);
}

uint WeatherSmooth(uint fraction) {
	return (fraction * fraction * (768u - 2u * fraction) + 32768u) >> 16u;
}

uint WeatherInterpolate(uint first, uint second, uint fraction) {
	return (first * (256u - fraction) + second * fraction + 128u) >> 8u;
}

// Lattice cell, eased fraction and wrap mask of a material position in Q8 cells.
uvec3 WeatherAxis(uint positionQ8, uint shift) {
	uint local = positionQ8 & ((256u << shift) - 1u);
	return uvec3(positionQ8 >> (shift + 8u), WeatherSmooth(local >> shift), 0x00ffffffu >> shift);
}

uint WeatherCorner(uint seed, uint purpose, uint epoch, uint x, uint y, uint z) {
	return WeatherHash(seed ^ purpose ^ WeatherHash(epoch) ^ (x * 0x9e3779b9u) ^ (y * 0x85ebca6bu) ^ (z * 0xc2b2ae35u)) >> 24u;
}

uint WeatherNoiseAt(uint seed, uint purpose, uint epoch, uvec3 x, uvec3 y, uvec3 z) {
	uint rows[4];
	for (uint index = 0u; index < 4u; ++index) {
		uint yCorner = (y.x + (index & 1u)) & y.z;
		uint zCorner = (z.x + (index >> 1u)) & z.z;
		rows[index] = WeatherInterpolate(WeatherCorner(seed, purpose, epoch, x.x, yCorner, zCorner),
			WeatherCorner(seed, purpose, epoch, (x.x + 1u) & x.z, yCorner, zCorner), x.y);
	}
	return WeatherInterpolate(WeatherInterpolate(rows[0], rows[1], y.y),
		WeatherInterpolate(rows[2], rows[3], y.y), z.y);
}

// Bits one noise purpose's evolution is slowed by; mirrors
// `detail::EvolutionShift` in weather/src/WeatherSample.hpp. Slow bodies,
// fast eroding detail: clouds drift and dissolve rather than fade in place.
uint WeatherEvolutionShift(uint purpose) {
	if (purpose == 0x46524f4eu) return 6u;
	if (purpose == 0x4d4f4953u || purpose == 0x424f4459u || purpose == 0x54454d50u) return 4u;
	if (purpose == 0x45524f53u) return 0u;
	return 3u;
}

// One purpose's fixed horizontal lattice rotation: cosine, sine and extra
// shift; mirrors `detail::PurposeRotation` in weather/src/WeatherSample.hpp.
uvec3 WeatherRotation(uint purpose) {
	return purpose == 0x45524f53u ? uvec3(12u, 5u, 4u) : uvec3(3u, 4u, 2u);
}

// How far one cell's material sits from where uniform wind would have put it; mirrors
// `detail::MaterialShift`.
struct WeatherMaterial {
	ivec2 DriftQ16;
	uint RiseQ8;
};

// One epoch's noise, leaned by the wind over that lattice's own `age` in ticks.
uint WeatherEpochNoise(uint seed, uint purpose, uint epoch, int age, uvec2 position, uvec3 y,
	ivec2 driftQ16, uvec3 rotation, uint horizontalShift) {
	uvec2 material = position - uvec2((driftQ16 * age) >> 8);
	uvec3 x = WeatherAxis(material.x * rotation.x + material.y * rotation.y, horizontalShift);
	uvec3 z = WeatherAxis(material.y * rotation.x - material.x * rotation.y, horizontalShift);
	return WeatherNoiseAt(seed, purpose, epoch, x, y, z);
}

uint WeatherNoise(WeatherField field, ivec3 coordinate, WeatherMaterial material, uint purpose, uint shift) {
	uvec3 rotation = WeatherRotation(purpose);
	uvec3 positionQ8 = uvec3(coordinate) * 256u - field.Time.xyz;
	uint horizontalShift = shift + rotation.z;
	uvec3 y = WeatherAxis(positionQ8.y - material.RiseQ8, shift);
	uint seed = field.Identity.x ^ WeatherHash(field.Identity.y);
	// The 64-bit phase tick, shifted right by the purpose's evolution rate.
	uint rate = WeatherEvolutionShift(purpose);
	uint low = rate == 0u ? field.Phase.x : (field.Phase.x >> rate) | (field.Phase.y << (32u - rate));
	uint high = field.Phase.y >> rate;
	uint epoch = (low >> 8u) | (high << 24u);
	uint phase = WeatherSmooth(low & 255u);
	int life = 256 << rate;
	int age = int(field.Phase.x & uint(life - 1));
#ifdef WEATHER_BRANCHLESS_NOISE
	return WeatherInterpolate(
		WeatherEpochNoise(seed, purpose, epoch, age, positionQ8.xz, y, material.DriftQ16, rotation, horizontalShift),
		WeatherEpochNoise(seed, purpose, epoch + 1u, age - life, positionQ8.xz, y, material.DriftQ16, rotation, horizontalShift),
		phase);
#else
	// Uniform endpoint weights make the other epoch contribute exactly zero.
	bool born = phase == 256u;
	uint first = WeatherEpochNoise(seed, purpose, epoch + uint(born), born ? age - life : age, positionQ8.xz, y,
		material.DriftQ16, rotation, horizontalShift);
	if (phase == 0u || born) return first;
	return WeatherInterpolate(first,
		WeatherEpochNoise(seed, purpose, epoch + 1u, age - life, positionQ8.xz, y, material.DriftQ16, rotation, horizontalShift),
		phase);
#endif
}

// Modular subtraction first avoids signed overflow for extreme canonical coordinates.
uint WeatherEnvelope(WeatherField field, int y) {
	uint offset = uint(y) - field.Shape.x;
	if (y < int(field.Shape.x) || offset >= field.Shape.y) return 0u;
	uint fraction = (offset * 2u + 1u) * 255u / (field.Shape.y * 2u);
	return min(fraction * 2u, (255u - fraction) * 2u);
}

// Cloud envelope of a storm tower: full through the column, closing only near its ends.
uint WeatherStormEnvelope(uint fraction) {
	return min(min(fraction * 8u, (255u - fraction) * 8u), 255u);
}

// Fraction of the way through the layer in codes, zero below it and 255 above it.
uint WeatherLayerFraction(WeatherField field, int y) {
	uint offset = uint(y) - field.Shape.x;
	if (y < int(field.Shape.x)) return 0u;
	if (offset >= field.Shape.y) return 255u;
	return (offset * 2u + 1u) * 255u / (field.Shape.y * 2u);
}

// The sounding at one altitude; mirrors `detail::SampleLevels`.
struct WeatherLevels {
	ivec2 DriftQ16;
	ivec3 Wind;
	int Vapour;
	int Saturation;
};

ivec4 WeatherLevelCodes(WeatherField field, uint index) {
	uint packed = uint(field.Levels[index].w);
	return ivec4(uvec4(packed, packed >> 8u, packed >> 16u, packed >> 24u) & 255u) - ivec4(127, 127, 127, 0);
}

int WeatherMixCode(int first, int second, int fractionQ8) {
	return first + (second - first) * fractionQ8 / 256;
}

WeatherLevels WeatherSampleLevels(WeatherField field, int y) {
	uint count = uint(field.Sounding.x);
	uint upper = 0u;
	while (upper < count && field.Levels[upper].x <= y) ++upper;
	uint first = upper == 0u ? 0u : upper - 1u;
	uint second = upper == count ? upper - 1u : upper;
	int low = field.Levels[first].x, high = field.Levels[second].x;
	int fraction = high > low ? (y - low) * 256 / (high - low) : 0;
	ivec4 firstCodes = WeatherLevelCodes(field, first);
	ivec4 secondCodes = WeatherLevelCodes(field, second);
	uint saturations = uint(field.Sounding.y);
	WeatherLevels levels;
	for (uint axis = 0u; axis < 2u; ++axis)
		levels.DriftQ16[axis] =
			WeatherMixCode(field.Levels[first][axis + 1u], field.Levels[second][axis + 1u], fraction);
	for (uint axis = 0u; axis < 3u; ++axis)
		levels.Wind[axis] = WeatherMixCode(firstCodes[axis], secondCodes[axis], fraction);
	levels.Vapour = WeatherMixCode(firstCodes.w, secondCodes.w, fraction);
	levels.Saturation = WeatherMixCode(int((saturations >> (8u * first)) & 255u),
		int((saturations >> (8u * second)) & 255u), fraction);
	return levels;
}

// What the storm cell over one coordinate adds to the noise field; mirrors `detail::StormSample`.
struct WeatherStormSample {
	uint Cloud;
	uint Rain;
	uint RiseQ8;
	int Temperature;
	int Pressure;
	ivec3 Wind;
};

uint WeatherAgeRamp(uint age, uint start, uint end) {
	return (clamp(age, start, end) - start) * 255u / (end - start);
}

uint WeatherRadialFalloff(uint squared, uint radius) {
	uint limit = radius * radius;
	return squared >= limit ? 0u : (limit - squared) * 255u / limit;
}

int WeatherScaleCode(int value, uint code) {
	return value * int(code) / 255;
}

// Storm cells on a drifting brick lattice; mirrors `detail::SampleStorm` step for step.
WeatherStormSample WeatherStorm(WeatherField field, ivec3 coordinate, ivec2 driftQ16) {
	WeatherStormSample storm = WeatherStormSample(0u, 0u, 0u, 0, 0, ivec3(0));
	uint strength = field.Storm.x;
	if (strength == 0u) return storm;
	uint shift = field.Storm.y;
	uint lattice = shift + 8u;
	uint localMask = (1u << lattice) - 1u;
	uint z = uint(coordinate.z) * 256u - field.Time.z;
	uint row = z >> lattice;
	uint x = uint(coordinate.x) * 256u - field.Time.x + ((row & 1u) << (lattice - 1u));
	uint column = x >> lattice;
	ivec2 local = ivec2((uvec2(x, z) & localMask) >> (shift - 4u));
	uint key = WeatherHash(field.Identity.x ^ WeatherHash(field.Identity.y) ^ 0x43454c4cu ^
		(column * 0x9e3779b9u) ^ (row * 0xc2b2ae35u));
	uint lifetime = field.Storm.z;
	uint phase = field.Phase.x + (WeatherHash(key ^ 0x50484153u) & ((1u << lifetime) - 1u));
	uint ticks = phase & ((1u << lifetime) - 1u);
	uint age = lifetime >= 16u ? ticks >> (lifetime - 16u) : ticks << (16u - lifetime);
	uint random = WeatherHash(key ^ WeatherHash(phase >> lifetime));
	if ((random & 255u) >= 96u + strength / 2u) return storm;
	uint intensity = strength * (160u + ((random >> 8u) & 95u)) / 255u;
	ivec2 centre = 2048 + ivec2((random >> 16u) & 255u, random >> 24u) * 2 - 256;

	int tiltTicks = 1 << (min(lifetime, 18u) - 4u);
	ivec2 tilt = clamp((driftQ16 * tiltTicks) >> (shift + 4u), ivec2(-512), ivec2(512));
	ivec2 d = local - centre - tilt;
	uint squared = uint(d.x * d.x + d.y * d.y);
	uint fraction = WeatherLayerFraction(field, coordinate.y);
	bool below = coordinate.y < int(field.Shape.x);
	uint ground = uint(clamp(coordinate.y, 0, 65535));
	uvec4 speeds = uvec4(field.Storm.w, field.Storm.w >> 8u, field.Storm.w >> 16u, field.Storm.w >> 24u) & 255u;

	uint updraftLife =
		min(WeatherAgeRamp(age, 0u, 16384u), 255u - WeatherAgeRamp(age, 28000u, 44000u)) * intensity / 255u;
	uint updraftHeight = below ? min(ground, 4u) * 16u
		: min(min(fraction * 4u + 64u, (255u - fraction) * 4u), 255u);
	uint updraft = updraftLife * WeatherRadialFalloff(squared, 512u) / 255u * updraftHeight / 255u;
	storm.RiseQ8 = updraft * field.Shape.y / 8u;

	uint flare = fraction > 115u ? fraction - 115u : 0u;
	uint anvil = 512u * flare * flare / 19600u;
	uint cloudLife =
		min(WeatherAgeRamp(age, 2000u, 20000u), 255u - WeatherAgeRamp(age, 48000u, 64000u)) * intensity / 255u;
	uint body = WeatherRadialFalloff(squared, 512u + anvil);
	storm.Cloud = below ? 0u : cloudLife * body / 255u;

	uint rainLife =
		min(WeatherAgeRamp(age, 14000u, 24000u), 255u - WeatherAgeRamp(age, 44000u, 58000u)) * intensity / 255u;
	storm.Rain = rainLife * min(WeatherRadialFalloff(squared, 640u) * 2u, 255u) / 255u;
	uint downdraft = fraction < 128u ? storm.Rain * (128u - fraction) / 256u : 0u;

	ivec2 offset = local - centre;
	int poolRadius = 256 + 1280 * int(WeatherAgeRamp(age, 16000u, 60000u)) / 255;
	uint poolDepth = uint(field.FrontBand.w);
	uint poolHeight = ground < poolDepth ? 255u - ground * 255u / poolDepth : 0u;
	uint poolLife =
		min(WeatherAgeRamp(age, 16000u, 26000u), 255u - WeatherAgeRamp(age, 50000u, 65000u)) * intensity / 255u;
	uint pool = speeds.z == 0u ? 0u
		: poolLife * min(WeatherRadialFalloff(uint(offset.x * offset.x + offset.y * offset.y), uint(poolRadius)) * 3u, 255u) /
			255u * poolHeight / 255u;
	uint edge = min(pool * (255u - pool) / 64u, 255u);
	if (!below && fraction < 64u) storm.Cloud = min(storm.Cloud + edge / 2u, 255u);

	storm.Temperature = int(updraft / 32u) - WeatherScaleCode(int(speeds.z), pool);
	storm.Pressure = int(pool / 32u) - int(updraft / 24u);
	int spread = (int(fraction) - 128) * int(speeds.y) / 128;
	uint flow = updraftLife * body / 255u;
	storm.Wind.x = WeatherScaleCode(int(speeds.w) * offset.x / poolRadius, pool) +
		WeatherScaleCode(spread * d.x / 1024, flow);
	storm.Wind.z = WeatherScaleCode(int(speeds.w) * offset.y / poolRadius, pool) +
		WeatherScaleCode(spread * d.y / 1024, flow);
	storm.Wind.y = int(speeds.x * (updraft + edge / 3u) / 255u) - int(speeds.x * downdraft / 255u);
	return storm;
}

// How far behind the moving front a coordinate is, and how near to it, in codes; mirrors
// `detail::SampleFront`.
uvec2 WeatherFront(WeatherField field, ivec3 coordinate, int noise) {
	int drop = field.FrontBand.y;
	if (drop == 0) return uvec2(0u);
	uint high, low;
	umulExtended(field.Phase.x, uint(field.Front.w), high, low);
	high += field.Phase.y * uint(field.Front.w);
	uint travel = (low >> 12u) | (high << 20u);
	uint along = uint(coordinate.x) * uint(field.Front.x) + uint(coordinate.z) * uint(field.Front.y);
	int distance = int(along - travel - uint(field.Front.z)) / field.FrontBand.x;
	int height = clamp(coordinate.y, 0, 65535) * 512 / field.FrontBand.x;
	int position = clamp(distance, -(1 << 30), 1 << 30) + (drop > 0 ? height : -height) + noise;
	return uvec2(clamp((256 - position) / 2, 0, 255), max(255 - abs(position), 0));
}

// Everything about one cell that does not come from noise; mirrors `detail::SampleBackground`.
struct WeatherBackground {
	WeatherLevels Levels;
	WeatherStormSample Storm;
	WeatherMaterial Material;
};

WeatherBackground WeatherSampleBackground(WeatherField field, ivec3 coordinate) {
	WeatherBackground background;
	background.Levels = WeatherLevels(ivec2(0), ivec3(0), 0, 0);
	if (field.Sounding.x != 0) background.Levels = WeatherSampleLevels(field, coordinate.y);
	background.Storm = WeatherStorm(field, coordinate, background.Levels.DriftQ16);
	background.Material = WeatherMaterial(background.Levels.DriftQ16, background.Storm.RiseQ8);
	return background;
}

// Share of the authored precipitation that falls in one column, 0 to 255; mirrors `PrecipitationCode`.
uint WeatherPrecipitationCode(WeatherField field, ivec2 cell) {
	uint strength = field.Storm.x;
	if (strength == 0u) return 255u;
	uint rain = WeatherSampleBackground(field, ivec3(cell.x, int(field.Shape.x), cell.y)).Storm.Rain;
	uint front = WeatherFront(field, ivec3(cell.x, 0, cell.y), 0).y;
	return min(255u - strength + rain + front * strength / 255u, 255u);
}

// Every operation agrees with Engine::weather's integer reference, including signed division.
uvec2 WeatherEvaluate(WeatherField field, ivec3 coordinate) {
	uint shift = min(field.Shape.z, 10u);
	bool sounding = field.Sounding.x != 0;
	WeatherBackground background = WeatherSampleBackground(field, coordinate);
	WeatherLevels levels = background.Levels;
	WeatherStormSample storm = background.Storm;
	WeatherMaterial material = background.Material;
	int front = int(WeatherNoise(field, coordinate, material, 0x46524f4eu, min(shift + 2u, 12u))) - 127;
	int moisture = int(WeatherNoise(field, coordinate, material, 0x4d4f4953u, shift)) - 127;
	uint body = WeatherNoise(field, coordinate, material, 0x424f4459u, shift);
	uint detail = WeatherNoise(field, coordinate, material, 0x45524f53u, shift > 2u ? shift - 2u : 0u);
	int temperature = int(WeatherNoise(field, coordinate, material, 0x54454d50u, shift)) - 127;
	uint envelope = WeatherEnvelope(field, coordinate.y);
	int frontAmount = front * field.Dynamics.z / 255;
	int meanVapour = sounding ? levels.Vapour : int(field.Moisture.x);
	uint vapour = uint(clamp(meanVapour + moisture / 4 + frontAmount / 4, 0, 255));
	uint shape = uint(clamp(int((body * 3u + detail) / 4u) + frontAmount / 3, 0, 255));
	uint threshold = 255u - min(field.Shape.w, 255u);
	uint covered = shape > threshold ? (shape - threshold) * 255u / max(field.Shape.w, 1u) : 0u;
	uint growth = 255u - uint(field.Dynamics.w) + uint(field.Dynamics.w) * body / 255u;
	int temperatureAnomaly = clamp((temperature - frontAmount / 2) * int(field.Moisture.y) / 127, -127, 127);
	int altitude = coordinate.y < int(field.Shape.x) ? 0 : int(min(uint(coordinate.y) - field.Shape.x, 65536u));
	int altitudeResponse = altitude * (field.Thermodynamics.y / 256) + altitude * (field.Thermodynamics.y % 256) / 256;
	int saturation = clamp((sounding ? levels.Saturation : field.Thermodynamics.x - altitudeResponse) + temperatureAnomaly * field.Thermodynamics.z / 256, 0, 255);
	uint excess = vapour > uint(saturation) ? vapour - uint(saturation) : 0u;
	int drop = field.FrontBand.y;
	uvec2 weatherFront = WeatherFront(field, coordinate, front / 2);
	uint fraction = WeatherLayerFraction(field, coordinate.y);
	uint frontCloud = fraction < 200u ? weatherFront.y * min(uint(abs(drop)) * 8u, 255u) / 255u : 0u;
	uint raised = min(storm.Cloud + frontCloud, 255u);
	uint eroded = uint(clamp(int((raised + shape) * 2u) - 320, 0, 255));
	uint lifted = eroded * min(raised * 4u, 255u) / 255u;
	if (lifted > 0u && envelope > 0u) {
		uint tower = WeatherStormEnvelope(fraction);
		if (tower > envelope) envelope += (tower - envelope) * lifted / 255u;
		covered += (255u - covered) * lifted / 255u;
		growth += (255u - growth) * lifted / 255u;
		excess = max(excess, field.Moisture.x * 3u / 4u * lifted / 255u);
		vapour = max(vapour, field.Moisture.x * lifted / 255u);
	}
	uint condensate = covered * envelope / 255u * growth / 255u * excess / 255u;
	uint temperatureCode = uint(clamp(temperatureAnomaly + storm.Temperature -
		WeatherScaleCode(drop, weatherFront.x), -127, 127) + 127);
	uint pressureCode = uint(clamp(front * int(field.Moisture.z) / 127 + storm.Pressure +
		WeatherScaleCode(drop, weatherFront.x) / 2, -127, 127) + 127);
	int frontGust = WeatherScaleCode(field.FrontBand.z, weatherFront.x);
	ivec3 frontWind = ivec3(frontGust * field.Front.x / 256,
		WeatherScaleCode(field.FrontBand.z, weatherFront.y), frontGust * field.Front.y / 256);
	uvec3 wind;
	for (uint axis = 0u; axis < 3u; ++axis) {
		int disturbance = int(WeatherNoise(field, coordinate, material, 0x57494e44u + axis, shift)) - 127;
		int shear = axis != 1u && !sounding ? int(envelope) * field.Dynamics.x / 255 : 0;
		int lift = axis == 1u ? int(condensate) * field.Dynamics.y / 255 : 0;
		wind[axis] = uint(clamp((sounding ? levels.Wind[axis] : field.Wind[axis]) +
			disturbance * int(field.Moisture.w) / 127 + shear + lift + storm.Wind[axis] + frontWind[axis],
			-127, 127) + 127);
	}
	int frozen = sounding ? clamp((coordinate.y - field.Sounding.z) * 255 / field.Sounding.w, 0, 255) : 0;
	uint ice = uint(max(field.Wind.w, frozen));
	return uvec2(condensate | (temperatureCode << 8u) | (vapour << 16u) | (pressureCode << 24u),
		wind.x | (wind.y << 8u) | (wind.z << 16u) | (ice << 24u));
}

uint WeatherDensityCode(WeatherField field, ivec3 coordinate) {
	// Interpolation halos and coarse corners may lie outside the finite layer.
	if (WeatherEnvelope(field, coordinate.y) == 0u) return 0u;
	return WeatherEvaluate(field, coordinate).x & 255u;
}

// The last place to sample a volume whose first `written` voxels are filled: the least
// step a sampler tells apart short of the last voxel's middle. At the middle itself the
// filter still takes the voxel beyond with a weight of zero, and zero times the NaN that
// unwritten memory can hold is NaN.
vec3 WeatherLastTexel(vec3 written) { return written - 0.5 - 1.0 / 256.0; }

// Cubic B-spline reconstruction of a baked density volume at `coarse` (in
// its voxels, centres at +0.5), from eight hardware-trilinear fetches. Trilinear
// alone leaves the cells' grid in every cloud edge, which shows as blocks up
// close; the B-spline is smooth across cells (Sigg and Hadwiger, GPU Gems 2).
// A bake fills the first `written` voxels of its texture. Taps stop there: the
// rest holds whatever an earlier bake left.
float WeatherSmoothDensity(sampler3D coarseDensity, vec3 coarse, vec3 written) {
	vec3 size = vec3(textureSize(coarseDensity, 0));
	vec3 last = WeatherLastTexel(written);
	vec3 position = coarse - 0.5;
	vec3 index = floor(position);
	vec3 f = position - index;
	vec3 inverse = 1.0 - f;
	vec3 w0 = inverse * inverse * inverse / 6.0;
	vec3 w1 = (4.0 - 6.0 * f * f + 3.0 * f * f * f) / 6.0;
	vec3 w2 = (1.0 + 3.0 * f + 3.0 * f * f - 3.0 * f * f * f) / 6.0;
	vec3 w3 = f * f * f / 6.0;
	vec3 g0 = w0 + w1;
	vec3 g1 = w2 + w3;
	vec3 h0 = min(index - 0.5 + w1 / g0, last) / size;
	vec3 h1 = min(index + 1.5 + w3 / g1, last) / size;
	float result = 0.0;
	for (int corner = 0; corner < 8; ++corner) {
		bvec3 high = bvec3(corner & 1, corner & 2, corner & 4);
		vec3 at = mix(h0, h1, vec3(high));
		vec3 weight = mix(g0, g1, vec3(high));
		result += weight.x * weight.y * weight.z * texture(coarseDensity, at).r;
	}
	return result;
}

#endif
