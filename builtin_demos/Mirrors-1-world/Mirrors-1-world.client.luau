--!strict
-- The camera of Mirrors-1-world.luau. `DemoTour`, which the demo hangs under this script, says which
-- keys it takes.
local DemoTour = require((script :: any).DemoTour)

local v = Vector3.new

DemoTour.Show(script, {
	-- It begins within the corridor, between its panes and within their width, so each pane's
	-- fitted frustum covers the other. A test holds that place.
	{
		Name = "The corridor",
		Seconds = 14,
		Eye = { v(5, 9, 27), v(2, 7.4, 23), v(-2, 6, 18) },
		Aim = { v(-1, 5.5, -30) },
		FieldOfView = 62,
	},
	{
		Name = "The gates",
		Seconds = 12,
		Eye = { v(4, 8, 22), v(-6, 6.5, 14) },
		Aim = { v(16, 4, -14), v(12, 4, -14) },
		FieldOfView = 60,
	},
	{
		Name = "Glass and lamps",
		Seconds = 10,
		Eye = { v(-15, 5.5, 25), v(-10, 4.4, 27) },
		Aim = { v(-4, 3, 8) },
		FieldOfView = 58,
	},
	{
		Name = "Swirl",
		Seconds = 10,
		Eye = { v(-14, 8, -12), v(8, 9, -14) },
		Aim = { v(-6, 7, 40), v(6, 7, 40) },
		FieldOfView = 70,
	},
}, { Name = "Viewer", FarPlaneZ = 1000 })
