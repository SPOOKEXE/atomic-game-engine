--!strict
-- The views of BouncedLight.luau, the ball that rolls through its rooms, and two keys that compare:
-- P turns the baked probes off and on, B goes through the light found in the picture itself.
local DemoViews = require((script :: any).DemoViews)

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")
local UserInputService = game:GetService("UserInputService")

-- The height of an eye is over the ground, in metres.
local VIEWS = {
	{ Name = "Room", Eye = Vector3.new(0.9, 1.7, 0.6), Aim = Vector3.new(-6, 0.9, -1.6) },
	{ Name = "Window", Eye = Vector3.new(-1.2, 1.7, -3), Aim = Vector3.new(-4.4, 0.6, 4) },
	{ Name = "Way", Eye = Vector3.new(-3.6, 1.6, -2.3), Aim = Vector3.new(6, 1.2, -1.8) },
	{ Name = "Back room", Eye = Vector3.new(2.4, 1.7, -3.4), Aim = Vector3.new(5.6, 0.8, 2.6) },
	{ Name = "Garden", Eye = Vector3.new(-3, 1.8, 12), Aim = Vector3.new(-1.6, 1.3, 0) },
}
local FLIGHT = {
	Vector3.new(4, 1.8, 12),
	Vector3.new(0.3, 1.7, 7),
	Vector3.new(0.2, 1.7, 2),
	Vector3.new(-1.4, 1.7, -1.6),
	Vector3.new(0.6, 1.7, -2.2),
	Vector3.new(3, 1.7, -2),
	Vector3.new(3.4, 1.7, 0.4),
}
DemoViews.Show(script, VIEWS, FLIGHT, 2.5)

-- The ball rolls this way and back. It is made here, so no bake has it standing in its light.
local WAY = {
	Vector3.new(0.25, 0.35, 8),
	Vector3.new(0.25, 0.35, 1),
	Vector3.new(-1.2, 0.35, -2.1),
	Vector3.new(4, 0.35, -2.1),
	Vector3.new(4, 0.35, 0.6),
}
local SPEED = 1.1
local ball = Instance.new("Part")
ball.Name = "Ball"
ball.Shape = Enum.PartType.Ball
ball.Size = Vector3.one * 0.7
ball.Color = Color3.fromRGB(230, 230, 230)
ball.Anchored = true
ball.CanCollide = false
ball.Parent = workspace

local length = 0
for index = 2, #WAY do
	length += (WAY[index] - WAY[index - 1]).Magnitude
end
local function PlaceAt(away: number): Vector3
	for index = 2, #WAY do
		local leg = WAY[index] - WAY[index - 1]
		if away <= leg.Magnitude then return WAY[index - 1] + leg.Unit * away end
		away -= leg.Magnitude
	end
	return WAY[#WAY]
end
local gone = 0
RunService.RenderStepped:Connect(function(step: number)
	gone = (gone + step * SPEED) % (length * 2)
	ball.Position = PlaceAt(if gone > length then length * 2 - gone else gone)
end)

local toggle = game:GetService("ReplicatedStorage"):WaitForChild("ToggleProbes", 10) :: RemoteEvent?
local QUALITIES = { Enum.BouncedLightQuality.Off, Enum.BouncedLightQuality.Half, Enum.BouncedLightQuality.Full }
UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if processed then return end
	if input.KeyCode == Enum.KeyCode.P then
		if toggle ~= nil then toggle:FireServer() end
	elseif input.KeyCode == Enum.KeyCode.B then
		local now = table.find(QUALITIES, Lighting.BouncedLight) or 1
		Lighting.BouncedLight = QUALITIES[now % #QUALITIES + 1]
		print(`light off the picture: {Lighting.BouncedLight.Name}`)
	end
end)
