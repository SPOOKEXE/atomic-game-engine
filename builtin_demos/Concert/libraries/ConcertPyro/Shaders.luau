--!strict
-- The shader text of all that burns, flies and drifts. `Value` of a point is what second of its life it is in.

local Look = require(script.Parent.Parent.ConcertKit.Look)

local Shaders = {}

-- A picture of a sheet of 64, turned to the eye. A flame stands on its foot and turns about its length only.
local SHEET = Look.Eye
	.. [[
#pragma texture sheet
#pragma parameter float Stands = 0.0
#pragma parameter float Glow = 7.0
void Vertex(inout VertexInput v) {
	vec3 up = TurnToWorld(v.Rotation, vec3(0.0, 1.0, 0.0));
	vec3 sight = normalize(Eye.xyz - v.Origin);
	vec3 across = normalize(cross(up, sight) + vec3(1e-5, 0.0, 0.0));
	if (Stands < 0.5) up = normalize(cross(sight, across));
	float side = v.Random > 0.5 ? 1.0 : -1.0;
	v.Position = v.Origin + across * v.Local.x * side + up * v.Local.y;
	v.Normal = sight;
	v.Attribute[0] = vec4(v.Value * 63.0, v.Random, distance(v.Origin, Eye.xyz), 0.0);
}
vec2 Frame(vec2 at, float frame) {
	frame = clamp(floor(frame), 0.0, 63.0);
	vec2 cell = vec2(mod(frame, 8.0), floor(frame / 8.0));
	return textureLod(sheet, (cell + clamp(at, 0.006, 0.994)) / 8.0, 0.0).rg;
}
vec2 Gas(SurfaceInput i) {
	float frame = i.Attributes[0].x;
	vec2 at = vec2(i.MeshUV.x, 1.0 - i.MeshUV.y);
	return mix(Frame(at, frame), Frame(at, min(frame + 1.0, 63.0)), fract(frame));
}
]]

Shaders.Fire = SHEET
	.. [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec2 gas = Gas(i);
	float heat = gas.r * gas.r * 1.4;
	// Thin gas is deep orange, thick gas is yellow and all but white in its middle.
	vec3 light = vec3(1.0, 0.17, 0.015) * heat * 0.55 + vec3(1.0, 0.42, 0.05) * pow(heat, 2.0) * 0.75 + vec3(0.9, 0.72, 0.34) * pow(heat, 5.0) * 0.5;
	o.Albedo = vec3(0.0); o.Roughness = 1.0; o.Specular = 0.0;
	o.Alpha = clamp(gas.g * 0.8, 0.004, 1.0);
	o.Emissive = light * i.Tint.rgb * Glow / o.Alpha * min(gas.g, 0.8);
}
]]

-- Cold fog out of a nozzle, lit by the show around it.
Shaders.Smoke = SHEET
	.. [[
#pragma parameter vec4 Lit = 0.5, 0.4, 0.3, 0.4
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec2 gas = Gas(i);
	o.Albedo = vec3(0.6); o.Roughness = 1.0; o.Specular = 0.0;
	// Thin where a camera all but stands in it.
	float near = smoothstep(2.0, 9.0, i.Attributes[0].z);
	o.Alpha = clamp(gas.g * (0.08 + 0.34 * near) * smoothstep(63.0, 40.0, i.Attributes[0].x), 0.0, 1.0);
	o.Emissive = Lit.rgb * (0.35 + 0.65 * gas.r) * Lit.w;
}
]]

-- What every shower of small things shares: a mesh of loose quads whose `Attribute[0]` has four chances of each.
local MOTES = Look.Eye
	.. Look.Adds
	.. [[
float Body(SurfaceInput i) {
	vec2 at = abs(i.MeshUV - 0.5) * 2.0;
	return (1.0 - at.x * at.x) * (1.0 - at.y * at.y);
}
]]

