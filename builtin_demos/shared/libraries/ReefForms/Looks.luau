--!strict
-- What living things on the reef look like. Few materials for many colonies: a colony's own colour is its part's
-- `Color`, which does not split a draw, and what else differs between two of a kind comes from that colour's last digits.

local Look = require(script.Parent.Parent.ReefKit.Look)

local Looks = {}

-- White sand throws light up from below, which no other light here does. `RAISED(colour, normal, open)`.
local BELOW = [[
#define RAISED(colour, n, open) ((colour) * vec3(0.17, 0.30, 0.31) * (0.5 - 0.5 * (n).y) * (0.3 + 0.7 * (open)))
]]
local BELOW_ROUND = [[
#define RAISED(colour, n, open) ((colour) * vec3(0.17, 0.30, 0.31) * (0.5 - 0.5 * dot((n), i.Attributes[2].xyz)) * (0.3 + 0.7 * (open)) * min(lighting.OutdoorAmbient.g * 4.0, 1.0))
]]

-- Limestone under a thin skin of polyps. Nothing here moves.
local STONE = [[
#include "engine/look"
#pragma parameter float tiles = 7 // copies of the relief to a metre
#pragma parameter float bump = 1
#pragma parameter float pale = 0.8 // how much a growing tip bleaches
#pragma parameter float narrow = 3 // how short the pale end is
#pragma parameter float mouth = 0.5 // how much the relief's extra value shows
#pragma parameter float bleed = 0.25
#pragma parameter float wet = 0.35
#pragma texture relief
]] .. Look.Relief .. BELOW .. [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 p = i.WorldPosition, n = normalize(i.Normal), own = i.Tint.rgb;
	float open = i.Attributes[0].x, tip = i.Attributes[0].y, branch = i.Attributes[0].z;
	float luck = fract(dot(own, vec3(91.7, 47.3, 23.1)));
	vec3 slope = vec3(0.0);
	vec2 held = RELIEF(relief, p * tiles, n, slope);
	float blots = LookNoise(p * 5.0 + luck * 40.0);
	// Colonies are never of one colour: patches, and a branch that differs from its neighbour.
	vec3 skin = own * own * 0.8 + own * 0.24;
	skin *= mix(0.72, 1.18, blots) * mix(0.84, 1.12, branch);
	skin = mix(skin, skin.gbr * vec3(0.9, 1.0, 0.8), 0.22 * smoothstep(0.5, 0.75, LookNoise(p * 1.9 + luck * 90.0)));
	vec3 deep = skin * skin * 0.9 + skin * 0.12;
	vec3 colour = mix(deep, skin * 1.1, smoothstep(0.12, 0.7, held.x));
	// Leaves of stone show the rims they had before.
	float grown = i.Attributes[0].w;
	float line = grown > 0.01 ? smoothstep(0.55, 1.0, sin((grown + 0.012 * blots) * 210.0)) : 0.0;
	colour *= 1.0 - 0.35 * line;
	// The mouths are lighter in some and green in others.
	vec3 lips = luck < 0.45 ? skin * 1.6 + 0.02 : mix(vec3(0.14, 0.40, 0.14), vec3(0.55, 0.48, 0.28), fract(luck * 7.0));
	colour = mix(colour, lips, held.y * mouth);
	// New limestone at the ends has few algae in it yet.
	vec3 fresh = mix(vec3(0.74, 0.66, 0.50), luck > 0.6 ? vec3(0.34, 0.32, 0.78) : vec3(0.80, 0.44, 0.52), step(0.4, luck) * 0.75);
	fresh = mix(fresh, own * 1.25, 0.45);
	colour = mix(colour, fresh * mix(0.75, 1.05, held.x), pow(clamp(tip, 0.0, 1.0), narrow) * pale);
	// Where no light comes the skin dies off, and brown turf covers the stone.
	float dead = smoothstep(0.42, 0.12, open + 0.18 * (blots - 0.5));
	colour = mix(colour, mix(vec3(0.10, 0.085, 0.05), vec3(0.30, 0.13, 0.17), smoothstep(0.55, 0.7, blots)), dead * 0.85);
	o.Albedo = colour * mix(0.55, 1.0, smoothstep(0.0, 0.6, open));
	o.Normal = Bumped(n, slope, bump);
	o.Roughness = 0.72;
	o.Specular = wet;
	o.Occlusion = open * mix(0.6, 1.0, smoothstep(0.05, 0.5, held.x));
	o.Scattering = bleed * (0.5 + 0.5 * tip);
	o.Emissive = RAISED(colour, n, open);
}
]]

