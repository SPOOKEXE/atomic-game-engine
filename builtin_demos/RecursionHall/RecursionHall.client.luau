--!strict
-- The camera of RecursionHall.luau. `DemoTour`, which the demo hangs under this script, says which
-- keys it takes.
local DemoTour = require((script :: any).DemoTour)

local v = Vector3.new

DemoTour.Show(script, {
	{
		Name = "Between the mirrors",
		Seconds = 14,
		Eye = { v(3.4, 5.2, 11), v(0.4, 4.6, 9.4), v(-3.2, 5, 10.6) },
		Aim = { v(-1.6, 4.2, -13), v(0, 4.2, -13), v(1.6, 4.2, -13) },
		FieldOfView = 70,
	},
	{
		Name = "Side to side",
		Seconds = 10,
		Eye = { v(-5.2, 4, 9), v(-1, 3.4, 7.8) },
		Aim = { v(12, 3, 6.4) },
		FieldOfView = 66,
	},
	{
		Name = "The corner",
		Seconds = 10,
		Eye = { v(-6.4, 6.6, 0.6), v(-4.6, 5.6, 2.6) },
		Aim = { v(8.6, 2.6, 10.6) },
		FieldOfView = 78,
	},
	{
		Name = "The monitor",
		Seconds = 8,
		Eye = { v(5.6, 5, 2), v(3, 4.8, 0.6) },
		Aim = { v(-8, 4.4, -1.6) },
		FieldOfView = 58,
	},
}, { Name = "RecursionHallCamera", FarPlaneZ = 400 })
