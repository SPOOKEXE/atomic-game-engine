#ifndef CONTACT_SHADOW_GLSL
#define CONTACT_SHADOW_GLSL
// The small shade a shadow map has no texels for: a march over the depth image from a surface
// towards the sun. Blades of grass, leaves and pebbles shade what is right behind them.
//
// Needs `projection.glsl`.

// Places one march looks at.
const int CONTACT_STEPS = 12;
// The most pixels between two of them. A longer march is cut short, or it would step over blades.
const float CONTACT_STRIDE = 7.0;
// How far behind what the picture shows a ray still counts as inside it, as a share of the
// march. Nobody knows how thick a thing is, and thick ones would throw shade without end.
const float CONTACT_THICK = 0.06;
// Pixels of march below which there is nothing to see.
const float CONTACT_LEAST = 1.5;

// A different share of a step for each pixel. The jitter of a picture made of several frames moves
// the middle of its lens, so those frames get other shares and average them. A picture that stands
// by itself keeps its own.
float ContactShare(vec2 pixel, vec2 middle, vec2 extent) {
	vec2 moved = pixel + floor(fract(middle * extent * 0.5 + 0.5) * 61.0) * vec2(5.588238, 3.236068);
	return fract(52.9829189 * fract(dot(moved, vec2(0.06711056, 0.00583715))));
}

// How much of the sun reaches a surface past what stands close by in the picture: 1 for all.
//
// @param linearDepth The camera depth of every pixel, in metres.
// @param normal      Of the surface, on the side the sun is on.
// @param reach       How many metres to look towards the sun.
float ContactLit(
	sampler2D linearDepth, mat4 inverseViewProjection, vec4 cameraDepth, vec2 middle, vec2 uv, float depth,
	vec3 normal, vec3 toLight, float reach
) {
	vec2 extent = vec2(textureSize(linearDepth, 0));
	bool parallel = ParallelRays(inverseViewProjection);
	vec3 right, up, ahead = cameraDepth.xyz;
	if (parallel) {
		right = inverseViewProjection[0].xyz;
		up = inverseViewProjection[1].xyz;
	} else {
		vec3 eye = inverseViewProjection[2].xyz / inverseViewProjection[2].w;
		right = inverseViewProjection[0].xyz - inverseViewProjection[0].w * eye;
		up = inverseViewProjection[1].xyz - inverseViewProjection[1].w * eye;
	}
	vec2 across = 1.0 / vec2(dot(right, right), dot(up, up));
	// All in the lens's own measure: across it in clip units a metre off, and metres ahead.
	float wide = parallel ? 1.0 : depth;
	vec2 clip = ClipCoordinates(uv) - middle;
	float pixel = 2.0 * wide * length(up) / extent.y;
	// Off the surface by a pixel's width, so its own slope is no neighbour.
	vec3 off = normal * pixel * 1.5 + toLight * pixel * 0.5;
	vec3 start = vec3(clip * wide + vec2(dot(off, right), dot(off, up)) * across, depth + dot(off, ahead));
	vec3 way = vec3(vec2(dot(toLight, right), dot(toLight, up)) * across, dot(toLight, ahead)) * reach;
	// Not up to the lens, where a point leaves the picture for ever.
	if (!parallel && start.z + way.z < 0.3 * start.z) way *= -0.7 * start.z / way.z;
	vec3 end = start + way;
	vec2 from = parallel ? start.xy : start.xy / start.z;
	vec2 to = parallel ? end.xy : end.xy / end.z;
	float pixels = length((to - from) * extent * 0.5);
	float seen = smoothstep(CONTACT_LEAST, 3.0 * CONTACT_LEAST, pixels);
	if (seen <= 0.0) return 1.0;
	// What share of the way the picture is looked at.
	float whole = min(1.0, float(CONTACT_STEPS) * CONTACT_STRIDE / pixels);
	float share = ContactShare(gl_FragCoord.xy, middle, extent);
	float shaded = 0.0;
	float thick = CONTACT_THICK * reach + 1.5 * abs(end.z - start.z) * whole / float(CONTACT_STEPS) + 2.0 * pixel;
	for (int index = 0; index < CONTACT_STEPS; index++) {
		float along = (float(index) + share) / float(CONTACT_STEPS);
		float at = along * whole;
		vec2 there = mix(from, to, at) + middle;
		if (any(greaterThan(abs(there), vec2(1.0)))) break;
		float ray = parallel ? mix(start.z, end.z, at) : 1.0 / mix(1.0 / start.z, 1.0 / end.z, at);
		vec2 place = vec2(there.x * 0.5 + 0.5, 0.5 - there.y * 0.5);
		float behind = ray - texelFetch(linearDepth, ivec2(place * extent), 0).r;
		if (behind <= 0.0 || behind >= thick) continue;
		vec2 edge = 1.0 - abs(there);
		float counts = (1.0 - along * along) * smoothstep(thick, 0.5 * thick, behind) *
			smoothstep(0.0, 0.05, min(edge.x, edge.y));
		shaded = max(shaded, counts);
	}
	return 1.0 - shaded * seen;
}

// The mean of a value over the four pixels that are shaded together, leaving out those of another
// surface. Four neighbours have four different shares of a step, so this is worth a march four
// times as long. Outside any branch.
float ContactQuad(float lit, float depth) {
	vec2 side = 1.0 - 2.0 * mod(floor(gl_FragCoord.xy), 2.0);
	float near = 0.02 * depth;
	float beside = lit + dFdxFine(lit) * side.x;
	float alike = step(abs(dFdxFine(depth)), near);
	float row = mix(lit, 0.5 * (lit + beside), alike);
	float below = row + dFdyFine(row) * side.y;
	return mix(row, 0.5 * (row + below), step(abs(dFdyFine(depth)), near));
}

// How much of the sun gets into the hollows of a surface that its material knows and its
// triangles do not. A place that sees the share `open` of the sky sees it through a cone round its
// normal, and the sun fades where it stands outside. After Danny Chan, "Material Advances in Call
// of Duty: WWII", SIGGRAPH 2018.
//
// @param facing The cosine between the normal and the sun, of either side for a leaf.
float MicroLit(float open, float facing, float strength) {
	float cone = sqrt(max(1.0 - open, 1e-4));
	float lit = min(max(facing, 0.0) / cone, 1.0);
	return mix(1.0, lit * lit, strength);
}
#endif
