--!strict
-- What floats in the water: bubbles that rise in strings or come off a swimmer, and motes that hang and wander. Each is one mesh
-- whose shader moves every ball by the shot's clock.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Shapes = require(script.Parent.Parent.TuftNature.Shapes)

local Drift = {}

local Chance = Shapes.Chance

-- The first free row of a point is where its ball is in its round, how fast it goes and its size, and the
-- second is how high it rises before it starts again. A mote rises 0. A bubble off a swimmer has 1 as its second
-- number there; the first of the row above is then the moment it is born.
local SHADER = [[
#pragma parameter float clock = 0
#pragma parameter vec3 colour = 0.75, 1, 0.92
#pragma parameter float shine = 1
void Vertex(inout VertexInput v) {
	vec4 own = v.Attribute[0];
	float high = v.Attribute[1].x;
	float t = clock * own.y + own.x;
	if (v.Attribute[1].y > 0.5) {
		float age = clock - own.x;
		// Before its time it is a point. It comes off with a push, swells and wanders as it rises.
		float size = smoothstep(0.0, 0.12, age) * (0.8 + 0.12 * min(age, 4.0));
		v.Position += v.Normal * own.z * (size - 1.0);
		age = max(age, 0.0);
		v.Position += vec3(sin(age * 4.0 + own.x * 40.0) * 0.05, age * own.y, cos(age * 3.3 + own.x * 57.0) * 0.05) * min(age * 3.0, 1.0);
	} else if (high > 0.0) {
		float up = fract(t / high) * high;
		v.Position += vec3(sin(up * 3.1 + own.x * 9.0) * 0.05, up, cos(up * 2.6 + own.x * 7.0) * 0.05);
	} else {
		v.Position += vec3(sin(t + own.x * 5.0), sin(t * 0.7 + own.x * 11.0) * 0.6, cos(t * 0.8 + own.x * 3.0)) * 0.12;
	}
}
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	float face = clamp(dot(normalize(i.Normal), i.View), 0.0, 1.0);
	bool bubble = i.Attributes[1].x > 0.0;
	float rim = pow(1.0 - face, 2.2);
	// One off a swimmer is seen against open water, which is nearly as bright: its rim has to stand out from that.
	float stands = i.Attributes[1].y > 0.5 ? 1.5 : 0.55;
	// A small window of sky at the top of a bubble, and its fainter image below.
	float window = smoothstep(0.93, 0.98, dot(normalize(i.Normal), normalize(vec3(0.3, 0.85, 0.1) + i.View * 0.7)));
	float below = smoothstep(0.8, 1.0, dot(normalize(i.Normal), normalize(vec3(-0.2, -0.8, 0.0) + i.View * 0.6)));
	// Only what shines is drawn. The rest is left out and not blended, so a bubble stands in the picture's depth and
	// the lens and the murk treat it as any other thing.
	if (bubble && rim + window + below * 0.5 < 0.3) discard;
	o.Albedo = vec3(0.0);
	o.Specular = 0.0;
	o.Emissive = colour * shine * (bubble ? rim * stands + window * 1.6 + below * 0.3 : 0.45);
}
]]

local SHADER_NAME = "TuftSeaDrift"

local function Ball(b: Shapes.Builder, middle: Vector3, radius: number, rings: number, sides: number, row: { number }, high: number, born: boolean?)
	local first = b.Count
	for ring = 0, rings do
		local up = math.pi * ring / rings
		for side = 0, sides do
			local round = 2 * math.pi * side / sides
			local way = Vector3.new(math.sin(up) * math.cos(round), math.cos(up), math.sin(up) * math.sin(round))
			Shapes.Point(b, middle + way * radius, way, 0, 0)
			Shapes.Row(b, 0, row[1], row[2], row[3], 0)
			Shapes.Row(b, 1, high, if born then 1 else 0, 0, 0)
		end
	end
	for ring = 0, rings - 1 do
		for side = 0, sides - 1 do
			local a = first + ring * (sides + 1) + side
			local c = a + sides + 1
			Shapes.Triangle(b, a, a + 1, c)
			Shapes.Triangle(b, a + 1, c + 1, c)
		end
	end
