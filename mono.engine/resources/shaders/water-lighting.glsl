// What a point of water looks like before anything behind it or beside it is known:
// its light, its mirror's strength, the sun's glitter and its foam. The main surface
// and the one in a mirror's or a portal's picture both take these from here.
//
// Before this, declare the uniform blocks `view`, `body`, `waves` and `wakes`, and the
// samplers `environmentImage`, `shadowImage`, `shoreNow` and `shoreLast`. With WATER_SUN_TINT
// declare `sunTintImage` too. With CROWN_ROWS_BINDING, as `crown-sky.glsl` wants it, trees shade
// its foam.

#ifndef WATER_LIGHTING_GLSL
#define WATER_LIGHTING_GLSL

// How fast the middle of a river runs. Worked out again from the speed at a side, which is straight from
// one vertex to the next, it has a bend at each column of them, and foam would be drawn into wings.
#ifdef WATER_ROUND_RIVER
#define WATER_MIDDLE_SPEED(speed, side) inCarries.z
#else
#define WATER_MIDDLE_SPEED(speed, side) (speed / (1.0 - 0.7 * side * side))
#endif

// Where a place lies in the pattern of ripples and foam.
#ifdef WATER_ROUND_RIVER
#define WATER_PATTERN(place) ((place) + vec3(rows.Rows.LakeX.w, 0.0, rows.Rows.LakeZ.w))
#else
#define WATER_PATTERN(place) (place)
#endif

#include "engine-noise.glsl"
#include "fog.glsl"
#include "rain-common.glsl"
#include "water-lace.glsl"
#include "water-far.glsl"
#include "directional-shadow.glsl"

#include "water-shape.glsl"
#ifdef WATER_SUN_TINT
#include "sun-tint.glsl"
#endif

// The share of the sky's light that reaches the water at this pixel. `main` sets it from
// `WaterSkyOver`, and without that it is all of it.
float waterSky = 1.0;
#ifdef CROWN_ROWS_BINDING
#include "crown-sky.glsl"

// Trees keep it off, and water that falls has rock behind it for half of its sky. That sends some back, and light
// that got between the drops goes round among them until it comes out at the front.
float WaterSkyOver(vec3 world, vec3 normal) {
	float rock = int(body.Row.Extent.w) == WATER_RIVER ? 1.25 - 0.25 * clamp(normal.y, 0.0, 1.0) : 1.0;
	return CrownSky(world) * rock;
}
#elif defined(WATER_ROUND)
// The rows of the trees are of a flat world.
float WaterSkyOver(vec3 world, vec3 normal) {
	return 1.0;
}
#endif

// Light bends by this much between air and water.
const float WATER_INDEX = 1.333;
// Half the angle of the wedge a body leaves behind it, whatever its speed: a
// wake's arms stand at the arcsine of a third.
const float WAKE_SLOPE = 0.3535534;
// Metres from the foot of a breaker to the end of the white on its back.
const float BREAKER_WIDE = 2.5;

// The slopes of waves too short for the pixel, squared and summed over X and Z: what
// `WaterWaves` leaves out of the normal, a highlight has to be spread by instead.
float WaterLostSlope(WaterShoreSurface over, int count, float fade, vec4 grain) {
	if (over.IsShore) return over.Lost;
#ifdef WATER_WAVES_LOST
	return WATER_WAVES_LOST;
#endif
	float lost = 0.0;
	for (int index = 0; index < count; index++) {
		vec4 shape = WATER_ROW(index).Shape;
		float seen = WaterWaveSeen(shape.xy, shape.z, grain);
		float slope = shape.z * shape.w * fade;
		lost += slope * slope * 0.5 * (1.0 - seen * seen);
	}
	return lost;
}

// The waves of an open sea that are too short for the pixel, where they show as streaks.
//
// @param lost What `WaterLostSlope` says there.
WaterFarSea WaterFarOver(vec3 world, float share, float lost) {
	WaterFarSea none = WaterFarSea(0.0, 0.0, 0.0);
	int count = int(body.Row.Flow.w);
	// With parallel rays there is no horizon.
	if (int(body.Row.Extent.w) != WATER_OCEAN || count == 0 || lost <= 1e-6 || view.Row.Images.w > 0.0) return none;
	// The share of a normal spread that is so many deviations up, as `WhiteCrestsFrom` has it.
	float up = body.Row.Grid.w / max(sqrt(lost) * WATER_ROW(0).Motion.x, 1e-4);
	float white = up < 5.0 ? exp(-0.5 * up * up) / (2.5066 * sqrt(up * up + 1.0)) : 0.0;
	WaterFarSea sea = WaterFar(world - view.Row.Eye.xyz, view.Row.Images.z,
		clamp(1.2566 / WATER_ROW(0).Shape.z, 2.0, 24.0), white * body.Row.Absorption.a, view.Row.Eye.w);
	sea.Lean *= sqrt(lost) * sea.Share * share;
#ifdef WATER_ROUND
	// From high up a cell holds more crests than one can stand for: all that is left is their mean.
	float crest = clamp(1.2566 / WATER_ROW(0).Shape.z, 2.0, 24.0);
	float single = smoothstep(0.15, 0.6, crest / (5.0 * distance(world, view.Row.Eye.xyz) * view.Row.Images.z));
	sea.White = mix(white * body.Row.Absorption.a, sea.White, single);
	sea.Lean *= single;
#endif
	return sea;
}

// `normal` leaning toward the eye by so much slope, but never so far away that it shows its back.
vec3 WaterLeant(vec3 normal, vec3 eye, float lean) {
	vec2 toward = eye.xz / max(length(eye.xz), 1e-4);
	vec3 leant = normalize(normal + vec3(toward.x, 0.0, toward.y) * lean);
	return normalize(leant + eye * max(0.03 - dot(leant, eye), 0.0));
}

