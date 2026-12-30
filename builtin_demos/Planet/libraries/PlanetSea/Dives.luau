--!strict
-- One good place under water for each kind of life, on the map of Aurelia.

export type Dive = {
	Name: string,
	Latitude: number,
	Longitude: number,
	-- Where to look, in degrees from north, and in degrees up.
	Heading: number,
	Pitch: number,
	-- Metres of the eye over the bed, or else under the water.
	Over: number?,
	Under: number?,
}

-- Found once on the map, by depth, warmth and rock.
local Dives: { Dive } = {
	{ Name = "Coral reef", Latitude = 4.61706, Longitude = 43.67714, Heading = 210, Pitch = -8, Over = 2.4 },
	{ Name = "Kelp wood", Latitude = -40.7491, Longitude = -66.66655, Heading = 90, Pitch = 4, Over = 3 },
	{ Name = "Seagrass", Latitude = 7.19678, Longitude = -154.1349, Heading = 30, Pitch = -6, Over = 1.4 },
}

return Dives
