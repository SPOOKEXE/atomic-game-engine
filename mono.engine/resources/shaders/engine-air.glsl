// The air round a body: what it leaves of the sun, how much of the light of the sky reaches a
// place, and what lies in it between two places.
//
// The model is that of Hillaire, "A Scalable and Production Ready Sky and Atmosphere Rendering
// Technique", 2020: gas, haze and ozone that thin out with height, one scattering followed along the
// ray and all later ones from a table over the height and the sun. His table of what a way through the
// air leaves is a formula here, so whoever has the rows can ask for it and needs no picture bound:
// every part of the air falls off as exp(-height / H), whose sum along a straight line round a ball is
// known. `AirModel.cpp` has the numbers and makes the tables; `engine.render.planetsky` holds the
// formulas here against plain sums.
//
// Include after `engine-place.glsl`. A pass that keeps the rows elsewhere defines AIR_TABLE(row) too. One
// that defines AIR_CLOUDED and includes `planet-cloud-air.glsl` later has the shadows of clouds in the air.
// Ask `SunThroughAir`, `SkyOverPlace` and `LightAround` from any lit surface. The first two are one in a flat world.
#ifndef ENGINE_AIR_GLSL
#define ENGINE_AIR_GLSL

#ifndef AIR_TABLE
#define AIR_TABLE(row) ((row) < 24 ? beams.Light[((row) >> 2) % 6][(row) & 3] : beams.Back[((row) >> 2) % 6][(row) & 3])
#endif

// One over the metres in which each part thins out to a third: gas, haze, and the two whose
// difference is ozone.
#define AIR_THIN AIR_HEAD(2)
// xyz what a metre of gas at the zero height scatters, w the height where the air ends, zero for none.
#define AIR_GAS AIR_HEAD(3)
// xyz the same of haze, w how much of it goes on ahead.
#define AIR_HAZE AIR_HEAD(4)
// xyz what a metre of haze takes away, w steps along a ray.
#define AIR_HAZE_TAKES AIR_HEAD(5)
// xyz what a metre of ozone takes away, w the sine of half the width of the sun.
#define AIR_OZONE AIR_HEAD(6)
// xyz the way to the sun, w how many metres under the zero height the ground that is drawn may lie.
#define AIR_SUN AIR_HEAD(7)
// rgb the light of the sun before the air, w in how many steps what is drawn adds the air before it
// by itself, zero where the sky's pass does that after it.
#define AIR_LIGHT AIR_HEAD(8)
// rgb what ground that nobody draws gives back of the sun, w one where a pass of the sky has a picture
// of what lies past the air.
#define AIR_GROUND AIR_HEAD(9)

const float AIR_PI = 3.14159265358979;
// Rows of `AIR_TABLE`: later light for three heights, and then the light of the sky on level ground,
// each for this many heights of the sun.
const int AIR_SUNS = 12, AIR_FLOORS = 3, AIR_SKY = 36;
// What `SkyOverPlace` is counted in, for one of sunlight.
#define AIR_NOON vec3(AIR_TABLE(0).w, AIR_TABLE(1).w, AIR_TABLE(2).w)

bool AirIsThere() {
	return AIR_GAS.w > 0.0;
}

// The sine of how far the horizon lies under level, `altitude` metres over a ball.
float HorizonDip(float radius, float altitude) {
	float high = max(altitude, 0.0);
	return sqrt(high * (2.0 * radius + high)) / (radius + high);
}

// How much longer the way out through a layer is than straight up, for the cosine `level` of the way
// with up, zero or more. exp(x * x) * erfc(x) after Ren and MacKenzie, 2007, to a third of a hundredth.
vec4 AirSlant(vec4 radii, float level) {
	vec4 far = sqrt(0.5 * radii) * level;
	return sqrt(0.5 * AIR_PI * radii) * 2.7889 / (1.7889 * 1.7724539 * far + sqrt(AIR_PI * far * far + 2.7889 * 2.7889));
}

