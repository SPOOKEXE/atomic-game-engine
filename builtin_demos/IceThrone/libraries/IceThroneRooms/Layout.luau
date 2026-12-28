--!strict
-- Every number of the two rooms, in the metres they were drawn in, where a person is 1.8 m high.
--
-- The engine's character is 5 m high, so the whole palace stands `SCALE` times larger in the world. `Layout.At` is the
-- only place where that happens: everything else speaks in drawn metres. North, where the throne is, is -Z.

local Layout = {}

Layout.SCALE = 2.75

-- A frame in the world for a place in drawn metres, turned by degrees about up.
function Layout.At(x: number, y: number, z: number, turned: number?): CFrame
	return CFrame.new(Vector3.new(x, y, z) * Layout.SCALE) * CFrame.Angles(0, math.rad(turned or 0), 0)
end

Layout.Throne = {
	West = -15,
	East = 15,
	North = -20,
	South = 18,
	-- Walls are bays of 5.5 m. Four have windows; the ones north of them stand behind the galleries.
	Bay = 5.5,
	Windows = { 14, 8.5, 3, -2.5 },
	Walls = { -8, -13.5, -19 },
	-- Tall pillars stand at the joints of the bays and carry the ribs of the vault.
	Joints = { 16.75, 11.25, 5.75, 0.25, -5.25 },
	WindowSill = 1.6,
	WindowHigh = 6.5,
	WindowWide = 3,
	ShortPillars = { -6, 0, 6 },
	ShortPillarX = 10.5,
	BrazierX = 3.2,
	BrazierZ = -9.5,
	Throne = Vector3.new(0, 2.4, -16.5),
	DaisHigh = 2.4,
	DaisSouth = -13,
	-- The arch behind the throne, a little in front of its glass.
	Niche = { Z = -20.6, HalfWide = 3.2, High = 9.6 },
	-- The dais stairs sweep on circles round (+-Turn.X, Turn.Z): from the floor at 0 degrees to the platform.
	StairTurn = { X = 0.6, Z = -11, Radius = 6.4, Wide = 2, Degrees = 48 },
	GalleryX = 12.5,
	GalleryHigh = 4.2,
	GalleryStairSouth = -8,
	GalleryStairNorth = -15,
	Medallion = 14,
	ChandelierTop = 14,
	-- How high the vault is over the floor, every metre from its crown to the wall. Read from arch_vaults.py.
	Vault = { 18, 17.87, 17.72, 17.56, 17.38, 17.17, 16.97, 16.75, 16.49, 16.21, 15.94, 15.63, 15.3, 14.8, 13.9, 11 },
}

-- The hall is eight bays of 8.8 m, so the middle of the third is the middle of the round medallion: its side doors
-- and pillars stand evenly about it.
Layout.Hall = {
	West = -14,
	East = 14,
	North = 20,
	South = 90.4,
	Bay = 8.8,
	Bays = 8,
	DrawnBay = 8,
	PillarX = 11,
	-- The foot of the flame on each pillar.
	Sconce = { X = 10.28, Y = -0.9 },
	-- The vault stands higher over the pillars than at the walls, where it springs.
	PillarStretch = 1.12,
	Vault = { 19, 18.87, 18.71, 18.54, 18.34, 18.12, 17.88, 17.61, 17.32, 17.01, 16.67, 16.31, 15.8, 14.86, 12 },
	Nave = -3.2,
	Platform = -1.6,
	Landing = 0,
	LandingRadius = 8.4,
	MedallionZ = 42,
	MedallionRadius = 10.4,
	HorseX = 8,
	HorseZ = 6,
	StairWide = 5,
	StairLong = 4,
	NorthStairs = 28,
	SouthStairs = 52,
	Compasses = { 62, 76 },
	CompassX = 6.5,
	Start = Vector3.new(0, -3.2, 87),
}

-- `Hinge` is how far south of the wall's middle the leaves turn.
Layout.Doorway = { Z = 19, HalfWide = 3, Hinge = 0.7, High = 13, Opened = 104 }

-- Where the moon stands: over the east windows and a little to the south, so that its shafts fall across the
-- medallion and towards the dais.
Layout.Moon = Vector3.new(0.8, 0.5, 0.33).Unit

return Layout
