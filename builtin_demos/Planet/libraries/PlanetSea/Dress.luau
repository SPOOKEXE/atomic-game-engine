--!strict
-- What the plants of `Weeds`, the heads of `Rocks` and the patches seen from above look like. The corals have `ReefForms.Looks`.

local Look = require(script.Parent.Parent.ReefKit.Look)
local Looks = require(script.Parent.Parent.ReefForms.Looks)

local Dress = {}

-- `p` in metres, laid out from the foot of what is drawn, and another for each point of a group.
local PLACE = "vec3 p = i.Attributes[3].xyz + i.Attributes[3].w * 23.0;\n"

-- Rock that corals built: films of algae, pink crusts, and from afar the blots that its corals are. Its points stay where they
-- are: one shadow that moves has the wide maps of the sun drawn again in every frame. The group leaves out what is far off.
local ROCK = [[
#include "engine/look"
#pragma texture relief
]] .. Look.Relief .. [[
void Vertex(inout VertexInput v) {
	v.Attribute[2] = vec4(TurnToWorld(v.Rotation, vec3(0.0, 1.0, 0.0)), 0.0);
	v.Attribute[3] = vec4(TurnToWorld(v.Rotation, v.Local), v.Random);
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	]] .. PLACE .. [[
	vec3 n = normalize(i.Normal), up = i.Attributes[2].xyz, bump = vec3(0.0), fine = vec3(0.0);
	float open = i.Attributes[0].x, above = i.Attributes[0].y;
	vec2 wide = RELIEF(relief, p * 0.27, n, bump);
	vec2 close = RELIEF(relief, p * 1.15 + 0.3, n, fine);
	float height = wide.x * 0.6 + close.x * 0.4;
	float patches = LookNoise(p * 0.45), spots = LookNoise(p * 1.7 + 9.0), broad = LookNoise(p * 0.13 + 4.0);
	vec3 stone = mix(vec3(0.15, 0.115, 0.07), vec3(0.36, 0.30, 0.20), smoothstep(0.35, 0.75, height));
	stone = mix(stone, vec3(0.12, 0.14, 0.05), smoothstep(0.42, 0.7, patches) * smoothstep(0.1, 0.8, dot(n, up)) * 0.8);
	vec3 pink = mix(vec3(0.44, 0.15, 0.23), vec3(0.30, 0.12, 0.32), smoothstep(0.35, 0.65, broad));
	stone = mix(stone, pink * (0.7 + 0.6 * close.x), wide.y * smoothstep(0.35, 0.6, spots + 0.2 * (1.0 - dot(n, up))) * 0.85);
	vec3 crust = LookNoise(p * 1.1 + 40.0) > 0.5 ? vec3(0.33, 0.25, 0.09) : vec3(0.17, 0.22, 0.09);
	stone = mix(stone, crust * (0.6 + 0.8 * close.x), smoothstep(0.5, 0.62, LookNoise(p * 2.3 + 17.0)) * 0.7);
	stone = mix(stone, vec3(0.62, 0.54, 0.40), smoothstep(0.35, 0.0, above + (height - 0.5) * 0.7));
	o.Albedo = stone * i.Tint.rgb * mix(0.4, 1.0, smoothstep(0.1, 0.55, height));
	o.Normal = Bumped(n, bump + fine * 0.65, 1.0);
	o.Roughness = 0.92;
	o.Occlusion = open * mix(0.55, 1.0, smoothstep(0.15, 0.6, height));
	o.Specular = 0.2;
}
]]

-- Weed: thin leaves that the light comes through, darker at the foot, wet above the water.
local WEED = [[
#include "engine/look"
#pragma parameter float glow = 0.35
#pragma parameter float wet = 0.5
#pragma parameter vec4 tip = 0.5, 0.45, 0.15, 0.4 // colour of the ends, and how much of it there is
#pragma parameter float above = 0 // 1 for an eye over the water, which sees the ends on it wet, dark and thinner with distance
]] .. Looks.RoundCurrent .. [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	]] .. PLACE .. [[
	float open = i.Attributes[0].x, end = clamp(i.Attributes[0].y, 0.0, 1.0), own = i.Attributes[0].z, thin = i.Attributes[1].w;
	vec3 colour = i.Tint.rgb * i.Tint.rgb * mix(0.65, 1.25, own);
	colour *= mix(0.75, 1.2, LookNoise(p * 9.0));
	colour = mix(colour, tip.rgb * tip.rgb, end * tip.a);
	if (above > 0.0) {
		float gone = smoothstep(8.0, 60.0, distance(i.WorldPosition, eye.xyz)) * above;
		if (thin > 0.9 && abs(i.MeshUV.x - 0.5) * 2.0 > 1.0 - smoothstep(own * 0.75, own * 0.75 + 0.3, gone)) discard;
		colour = mix(colour, colour * vec3(0.42, 0.46, 0.5), above);
	}
	// The rib down the middle of a leaf.
	float rib = smoothstep(0.09, 0.02, abs(i.MeshUV.x - 0.5)) * thin;
	colour = mix(colour, colour * 1.7 + 0.01, rib * 0.5);
	o.Albedo = colour * mix(0.35, 1.0, open);
	o.Normal = normalize(i.Normal);
	o.Roughness = 0.45;
	o.Specular = wet;
	o.Occlusion = open;
	o.Scattering = 0.8 * thin;
	o.Emissive = colour * glow * thin * open * min(lighting.OutdoorAmbient.g * 2.0, 0.6) * (1.0 - above);
}
]]