-- How the current moves what is soft. The swell goes along the lane and back; things side by side follow it one
-- after another. It is the whole of a `Vertex`, for the engine takes that function alone out of the text.
local CURRENT = [[
#pragma parameter float clock = 0 // the film's second, less the world's own while the film runs
#pragma parameter float runs = 0
#pragma parameter float swell = 1
void Vertex(inout VertexInput v) {
	vec4 row = v.Attribute[1];
	float now = clock + runs * v.Time;
	v.Attribute[3] = vec4(v.Local, 0.0);
	float when = dot(v.Origin.xz, vec2(0.21, 0.47)) + row.y;
	float there = sin(now * 1.05 + when) * 0.75 + sin(now * 0.47 + when * 0.6) * 0.4 + 0.25;
	vec3 along = vec3(0.32 * sin(now * 0.6 + when * 1.3), -0.22 * there * there, there);
	float small = row.y * 9.0 + dot(v.Local, vec3(5.0, 3.0, 6.0));
	vec3 tremble = vec3(sin(now * 2.3 + small), 0.5 * sin(now * 1.9 + small * 1.3), cos(now * 2.1 + small * 0.8));
	v.Position += (along * row.x + tremble * row.z) * swell;
}
]]

-- The same on a ball, where up is a plant's own +Y, after the world's clock. `eye` is where somebody looks from, and as
-- its fourth number the metres at which a plant has shrunk into the ground, so that none comes or goes at once. One
-- that comes nearer than that grows by `Look.Grown`.
-- `SMALL` does that much alone.
local SMALL = Look.Grown .. [[
	vec3 up = TurnToWorld(v.Rotation, vec3(0.0, 1.0, 0.0));
	v.Attribute[2] = vec4(up, 0.0);
	// Seen from its own foot, since a world that is a ball moves its zero with the eye.
	v.Attribute[3] = vec4(TurnToWorld(v.Rotation, v.Local), v.Random);
	float off = distance(v.Origin, eye.xyz) / max(eye.w, 1.0) * (0.86 + 0.14 * v.Random);
	v.Position = mix(v.Origin, v.Position, (1.0 - smoothstep(0.7, 1.0, off)) * grown);
}
]]
local ROUND_EYE = "#pragma parameter vec4 eye = 0, 0, 0, 1000000\nvoid Vertex(inout VertexInput v) {\n"
Looks.RoundStill = ROUND_EYE .. SMALL
Looks.RoundCurrent = ROUND_EYE .. [[
	vec4 row = v.Attribute[1];
	vec3 over = TurnToWorld(v.Rotation, vec3(0.0, 1.0, 0.0));
	// Two level ways that are the same for all that stand near each other.
	vec3 beside = normalize(cross(over, abs(over.y) < 0.8 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0))), ahead = cross(beside, over);
	float when = dot(v.Origin, beside * 0.21 + ahead * 0.47) + row.y;
	float there = sin(v.Time * 1.05 + when) * 0.75 + sin(v.Time * 0.47 + when * 0.6) * 0.4 + 0.25;
	vec3 along = beside * 0.32 * sin(v.Time * 0.6 + when * 1.3) + ahead * there - over * 0.22 * there * there;
	float small = row.y * 9.0 + dot(v.Local, vec3(5.0, 3.0, 6.0));
	vec3 tremble = vec3(sin(v.Time * 2.3 + small), 0.5 * sin(v.Time * 1.9 + small * 1.3), cos(v.Time * 2.1 + small * 0.8));
	v.Position += along * row.x + tremble * row.z;
]] .. SMALL

