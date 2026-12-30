// What one surface of a clear thing takes of what is seen through it. `eye-tint.frag` writes the
// nepers and `glass-behind.frag`, with GLASS_BEHIND, the share that is left, in a pass with a depth
// of its own that no shader can read.

#include "clear-look.glsl"
#include "scene-depth.glsl"

layout(location = 0) out vec4 outTakes;

#ifndef GLASS_BEHIND
layout(set = 2, binding = 1) uniform sampler2D depthImage;
#endif

// `PlaceUniforms` in EyeTint.cpp.
layout(set = 3, binding = 1) uniform Tint {
	// xyz the eye, w 1 where every pixel looks the same way.
	vec4 Eye;
	// Dot with a homogeneous place gives metres along the middle of the picture.
	vec4 Ahead;
	// xyz the thing's middle from the eye, w how it bends the look: 0 not at all, 1 as a block
	// does and 2 as a ball. -1 with the eye in its box, which bends nothing.
	vec4 Middle;
	// The thing's own axes, w half of what it measures along each.
	vec4 Axes[3];
	// x the index of refraction, y metres solid things must be off for it to count.
	vec4 Stuff;
} tint;

// How far a look goes in a block from where it came in. It turns there, and a side it meets too
// flat to leave by throws it back, so in glass it nearly always leaves by the face opposite: a
// block is as deep in colour at its rims as in its middle.
//
// @param along Which way it looks.
// @param room  Metres to what stops it.
// @param faces How squarely it meets the face it comes in by.
float WayInBlock(vec3 along, float room, out float faces) {
	vec3 place, halves, turned;
	int entered = 0;
	for (int axis = 0; axis < 3; ++axis) {
		halves[axis] = max(abs(tint.Axes[axis].w), 1e-6);
		place[axis] = dot(tint.Axes[axis].xyz, inWorldPosition - tint.Eye.xyz - tint.Middle.xyz);
		turned[axis] = dot(tint.Axes[axis].xyz, along);
		if (abs(place[axis]) * halves[entered] > abs(place[entered]) * halves[axis]) entered = axis;
	}
	faces = min(abs(turned[entered]), 1.0);
	vec3 left = max(halves - sign(turned) * place, vec3(0.0));
	vec3 exits = left / max(abs(turned), vec3(1e-6));
	float straight = min(exits.x, min(exits.y, exits.z));
	if (room < 0.999 * straight - 0.001) return max(room, 0.0);

	turned /= tint.Stuff.x;
	turned[entered] = 0.0;
	turned[entered] = sqrt(max(1.0 - dot(turned, turned), 1e-6));
	float way = 2.0 * halves[entered] / turned[entered];
	for (int axis = 0; axis < 3; ++axis) {
		bool leaves = axis != entered && (1.0 - turned[axis] * turned[axis]) * tint.Stuff.x * tint.Stuff.x < 1.0;
		if (leaves) way = min(way, left[axis] / max(abs(turned[axis]), 1e-6));
	}
	return way;
}

vec4 Told(vec3 takes, bool seen) {
#ifdef GLASS_BEHIND
	return vec4(exp(-max(takes, vec3(0.0))), 1.0);
#endif
	if (!seen || all(lessThan(abs(takes), vec3(1e-4)))) return vec4(takes, 0.0);
	return vec4(takes, LesserNearer(tint.Middle.w < -0.5 ? DEPTH_NEAR : gl_FragCoord.z));
}

void main() {
	ClearSurface here = ClearSurfaceHere();
	vec3 away = inWorldPosition - tint.Eye.xyz;
	float ahead = dot(tint.Ahead, vec4(inWorldPosition, 1.0));
	bool even = tint.Eye.w > 0.5;
	float metres = even ? ahead : length(away);
	vec3 along = even ? normalize(tint.Ahead.xyz) : away / max(metres, 1e-6);
#ifdef GLASS_BEHIND
	// The depth test leaves out what is behind something. A block that something stands in takes
	// as if nothing did.
	const float solid = 1e30;
#else
	float solid = texelFetch(depthImage, ivec2(gl_FragCoord.xy), 0).r;
#endif
	if (solid < tint.Stuff.y) {
		outTakes = vec4(0.0);
		return;
	}
	float stops = solid * (even ? 1.0 : metres / max(ahead, 1e-6));

	if (tint.Middle.w > 0.5 && tint.Middle.w < 1.5) {
		vec3 takes = vec3(0.0);
		if (metres < stops) {
			takes = SkinTakes(here, 1.0);
			if (!here.Leaves) {
				float faces, way = WayInBlock(along, stops - metres, faces);
				// A face looked along shows what it mirrors and not the depth behind it. No light is
				// drawn for that, and what lies past the block is nearest to it.
				float mirrors = pow(1.0 - faces, 5.0);
				takes -= log(mix(exp(-SolidTakes(here, -way)), vec3(1.0), mirrors));
			}
		}
		outTakes = Told(takes, metres < stops);
		return;
	}

	// Metres count from the plane through the thing's middle that lies across its thinnest way for
	// this look, so that what the blend adds up stays as small as the way.
	float middle = 0.0, reach = 1e30;
	for (int axis = 0; axis < 3; ++axis) {
		float faces = dot(tint.Axes[axis].xyz, along);
		float way = abs(tint.Axes[axis].w) / max(abs(faces), 1e-6);
		if (way >= reach) continue;
		reach = way;
		middle = dot(tint.Axes[axis].xyz, tint.Middle.xyz) / (abs(faces) < 1e-6 ? 1e-6 : faces);
	}
	if (even) middle += dot(tint.Ahead, vec4(tint.Eye.xyz, 1.0));
	// What the eye is in has no near side: its metres count from the eye.
	if (tint.Middle.w < -0.5) {
		middle = 0.0;
		reach *= 2.0;
	}
	float way = min(metres, stops) - middle;

	// The look is bent towards the straight way in, which is longer through a ball. The same for
	// both sides, or they would not add up.
	float slower = 1.0 / (tint.Stuff.x * tint.Stuff.x), bends = 1.0;
	if (tint.Middle.w > 1.5) {
		vec3 beside = tint.Middle.xyz - along * dot(tint.Middle.xyz, along);
		float radius = tint.Axes[0].w * tint.Axes[0].w, off = min(dot(beside, beside), radius);
		bends = sqrt((radius - off * slower) / max(radius - off, 1e-3 * radius));
		middle = dot(tint.Middle.xyz, along) + (even ? dot(tint.Ahead, vec4(tint.Eye.xyz, 1.0)) : 0.0);
		way = min(metres, stops) - middle;
		reach = tint.Axes[0].w;
	}
	// A skin or a deformer may reach past the box.
	reach = 2.0 * reach + 0.01;
	vec3 takes = SolidTakes(here, clamp(way, -reach, reach) * bends);
	if (metres < stops) takes += SkinTakes(here, 1.0);
	outTakes = Told(takes, metres < stops);
}
