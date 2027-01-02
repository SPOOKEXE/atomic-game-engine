--!strict
-- A ray tracing profile, what one change does to its name, then a named frame.

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

if RunService:IsServer() then
	Lighting.RaytraceProfile = Enum.RaytraceProfile.Balanced
	print(`{Lighting.RaytraceProfile.Name}: bounces {Lighting.RaytraceBounces}, gi {Lighting.RaytraceGlobalIllumination.Name}`)
	Lighting.RaytraceBounces = 6
	print(`after one change: {Lighting.RaytraceProfile.Name}`)
end


if RunService:IsClient() then
	-- A player's own graphics menu names a frame. It is `WorldSetting` while the world's own stands.
	Lighting.RenderingProfile = Enum.RenderingProfile.RayTracedQuality
	print(`this player draws {Lighting.RenderingProfile.Name}`)
end