// How much of each part lies on the way from `altitude` out of the air, in metres of it at the zero
// height. `level` is the cosine of the way with up. A way into the ground is taken to pass along it.
vec4 AirAlong(float radius, float altitude, float level) {
	vec4 thin = AIR_THIN;
	float high = max(altitude, 0.0);
	vec4 radii = (radius + high) * thin;
	vec4 one = exp(-high * thin) * AirSlant(radii, abs(level));
	if (level >= 0.0) return one / thin;
	float side = sqrt(max(1.0 - level * level, 0.0));
	float lowest = max(high - (radius + high) * (level * level / (1.0 + side)), 0.0);
	return max(2.0 * exp(-lowest * thin) * AirSlant(radii * side, 0.0) - one, vec4(0.0)) / thin;
}

vec3 AirTakes(vec4 parts) {
	return parts.x * AIR_GAS.xyz + parts.y * AIR_HAZE_TAKES.xyz + max(parts.z - parts.w, 0.0) * AIR_OZONE.xyz;
}

// What is left of the sun at a place: reddened by the air, and gone where the body stands before it.
// One in a flat world.
vec3 SunThroughAir(vec3 world) {
	if (!PlaceIsRound()) return vec3(1.0);
	float level = dot(PlaceUp(world), AIR_SUN.xyz), altitude = PlaceAltitude(world);
	float seen = smoothstep(-AIR_OZONE.w, AIR_OZONE.w, level + HorizonDip(PLACE_BODY.w, altitude));
	if (seen <= 0.0 || !AirIsThere()) return vec3(seen);
	return seen * exp(-AirTakes(AirAlong(PLACE_BODY.w, altitude, level)));
}

// Where the sun stands in the tables: their rows lie close together where it is near the horizon.
float AirSunRow(float over) {
	float at = over < 0.0 ? 0.25 - 0.25 * sqrt(min(-over / 0.35, 1.0)) : 0.25 + 0.75 * sqrt(min(over, 1.0));
	return at * float(AIR_SUNS - 1);
}

vec3 AirTableAt(int first, float row) {
	int whole = min(int(row), AIR_SUNS - 2);
	return mix(AIR_TABLE(first + whole).rgb, AIR_TABLE(first + whole + 1).rgb, row - float(whole));
}

// The light of the sky on level ground at a place, one for the sun overhead at the zero height. It
// fades with the air over the place. One in a flat world, none where there is no air.
vec3 SkyOverPlace(vec3 world) {
	if (!PlaceIsRound()) return vec3(1.0);
	if (!AirIsThere()) return vec3(0.0);
	float altitude = max(PlaceAltitude(world), 0.0);
	float over = dot(PlaceUp(world), AIR_SUN.xyz) + HorizonDip(PLACE_BODY.w, altitude);
	return AirTableAt(AIR_SKY, AirSunRow(over)) * exp(-altitude * AIR_THIN.x);
}

// What ground with plants on it gives back of the light that falls there.
const float GROUND_GIVES = 0.15;

// The light on a surface that comes from no lamp and not straight from the sun: every lit thing that has a normal
// takes it from here.
//
// Round a body a wall sees half the sky and half the ground, and what looks down sees the ground alone. In a flat
// world only what looks up gets any, and `Lighting.Ambient` stands for the rest.
//
// @param outdoor What level ground gets from the whole sky, `Lighting.OutdoorAmbient`.
// @param sun     The light of the sun there, through the air: `Direct * SunThroughAir(world)`.
vec3 LightAround(vec3 normal, vec3 world, vec3 outdoor, vec3 sun) {
	if (!PlaceIsRound()) return outdoor * max(normal.y, 0.0);
	vec3 up = PlaceUp(world), sky = outdoor * SkyOverPlace(world);
	vec3 ground = GROUND_GIVES * (sky + sun * max(dot(up, AIR_SUN.xyz), 0.0));
	return mix(ground, sky, 0.5 + 0.5 * dot(normal, up));
}

