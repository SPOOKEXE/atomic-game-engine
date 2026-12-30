--!strict
-- How the skin of an animal looks: the colours its body was painted with, hairs, feathers or scales, a pattern of its
-- kind, horn and wet eyes.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Kinds = require(script.Parent.Kinds)
local Rig = require(script.Parent.Rig)

local Coat = {}

local PATTERNS: { [string]: number } =
	{ None = 0, Stripes = 1, Spots = 2, Patches = 3, Rosettes = 4, Scales = 5, Feathers = 6 }

local SURFACE = [[
#include "engine/look"

void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 paint = i.Attributes[0];
	vec3 p = i.Attributes[1].xyz, rest = normalize(i.Attributes[2].xyz), n = normalize(i.Normal);
	float skin = i.Attributes[1].w, seed = i.Attributes[2].w, part = i.Attributes[3].x;
	float far = length(lighting.Eye.xyz - i.WorldPosition), pixel = far * 0.0016;
	// It goes out grain by grain at the end of its reach.
	float grain = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
	if (clamp((sky.w - far) / (sky.w * 0.12), 0.0, 1.0) <= grain * 0.98 + 0.01) discard;
	vec3 colour = paint.rgb * i.Tint.rgb;
	if (skin > 1.5 && skin < 2.5) {
		o.Albedo = colour;
		o.Roughness = 0.08;
		o.Specular = 0.9;
		return;
	}
	float every = max(look.y, 1e-3), clear = clamp(1.5 - pixel / every * 3.0, 0.0, 1.0), rough = floor(look.z) * 0.01, shag = fract(look.z) * 10.0;
	float seen = 0.0, kind = floor(look.x);
	vec3 other = vec3(mod(look.w, 256.0), mod(floor(look.w / 256.0), 256.0), floor(look.w / 65536.0)) / 255.0;
	vec3 toward;
	if (kind > 0.5 && paint.a > 0.004) {
		if (kind < 1.5) {
			// Across the body and across a leg, broken up and forked, no two alike.
			vec2 across = part > 0.5 && part < 1.5 ? p.yz : p.zy;
			float bend = LookNoise(p / every * 0.45 + seed * 40.0) * 1.7 + LookNoise(p / every * 1.3 + seed * 9.0) * 0.35;
			float s = sin((across.x / every + bend + abs(across.y) / every * 0.25) * 6.2831853);
			seen = smoothstep(-0.12, 0.28, s);
		} else if (kind < 2.5) {
			vec3 cell = LookCells(p / every + seed * 30.0, toward);
			seen = 1.0 - smoothstep(0.26, 0.38, cell.x + 0.12 * cell.z);
		} else if (kind < 3.5) {
			vec3 bent = p / every + (LookNoise(p / every * 2.0) - 0.5) * 0.35 + seed * 30.0;
			vec3 cell = LookCells(bent, toward);
			seen = smoothstep(0.05, 0.13, cell.y - cell.x);
		} else if (kind < 4.5) {
			vec3 cell = LookCells(p / every + seed * 30.0, toward);
			float ring = smoothstep(0.16, 0.24, cell.x) * (1.0 - smoothstep(0.36, 0.46, cell.x));
			seen = max(ring * step(0.25, fract(atan(toward.y, toward.z) * 0.8 + cell.z * 7.0)), 0.25 * (1.0 - smoothstep(0.2, 0.3, cell.x)));
		} else {
			// Rows of scales or feathers that lie over one another, laid on from the side the skin faces.
			vec2 at = abs(rest.x) > abs(rest.y) ? p.zy : p.zx;
			at /= every * vec2(1.0, 0.8);
			float row = floor(at.x);
			at.y += 0.5 * mod(row, 2.0);
			vec2 cell = vec2(fract(at.x), fract(at.y) - 0.5);
			float edge = cell.x - (1.0 - 1.6 * cell.y * cell.y) * 0.86;
			seen = smoothstep(-0.12, 0.02, edge) * 0.8 * clear;
			colour *= 1.0 + clear * (LookHash(vec3(row, floor(at.y), 3.0)) - 0.5) * 0.22;
			n = normalize(n + clear * 0.12 * (LookHash3(vec3(row, floor(at.y), 5.0)) - 0.5));
		}
		seen *= paint.a;
		colour = mix(colour, other, clamp(seen, 0.0, 1.0));
	}
	if (skin > 0.5 && skin < 1.5) {
		// Horn: rings and a dull shine.
		float rings = LookNoise(p * vec3(20.0, 160.0, 60.0));
		colour *= 0.8 + 0.4 * mix(0.5, rings, clamp(1.4 - pixel * 60.0, 0.0, 1.0));
		o.Albedo = colour;
		o.Roughness = 0.42;
		o.Normal = n;
		return;
	}
	if (skin < 0.5 && kind < 4.5 && shag > 0.0) {
		// Hairs lie along the body and down the legs. Tufts are wide, hairs fine, and each goes as its size meets the
		// pixel's.
		bool leg = part > 0.5 && part < 1.5;
		vec3 fine = leg ? vec3(260.0, 34.0, 260.0) : vec3(260.0, 230.0, 34.0), wide = fine * 0.16;
		vec3 bent = p + 0.02 * shag * (vec3(LookNoise(p * 9.0), LookNoise(p * 9.0 + 5.0), 0.5) - 0.5);
		float tuft = LookNoise(bent * wide + seed * 20.0) - 0.5, hair = LookNoise(bent * fine) - 0.5;
		float k1 = clamp(1.6 - pixel * 45.0, 0.0, 1.0), k2 = clamp(1.6 - pixel * 260.0, 0.0, 1.0);
		colour *= 1.0 + min(shag, 3.0) * 0.32 * tuft * k1 + 0.42 * hair * k2;
		vec3 side = normalize(cross(n, abs(n.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
		n = normalize(n + side * (0.22 * shag * tuft * k1 + 0.5 * hair * k2));
	}
	// No coat is of one colour.
	colour *= 0.9 + 0.2 * LookNoise(p * 3.0 + seed * 50.0);
	o.Albedo = colour;
	o.Normal = n;
	o.Roughness = clamp(rough, 0.1, 1.0);
	o.Specular = skin > 2.5 ? 0.6 : 0.35;
}
]]

local shader: ShaderScript? = nil

-- What the material of a kind is worth to the shader, for its four parameters.
function Coat.Values(species: Kinds.Species): (Rect, Rect, Rect)
	local coat = species.Coat
	local feed = species.Feed or { 1.2, -0.6 }
	local second = coat.PatternColour or Color3.new()
	local packed = math.floor(second.R * 255 + 0.5) + math.floor(second.G * 255 + 0.5) * 256 + math.floor(second.B * 255 + 0.5) * 65536
	return Rect.new(species.Stride[1], species.Stride[2], species.Stride[3], species.Lift or species.Stride[1] * 0.07),
		Rect.new(feed[1], feed[2], species.Lie or 0, (Rig.Kinds :: { [string]: number })[species.Rig] + (if species.Hops then 8 else 0)
			+ (if species.Rig == "Bird" and species.Air == nil then 16 else 0) + math.floor(math.clamp(species.Waddle or 0, 0, 0.6) / 0.02 + 0.5) * 32 + math.clamp(feed[3] or 0, 0, 0.99)),
		Rect.new(
			PATTERNS[coat.Pattern or "None"] + math.clamp(if species.Air ~= nil then species.Air.Neck or 0 else 0, 0, 1.9) / 2,
			coat.PatternSize or 0.1,
			math.floor((coat.Roughness or 0.85) * 100 + 0.5) + math.clamp(coat.Shag or 1, 0, 9) * 0.1,
			packed
		)
end

-- The material of a kind. All kinds share one shader, so a new one compiles nothing.
function Coat.Material(species: Kinds.Species): Material
	if shader == nil then
		local made = Instance.new("ShaderScript")
		made.Name = "PlanetLifeLook"
		made.Source = Rig.Vertex .. SURFACE
		made.Parent = ReplicatedStorage
		shader = made
		task.delay(3, function()
			if made.CompileError ~= "" then
				warn(`PlanetLife: {made.CompileError}`)
			end
		end)
	end
	local material = Instance.new("Material")
	material.Name = `Coat of {species.Name}`
	material.Shader = "PlanetLifeLook"
	local stride, pose, look = Coat.Values(species)
	material:SetMaterialParameter("stride", stride)
	material:SetMaterialParameter("pose", pose)
	material:SetMaterialParameter("look", look)
	material:SetMaterialParameter("sky", Rect.new(0, 1, 0, species.Reach))
	material.Parent = ReplicatedStorage
	return material
end

Coat.Patterns = PATTERNS

return Coat
