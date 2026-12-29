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
	-- A player's own graphics menu names a frame. It reads "" while the world's setting stands.
	Lighting.RenderingProfile = "Ray Traced Quality"
	print(`this player draws {Lighting.RenderingProfile}`)
end
