// The one place small-scale water normals come from.
//
// `WaterMicroNormal` is called once per water pixel by `water-surface.frag` and
// `water-picture.frag`, after the waves and before any light is worked out.
// Physics never sees what it adds. Anything finer than a wave (wind ripples, rain
// rings, a texture) goes here and nowhere else.
//
// How steep the wind makes ripples of each length is the short-wave part of the
// spectrum of Elfouhaily, Chapron, Katsaros and Vandemark, "A unified directional
// spectrum for long and short wind-driven waves", J. Geophys. Res. 102 (1997),
// equations 40, 41 and 44, as https://oceanopticsbook.info/view/surfaces/level-2/
// wave-variance-spectra-examples restates them. It has next to none under 2 m/s, so
// still water is a mirror and a gust draws a dark patch on it.
//
// Every ripple keeps its length, heading and rate for good, and wind changes only
// how tall each is. A heading or a rate that followed the wind would throw the
// whole pattern across the lake each time the wind turned.

#ifndef WATER_MICRO_NORMAL_GLSL
#define WATER_MICRO_NORMAL_GLSL

#include "rain-common.glsl"

// Lengths from 0.9 m, each 0.6 of the last, to 4 cm. The waves have the longer ones.
const int RIPPLE_BANDS = 7;
const float RIPPLE_LONGEST = 0.9;
// Bands over those, to 7 m, for water where a shore has ended the waves of that length.
const int CHOP_BANDS = 4;
const float RIPPLE_STEP = 0.6;
// How far apart two lengths are, as a natural logarithm: what one stands for.
const float RIPPLE_BAND_WIDTH = 0.5108256;
// Headings a ripple may have. The two either side of the wind's are mixed.
const float RIPPLE_HEADINGS = 16.0;
// Turns that fit the clock's 1024 s are whole numbers of this many radians a second.
const float RIPPLE_CLOCK_TURN = 6.2831853 / 1024.0;
// Seconds a gust's patches are carried down the wind before others take their place.
// The clock holds a whole number of them.
const float RIPPLE_GUST_SECONDS = 32.0;

// The nearest rate that comes out even when the clock wraps.
float RippleRate(float rate) {
	return round(rate / RIPPLE_CLOCK_TURN) * RIPPLE_CLOCK_TURN;
}

// How rough the wind makes the shortest ripples: `alpha m`, equation 44, with the
// friction velocity over the slowest ripple's 0.23 m/s.
float RippleWindStress(float speed) {
	float ratio = log(max(speed, 1e-3) * 0.0379473 / 0.23);
	float stress = 0.01 * (1.0 + ratio * (ratio > 0.0 ? 3.0 : 1.0));
	// It starts all at once at 2.2 m/s, which would draw an edge round every lull. No
	// wind is that even, so the start is spread over the speeds near it.
	float some = clamp(speed * 0.5, 0.0, 1.0);
	return 0.5 * (stress + sqrt(stress * stress + 0.000016)) * some * some;
}

// The mean square slope of the ripples in one band, `stress` from the wind.
float RippleBandSlope(float waveNumber, float stress) {
	float short_ = waveNumber / 370.0;
	float speed = sqrt(9.81 / waveNumber * (1.0 + short_ * short_));
	return 0.5 * stress * 0.23 / speed * exp(-0.25 * (short_ - 1.0) * (short_ - 1.0)) * RIPPLE_BAND_WIDTH;
}

// Four smooth random fields over `place`, 0 to 1, a new value every metre.
vec4 RippleNoise(vec2 place, uint salt) {
	vec2 cell = floor(place), part = place - cell;
	part = part * part * (3.0 - 2.0 * part);
	return mix(mix(RainHash(cell, salt), RainHash(cell + vec2(1.0, 0.0), salt), part.x),
		mix(RainHash(cell + vec2(0.0, 1.0), salt), RainHash(cell + vec2(1.0, 1.0), salt), part.x), part.y);
}