// Light that was scattered more than once, for one of sunlight.
vec3 AirEcho(float altitude, float over) {
	float row = AirSunRow(over), floor_ = sqrt(clamp(altitude / AIR_GAS.w, 0.0, 1.0)) * float(AIR_FLOORS - 1);
	int whole = min(int(floor_), AIR_FLOORS - 2);
	return mix(AirTableAt(whole * AIR_SUNS, row), AirTableAt((whole + 1) * AIR_SUNS, row), floor_ - float(whole));
}

struct AirBetween {
	// What it adds.
	vec3 Light;
	// What it leaves of what lies behind it.
	vec3 Through;
	// Whether the ray runs into the zero height, and after how many metres.
	bool Lands;
	float Ground;
};

#ifdef AIR_CLOUDED
// What the clouds leave of the sun in the air of a ray along `way` from the eye, between two places
// `along` it at two `heights`.
float AirClouded(vec3 way, vec2 along, vec2 heights);
#endif

// A ray that nothing drawn ends. Only that one can land: ground that is drawn may lie lower than the
// zero height.
const float AIR_ENDLESS = 1e30;

// What a ray of `far` metres along `way` meets, begun at `altitude` over the body where up is `up`.
AirBetween AirMarch(vec3 up, float altitude, vec3 way, float far, int steps) {
	AirBetween air = AirBetween(vec3(0.0), vec3(1.0), false, far);
	float radius = PLACE_BODY.w, top = AIR_GAS.w;
	if (radius <= 0.0) return air;
	altitude = max(altitude, 1.0);
	float out_ = radius + altitude, level = dot(up, way), ahead = out_ * level;
	if (far >= AIR_ENDLESS) {
		// Under the horizon of ground that lies low there is thick air, not a second ground.
		float ground = BallAlong(up, radius - AIR_SUN.w, altitude + AIR_SUN.w, way);
		air.Lands = ground >= 0.0;
		if (air.Lands) air.Ground = far = ground;
	}
	// Metres squared the start lies outside the body, and the ray goes by the middle.
	vec3 side = cross(up, way);
	float over = altitude * (2.0 * radius + altitude), aside = out_ * out_ * dot(side, side);
	if (top <= 0.0) return air;
	float edge = radius + top, span = edge * edge - aside;
	float begins = 0.0;
	if (altitude > top) {
		if (level >= 0.0 || span <= 0.0) return air;
		begins = -ahead - sqrt(span);
	}
	float ends = min(far, -ahead + sqrt(max(span, 0.0)));
	if (ends <= begins) return air;

	// Where the body shades the ray: between where it enters and leaves a tube as wide as the body.
	vec3 toSun = AIR_SUN.xyz;
	float sunLevel = dot(up, toSun), along = dot(way, toSun);
	float a = max(1.0 - along * along, 1e-7), b = ahead - out_ * sunLevel * along;
	float c = over - out_ * sunLevel * out_ * sunLevel, inside = b * b - a * c;
	vec2 shade = vec2(0.0);
	if (inside > 0.0) {
		float q = b > 0.0 ? -b - sqrt(inside) : -b + sqrt(inside);
		shade = vec2(min(q / a, c / q), max(q / a, c / q));
		// Only behind the body.
		float beside = abs(along) > 1e-6 ? -out_ * sunLevel / along : (sunLevel < 0.0 ? 1e30 : -1e30);
		if (along > 0.0) shade.y = min(shade.y, beside);
		else if (abs(along) > 1e-6) shade.x = max(shade.x, beside);
		else if (sunLevel >= 0.0) shade = vec2(0.0);
	}

	float gasPhase = 3.0 / (16.0 * AIR_PI) * (1.0 + along * along);
	float g = AIR_HAZE.w, g2 = g * g;
	float hazePhase = 3.0 / (8.0 * AIR_PI) * (1.0 - g2) * (1.0 + along * along) /
		((2.0 + g2) * pow(max(1.0 + g2 - 2.0 * g * along, 1e-4), 1.5));
	// Near the ground the first metres count most, and from outside all alike.
	float bend = mix(2.0, 1.0, clamp(altitude / top, 0.0, 1.0));
	float last = begins, into = 2.0 * ahead * begins + begins * begins;
	float lastHeight = altitude + into / (sqrt(max(out_ * out_ + into, 0.0)) + out_);
	for (int step_ = 0; step_ < steps; ++step_) {
		float next = begins + (ends - begins) * pow(float(step_ + 1) / float(steps), bend);
		float wide = next - last, at = 0.5 * (last + next);
		vec2 more = 2.0 * ahead * vec2(at, next) + vec2(at * at, next * next);
		vec2 heights = altitude + more / (sqrt(max(out_ * out_ + more, vec2(0.0))) + out_);
		float height = heights.x, high = max(height, 0.0);
		// What lies in the middle, and how much more the step has for thinning out along it: sinh(x) / x.
		vec4 thins = (heights.y - lastHeight) * 0.5 * AIR_THIN;
		thins *= thins;
		vec4 dense = exp(-high * AIR_THIN) *
			(1.0 + thins / 6.0 * (1.0 + thins / 20.0 * (1.0 + thins / 42.0 * (1.0 + thins / 72.0))));
		vec2 between = vec2(lastHeight, heights.y);
		lastHeight = heights.y;
		vec3 gas = dense.x * AIR_GAS.xyz, haze = dense.y * AIR_HAZE.xyz, takes = AirTakes(dense);
		float sun = (out_ * sunLevel + at * along) / (radius + height);
		float lit = 1.0 - clamp(min(next, shade.y) - max(last, shade.x), 0.0, wide) / wide;
#ifdef AIR_CLOUDED
		if (lit > 0.0) lit *= AirClouded(way, vec2(last, next), between);
#endif
		vec3 sent = (gas + haze) * AirEcho(high, sun + HorizonDip(radius, high));
		if (lit > 0.0) sent += lit * exp(-AirTakes(AirAlong(radius, high, sun))) * (gas * gasPhase + haze * hazePhase);
		vec3 leaves = exp(-takes * wide);
		air.Light += air.Through * sent * (1.0 - leaves) / max(takes, vec3(1e-12));
		air.Through *= leaves;
		last = next;
	}
	return air;
}

