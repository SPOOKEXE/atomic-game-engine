--!strict
-- The views and the flight of Oasis.luau, to look at its shores and to measure them.
-- `DemoViews`, which the demo hangs under this script, says how they are shown.
local DemoViews = require((script :: any).DemoViews)

-- Where the eye is and what it looks at, in metres from the world's zero. The height of
-- an eye is over the ground or the sea under it, that of an aim is over the sea.
local VIEWS = {
	{ Name = "Beach", Eye = Vector3.new(-6, 1.7, 71.5), Aim = Vector3.new(36, -1.9, 93) },
	{ Name = "Pebbles", Eye = Vector3.new(62, 1.7, 50), Aim = Vector3.new(92, -1.2, 56) },
	{ Name = "Rocks", Eye = Vector3.new(-62, 1.9, 50), Aim = Vector3.new(-90, -0.8, 56) },
	{ Name = "Cliff", Eye = Vector3.new(-100, 3, -18), Aim = Vector3.new(-76, 3.4, -52) },
	{ Name = "Lagoon", Eye = Vector3.new(48, 4.5, -48), Aim = Vector3.new(80, -3, -74) },
	{ Name = "Pool", Eye = Vector3.new(21, 1.7, 9), Aim = Vector3.new(-2, 2.6, -11) },
	{ Name = "From above", Eye = Vector3.new(105, 78, 165), Aim = Vector3.new(-4, 0, 4) },
	{ Name = "Arch", Eye = Vector3.new(26, 2.2, 18.6), Aim = Vector3.new(33, 6.2, 11) },
	{ Name = "Round mouth", Eye = Vector3.new(-4.6, 2, 51), Aim = Vector3.new(-2, 5, 60) },
}

-- The flight: places it goes over, in the same measure, each reached in the same time.
-- Along the beach, out over the breakers, round past rocks, cliff and reef, to the pool.
local FLIGHT = {
	Vector3.new(70, 3, 72),
	Vector3.new(40, 2.5, 70),
	Vector3.new(8, 2.5, 74),
	Vector3.new(-24, 3, 82),
	Vector3.new(-58, 3.5, 84),
	Vector3.new(-88, 4, 66),
	Vector3.new(-108, 4, 30),
	Vector3.new(-112, 4, -10),
	Vector3.new(-108, 5, -58),
	Vector3.new(-72, 7, -98),
	Vector3.new(-20, 6, -112),
	Vector3.new(34, 4, -98),
	Vector3.new(66, 2.5, -66),
	Vector3.new(60, 4, -34),
	Vector3.new(36, 3, -12),
	Vector3.new(20, 2, 2),
}

DemoViews.Show(script, VIEWS, FLIGHT, 5)