-- A vertex shader is given the text of `Vertex` and no other function, so what it shares is put into it as macros.
-- `STREAK` draws the quad from `at` along `speed`, never thinner than a pixel, and leaves in `thin` how much of the light
-- is left then. A spark right before the camera would be a glowing card, so it fades.
local HELPERS = [[
#define CHANCE(n) fract(sin((n) * 91.3458 + 7.13) * 47453.5453)
#define GONE { v.Position = vec3(0.0, -400.0, 0.0); return; }
#define STREAK(at, speed, wide, trail) vec3 along = normalize((speed) + vec3(0.0, 1e-3, 0.0)); vec3 across = normalize(cross(along, Eye.xyz - (at)) + vec3(1e-5, 0.0, 0.0)); float shown = max(wide, distance(at, Eye.xyz) * 0.0008); vec2 corner = v.UV - 0.5; v.Position = (at) + across * corner.x * shown * 2.0 + along * corner.y * (shown * 2.0 + length(speed) * (trail)); v.Normal = normalize(Eye.xyz - (at)); float thin = min((wide) / shown * 1.6, 1.0) * smoothstep(1.5, 6.0, distance(at, Eye.xyz));
]]

-- Sparks a nozzle throws, again and again as long as it is fed. The value is the seconds since it was lit, sixteen at most.
Shaders.Sparks = MOTES
	.. [[
#pragma parameter float Up = 9.0
#pragma parameter float Side = 1.6
#pragma parameter float Life = 1.1
#pragma parameter float Hold = 1.8
#pragma parameter float Shine = 14.0
#pragma parameter float Gold = 1.0
void Vertex(inout VertexInput v) {
]]
	.. HELPERS
	.. [[
	vec4 seed = v.Attribute[0];
	float since = v.Value * 16.0;
	float life = Life * (0.55 + 0.45 * seed.y);
	float index = floor(since / life - seed.x);
	float born = (index + seed.x) * life, age = since - born;
	if (index < 0.0 || born > Hold) GONE
	float n = seed.z * 511.0 + index * 17.0 + v.Random * 97.0;
	float a = CHANCE(n) * 6.2832, r = sqrt(CHANCE(n + 1.7));
	vec3 way = vec3(cos(a) * r * Side, Up * (0.72 + 0.28 * CHANCE(n + 3.1)), sin(a) * r * Side);
	float slow = exp(-age * 1.1);
	vec3 at = v.Origin + way * (1.0 - slow) / 1.1 - vec3(0.0, 3.6 * age * age, 0.0);
	STREAK(at, way * slow - vec3(0.0, 7.2 * age, 0.0), 0.011, 0.02)
	v.Attribute[0] = vec4(1.0 - age / life, thin, 0.0, 0.0);
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	float left = i.Attributes[0].x;
	vec3 hot = mix(vec3(0.92, 0.95, 1.0), vec3(1.0, 0.72, 0.36), Gold);
	Adds(o, mix(mix(hot, vec3(1.0, 0.25, 0.04), Gold), hot, smoothstep(0.1, 0.7, left)) * Shine * Body(i) * smoothstep(0.0, 0.2, left) * i.Attributes[0].y);
}
]]

