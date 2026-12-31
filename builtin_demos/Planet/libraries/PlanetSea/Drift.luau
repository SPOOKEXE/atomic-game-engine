--!native
--!strict
--!optimize 2
-- What drifts: jellyfish of warm and of cool seas, and three of the deep that shine by themselves. Each beats and sways in
-- the shader, about the place that its point has.

local Look = require(script.Parent.Parent.ReefKit.Look)
local Mesh = require(script.Parent.Parent.ReefKit.Mesh)

local Drift = {}

local TAU = math.pi * 2
local v3, rgb = Vector3.new, Color3.fromRGB

-- Free row 0: what it is (0 the bell, 1 an arm, 2 a lamp), how far down it or out on it, a number of its own, and how much it
-- shines. Row 1: metres down from the bell's rim.
local LOOK = [[
#include "engine/look"
#pragma parameter vec4 eye = 0, 0, 0, 1000000
void Vertex(inout VertexInput v) {
]] .. Look.Grown .. [[
	float what = v.Attribute[0].x, along = v.Attribute[0].y, own = v.Attribute[0].z, down = v.Attribute[1].x;
	float beat = v.Time * (1.5 + v.Random) + v.Random * 40.0;
	// A quick pull and a slow opening.
	float pull = pow(0.5 + 0.5 * sin(beat), 2.0), late = pow(0.5 + 0.5 * sin(beat - 0.9 - down * 0.8), 2.0);
	vec3 p = vec3(0.0);
	if (what < 0.5) p.xz = -v.Local.xz * 0.26 * pull * along * along;
	else {
		p.xz = -v.Local.xz * 0.20 * late * exp(-down * 1.5);
		float s = v.Time * 0.9 - down * 2.4 + own * 6.28 + v.Random * 20.0;
		p.xz += vec2(sin(s), cos(s * 0.83 + own * 9.0)) * 0.10 * down;
	}
	p.y = 0.05 * pull;
	vec3 rest = v.Position;
	float slow = v.Time * 0.13 + v.Random * 60.0;
	rest += TurnToWorld(v.Rotation, p + vec3(1.4 * sin(slow), 0.5 * sin(slow * 1.7), 1.4 * cos(slow * 0.8)));
	v.Attribute[2] = vec4(TurnToWorld(v.Rotation, v.Local), v.Random);
	float off = distance(v.Origin, eye.xyz) / max(eye.w, 1.0) * (0.86 + 0.14 * v.Random);
	v.Position = mix(v.Origin, rest, (1.0 - smoothstep(0.65, 1.0, off)) * grown);
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	float what = i.Attributes[0].x, along = i.Attributes[0].y, own = i.Attributes[0].z, shine = i.Attributes[0].w;
	vec3 n = normalize(i.Normal), tint = i.Tint.rgb * i.Tint.rgb;
	float edge = 1.0 - abs(dot(n, i.View));
	vec3 light = lighting.OutdoorAmbient.rgb;
	// One looks through it: the water behind shows, and its rim is milk.
	vec3 water = vec3(0.04, 0.30, 0.42) * light * 2.6;
	float ribs = what < 0.5 ? smoothstep(0.55, 1.0, abs(sin(i.MeshUV.x * 50.27))) * along : 0.0;
	float milk = clamp(pow(edge, 1.6) * 0.9 + 0.18 + 0.35 * ribs + (what > 0.5 ? 0.3 : 0.0), 0.0, 1.0);
	o.Albedo = tint * milk;
	o.Emissive = water * (1.0 - milk) * (1.0 - shine) + tint * light * milk * 0.8;
	// Lamps flicker along it one after another.
	float run = 0.5 + 0.5 * sin(i.Time * 2.6 - along * 9.0 + own * 6.0 + i.Attributes[2].w * 30.0);
	o.Emissive += shine * i.Tint.rgb * (what > 1.5 ? 2.2 * (0.25 + run * run) : 0.10 * milk + 0.35 * ribs * run);
	o.Roughness = 0.25;
	o.Specular = 0.5;
}
]]

type Form = {
	-- Metres across and high, and how flat its top is.
	Wide: number,
	High: number,
	Arms: number,
	Long: number,
	Broad: number,
	Shine: number,
}

