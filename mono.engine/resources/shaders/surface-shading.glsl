#include "reveal.glsl"
#include "udim.glsl"
#include "fog.glsl"

layout(location = 0) in vec3 inNormal;
layout(location = 1) in vec4 inColour;
layout(location = 2) in vec4 inLightPosition;
layout(location = 3) in vec4 inSurfacePosition;
layout(location = 4) in vec2 inTexCoord;
layout(location = 5) in vec3 inWorldPosition;
layout(location = 6) flat in uint inAppearance;
layout(location = 7) flat in vec3 inSurfaceColour;
layout(location = 8) flat in vec4 inEmission;
layout(location = 9) flat in uvec2 inFeaturePolicy;

// AUTHORED_SURFACE: a script's Surface function replaces shadeSurface, so the
// outputs and the refraction and layer samplers are left to the generated main.
#ifndef AUTHORED_SURFACE
layout(location = 0) out vec4 outColour;
#endif

// Fragment samplers are set 2 for SPIR-V; uniform buffers are set 3.
layout(set = 2, binding = 0) uniform sampler2D shadowMap;
layout(set = 2, binding = 1) uniform sampler2D surfaceMap;
layout(set = 2, binding = 2) uniform sampler2D colourMap;

// The beams: up to four holes' worth of shadow, in one 2x2 atlas.
//
// **A hole carries occlusion and not light.** Both rooms already have the
// world's sun, so what crosses a portal is the *absence* of it - a caster in
// front of a hole darkens the floor beyond it. Taking the darker of the two is
// what makes that coherent with one global sun; adding a second contribution
// would double-light every floor near a doorway.
#define PORTAL_BEAM_SAMPLER_BINDING 3
#include "portal-shadow-beams.glsl"
#include "engine-place.glsl"
#include "engine-air.glsl"
#include "directional-shadow.glsl"
layout(set = 2, binding = 4) uniform sampler2D normalMap;
layout(set = 2, binding = 5) uniform sampler2D roughnessMap;
layout(set = 2, binding = 6) uniform sampler2D occlusionMap;
layout(set = 2, binding = 7) uniform sampler2D emissiveMap;
layout(set = 2, binding = 8) uniform sampler2D heightMap;
layout(set = 2, binding = 9) uniform sampler2D metalnessMap;
layout(set = 2, binding = 10) uniform sampler2D packedPbrMap;
#ifndef AUTHORED_SURFACE
// The transparent node binds its completed opaque source here. It is a
// different texture from the active colour target, so transmission never reads
// and writes the same image in one render pass.
layout(set = 2, binding = 11) uniform sampler2D refractionImage;
// Wider opaque raster from this camera. Its central rectangle matches the
// presented view and its border contains geometry outside that view.
layout(set = 2, binding = 12) uniform sampler2D refractionGuardImage;

#ifndef WEATHER_LAYER_BOUNDS
// What clear things take of what is seen through them, in nepers. See eye-tint.frag.
layout(set = 2, binding = 13) uniform sampler2D clearTakesImage;
// The media in front of the nearest of them that has a colour, at half the size: the light they add
// and what they let through.
layout(set = 2, binding = 14) uniform sampler2D hazeBeforeImage;
#endif
#endif

// Every sampler is taken, so the crowns come as a buffer.
#define CROWN_ROWS_BINDING 16
#include "crown-sky.glsl"

struct WeatherShadowState {
	vec4 Regions[4];
	vec4 Controls;
	vec4 ToSun;
	vec4 Receiver;
};