vec3 SkyAlong(vec3 direction) {
	if (view.Row.Images.x < 0.5) return view.Row.Ambient.rgb * mix(1.0, 1.6, clamp(direction.y, 0.0, 1.0));
	direction = WATER_TO_WORLD(direction);
	// The sky pass's equirect lookup.
	vec2 uv = vec2(atan(direction.x, direction.z) / 6.2831853 + 0.5,
		asin(clamp(direction.y, -1.0, 1.0)) / -3.14159265 + 0.5);
	return textureLod(environmentImage, uv, 0.0).rgb;
}

vec3 WaterSunlight(vec3 world, vec3 toSun) {
	vec3 sunlight = view.Row.SunColour.rgb * DirectionalShadowVisibility(shadowImage, view.Row.LightViewProjection,
		view.Row.Shadow, world, vec3(0.0, 1.0, 0.0));
#ifdef WATER_SUN_TINT
	if (view.Row.Sun.w > 0.5)
		sunlight *= SunTint(sunTintImage, (view.Row.LightViewProjection * vec4(world, 1.0)).xyz, view.Row.Sun.w > 1.5);
#endif
	return sunlight;
}

// How much of the sun is hidden from a place that `WaterSunlight` gave this light. At night
// nothing is.
float WaterShade(vec3 sunlight) {
	const vec3 all = vec3(1.0);
	return clamp(1.0 - (dot(sunlight, all) + 1e-4) / (dot(view.Row.SunColour.rgb, all) + 1e-4), 0.0, 1.0);
}

// The sky a ray from the water meets. The sky's image holds the sun, and water in the shade of
// a cliff would mirror it through the rock in bright rings. There the ray meets the sky
// beside it.
vec3 SkyMirrored(vec3 direction, vec3 toSun, float shade) {
	// The sine of the width of the sun's disc at the usual `SunSize`, with its soft edge.
	const float DISC = 0.25;
	float towards = dot(direction, toSun);
	if (shade <= 0.0 || towards < 0.96) return SkyAlong(direction);
	vec3 off = direction - toSun * towards;
	vec3 beside = toSun * towards + off * max(DISC * shade / max(length(off), 1e-4), 1.0);
	return SkyAlong(normalize(vec3(beside.x, abs(beside.y), beside.z)));
}

// The sunlight on the way of a pixel through `thickness` metres of water, on average. What
// the eye sees in murky water is lit at every depth, so a shade on it has soft edges, and
// the softer the clearer the water is.
//
// @param eye From the water to the eye.
vec3 WaterSunlightWithin(vec3 world, vec3 eye, vec3 toSun, float thickness, vec2 pixel) {
	const int STEPS = 6;
	if (toSun.y <= 0.0) return vec3(0.0);
	const vec3 up = vec3(0.0, 1.0, 0.0);
	vec3 ray = refract(-normalize(vec3(eye.x, max(eye.y, 1e-3), eye.z)), up, 1.0 / WATER_INDEX);
	vec3 toLight = -refract(-toSun, up, 1.0 / WATER_INDEX);
	// How far aside the light went in that the eye sees a metre along its way.
	vec2 aside = ray.xz - toLight.xz * ray.y / toLight.y;
	float lost = max(body.Row.Colour.a + dot(body.Row.Absorption.rgb, vec3(1.0 / 3.0)), 1e-3);
	float hidden = min(1.0 - exp(-lost * thickness), 0.9999);
	// Each pixel asks at another place of its steps, so that they leave no edges.
	float jitter = fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
	vec3 sunlight = vec3(0.0);
	// Steps that each send back the same share.
	for (int index = 0; index < STEPS; index++) {
		float way = -log(1.0 - hidden * (float(index) + jitter) / float(STEPS)) / lost;
		sunlight += WaterSunlight(world + vec3(aside.x, 0.0, aside.y) * way, toSun);
	}
	return sunlight / float(STEPS);
}

// Light that has gone into the water and is on its way out again.
vec3 WaterWithin(vec3 sunlight, vec3 toSun) {
	return body.Row.Colour.rgb * (view.Row.Ambient.rgb * waterSky + sunlight * max(toSun.y, 0.0));
}

// The sun's share of the light on a bed that is not known better.
//
// @param facing The cosine between the bed and the sun.
vec3 WaterSunShare(vec3 sunlight, float facing) {
	vec3 direct = sunlight * max(facing, 0.0);
	return direct / max(direct + view.Row.Ambient.rgb, vec3(1e-4));
}

