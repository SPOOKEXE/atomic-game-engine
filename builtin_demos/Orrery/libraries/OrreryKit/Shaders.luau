--!strict
-- The surface shaders of the demo. `Looks` puts one into the world when the first part wears it.
--
-- It is night: what a surface mirrors is faint, so metal and eyes get a small sky of their own to mirror, scaled by the
-- ambient light, and cloth, skin and hair a soft light past the edge of shade.

local Shaders: { [string]: string } = {}

local COMMON = [[
#include "engine/look"

vec3 NightAir() { return lighting.Ambient.rgb + 0.6 * lighting.OutdoorAmbient.rgb; }

// What a mirror shows of the night: a pale band at the edge of the world, stars' haze above, stone below.
vec3 NightRoom(vec3 way) {
	float up = way.y;
	vec3 sky = mix(vec3(0.75, 0.95, 1.35), vec3(0.16, 0.24, 0.55), smoothstep(0.0, 0.55, up));
	sky += vec3(0.5, 1.7, 1.2) * smoothstep(0.35, 0.8, sin(atan(way.x, way.z) * 3.0 + up * 5.0)) * smoothstep(0.05, 0.3, up) * smoothstep(0.8, 0.4, up) * 0.6;
	return mix(vec3(0.05, 0.06, 0.09), sky, smoothstep(-0.12, 0.04, up)) * NightAir() * 3.0;
}
]]

-- Skin: light creeps red past the edge of shade, two highlights, a thin rim.
Shaders.Skin = COMMON .. [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	o.Roughness = 0.5;
	DefaultSurface(i, o);
	o.Roughness = clamp(o.Roughness, 0.3, 0.8);
	float edge = pow(1.0 - clamp(dot(o.Normal, i.View), 0.0, 1.0), 3.0);
	o.Emissive += (o.Albedo * vec3(0.95, 0.62, 0.52) * 0.55 + vec3(0.35, 0.5, 0.8) * edge * 0.35) * NightAir();
	o.Specular = 0.6;
}

vec3 Light(SurfaceOutput s, LightSample l) {
	vec3 view = normalize(lighting.Eye.xyz - inWorldPosition);
	float bare = dot(s.Normal, l.Direction);
	vec3 soft = clamp((bare + vec3(0.42, 0.16, 0.10)) / (1.0 + vec3(0.42, 0.16, 0.10)), 0.0, 1.0);
	vec3 shadow = mix(vec3(l.Shadow), sqrt(vec3(l.Shadow)), vec3(1.0, 0.25, 0.1));
	float shine = BrdfGgx(s.Normal, view, l.Direction, s.Roughness) * 0.035 + BrdfGgx(s.Normal, view, l.Direction, 0.3) * 0.012;
	return (s.Albedo * soft * shadow + vec3(min(shine, 2.0)) * l.Shadow * step(0.0, bare)) * l.Colour;
}
]]

-- Wet eyes with a point of light that is always there.
Shaders.Eyes = COMMON .. [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	DefaultSurface(i, o);
	o.Roughness = 0.07;
	float facing = clamp(dot(i.Normal, i.View), 0.0, 1.0);
	vec3 back = reflect(-i.View, i.Normal);
	o.Emissive += NightRoom(back) * (0.05 + 0.95 * pow(1.0 - facing, 5.0)) + o.Albedo * NightAir() * 0.8;
	o.Emissive += vec3(0.9, 0.95, 1.0) * smoothstep(0.988, 0.995, dot(i.Normal, normalize(i.View + vec3(-0.12, 0.42, 0.10)))) * 0.8;
}
]]

-- White hair: two bands of shine that sit apart, and light that comes through it from behind.
Shaders.Hair = COMMON .. [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 facing = dot(i.Normal, i.View) < 0.0 ? -i.Normal : i.Normal;
	i.Normal = facing;
	o.Normal = facing;
	DefaultSurface(i, o);
	vec3 fall = vec3(0.0, -1.0, 0.0) + facing * facing.y;
	fall = normalize(mix(CotangentFrame(facing, i.WorldPosition, i.MeshUV)[1], fall, smoothstep(0.15, 0.45, length(fall))) + 1e-4);
	float strand = dot(o.Albedo, vec3(0.33));
	o.Custom[0] = vec4(normalize(fall + facing * (strand - 0.55) * 0.5), strand);
	float edge = pow(1.0 - clamp(dot(facing, i.View), 0.0, 1.0), 2.5);
	o.Emissive += o.Albedo * NightAir() * (0.55 + 1.2 * edge);
	o.Roughness = 0.5;
}