layout(set = 3, binding = 0) uniform Lighting {
	vec4 Direction;
	vec4 Ambient;
	vec4 Direct;

	// x: 1 when a shadow map was rendered this frame, 0 otherwise.
	// y: one texel of the shadow map, for the sample offsets.
	// z: how this draw reads `surfaceMap`. 0 draws its own tint; 1 projects
	//    through `SurfaceViewProjection` and is a **mirror**; 2 reads by screen
	//    position and is a **portal**; 3 is a portal at the **end of the
	//    recursion**, which has no image to read and shades flat; 4 projects an
	//    imported HDR portal image without a mirror tint. See
	//    `SurfacePane` below for why the first two are two lookups rather than
	//    one.
	// w: how opaque the projected image is, 0 to 1. See the composite below.
	vec4 Flags;

	// The submesh's own colour, multiplied into whatever the texture gives.
	// White for a draw that has no material of its own.
	vec4 BaseColour;

	// x: 1 when `colourMap` holds this draw's texture rather than the one-texel
	//    stand-in.
	// y: the alpha below which a fragment is discarded, or 0 to discard none.
	// z: 1 when a height map is present. w: its world-independent UV scale.
	vec4 Surface;

	// Presence of normal, roughness, occlusion, and emissive data maps.
	vec4 Material;

	// Where the current animation cell sits in its sheet: x the scale, yz the
	// offset. The identity (1, 0, 0) for a texture that is not a sheet, so this
	// is applied unconditionally rather than behind a branch - a divergent
	// branch per fragment to avoid a multiply and an add is the wrong trade.
	vec4 Flipbook;

	// x: which `scene::SurfaceEffect` the projected image goes through.
	// y: the animation clock, for the effects that move.
	// z: 1 when this draw is being captured into a surface texture that will be
	//    sampled back as a *display-encoded* colour, so the output has to be
	//    tonemapped here. See `Encode` below.
	vec4 Mirror;

	// The face normal of the pane this draw is, for a portal, and zero
	// otherwise.
	//
	// **A pane is a box and a hole is a rectangle.** Without this the pane's
	// four edge faces read the sub-render too, so a hole comes out as wide as
	// the slab it is cut in with a band of the far room round its rim at a
	// parallax nothing else in the frame has. The rim falls through to the
	// pane's own material instead, which is what a frame is.
	vec4 PaneNormal;

	// The sky term and eye-relative fog. Kept in this per-draw block because a
	// mirror or portal pass has its own eye even when it shares the world.
	vec4 OutdoorAmbient;
	vec4 FogColour;
	// x: start distance. y: complete distance.
	vec4 Fog;
	vec4 Eye;

	// x: 1 when a metalness map is present.
	vec4 MaterialExtra;
	uvec4 RenderFeatures;
	vec4 PackedPbrChannels;
	// x: authored IOR. y: authored surface thickness in metres. z: what the guard image is, 0 for
	// nothing, 1 for a wider picture and 2 for what rays found at the glass. w: 1 without an
	// image to bend. With one, what colours it: -1 `clearTakesImage`, -2 that
	// with `hazeBeforeImage`, 0 this surface alone, and
	// 0.25 that without the sheet a part without a picture wears.
	vec4 Transmission;
	WeatherShadowState CloudShadow;
	// An authored shader's own values; see engine-surface.glsl.
	vec4 Parameter0;
	vec4 Parameter1;
	vec4 Parameter2;
	vec4 Parameter3;
	// x mask of the floats set. y, z whether texture 0 and 1 are bound.
	vec4 ParameterState;
	// The rain map's affine transform, one row each: world to clip x, y and
	// depth along the fall. See engine-rain.glsl.
	vec4 RainMapX;
	vec4 RainMapY;
	vec4 RainMapZ;
	// xyz the direction rain falls, w the liquid rate over 10 mm/h.
	vec4 Rain;
	// x the film and y the standing water of an exposed surface with no
	// state of its own; z one map texel in UV, 0 without a map; w map depth
	// units per metre.
	vec4 RainState;
	// This draw's `SurfaceWetness`: x porosity, y bead, z 0 unless its state image is
	// bound at 13 and then 1 more than its `AgeTime`, w the UDIM tiles it spans.
	vec4 Wetness;
	// Where a mirror's picture sits in `surfaceMap`, in UV: xy the top-left
	// corner, zw the size. The whole map unless the picture is one cell of a
	// capture atlas page.
	vec4 SurfaceRect;
	// x: how far light bleeds. y: how much the grains flash. z: grains across one copy of
	// the maps. w: whether the scatter map is bound in place of the refraction image.
	vec4 Scatter;
	// The fluid of its `SurfaceWetness`, fresh and aged: rgb what shows through a full film,
	// a how smooth it is.
	vec4 FreshFluid;
	vec4 AgedFluid;
} lighting;

#define WEATHER_SHADOW_INLINE_STATE
#define WEATHER_SHADOW_SAMPLER_BINDING 15
#define weatherShadow lighting.CloudShadow
#include "weather-shadow-lighting.glsl"
#undef weatherShadow

// Where `uv`, over a mirror's own picture, lies in `surfaceMap`. A picture in
// an atlas cell is clamped half a texel inside its rectangle, so filtering
// never reads the cell beside it: what clamp-to-edge gives a whole texture.
// The position within the cell is rounded to the nearest 1/256 texel, the
// sampler's precision, from the exact product (its rounding error comes from
// `fma`), before the cell's corner is added, so the sum is exact in fp32 and
// the filter weights nearly always match those of the picture in a texture
// of its own.
vec2 SurfaceMapUv(vec2 uv) {
	vec4 rect = lighting.SurfaceRect;
	if (rect == vec4(0.0, 0.0, 1.0, 1.0)) {
		return uv;
	}
	vec2 page = vec2(textureSize(surfaceMap, 0));
	vec2 cell = rect.zw * page;
	precise vec2 product = uv * cell;
	precise vec2 error = fma(uv, cell, -product);
	vec2 scaled = product * 256.0;
	vec2 whole = floor(scaled);
	precise vec2 over = (scaled - whole - 0.5) + error * 256.0;
	vec2 texels = (whole + step(vec2(0.0), over)) / 256.0;
	texels = clamp(texels, vec2(0.5), cell - 0.5);
	return (rect.xy * page + texels) / page;
}