// The air from a place to one that is `along` further. Ground under the zero height lies in it as if it
// were lifted there: over a deep sea bed there is a sea and not five more kilometres of the thickest air,
// and yet land that lies low has its haze.
AirBetween AirTo(vec3 up, float altitude, vec3 along, float altitudeThere, vec3 upThere, int steps) {
	along += upThere * max(-altitudeThere, 0.0) - up * max(-altitude, 0.0);
	float far = max(length(along), 1e-4);
	return AirMarch(up, altitude, along / far, far, steps);
}

// `lit` at a place as the eye sees it through the air. The same where the sky's pass does that.
//
// @param hidden For `lit` of a clear thing, the share of what is behind that it hides: the rest has its air already.
vec3 ThroughAir(vec3 lit, vec3 world, vec3 hidden) {
	int steps = int(AIR_LIGHT.w);
	if (steps == 0) return lit;
	AirBetween air =
		AirTo(PLACE_BODY.xyz, PLACE_EYE.w, world - PLACE_EYE.xyz, PlaceAltitude(world), PlaceUp(world), steps);
	return lit * air.Through + air.Light * AIR_LIGHT.rgb * hidden;
}
vec3 ThroughAir(vec3 lit, vec3 world) {
	return ThroughAir(lit, world, vec3(1.0));
}

#endif
