// How a plant is lit in a picture that has no G-buffer: a mirror, a doorway or the mouth of
// a wormhole. It is what the deferred passes do with what `WriteFoliage` writes, by the
// light of `picture-lighting.glsl`. Its mesh and its impostor share it.
//
// Before this, define what `picture-lighting.glsl` asks for.
#include "picture-lighting.glsl"
#include "surface-planes.glsl"

layout(location = 0) out vec4 outColour;

// @param open    How much of the sky the rest of its plant leaves for it.
// @param shaded  The share of the sun the rest of its plant takes.
// @param through The share of light that passes through it from behind.
void ShowPlant(vec3 world, vec3 albedo, vec3 normal, float roughness, float open, float shaded, float through) {
	vec3 toSun = -normalize(pass.Direction.xyz), toEye = pass.Eye.xyz - world;
	float away = max(length(toEye), 1e-4);
	toEye /= away;
	roughness = clamp(roughness, 0.045, 1.0);
	vec3 halfway = normalize(toEye + toSun);
	float slant = max(dot(halfway, toEye), 0.0);
	vec3 fresnel = through > 0.0 ? LeavesFresnel(slant, vec3(0.02), roughness) : FresnelSchlick(slant, vec3(0.02));
	vec3 diffuse = albedo * (1.0 - fresnel);
	float passed = SurfaceTransmission(through > 0.0 ? 2.0 / 3.0 : 1.0, through, normal, toEye, toSun);
	vec3 direct = (diffuse * max(dot(normal, toSun), 0.0) + albedo * passed) * pass.Direct.rgb +
		fresnel * (through > 0.0
			? LeavesMirror(dot(normal, toEye), dot(normal, toSun)) * pass.Direct.rgb
			: SunHighlight(normal, toEye, toSun, roughness, pass.Direct.rgb));
	vec3 throughAir = SunThroughAir(world);
	direct *= min(PictureSun(world, normal), 1.0 - shaded) * PictureHollows(normal, open) * WeatherShadowFactor(world) * throughAir;
	vec3 around = LightAround(normal, world, pass.OutdoorAmbient.rgb, pass.Direct.rgb * throughAir) *
		(through > 0.0 ? CrownSkyOnLeaf(world, open) : CrownSky(world));
	vec3 lit = albedo * (pass.Ambient.rgb + around) * open + direct +
		PictureLamps(world, normal, toEye, albedo, vec3(0.02), roughness, 0.0, through > 0.0 ? 1.0 : 0.0);
	outColour = vec4(ThroughAir(mix(lit, pass.FogColour.rgb, PictureFog(away)), world), 1.0);
}
