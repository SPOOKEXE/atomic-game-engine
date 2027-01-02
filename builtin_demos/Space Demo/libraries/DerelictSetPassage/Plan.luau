--!strict
-- The measures of the passage, for the walls, the sunbeams and the shots alike.
--
-- Set space: the corridor runs along -Z, its floor at 0, and the windows are on the right at
-- +X. Bays of one length stand between doorways. Doorway 0 is at z = 0 and bay 0, where shot 6
-- is, lies before it at +Z. Bay `n` lies between doorway n - 1 and doorway n.
local Plan = {
	-- From the middle to a wall, and up to the ceiling.
	Half = 1.55,
	-- How far lockers and racks stand out from the left wall.
	Locker = 0.4,
	High = 2.5,
	Bay = 3,
	-- Doorways, and bay 0 to its back wall. No more than this, or the bright room at the end
	-- is too small to draw the eye.
	Doors = 6,
	Back = 4.6,
	-- The opening of a doorway, and how thick the bulkhead round it is.
	DoorWide = 1.9,
	DoorHigh = 2.1,
	DoorLow = 0.06,
	DoorCorner = 0.44,
	DoorDeep = 0.34,
	-- The red lamps left of the doorways. Any higher and the frame of shot 7 cuts them.
	RedLampY = 1.86,
	-- The slot of a window: its middle, its size, the depth of the wall it is cut in and the
	-- bars that part it.
	WindowY = 1.74,
	WindowWide = 1.24,
	WindowHigh = 0.38,
	WindowDeep = 0.16,
	Panes = 3,
	Bar = 0.035,
	-- How much wider than its glass a slot is at each side; the frame of the glass stands there.
	Reveal = 0.035,
	-- Towards the sun. Low enough that a patch lies at the height of a hand on the far wall,
	-- and a little behind the camera, so patches go on ahead of the window they come from.
	Sun = Vector3.new(0.915, 0.29, 0.232).Unit,
}

-- The middle of bay `n` along Z.
function Plan.Middle(bay: number): number
	return Plan.Bay * (0.5 - bay)
end

return Plan