float PackedPbrValue(vec2 uv, float channel) {
	return texture(packedPbrMap, uv)[int(channel + 0.5)];
}

const uint FEATURE_EMISSION = 1u << 2u;
const uint FEATURE_DISPLACEMENT = 1u << 9u;

uint ResolvedSurfaceFeatures() {
	uint camera = (lighting.RenderFeatures.y | lighting.RenderFeatures.z) & ~lighting.RenderFeatures.w;
	return ((camera | inFeaturePolicy.x) & ~inFeaturePolicy.y) & lighting.RenderFeatures.x;
}

// Captures and compositions retain linear radiance when their attachment is HDR.
// Display attachments request the same encoding as the graph's final tonemap.
vec3 Aces(vec3 value) {
	return clamp(
		(value * (2.51 * value + 0.03)) / (value * (2.43 * value + 0.59) + 0.14),
		0.0,
		1.0
	);
}

vec3 Encode(vec3 lit) {
	if (lighting.Mirror.z < 0.5) {
		return lit;
	}
	return pow(Aces(max(lit, vec3(0.0))), vec3(1.0 / 2.2));
}

float FogFactor() {
	return FogShare(lighting.Fog.xy, distance(inWorldPosition, lighting.Eye.xyz));
}

#include "surface-effect.glsl"

// How many local lights one draw may be affected by.
//
// **Sixteen, and it is a forward renderer's simplest form**, which is what
// `RENDER_PIPELINE.md` puts a clustered pass at v0.11 to replace. Every fragment
// tests every light in the buffer, so this is a cost paid per pixel per light
// whether the light reaches it or not - the range check below is a branch, not a
// skip, because the loop bound is uniform.
//
// Sixteen because a room has a handful of lamps and because a fourth `vec4` per
// light would put the buffer past what some drivers keep in fast memory.
//
// **The number is not spelled here.** The build passes `-DMAX_LIGHTS` read out
// of `render::MAX_SCENE_LIGHTS`, which sizes `LightUniforms` on the C++ side -
// so the array below and the buffer it is fed from cannot disagree. A cap
// smaller than the uniform silently ignores the tail of the set; a larger one
// reads past it. Both look like "that lamp does not work", which is why this is
// arranged so neither can happen rather than checked afterwards.
//
// The fallback is for compiling this file by hand, and is never what the build
// uses.
#ifndef MAX_LIGHTS
	#define MAX_LIGHTS 16
#endif

// The point, spot and surface lights near this draw.
//
// **A second uniform buffer pushed once per pass rather than fields on
// `Lighting`, which is pushed per draw.** `Lighting` carries the submesh's base
// colour and the surface flags, so it changes every draw call; the light set does
// not change within a frame. Folding them together would mean re-uploading 768
// bytes of light data on every one of a scene's draw calls to say the same thing.
layout(set = 3, binding = 1) uniform Lights {
	// xyz: where it is, in world space. w: how far it reaches, in metres.
	vec4 Position[MAX_LIGHTS];

	// rgb: colour times brightness. w: 1 where the lamp has a shadow of its own, which only
	// the deferred passes have.
	vec4 Colour[MAX_LIGHTS];

	// xyz: which way a spot points. w: the cosine of its half-angle, or -1 for a
	// point light - **a cosine rather than the angle**, because the test is a dot
	// product and converting per fragment per light would be sixteen `acos` calls
	// a pixel.
	vec4 Direction[MAX_LIGHTS];

	// x: how many of the arrays are in use. The rest is named so the struct's
	// size is stated rather than implied.
	vec4 Count;
} lights;


#include "highlight.glsl"
#include "light-scatter.glsl"
#define scatterMap refractionImage
#include "scatter-surface.glsl"
#undef scatterMap