-- A rocket from the roof: it climbs for the first part of its life and bursts into a round of stars.
Shaders.Rocket = MOTES
	.. [[
#pragma parameter float Shine = 8.0
void Vertex(inout VertexInput v) {
]]
	.. HELPERS
	.. [[
	vec4 seed = v.Attribute[0];
	float since = v.Value * 8.0;
	const float CLIMB = 0.85;
	vec3 top = vec3((v.Random - 0.5) * 7.0, 27.0 + 9.0 * fract(v.Random * 7.0), -4.0);
	if (seed.w < 0.06) {
		float part = clamp(since / CLIMB - seed.x * 0.25, 0.0, 1.0);
		float rise = 1.0 - (1.0 - part) * (1.0 - part);
		if (since > CLIMB + 0.1 || part <= 0.0) GONE
		STREAK(v.Origin + top * rise, vec3(0.0, 9.0, 0.0), 0.03, 0.03)
		v.Attribute[0] = vec4(0.5, thin * (1.0 - seed.x) * 0.7, 0.0, 0.0);
		return;
	}
	float age = since - CLIMB, life = 1.3 + 1.1 * seed.y;
	if (age < 0.0 || age > life) GONE
	float y = seed.x * 2.0 - 1.0, a = seed.z * 6.2832;
	vec3 way = vec3(cos(a) * sqrt(1.0 - y * y), y, sin(a) * sqrt(1.0 - y * y)) * (17.0 + 4.0 * seed.w);
	float slow = exp(-age * 1.9);
	vec3 at = v.Origin + top + way * (1.0 - slow) / 1.9 - vec3(0.0, 2.2 * age * age, 0.0);
	STREAK(at, way * slow - vec3(0.0, 4.4 * age, 0.0), 0.05, 0.05)
	float left = 1.0 - age / life;
	v.Attribute[0] = vec4(left, thin * (0.6 + 0.4 * sin(age * 40.0 + seed.y * 60.0) * step(left, 0.5)), v.Random, 0.0);
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	float left = i.Attributes[0].x;
	vec3 hue = i.Attributes[0].z > 0.5 ? vec3(1.0, 0.62, 0.22) : vec3(1.0, 0.86, 0.66);
	Adds(o, mix(vec3(1.0, 0.22, 0.05), hue, smoothstep(0.0, 0.6, left)) * Shine * Body(i) * smoothstep(0.0, 0.35, left) * i.Attributes[0].y);
}
]]

-- Paper shot over the crowd that flutters down for a dozen seconds.
Shaders.Paper = Look.Eye
	.. [[
#pragma parameter vec4 Lit = 1.0, 0.7, 0.4, 0.5
#pragma parameter float Hold = 1.4
void Vertex(inout VertexInput v) {
]]
	.. HELPERS
	.. [[
	vec4 seed = v.Attribute[0];
	float age = v.Value * 16.0 - seed.x * Hold;
	float n = seed.z * 511.0 + v.Random * 97.0;
	if (age <= 0.0) GONE
	vec3 way = vec3((CHANCE(n) - 0.5) * 11.0, 17.0 + 9.0 * seed.y, 6.0 + 15.0 * seed.w);
	float slow = exp(-age * 1.5);
	float fall = 1.0 + 0.5 * CHANCE(n + 5.0);
	vec3 at = v.Origin + way * (1.0 - slow) / 1.5 - vec3(0.0, fall * max(age - 0.5, 0.0), 0.0);
	float w = 1.6 + 2.0 * seed.y;
	at += vec3(sin(age * w + n), 0.0, cos(age * w * 0.8 + n * 2.0)) * 0.55 * (1.0 - slow);
	float a = age * (5.0 + 6.0 * seed.w) + n, b = age * 2.3 + n * 3.0;
	vec3 one = vec3(cos(b), 0.0, sin(b)), two = vec3(-sin(b) * cos(a), sin(a), cos(b) * cos(a));
	vec2 corner = v.UV - 0.5;
	v.Position = at + one * corner.x * 0.05 + two * corner.y * 0.10;
	v.Normal = normalize(cross(one, two));
	v.Attribute[0] = vec4(CHANCE(n + 9.0), 0.0, 0.0, 0.0);
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	float hue = i.Attributes[0].x;
	o.Albedo = hue < 0.55 ? vec3(0.85, 0.52, 0.12) : hue < 0.8 ? vec3(0.8, 0.78, 0.72) : vec3(0.55, 0.05, 0.03);
	vec3 n = dot(i.Normal, i.View) < 0.0 ? -i.Normal : i.Normal;
	o.Normal = n; o.Metalness = 0.0; o.Roughness = 0.45;
	// The stage is behind it for whoever looks from the crowd, so it glows through.
	o.Emissive = o.Albedo * Lit.rgb * Lit.w * (0.25 + 0.75 * abs(n.z));
}
]]

return Shaders