-- Flesh that light comes through: soft corals, anemones, plumes, grass.
local FLESH = [[
#include "engine/look"
#pragma parameter float grain = 14 // polyps to a metre of skin
#pragma parameter float bump = 0.5
#pragma parameter float pale = 0.6
#pragma parameter float narrow = 3
#pragma parameter vec4 ends = 1, 0.9, 0.8, 0.5 // colour of the tips, and how much of it is the colony's own
#pragma parameter float glow = 0.1
#pragma parameter float bleed = 0.7
#pragma texture relief
]] .. BELOW .. CURRENT .. [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 own = i.Tint.rgb, p = i.Attributes[3].xyz;
	float open = i.Attributes[0].x, tip = clamp(i.Attributes[0].y, 0.0, 1.0), branch = i.Attributes[0].z, thin = i.Attributes[1].w;
	float luck = fract(dot(own, vec3(91.7, 47.3, 23.1)));
	vec2 uv = vec2(i.MeshUV.x * 0.35, i.MeshUV.y * grain * 0.08);
	vec4 held = texture(relief, uv);
	float blots = LookNoise(p * 7.0 + luck * 50.0);
	vec3 skin = (own * own * 0.75 + own * 0.28) * mix(0.8, 1.2, blots) * mix(0.8, 1.15, branch);
	vec3 colour = mix(skin * (skin * 0.5 + 0.45), skin * 1.12, smoothstep(0.15, 0.7, held.b));
	vec3 lit = mix(ends.rgb, own * 1.3, ends.a);
	colour = mix(colour, lit, pow(tip, narrow) * pale);
	o.Albedo = colour * mix(0.5, 1.0, smoothstep(0.0, 0.65, open));
	o.Normal = normalize(mix(i.Normal, ApplyNormalMap(i.Normal, uv, vec3(held.rg, 1.0)), bump));
	o.Roughness = 0.55;
	o.Specular = 0.4;
	o.Occlusion = mix(open, 1.0, 0.25 * thin);
	o.Scattering = bleed * thin;
	// Thin tissue carries light round to the side that is in shade.
	float edge = pow(1.0 - abs(dot(normalize(i.Normal), i.View)), 2.0);
	o.Emissive = colour * colour * glow * open * (thin * (0.35 + edge) + 0.4 * pow(tip, narrow)) + RAISED(colour, i.Normal, open);
}
]]

-- A fan is one picture on a bent sheet. What is between its threads is cut out.
local FAN = [[
#include "engine/look"
#pragma parameter float glow = 0.12
#pragma texture relief
]] .. BELOW .. CURRENT .. [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 held = texture(relief, i.MeshUV);
	// Far away the threads are finer than a pixel, and as many pixels are left out as there would be water between.
	float far = smoothstep(0.0025, 0.008, length(fwidth(i.MeshUV)));
	float grain = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
	if (held.a < mix(0.42, 0.12 + 0.6 * grain, far)) discard;
	vec3 own = i.Tint.rgb;
	float luck = fract(dot(own, vec3(91.7, 47.3, 23.1)));
	float rib = smoothstep(0.45, 0.85, held.b);
	vec3 net = own * mix(0.85, 1.25, i.Attributes[0].z);
	vec3 bone = luck > 0.5 ? own * own * 0.8 + 0.02 : mix(own, vec3(0.95, 0.80, 0.62), 0.6);
	vec3 colour = mix(net, bone, rib);
	// Open polyps are a pale down on the threads.
	colour = mix(colour, sqrt(own) * 1.1, 0.35 * smoothstep(0.6, 0.8, LookNoise(vec3(i.MeshUV * 90.0, luck * 9.0))) * (1.0 - rib));
	float open = i.Attributes[0].x;
	o.Albedo = colour * mix(0.6, 1.0, open);
	o.Normal = ApplyNormalMap(i.Normal, i.MeshUV, vec3(held.rg, 1.0));
	o.Roughness = 0.8;
	o.Specular = 0.2;
	o.Occlusion = open;
	o.Scattering = 0.8;
	o.Emissive = colour * colour * glow * (1.0 - 0.6 * rib);
}
]]

-- The mantle of a giant clam: spots and winding lines that shine, and a pale rim with eyes.
local MANTLE = [[
#include "engine/look"
#pragma texture relief
]] .. BELOW .. CURRENT .. [[
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 own = i.Tint.rgb, p = i.Attributes[3].xyz;
	float rim = i.Attributes[0].y, open = i.Attributes[0].x;
	vec4 held = texture(relief, i.MeshUV * vec2(3.6, 0.9));
	float wander = LookFbm(p * 16.0);
	vec3 deep = own * own * 0.35;
	vec3 colour = mix(deep, own * 1.1, 0.7 * smoothstep(0.25, 0.9, held.b));
	colour = mix(colour, own.gbr * 1.15 + vec3(0.0, 0.12, 0.14), smoothstep(0.5, 0.62, wander) * 0.75);
	float eyes = smoothstep(0.32, 0.18, length(fract(vec2(i.MeshUV.x * 64.0, rim * 3.0)) - 0.5)) * smoothstep(0.55, 0.8, rim);
	colour = mix(colour, mix(vec3(0.85, 0.80, 0.50), own.brg, 0.3), smoothstep(0.86, 0.97, rim) * 0.8);
	colour = mix(colour, vec3(0.01, 0.02, 0.03), eyes);
	o.Albedo = colour;
	o.Normal = normalize(mix(i.Normal, ApplyNormalMap(i.Normal, i.MeshUV, vec3(held.rg, 1.0)), 0.45));
	o.Roughness = 0.3;
	o.Specular = 0.6;
	o.Occlusion = open;
	o.Scattering = 0.6;
	// Its colours are mirrors in the skin, and they shine out most seen from straight above.
	o.Emissive = colour * colour * 0.35 * open * abs(dot(normalize(i.Normal), i.View));
}
]]

