--!strict
-- Small mushrooms that glow, in clusters. A few clusters are made once and shared. What they throw on the rock
-- near them is painted by `Air`, which is told where each cluster stands.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Shapes = require(script.Parent.Parent.TuftNature.Shapes)

local Glowcaps = {}

local Chance = Shapes.Chance
local TAU = 2 * math.pi

-- The first free row is what a point belongs to (0 stem, 1 top of a cap, 2 below a cap), how far out it is, and a number
-- of the mushroom's own.
local SHADER = [[
#pragma parameter vec3 glow = 0.10, 0.80, 0.98
#pragma parameter float strength = 1
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	vec4 own = i.Attributes[0];
	float facing = clamp(dot(normalize(i.Normal), i.View), 0.0, 1.0);
	float light;
	if (own.x < 0.5) light = mix(0.06, 0.55, own.y * own.y);
	// Brightest at the thin rim, where the light inside comes out.
	else if (own.x < 1.5) light = 0.42 + 0.95 * smoothstep(0.35, 1.0, own.y) + 0.35 * (1.0 - facing);
	else light = 1.25 + 0.3 * sin(own.w * 130.0) * smoothstep(0.1, 0.5, own.y);
	light *= 0.75 + 0.5 * own.z;
	o.Albedo = own.x < 0.5 ? vec3(0.25, 0.34, 0.36) : vec3(0.1, 0.3, 0.36);
	o.Roughness = 0.35;
	o.Emissive = mix(glow, vec3(0.55, 1.0, 1.0), clamp(light - 0.85, 0.0, 0.7)) * light * strength;
}
]]
local NAME = "TuftGlowcap"

local function mushroom(b: Shapes.Builder, foot: Vector3, tall: number, broad: number, lean: Vector3, own: number)
	local SIDES = 12
	local function at(t: number): Vector3
		return foot + Vector3.yAxis * tall * t + lean * tall * t * t
	end
	local head = at(1)
	local up = (Vector3.yAxis + lean * 1.6).Unit
	local right = up:Cross(Vector3.zAxis).Unit
	local front = right:Cross(up)
	-- Rings from the foot of the stem, up and out below the cap, round its rim and over its top.
	local rings: { { Middle: Vector3, Out: number, Kind: number, Way: Vector2, Far: number } } = {}
	for step = 0, 4 do
		local t = step / 4
		table.insert(rings, { Middle = at(t), Out = broad * (0.17 - 0.06 * t), Kind = 0, Way = Vector2.new(1, 0), Far = t })
	end
	for _, one in { Vector2.new(0.14, -0.02), Vector2.new(0.6, -0.05), Vector2.new(0.97, -0.17) } do
		table.insert(rings, { Middle = head + up * broad * one.Y, Out = broad * one.X, Kind = 2, Way = Vector2.new(0.1, -1), Far = one.X })
	end
	for _, one in { Vector2.new(1, -0.14), Vector2.new(0.9, 0.13), Vector2.new(0.66, 0.36), Vector2.new(0.34, 0.52), Vector2.new(0.01, 0.58) } do
		table.insert(rings, { Middle = head + up * broad * one.Y, Out = broad * one.X, Kind = 1, Way = Vector2.new(one.X, 1.05 - one.X * 0.8).Unit, Far = one.X })
	end
	local first = b.Count
	for _, ring in rings do
		for side = 0, SIDES do
			local angle = side / SIDES * TAU
			local way = right * math.cos(angle) + front * math.sin(angle)
			Shapes.Point(b, ring.Middle + way * ring.Out, (way * ring.Way.X + up * ring.Way.Y).Unit, 0, 0)
			Shapes.Row(b, 0, ring.Kind, ring.Far, own, side / SIDES)
		end
	end
	for index = 0, #rings - 2 do
		if rings[index + 1].Kind ~= rings[index + 2].Kind and rings[index + 1].Kind ~= 0 then
			-- Under side and top share the rim's place, not its light.
			continue
		end
		for side = 0, SIDES - 1 do
			local a = first + index * (SIDES + 1) + side
			local c = a + SIDES + 1
			Shapes.Triangle(b, a, c, a + 1)
			Shapes.Triangle(b, a + 1, c, c + 1)
		end
	end
end

local made: { [number]: Shapes.Shape } = {}

local function clusterOf(variant: number): Shapes.Shape
	local found = made[variant]
	if found then
		return found
	end
	local b = Shapes.New(3400)
	local count = 9 + variant * 2
	for index = 1, count do
		local out = math.sqrt((index - 0.5) / count) * 0.3
		local angle = index * 2.39996 + variant
		local tall = (0.1 + 0.15 * Chance(variant, index, 1)) * (1.25 - out * 1.6)
		local way = Vector3.new(math.cos(angle), 0, math.sin(angle))
		mushroom(b, way * out - Vector3.yAxis * 0.03, tall, 0.032 + 0.035 * Chance(variant, index, 2), way * (0.1 + 0.35 * Chance(variant, index, 3)), Chance(variant, index, 4))
	end
	local shape = Shapes.Finish(b, `Glowcaps{variant}`)
	made[variant] = shape
	return shape
end

-- One cluster, about 0.7 metres across at size 1, that stands on `at`.
function Glowcaps.Cluster(seed: number, at: CFrame, size: number, parent: Instance): MeshPart
	local material = ReplicatedStorage:FindFirstChild(NAME .. "Material") :: Material?
	if material == nil then
		local shader = Instance.new("ShaderScript")
		shader.Name = NAME
		shader.Source = SHADER
		shader.Parent = ReplicatedStorage
		local new = Instance.new("Material")
		new.Name = NAME .. "Material"
		new.Shader = NAME
		new.Parent = ReplicatedStorage
		material = new
	end
	local part = Shapes.Part("Glowcaps", clusterOf(seed % 4), material :: Material, at * CFrame.Angles(0, Chance(seed, 1, 8) * TAU, 0), parent, Vector3.one * size)
	part.CastShadow = false
	return part
end

return Glowcaps
