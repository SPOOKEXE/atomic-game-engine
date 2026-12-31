--!native
--!strict
--!optimize 2
-- Crabs of the beach: a shore crab, and a fiddler with one large claw. They run sideways, stop, run back, and dig
-- themselves in before anybody gets to them, all in the shader.

local Look = require(script.Parent.Parent.ReefKit.Look)
local Mesh = require(script.Parent.Parent.ReefKit.Mesh)
local Shapes = require(script.Parent.Parent.ReefForms.Shapes)

local Crabs = {}

local v3 = Vector3.new

-- Free row 0: light, how far out on a leg (2 for an eye), a number of its own, and 1 for a leg. Row 1: `y` is where in its step a
-- leg is.
local LOOK = [[
#include "engine/look"
#pragma parameter vec4 eye = 0, 0, 0, 1000000
void Vertex(inout VertexInput v) {
]] .. Look.Grown .. [[
	float when = fract(v.Time * (0.10 + 0.08 * v.Random) + v.Random * 40.0);
	float at = smoothstep(0.0, 0.22, when) - smoothstep(0.5, 0.68, when);
	float off = distance(v.Origin, eye.xyz);
	vec3 p = v.Position + TurnToWorld(v.Rotation, vec3((at - 0.5) * (0.5 + v.Random), 0.0, 0.0));
	// The feet go by the way it has made, so they do not slide.
	float tread = at * (0.5 + v.Random) * 70.0 + v.Attribute[1].y, out_ = min(v.Attribute[0].y, 1.0) * v.Attribute[0].w;
	float runs = step(0.002, at) * step(at, 0.998);
	p += TurnToWorld(v.Rotation, vec3(sin(tread) * 0.014, max(cos(tread), 0.0) * 0.014 * runs, 0.0) * out_);
	float hides = smoothstep(2.6, 1.3, off);
	p -= TurnToWorld(v.Rotation, vec3(0.0, 0.17 * hides, 0.0));
	v.Attribute[3] = vec4(v.Local, v.Random);
	v.Position = mix(v.Origin, p, (1.0 - smoothstep(0.55, 0.8, off / eye.w * (0.86 + 0.14 * v.Random))) * grown);
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec3 p = i.Attributes[3].xyz + i.Attributes[3].w * 7.0;
	float open = i.Attributes[0].x, end = i.Attributes[0].y;
	vec3 colour = i.Tint.rgb * i.Tint.rgb * mix(0.55, 1.25, LookNoise(p * 90.0));
	colour = mix(colour, colour * 0.35, smoothstep(0.55, 0.7, LookNoise(p * 160.0 + 5.0)) * 0.6);
	colour = mix(colour, vec3(0.62, 0.50, 0.38), smoothstep(0.55, 1.0, end) * 0.55);
	if (end > 1.5) colour = vec3(0.008);
	o.Albedo = colour * mix(0.4, 1.0, open);
	o.Roughness = end > 1.5 ? 0.1 : 0.42;
	o.Specular = 0.5;
	o.Occlusion = open;
}
]]

function Crabs.Look(): Material
	return Look.Material("SeaCrab", Look.Shader("SeaCrabLook", LOOK))
end

-- Its shell is 9 cm wide. It looks along -Z and runs along X. The second form has the one large claw.
function Crabs.Make(form: number, level: number): Mesh.Builder
	local b = Mesh.New(900)
	local fine = level == 0
	Shapes.Lump(b, v3(0, 0.045, 0), if fine then 12 elseif level == 1 then 8 else 6, if fine then 6 else 4, math.pi, 0.5, function(way: Vector3)
		local shape = v3(way.X / 0.046, way.Y / 0.021, way.Z / (if way.Z < 0 then 0.030 else 0.036))
		return 1 / shape.Magnitude, 0.65 + 0.35 * way.Y, 0
	end)
	local sides = if fine then 4 else 3
	for hand = -1, 1, 2 do
		for leg = 0, 3 do
			local z = leg - 1.4
			Shapes.Limb(b, {
				At = { v3(hand * 0.036, 0.042, z * 0.014), v3(hand * 0.078, 0.076 - 0.006 * math.abs(z), z * 0.030), v3(hand * 0.112, -0.004, z * 0.048) },
				Radius = { 0.0055, 0.0048, 0.0012 }, Sides = sides, Open = { 0.5, 0.9 }, Tip = { 0, 1 }, Own = 0.3, Extra = 1, Phase = leg * 2.4 + hand,
			})
		end
		local big = if form == 2 and hand == 1 then 2.1 elseif form == 2 then 0.7 else 1
		local wrist = v3(hand * 0.060, 0.050, -0.052)
		local palm = wrist + v3(-hand * 0.020, 0.004, -0.024) * big
		Shapes.Limb(b, {
			At = { v3(hand * 0.030, 0.042, -0.020), wrist, palm }, Radius = { 0.006, 0.0075, 0.0125 * big }, Sides = sides + 1, Open = { 0.6, 1 }, Tip = { 0, 0.45 }, Own = 0.6, Flat = 0.7, Dome = true,
		})
		if level < 2 then
			for finger = -1, 1, 2 do
				Shapes.Limb(b, {
					At = { palm, palm + v3(-hand * 0.012 + finger * 0.006, 0.003 * finger, -0.012) * big, palm + v3(-hand * 0.022 + finger * 0.001, 0.001 * finger, -0.022) * big },
					Radius = { 0.007 * big, 0.0055 * big, 0.001 }, Sides = sides, Open = { 1, 1 }, Tip = { 0.5, 1 }, Own = 0.6,
				})
			end
			Shapes.Limb(b, { At = { v3(hand * 0.012, 0.055, -0.026), v3(hand * 0.015, 0.082, -0.031) }, Radius = { 0.003, 0.0042 }, Sides = sides, Open = { 1, 1 }, Tip = { 2, 2 }, Own = 0.5, Dome = true })
		end
	end
	return b
end

return Crabs
