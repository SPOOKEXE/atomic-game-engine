--!strict
-- Paint a mask, grow a layer on it, then fell one tree.

local masks = game:GetService("MaskService")
local vegetation = game:GetService("VegetationService")

local ground = Instance.new("Part")
ground.Name = "Ground"
ground.Anchored = true
ground.Size = Vector3.new(60, 1, 60)
ground.Position = Vector3.new(0, -0.5, 0)
ground.Parent = workspace

masks:Fill(ground, "Wood", 1, Vector3.yAxis)

local layer = Instance.new("VegetationLayer")
layer.Mask = "Wood"
layer.Species = "Oak, Birch, Fern, Meadow Grass"
layer.Temperature = 12
layer.Moisture = 0.6
layer.Seed = 3
layer.Parent = workspace

local trees = vegetation:GetPlantsNear(Vector3.zero, 30, layer, { Species = "Oak" })
print(`painted {masks:GetArea(ground, "Wood")} m2, {#trees} oaks`)
local felled = vegetation:Harvest(trees[1].Position, 2, layer, { Species = "Oak", MaxPlants = 1 })
print(`felled a {felled[1].Species}, {felled[1].Height} m tall`)
print(`restored {vegetation:Restore(layer)} clearings`)
