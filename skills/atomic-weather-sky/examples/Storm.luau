--!strict
-- A rain layer: its cloud, and what it says at two heights.

local Lighting = game:GetService("Lighting")

local weather = Instance.new("WeatherCompute")
weather.BaseHeightMetres = 600
weather.Coverage = 0.9
weather.PrecipitationRate = 20
weather.WindMetresPerSecond = Vector3.new(14, 0, 4)
weather.Domain = Enum.WeatherDomain.Horizon
weather.Parent = Lighting

local clouds = Instance.new("CloudCompute")
clouds.Source = weather
clouds.Shader = Enum.CloudComputeShader.Storm
clouds.Parent = Lighting

task.wait(0.5)
for _, height in { 2, 1200 } do
	local sample = weather:Sample(Vector3.new(0, height, 0))
	if sample then
		print(`at {height} m: {sample.TemperatureCelsius} C, rain {sample.LiquidMillimetresPerHour} mm/h, wind {sample.WindMetresPerSecond}`)
	else
		print(`at {height} m: no sample`)
	end
end