local function Jelly(form: Form, level: number): Mesh.Builder
	local b = Mesh.New(1400)
	local around = if level == 0 then 20 elseif level == 1 then 12 else 7
	local rings = if level == 0 then 8 elseif level == 1 then 5 else 3
	local half = form.Wide / 2
	-- Outside, and then inside, which ends in the rim that both share.
	for face = 0, 1 do
		local first = b.Count
		for ring = 0, rings do
			local t = ring / rings
			local fall = t * 1.75
			for index = 0, around do
				local turn = index / around * TAU
				local lobe = 1 + 0.05 * math.sin(turn * 8) * t ^ 6
				local r, y = math.sin(math.min(fall, 1.65)) * half * lobe, math.cos(fall) * form.High * (if face == 0 then 1 else 0.72)
				local out = v3(math.cos(turn) * math.sin(fall) / half, math.cos(fall) / form.High, math.sin(turn) * math.sin(fall) / half).Unit
				Mesh.Point(b, v3(math.cos(turn) * r, y, math.sin(turn) * r), if face == 0 then out else -out, index / around, t)
				Mesh.Row(b, 0, 0, t, 0, form.Shine)
				Mesh.Row(b, 1, 0, 0, 0, 0)
			end
		end
		Mesh.Grid(b, first, around + 1, rings + 1, face == 0)
	end
	local low = math.cos(1.75) * form.High
	local arms = if level == 2 then math.ceil(form.Arms / 2) else form.Arms
	for arm = 1, arms do
		local turn = arm / arms * TAU
		-- Long ones at the rim, broad ones from the middle.
		local inner = arm % 3 == 0
		local out = half * (if inner then 0.22 else 0.9)
		local long = form.Long * (if inner then 0.7 else 0.6 + 0.4 * Mesh.Chance(7, arm, 1))
		local wide = form.Broad * (if inner then 3.4 else 1) * (if level == 2 then 2 else 1)
		local steps = if level == 0 then 9 elseif level == 1 then 5 else 3
		local side = v3(-math.sin(turn), 0, math.cos(turn))
		for face = 0, 1 do
			local first = b.Count
			for step = 0, steps do
				local t = step / steps
				local frill = if inner then 0.03 * math.sin(t * 22 + arm) else 0
				for hand = -1, 1, 2 do
					Mesh.Point(b, v3(math.cos(turn), 0, math.sin(turn)) * (out + frill * hand) + side * wide * (1 - 0.75 * t) * hand + v3(0, low - long * t, 0), v3(math.cos(turn), 0, math.sin(turn)) * (1 - 2 * face), 0, t)
					Mesh.Row(b, 0, 1, t, arm / arms, form.Shine)
					Mesh.Row(b, 1, long * t, 0, 0, 0)
				end
			end
			Mesh.Grid(b, first, 2, steps + 1, face == 1)
		end
	end
	return b
end

local function Lamp(b: Mesh.Builder, at: Vector3, wide: number, along: number, own: number)
	local first = b.Count
	for index, way in { Vector3.xAxis, Vector3.zAxis, -Vector3.xAxis, -Vector3.zAxis, Vector3.yAxis, -Vector3.yAxis } do
		Mesh.Point(b, at + way * wide, way, 0, index)
		Mesh.Row(b, 0, 2, along, own, 1)
		Mesh.Row(b, 1, math.max(-at.Y, 0), 0, 0, 0)
	end
	for index = 0, 3 do
		local next = (index + 1) % 4
		Mesh.Triangle(b, first + next, first + index, first + 4)
		Mesh.Triangle(b, first + index, first + next, first + 5)
	end
end

-- A chain of many small animals, metres long, with a lamp in each.
local function Chain(level: number): Mesh.Builder
	local b = Mesh.New(2000)
	local many = if level == 0 then 44 elseif level == 1 then 26 else 14
	for bead = 0, many - 1 do
		local t = bead / (many - 1)
		local at = v3(math.sin(t * 9) * 0.30 * (0.3 + t), 1.3 - 2.9 * t, math.cos(t * 7) * 0.26 * (0.3 + t))
		Lamp(b, at, (0.016 + 0.018 * math.sin(t * math.pi)) * (if level == 2 then 1.7 else 1), t, 0.2)
		if level < 2 then
			for hand = -1, 1, 2 do
				Lamp(b, at + v3(math.cos(bead * 1.4), -0.35, math.sin(bead * 1.4)) * 0.11 * hand, 0.009, t, 0.7)
			end
		end
	end
	return b
end

-- A comb jelly: a clear egg with eight rows of lamps down its sides.
local function Comb(level: number): Mesh.Builder
	local b = Jelly({ Wide = 0.26, High = 0.24, Arms = 2, Long = 0.9, Broad = 0.004, Shine = 0.5 }, level)
	for row = 0, 7 do
		local turn = row / 8 * TAU
		for lamp = 1, if level == 0 then 9 else 5 do
			local t = lamp / (if level == 0 then 10 else 6)
			local fall = t * 1.7
			Lamp(b, v3(math.cos(turn) * math.sin(fall) * 0.134, math.cos(fall) * 0.245, math.sin(turn) * math.sin(fall) * 0.134), 0.006, t, row / 8)
		end
	end
	return b
end

-- `Ladders` are its templates as `Rooted` takes them, `Colours` theirs, and `Look` what all of them wear.
function Drift.Make(): { Look: Material, Ladders: { any }, Colours: { Color3 } }
	local look = Look.Material("SeaDrift", Look.Shader("SeaDriftLook", LOOK))
	local function one(make: (level: number) -> Mesh.Builder): any
		return { Name = "Drift", Make = make, Look = look }
	end
	return {
		Look = look,
		Ladders = {
			-- A moon jelly, a compass jelly with long arms, and then the crown, the chain and the comb jelly of the deep.
			one(function(level)
				return Jelly({ Wide = 0.42, High = 0.13, Arms = 24, Long = 0.28, Broad = 0.004, Shine = 0 }, level)
			end),
			one(function(level)
				return Jelly({ Wide = 0.5, High = 0.26, Arms = 21, Long = 2.1, Broad = 0.011, Shine = 0 }, level)
			end),
			one(function(level)
				return Jelly({ Wide = 0.36, High = 0.24, Arms = 15, Long = 1, Broad = 0.012, Shine = 1 }, level)
			end),
			one(Chain),
			one(Comb),
		},
		Colours = { rgb(214, 222, 240), rgb(226, 158, 96), rgb(226, 44, 40), rgb(90, 200, 255), rgb(120, 255, 200) },
	}
end

return Drift
