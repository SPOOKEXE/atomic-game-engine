// What a point of water looks like before anything behind it or beside it is known:
// its light, its mirror's strength, the sun's glitter and its foam. The main surface
// and the one in a mirror's or a portal's picture both take these from here.
//
// Before this, declare the uniform blocks `view`, `body`, `waves` and `wakes`, and the
// samplers `environmentImage` and `shadowImage`.

#ifndef WATER_LIGHTING_GLSL
#define WATER_LIGHTING_GLSL

#include "engine-noise.glsl"
#include "directional-shadow.glsl"

#define WATER_WAVE(index) WaterWave(waves.Row[index].Shape, waves.Row[index].Motion)
#include "engine-water.glsl"

// Light bends by this much between air and water.
const float WATER_INDEX = 1.333;
// Half the angle of the wedge a body leaves behind it, whatever its speed: a
// wake's arms stand at the arcsine of a third.
const float WAKE_SLOPE = 0.3535534;

// How much of the surface is there: nothing outside its shore, on dry cells and where
// another body draws it, and less where a river fades into the water it runs into.
float WaterShown(vec2 rest, vec3 water) {
	int kind = int(body.Row.Extent.w);
	if ((kind == WATER_RECTANGLE || kind == WATER_ELLIPSE) &&
		WaterEdge(body.Row, WaterToLocal(body.Row, rest)) < -0.01)
		return 0.0;
	if (kind == WATER_CELLS && (water.y < 1e-3 || water.x > 0.999)) return 0.0;
	return kind == WATER_RIVER ? 1.0 - WaterJoined(body.Row, vec3(rest.x, water.z, rest.y), water.x) : 1.0;
}

// How far off water `distance_` metres from the eye counts as. With parallel rays the
// eye stands far behind the camera, and only what the picture shows counts.
float WaterAway(float distance_) {
	return view.Row.Images.w > 0.0 ? view.Row.Images.w : distance_;
}

// Metres of water one pixel covers, `distance_` metres off along `eye`. Never the full
// length near the horizon, since the waves there turn their faces to the eye.
float WaterFootprint(float distance_, vec3 eye) {
	return WaterAway(distance_) * view.Row.Images.z / max(abs(eye.y), 0.08);
}

// The pixel's shape for `WaterWaves`: `footprint` metres away from the eye and less
// from side to side. Waves that run across the view show far beyond those that run
// along it, so they do not all end at one distance. Three pixels wide, since the
// glints on a wave are narrower than it and would flicker as the eye moves.
vec4 WaterGrain(float distance_, vec3 eye, float footprint) {
	vec2 away = eye.xz / max(length(eye.xz), 1e-4);
	return vec4(away, footprint, min(3.0 * WaterAway(distance_) * view.Row.Images.z, footprint));
}

// `WaterFootprint` for ripples and gusts, which lie as flat as the water at rest: the full
// length, or whole gusts would fall between two rows and flicker as the eye moves.
float WaterRippleFootprint(float distance_, vec3 eye) {
	return WaterAway(distance_) * view.Row.Images.z / max(abs(eye.y), 0.0005);
}

// The slopes of waves too short for the pixel, squared and summed over X and Z: what
// `WaterWaves` leaves out of the normal, a highlight has to be spread by instead.
float WaterLostSlope(int count, float fade, vec4 grain) {
	float lost = 0.0;
	for (int index = 0; index < count; index++) {
		vec4 shape = waves.Row[index].Shape;
		float seen = WaterWaveSeen(shape.xy, shape.z, grain);
		float slope = shape.z * shape.w * fade;
		lost += slope * slope * 0.5 * (1.0 - seen * seen);
	}
	return lost;
}

// The slope of the surface at rest and of the waves on it, together.
vec3 WaterWaveNormal(vec3 rest, vec3 wave) {
	return normalize(normalize(rest) / max(rest.y, 0.05) + vec3(wave.x, 0.0, wave.z) / max(wave.y, 0.05));
}

