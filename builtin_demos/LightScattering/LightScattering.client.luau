--!strict
-- The views of LightScattering.luau, and the keys that compare: X turns all scattering off and
-- on, N changes between evening and aurora. The world is the server's, so it hears of them.
local DemoViews = require((script :: any).DemoViews)

local ReplicatedStorage = game:GetService("ReplicatedStorage")
local UserInputService = game:GetService("UserInputService")

-- The height of an eye is over the ground, that of an aim over the sea.
local VIEWS = {
	{ Name = "Beach", Eye = Vector3.new(-3, 1.1, -4), Aim = Vector3.new(12, 2.6, 1) },
	{ Name = "Samples", Eye = Vector3.new(-13.5, 1.9, -24), Aim = Vector3.new(-6, 2.6, -24) },
	{ Name = "Clouds", Eye = Vector3.new(-10, 1.7, 4), Aim = Vector3.new(40, 21, -4) },
	{ Name = "Lamps", Eye = Vector3.new(-26, 3, 31), Aim = Vector3.new(-3, 5.4, 31) },
	{ Name = "Grains", Eye = Vector3.new(4, 0.45, -8), Aim = Vector3.new(6, 0.5, -7.6) },
}
local FLIGHT = {
	Vector3.new(-10, 3, -50),
	Vector3.new(-14, 2.4, -34),
	Vector3.new(-12, 2, -16),
	Vector3.new(-6, 1.4, 0),
	Vector3.new(-12, 2.4, 14),
	Vector3.new(-18, 3.4, 30),
	Vector3.new(-16, 4, 50),
}
DemoViews.Show(script, VIEWS, FLIGHT, 4)

local compare = ReplicatedStorage:WaitForChild("LightScatteringCompare") :: RemoteEvent
UserInputService.InputBegan:Connect(function(input: InputObject, processed: boolean)
	if not processed and (input.KeyCode == Enum.KeyCode.X or input.KeyCode == Enum.KeyCode.N) then
		compare:FireServer(input.KeyCode.Name)
	end
end)
