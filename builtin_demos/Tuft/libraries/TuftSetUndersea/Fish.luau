--!strict
-- Two kinds of fish: a big orange one with a blue back, and a small one with yellow and black stripes. A fish is
-- one mesh; its shader paints it and swings its tail.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Shapes = require(script.Parent.Parent.TuftNature.Shapes)

local Fish = {}

-- A fish looks along -Z and is one metre long. The first free row is how far back a point is, 0 at the mouth to 1 at
-- the tail's end, how high it is, what it belongs to (0 body, 1 fin, 2 eye) and how near a fin's edge it is.
local SHADER = [[
#pragma parameter float clock = 0
#pragma parameter float kind = 0
#pragma parameter float pace = 1
#pragma parameter float phase = 0
#pragma parameter float size = 1 // metres long
void Vertex(inout VertexInput v) {
	float back = v.Attribute[0].x;
	float swing = sin(clock * 9.0 * pace + phase - back * 4.2) * (0.015 + 0.14 * back * back);
	v.Position += TurnToWorld(v.Rotation, vec3(swing * size, 0.0, 0.0));
}
float Bands(float at, float middle, float wide) { return 1.0 - smoothstep(wide * 0.75, wide, abs(at - middle)); }
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 own = i.Attributes[0];
	float back = own.x, high = own.y;
	// Scales in rows, each row half a scale further on, darker where one lies over the next.
	vec2 grid = vec2(back * 40.0, high * 46.0);
	grid.x += 0.5 * mod(floor(grid.y), 2.0);
	vec2 scale_ = fract(grid) - vec2(0.75, 0.5);
	float scales = 1.0 - 0.55 * smoothstep(0.35, 0.75, length(scale_ * vec2(0.8, 1.0)));
	vec3 colour;
	if (kind < 0.5) {
		// Orange belly and face, a violet blue back that runs down behind the gills, a red gold tail.
		vec3 orange = mix(vec3(0.7, 0.1, 0.012), vec3(1.0, 0.26, 0.035), scales);
		vec3 blue = mix(vec3(0.05, 0.08, 0.32), vec3(0.16, 0.2, 0.55), scales);
		float upper = smoothstep(-0.02, 0.16, high + 0.08 * sin(back * 9.0)) * smoothstep(0.16, 0.34, back) * (1.0 - smoothstep(0.66, 0.86, back));
		colour = mix(orange, blue, upper);
		colour = mix(colour, vec3(1.0, 0.45, 0.17), smoothstep(0.2, 0.05, back) * 0.6);
		if (own.z > 0.5) colour = mix(vec3(0.9, 0.2, 0.03), back > 0.8 ? vec3(1.0, 0.5, 0.08) : vec3(0.1, 0.13, 0.45), own.w);
	} else {
		vec3 pale = mix(vec3(0.95, 0.85, 0.55), vec3(1.0, 0.95, 0.75), scales);
		vec3 yellow = vec3(1.0, 0.56, 0.03);
		colour = mix(pale, yellow, max(smoothstep(0.1, 0.2, high), smoothstep(0.2, 0.06, back)));
		float black = max(max(Bands(back, 0.24, 0.035), Bands(back, 0.38, 0.045)), max(Bands(back, 0.53, 0.045), Bands(back, 0.67, 0.035)));
		colour = mix(colour, vec3(0.02, 0.018, 0.02), black);
		if (own.z > 0.5) colour = mix(yellow, colour, back > 0.78 ? 0.0 : 0.5) * (0.75 + 0.35 * own.w);
	}
	if (own.z > 1.5) colour = own.w > 0.55 ? vec3(0.004) : vec3(0.9, 0.75, 0.4);
	// Light from above comes through a fin.
	o.Albedo = colour;
	o.Roughness = own.z > 1.5 ? 0.08 : 0.34;
	o.Specular = own.z > 1.5 ? 1.0 : 0.6;
	o.Emissive = colour * (lighting.OutdoorAmbient.rgb * 0.45 + lighting.Direct.rgb * (own.z == 1.0 ? 0.25 : 0.05));
}
]]

local SHADER_NAME = "TuftSeaFish"

