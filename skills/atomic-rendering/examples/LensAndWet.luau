--!strict
-- A black hole lens with its glow, and a floor that the client script splashes and reads.

local lens = Instance.new("GravitationalLens")
lens.CFrame = CFrame.new(0, 5, -20)
lens.HorizonRadius = 1.5
lens.WarpRadius = 8
lens.Strength = 0.8
lens.Parent = workspace

local anchor = Instance.new("Part")
anchor.Anchored = true
anchor.Transparency = 1
anchor.CFrame = lens.CFrame
anchor.Parent = workspace

local glow = Instance.new("LightEmitter")
glow.Color = Color3.fromRGB(255, 160, 80)
glow.Range = 8
glow.Parent = anchor

local floor = Instance.new("MeshPart")
floor.Name = "Floor"
floor.MeshId = "engine.Plane"
floor.Size = Vector3.new(10, 0.1, 10)
floor.Anchored = true
floor.Parent = workspace

local wet = Instance.new("SurfaceWetness")
wet.DryTime = 30
wet.Parent = floor

print(`lens {lens.Shader}, horizon {lens.HorizonRadius}, floor dries in {wet.DryTime} s`)