vec3 SkyAlong(vec3 direction) {
	if (view.Row.Images.x < 0.5) return view.Row.Ambient.rgb * mix(1.0, 1.6, clamp(direction.y, 0.0, 1.0));
	// The sky pass's equirect lookup.
	vec2 uv = vec2(atan(direction.x, direction.z) / 6.2831853 + 0.5,
		asin(clamp(direction.y, -1.0, 1.0)) / -3.14159265 + 0.5);
	return textureLod(environmentImage, uv, 0.0).rgb;
}

vec3 WaterSunlight(vec3 world, vec3 toSun) {
	return view.Row.SunColour.rgb * DirectionalShadowVisibility(shadowImage, view.Row.LightViewProjection,
		view.Row.Shadow, world, vec3(0.0, 1.0, 0.0), toSun);
}

// Light that has gone into the water and is on its way out again.
vec3 WaterWithin(vec3 sunlight, vec3 toSun) {
	return body.Row.Colour.rgb * (view.Row.Ambient.rgb + sunlight * max(toSun.y, 0.0));
}

// Rain stirs the surface with rings a pixel this far off cannot hold.
float WaterStirred(float footprint) {
	return min(view.Row.Images.y, 1.0) * min(body.Row.Look.z, 1.0) * smoothstep(0.02, 0.06, footprint);
}

// The share a surface mirrors whose slopes stray by `spread`: the mean over them, by
// Bruneton's fit for a rough sea. A smooth one would draw a bright line along every
// crest seen edge on.
float WaterFresnel(float lit, float spread) {
	return 0.02 + 0.98 * pow(1.0 - lit, 5.0 * exp(-2.69 * spread)) / (1.0 + 22.7 * pow(spread, 1.5));
}

// How rough the water is to the sun, `white` of it broken and `hidden` the squared
// slopes a pixel cannot show. What only distance adds levels off, since far off the
// hidden slopes are nearly all of it.
float WaterRoughness(float white, float footprint, float stirred, float hidden) {
	float blurred = 0.1 * (1.0 - exp(-0.2 * sqrt(footprint)));
	float own = clamp(body.Row.Look.y + blurred + white * 0.25 + 0.15 * stirred, 0.03, 0.6);
	return sqrt(sqrt(own * own * own * own + hidden));
}

// The share of the sun one pixel sends to the eye.
float SunGlitter(vec3 normal, vec3 eye, vec3 toSun, float lit, float roughness) {
	vec3 halfway = normalize(eye + toSun);
	float alpha = roughness * roughness;
	float squared = alpha * alpha;
	float facing = max(dot(normal, halfway), 0.0);
	float spreadOf = facing * facing * (squared - 1.0) + 1.0;
	float glint = squared / max(3.14159265 * spreadOf * spreadOf, 1e-6);
	float towards = 0.02 + 0.98 * pow(1.0 - max(dot(halfway, eye), 0.0), 5.0);
	// Never less than a fifth, without a corner there.
	float shown = sqrt(sqrt(lit * lit * lit * lit + 0.0016));
	return min(glint * towards * 0.25 / shown, 24.0) * step(0.0, toSun.y);
}

// Foam texture carried by `flow`: two copies half a turn apart, each fading out
// before it has been stretched too far.
float Carried(vec2 place, vec2 flow, float scale) {
	float total = 0.0;
	for (int layer = 0; layer < 2; layer++) {
		float age = fract(view.Row.Eye.w * 0.375 + 0.5 * float(layer));
		vec2 at = (place - flow * (age - 0.5) * 2.6666667) * scale;
		float grain = LookNoise(vec3(at, float(layer) * 17.0 + view.Row.Eye.w * 0.25)) * 0.6 +
					  LookNoise(vec3(at * 2.7, float(layer) * 31.0 - view.Row.Eye.w * 0.375)) * 0.4;
		total += grain * (1.0 - abs(2.0 * age - 1.0));
	}
	return total;
}

// White where `cover`, 0 to 1, says foam should be, broken up by `grain`.
float FoamOver(float cover, float grain) {
	return smoothstep(1.0 - cover, 1.35 - cover, grain + 0.18) * smoothstep(0.0, 0.12, cover);
}

