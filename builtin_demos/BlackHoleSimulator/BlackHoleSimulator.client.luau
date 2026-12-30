--!strict
-- The camera of BlackHoleSimulator.luau. The ships move on the authority, the view is each
-- player's own. `DemoTour` says which keys it takes.
local DemoTour = require((script :: any).DemoTour)

local v = Vector3.new

DemoTour.Show(script, {
	{
		Name = "The hole",
		Seconds = 18,
		Eye = { v(-40, 12, 92), v(-28, 9, 80), v(-14, 6, 72) },
		Aim = { v(-22, 1, 0), v(-14, 1, 0), v(-6, 1, 0) },
		FieldOfView = 46,
		Roll = { -14, -8 },
	},
	{
		Name = "The ring ship",
		Seconds = 12,
		Eye = { v(-66, 20, 56), v(-61, 18.5, 55) },
		Aim = { v(-42, 11, 20) },
		FieldOfView = 50,
		Roll = { 6, 2 },
	},
	{
		Name = "Down the disk",
		Seconds = 14,
		Eye = { v(-30, 9, 48), v(-22, 6, 46) },
		Aim = { v(-7, 7, 0), v(-4, 5, 0) },
		FieldOfView = 58,
		Roll = { -66, -58 },
	},
	{
		Name = "Edge on",
		Seconds = 12,
		Eye = { v(4, 3, 118), v(0, 7, 104) },
		Aim = { v(0, 0, 0) },
		FieldOfView = 40,
	},
	{
		Name = "Another sky",
		Seconds = 10,
		Eye = { v(66, 18.5, 66), v(62, 17.4, 60) },
		Aim = { v(50, 14.5, 46) },
		FieldOfView = 56,
	},
}, { Name = "Black Hole Camera", NearPlaneZ = 0.01, FarPlaneZ = 900 })