-- Hard things that nothing moves: shells and the sponges and tubes of the deep. The end takes the second colour.
local SHELL = [[
#include "engine/look"
#pragma parameter float wet = 0.5
#pragma parameter float rough = 0.4
#pragma parameter vec4 tip = 0.7, 0.66, 0.6, 0.6
#pragma parameter float net = 0
]] .. Looks.RoundCurrent .. [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	]] .. PLACE .. [[
	float open = i.Attributes[0].x, end = clamp(i.Attributes[0].y, 0.0, 1.0), own = i.Attributes[0].z;
	vec3 colour = i.Tint.rgb * i.Tint.rgb * mix(0.7, 1.3, own) * mix(0.7, 1.2, LookNoise(p * 40.0));
	colour = mix(colour, tip.rgb * tip.rgb, smoothstep(0.2, 0.9, end) * tip.a);
	vec2 mesh = abs(fract(i.MeshUV * vec2(26.0, 14.0) + vec2(0.0, i.MeshUV.x * 13.0)) - 0.5);
	colour *= 1.0 - net * 0.65 * smoothstep(0.32, 0.2, max(mesh.x, mesh.y));
	o.Albedo = colour * mix(0.3, 1.0, open);
	o.Roughness = rough;
	o.Specular = wet;
	o.Occlusion = open;
	o.Scattering = net * 0.6;
}
]]

-- Kelp that lies on the water as one sees it from afar. Near by the wood itself is there and it is not, and an eye that is low
-- over the water sees the waves and no more than a few leaves.
local RAFT = [[
#include "engine/look"
#pragma parameter vec4 eye = 0, 0, 0, 1000000
void Vertex(inout VertexInput v) {
]] .. Look.Grown .. [[
	float off = distance(v.Origin, eye.xyz);
	float here = grown * smoothstep(62.0, 96.0, off) * (1.0 - smoothstep(0.75, 1.0, off / eye.w * (0.86 + 0.14 * v.Random)));
	here *= smoothstep(0.015, 0.16, dot(eye.xyz - v.Origin, TurnToWorld(v.Rotation, vec3(0.0, 1.0, 0.0))) / max(off, 1.0));
	v.Position = mix(v.Origin, v.Position + TurnToWorld(v.Rotation, vec3(0.0, 0.05 * sin(v.Time * 0.9 + v.Random * 30.0), 0.0)), here);
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 colour = i.Tint.rgb * i.Tint.rgb * mix(0.7, 1.3, i.Attributes[0].z) * vec3(0.55, 0.6, 0.62);
	o.Albedo = colour;
	o.Roughness = 0.35;
	o.Specular = 0.5;
}
]]

-- The ground of a meadow from above. It comes when the eye is too far off to see blades, and lies a little nearer to the
-- eye than the ground, for that is drawn coarser far off.
local MAT = [[
#include "engine/look"
#pragma parameter vec4 eye = 0, 0, 0, 1000000
void Vertex(inout VertexInput v) {
]] .. Look.Grown .. [[
	vec3 to = eye.xyz - v.Origin;
	float off = length(to);
	float here = grown * smoothstep(20.0, 34.0, off) * (1.0 - smoothstep(0.75, 1.0, off / eye.w * (0.86 + 0.14 * v.Random)));
	v.Attribute[3] = vec4(TurnToWorld(v.Rotation, v.Local), v.Random);
	v.Position = mix(v.Origin, v.Position, here) + to / off * min(0.002 * off, 1.5);
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	]] .. PLACE .. [[
	float middle = i.Attributes[0].x;
	float blots = LookNoise(p * 0.55) * 0.6 + LookNoise(p * 1.9) * 0.4;
	if (blots < 0.75 - middle * 1.1) discard;
	vec3 colour = i.Tint.rgb * i.Tint.rgb * mix(0.6, 1.25, LookNoise(p * 3.1 + 5.0));
	o.Albedo = colour;
	o.Roughness = 0.95;
	o.Specular = 0.1;
}
]]

export type Set = { [string]: Material }

function Dress.Make(): Set
	local weed, shell = Look.Shader("SeaWeedLook", WEED), Look.Shader("SeaShellLook", SHELL)
	return {
		Rock = Look.Material("SeaRock", Look.Shader("SeaRockLook", ROCK), { Pictures = { relief = "rock" } }),
		Kelp = Look.Material("SeaKelp", weed, { Values = { glow = 0.6, tip = Rect.new(0.72, 0.60, 0.22, 0.45) } }),
		Grass = Look.Material("SeaGrass", weed, { Values = { glow = 0.4, tip = Rect.new(0.55, 0.60, 0.25, 0.4) } }),
		Weed = Look.Material("SeaWeed", weed, { Values = { glow = 0.4, tip = Rect.new(0.62, 0.55, 0.22, 0.35) } }),
		Pond = Look.Material("SeaPond", weed, { Values = { glow = 0.3, tip = Rect.new(0.45, 0.55, 0.20, 0.3) } }),
		Petal = Look.Material("SeaPetal", weed, { Values = { glow = 0.3, tip = Rect.new(0.98, 0.93, 0.95, 0.6) } }),
		Shell = Look.Material("SeaShell", shell),
		Worm = Look.Material("SeaWorm", shell, { Values = { rough = 0.7, wet = 0.2, tip = Rect.new(0.82, 0.10, 0.06, 1) } }),
		Glass = Look.Material("SeaGlass", shell, { Values = { rough = 0.5, wet = 0.3, net = 1, tip = Rect.new(0.95, 0.93, 0.85, 0.5) } }),
		Raft = Look.Material("SeaRaft", Look.Shader("SeaRaftLook", RAFT)),
		Mat = Look.Material("SeaMat", Look.Shader("SeaMatLook", MAT)),
	}
end

return Dress
