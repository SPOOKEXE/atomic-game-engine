--!strict
-- The bones of everything that moves in the cabin, numbered, and the places they turn about.
-- All places are in the car's frame: metres, -Z forwards, +X right, the ground at 0.

local Hand = require(script.Parent.Hand)

local Slots = {}

Slots.Root = 0
Slots.Wheel = 1
Slots.HandRight = 2
Slots.HandLeft = 2 + Hand.Count
local arms = 2 + 2 * Hand.Count
Slots.UpperRight, Slots.ForeRight = arms, arms + 1
Slots.UpperLeft, Slots.ForeLeft = arms + 2, arms + 3
Slots.Chest = arms + 4
Slots.ShoulderRight = arms + 5
Slots.ShoulderLeft = arms + 6
Slots.Head = arms + 7
Slots.Wiper = arms + 8
Slots.Brake = arms + 9
Slots.Shift = arms + 10
Slots.Lap = arms + 11

-- The slot on the other side of the driver, for shapes built once and mirrored.
function Slots.Other(slot: number): number
	if slot >= Slots.HandRight and slot < Slots.HandLeft then
		return slot + Hand.Count
	elseif slot >= Slots.UpperRight and slot <= Slots.ForeRight then
		return slot + 2
	elseif slot == Slots.ShoulderRight then
		return Slots.ShoulderLeft
	end
	return slot
end

Slots.WheelFrame = CFrame.new(-0.36, 0.83, -0.36) * CFrame.Angles(math.rad(-24), 0, 0)
Slots.RimRadius = 0.165
Slots.RimGirth = 0.0158
-- The driver's middle is off the car's, so his mirrored shapes are built round zero and moved here.
Slots.DriverX = -0.37
Slots.Shoulder = Vector3.new(0.185, 0.905, 0.17) -- the right one, from the driver's middle
Slots.UpperLength = 0.285
Slots.ForeLength = 0.262
Slots.Neck = Vector3.new(0, 0.975, 0.255)
Slots.Waist = Vector3.new(0, 0.5, 0.2)
-- Beside the rim, so that he sees his hand pull it.
Slots.BrakeFoot = Vector3.new(-0.078, 0.40, -0.27)
Slots.ShiftFoot = Vector3.new(0.055, 0.40, -0.20)
-- How far off the middle the right arm and hand lie at rest, where nothing else of the mesh is.
Slots.Aside = 0.5

return Slots