// Foam round moving bodies and behind them.
float WakeCover(vec2 place) {
	float cover = 0.0;
	int count = int(view.Row.Wind.z);
	for (int index = 0; index < count; index++) {
		WaterWake wake = wakes.Row[index];
		vec2 offset = place - wake.Place.xz;
		float radius = wake.Place.w;
		float speed = length(wake.Motion.xy);
		float strength = clamp((speed - 0.4) * 0.35, 0.0, 1.0);
		float away = length(offset) - radius;
		// A splash opens as a ring on the tick it lands.
		strength = max(strength, clamp(wake.Motion.z * 0.15, 0.0, 1.0));
		cover = max(cover, strength * (1.0 - smoothstep(0.0, 0.25 + 0.35 * radius, abs(away))));
		if (speed > 0.4) {
			vec2 heading = wake.Motion.xy / speed;
			float behind = -dot(offset, heading);
			float beside = abs(dot(offset, vec2(-heading.y, heading.x)));
			float length_ = 1.5 + speed * 3.0;
			if (behind > 0.0 && behind < length_) {
				float fading = 1.0 - behind / length_;
				float arm = abs(beside - radius * 0.7 - behind * WAKE_SLOPE);
				float width = 0.12 + 0.05 * behind;
				cover = max(cover, strength * fading * (1.0 - smoothstep(0.0, width, arm)) * 0.9);
				float middle = 1.0 - smoothstep(radius * 0.5, radius * 1.1, beside);
				cover = max(cover, strength * fading * fading * middle * 0.7);
			}
		}
	}
	return cover;
}

// How white the water is, in `a`, and the colour of that white: where the bed is close,
// where crests crowd, where it runs steep, and round what moves in it.
//
// @param share The wave share there.
// @param flow The current, and white water.
// @param shoreDepth Metres straight down to the bed.
vec4 WaterFoam(
	vec3 world, float share, vec4 flow, vec3 waveNormal, float crowding, float shoreDepth, vec3 sunlight,
	vec3 toSun
) {
	float lap = 0.75 + 0.25 * sin(view.Row.Eye.w * 1.1780972 + world.x * 0.35 + world.z * 0.27);
	float shore = body.Row.Foam.a > 0.0
					  ? (1.0 - smoothstep(0.0, body.Row.Foam.a * lap, shoreDepth)) * step(0.0, shoreDepth) * 0.6
					  : 0.0;
	float crest = smoothstep(0.32, 0.7, crowding) * share;
	float cover = max(max(shore, crest), WakeCover(world.xz));
	float foam = FoamOver(clamp(cover * body.Row.Absorption.a, 0.0, 1.0), Carried(world.xz, flow.xz, 2.2));
	vec3 white = body.Row.Foam.rgb * (view.Row.Ambient.rgb + sunlight * max(dot(waveNormal, toSun), 0.0));
	if (flow.w > 0.0) {
		// Streaks drawn out along the fall, thin enough between them to see
		// the water behind, and shaded so the sheet is not one flat white.
		vec3 along = normalize(flow.xyz + vec3(1e-5, 0.0, 0.0));
		vec2 level = normalize(vec2(-along.z, along.x) + vec2(1e-6, 0.0));
		vec2 streak = vec2(dot(world, along) * 0.35, dot(world.xz, level) * 3.0);
		float grain = Carried(streak, vec2(length(flow.xyz) * 0.35, 0.0), 1.5);
		foam = max(foam, FoamOver(clamp(flow.w * body.Row.Absorption.a * 0.72, 0.0, 1.0), grain));
		white *= mix(1.0, smoothstep(0.15, 0.7, grain) * 0.45 + 0.55, flow.w);
	}
	return vec4(white, clamp(foam, 0.0, 1.0) * 0.92);
}

// How much of the view's fog lies in front of it.
float WaterHaze(float distance_) {
	return clamp((distance_ - view.Row.Fog.x) / max(view.Row.Fog.y - view.Row.Fog.x, 0.0001), 0.0, 1.0);
}

#endif