// The two fixed headings either side of `turn` radians, and the second one's share.
// `grid` turns the headings themselves, so that bands do not share them.
vec3 RippleHeadings(float turn, float grid) {
	float place = (turn - grid) / 6.2831853 * RIPPLE_HEADINGS;
	float first = floor(place);
	return vec3(vec2(first, first + 1.0) * 6.2831853 / RIPPLE_HEADINGS + grid, smoothstep(0.0, 1.0, place - first));
}

// The wind over the water at `place`, in metres a second, with its gusts: patches
// tens of metres wide that the wind carries along, two sets taking turns.
float RippleWind(vec2 place, vec2 wind, float seconds, float footprint) {
	float speed = length(wind);
	// A patch too small for the pixel averages out.
	float seen = clamp(24.0 / max(footprint, 1e-4) * 0.5 - 1.0, 0.0, 1.0);
	if (speed < 1.0 || seen <= 0.0) return speed;
	float gust = 0.0;
	for (int layer = 0; layer < 2; layer++) {
		float turns = seconds / RIPPLE_GUST_SECONDS + 0.5 * float(layer);
		float age = fract(turns);
		vec2 at = place - wind * (age - 0.5) * RIPPLE_GUST_SECONDS;
		// Each set is new every time, until the clock comes round.
		uint salt = uint(int(floor(turns)) % int(1024.0 / RIPPLE_GUST_SECONDS)) * 2u + uint(layer);
		vec4 broad = RippleNoise(at / 31.0, salt);
		vec4 fine = RippleNoise(at / 11.0 + broad.zw * 2.0, salt + 64u);
		gust += (broad.x * 0.65 + fine.x * 0.35 - 0.5) * sqrt(1.0 - abs(2.0 * age - 1.0));
	}
	return speed * (1.0 + 1.6 * gust * seen);
}

// What running water stirs itself, wind or not, as `RippleWindStress` counts it.
float RippleStirred(float speed) {
	return 0.006 * clamp(speed * 0.6 - 0.1, 0.0, 1.0);
}

// How much of a ripple `metres` long a pixel of `footprint` metres can show: all of
// it at four pixels a ripple, none at two.
float RippleSeen(float metres, float footprint) {
	return clamp(metres / max(footprint, 1e-4) * 0.5 - 1.0, 0.0, 1.0);
}

// The whole number `cell` counted round again after `turns`, a whole number too. Not
// `mod`: a device may work out turns / turns as a little under one.
float TurnedCell(float cell, float turns) {
	int whole = int(cell), count = int(turns), left = whole - whole / count * count;
	return float(left < 0 ? left + count : left);
}

// Four smooth random fields over `place`, 0 to 1, a new value every metre, the same
// again after `turns` metres along Y.
vec4 StrandNoise(vec2 place, float turns, uint salt) {
	vec2 cell = floor(place), part = place - cell;
	part = part * part * (3.0 - 2.0 * part);
	float here = TurnedCell(cell.y, turns), next = TurnedCell(cell.y + 1.0, turns);
	return mix(mix(RainHash(vec2(cell.x, here), salt), RainHash(vec2(cell.x + 1.0, here), salt), part.x),
		mix(RainHash(vec2(cell.x, next), salt), RainHash(vec2(cell.x + 1.0, next), salt), part.x), part.y);
}

// Water in a channel, for its ripples: x metres along it, which start over at
// `CHANNEL_TURN`, y metres across from its middle, z metres deep. Zero is no channel.
//
// A wave that runs against a current as fast as the current carries it stands still, and
// those are what a shallow stream shows: Dolcetti and others, "Frequency-wavenumber
// spectrum of the free surface of shallow turbulent flows over a rough boundary",
// Phys. Fluids 28 (2016). How steep they are here is chosen by eye.
const float CHANNEL_TURN = 1024.0;
const int STANDING_BANDS = 7;
const float STANDING_LONGEST = 1.8;

// The speed of water against that of the longest waves on it. Past one it breaks.
float ChannelFroude(float speed, float depth) {
	return speed / sqrt(9.81 * max(depth, 0.05));
}

// The square of how fast a wave runs on still water `depth` metres deep.
float StandingSpeed(float waveNumber, float depth) {
	float short_ = waveNumber / 370.0;
	return 9.81 / waveNumber * (1.0 + short_ * short_) * tanh(waveNumber * max(depth, 0.02));
}

