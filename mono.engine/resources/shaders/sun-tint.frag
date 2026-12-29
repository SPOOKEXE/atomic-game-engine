#version 450
#extension GL_GOOGLE_include_directive : require

// What one surface of a clear thing takes of the sun's light, in nepers. `nodes/SunTint.cpp`
// adds them up over the map around the eye. Only the way before the first thing that stops the
// light counts.

#include "clear-look.glsl"

// rgb the nepers, w how deep in the map the surface is.
layout(location = 0) out vec4 outTakes;

layout(set = 2, binding = 1) uniform sampler2D shadowImage;

// `PlaceUniforms` in SunTint.cpp.
layout(set = 3, binding = 1) uniform Tint {
	vec4 Metres;
	vec4 Middle;
	vec4 Depth;
} tint;

void main() {
	ClearSurface here = ClearSurfaceHere();
	float metres = dot(tint.Metres, vec4(inWorldPosition, 1.0));
	float stopped = texelFetch(shadowImage, ivec2(gl_FragCoord.xy), 0).r;
	float stops = stopped < 1.0 ? stopped / tint.Depth.x : 1e30;
	float middle = dot(tint.Middle.xy, gl_FragCoord.xy) + tint.Middle.z;
	vec3 takes = SolidTakes(here, clamp(min(metres, stops) - middle, -tint.Middle.w, tint.Middle.w));
	if (metres < stops) takes += SkinTakes(here, look.Kind.x);
	outTakes = vec4(takes, metres * tint.Depth.x);
}
