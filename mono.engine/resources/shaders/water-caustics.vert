#version 450
#extension GL_GOOGLE_include_directive : require

// Sunlight that falls through a tile of small waves, a grid of it, moved to where it lands on
// the ground. `water-caustics.frag` finds how close together it lands. The tile joins up with
// itself: its waves have whole numbers of crests, and the grid goes a little past its sides.
//
// Three instances are red, green and blue, which water bends by different amounts.

layout(set = 1, binding = 0) uniform Caustics {
	// x the water clock wrapped at 1024 s, y quads along a side of the grid.
	vec4 Clock;
} caustics;

// How the patch of light here has changed in size, below zero where it is turned over.
layout(location = 0) out float outSize;
layout(location = 1) flat out vec3 outColour;

// How far past its sides the tile is drawn, as a share of it. No light lands further aside.
const float PAST = 0.12;
// Crests along the two sides of the tile, and where each wave begins, as a share of it.
const int WAVES = 14;
const vec3 WAVE[WAVES] = vec3[WAVES](
	vec3(3, 1, 0.13), vec3(-2, 3, 0.71), vec3(1, -4, 0.37), vec3(4, 3, 0.92), vec3(-5, 1, 0.55),
	vec3(2, 6, 0.08), vec3(6, -3, 0.64), vec3(-4, -6, 0.29), vec3(8, 2, 0.83), vec3(-1, 8, 0.46),
	vec3(-7, 6, 0.19), vec3(5, 9, 0.98), vec3(11, -2, 0.33), vec3(-3, -11, 0.77)
);
// How strongly each wave gathers light: near 1 all of them together focus it on the ground.
const float GATHERS = 0.42;
// Metres of the tile the waves run as fast as.
const float METRES = 5.0;
// How much more or less than green the ends of the rainbow bend, several times what water does.
const float SPREADS = 0.05;

void main() {
	int side = int(caustics.Clock.y);
	vec2 place = vec2(gl_VertexIndex % (side + 1), gl_VertexIndex / (side + 1)) / float(side);
	place = place * (1.0 + 2.0 * PAST) - PAST;
	vec2 slope = vec2(0.0);
	// How the slope changes along x, along y, and along the one of the other.
	vec3 curve = vec3(0.0);
	for (int index = 0; index < WAVES; index++) {
		vec2 crests = WAVE[index].xy;
		float number = 6.2831853 * length(crests);
		// Deep water's own speed, rounded so that the clock wraps on a whole turn.
		float turns = round(sqrt(9.81 * number / METRES) * 1024.0 / 6.2831853) / 1024.0;
		float phase = dot(crests, place) + WAVE[index].z - fract(turns * caustics.Clock.x);
		// The slope of a wave whose crests all curve alike, whatever its length.
		vec2 along = crests / dot(crests, crests);
		slope += along / 6.2831853 * cos(6.2831853 * phase);
		curve -= vec3(along * crests, along.x * crests.y) * sin(6.2831853 * phase);
	}
	float bends = GATHERS * (1.0 + SPREADS * float(gl_InstanceIndex - 1));
	vec2 lands = place + slope * bends;
	curve *= bends;
	outSize = (1.0 + curve.x) * (1.0 + curve.y) - curve.z * curve.z;
	outColour = vec3(gl_InstanceIndex == 0, gl_InstanceIndex == 1, gl_InstanceIndex == 2);
	gl_Position = vec4(lands * 2.0 - 1.0, 0.0, 1.0);
}
