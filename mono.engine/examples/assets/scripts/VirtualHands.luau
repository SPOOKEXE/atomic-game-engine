--!strict
-- Two hands from another program: 21 points each, and a lamp that a pinch lights.
--
-- Features:
-- - The client half (client/DemoCameras/VirtualHands.client.luau) makes one virtual
--   device for each hand and takes what the device bridge brings for "hand.left" and
--   "hand.right".
-- - `PreprocessData` turns the tracker's picture space into the stage's.
-- - A profile makes the button `Pinched` of the number `Pinch`, with a gap between on
--   and off.
-- - A hand that is lost, or whose program stops, is taken off the stage.
--
-- Run it, and feed it from a second terminal:
--   client --script VirtualHands.luau --device-bridge 8740
--   python3 scripts/devices/hand_tracker.py --synthetic 60

local Lighting = game:GetService("Lighting")
local StarterPlayer = game:GetService("StarterPlayer")

Lighting.ClockTime = 20
Lighting.Brightness = 1
Lighting.Ambient = Color3.fromRGB(70, 74, 86)

local function block(name: string, size: Vector3, at: Vector3, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.Position = at
	part.Color = colour
	part.Anchored = true
	part.Parent = workspace
	return part
end

block("Floor", Vector3.new(24, 1, 12), Vector3.new(0, -0.5, 0), Color3.fromRGB(34, 35, 40))
block("Wall", Vector3.new(24, 10, 1), Vector3.new(0, 5, -4), Color3.fromRGB(24, 25, 30))

local scripts = assert(StarterPlayer:FindFirstChild("StarterPlayerScripts"), "no StarterPlayerScripts")
local eye = assert(scripts:FindFirstChild("DemoCamera"), "the demo's client half is missing")
eye:SetAttribute("Name", "HandsCamera")
eye:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, 4.5, 13), Vector3.new(0, 3.5, 0)))
