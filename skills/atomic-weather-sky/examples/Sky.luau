--!strict
-- A generated evening sky, air, and a cumulus layer that shadows the ground.

local Lighting = game:GetService("Lighting")
Lighting.ClockTime = 17.5

local sky = Instance.new("SkyboxCompute")
sky.Shader = Enum.SkyboxComputeShader.Sunset
sky.SunSize = 0.02
sky.Parent = Lighting

local air = Instance.new("Atmosphere")
air.Density = 0.3
air.Haze = 1.5
air.Parent = Lighting

local clouds = Instance.new("CloudCompute")
clouds.Shader = Enum.CloudComputeShader.Cumulus
clouds.Cover = 0.45
clouds.WindDirection = Vector2.new(1, 0.3)
clouds.WindSpeed = 12
clouds.ShadowStrength = 0.6
clouds.ShadowDistanceMetres = 3000
clouds.Parent = Lighting

print(`sky {sky.Shader.Name}, air {air.Density}, {clouds.Shader.Name} cover {clouds.Cover}, shadow {clouds.ShadowStrength}`)