// The mean square slope of the standing waves in one band.
float StandingBandSlope(float waveNumber, float speed, float depth) {
	// The length whose waves just stand has the most. Shorter ones stand at an angle to
	// the current, and longer ones run away up it.
	float over = log(max(speed * speed, 1e-6) / StandingSpeed(waveNumber, depth));
	float share = 0.3 * (over > 0.0 ? exp(-0.8 * over) : exp(-4.0 * over * over));
	// A calm river keeps its mirror. They grow fast toward the speed at which it breaks.
	float strong = smoothstep(0.2, 1.0, ChannelFroude(speed, depth));
	return 0.03 * strong * strong * share;
}

// How strong ripples are in one thread of the current against the next, about 1.
float ChannelThreads(vec3 channel, float speed) {
	if (channel.z <= 0.0) return 1.0;
	float thread = StrandNoise(vec2(channel.y * 1.1, channel.x * 0.125), CHANNEL_TURN * 0.125, 220u).x;
	return mix(1.0, 0.4 + 1.2 * thread, smoothstep(0.1, 0.6, speed));
}

// Wind has little hold on water that is broken already.
float ChannelCalm(vec3 channel, float speed) {
	return channel.z > 0.0 ? 1.0 - 0.7 * smoothstep(0.3, 0.9, ChannelFroude(speed, channel.z)) : 1.0;
}

// Slopes along and across the channel. Each patch of a band has one wave, which leans to
// one bank or the other by as much as its length needs to stand in the current. A phase
// that ran on through the channel instead would tear wherever the current changes.
vec2 StandingRipples(vec3 channel, float speed, float seconds, float footprint) {
	vec2 slope = vec2(0.0);
	if (channel.z <= 0.0 || speed < 0.05) return slope;
	float metres = STANDING_LONGEST;
	for (int index = 0; index < STANDING_BANDS; index++) {
		float seen = RippleSeen(metres, footprint);
		if (seen <= 0.0) break;
		float waveNumber = 6.2831853 / metres;
		float amplitude = seen * sqrt(2.0 * StandingBandSlope(waveNumber, speed, channel.z));
		if (amplitude > 0.002) {
			float turns = round(CHANNEL_TURN / (2.0 * metres)), side = CHANNEL_TURN / turns;
			vec2 at = channel.xy / side, cell = floor(at), part = at - cell;
			vec2 near = part * part * (3.0 - 2.0 * part);
			vec4 weights = vec4((1.0 - near.x) * (1.0 - near.y), near.x * (1.0 - near.y),
				(1.0 - near.x) * near.y, near.x * near.y);
			weights /= sqrt(dot(weights, weights));
			float lean = acos(clamp(sqrt(StandingSpeed(waveNumber, channel.z)) / speed, 0.25, 1.0));
			// Eddies push the waves about, at one pace for the whole band.
			float pace = RippleRate(0.25 * sqrt(9.81 * waveNumber)) * seconds;
			for (int corner = 0; corner < 4; corner++) {
				vec2 step_ = vec2(corner & 1, corner >> 1);
				vec4 seed = RainHash(vec2(TurnedCell(cell.x + step_.x, turns), cell.y + step_.y), uint(index + 240));
				float turn = (seed.y < 0.5 ? -lean : lean) + (seed.w - 0.5) * 0.5;
				vec2 heading = vec2(cos(turn), sin(turn));
				float angle = dot(heading, part - step_) * side * waveNumber + seed.x * 6.2831853 +
							  0.8 * sin(pace + seed.w * 40.0);
				slope += heading * cos(angle) * weights[corner] * amplitude * (0.378 + 1.134 * seed.z);
			}
		}
		metres *= RIPPLE_STEP;
	}
	return slope;
}

