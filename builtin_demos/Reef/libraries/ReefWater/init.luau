--!strict
-- The sea over the reef, its light, what drifts in it and how it sounds.

local Lighting = game:GetService("Lighting")

local Water = {}

function Water.Build(stage: any)
	Lighting.ClockTime = 12.8
	Lighting.GeographicLatitude = 8
	Lighting.Brightness = 3
	Lighting.OutdoorAmbient = Color3.fromRGB(110, 130, 140)
	local sea = Instance.new("WaterBody")
	sea.Name = "Sea"
	sea.Shape = Enum.WaterShape.Ocean
	sea.Position = Vector3.zero
	sea.Size = Vector3.new(400, 40, 400)
	sea.WaveModel = Enum.WaterWaveModel.Swell
	sea.WaveHeight = 0.5
	sea.WaveLength = 9
	sea.WindSpeed = 5
	sea.Color = Color3.fromRGB(6, 60, 90)
	sea.Turbidity = 0.03
	sea.Absorption = Color3.new(0.12, 0.03, 0.02)
	sea.Caustics = 2
	sea.Parent = stage.Root
end

return Water
