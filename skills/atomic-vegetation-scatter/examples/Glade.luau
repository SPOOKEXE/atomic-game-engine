--!strict
-- A meadow stack with paths on a slab, and a fur coat on a ball.

local ScatterService = game:GetService("ScatterService")
local ReplicatedStorage = game:GetService("ReplicatedStorage")

local function coatOn(name: string, shader: string, size: number, height: number, part: Part): Material
	local coat = Instance.new("Material")
	coat.Name = name
	coat.Shader = shader
	coat:SetMaterialParameter("size", size)
	coat:SetMaterialParameter("height", height)
	coat.Parent = ReplicatedStorage
	part.MaterialInstance = coat
	return coat
end

local ground = Instance.new("Part")
ground.Anchored = true
ground.Size = Vector3.new(8, 1, 8)
ground.Color = Color3.fromRGB(70, 56, 40)
ground.Parent = workspace

local wanted: ScatterStackInput = {
	Biomes = {
		{ Name = "Field", Noise = Enum.ShellNoise.Everywhere },
		{ Name = "Paths", In = "Field", Noise = Enum.ShellNoise.Ridges, Size = 3, Cover = 0.15, Claim = 1 },
	},
	Pieces = { { Name = "Grass", In = "Field", Shape = Enum.ShellShape.Tuft, Spacing = 0.12, Height = 0.6 } },
}
local stack = ScatterService:Read(wanted)
local meadow = coatOn("Meadow", "engine.Scatter", 1, 0.3, ground)
meadow:SetMaterialTexture("scatter", ScatterService:Write(stack))

local ball = Instance.new("Part")
ball.Shape = Enum.PartType.Ball
ball.Anchored = true
ball.Position = Vector3.new(0, 2, 0)
ball.Parent = workspace
local fur = Instance.new("Fur")
fur.Size, fur.Height = 1, 0.1
fur.Drawn = Enum.StrandDrawing.Curves
fur.Comb, fur.Clump, fur.Layers = 2, 0.5, 14
fur.Parent = ball

local here = ScatterService:GetBiomesAt(ground, Vector3.new(1, 0.5, 1))
assert(here, "the slab wears a stack")
print(`field {here.Field}, paths {here.Paths}, {#ScatterService:GetPresets()} presets`)
