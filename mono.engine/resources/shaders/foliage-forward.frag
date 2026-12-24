#version 450
#extension GL_GOOGLE_include_directive : require

// Lights a plant where it is drawn, for the pictures that have no G-buffer:
// mirrors, doorways and wormholes. It is the deferred passes' shading with the
// forward passes' own lights and shadows.
//
// `FoliageDevice::DrawPicture` puts the plant's own values in fields the shading
// include does not read by itself: whether `colourMap` is its texture in
// Surface.x, the alpha below which there is a hole in Surface.y, roughness in
// Transmission.x and the light a leaf lets through in Transmission.y.
#include "surface-shading.glsl"
#include "surface-planes.glsl"
#include "foliage-coverage.glsl"

void main() {
	if (FoliageFaded(inAppearance)) discard;
	vec4 texel = lighting.Surface.x > 0.5 ? texture(colourMap, inTexCoord) : vec4(1.0);
	texel.a *= FoliageAlphaGain(inTexCoord, vec2(textureSize(colourMap, 0)));
	texel *= lighting.BaseColour;
	if (texel.a < lighting.Surface.y) discard;
	vec3 albedo = texel.rgb * inColour.rgb;
	vec3 normal = normalize(inNormal);
	float roughness = clamp(lighting.Transmission.x, 0.045, 1.0);
	float through = lighting.Transmission.y * inSurfacePosition.x;

	vec3 toLight = -normalize(lighting.Direction.xyz);
	vec3 toEye = normalize(lighting.Eye.xyz - inWorldPosition);
	vec3 halfway = normalize(toEye + toLight);
	float lambert = max(dot(normal, toLight), 0.0), facing = max(dot(normal, toEye), 0.0);
	vec3 fresnel = FresnelSchlick(max(dot(halfway, toEye), 0.0), vec3(0.02));
	float specular = DistributionGGX(normal, halfway, roughness) * GeometrySchlickGGX(facing, roughness) *
		GeometrySchlickGGX(lambert, roughness) / max(4.0 * facing * lambert, 1e-4);
	vec3 diffuse = albedo * (1.0 - fresnel);
	float passed = SurfaceTransmission(through > 0.0 ? 2.0 / 3.0 : 1.0, through, normal, toEye, toLight);
	// Light through a leaf comes from its far side, so the shadow is asked there.
	float shadow = ShadowFactor(passed > 0.0 && dot(normal, toLight) < 0.0 ? -normal : normal, toLight);
	shadow = min(shadow, 1.0 - inSurfacePosition.y);
	vec3 direct = (diffuse * lambert + fresnel * specular + albedo * passed) * lighting.Direct.rgb;
	float sky = max(normal.y, 0.0) *
		(through > 0.0 ? CrownSkyOnLeaf(inWorldPosition, inColour.a) : CrownSky(inWorldPosition));
	vec3 ambient = albedo * (lighting.Ambient.rgb + lighting.OutdoorAmbient.rgb * sky) * inColour.a;
	vec3 lit = ambient + direct * shadow * WeatherShadowFactor(inWorldPosition) + diffuse * LocalLight(normal);
	outColour = vec4(Encode(mix(lit, lighting.FogColour.rgb, FogFactor())), 1.0);
}
