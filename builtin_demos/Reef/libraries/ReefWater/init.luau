--!strict
-- The sea over the reef, its light, what drifts in it and how it sounds.

local Lighting = game:GetService("Lighting")

local Shots = require(script.Parent.ReefShow.Shots)
local Sea = require(script.Sea)

local Water = {}

local lens: DepthOfFieldEffect

function Water.Build(_stage: any)
	-- The hour and the latitude at which the sun stands where the shafts come from.
	local sun = Sea.Sun
	Lighting.ClockTime = 12 + math.deg(math.asin(sun.X)) / 15
	Lighting.GeographicLatitude = math.deg(math.atan2(sun.Z, sun.Y))
	Lighting.Brightness = Sea.Direct
	Lighting.OutdoorAmbient = Sea.Around
	Lighting.Ambient = Color3.new()
	local bloom = Instance.new("BloomEffect")
	bloom.Intensity = 0.35
	bloom.Threshold = 1.1
	bloom.Radius = 26
	bloom.Parent = Lighting
	lens = Instance.new("DepthOfFieldEffect")
	lens.Enabled = false
	lens.Parent = Lighting
	Sea.Make()
end

function Water.Step(clock: number, eye: CFrame)
	Sea.Step(clock, eye.Position)
	-- What the shot is about is sharp, and what is far behind it or close before it is not.
	local focus = Shots.View(clock).Focus
	lens.Enabled = focus > 0
	if focus > 0 then
		local camera = workspace.CurrentCamera :: Camera?
		lens.FocusDistance = focus
		lens.FocusRange = focus * 0.55
		lens.Radius = (if camera then camera.ViewportSize.Y else 720) / 170
		lens.Intensity = 1
	end
end

return Water
