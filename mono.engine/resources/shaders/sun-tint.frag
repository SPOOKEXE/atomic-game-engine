#version 450
#extension GL_GOOGLE_include_directive : require

// What one surface of a clear thing takes of the sun's light, in nepers. `nodes/SunTint.cpp`
// adds them up over the map around the eye.
//
// A solid takes light by the metres in it: how far off the light leaves it, less how far off it
// came in, whatever the order the two sides are drawn in. Rays do the same, `SumCover` in
// ray-scene.glsl. Only the way before the first thing that stops the light counts.

#include "clear-things.glsl"

layout(location = 0) in vec3 inWorldPosition;
layout(location = 1) in vec2 inTexCoord;
layout(location = 2) flat in uint inAppearance;
layout(location = 3) flat in float inInstanceAlpha;

// rgb the nepers, w how deep in the map the surface is.
layout(location = 0) out vec4 outTakes;

layout(set = 2, binding = 0) uniform sampler2D colourMap;
layout(set = 2, binding = 1) uniform sampler2D shadowImage;

// `TintUniforms` in SunTint.cpp.
layout(set = 3, binding = 0) uniform Tint {
	vec4 Colour;
	vec4 Kind;
	vec4 Flipbook;
	vec4 Metres;
	vec4 Middle;
	vec4 Depth;
} tint;

void main() {
	vec3 colour = tint.Colour.rgb;
	float opacity = tint.Colour.w;
	bool pictured = tint.Kind.z > 0.5;
	if (pictured) {
		vec4 sampled = texture(colourMap, fract(inTexCoord) * tint.Flipbook.x + tint.Flipbook.yz);
		colour *= sampled.rgb;
		if (tint.Kind.w > 0.5) opacity *= sampled.a;
	}
	bool solid = tint.Kind.y > 0.0, leaves = solid && !gl_FrontFacing;
	float metres = dot(tint.Metres, vec4(inWorldPosition, 1.0));
	float stopped = texelFetch(shadowImage, ivec2(gl_FragCoord.xy), 0).r;
	float stops = stopped < 1.0 ? stopped / tint.Depth.x : 1e30;
	vec3 takes = vec3(0.0);
	// A picture on a solid has other colours where the light leaves. `nodes/SunTint.cpp` gives its
	// mean in place of it, or it counts once.
	if (solid && !pictured) {
		float middle = dot(tint.Middle.xy, gl_FragCoord.xy) + tint.Middle.z;
		float way = clamp(min(metres, stops) - middle, -tint.Middle.w, tint.Middle.w);
		takes = MetreTakes(colour, tint.Kind.y) * opacity * (leaves ? way : -way);
		colour = vec3(1.0);
	}
	if (!leaves && metres < stops)
		takes -= log(max(1.0 - opacity + opacity * tint.Kind.x * colour, vec3(1e-4)));
	outTakes = vec4(takes, metres * tint.Depth.x);
}
