--!strict
-- The camera of BlackHoleSimulator.luau. The disk and the ship move on the authority, the view is
-- each player's own. `DemoTour` says which keys it takes.
local DemoTour = require((script :: any).DemoTour)

local v = Vector3.new

DemoTour.Show(script, {
	{
		Name = "The disk",
		Seconds = 16,
		Eye = { v(-10, 11, 42), v(12, 7, 40), v(30, 4.5, 28) },
		Aim = { v(0, 0, 0) },
		FieldOfView = 46,
	},
	{
		Name = "Edge on",
		Seconds = 10,
		Eye = { v(-26, 3.4, 30), v(-38, 1.2, 10) },
		Aim = { v(0, 0.5, 0) },
		FieldOfView = 46,
	},
	{
		Name = "From the dock",
		Seconds = 10,
		Eye = { v(34.4, 9.6, 28.1), v(31.4, 8.8, 26.6) },
		Aim = { v(15.5, 6.2, 15.8) },
		FieldOfView = 56,
	},
	{
		Name = "Through the gate",
		Seconds = 10,
		Eye = { v(30.0, 8.6, 20.8), v(25.4, 8.0, 21.2) },
		Aim = { v(17.2, 7.7, 25.5) },
		FieldOfView = 60,
	},
}, { Name = "Black Hole Camera", NearPlaneZ = 0.01, FarPlaneZ = 600 })