// What water leaves of the light of a bed: on its way to the eye, and before that down to the
// bed. The sun comes down one way, bent once. The rest comes from all over and from near by, and
// goes half the depth.
//
// @param thickness Metres from the surface to the bed as it is seen.
// @param below Metres of water straight over the bed.
// @param sun The sun's share of the light of the bed.
// @param net What waves gather of the sun there, 1 on average.
vec3 WaterPassed(float thickness, float below, vec3 toSun, vec3 sun, vec3 net) {
	vec3 absorbed = body.Row.Absorption.rgb;
	return exp(-absorbed * thickness) *
		   mix(exp(-0.5 * absorbed * below), exp(-WaterSlant(toSun.y) * absorbed * below) * net, sun);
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

// Metres that sight goes through level water of this depth. It is bent down on its way in, so
// however flat the eye looks it meets the bed within one and a half depths. `lit` is the
// cosine between the eye and the surface.
float WaterSightLength(float depth, float lit) {
	return depth / sqrt(1.0 - (1.0 - lit * lit) / (WATER_INDEX * WATER_INDEX));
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

// The same along a channel, drawn out by the current. `channel` as `WaterChannel` has it.
float CarriedDown(vec3 channel, float speed) {
	float total = 0.0;
	for (int layer = 0; layer < 2; layer++) {
		float age = fract(view.Row.Eye.w * 0.375 + 0.5 * float(layer));
		vec2 at = vec2(channel.y * 4.5, (channel.x - speed * (age - 0.5) * 2.6666667) * 0.5);
		uint salt = 210u + uint(layer) * 2u;
		float grain = StrandNoise(at, CHANNEL_TURN * 0.5, salt).x * 0.6 +
					  StrandNoise(at * vec2(2.7, 3.0), CHANNEL_TURN * 1.5, salt + 1u).y * 0.4;
		total += grain * (1.0 - abs(2.0 * age - 1.0));
	}
	return total;
}

// The foam a fall beats into the water at its foot, in x, and the light it sends back, in y.
// Where the fall lands all is white and boils. From there it floats off as a skin of bubbles
// that tears into a net, drawn out by the current, and in the end into a few strings.
//
// @param channel As `WaterChannel` has it.
// @param left How much of the foam is left, 1 at the foot.
// @param landing How near by the fall lands, 0 to 1.
// @param footprint Metres of the surface under one pixel.
vec2 BeatenFoam(vec3 channel, float speed, float left, float landing, float footprint) {
	// Slow water carries the skin as it is, and fast water pulls it long.
#ifdef WATER_ROUND_RIVER
	float pulled = mix(0.9, 0.2, smoothstep(0.6, 2.5, speed));
#else
	float pulled = mix(0.9, 0.6, smoothstep(0.6, 3.0, speed));
#endif
	float white = 0.0, light = 0.0, boils = 0.0, share = clamp(0.2 + 0.9 * left, 0.0, 1.0);
	for (int layer = 0; layer < 2; layer++) {
		float age = fract(view.Row.Eye.w * 0.375 + 0.5 * float(layer)), counts = 1.0 - abs(2.0 * age - 1.0);
		vec2 at = vec2(channel.y, channel.x - speed * (age - 0.5) * 2.6666667);
		if (landing < 1.0) {
			float here, net = WaterLace(at * vec2(1.0, pulled) + float(layer) * 23.0, share, footprint, here);
			white += net * counts;
			light += here * net * counts;
		}
		if (landing > 0.0) {
			// Heaps, flecks on them, and froth.
			uint salt = 230u + uint(layer) * 3u;
			boils += (StrandNoise(at * vec2(1.6, 1.25), CHANNEL_TURN * 1.25, salt).x * 0.4 +
						 StrandNoise(at * vec2(5.3, 4.0), CHANNEL_TURN * 4.0, salt + 1u).y * 0.35 +
						 mix(0.5, StrandNoise(at * vec2(17.0, 13.0), CHANNEL_TURN * 13.0, salt + 2u).z,
							 1.0 - smoothstep(0.03, 0.08, footprint)) * 0.25) * counts;
		}
	}
	light /= max(white, 1e-3);
	white *= smoothstep(0.0, 0.1, left);
	return vec2(mix(white, smoothstep(0.05, 0.4, boils + 0.2), landing),
		mix(light, 0.55 + 0.45 * smoothstep(0.3, 0.68, boils), landing));
}

// The white of rapids: streaks along the channel. All of it goes as fast as the middle of the stream,
// or the slow water at the banks would comb the streaks into wedges.
#ifdef WATER_ROUND_RIVER
float StreaksDown(vec3 channel, float speed) {
	float total = 0.0;
	for (int layer = 0; layer < 2; layer++) {
		float age = fract(view.Row.Eye.w * 0.375 + 0.5 * float(layer));
		vec2 at = vec2(channel.y * 3.4, (channel.x - speed * (age - 0.5) * 2.6666667) * 0.1875);
		uint salt = 270u + uint(layer) * 2u;
		float grain = StrandNoise(at, CHANNEL_TURN * 0.1875, salt).x * 0.55 +
					  StrandNoise(at * vec2(2.7, 4.0), CHANNEL_TURN * 0.75, salt + 1u).y * 0.45;
		total += grain * (1.0 - abs(2.0 * age - 1.0));
	}
	return total;
}
#endif

// White where `cover`, 0 to 1, says foam should be, broken up by `grain`.
float FoamOver(float cover, float grain) {
	return smoothstep(1.0 - cover, 1.35 - cover, grain + 0.18) * smoothstep(0.0, 0.12, cover);
}

#ifdef WATER_ROUND
// The share of its height at sea that a wave still has over a bed so many metres down, by the depth
// function of Kitaigorodskii: the longest feel the ground first. The waves of a ball are drawn as high
// everywhere, so what goes by how steep they are has to ask.
float WaterHeightLeft(float depth) {
	float deep = sqrt(WATER_ROW(0).Shape.z * max(depth, 0.0));
	return sqrt(deep < 1.0 ? 0.5 * deep * deep : 1.0 - 0.5 * pow(max(2.0 - deep, 0.0), 2.0));
}

// How white a crest of the open sea is, 0 to 1. It tears at its rim, lets the water through where it is
// thin, and goes on for a while down the back of the wave.
//
// @param steep How crowded the water is there, `Crowding`.
// @param from  Where that starts to be white.
float WaterWhitecap(vec2 place, vec2 flow, float steep, float from, bool falls, float footprint) {
	float cover = smoothstep((falls ? 0.78 : 0.94) * from, 1.75 * from, steep);
	if (cover <= 0.0) return 0.0;
	// A pixel that holds many tears shows their mean.
	float seen = 1.0 - smoothstep(0.35, 1.4, footprint);
	float torn = seen > 0.0 ? (0.45 * Carried(place, flow, 0.9) + 0.55 * Carried(place + 71.0, flow, 3.7) - 0.5) * 2.0 * seen : 0.0;
	return smoothstep(0.0, 0.8, cover * 1.5 - 0.1 + torn) * smoothstep(0.0, 0.3, cover) * 0.8;
}
#endif

// Foam round moving bodies and along the ways they came.
//
// @param footprint Metres of water a pixel holds.
float WakeCover(vec2 place, float footprint) {
	float cover = 0.0;
	int count = int(view.Row.Wind.z);
	for (int index = 0; index < count; index++) {
		vec4 motion = wakes.Row[index].Motion, body_ = wakes.Row[index].Place;
		float off = distance(place, body_.xz), radius = body_.w;
		if (off > motion.z) continue;
		cover = max(cover, motion.x * (1.0 - smoothstep(0.0, 0.25 + 0.35 * radius, abs(off - radius))));
		// The nearest place of its way, and the metres from there to the body.
		int marks = int(motion.y);
		vec4 from = wakes.Row[index].Marks[0];
		float beside = 1e9, behind = 0.0, foam = 0.0, along = 0.0;
		for (int mark = 1; mark < marks; mark++) {
			vec4 to = wakes.Row[index].Marks[mark];
			vec2 way = to.xz - from.xz;
			float metres = length(way);
			float share = clamp(dot(place - from.xz, way) / max(metres * metres, 1e-6), 0.0, 1.0);
			float away = distance(place, from.xz + way * share);
			if (away < beside) {
				beside = away;
				behind = along + share * metres;
				foam = mix(from.w, to.w, share);
			}
			along += metres;
			from = to;
		}
		if (foam <= 0.0) continue;
		foam *= smoothstep(0.0, 0.5 * radius, behind);
		// An arm that is thinner than a pixel is as white as it covers, or it would flicker.
		float arm = abs(beside - radius * 0.7 - behind * WAKE_SLOPE);
		float width = 0.12 + 0.05 * behind, drawn = max(width, 1.5 * footprint);
		cover = max(cover, foam * (1.0 - smoothstep(0.0, drawn, arm)) * (width / drawn) * 0.9);
		float middle = 1.0 - smoothstep(radius * 0.5, radius * 1.1, beside);
		cover = max(cover, foam * foam * middle * 0.7);
	}
	return cover;
}

// Water in the air, where a river goes over an edge.
struct WaterSheet {
	// How much of the surface here is that, 0 none to 1.
	float Share;
	// The same for water that bends over the lip of a fall.
	float Bent;
	// Metres of water from its front to its back.
	float Thickness;
	// Drawn out down the fall and falling with it, 0 to 1.
	float Strands;
	// How white it has become, 0 clear to 1.
	float White;
	// How much of the view behind it is covered.
	float Cover;
	// The light its strands take from the sun against that of a flat sheet, for they are round.
	float Round;
	// How white a thin sheet is stirred from the edge of its fall to where it has run off the ledge
	// it struck. Much water bends over an edge clear.
	float Stirred;
};
// Of water that does not fall.
const WaterSheet NO_SHEET = WaterSheet(0.0, 0.0, 0.0, 0.0, 0.0, 1.0, 1.0, 0.0);

// The pattern of a fall: four smooth random fields, 0 to 1, with a new value every metre across and
// `rate` of them a second, as near to that as comes out even when the clock wraps.
vec4 FallNoise(float across, float seconds, float rate, uint salt) {
	float turns = round(rate * 1024.0);
	return StrandNoise(vec2(across, seconds * turns / 1024.0), turns, salt);
}

// The strands of a fall, 0 to 1: bodies, strands in them, threads in those. Each is shorter than the way
// down, or it would not be seen to fall: it would light up and go out in its place, one after the other
// from side to side.
//
// @param left When this water left the lip.
// @return How dense it is there, and how far it stands out: threads whiten a strand and hardly raise it.
vec2 FallStrands(float beside, float left, float pace, float pixel) {
	float body_ = FallNoise(beside * 1.3, left, 2.0 * pace, 200u).x, strand = FallNoise(beside * 5.3, left, 3.4 * pace, 201u).y;
	float thread = mix(0.5, FallNoise(beside * 15.0, left, 10.0 * pace, 202u).z, 1.0 - smoothstep(0.025, 0.07, pixel));
	return vec2(body_ * 0.18 + strand * 0.36 + thread * 0.46, smoothstep(0.25, 0.75, body_ * 0.33 + strand * 0.52 + thread * 0.15));
}

// Metres from the strands that stand furthest out of a fall to its back, the steps in which sight goes
// through that, and metres between two places that say how a strand curves.
const float FALL_DEEP = 0.5;
const int FALL_STEPS = 6;
const float FALL_CURVE = 0.05;

// Strands as round bodies. Sight goes into the fall until it meets one, so near strands move before far
// ones and hide them.
//
// @param deep  Metres from the front to the back.
// @param slant Metres sight goes across and down for each it goes in.
// @param falling Metres a second the water falls there.
// @return How dense it is where sight ends, how much further it stands out beside that, in metres a metre,
//         and how far in it is, 0 at the front to 1.
vec3 FallMet(float beside, float left, float pace, float pixel, float deep, vec2 slant, float falling) {
	vec2 way = vec2(slant.x, -slant.y / max(falling, 0.5)) * deep, at = vec2(beside, left);
	vec2 met = FallStrands(at.x, at.y, pace, pixel);
	float under = met.y - 1.0;
	for (int step_ = 1; step_ <= FALL_STEPS && under < 0.0; step_++) {
		float inside = float(step_) / float(FALL_STEPS);
		vec2 next = vec2(beside, left) + way * inside;
		vec2 here = FallStrands(next.x, next.y, pace, pixel);
		float over = here.y - 1.0 + inside, share = over > 0.0 ? under / min(under - over, -1e-4) : 1.0;
		at = mix(at, next, share);
		met = mix(met, here, share);
		under = over;
	}
	float next = FallStrands(at.x + FALL_CURVE, at.y, pace, pixel).y;
	return vec3(met.x, (next - met.y) * deep / FALL_CURVE, 1.0 - met.y);
}

// @param channel The fall's place in its river, as `water-surface.vert` hands it over.
// @param depth Metres of water in the river there.
// @param bank 0 at the sides of the river, 1 well inside.
// @param height The height of the surface at rest there.
// @param pixel Metres a pixel is wide there.
// @param width Metres across the river, as `water-surface.vert` hands it over.
// @param luck What tells this fall from others, 0 to 1.
// @param eye Unit, to the eye.
WaterSheet SheetAt(vec3 normal, vec4 flow, vec4 channel, float depth, float bank, float height, float pixel, float width, float luck, vec3 eye) {
	WaterSheet sheet = NO_SHEET;
	if (int(body.Row.Extent.w) != WATER_RIVER) return sheet;
	// Falls that share a place in the pattern, its clock or the length of its streaks light up in the
	// same places at the same moment, which the eye finds at once.
	float beside = channel.y + luck * 211.0, now = view.Row.Eye.w + luck * 61.0, pace = mix(0.85, 1.2, fract(luck * 97.0));
	// Its strands reach the water one by one, in no line.
	float ragged = 0.5 * (FallNoise(beside * 6.0, now, 4.0, 204u).x - 0.5);
	sheet.Share = 1.0 - smoothstep(0.35, 0.75, normal.y + ragged * smoothstep(0.5, 1.5, channel.z));
	// Over the lip it bends down as clear as it came, before it is a sheet.
	sheet.Bent = channel.z > 0.0 ? 1.0 - smoothstep(0.75, 0.98, normal.y) : 0.0;
	float speed = length(flow.xyz), fallen = max(channel.z, 0.0);
	if (fallen > 0.0) {
		// By the middle of the stream, for at its sides every river is thin and slow.
		float side = min(abs(2.0 * channel.y / max(abs(width), 1e-3)), 0.98);
		float most = speed * depth / ((1.0 - side * side) * (1.0 - 0.7 * side * side));
		sheet.Stirred = smoothstep(0.1, 0.6, channel.w) * (1.0 - smoothstep(0.1, 0.24, most));
	}
	if (max(sheet.Share, sheet.Bent) <= 0.0) return sheet;
	float falling = sqrt(speed * speed + 19.62 * fallen);
	// What goes over the edge in a second, for each metre of it. An edge of rock is no weir:
	// where it is high little goes over and where it is low much, more so the shallower the river
	// is.
	float over = max(speed * depth, 1e-3);
	float edge = StrandNoise(vec2(beside * 0.9, 0.5), 4096.0, 205u).x * 0.62 + StrandNoise(vec2(beside * 2.9, 0.5), 4096.0, 206u).y * 0.38;
	float low = mix(smoothstep(0.32, 0.64, edge), 0.6, smoothstep(0.8, 2.5, over));
	over *= mix(0.06, 1.6, low);
	sheet.Thickness = over / max(falling, 0.1);
	// Every drop leaves the lip at one moment and falls for so many seconds, so the
	// pattern is drawn out as the water gains speed.
	float left = now - (falling - speed) / 9.81;
	// A sheet has broken up after 6 q^0.32 metres (Horeni 1956, measured up to a
	// quarter of a cubic metre a second for each metre, as Castillo and Carrillo cite it).
	// That is off a smooth weir. A lip of rock tears the thin sheet of a creek, by eye, in half
	// of that, and hardly troubles a deep one.
	float torn = fallen / (mix(3.0, 6.0, smoothstep(0.1, 0.35, over)) * pow(over, 0.32));
	float broken = smoothstep(0.2, 1.6, torn);
	// Whole water is flat, and so is a fall so far off that its strands are thinner than a pixel.
	float deep = min(FALL_DEEP, 0.3 * abs(width)) * sheet.Share * smoothstep(0.05, 0.6, torn) * (1.0 - smoothstep(0.03, 0.08, pixel));
	float strands;
	if (deep > 0.01) {
		vec3 down = flow.xyz / max(speed, 1e-3), right = normalize(cross(down, normal));
		float inward = max(abs(dot(eye, normal)), 0.25);
		// Sight that only grazes the fall sees many strands in one pixel.
		vec3 met = FallMet(beside, left, pace, pixel / inward, deep, -vec2(dot(eye, right), dot(eye, down)) / inward, falling);
		strands = met.x;
		// The side of it that is turned to the sun is light and the other dark, and so is it deep between others.
		vec3 toSun = -normalize(view.Row.Sun.xyz), outward = normal * (dot(eye, normal) < 0.0 ? -1.0 : 1.0);
		vec3 curved = normalize(outward - right * clamp(met.y, -2.0, 2.0));
		sheet.Round = clamp(1.0 + 0.9 * dot(curved - outward, toSun), 0.45, 1.3) * mix(1.1, 0.6, met.z * met.z);
	} else {
		strands = FallStrands(beside, left, pace, pixel).x;
	}
	// Near by the threads fall apart into drops.
	float drops = broken * (1.0 - smoothstep(0.02, 0.045, pixel));
	if (drops > 0.0)
		strands += (FallNoise(beside * 33.0, left, 28.0, 203u).w - 0.5) * 0.4 * drops;
	sheet.Strands = clamp(0.5 + (strands - 0.5) * 2.3, 0.0, 1.0);
	sheet.White = smoothstep(0.14, 0.52, torn + (strands - 0.5) * 0.5);
	// The water draws together into strands and is thin between them, but nowhere quite gone,
	// so no strand ends in the air. The thinner it is, the more shows through.
	float dense = mix(6.0, mix(0.16, 1.7, low), broken) * exp((strands - 0.5) * 16.0 * broken);
	// Spray hangs between them, so no strand ends in the air.
	dense = max(dense * sheet.Thickness / (sheet.Thickness + mix(0.002, 0.02, broken)), 0.42 * broken);
	// Its sides have the least water and fray first, each strand of them by itself.
	dense *= smoothstep(0.0, 0.75, bank + (strands - 0.5) * 1.6 * smoothstep(0.0, 0.4, fallen) - 0.05) * smoothstep(0.0, 0.3, bank);
	// Loose drops fly beside it, drawn out by as much as they fall while an eye looks. Far off they are too small to see.
	float loose = broken * smoothstep(0.6, 2.5, fallen) * (1.0 - smoothstep(0.35, 0.9, bank)) * smoothstep(0.0, 0.1, bank) * (1.0 - smoothstep(0.02, 0.04, pixel));
	if (loose > 0.0) dense = max(dense, 2.5 * loose * smoothstep(0.66, 0.76, FallNoise(beside * 17.0, left, 55.0, 210u).x));
	// Where it strikes, it is thrown up as a mound of froth that hides what is behind it: high where
	// much comes down, low at the sides, with lumps that heave and a torn crown.
	// A step that leans as it falls has not landed, or froth would stand on all of it and light up in its place.
	float above = 1.0 - smoothstep(0.45, 0.8, normal.y);
	for (int end = 0; end < 2; end++) {
		WaterJoin join = body.Row.Joins[end];
		if (join.Shape.z > 0.5 && height > join.Shape.y - 0.2) above = min(above, height - join.Shape.y);
	}
	float landed = (1.0 - smoothstep(0.7, 1.05, above)) * smoothstep(0.3, 1.0, fallen);
	float froth = 0.0, ends = 1.0;
	if (landed > 0.0) {
		float heaves = FallNoise(beside * 1.7, now, 1.5 * pace, 207u).x * 0.6 + FallNoise(beside * 4.9, now, 3.0 * pace, 208u).y * 0.4;
		float flecks = FallNoise(beside * 9.0, now - above * 7.0 / 6.0, 6.0, 209u).z - 0.5;
		float inside = smoothstep(0.0, 0.8, bank + (0.9 * (heaves - 0.5) + 0.4 * flecks) * smoothstep(0.0, 0.4, bank));
		float crown = (0.15 + 1.1 * smoothstep(0.25, 0.75, heaves)) * inside + 0.35 * flecks;
		// Right at the water there are no holes in it, less high up at its ends.
		float whole = max(1.0 - smoothstep(-0.2, 0.25, above - crown), 1.0 - smoothstep(0.15, 0.45, above / max(inside, 0.05)));
		ends = smoothstep(0.05, 0.35, inside);
		froth = landed * whole * ends;
		dense += 5.0 * froth;
	}
	float stirred = sheet.Stirred * (1.0 - smoothstep(1.5, 4.0, fallen));
	sheet.White = max(sheet.White, max(froth, stirred * smoothstep(0.2, 0.7, strands)));
	sheet.Strands = mix(sheet.Strands, 0.62 + 0.38 * sheet.Strands, froth);
	sheet.Round = mix(sheet.Round, 1.0, froth);
	// Over the lip it is still whole water, and at its foot there is nothing but froth.
	sheet.Cover = mix(1.0, 1.0 - exp(-dense), max(sheet.Share, sheet.Bent * landed));
	// It bends over the edge whole from bank to bank, and its sides fray on the way down.
	float frays = smoothstep(0.1, 0.9, fallen);
	sheet.Cover *= mix(1.0, smoothstep(0.0, mix(0.05, 0.4, frays), bank + (strands - 0.5) * 0.8 * frays), max(sheet.Share, sheet.Bent));
	// Nor does the last of the bend end straight, before it lies on the water.
	sheet.Cover *= mix(1.0, ends, landed * (1.0 - smoothstep(0.9, 0.995, normal.y)));
	return sheet;
}

// Whether the triangle at `world` of a surface that nowhere hangs over is seen from below. Its
// own slope says that where the sight only just grazes a far wave, and a blended normal does not.
bool WaterSeenBelow(vec3 world, vec3 eye) {
#ifdef WATER_ROUND
	// The ball itself is only ever seen from outside, and at its rim the step to the next pixel is long.
	if (waterBall > 0.0) return false;
#endif
	vec3 across = cross(dFdx(world), dFdy(world));
	return dot(across, eye) * across.y < 0.0;
}

// Whether the eye is in the water and sees its surface from inside. A river may also hang
// over an eye that stands in the air under its lip or behind its fall. That sees the other
// side of it, and `normal` is turned to the eye.
//
// @param depth Metres of water there.
// @param below What `WaterSeenBelow` says there.
bool WaterFromInside(inout vec3 normal, vec3 eye, vec3 world, float depth, WaterSheet sheet, bool below) {
	if (int(body.Row.Extent.w) != WATER_RIVER) return below;
	if (dot(normal, eye) >= 0.0) return false;
	float over = world.y - view.Row.Eye.y;
	if (sheet.Share <= 0.5 && over < 4.0 * depth + 1.0) return over > -0.02;
	normal = -normal;
	return false;
}

// Metres of water over the bed that still foam at the shore. Water washes up no
// further than its waves are high and its current can climb, so a still pond and
// the bank of a creek stay clear while a rock in a race does not.
float WashedMetres(vec2 flow) {
	return min(body.Row.Foam.a, body.Row.Wind.z + dot(flow, flow) / 19.62);
}

// How much of the white of a rapid lies at a place of it, 0 to 1. A steep stream is not white all
// along: it breaks over its riffles, more on one side than on the other, and runs dark through the
// pools between them.
float RiffleShare(vec2 channel) {
	float riffles = StrandNoise(vec2(channel.y * 0.35, channel.x * 0.125), CHANNEL_TURN * 0.125, 260u).x;
	float stones = StrandNoise(vec2(channel.y * 1.6, channel.x * 0.5), CHANNEL_TURN * 0.5, 261u).x;
	return mix(0.12, 1.0, smoothstep(0.46, 0.84, 0.6 * riffles + 0.4 * stones));
}

// How white the water is, in `a`, and the colour of that white: where the bed is close,
// where crests crowd, where it runs steep, and round what moves in it.
//
// @param share The wave share there.
// @param flow The current, and white water.
// @param channel The place in a river, as `water-surface.vert` hands it over.
// @param sheet The fall there.
// @param over The waves there.
// @param left The foam waves have left there, 0 to 1, and the place of its pattern.
// @param shoreDepth Metres straight down to the bed.
// @param width Metres across a river, as `water-surface.vert` hands it over.
vec4 WaterFoam(
	vec3 world, float share, vec4 flow, vec4 channel, WaterSheet sheet, vec3 waveNormal, WaterShoreSurface over,
	vec3 left, float footprint, float shoreDepth, float width, vec3 sunlight, vec3 toSun
) {
	float lap = 0.75 + 0.25 * sin(view.Row.Eye.w * 1.1780972 + world.x * 0.35 + world.z * 0.27);
	float washed = WashedMetres(flow.xz);
	float shore = washed > 0.0
					  ? (1.0 - smoothstep(0.0, washed * lap, shoreDepth)) * step(0.0, shoreDepth) * 0.6 *
							smoothstep(0.03, 0.15, washed)
					  : 0.0;
	// A shore the waves break on foams where they do, and not all along its edge.
	float broken = over.IsShore ? max(WaterBreakerFoam(over) * WaterSpillShare(world.xz, over.Ground), left.x) : 0.0;
	if (over.IsShore) shore = 0.0;
	if (broken > 0.0) {
		// Seen from low down a breaker is a strip as high as its front. One lower than a pixel or
		// two would be white in every other pixel, a dotted line: it is as white as it covers.
		vec3 toEye = view.Row.Eye.xyz - world;
		float away = length(toEye), up = abs(toEye.y) / max(away, 1e-3);
		float strip = 2.0 * over.Height * sqrt(1.0 - up * up) + BREAKER_WIDE * up;
		float pixel = WaterAway(away) * view.Row.Images.z;
		broken *= min(strip / max(1.5 * pixel, 1e-6), 1.0);
		// Its front stands up to the eye, which sees more of it than of flat water so far off. And
		// from side to side a pixel stays small, so torn foam shows as streaks for longer.
		footprint = sqrt(pixel * min(footprint, pixel / max(dot(waveNormal, toEye / max(away, 1e-3)), 0.08)));
	}
	// Over a shore the ground crowds the crests long before they break there.
	float crowded = body.Row.Grid.w * (over.IsShore ? 1.0 + smoothstep(-SHORE_FELT_DEPTH, -SHORE_FELT_DEPTH * 0.5, over.Ground) : 1.0);
	float crest = smoothstep(0.9 * crowded, 1.15 * crowded, over.Wave.Crowding) * share;
#ifdef WATER_ROUND
	float cap = share <= 0.0 ? 0.0 : WaterWhitecap(WATER_PATTERN(world).xz, flow.xz, over.Wave.Crowding * WaterHeightLeft(shoreDepth), crowded,
		over.Wave.Velocity.y < 0.0, footprint) * share * min(body.Row.Absorption.a, 1.0);
	crest = 0.0;
#endif
	float cover = max(max(shore * (1.0 - sheet.Share), crest), WakeCover(world.xz, footprint)) * body.Row.Absorption.a;
#ifdef WATER_ROUND_MOUTHS
	// What a steep river beat up floats on in one piece. The two layers of `BeatenFoam` would cost all of the sea.
	// Finer, for two nets that lie over each other have smaller holes. The pixel is as there.
	float thin = min(footprint, sqrt(footprint * WaterAway(distance(view.Row.Eye.xyz, world)) * view.Row.Images.z));
	float bright = 1.0, beats = channel.w > 0.0 ? WaterLace(channel.xy * 1.6, clamp(0.2 + 0.9 * channel.w, 0.0, 1.0), 1.6 * thin, bright) *
													  smoothstep(0.0, 0.1, channel.w) * min(body.Row.Absorption.a, 1.0)
												: 0.0;
#endif
	float foam = cover > 0.0 ? FoamOver(min(cover, 1.0), Carried(WATER_PATTERN(world).xz, flow.xz, 2.2)) : 0.0;
#ifdef WATER_ROUND
	foam = max(foam, cap);
#endif
#ifdef WATER_ROUND_MOUTHS
	float heaped = beats > foam ? mix(1.0, bright, smoothstep(0.0, 0.3, beats)) : 1.0;
	foam = max(foam, beats);
#else
	float heaped = 1.0;
#endif
	vec3 facing = waveNormal;
	float open = 1.0;
	float riffle = int(body.Row.Extent.w) == WATER_RIVER && max(flow.w, channel.w) > 0.0 ? RiffleShare(channel.xy) : 1.0;
#ifndef WATER_ROUND_MOUTHS
	if (channel.w > 0.0 && sheet.Share < 1.0) {
		// The white of a rapid below a fall is its own.
		// It boils a few metres far, here further and there less.
		float tears = LookNoise(vec3(channel.xy * 0.8, view.Row.Eye.w * 0.25 + 4.0)) - 0.5;
		float landing = channel.z > 0.0 ? smoothstep(0.45, 0.9, channel.w + 0.5 * tears) * (1.0 - smoothstep(0.4, 0.9, flow.w)) : 0.0;
		// What a fall has left floats on over calm water in one string, whatever is under it.
		float whole = max(landing, 1.0 - smoothstep(0.1, 0.5, flow.w));
		// Toward its sides it tears sooner, and in no line: over metres of a wide stream, and
		// nothing is left right at the edge, which would cut it straight.
		float inner = width != 0.0 ? clamp((0.5 * abs(width) - abs(channel.y)) / clamp(0.4 * abs(width), 0.1, 2.0), 0.0, 1.0) : share;
		float sides = smoothstep(0.1, 0.75, inner + (1.5 * (LookNoise(vec3(channel.xy * 1.1, view.Row.Eye.w * 0.2)) - 0.5) +
			0.8 * (LookNoise(vec3(channel.xy * 3.7, view.Row.Eye.w * 0.3 + 9.0)) - 0.5)) * smoothstep(0.0, 0.4, inner));
		landing *= smoothstep(0.35, 0.9, sides);
		// From low down a pixel is long and narrow, and the holes still show from side to side.
		vec3 toEye = view.Row.Eye.xyz - world;
		float seen = min(footprint, sqrt(footprint * WaterAway(length(toEye)) * view.Row.Images.z));
		// The skin holds together and goes as the middle of the stream does, or the slow water at the
		// sides would comb it into lines.
		float side = width != 0.0 ? min(abs(channel.y * 2.0 / width), 1.0) : 0.0;
		// The fall beats at no even pace, so the skin runs out from it in broken arcs, thick and thin, the middle ahead.
		float arcs = smoothstep(0.35, 0.65, LookNoise(vec3((channel.x + 0.08 * channel.y * channel.y - view.Row.Eye.w * 0.9) * 1.3, channel.y * 0.45, 17.0)));
		float thick = mix(1.0, 0.6 + 0.65 * arcs, whole * (1.0 - landing) * smoothstep(0.1, 0.4, channel.w));
		vec2 beaten = BeatenFoam(vec3(channel.xy, 0.0), WATER_MIDDLE_SPEED(length(flow.xyz), side), channel.w * mix(riffle, 1.0, whole) * sides * thick, landing, seen);
#ifdef WATER_ROUND_RIVER
		// A swift stream tears the net of bubbles into threads.
		beaten.x *= mix(1.0, smoothstep(0.25, 0.55, StreaksDown(vec3(channel.xy, 0.0), inCarries.z)),
			smoothstep(0.8, 2.0, inCarries.z) * (1.0 - landing));
#endif
		beaten.x *= min(body.Row.Absorption.a, 1.0);
		if (beaten.x > foam) {
			foam = beaten.x;
			// The face of a fall has its own light and shade. Where next to nothing of the pattern is
			// left it has no shade to give to what else is white there.
			heaped = mix(mix(1.0, beaten.y, smoothstep(0.0, 0.3, beaten.x)), 1.0, max(sheet.Share, sheet.Bent));
		}
	}
#endif
	if (broken > 0.01) {
		foam = max(foam, WaterLace(left.yz, clamp(broken * body.Row.Absorption.a, 0.0, 1.0), footprint, heaped));
		// A front that tumbles is all lumps, and dark at its foot, under the lip.
		float tumbles = over.Broken * step(0.0, over.Phase.y);
		if (tumbles > 0.01 && footprint < 0.6) {
			vec3 lump = vec3(world.xz * 1.7, view.Row.Eye.w * 0.75 + world.y * 2.0);
			float here = LookNoise(lump) + 0.5 * LookNoise(lump * 2.3);
			vec2 beside = vec2(LookNoise(lump + vec3(0.25, 0.0, 0.0)) + 0.5 * LookNoise((lump + vec3(0.25, 0.0, 0.0)) * 2.3),
				LookNoise(lump + vec3(0.0, 0.25, 0.0)) + 0.5 * LookNoise((lump + vec3(0.0, 0.25, 0.0)) * 2.3));
			facing.xz -= (beside - here) * 2.2 * tumbles * (1.0 - smoothstep(0.2, 0.6, footprint));
			facing = normalize(facing);
		}
		open = 1.0 - 0.45 * tumbles * (1.0 - smoothstep(-0.9, 0.7, over.Phase.x));
	}
	// What light gets past trees and rock has bounced off them, and is not as blue as the sky.
	vec3 sky = view.Row.Ambient.rgb * waterSky;
	sky = mix(vec3(dot(sky, vec3(0.2126, 0.7152, 0.0722))), sky, waterSky);
	vec3 white = body.Row.Foam.rgb * heaped * (sky * open + sunlight * max(dot(facing, toSun), 0.0));
	if (flow.w > 0.0) {
		float breaks = flow.w * body.Row.Absorption.a * 0.72 * mix(riffle, 1.0, sheet.Share);
		// Streaks drawn out along the fall, thin enough between them to see
		// the water behind, and shaded so the sheet is not one flat white.
		vec3 along = normalize(flow.xyz + vec3(1e-5, 0.0, 0.0));
		vec2 level = normalize(vec2(-along.z, along.x) + vec2(1e-6, 0.0));
		vec2 streak = vec2(dot(world, along) * 0.35, dot(world.xz, level) * 3.0);
#ifdef WATER_ROUND_RIVER
		float grain = StreaksDown(vec3(channel.xy, 0.0), inCarries.z);
#else
		float grain = int(body.Row.Extent.w) == WATER_RIVER
						  ? CarriedDown(vec3(channel.xy, 0.0), length(flow.xyz))
						  : Carried(streak, vec2(length(flow.xyz) * 0.35, 0.0), 1.5);
#endif
		foam = max(foam, FoamOver(clamp(breaks, 0.0, 1.0), grain));
		// Nor is it clear on a ledge between two falls, which would cut them apart. It boils there.
		if (sheet.Stirred > 0.0) {
			vec3 boils = vec3(channel.y * 2.6, channel.x * 2.6 - view.Row.Eye.w * 1.5, view.Row.Eye.w * 0.5);
			float lumps = 0.6 * LookNoise(boils) + 0.4 * LookNoise(boils * 2.9);
			// Not to its very sides, or it would end there as a white board does.
			float sides = width != 0.0 ? smoothstep(0.0, 0.5, (0.5 * abs(width) - abs(channel.y)) / clamp(0.3 * abs(width), 0.1, 0.6) + 1.2 * (lumps - 0.6)) : 1.0;
			foam = max(foam, sheet.Stirred * sides * smoothstep(0.6, 1.0, channel.w) * smoothstep(0.1, 0.4, lumps) * min(body.Row.Absorption.a, 1.0));
			white *= mix(1.0, 0.6 + 0.55 * smoothstep(0.25, 0.7, lumps), sheet.Stirred * (1.0 - sheet.Share));
		}
		// It comes down as white in all places, and is a rapid with calm ones only from there on.
		float falls = max(sheet.Share, sheet.Bent);
		foam = mix(foam, sheet.White * min(body.Row.Absorption.a, 1.0) * mix(riffle, 1.0, falls), falls);
		grain = mix(grain, sheet.Strands, sheet.Share);
		// The strands of a sheet stand out by their shade once all of it is white.
		float lit = mix(smoothstep(0.15, 0.7, grain) * 0.45 + 0.55, smoothstep(0.25, 0.9, grain) * 0.68 + 0.32, sheet.Share);
		white *= mix(1.0, lit, flow.w);
		white *= mix(1.0, sheet.Round, sheet.Share);
	}
	return vec4(white, clamp(foam, 0.0, 1.0) * 0.92);
}

// How much of the view's fog lies in front of it.
float WaterHaze(float distance_) {
	return FogShare(view.Row.Fog.xy, distance_);
}

#endif
