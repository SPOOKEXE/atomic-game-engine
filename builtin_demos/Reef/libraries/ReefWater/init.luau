--!strict
-- The sea over the reef, its light, what drifts in it and how it sounds.

local Lighting = game:GetService("Lighting")

local Shots = require(script.Parent.ReefShow.Shots)
local Drift = require(script.Drift)
local Sea = require(script.Sea)
local Sounds = require(script.Sounds)

local Water = {}

local lens: DepthOfFieldEffect

function Water.Build(stage: any)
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
	Drift.Make(stage.Root)
	Sounds.Make()
end

function Water.Step(clock: number, eye: CFrame)
	local camera = workspace.CurrentCamera :: Camera?
	local high = if camera then math.max(camera.ViewportSize.Y, 1) else 720
	local view = Shots.View(clock)
	Sea.Step(clock, eye.Position)
	Drift.Step(clock, eye, 2 * math.tan(math.rad(view.Fov / 2)) / high)
	Sounds.Step(clock, eye.Position)
	-- What the shot is about is sharp, and what is far behind it or close before it is not.
	lens.Enabled = view.Focus > 0
	if view.Focus > 0 then
		lens.FocusDistance = view.Focus
		lens.FocusRange = view.Focus * 0.55
		lens.Radius = high / 170
		lens.Intensity = 1
	end
end

return Water
