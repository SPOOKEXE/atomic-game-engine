--!strict
-- A flat doorway in one world: a ball rolls in at one mouth and leaves at the other.
-- Server program only: it runs the physics that carries bodies through a throat.
local RunService = game:GetService("RunService")

local function Mouth(name: string, at: Vector3): Wormhole
	local mouth = Instance.new("Wormhole")
	mouth.Name = name
	mouth.CFrame = CFrame.new(at)
	mouth.Parent = workspace
	return mouth
end

local floor = Instance.new("Part")
floor.Anchored = true
floor.Size = Vector3.new(400, 2, 100)
floor.Position = Vector3.new(50, -1, 0)
floor.Parent = workspace

local near, far = Mouth("Near", Vector3.new(0, 3, 0)), Mouth("Far", Vector3.new(100, 3, 0))
-- The mouth that names the other one gives the throat its shape. Z is the way through.
near.Shape = Enum.WormholeShape.Box
near.Size = Vector3.new(3, 3, 0.05) -- half extents
near.Depth = 0.001
near.Softness = 0.001
near.Destination = far

local ball = Instance.new("Part")
ball.Size = Vector3.new(1, 1, 1)
ball.Position = Vector3.new(0, 0.5, -8)
ball.Anchored = false
ball.Parent = workspace
ball:SetLinearVelocity(Vector3.new(0, 0, 20))

local arm = workspace:GetWormholeArm(Vector3.new(0, 3, -8), Vector3.new(0, 0, 20))
if arm then
	print(`a line enters at {arm.EntryDistance} m and exits {arm.Exits} at {arm.ExitPosition}`)
end

local ticks = 0
RunService.Heartbeat:Connect(function()
	ticks += 1
	if ticks == 50 then
		print(`ball ends at {ball.Position}, sent from x 0`)
	end
end)
