#version 450
#extension GL_GOOGLE_include_directive : require

#include "reveal.glsl"
#include "udim.glsl"
#include "surface-effect.glsl"
#include "fog.glsl"

// The engine's cel shader: the same light, quantised into bands.
//
// **Reached by name**, exactly as `unlit.frag` is: `render::BuiltInShaderNames`
// lists `toon`, and `Material.Shader = "toon"` is what loads this. See that
// file's header for why the list and this directory are added to together.
//
// **The second default, and the reason there are two rather than six.** One
// shader proves a name resolves; two prove the *selection* does - a scene with
// an unlit sign and a toon character draws two pipelines from one frame, which
// is the thing `Renderer::AddShader` and the per-run pipeline bind in
// `DrawSlots` exist to do. A third would prove nothing further and would be a
// permutation somebody added by hand, which is what the render graph is for.
//
// ## The interface is `opaque.frag`'s
//
// The `Lighting` block is copied whole for the reason `unlit.frag` gives: it is
// pushed as one blob, so a member left out moves every member after it.
//
// **What this deliberately does not do is sample the shadow map.** A cel shader
// with a four-tap percentage-closer filter has a soft shadow edge inside a hard
// band, which reads as the bands being broken rather than as a soft shadow. A
// toon shadow is its own decision - a hard tap against the same map - and it
// belongs to whoever wants it, in a `ShaderScript`, over this file as a
// starting point.

layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec4 inColour;
layout(location = 2) in vec4 inLightPosition;
layout(location = 3) in vec4 inSurfacePosition;
layout(location = 4) in vec2 inTexCoord;
layout(location = 5) in vec3 inWorldPosition;
layout(location = 6) flat in uint inAppearance;
layout(location = 7) flat in vec3 inSurfaceColour;
layout(location = 8) flat in vec4 inEmission;

layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D shadowMap;
layout(set = 2, binding = 1) uniform sampler2D surfaceMap;
layout(set = 2, binding = 2) uniform sampler2D colourMap;
layout(set = 2, binding = 3) uniform sampler2D beamMap;

layout(set = 3, binding = 0) uniform Lighting {
	vec4 Direction;
	vec4 Ambient;
	vec4 Direct;
	vec4 Flags;
	vec4 BaseColour;
	vec4 Surface;
	vec4 Material;
	vec4 Flipbook;
	vec4 Mirror;
	vec4 PaneNormal;
	vec4 OutdoorAmbient;
	vec4 FogColour;
	vec4 Fog;
	vec4 Eye;
	vec4 MaterialExtra;
} lighting;

// Bound for every surface shader and not read here. Every graphics API but Vulkan finds the
// crowns below by counting what is declared before them, so all of it has to be.
layout(set = 2, binding = 4) uniform sampler2D reservedMap4;
layout(set = 2, binding = 5) uniform sampler2D reservedMap5;
layout(set = 2, binding = 6) uniform sampler2D reservedMap6;
layout(set = 2, binding = 7) uniform sampler2D reservedMap7;
layout(set = 2, binding = 8) uniform sampler2D reservedMap8;
layout(set = 2, binding = 9) uniform sampler2D reservedMap9;
layout(set = 2, binding = 10) uniform sampler2D reservedMap10;
layout(set = 2, binding = 11) uniform sampler2D reservedMap11;
layout(set = 2, binding = 12) uniform sampler2D reservedMap12;
layout(set = 2, binding = 13) uniform sampler2D reservedMap13;
layout(set = 2, binding = 14) uniform sampler2D reservedMap14;
layout(set = 2, binding = 15) uniform sampler2D reservedMap15;
layout(set = 3, binding = 1) uniform ReservedLights { vec4 Unread; } reservedLights;
#include "engine-place-beams.glsl"
#define CROWN_ROWS_BINDING 16
#include "crown-sky.glsl"

float FogFactor() {
	return FogShare(lighting.Fog.xy, distance(inWorldPosition, lighting.Eye.xyz));
}

// How many steps the diffuse term is cut into.
//
// **Three, which is the fewest that reads as a drawing rather than as a
// posterised photograph.** Two gives a hard terminator and no form; four starts
// to look like a gradient with a bug in it. The classic cel look is a lit band,
// a mid band and a shadow band.
#define TOON_BANDS 3.0

void main() {
	if (OutsideUdimTile(inTexCoord, lighting.Flipbook.w)) discard;
	if (RevealHides(inAppearance)) discard;
	const vec2 cellUv = fract(inTexCoord) * lighting.Flipbook.x + lighting.Flipbook.yz;

	vec4 sampled = lighting.Surface.x > 0.5 ? texture(colourMap, cellUv) : vec4(1.0);

	// The cut-out, kept for `unlit.frag`'s reason: a scene must not
	// break by having a shader selected in it.
	uint alphaMode = inAppearance & 0xFFu;
	float cutoff = float((inAppearance >> 8u) & 0xFFu) / 255.0;
	float materialAlpha = sampled.a * lighting.BaseColour.a;
	if (alphaMode == 1u && inColour.a >= 0.98 && materialAlpha < cutoff) {
		discard;
	}
	float alpha = alphaMode == 1u ? inColour.a * materialAlpha : inColour.a;

	vec3 mappedColour = sampled.rgb * lighting.BaseColour.rgb;
	vec3 albedo = inColour.rgb * mappedColour * inSurfaceColour;
	if (alphaMode == 0u) {
		albedo = mix(inColour.rgb, albedo, materialAlpha);
	} else if (alphaMode == 2u) {
		albedo = inColour.rgb * mappedColour * mix(vec3(1.0), inSurfaceColour, materialAlpha);
	}

	vec3 normal = normalize(inNormal);
	vec3 toLight = -normalize(lighting.Direction.xyz);

	// **Quantised before the ambient is added, not after.** Banding the final
	// colour would put a step in the shadow side as well, where there is no
	// light to step - and the ambient is what keeps the darkest band from being
	// black.
	float lambert = max(dot(normal, toLight), 0.0);
	float banded = floor(lambert * TOON_BANDS + 0.5) / TOON_BANDS;

	// A rim light along the silhouette, which is the other half of what makes
	// this read as cel shading: the bands give the form and the rim gives the
	// outline. Cheap - it is the same normal against the same eye direction the
	// rasteriser already interpolated.
	//
	// **Derived from the world position rather than from the eye uniform**,
	// because the derivatives give the surface's screen-space frame directly.
	// `dFdx`/`dFdy` of the world position give the
	// surface's own screen-space frame, whose cross product is the facing
	// direction - one that is right whichever camera is looking, including the
	// several a mirror renders through.
	vec3 facing = normalize(cross(dFdx(inWorldPosition), dFdy(inWorldPosition)));
	float rim = 1.0 - abs(dot(normal, facing));
	float edge = smoothstep(0.62, 0.92, rim);

	float sky = FacesUp(normal, inWorldPosition) * CrownSky(inWorldPosition);
	vec3 lit = albedo *
		(lighting.Ambient.rgb + lighting.OutdoorAmbient.rgb * SkyOverPlace(inWorldPosition) * sky +
		 lighting.Direct.rgb * SunThroughAir(inWorldPosition) * banded);
	vec3 colour = mix(lit, albedo, edge);
	vec3 fogged = ThroughAir(mix(colour, lighting.FogColour.rgb, FogFactor()), inWorldPosition);
	outColour = vec4(ContentGrade(fogged, CapturePixel(gl_FragCoord.xy, lighting.Mirror.w), ContentEffectOf(inAppearance), lighting.Mirror.y), alpha);
}
