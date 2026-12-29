--!strict
-- A tornado in a weather layer, its wind near and far, and a funnel drawn from it.

local Lighting = game:GetService("Lighting")

local weather = Instance.new("WeatherCompute")
weather.Coverage = 0.9
weather.Parent = Lighting

local vortex = Instance.new("WeatherVortex")
vortex.Energy = 0.9
vortex.CoreRadiusMetres = 30
vortex.OriginMetres = Vector3.new(0, 0, -200)
vortex.TranslationMetresPerSecond = Vector3.zero
vortex.Parent = weather

local funnel = Instance.new("FogVolume")
funnel.Source = vortex
funnel.SourceChannel = Enum.VolumeChannel.Condensate
funnel.Bounds = Vector3.new(160, 360, 160)
funnel.Position = Vector3.new(0, 180, 0)
funnel.Steps = 64
funnel.Parent = workspace

task.wait(0.5)
for _, out in { 30, 600 } do
	local sample = vortex:SampleVortex(Vector3.new(out, 2, -200))
	if sample then
		print(`{out} m out: {sample.WindMetresPerSecond.Magnitude} m/s, influence {sample.Influence}`)
	else
		print(`{out} m out: no sample`)
	end
end