// What the local lights add at this fragment, off its matte and its shiny layer. `base` is
// what it reflects head on.
//
// **Added to the directional term rather than replacing it**, so a scene with no
// lamps in it looks exactly as it did before v0.10 - which is the property that
// makes this safe to turn on for every existing world.
vec3 LocalLight(
	vec3 normal, vec3 view, vec3 albedo, vec3 base, float roughness, float metalness, SurfaceScatter scatter
) {
	vec3 total = vec3(0.0);
	int count = int(lights.Count.x);

	for (int index = 0; index < MAX_LIGHTS; index++) {
		if (index >= count) {
			break;
		}

		vec3 offset = lights.Position[index].xyz - inWorldPosition;
		float range = lights.Position[index].w;
		float distance = length(offset);
		if (distance > range || range <= 0.0) {
			continue;
		}

		vec3 toLight = offset / max(distance, 1e-4);
		float lambert = max(dot(normal, toLight), 0.0);
		if (lambert <= 0.0 && scatter.Bleed <= 0.0) {
			continue;
		}

		// **Inverse-square, windowed to reach zero at the range.** A bare inverse
		// square never reaches zero, so a light would pop off at its cutoff; the
		// squared window is the standard fix and costs two multiplies.
		float ratio = distance / range;
		float window = max(1.0 - ratio * ratio, 0.0);
		float falloff = window * window / (1.0 + distance * distance);

		// A cone, when the light has one. `-1` never clips, which is what a point
		// light stores rather than needing a branch of its own.
		float cosine = lights.Direction[index].w;
		if (cosine > -1.0) {
			float aligned = dot(-toLight, normalize(lights.Direction[index].xyz));
			if (aligned < cosine) {
				continue;
			}
			// Softened over the outer tenth of the cone, so the edge is not a
			// hard-cut circle.
			falloff *= smoothstep(cosine, mix(cosine, 1.0, 0.1), aligned);
		}

		LampLight lamp = LightFromLamp(
			normal, view, toLight, distance, abs(lights.Colour[index].w), lights.Colour[index].rgb * falloff, albedo, base,
			roughness, metalness, 0.0
		);
		total += lamp.Matte + lamp.Shine;
		if (Scatters(scatter))
			total += lights.Colour[index].rgb * falloff *
				LampScatter(scatter, normal, view, toLight, albedo, metalness, roughness);
	}

	return total;
}

// How much light reaches this fragment, 0 fully shadowed to 1 fully lit.
float ShadowFactor(vec3 normal, vec3 toLight) {
	if (lighting.Flags.x < 0.5) {
		return 1.0;
	}
	vec3 projected = inLightPosition.xyz / inLightPosition.w;
	// Outside the map is lit: past its edge the light was never fitted to anything. With
	// a far cascade live, `SunCascade` answers out there instead.
	float lit = 1.0, texel = lighting.Flags.y;
	if (!OutsideShadowMap(projected))
		lit = SunTexelsBlended(shadowMap, vec4(1.0, 1.0, 0.0, 0.0), SunReceiver(toLight, projected, normal, texel),
			SunFacing(toLight, normal), texel);
	return SunCascade(lit, projected, inWorldPosition, normal);
}

// What the sun adds by scattering, for each light of white. `shadow` is what `ShadowFactor` says.
vec3 SunScatter(
	SurfaceScatter scatter, vec3 normal, vec3 view, vec3 toLight, vec3 albedo, float metalness, float roughness,
	float shadow
) {
	float through = scatter.Bleed > 0.0 ? 1.0 : 0.0;
	if (through > 0.0 && lighting.Flags.x > 0.5) {
		// The map's depth in metres, from how both change over the pixel. Along the sun both do
		// most where it only grazes, which is where this counts.
		vec3 projected = inLightPosition.xyz / inLightPosition.w;
		vec2 deeper = vec2(dFdx(projected.z), dFdy(projected.z));
		vec2 metres = vec2(dot(dFdx(inWorldPosition), toLight), dot(dFdy(inWorldPosition), toLight));
		through = ScatterThrough(
			scatter.Bleed, SunBuried(shadowMap, projected, length(deeper) / max(length(metres), 1e-6), lighting.Flags.y)
		);
	}
	return SunScatterSeen(scatter, normal, view, toLight, albedo, metalness, roughness, shadow, through);
}

mat3 CotangentFrame(vec3 normal, vec3 position, vec2 uv) {
	vec3 positionX = dFdx(position);
	vec3 positionY = dFdy(position);
	vec2 uvX = dFdx(uv);
	vec2 uvY = dFdy(uv);
	vec3 tangent = positionX * uvY.y - positionY * uvX.y;
	vec3 bitangent = -positionX * uvY.x + positionY * uvX.x;
	// Both are metres times UV across one pixel, squared: far under a millionth close by. Only zero is kept out.
	float scale = inversesqrt(max(max(dot(tangent, tangent), dot(bitangent, bitangent)), 1e-36));
	return mat3(tangent * scale, bitangent * scale, normal);
}

