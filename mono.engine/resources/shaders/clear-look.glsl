// A surface of a clear thing as the passes see it that add up what clear things take of light, in
// nepers: `sun-tint.frag` along the light of the sun and `eye-tint.frag` along the look of the eye.
// `nodes/ClearLook.cpp` draws both. Rays do the same, `SumCover` in ray-scene.glsl.

#include "clear-things.glsl"

layout(location = 0) in vec3 inWorldPosition;
layout(location = 1) in vec2 inTexCoord;
layout(location = 2) flat in uint inAppearance;
layout(location = 3) flat in float inInstanceAlpha;

layout(set = 2, binding = 0) uniform sampler2D colourMap;

// `ClearLookUniforms` in ClearLook.hpp.
layout(set = 3, binding = 0) uniform Look {
	// What goes through, and how much of the surface is there.
	vec4 Colour;
	// x the share that goes through, y the metres that leave `Colour` or 0 for a sheet,
	// z 1 with a picture, w 1 where the picture's alpha is cover.
	vec4 Kind;
	vec4 Flipbook;
} look;

struct ClearSurface {
	vec3 Colour;
	float Opacity;
	// Whether it takes light by the metres in it, and whether light leaves it here. A picture on a
	// solid has other colours where the light leaves: ClearLook.cpp gives its mean in place of it,
	// or it counts once.
	bool ByMetres, Leaves;
};

ClearSurface ClearSurfaceHere() {
	ClearSurface here = ClearSurface(look.Colour.rgb, look.Colour.w, false, false);
	bool pictured = look.Kind.z > 0.5;
	if (pictured) {
		vec4 sampled = texture(colourMap, fract(inTexCoord) * look.Flipbook.x + look.Flipbook.yz);
		here.Colour *= sampled.rgb;
		if (look.Kind.w > 0.5) here.Opacity *= sampled.a;
	}
	bool solid = look.Kind.y > 0.0;
	here.ByMetres = solid && !pictured;
	here.Leaves = solid && !gl_FrontFacing;
	return here;
}

// What a solid takes, as one of its sides counts it: how far off light leaves it, less how far off
// it came in, whatever the order the two sides are drawn in.
//
// @param way Metres from a place that is the same for both sides.
vec3 SolidTakes(ClearSurface here, float way) {
	return here.ByMetres ? MetreTakes(here.Colour, look.Kind.y) * here.Opacity * (here.Leaves ? way : -way) : vec3(0.0);
}

// What a surface takes once, where light comes in.
//
// @param passes The share that goes through what is there.
vec3 SkinTakes(ClearSurface here, float passes) {
	if (here.Leaves) return vec3(0.0);
	vec3 colour = here.ByMetres ? vec3(1.0) : here.Colour;
	return -log(max(1.0 - here.Opacity + here.Opacity * passes * colour, vec3(1e-4)));
}