// The slopes over X and Z of the bands from `first` to before `last`, 0 for the one of
// `RIPPLE_LONGEST` and longer ones below it.
//
// @param blown The stress of the wind there, `RippleWindStress`.
vec2 RippleTrains(vec2 place, vec2 flow, vec2 wind, float blown, float seconds, float footprint, int first, int last) {
	vec2 slope = vec2(0.0);
	float metres = RIPPLE_LONGEST * pow(RIPPLE_STEP, float(first)), current = length(flow);
	if (RippleSeen(metres, footprint) <= 0.0) return slope;
	float stirred = RippleStirred(current), stress = blown + stirred;
	if (stress <= 0.0) return slope;
	vec2 driven = wind * blown + flow * stirred * 4.0;
	float heading = atan(driven.y, driven.x + (driven == vec2(0.0) ? 1.0 : 0.0));
	// A current carries its ripples, in two layers that swap places.
	int layers = current > 0.02 ? 2 : 1;
	for (int index = first; index < last; index++) {
		float seen = RippleSeen(metres, footprint);
		// The rest are shorter still.
		if (seen <= 0.0) break;
		float waveNumber = 6.2831853 / metres;
		float short_ = waveNumber / 370.0;
		float rate = RippleRate(sqrt(9.81 * waveNumber * (1.0 + short_ * short_)));
		float amplitude = seen * sqrt(2.0 * RippleBandSlope(waveNumber, stress));
		// Two trains cross, one to each side of the wind and further out the shorter
		// they are. No two bands have the same pair, or a pattern would show.
		float uneven = fract(float(index) * 0.618034) - 0.5;
		float stray = 0.3 + 0.09 * float(index);
		float grid = float(index) * 0.0911;
		vec3 left = RippleHeadings(heading - stray + uneven * 0.5, grid);
		vec3 right = RippleHeadings(heading + stray + uneven * 0.5, grid);
		vec4 turns = vec4(left.xy, right.xy);
		vec4 along = cos(turns), across = sin(turns);
		vec2 turn = vec2(cos(float(index) * 2.4 + 0.5), sin(float(index) * 2.4 + 0.5));
		vec4 shares = sqrt(vec4(1.0 - left.z, left.z, 1.0 - right.z, right.z) * 0.5);
		for (int layer = 0; layer < layers; layer++) {
			vec2 at = place;
			float weight = 1.0;
			if (layers == 2) {
				float age = fract(seconds * 0.25 + 0.5 * float(layer));
				at -= flow * (age - 0.5) * 4.0;
				// The two are unlike, so their squares are what must sum to one.
				weight = sqrt(1.0 - abs(2.0 * age - 1.0));
			}
			// Crests bend and run in groups, over noise that stands still. Its cells are
			// little wider than a ripple is long, or crests would lie in rows as if
			// combed. Its grid is turned for each band, or all their bends would line up
			// with the world.
			vec2 turned = mat2(turn.x, turn.y, -turn.y, turn.x) * at;
			vec4 uneven_ = RippleNoise(turned * waveNumber * 0.12, uint(index + layer * 8 + 128));
			vec4 angle = (along * at.x + across * at.y) * waveNumber - rate * seconds +
						 uneven_ * 6.2831853;
			vec4 group = 0.4 + 1.13 * uneven_.wxyz;
			// One train leads here and the other there. As strong everywhere, the
			// two would draw bricks. 1.335 keeps the mean square slope at one.
			float lead = smoothstep(-0.5, 0.5, uneven_.y - uneven_.w) * 1.5707963;
			group *= 1.335 * vec2(cos(lead), sin(lead)).xxyy;
			vec4 rise = cos(angle) * shares * group;
			slope += vec2(dot(rise, along), dot(rise, across)) * amplitude * weight;
		}
		metres *= RIPPLE_STEP;
	}
	return slope;
}

// The slopes of the short waves that a shore ends before the long ones break on it: under
// a wind they are raised anew all the time, or a breaker would be smooth as glass.
//
// @param share How much of them the shore has taken, 0 to 1.
vec2 WaterChop(vec2 place, vec2 wind, float seconds, float footprint, float share) {
	if (share <= 0.0) return vec2(0.0);
	float blown = RippleWindStress(RippleWind(place, wind, seconds, footprint));
	return RippleTrains(place, vec2(0.0), wind, blown, seconds, footprint, -CHOP_BANDS, 0) * share;
}

