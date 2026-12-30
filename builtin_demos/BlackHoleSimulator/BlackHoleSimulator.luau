--!strict
-- A black hole in a disk of burning gas, as it would really look.
--
-- Nothing of the hole or the disk is a part. A `GravitationalLens` holds the program of the module
-- `HoleLight`, which marches each ray of light along its bent way through the gas. The disk behind
-- the hole is seen over it and under it, stars behind it are pulled round it, and light that went
-- round the hole makes the thin ring at its edge.
--
-- The module `HoleShips` puts something beside it to measure it by: a ring ship that turns, a
-- small dark planet, and a wormhole. Through the wormhole stands another sky with a sun of its
-- own, and that sun lights the ship on this side.
local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

local HoleLight = require((script :: any).HoleLight)
local HoleShips = require((script :: any).HoleShips)
local DemoSet = require((script :: any).DemoSet)

-- Metres. The shadow in the sky looks 2.6 times as wide as the hole, and the disk ends at 13.
local HOLE = 5.5

Lighting.Brightness = 0
Lighting.Ambient = Color3.fromRGB(6, 6, 9)
Lighting.OutdoorAmbient = Color3.fromRGB(6, 6, 9)

local sky = Instance.new("SkyboxCompute")
sky.Name = "Deep Space"
sky.Shader = Enum.SkyboxComputeShader.Gradient
sky.ZenithColor = Color3.fromRGB(1, 1, 2)
sky.HorizonColor = Color3.fromRGB(1, 1, 2)
sky.GroundColor = Color3.fromRGB(1, 1, 2)
sky.SunSize = 0
sky.Parent = Lighting
local bloom = Instance.new("BloomEffect")
bloom.Intensity = 0.22
bloom.Threshold = 1
bloom.Radius = 28
bloom.Parent = Lighting

local lens = Instance.new("GravitationalLens")
lens.Name = "Black Hole Lens"
lens.HorizonRadius = HOLE
lens.WarpRadius = HOLE * 14.5
lens.Strength = 1
lens.Spin = 0.3
lens.Shader = HoleLight.Install()
lens.Parent = workspace

-- What the disk throws on everything near it.
local heart = Instance.new("Part")
heart.Name = "Heart"
heart.Size = Vector3.one
heart.Anchored = true
heart.CanCollide = false
heart.Visible = false
heart.Parent = workspace
local glow = Instance.new("PointLight")
glow.Name = "Disk Light"
glow.Color = Color3.fromRGB(255, 196, 150)
glow.Brightness = 26000
glow.Range = 320
glow.Shadows = false
glow.Parent = heart

DemoSet.HandTour(script, (script :: any).DemoTour)
local move = HoleShips(workspace)

local seconds = 0
RunService.Heartbeat:Connect(function(passed: number)
	seconds += math.clamp(passed, 0, 0.1)
	move(seconds)
end)
