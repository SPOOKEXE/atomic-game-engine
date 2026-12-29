--!strict
-- Stars and an aurora, with ambient light tinted to match since neither gives any.

local Lighting = game:GetService("Lighting")
Lighting.ClockTime = 0
Lighting.OutdoorAmbient = Color3.fromRGB(30, 70, 55)

local sky = Instance.new("SkyboxCompute")
sky.Shader = Enum.SkyboxComputeShader.Night
sky.Parent = Lighting

local stars = Instance.new("StarsEffect")
stars.Density = 0.6
stars.Twinkle = 0.4
stars.Parent = Lighting

local aurora = Instance.new("AuroraEffect")
aurora.Cover = 0.7
aurora.Brightness = 3
aurora.Speed = 2
aurora.Parent = Lighting

print(`stars {stars.Density} seed {stars.Seed}, aurora cover {aurora.Cover} speed {aurora.Speed}`)