// The slopes of ripples too small for the pixel, as a standard deviation. A caller
// spreads the light it mirrors by this much, so a gust still shows far off.
//
// @param blown The stress of the wind there, `RippleWindStress`.
float WaterMicroSpread(float blown, float current, vec3 channel, float footprint, float strength) {
	// Ripples shorter than the last band, which are never drawn one by one.
	float hidden = 1.1 * blown;
	float stress = blown + RippleStirred(current);
	float metres = RIPPLE_LONGEST;
	for (int index = 0; index < RIPPLE_BANDS; index++) {
		float seen = RippleSeen(metres, footprint);
		hidden += RippleBandSlope(6.2831853 / metres, stress) * (1.0 - seen * seen);
		metres *= RIPPLE_STEP;
	}
	metres = STANDING_LONGEST;
	for (int index = 0; index < STANDING_BANDS && channel.z > 0.0; index++) {
		float seen = RippleSeen(metres, footprint);
		hidden += StandingBandSlope(6.2831853 / metres, current, channel.z) * (1.0 - seen * seen);
		metres *= RIPPLE_STEP;
	}
	return strength * sqrt(hidden);
}

// The surface normal with ripples too small to be waves.
//
// place      World position of the pixel.
// normal     Unit normal of the waves there.
// flow       Metres a second the water carries its surface, over X and Z.
// channel    Where in its channel the water is, as `StandingRipples` takes it.
// wind       Metres a second at 10 m, over X and Z.
// rain       Rain landing here, over 10 mm/h.
// seconds    The water clock, wrapped at 1024.
// footprint  Metres one pixel covers. Ripples it cannot show are left out.
// strength   `WaterAppearance::Ripples`, 0 to 2.
// spread     What `WaterMicroSpread` says of the ripples left out.
vec3 WaterMicroNormal(
	vec3 place, vec3 normal, vec2 flow, vec3 channel, vec2 wind, float rain, float seconds, float footprint,
	float strength, out float spread
) {
	vec2 slope = vec2(0.0);
	float current = length(flow);
	float blown = RippleWindStress(RippleWind(place.xz, wind, seconds, footprint)) * ChannelCalm(channel, current);
	spread = WaterMicroSpread(blown, current, channel, footprint, strength);
	if (strength > 0.0) slope = RippleTrains(place.xz, flow, wind, blown, seconds, footprint, 0, RIPPLE_BANDS);
	if (channel.z > 0.0 && current > 0.0 && strength > 0.0) {
		vec2 along = flow / current, standing = StandingRipples(channel, current, seconds, footprint);
		slope += along * standing.x + vec2(-along.y, along.x) * standing.y;
		slope *= ChannelThreads(channel, current);
	}
	slope *= strength;
	// A ring on open water runs wider and steeper than one on a wet road, and is
	// still gone some metres off, where the caller roughens the surface instead.
	const float RING_SPREAD = 1.9, RING_SLOPE = 2.2;
	float rings = strength * clamp(0.03 * RING_SPREAD / max(footprint, 1e-4) - 1.0, 0.0, 1.0);
	if (rain > 0.0 && rings > 0.0) {
		// `RainRipples`, at rates that come out even when the clock wraps.
		vec2 at = place.xz / RING_SPREAD;
		vec4 weights = RainRippleWeights(min(rain, 1.0));
		vec4 times = seconds * vec4(1024.0, 870.0, 952.0, 1157.0) / 1024.0 + vec4(0.0, 0.2, 0.45, 0.7);
		vec2 ripples = weights.x * RainRippleLayer(at + vec2(0.25, 0.0), times.x, weights.x);
		ripples += weights.y * RainRippleLayer(at + vec2(-0.55, 0.3), times.y, weights.y);
		ripples += weights.z * RainRippleLayer(at + vec2(0.6, 0.85), times.z, weights.z);
		ripples += weights.w * RainRippleLayer(at + vec2(0.5, -0.75), times.w, weights.w);
		slope -= ripples * min(rings, 1.0) * RING_SLOPE;
	}
	return normalize(normal + vec3(-slope.x, 0.0, -slope.y));
}

#endif
