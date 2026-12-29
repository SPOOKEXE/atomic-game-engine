--!strict
-- A sea with a swell and a river, and the script asking the water its height.
local RunService = game:GetService("RunService")

local sea = Instance.new("WaterBody")
sea.Name = "Sea"
sea.Shape = Enum.WaterShape.Ocean
sea.Position = Vector3.zero
sea.Size = Vector3.new(1, 20, 1) -- an ocean reads only Y: its depth
sea.WaveModel = Enum.WaterWaveModel.Swell
sea.WaveHeight = 1.5
sea.WaveLength = 30
sea.Parent = workspace

local river = Instance.new("WaterBody")
river.Name = "River"
river.Shape = Enum.WaterShape.River
river.WaveModel = Enum.WaterWaveModel.Calm
river.Parent = workspace
for index, height in { 12, 11 } do
	local point = Instance.new("WaterPoint")
	point.Position = Vector3.new((index - 1) * 40, height, 500)
	point.Width = 8
	point.Depth = 2
	point.Speed = 3
	point.Parent = river
end

local frames = 0
RunService.Heartbeat:Connect(function()
	frames += 1
	if frames % 20 ~= 0 or frames > 80 then
		return
	end
	local here = workspace:GetWaterAt(Vector3.new(5, 0, 5))
	if here then
		print(`{here.Body.Name}: height {here.Height} rest {here.RestHeight} depth {here.Depth} normal {here.Normal}`)
	end
	local flowing = river:GetSurfaceAt(Vector3.new(20, 12, 500))
	if flowing then
		print(`river: height {flowing.Height} velocity {flowing.Velocity} rapids {flowing.Rapids}`)
	end
end)