export type Set = { [string]: Material }

local soft: { Material } = {}
-- What they were told last, and the second of the film before this one.
local told, ran = math.huge, false
local before = math.huge

local function Dressed(name: string, stoneText: string, fleshText: string, fan: string, mantle: string): Set
	local stone = Look.Shader(`{name}CoralStone`, stoneText)
	local flesh = Look.Shader(`{name}CoralFlesh`, fleshText)
	return {
		Branch = Look.Material(`{name}Branch`, stone, {
			Values = { tiles = 13, bump = 0.7, pale = 0.85, narrow = 3.5, mouth = 0.35 },
			Pictures = { relief = "polyps" },
		}),
		Star = Look.Material(`{name}Star`, stone, {
			Values = { tiles = 4.5, bump = 0.9, pale = 0.1, narrow = 2, mouth = 0.75, bleed = 0.15 },
			Pictures = { relief = "polyps" },
		}),
		Brain = Look.Material(`{name}Brain`, stone, {
			Values = { tiles = 3.4, bump = 1, pale = 0.08, narrow = 2, mouth = 0.6, bleed = 0.15 },
			Pictures = { relief = "brain" },
		}),
		Sponge = Look.Material(`{name}Sponge`, stone, {
			Values = { tiles = 1.9, bump = 0.9, pale = 0.45, narrow = 5, mouth = 0, bleed = 0.5, wet = 0.2 },
			Pictures = { relief = "rock" },
		}),
		Flesh = Look.Material(`{name}Flesh`, flesh, {
			Values = { grain = 60, pale = 0.75, narrow = 1.6, glow = 0.16, ends = Rect.new(0.85, 0.62, 0.50, 0.55) },
			Pictures = { relief = "polyps" },
		}),
		Grass = Look.Material(`{name}Grass`, flesh, {
			Values = { grain = 8, bump = 0.1, pale = 0.3, narrow = 2, glow = 0.05, ends = Rect.new(0.45, 0.42, 0.18, 0.3) },
			Pictures = { relief = "stripes" },
		}),
		Fan = Look.Material(`{name}Fan`, Look.Shader(`{name}CoralFan`, fan), { Pictures = { relief = "fan" } }),
		Mantle = Look.Material(`{name}Mantle`, Look.Shader(`{name}ClamMantle`, mantle), { Pictures = { relief = "brain" } }),
	}
end

-- Makes the materials of plants that stand on a ball. `eye` is told to each of them every frame, and `Move` is not for these.
function Looks.Round(): Set
	local function text(from: string): string
		local below = Look.Changed(from, { { BELOW, BELOW_ROUND } })
		if from == STONE then
			return Looks.RoundStill .. Look.Changed(below, { { "vec3 p = i.WorldPosition", "vec3 p = i.Attributes[3].xyz + i.Attributes[3].w * 23.0" } })
		end
		return Look.Changed(below, { { CURRENT, Looks.RoundCurrent } })
	end
	return Dressed("Round", text(STONE), text(FLESH), text(FAN), text(MANTLE))
end

-- Makes every material. `Move` is for the ones that sway.
function Looks.Make(): Set
	local set = Dressed("Reef", STONE, FLESH, FAN, MANTLE)
	soft = { set.Flesh, set.Grass, set.Fan, set.Mantle }
	told, before = math.huge, math.huge
	return set
end

-- Moves everything soft to where it is at this second of the film. A new value on a material makes the engine look
-- again at every part that wears it, and those are thousands. So the shader counts on by the world's clock, and is
-- told only when the film stands still, goes on or jumps.
function Looks.Move(clock: number)
	local runs = clock ~= before
	before = clock
	local base = if runs then clock - time() else clock
	if runs == ran and math.abs(base - told) < 0.03 then
		return
	end
	told, ran = base, runs
	for _, material in soft do
		material:SetMaterialParameter("clock", base)
		material:SetMaterialParameter("runs", if runs then 1 else 0)
	end
end

return Looks
