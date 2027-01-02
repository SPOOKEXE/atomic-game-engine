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
	-- An animal that the eye goes along with, from so many metres off. The place is then the home of its group.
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
	-- These three are homes of groups that are there at any time.
	{ Name = "Open sea", Latitude = -0.34473, Longitude = 158.62417, Heading = 330, Pitch = 2, Under = 8, Watch = "Manta", Off = 7, Field = 46 },
	{ Name = "Beside a whale", Latitude = -0.25892, Longitude = 158.69499, Heading = 330, Pitch = 2, Under = 9, Watch = "Humpback Whale", Off = 13 },
	{ Name = "Whales from a boat", Latitude = -38.54312, Longitude = 16.24076, Heading = 330, Pitch = -4, Under = -4, Watch = "Orca", Off = 18 },
	{ Name = "Lake", Latitude = 24.48407, Longitude = -28.38592, Heading = 210, Pitch = -4, Over = 1.3 },
	-- A cold one, which carries little earth: in a brown one nobody sees past an arm.
	{ Name = "River", Latitude = -50.68399, Longitude = 32.92132, Heading = 20, Pitch = -5, Over = 0.9 },
	{ Name = "Deep sea", Latitude = 43.54737, Longitude = -61.43598, Heading = 120, Pitch = -6, Over = 2.4 },
	{ Name = "Mangrove shore", Latitude = 16.40796, Longitude = 151.42273, Heading = 70, Pitch = -17, Over = 2.3, Field = 52 },
}

return Dives