#ifndef AUTHORED_SURFACE
void shadeSurface() {
	const uint features = ResolvedSurfaceFeatures();
	vec3 normal = normalize(inNormal);
	vec3 toLight = -normalize(lighting.Direction.xyz);
	float lambert = max(dot(normal, toLight), 0.0);

	// **The three colour sources multiply rather than one winning.** The
	// texture is what the artist painted, the base colour is what the *material*
	// says that run is - which is the whole of an untextured import - and the
	// instance tint is what the scene says this copy of it is. A pipeline that
	// let any of them replace the others would lose a different thing in each
	// of the three cases.
	// **`fract` before the cell transform, so a tiled coordinate stays inside its
	// cell.** An imported mesh's UVs routinely run past one and the sampler
	// repeats them, which is right for a whole sheet and catastrophic for a cell:
	// without this a coordinate of 1.2 would land two cells further along and a
	// GIF on a tiled surface would show several frames at once.
	if (OutsideUdimTile(inTexCoord, lighting.Flipbook.w)) discard;
	if (RevealHides(inAppearance)) discard;
	vec2 localUv = fract(inTexCoord);
	vec2 cellUv = localUv * lighting.Flipbook.x + lighting.Flipbook.yz;
	if ((features & FEATURE_DISPLACEMENT) != 0u && lighting.Surface.z > 0.5) {
		mat3 tangentFrame = CotangentFrame(normal, inWorldPosition, cellUv);
		vec3 tangentEye = transpose(tangentFrame) * normalize(lighting.Eye.xyz - inWorldPosition);
		float height = lighting.MaterialExtra.y > 0.5 && lighting.PackedPbrChannels.z < 4.0
			? PackedPbrValue(cellUv, lighting.PackedPbrChannels.z) - 0.5
			: texture(heightMap, cellUv).r - 0.5;
		float grazing = max(abs(tangentEye.z), 0.2);
		localUv = fract(localUv - tangentEye.xy * (height * lighting.Surface.w / grazing));
		cellUv = localUv * lighting.Flipbook.x + lighting.Flipbook.yz;
	}
	if (lighting.Material.x > 0.5) {
		vec3 mappedNormal = texture(normalMap, cellUv).xyz * 2.0 - 1.0;
		normal = normalize(CotangentFrame(normal, inWorldPosition, cellUv) * mappedNormal);
		toLight = -normalize(lighting.Direction.xyz);
		lambert = max(dot(normal, toLight), 0.0);
	}

	vec4 sampled = lighting.Surface.x > 0.5 ? texture(colourMap, cellUv) : vec4(1.0);
	float roughness = lighting.Material.y > 0.5 ? texture(roughnessMap, cellUv).r : 0.65;
	roughness = clamp(roughness, 0.045, 1.0);
	float occlusion = lighting.Material.z > 0.5 ? texture(occlusionMap, cellUv).r : 1.0;
	// Emissive tint and strength are authored independently of an optional map.
	// A missing map therefore leaves their constant radiance intact instead of
	// turning the surface black.
	vec3 emissive = (features & FEATURE_EMISSION) != 0u
		? inEmission.rgb * inEmission.a *
			(lighting.Material.w > 0.5 ? texture(emissiveMap, cellUv).rgb : vec3(1.0))
		: vec3(0.0);
	float metalness = lighting.MaterialExtra.x > 0.5 ? texture(metalnessMap, cellUv).r : 0.0;
	if (lighting.MaterialExtra.y > 0.5) {
		if (lighting.PackedPbrChannels.x < 4.0) roughness = PackedPbrValue(cellUv, lighting.PackedPbrChannels.x);
		if (lighting.PackedPbrChannels.y < 4.0) occlusion = PackedPbrValue(cellUv, lighting.PackedPbrChannels.y);
		if (lighting.PackedPbrChannels.w < 4.0) metalness = PackedPbrValue(cellUv, lighting.PackedPbrChannels.w);
	}
	metalness = clamp(metalness, 0.0, 1.0);

	// Cut-out before anything else is computed. A hair card is authored as a
	// plane with a mask, and discarding is what keeps it opaque and out of the
	// sorted pass - see `scene::AlphaMode`.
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

	// Ambient is unshadowed and direct light is not, which is what makes a
	// shadow dark rather than black.
	// **The darker of the two, never the sum.** The world's map says what this
	// room's own geometry blocks and a beam says what the room through a hole
	// blocks; light that fails either test does not arrive.
	float shadow = ShadowFactor(normal, toLight);
	vec3 viewDirection = normalize(lighting.Eye.xyz - inWorldPosition);
	vec3 halfway = normalize(viewDirection + toLight);
	vec3 baseReflectance = mix(vec3(0.04), albedo, metalness) * clamp(lighting.MaterialExtra.z, 0.0, 1.0);
	vec3 fresnel = FresnelSchlick(max(dot(halfway, viewDirection), 0.0), baseReflectance);
	vec3 specular = fresnel * SunHighlight(normal, viewDirection, toLight, roughness, lighting.Direct.rgb);
	vec3 diffuse = albedo * (1.0 - fresnel) * (1.0 - metalness);
	vec3 ambientAlbedo = mix(albedo, baseReflectance, metalness);
	// The outdoor term follows the final material normal. Computing it before
	// the normal map made raised detail receive the sky light of the flat mesh.
	vec3 throughAir = SunThroughAir(inWorldPosition);
	vec3 around = LightAround(normal, inWorldPosition, lighting.OutdoorAmbient.rgb, lighting.Direct.rgb * throughAir);
	vec3 ambient = ambientAlbedo * (lighting.Ambient.rgb + around * CrownSky(inWorldPosition)) * occlusion;
	vec3 arriving = WeatherShadowFactor(inWorldPosition) * throughAir;
	vec3 direct = (diffuse * lambert * lighting.Direct.rgb + specular) * shadow * arriving;
	SurfaceScatter scatter = MaterialScatter(cellUv);
	vec3 lit = ambient + direct +
		LocalLight(normal, viewDirection, albedo, baseReflectance, roughness, metalness, scatter) + emissive;
	if (Scatters(scatter))
		lit += SunScatter(scatter, normal, viewDirection, toLight, albedo, metalness, roughness, shadow) *
			lighting.Direct.rgb * arriving;
	lit = ThroughAir(mix(lit, lighting.FogColour.rgb, FogFactor()), inWorldPosition);
	// The surface's own grade. A pane's image keeps the camera's effect below.
	lit = ContentGrade(lit, CapturePixel(gl_FragCoord.xy, lighting.Mirror.w), ContentEffectOf(inAppearance), lighting.Mirror.y);

	// **A portal pane reads the sub-render by screen position**, which is the
	// whole of CodeParade's `portal.frag` and the reason the recursive pass can
	// be pixel-exact where the surface path cannot. The sub-view is rendered
	// with the screen's own projection into a target the size of this
	// attachment, so this fragment's own position in the target *is* the texel
	// it wants - one texel per pixel at every distance, with nothing fitted and
	// nothing to go coarse when you walk into the hole.
	//
	// `gl_FragCoord.xy` is already in the target's pixels and already points the
	// way `v` does, so there is no flip here and no `w` divide: the demo's
	// `gl_Position.xy / w` is the same quantity arrived at through a varying,
	// which this pipeline does not need because the rasteriser hands it over.
	//
	// **Never rejected for being outside 0..1**, unlike the mirror below. It
	// cannot be - the target covers the same rectangle as the frame this
	// fragment is in - and a bounds test would only be a way to fail on a
	// rounding error at the very edge of the pane.
	// **The end of the chain, which is a shade and not a wall.** A hole at the
	// deepest level the recursion goes to has no sub-render to sample, and
	// drawing its own lit material there puts a grey slab at the end of a
	// corridor of holes - the one thing a corridor of holes must not look like.
	// The ambient is the far room's own unlit tone, so the chain fades into it
	// rather than stopping against something.
	if (lighting.Flags.z > 2.5 && lighting.Flags.z < 3.5) {
		outColour = vec4(Encode(lighting.Ambient.rgb), max(alpha, lighting.Flags.w));
		return;
	}

	// **Both faces and neither rim.** A hole is a hole from either side - the
	// warp already answers which - so the test is on the axis rather than on the
	// sign, and a face square to the pane's own normal shows the picture while
	// one across it does not. A zero normal is every draw that is not a portal
	// pane, and it accepts everything.
	const bool onPane = dot(lighting.PaneNormal.xyz, lighting.PaneNormal.xyz) <= 0.0 ||
		abs(dot(normalize(inNormal), lighting.PaneNormal.xyz)) > 0.5;

	if (lighting.Flags.z > 3.5 && onPane) {
		if (inSurfacePosition.w > 0.0) {
			vec2 projected = inSurfacePosition.xy / inSurfacePosition.w;
			vec2 uv = vec2(projected.x * 0.5 + 0.5, 0.5 - projected.y * 0.5);
			if (all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0)))) {
				vec3 image = texture(surfaceMap, uv).rgb;
				outColour = vec4(Encode(mix(lit, image, lighting.Flags.w)), max(alpha, lighting.Flags.w));
				return;
			}
		}
		outColour = vec4(Encode(lighting.Ambient.rgb), max(alpha, lighting.Flags.w));
		return;
	}

	if (lighting.Flags.z > 1.5 && lighting.Flags.z < 2.5 && onPane) {
		vec2 portalUv = CapturePixel(gl_FragCoord.xy, lighting.Mirror.w) / vec2(textureSize(surfaceMap, 0));

		// **Untinted, unlike the mirror below, because a hole is not glass.**
		// A coloured mirror is a real thing and multiplying its image by the
		// pane's own colour is how it is authored; a portal showing the room
		// beyond dimmed by whatever grey the pane happens to be is a trap every
		// scene walks into, because a pane is grey by default and forty-five per
		// cent of the far room's light disappears without anything saying so.
		// What you see through a hole is what is there. `ImageTransparency` is
		// still how a pane is faded towards its own material.
		vec3 image = texture(surfaceMap, portalUv).rgb;

		float imageAlpha = lighting.Flags.w;
		outColour = vec4(Encode(mix(lit, image, imageAlpha)), max(alpha, imageAlpha));
		return;
	}

	// **The surface texture, projected from the camera that rendered it.** A
	// planar projection is exactly right for a flat mirror and exactly wrong
	// for anything else, which is why this is a mirror feature rather than a
	// general one - see `SurfaceCamera` on the C++ side.
	if (lighting.Flags.z > 0.5 && lighting.Flags.z < 1.5) {
		vec3 surface = inSurfacePosition.xyz / max(inSurfacePosition.w, 1e-6);

		// Y flipped for the reason the shadow lookup gives. This one is visible
		// rather than subtle: the mirror showed the world upside down.
		vec2 surfaceUv = vec2(surface.x * 0.5 + 0.5, 0.5 - surface.y * 0.5);

		if (surfaceUv.x >= 0.0 && surfaceUv.x <= 1.0 && surfaceUv.y >= 0.0 && surfaceUv.y <= 1.0) {
			// **The effect gets the coordinate before the fetch and the colour
			// after it.** A swirl moves texels and the three sensors grade
			// them, and doing either at the other's moment is doing it to the
			// wrong thing.
			const float effect = lighting.Mirror.x;
			const float seconds = lighting.Mirror.y;

			// Tinted rather than replaced, so a coloured mirror is possible and
			// a white one is unchanged.
			//
			// A mirror is not lit by the scene: what it shows is already lit.
			vec3 image =
				texture(surfaceMap, SurfaceMapUv(MirrorLookup(surfaceUv, effect, seconds))).rgb * inColour.rgb;
			if (effect > 0.5) {
				image = MirrorGrade(image, surfaceUv, effect, seconds);
			}

			float imageAlpha = lighting.Flags.w;

			// Preserve the image opacity independently from the pane transparency.
			outColour = vec4(Encode(mix(lit, image, imageAlpha)), max(alpha, imageAlpha));
			return;
		}
	}

	const float transmission = clamp(lighting.MaterialExtra.w, 0.0, 1.0);
	if (transmission <= 0.0) {
		outColour = vec4(Encode(lit), alpha);
		return;
	}

	// Rays found all that is seen at this glass and through it. Right at its edge they may
	// have missed what the rasteriser hit, and the pixels beside know.
	if (lighting.Transmission.z > 1.5) {
		ivec2 size = textureSize(refractionGuardImage, 0);
		ivec2 at = ivec2(CapturePixel(gl_FragCoord.xy, lighting.Mirror.w));
		vec4 traced = texelFetch(refractionGuardImage, clamp(at, ivec2(0), size - 1), 0);
		if (traced.a <= 0.0) {
			traced = vec4(0.0);
			for (int index = 0; index < 9; ++index)
				traced += texelFetch(refractionGuardImage, clamp(at + ivec2(index % 3, index / 3) - 1, ivec2(0), size - 1), 0);
			traced.rgb /= max(traced.a, 1.0);
		}
		if (traced.a > 0.0) {
			vec3 seen = mix(traced.rgb, lighting.FogColour.rgb, FogFactor());
			seen = ContentGrade(seen, CapturePixel(gl_FragCoord.xy, lighting.Mirror.w), ContentEffectOf(inAppearance), lighting.Mirror.y);
			outColour = vec4(Encode(seen), 1.0);
			return;
		}
	}

	// With no image to bend, as in a mirror or a view that refuses refraction, the same
	// share of what is behind comes through by blending.
	if (lighting.Transmission.w > 0.5) {
		outColour = vec4(Encode(lit), 1.0 - transmission);
		return;
	}

	// Glass bends the picture by how its surface leans away from the eye where it is curved, and by
	// what a normal map adds where it is flat: a pane sends light on the way it came. A thick one
	// also moves the picture aside, by the difference between refracted and straight travel through
	// it, none at an IOR of 1. Screen derivatives turn that from metres into pixels.
	float ior = clamp(lighting.Transmission.x, 1.0, 3.0);
	float thickness = max(lighting.Transmission.y, 0.0);
	float refractionScale = (1.0 - 1.0 / ior) * 0.08;
	vec2 sourceSize = vec2(textureSize(refractionImage, 0));
	vec2 screenUv = CapturePixel(gl_FragCoord.xy, lighting.Mirror.w) / max(sourceSize, vec2(1.0));
	vec3 incident = normalize(inWorldPosition - lighting.Eye.xyz);
	vec3 horizontal = dFdx(inWorldPosition);
	vec3 vertical = dFdy(inWorldPosition);
	bool curved = dot(fwidth(inNormal), vec3(1.0)) > 1e-4;
	vec3 lean = curved ? normal : normal - normalize(inNormal);
	vec3 right = normalize(horizontal - incident * dot(horizontal, incident));
	vec3 up = -normalize(vertical - incident * dot(vertical, incident));
	vec2 offset = vec2(dot(lean, right), dot(lean, up)) *
		(refractionScale * transmission / max(abs(dot(normal, incident)), 0.2));
	if (thickness > 0.0) {
		vec3 facing = dot(incident, normal) < 0.0 ? normal : -normal;
		vec3 ray = refract(incident, facing, 1.0 / ior);
		vec3 travel = thickness * (
			ray / max(-dot(ray, facing), 0.05) -
			incident / max(-dot(incident, facing), 0.05)
		);
		vec2 pixels = vec2(
			dot(travel, horizontal) / max(dot(horizontal, horizontal), 1e-6),
			dot(travel, vertical) / max(dot(vertical, vertical), 1e-6)
		);
		offset += pixels / max(sourceSize, vec2(1.0));
	}
	vec2 refractedUv = screenUv + offset;
	vec3 refracted;
	if (all(greaterThanEqual(refractedUv, vec2(0.0))) &&
		all(lessThanEqual(refractedUv, vec2(1.0)))) {
		refracted = texture(refractionImage, refractedUv).rgb;
	} else if (lighting.Transmission.z > 0.5 && lighting.Transmission.z < 1.5) {
		vec2 guardSize = vec2(textureSize(refractionGuardImage, 0));
		vec2 scale = sourceSize / max(guardSize, vec2(1.0));
		vec2 guardUv = 0.5 * (vec2(1.0) - scale) + refractedUv * scale;
		refracted = texture(refractionGuardImage, clamp(guardUv, vec2(0.0), vec2(1.0))).rgb;
	} else {
		refracted = texture(refractionImage, clamp(refractedUv, vec2(0.0), vec2(1.0))).rgb;
	}
	// All clear things on this look colour what is behind them. Where they were not added up this
	// one does alone, and once. Blending has one share for all colours, so the branch above does not.
	// White comes over a triangle as a hair less, and white glass takes nothing.
	vec3 leaves = lighting.Transmission.w > 0.1 ? inColour.rgb * inSurfaceColour : albedo;
	leaves = min(leaves * 1.0001, vec3(1.0));
#ifndef WEATHER_LAYER_BOUNDS
	if (lighting.Transmission.w < -0.5)
		leaves = exp(-max(texelFetch(clearTakesImage, ivec2(gl_FragCoord.xy), 0).rgb, vec3(0.0)));
#endif
	// What haze adds before the glass is in the picture behind it already, and has no colour of it.
	vec3 before = lighting.FogColour.rgb * FogFactor();
#ifndef WEATHER_LAYER_BOUNDS
	if (lighting.Transmission.w < -1.5) {
		vec4 haze = texture(hazeBeforeImage, (0.5 * gl_FragCoord.xy + 0.25) / vec2(textureSize(hazeBeforeImage, 0)));
		before = haze.rgb + before * haze.a;
	}
#endif
	vec3 transmitted = mix(lit, refracted * leaves + before * (vec3(1.0) - leaves), transmission);
	// Transmission is optical coverage, not a second alpha blend over the same
	// source. The material owns this pixel, and the factor already selected the
	// lit and refracted energy above. A second blend would apply transmission
	// twice and make a 0.2 glass surface nearly disappear.
	outColour = vec4(Encode(transmitted), 1.0);
}
#endif
