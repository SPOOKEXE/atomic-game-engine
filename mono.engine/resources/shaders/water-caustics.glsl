// The net of light that waves focus on what lies under water, from the tile
// `water-caustics.vert` draws.
//
// Before this, include water-waves.glsl and declare the uniform block `view` and the sampler
// `causticsImage`, which is that tile or the body's own picture.

#ifndef WATER_CAUSTICS_GLSL
#define WATER_CAUSTICS_GLSL

// Metres of the tile where the water is a metre deep.
const float CAUSTICS_METRES = 3.2;
// Metres of water that take two thirds of the net away: light is scattered on its way.
const float CAUSTICS_DEEP = 9.0;
// How far a metre of water spreads each thread, in metres. The sun is a disc and not a point,
// and ripples too small for the tile add to what that alone would do.
const float CAUSTICS_SOFT = 0.015;

// How strongly the lines gather light: near 1 they are thin and bright.
const float CAUSTICS_LINES = 0.92;
// The same of the broad band under a crest that comes in over a shore.
const float CAUSTICS_CREST = 0.45;

// Light that gathers under a crest and spreads under a trough, `height` of one wave from -1 to 1.
// One whole wave of it has a mean of 1.
float WaterGathered(float height, float strongly) {
	return sqrt(1.0 - strongly * strongly) / (1.0 - strongly * height);
}

// Lines of light under the crests of the body's own waves, which bend it together as a lens
// does. A wave counts by how much it bends the surface.
//
// A shore keeps none of the short waves, which draw the fine lines, so those are as at sea, and
// each crest that comes in over the shore adds a band of its own.
//
// @param width Metres a pixel covers there, and more where the light is spread.
float WaterCausticsLines(vec2 entered, float width) {
	vec2 bends = vec2(0.0);
	float usual = 0.0;
	for (int index = 0; index < int(body.Row.Flow.w); index++) {
		vec4 wave = WATER_ROW(index).Shape;
		float angle = wave.z * dot(wave.xy, entered) + WATER_ROW(index).Motion.z;
		float bend = wave.w * wave.z * wave.z;
		usual += bend * bend;
		// A line is far thinner than its wave is long.
		bends += bend * clamp(1.6 / (wave.z * max(width, 1e-4)) - 1.0, 0.0, 1.0) * vec2(cos(angle), sin(angle));
	}
	// Still water.
	if (usual <= 1e-12) return 1.0;
	// Where the sum of the waves stands between trough and crest, however high they are there.
	float high = length(bends), strongly = CAUSTICS_LINES * min(1.6 * high / sqrt(usual), 1.0);
	float light = WaterGathered(bends.x / max(high, 1e-9), strongly);
	if (WaterOverShore(WaterShoreOf(body.Row.Shore), entered))
		light *= WaterGathered(clamp(WaterWavesOver(entered, 1.0, width).Phase.x, -1.0, 1.0), CAUSTICS_CREST);
	return light;
}

// The light of the body's own picture: it moves with `body.Row.Net.z`, and the waves over it bend it.
vec3 WaterCausticsPicture(vec2 entered, vec2 right, vec2 below, float depth) {
	vec2 way = body.Row.NetWay.xy;
	mat2 turned = mat2(way.x, -way.y, way.y, way.x);
	vec3 normal = WaterWavesOver(entered, 1.0, max(length(right), 0.1)).Wave.Normal;
	vec2 at = turned * (entered - 0.25 * depth * normal.xz / max(normal.y, 0.1));
	at.x -= body.Row.Net.z;
	// The ripples sway it, in whole waves over a copy and whole turns of the clock.
	vec2 sway = 6.2831853 * (at.yx + view.Row.Eye.w * vec2(51.0, -67.0) / 1024.0);
	at += 0.012 * min(body.Row.Look.z, 1.0) * (sin(sway) + 0.6 * sin(2.0 * sway.yx + 1.3));
	return textureGrad(causticsImage, at, turned * right, turned * below).rgb * body.Row.Net.y;
}