vec3 Light(SurfaceOutput s, LightSample l) {
	vec3 view = normalize(lighting.Eye.xyz - inWorldPosition);
	vec3 along = s.Custom[0].xyz;
	float bare = dot(s.Normal, l.Direction);
	float wrap = clamp((bare + 0.45) / 1.45, 0.0, 1.0);
	float through = pow(max(dot(view, -l.Direction), 0.0), 4.0) * 0.6;
	float lit = smoothstep(-0.3, 0.3, bare);
	float first = BrdfStrand(normalize(along - s.Normal * 0.10), view, l.Direction, 90.0) * 0.30;
	float second = BrdfStrand(normalize(along + s.Normal * 0.12), view, l.Direction, 24.0) * 0.28;
	return (s.Albedo * (wrap * 0.8 + through) + (vec3(first) + second * s.Albedo) * lit * (0.4 + 0.9 * s.Custom[0].w)) * l.Colour * l.Shadow;
}
]]

local FELT = [[
vec3 Light(SurfaceOutput s, LightSample l) {
	vec3 view = normalize(lighting.Eye.xyz - inWorldPosition);
	float bare = dot(s.Normal, l.Direction);
	float wrap = clamp((bare + 0.2) / 1.2, 0.0, 1.0);
	float nap = pow(1.0 - clamp(dot(s.Normal, view), 0.0, 1.0), 3.0) * s.Custom[0].x;
	float shine = min(BrdfGgx(s.Normal, view, l.Direction, max(s.Roughness, 0.3)), 6.0) * s.Custom[0].y;
	return (s.Albedo * (wrap + nap * 3.0) + (nap * 0.05 + shine) * vec3(1.0)) * l.Colour * l.Shadow;
}
]]

-- Dyed wool. Its pattern goes away before its threads are finer than a pixel.
Shaders.Wool = COMMON .. [[
#pragma parameter vec3 dye = 0.02, 0.03, 0.1
#pragma parameter float fuzz = 0.5

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	DefaultSurface(i, o);
	float worn = LookFbm(vec3(i.MeshUV * 14.0, 3.0));
	o.Albedo = dye * (0.72 + 0.56 * worn);
	o.Roughness = 0.9;
	o.Custom[0].x = fuzz;
	o.Custom[0].y = 0.01;
	float edge = pow(1.0 - clamp(dot(o.Normal, i.View), 0.0, 1.0), 3.0);
	o.Emissive += (o.Albedo * (0.6 + 2.0 * edge * fuzz) + 0.02 * edge) * NightAir();
}
]] .. FELT

-- The skirts of the coat: the same wool with a star chart in silver thread, which shines when she casts.
Shaders.Skirt = COMMON .. [[
#pragma parameter float power = 0.15
#pragma texture threadMap
#pragma parameter vec3 light = 0.35, 0.62, 1.0

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	DefaultSurface(i, o);
	float thread = texture(threadMap, i.UV).r;
	o.Albedo *= mix(0.62, 1.0, thread);
	o.Custom[0].x = 0.5 * (1.0 - thread);
	o.Custom[0].y = 0.01 + 0.10 * thread;
	o.Roughness = mix(0.9, 0.45, thread);
	float edge = pow(1.0 - clamp(dot(o.Normal, i.View), 0.0, 1.0), 3.0);
	o.Emissive += o.Albedo * (0.6 + edge) * NightAir();
	o.Emissive += light * thread * power * (0.75 + 0.25 * sin(i.Time * 3.0 + i.UV.x * 40.0));
}
]] .. FELT

-- Leather, wood and stones that need no more than a roughness.
Shaders.Plain = COMMON .. [[
#pragma parameter float rough = 0.6

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	DefaultSurface(i, o);
	o.Roughness = rough;
	float edge = pow(1.0 - clamp(dot(o.Normal, i.View), 0.0, 1.0), 5.0);
	o.Emissive += NightRoom(reflect(-i.View, o.Normal)) * (0.03 + 0.5 * edge) * (1.0 - rough) + o.Albedo * NightAir() * 0.4;
}
]]

-- Silver and brass: they mirror the small sky.
Shaders.Metal = COMMON .. [[
#pragma parameter float dirt = 0.2
#pragma parameter float rough = 0.3

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	DefaultSurface(i, o);
	float worn = LookFbm(i.WorldPosition * 6.0);
	o.Metalness = 1.0;
	o.Roughness = clamp(rough + (worn - 0.5) * 0.3, 0.12, 1.0);
	float facing = clamp(dot(o.Normal, i.View), 0.0, 1.0);
	o.Emissive += NightRoom(reflect(-i.View, o.Normal)) * mix(o.Albedo, vec3(1.0), pow(1.0 - facing, 5.0)) * (1.0 - o.Roughness * 0.6);
	o.Albedo *= 1.0 - dirt * smoothstep(0.45, 0.8, worn);
}
]]

return Shaders
