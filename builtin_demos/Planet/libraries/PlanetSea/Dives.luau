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
	-- An animal that the eye goes along with, from so many metres off.
	Watch: string?,
	Off: number?,
	-- Degrees of the lens, 66 if not said.
	Field: number?,
}

-- Found once on the map, by depth, warmth and rock.
local Dives: { Dive } = {
	{ Name = "Coral reef", Latitude = 21.70106, Longitude = 151.94536, Heading = 150, Pitch = -10, Over = 2.6 },
	{ Name = "Kelp wood", Latitude = -40.7491, Longitude = -66.66655, Heading = 90, Pitch = 4, Over = 3 },
	{ Name = "Seagrass", Latitude = 7.19678, Longitude = -154.1349, Heading = 30, Pitch = -6, Over = 1.4 },
	{ Name = "Open sea", Latitude = -0.546, Longitude = 158.619, Heading = 330, Pitch = 2, Under = 11, Watch = "Humpback Whale", Off = 19 },
	{ Name = "Whales from a boat", Latitude = -38.7801, Longitude = 16.40182, Heading = 330, Pitch = -4, Under = -4, Watch = "Orca", Off = 26 },
	{ Name = "Lake", Latitude = 24.48407, Longitude = -28.38592, Heading = 210, Pitch = -4, Over = 1.3 },
	{ Name = "River", Latitude = -7.10076, Longitude = -63.42593, Heading = 78, Pitch = -5, Over = 1 },
	{ Name = "Deep sea", Latitude = 43.54737, Longitude = -61.43598, Heading = 120, Pitch = -6, Over = 2.4 },
	{ Name = "Tide rocks", Latitude = 16.40818, Longitude = 151.42334, Heading = 300, Pitch = -14, Over = 2.3 },
	{ Name = "Crab beach", Latitude = -26.0038, Longitude = -95.175911, Heading = 56, Pitch = -17, Over = 1.2, Field = 24 },
}

return Dives
