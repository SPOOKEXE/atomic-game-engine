#version 450
#extension GL_GOOGLE_include_directive : require

// The net of light on all an eye under water sees, multiplied over the lit scene before the
// surface is drawn, by the sun's share of what is there. From above, `water-surface.frag` puts it
// on the bed it shows.

#include "projection.glsl"
#include "water-common.glsl"
#include "directional-shadow.glsl"
#include "fog.glsl"
#include "sun-tint.glsl"
#include "surface-planes.glsl"

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D sceneDepth;
layout(set = 2, binding = 1) uniform sampler2D shadowImage;
layout(set = 2, binding = 2) uniform sampler2D causticsImage;
layout(set = 2, binding = 3) uniform sampler2DArray shoreNow;
layout(set = 2, binding = 4) uniform sampler2DArray shoreLast;
layout(set = 2, binding = 5) uniform sampler2D sunTintImage;
// What the scene is made of, where `view.Row.Wind.w` is over 0.
layout(set = 2, binding = 6) uniform sampler2D albedoImage;
layout(set = 2, binding = 7) uniform sampler2D normalImage;
layout(set = 2, binding = 8) uniform sampler2D materialImage;
layout(set = 2, binding = 9) uniform sampler2D emissiveImage;
// Metres along the view to where sight leaves painted water.
layout(set = 2, binding = 10) uniform sampler2D paintedBack;

layout(set = 3, binding = 0) uniform View {
	WaterView Row;
} view;
layout(set = 3, binding = 1) uniform Body {
	WaterBodyRow Row;
} body;
layout(set = 3, binding = 2) uniform Under {
	// x the height of the surface at rest where the eye is.
	vec4 Surface;
} under;
layout(set = 3, binding = 3) uniform Waves {
	WaterWaveRow Row[WATER_MAXIMUM_WAVES];
} waves;

#include "water-waves.glsl"
#include "water-caustics.glsl"

void main() {
	float axial = textureLod(sceneDepth, inUv, 0.0).r;
	vec3 place = WorldAtLinearDepth(
		view.Row.InverseViewProjection, view.Row.CameraDepth, LensMiddle(view.Row.ViewProjection), inUv, axial
	);
	vec3 facing = cross(dFdx(place), dFdy(place));
	facing /= max(length(facing), 1e-12) * (dot(facing, view.Row.Eye.xyz - place) < 0.0 ? -1.0 : 1.0);
	float depth = under.Surface.x - place.y;
	vec3 toSun = -normalize(view.Row.Sun.xyz);
	vec3 sunlight = view.Row.SunColour.rgb *
					DirectionalShadowVisibility(shadowImage, view.Row.LightViewProjection, view.Row.Shadow, place, facing);
	if (view.Row.Sun.w > 0.5)
		sunlight *= SunTint(sunTintImage, (view.Row.LightViewProjection * vec4(place, 1.0)).xyz, view.Row.Sun.w > 1.5);
	vec3 net = WaterCaustics(place, depth, toSun);
	vec3 matte = vec3(1.0), own = vec3(0.0);
	float lambert = dot(facing, toSun);
	ivec2 texel = ivec2(gl_FragCoord.xy * view.Row.Wind.w);
	vec4 packed_ = view.Row.Wind.w > 0.0 ? texelFetch(normalImage, texel, 0) : vec4(0.0);
	if (packed_.a >= 0.5) {
		matte = (1.0 - SurfaceMetalness(packed_.a, texelFetch(materialImage, texel, 0).g)) *
				texelFetch(albedoImage, texel, 0).rgb;
		own = texelFetch(emissiveImage, texel, 0).rgb;
		lambert = dot(normalize(packed_.xyz * 2.0 - 1.0), -normalize(view.Row.WorldSun.xyz));
	}
	vec3 direct = matte * sunlight * max(lambert, 0.0);
	vec3 rest = matte * view.Row.Ambient.rgb + own;
	float haze = FogShare(view.Row.Fog.xy, distance(place, view.Row.Eye.xyz));
	rest = mix(direct + rest, view.Row.FogColour.rgb, haze) - direct * (1.0 - haze);
	vec3 share = direct * (1.0 - haze) / max(direct * (1.0 - haze) + rest, vec3(1e-5));
	bool inside = int(body.Row.Extent.w) == WATER_RIVER || WaterEdge(body.Row, WaterToLocal(body.Row, place.xz)) > 0.0;
	if (WaterEnclosed(body.Row) && depth > body.Row.Place.w + 0.01) inside = false;
	if (WaterPainted(body.Row)) inside = axial < textureLod(paintedBack, inUv, 0.0).r;
	if (axial >= view.Row.Screen.z * 0.99 || depth <= 0.0 || !inside) discard;
	outColour = vec4(1.0 + share * (net - 1.0), 1.0);
}