type Form = { Deep: number, Wide: number, Nose: number, Tail: number, Fin: number }
local FORMS: { [string]: Form } = {
	Orange = { Deep = 0.2, Wide = 0.085, Nose = 0.8, Tail = 0.15, Fin = 0.09 },
	Striped = { Deep = 0.27, Wide = 0.062, Nose = 1.15, Tail = 0.1, Fin = 0.13 },
}

local LENGTH = 0.8

-- How high and how wide the body is, `t` from the mouth to the root of the tail.
local function Outline(form: Form, t: number): (number, number)
	local swell = math.sin(math.pi * math.clamp(t ^ (0.62 * form.Nose), 0, 1)) ^ 0.85
	local root = 0.16 * math.clamp((t - 0.55) / 0.45, 0, 1)
	return form.Deep * math.max(swell, root) + 0.004, form.Wide * math.max(swell, root * 0.7) + 0.003
end

local made: { [string]: Shapes.Shape } = {}

local function ShapeOf(kind: string): Shapes.Shape
	local found = made[kind]
	if found then
		return found
	end
	local form = FORMS[kind]
	local b = Shapes.New(3000)
	local RINGS, SIDES = 22, 16
	for ring = 0, RINGS do
		local t = ring / RINGS
		local high, wide = Outline(form, t)
		for side = 0, SIDES do
			local round = side % SIDES / SIDES * 2 * math.pi
			local x, y = math.sin(round), math.cos(round)
			-- Thin along the back and the belly.
			local place = Vector3.new(x * math.abs(x) ^ 0.25 * wide, y * high, t * LENGTH - 0.5)
			local point = Shapes.Point(b, place, Vector3.new(x, y, 0), 0, 0)
			Shapes.Row(b, 0, t * LENGTH, place.Y, 0, 0)
			if side == SIDES then
				Shapes.Weld(b, point, point - SIDES)
			end
		end
	end
	for ring = 0, RINGS - 1 do
		for side = 0, SIDES - 1 do
			local a = ring * (SIDES + 1) + side
			local c = a + SIDES + 1
			Shapes.Triangle(b, a, a + 1, c)
			Shapes.Triangle(b, a + 1, c + 1, c)
		end
	end
	-- A fin is a fan between a line on the body and its edge, with both of its sides.
	local function fin(roots: { Vector3 }, edges: { Vector3 })
		for face = 0, 1 do
			local first = b.Count
			for index, root in roots do
				local edge = edges[index]
				for corner = 0, 1 do
					local place = if corner == 0 then root else edge
					local along = roots[math.min(index + 1, #roots)] - roots[math.max(index - 1, 1)]
					local normal = (edge - root):Cross(along)
					normal = if normal.Magnitude > 1e-6 then normal.Unit else Vector3.xAxis
					Shapes.Point(b, place + normal * (if face == 0 then 0.0012 else -0.0012), if face == 0 then normal else -normal, 0, 0)
					Shapes.Row(b, 0, math.clamp(place.Z + 0.5, 0, 1), place.Y, 1, corner)
						end
			end
			for index = 0, #roots - 2 do
				local a = first + index * 2
				if face == 0 then
					Shapes.Triangle(b, a, a + 2, a + 1)
					Shapes.Triangle(b, a + 1, a + 2, a + 3)
				else
					Shapes.Triangle(b, a, a + 1, a + 2)
					Shapes.Triangle(b, a + 1, a + 3, a + 2)
				end
			end
		end
	end
	for _, up in { 1, -1 } do
		local roots, edges = {}, {}
		for index = 0, 9 do
			local s = index / 9
			local t = if up > 0 then 0.24 + 0.68 * s else 0.52 + 0.4 * s
			local high = Outline(form, t)
			roots[index + 1] = Vector3.new(0, up * high * 0.93, t * LENGTH - 0.5)
			local reach = form.Fin * math.sin(math.pi * math.clamp(s * 0.86 + 0.1, 0, 1)) ^ 0.6 * (if up > 0 then 1 else 0.85)
			edges[index + 1] = roots[index + 1] + Vector3.new(0, up * reach, 0.05 + 0.07 * s)
		end
		fin(roots, edges)
	end
	-- The tail: two lobes.
	do
		local roots, edges = {}, {}
		for index = 0, 10 do
			local s = index / 10 * 2 - 1
			roots[index + 1] = Vector3.new(0, s * 0.028, 0.285)
			edges[index + 1] = Vector3.new(0, s * form.Tail, 0.5 - 0.09 * (1 - math.abs(s) ^ 1.6))
		end
		fin(roots, edges)
	end
	-- A small fin on each side, held out and back.
	for _, side in { 1, -1 } do
		local roots, edges = {}, {}
		for index = 0, 5 do
			local s = index / 5
			roots[index + 1] = Vector3.new(side * form.Wide * 0.9, -0.03 - 0.035 * s, -0.2 + 0.01 * s)
			edges[index + 1] = Vector3.new(side * (form.Wide + 0.06), -0.03 - 0.1 * s + 0.02 * math.sin(s * 3.1), -0.2 + 0.13 * math.sin(0.5 + s * 2.2))
		end
		fin(roots, edges)
	end
	-- Eyes.
	for _, side in { 1, -1 } do
		local t = 0.15
		local high, wide = Outline(form, t)
		local middle = Vector3.new(side * wide * 0.93, high * 0.22, t * LENGTH - 0.5)
		local first = b.Count
		local size = 0.027
		Shapes.Point(b, middle + Vector3.xAxis * side * size * 0.6, Vector3.xAxis * side, 0, 0)
		Shapes.Row(b, 0, 0.1, 0, 2, 1)
		for ring = 1, 3 do
			local out = ring / 3
			for step = 0, 11 do
				local round = step / 12 * 2 * math.pi
				local way = Vector3.new(0, math.cos(round), math.sin(round)) * out
				local normal = (way + Vector3.xAxis * side * math.sqrt(math.max(1 - out * out, 0.02))).Unit
				Shapes.Point(b, middle + way * size + Vector3.xAxis * side * size * 0.6 * math.sqrt(1 - out * out), normal, 0, 0)
				Shapes.Row(b, 0, 0.1, 0, 2, 1 - out * 0.75)
				end
		end
		for step = 0, 11 do
			local after = (step + 1) % 12
			local function tri(x: number, y: number, z: number)
				if side < 0 then
					Shapes.Triangle(b, first + x, first + z, first + y)
				else
					Shapes.Triangle(b, first + x, first + y, first + z)
				end
			end
			tri(0, 1 + step, 1 + after)
			for ring = 0, 1 do
				local a, c = 1 + ring * 12, 1 + (ring + 1) * 12
				tri(a + step, c + step, a + after)
				tri(a + after, c + step, c + after)
			end
		end
	end
	local shape = Shapes.Finish(b, `SeaFish{kind}`, true)
	made[kind] = shape
	return shape
end

export type One = { Part: MeshPart, Middle: CFrame }

-- A fish `size` metres long. `kind` is "Orange" or "Striped".
function Fish.New(kind: string, size: number, seed: number, parent: Instance): One
	if ReplicatedStorage:FindFirstChild(SHADER_NAME) == nil then
		local shader = Instance.new("ShaderScript")
		shader.Name = SHADER_NAME
		shader.Source = SHADER
		shader.Parent = ReplicatedStorage
	end
	local name = `TuftSeaFish{kind}`
	local material = ReplicatedStorage:FindFirstChild(name) :: Material?
	if material == nil then
		local new = Instance.new("Material")
		new.Name = name
		new.Shader = SHADER_NAME
		new.Parent = ReplicatedStorage
		new:SetMaterialParameter("kind", if kind == "Orange" then 0 else 1)
		material = new
	end
	local shape = ShapeOf(kind)
	local part = Shapes.Part("Fish", shape, material :: Material, CFrame.identity, parent, Vector3.one * size)
	-- It jumps to the beginning of its way when the shot begins.
	part:SetAttribute("OnCut", true)
	part:SetMaterialParameter("phase", seed * 1.7)
	part:SetMaterialParameter("pace", 0.8 + 0.4 * Shapes.Chance(seed, 1, 3))
	part:SetMaterialParameter("size", size)
	return { Part = part, Middle = CFrame.new((shape.High + shape.Low) / 2 * size) }
end

-- Puts a fish's middle at a place in the world, looking the way it swims.
function Fish.Place(fish: One, at: CFrame, seconds: number)
	fish.Part.CFrame = at * fish.Middle
	fish.Part:SetMaterialParameter("clock", seconds)
end

return Fish