#ifdef WATER_ROUND
// A part of the tile of the net, turned and moved as no other of the parts beside it.
vec3 WaterCausticsPart(vec2 at, vec2 right, vec2 below, float part) {
	vec2 turn = sin(2.4 * part + vec2(1.5707963, 0.0));
	mat2 turned = mat2(turn.x, turn.y, -turn.y, turn.x);
	return textureGrad(causticsImage, turned * at + sin(vec2(3.0, 7.0) * part), turned * right, turned * below).rgb;
}

// The tile of the net without its repeat, which a shallow sea shows from above in rows: every two tiles or
// so another part of it goes over into the next.
//
// @param at Where, in tiles.
vec3 WaterCausticsTile(vec2 at, vec2 right, vec2 below, float size) {
	float parts = 9.0 * LookNoise(vec3(0.5 * at, 5.0 * size)), part = floor(parts);
	float share = smoothstep(0.3, 0.7, parts - part);
	vec3 net = vec3(0.0);
	if (share < 1.0) net = WaterCausticsPart(at, right, below, part) * (1.0 - share);
	if (share > 0.0) net += WaterCausticsPart(at, right, below, part + 1.0) * share;
	return net;
}
#else
#define WaterCausticsTile(at, right, below, size) textureGrad(causticsImage, at, right, below).rgb
#endif

// The engine's own net.
vec3 WaterCausticsNet(vec2 entered, vec2 right, vec2 below, float depth) {
	// Longer waves focus deeper, so the net is wider there. Two sizes of it cross over.
	float size = 0.6 * log2(clamp(depth, 0.15, 60.0)), whole = floor(size);
	vec3 net = vec3(0.0);
	for (int index = 0; index < 2; index++) {
		float each = whole + float(index);
		float share = smoothstep(0.25, 0.75, size - whole);
		// Each size is turned on its own, so no two tiles of them line up.
		float turn = each * 2.4;
		mat2 turned = mat2(cos(turn), sin(turn), -sin(turn), cos(turn)) / (CAUSTICS_METRES * exp2(each));
		net += WaterCausticsTile(turned * entered, turned * right, turned * below, each) *
			   (index == 0 ? 1.0 - share : share);
	}
	// Water without ripples is a flat pane.
	return mix(vec3(1.0), net, min(body.Row.Look.z * 2.0, 1.0));
}

// The sun's light on `place` as a share of what flat water would leave there: 1 on average, more
// on the net and less between its threads. For the sun alone: the light of the sky comes in from
// everywhere and makes no net, and neither do lamps or light that a thing sends itself.
//
// @param depth Metres of water straight up from `place`.
vec3 WaterCaustics(vec3 place, float depth, vec3 toSun) {
	// Where the light went in.
	vec3 down = refract(-toSun, vec3(0.0, 1.0, 0.0), 1.0 / 1.333);
	vec2 entered = place.xz - down.xz / min(down.y, -0.1) * depth;
	vec2 right = dFdx(entered), below = dFdy(entered);
	// Close to the eye a pixel is finer than the net is sharp.
	float soft = CAUSTICS_SOFT * depth;
	right *= max(soft / max(length(right), 1e-6), 1.0);
	below *= max(soft / max(length(below), 1e-6), 1.0);
	float strength = body.Row.Drying.w * smoothstep(0.02, 0.3, depth) *
					 exp(-depth / CAUSTICS_DEEP) * smoothstep(0.03, 0.25, toSun.y);
	if (strength <= 0.003) return vec3(1.0);

	float lines = body.Row.Net.x;
	vec3 net = vec3(1.0);
	if (lines < 1.0)
		net = body.Row.Net.y > 0.0 ? WaterCausticsPicture(entered, right, below, depth)
								   : WaterCausticsNet(entered, right, below, depth);
	if (lines > 0.0)
		net = mix(net, vec3(WaterCausticsLines(entered, max(length(right), length(below)))), lines);
	return max(1.0 + strength * (min(net, vec3(8.0)) - 1.0), vec3(0.0));
}

#endif