end

export type Cloud = { Part: MeshPart }

local function Placed(b: Shapes.Builder, name: string, high: number, at: CFrame, parent: Instance): Cloud
	-- The mesh is as large as the room its balls need, so none is left out while it can still be seen.
	Ball(b, b.High + Vector3.yAxis * high, 0.001, 2, 3, { 0, 0, 0 }, 0)
	local shape = Shapes.Finish(b, name)
	if ReplicatedStorage:FindFirstChild(SHADER_NAME) == nil then
		local shader = Instance.new("ShaderScript")
		shader.Name = SHADER_NAME
		shader.Source = SHADER
		shader.Parent = ReplicatedStorage
	end
	local material = ReplicatedStorage:FindFirstChild("TuftSeaDriftWater") :: Material?
	if material == nil then
		local new = Instance.new("Material")
		new.Name = "TuftSeaDriftWater"
		new.Shader = SHADER_NAME
		new.Parent = ReplicatedStorage
		material = new
	end
	local part = Shapes.Part(name, shape, material :: Material, at, parent)
	part.CastShadow = false
	return { Part = part }
end

-- Strings of bubbles over places on the bed, each `count` bubbles and `high` metres long.
function Drift.Bubbles(name: string, seed: number, strings: { Vector3 }, count: number, high: number, at: CFrame, parent: Instance): Cloud
	local b = Shapes.New(#strings * count * 120)
	for string_, foot in strings do
		for index = 1, count do
			local key = string_ * 100 + index
			local size = 0.008 + 0.03 * Chance(seed, key, 1) ^ 3
			local off = Vector3.new(Chance(seed, key, 2) - 0.5, 0, Chance(seed, key, 3) - 0.5) * 0.35
			-- Larger ones rise faster.
			Ball(b, foot + off, size, 8, 12, { Chance(seed, key, 4) * high, 0.35 + size * 9, size }, high)
		end
	end
	return Placed(b, name, high, at, parent)
end

-- Bubbles off a swimmer: `count` of them from `from` to `to` seconds, each where `place` says at the moment it is
-- born. Most are small and a few as large as a fist.
function Drift.Trail(name: string, seed: number, count: number, from: number, to: number, place: (seconds: number, index: number) -> Vector3, at: CFrame, parent: Instance): Cloud
	local b = Shapes.New(count * 120)
	for index = 1, count do
		-- They come in puffs, one with each kick.
		local even = from + (to - from) * index / count
		local moment = even + 0.13 * math.sin(even * 2 * math.pi / 0.375)
		local size = 0.016 + 0.05 * Chance(seed, index, 1) ^ 2
		local off = Vector3.new(Chance(seed, index, 2) - 0.5, Chance(seed, index, 3) - 0.5, Chance(seed, index, 4) - 0.5) * 0.2
		Ball(b, place(moment, index) + off, size, 8, 12, { moment, 0.2 + size * 5, size }, 1, true)
	end
	return Placed(b, name, 1, at, parent)
end

-- Motes in a box of water.
function Drift.Motes(name: string, seed: number, count: number, low: Vector3, high: Vector3, at: CFrame, parent: Instance): Cloud
	local b = Shapes.New(count * 40)
	for index = 1, count do
		local place = low + (high - low) * Vector3.new(Chance(seed, index, 1), Chance(seed, index, 2), Chance(seed, index, 3))
		Ball(b, place, 0.003 + 0.004 * Chance(seed, index, 4) ^ 2, 4, 7, { Chance(seed, index, 5) * 6, 0.3 + 0.4 * Chance(seed, index, 6), 0 }, 0)
	end
	return Placed(b, name, 0, at, parent)
end

function Drift.Step(cloud: Cloud, seconds: number)
	cloud.Part:SetMaterialParameter("clock", seconds)
end

return Drift
