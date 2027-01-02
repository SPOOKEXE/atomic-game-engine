--!strict
--!native
-- A glade with waterfalls: a brook comes down the wooded hill, falls over a first rock into the water of a shelf, and
-- leaves it over a curved wall eight metres high, in one wide fall with threads beside it and two that break on ledges.
-- They land in a deep pool, from which a creek runs down to the next river.
--
--   local ForestFall = require((script :: any).ForestFall)
--   local site = ForestFall.Find(land, toSun)
--   if site ~= nil then ForestFall.Build(site, land, { wood }) end
--
-- The rock is a mesh (`source/fall/make.py`) and all ground round it is laid to fit, so the glade is the same on every land
-- and only its place differs. Numbers here are in the frame of the glade: its origin is the middle of the pool at the
-- height of its water, the wall stands at -Z and whoever looks at it stands at +Z. Call it on the server.
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local Lighting = game:GetService("Lighting")
local MaskService = game:GetService("MaskService")
local VegetationService = game:GetService("VegetationService")

local GroundCover = require((script :: any).Parent.GroundCover)
local WildScout = require((script :: any).Parent.WildScout)
-- The meshes of its rock: the middle and the size of each, in metres.
local PIECES = require((script :: any).Rocks) :: { [string]: { Mesh: string, Middle: Vector3, Size: Vector3 } }

local ForestFall = {}

-- What `WildScout.Survey` answers.
type Place = { X: number, Z: number, Height: number, Slope: number, Down: Vector3, Wood: number, River: number, Inland: number }
type Land = { Places: { Place }, At: (x: number, z: number) -> Place?, Height: (x: number, z: number) -> number }
export type Site = {
	-- The frame of the glade over the world's zero.
	Frame: CFrame,
	-- Where the creek runs, from the pool on: the middle of its water.
	Creek: { Vector3 },
}

-- Metres from the water of the pool to the shelf.
local TOP = 8
-- The falls as `source/fall/make.py` has them: the angle on the wall, half the width of the notch, how much lower
-- than the shelf it leaves, how deep and fast the water comes
-- and its way below the edge as metres out from the wall, height over the pool and, where it is not the depth it left
-- the edge with, its depth. Over a ledge the way goes down, or whoever stands below it would see the water there
-- edge-on, as a cut between two falls. A step ends thin just over the pool, or it would take on the depth of its landing on the
-- way down and fall as one clear pane.
type Fall = { At: number, Half: number, Low: number, Depth: number, Speed: number, Way: { { number } } }
-- One point of the middle line of a river.
type Bend = { At: Vector3, Width: number, Depth: number, Speed: number }
local LEVEL = TOP - 0.3
-- Where a fall has landed its water lies a hand over the pool, or the pool would hide its foam.
-- From its foot on a fall has `DRIFTS` more points, along which its foam floats off.
local DRIFTS = 3
local FREE = { { 2.4, 0.1 }, { 6, 0.09 }, { 11, 0.085 }, { 16, 0.08 } }
local THIN = { { 1.5, 0.1 }, { 4, 0.09 }, { 8, 0.085 }, { 11, 0.08 } }
local FALLS: { Fall } = {
	{ At = -61, Half = 0.8, Low = 1.5, Depth = 0.1, Speed = 1.2, Way = FREE },
	{ At = -37, Half = 1.3, Low = 1.2, Depth = 0.1, Speed = 1.4, Way = { { 1.2, 3.95 }, { 2.05, 3.55, 0.05 }, { 2.75, 0.9, 0.05 }, { 2.95, 0.1 }, { 6.5, 0.09 }, { 11, 0.085 }, { 16, 0.08 } } },
	{ At = -14.5, Half = 0.4, Low = 0.5, Depth = 0.07, Speed = 0.8, Way = THIN },
	{ At = 4, Half = 2.9, Low = 0, Depth = 0.12, Speed = 1.6, Way = FREE },
	{ At = 21, Half = 0.45, Low = 0.8, Depth = 0.07, Speed = 0.8, Way = THIN },
	{ At = 49, Half = 1.4, Low = 1.3, Depth = 0.09, Speed = 1.1, Way = { { 1.3, 5.6 }, { 2.4, 5.1, 0.05 }, { 3.3, 3, 0.05 }, { 4.5, 2.5, 0.05 }, { 5.2, 0.9, 0.05 }, { 5.4, 0.1 }, { 8, 0.09 }, { 12, 0.085 }, { 16, 0.08 } } },
}
-- The water on the shelf that feeds them.
local SHELF = { Middle = Vector3.new(0, 0, -24), Half = Vector2.new(17, 6.5) }
-- The rock behind the shelf and the brook that comes over it: the middle of its curve and the height of its foot, as
-- `UPPER` of `make.py` has them, and the brook from its spring to where it lands.
local UPPER = { Middle = Vector3.new(-9, 7.8, -24), Radius = 9, Ends = 52, Half = 1.5 }
local BROOK: { { number } } = {
	{ -6.5, 16.1, -51 }, { -9.6, 15.9, -46 }, { -7.8, 15.72, -41 }, { -8.6, 15.55, -36.4 }, { -9, 15.5, -33.9 }, { -9, 15.25, -32.75 },
	{ -9, 13.8, -32.1 }, { -9, 13.35, -31.45, 0.05 }, { -9, 10.8, -31, 0.05 }, { -9, 10.35, -30.4, 0.05 }, { -9, 7.9, -29.7, 0.05 }, { -9, 7.8, -29.4 }, { -9, 7.78, -27.5 }, { -8.5, 7.76, -25 },
}
-- Where the creek leaves the pool, and metres of ground that are laid anew, from the middle.
local MOUTH = Vector3.new(-7, 0, 11.5)
local REACH = 58
-- As far, in metres, trees go that stand between the falls and a low sun. Those further off are lower than its light.
local LANE = 150

-- Stones that fell from the wall: the piece, where it lies, how it is turned, its size and its lean.
local STONES: { { any } } = {
	-- At the foot of the falls, where the water breaks on them.
	{ "block_3", -10.4, 0.1, -2.6, 40, 1.1, 8 }, { "block_2", -6.5, 0.1, -6.1, 110, 1.2, -10 }, { "block_2", 6.9, 0.1, -9, 20, 1.4, 6 },
	{ "block_3", 3.9, -0.1, -8.9, 200, 1.05, -6 }, { "block_3", -5.2, 0.05, -9.9, 75, 0.95, 0 },
	{ "block_2", -3.3, -0.1, -9.2, 215, 0.95, 5 }, { "block_4", 3.3, 0, -8.7, 60, 1.5, 0 }, { "block_3", 10.2, -0.35, -3.4, 140, 1.15, -7 },
	-- On the ledges, beside the water and never in its way: it has to be seen to go over the lip.
	{ "block_1", 11.27, 5.02, -7.79, 93, 0.64, 10 }, { "block_4", 9.23, 5.03, -9.89, 13, 0.8, 13 }, { "block_1", 7.33, 2.39, -8.13, 221, 0.78, -15 }, { "block_1", 10.01, 2.39, -6.79, 155, 0.68, 7 },
	{ "block_1", -7.69, 3.49, -7.4, 272, 0.6, 6 }, { "block_4", -6.28, 3.39, -9.71, 56, 1.1, 12 },
	-- On the edge, between one lip and the next, sunk in its ground.
	{ "block_3", -12.3, 6.4, -8.2, 20, 0.95, 6 }, { "block_2", -10.28, 6.9, -10.6, 81, 1.12, -2 }, { "block_3", -5.6, 7.6, -12.8, 150, 0.9, 5 },
	{ "block_1", -7, 7.7, -13.6, 60, 1.2, 0 }, { "block_3", 7.32, 7.94, -13.37, 39, 0.61, -3 }, { "block_3", 9.4, 7.15, -12, 150, 0.8, 7 },
	{ "block_1", 7.9, 7.9, -13.6, 130, 1.3, 0 },
	-- Broken off the wall and lying where it fell.
	{ "block_3", -4.7, -0.2, -10.7, 260, 1.45, 9 }, { "block_3", 6.1, 0.1, -10.2, 130, 1.35, -12 }, { "block_2", 5.2, 0, -8.9, 300, 0.9, 6 },
	-- On both sides of the brook over the upper rock, and at its spring.
	{ "block_3", -12.6, 15.3, -34.2, 40, 1.1, 6 }, { "block_2", -5.7, 15.3, -34, 200, 1.4, -5 }, { "block_1", -11.2, 15.5, -36.5, 90, 1.4, 0 },
	{ "block_2", -5.6, 15.7, -39.5, 310, 1.1, 5 }, { "block_3", -12, 15.8, -43.5, 160, 0.9, 0 }, { "block_3", -6.8, 16.3, -53, 70, 1.3, 8 }, { "block_2", -4.3, 16.1, -50.4, 20, 1.2, 0 },
	{ "block_2", -12.2, 7.7, -29, 50, 1.3, 6 }, { "block_3", -5.4, 7.6, -29.4, 240, 0.9, 0 },
	{ "block_3", -0.9, 8.3, -29.1, 200, 1.9, 14 }, { "block_3", 3.4, 7.9, -29.6, 80, 1.5, -8 },
	-- Broken off the hill beside the upper rock, one on the other, where the slope is too steep for earth.
	{ "block_3", 1.3, 11.1, -31.9, 35, 1.7, 10 }, { "block_3", 3.9, 10.6, -31.8, 125, 1.6, -8 }, { "block_2", -0.7, 12.4, -32.7, 70, 1.6, 6 }, { "block_2", 2.6, 13.2, -33.8, 200, 1.7, 5 },
	{ "block_3", -0.6, 14.3, -33.8, 160, 1.1, -6 }, { "block_1", 4.7, 12.9, -34, 20, 1.7, 0 }, { "block_4", 0.7, 14.5, -34.2, 80, 1.8, 0 }, { "block_1", 0.2, 9.6, -30.3, 110, 1.5, 4 },
	-- In the lips, so that water parts there and does not go over a straight edge.
	{ "block_4", -6.65, 6.25, -9.7, 40, 1.3, 0 }, { "block_4", -7.6, 6.18, -8.75, 100, 1.1, 0 }, { "block_4", -0.5, 7.5, -14.95, 15, 1.35, 0 }, { "block_4", 2.1, 7.45, -14.85, 80, 1.15, 0 }, { "block_4", 3.2, 7.45, -14.6, 140, 1.25, 0 },
	{ "block_4", -9.5, 15.25, -33.15, 30, 1.1, 0 },
	-- They hold the water of the stepped fall in its bed.
	{ "block_3", 10.96, 4.89, -7.37, 109, 0.45, -6 }, { "block_1", 8.19, 4.27, -9.13, 208, 0.5, -7 }, { "block_2", 9.64, 2.46, -6.92, 246, 0.46, 1 }, { "block_3", 6.3, -0.15, -3.6, 65, 0.6, 6 },
	-- Along the near bank, half sunk, so it has no straight edge.
	{ "block_2", 1.2, -0.05, 11, 35, 0.95, 4 }, { "block_4", 2.6, -0.05, 10.5, 110, 1.3, 0 }, { "block_1", 4.3, 0, 10.3, 200, 0.9, 3 }, { "block_4", 5.6, 0, 9.5, 20, 1.1, 0 },
	{ "block_1", -1.3, -0.05, 11.2, 80, 0.8, 0 }, { "block_3", 6.9, -0.1, 9, 300, 0.6, 0 },
	-- In the pool and on its banks, as the last flood left them.
	{ "block_3", -11.4, 0, 5.2, 15, 1.4, 11 }, { "block_2", -9.2, 0.1, 7.6, 160, 1.2, 0 }, { "block_4", -7.6, -0.1, 6.3, 70, 1.6, 0 },
	{ "block_2", 11.4, -0.25, 2.4, 25, 1.9, 4 }, { "block_3", 12.6, 0.3, 4.6, 80, 1.25, 4 }, { "block_3", 10.3, 0, 7.6, 230, 1.0, -5 }, { "block_4", 8.6, 0.05, 7.7, 130, 1.7, 0 },
	{ "block_2", 3.4, 0.35, 11.9, 45, 1.15, 0 }, { "block_4", 5.2, 0.2, 11.2, 10, 1.5, 0 }, { "slab_2", 0.2, 0.2, 12, 80, 1.1, 3 },
	{ "block_1", -1.9, 0.3, 12.2, 200, 1.3, 0 }, { "block_3", 13.6, 0.75, 9.4, 300, 0.9, 6 },
	-- Steps in the mouth of the creek.
	{ "slab_3", -7.4, -0.35, 13.4, 28, 1, 0 }, { "block_1", -10.1, 0.1, 13, 100, 1.2, 0 }, { "block_2", -4.9, 0.15, 13.6, 250, 0.9, 0 },
}

-- What bears those of the pool, whose bed lies far below them: boulders that stand on it and end just under the water, in
-- the same terms. Raised ground would shine up through the dark water.
local BEARERS: { { any } } = {
	{ "block_3", -10.1, -1.42, -2.87, 26, 1.6, 4 }, { "block_3", -6.5, -1.42, -6.34, 26, 1.6, 4 }, { "block_3", 3.56, -1.53, -8.96, 188, 1.55, -3 },
	{ "block_3", -3.25, -1.45, -9.32, 23, 1.58, -1 }, { "block_3", 10.4, -1.49, -3.43, 187, 1.5, -4 }, { "block_3", 5.62, -1.47, -10.72, 137, 1.62, 0 },
	{ "block_3", 5.35, -1.57, -9.02, 175, 1.5, 1 }, { "block_3", 6.71, -1.47, -3.1, 8, 1.57, 2 },
}

-- Where bushes stand on the edge between the falls: the angle on the wall and metres in front of the edge.
local BUSHES: { { number } } = {
	{ -80, -1 }, { -72, -1.4 }, { -67, -0.5 }, { -52, -1.6 }, { -48, -0.4 }, { -45, -1.7 }, { -29, -1.2 }, { -22, -1.3 }, { -19.5, -0.4 },
	{ 27, -1.3 }, { 34, -1.4 }, { 38, -0.4 }, { 62, -1 }, { 67, -0.2 }, { 73, -1 }, { 80, -0.8 },
}
-- And where they stand on the slopes beside the upper rock, from the middle of the glade, so that no bare earth shows.
local SLOPES: { { number } } = {
	{ -0.6, -30.6 }, { 0.9, -29.4 }, { 1.2, -31.6 }, { 2.4, -30.4 }, { 3.2, -28.6 }, { 3.6, -32 }, { 4.6, -30.2 }, { 5.6, -28.4 }, { 6.2, -31.4 }, { 7.4, -29.6 },
	{ -16.4, -30.2 }, { -17.6, -28.6 }, { -18.2, -31 }, { -19.4, -29.4 }, { -16.8, -32.4 }, { -20.6, -31.2 },
}

-- The engine's own sixteen pictures of thrown water, which comes apart as it ages.
local SPRAY = "engine.Spray"

-- What stands in the moss of the rock, in metres: clover in patches with its white heads, rosettes and starflowers in
-- others, and thin grass. `Face` leaves out what has no moss to stand in.
local GREEN = table.concat({
	"scatter:layers=28;shade=0.55",
	"biome=Moss;noise=Everywhere",
	"biome=Clover;in=Moss;size=1.3;detail=3;cover=0.55;edge=0.4",
	"biome=Stars;in=Moss;size=0.8;detail=3;cover=0.4;edge=0.5;seed=7",
	"piece=Clover;in=Clover;shape=Ring;spacing=0.085;width=1;height=0.62;count=3;rows=1;leaf=1.05;point=0;cup=0.03;spots=0.7;uneven=0.45;root=0.02,0.045,0.014;tip=0.058,0.115,0.032",
	"piece=Low clover;in=Clover;shape=Ring;spacing=0.055;width=1;height=0.42;count=3;rows=1;leaf=1.05;point=0;cup=0.02;spots=0.6;root=0.015,0.035,0.011;tip=0.043,0.09,0.026",
	"piece=Clover heads;in=Clover;shape=Bloom;spacing=0.2;density=0.28;width=0.38;height=1;count=14;rows=4;leaf=0.4;point=0.6;cup=0.6;stem=0.12;head=0.3;root=0.4,0.26,0.28;tip=0.78,0.74,0.7",
	"piece=Rosette;in=Stars;shape=Ring;spacing=0.12;density=0.7;width=1;height=0.45;count=8;rows=2;leaf=0.42;point=0.5;cup=0.2;root=0.028,0.055,0.02;tip=0.08,0.14,0.045",
	"piece=Starflower;in=Stars;shape=Bloom;spacing=0.13;density=0.35;width=0.42;height=0.72;count=5;rows=1;leaf=0.62;point=0.3;cup=0.2;stem=0.1;head=0.3;root=0.8,0.78,0.6;tip=0.85,0.85,0.8;heart=0.75,0.5,0.05",
	-- The moss itself: once the engine has found the plants of a coat it draws no fur between them.
	"piece=Cushion;in=Moss;shape=Tuft;spacing=0.05;density=1;width=1;height=0.4;count=9;leaf=0.5;lean=0.5;uneven=0.6;vary=0.5;root=0.008,0.016,0.003;tip=0.09,0.15,0.026",
	"piece=Long moss;in=Moss;shape=Tuft;spacing=0.085;density=0.6;width=1;height=0.55;count=10;leaf=0.4;lean=0.7;uneven=0.6;vary=0.6;root=0.010,0.018,0.004;tip=0.135,0.19,0.037",
	"piece=Grass;in=Moss;shape=Tuft;spacing=0.12;density=0.14;height=0.5;count=5;leaf=0.35;lean=0.12;root=0.03,0.06,0.015;tip=0.12,0.17,0.045",
}, "|")

-- What is painted for the plants of the banks and for those of the rock.
local BANK, LEDGES, EDGE, SEAM = "Fall bank", "Fall ledges", "Fall edge", "Fall seam"
local MILD = { 0, 6, 22, 30 }
local ANY = { 0, 0, 1, 1 }
local PLANTS: { [string]: { [string]: any } } = {
	-- One stands alone and near the eye, so its leaves are leaves and no sprays of them.
	["Fall Oak"] = {
		Form = "Tree",
		Stratum = "Canopy",
		Crown = "Round",
		Leaf = "Lobed",
		Size = { Height = 12, Spread = 4.6, SizeVariation = 0 },
		Stem = { StemRadius = 0.3, RootFlare = 0.8, BareStem = 0.5, Lean = 0, Crook = 0.6, BarkColor = "#4e463b", BarkAccent = "#2f2a24" },
		Branches = { BranchCount = 34, BranchAngleLow = 100, BranchAngleHigh = 40, BranchDroop = 0.3, LightSeeking = 0.3, TwigCount = 9, TwigLength = 0.4, TwigDroop = 0.3 },
		Leaves = { LeafCount = 12000, LeafLength = 0.15, LeafWidth = 0.6, LeafDroop = 0.4, LeafColor = "#36501f", LeafAccent = "#5c7a2f", Translucency = 1 },
		Placement = { Abundance = 0 },
	},
	-- Round bushes of all sizes on the edge, with long shoots that hang over it.
	["Fall Shrub"] = {
		Form = "Shrub",
		Stratum = "Understory",
		Leaf = "Ovate",
		Size = { Height = 1.5, Spread = 1.2, SizeVariation = 0.5, Stems = 9 },
		Stem = { StemRadius = 0.016, BareStem = 0.03, Lean = 52, Crook = 0.4, BarkColor = "#5b4d3e", BarkAccent = "#3a3028" },
		Branches = { BranchCount = 54, BranchAngleLow = 95, BranchAngleHigh = 45, BranchDroop = 0.5, TwigCount = 4, TwigDroop = 0.5 },
		Leaves = { LeafCount = 2600, LeafLength = 0.09, LeafWidth = 0.6, LeafDroop = 0.5, LeafColor = "#31501d", LeafAccent = "#5f7e33", Translucency = 0.9 },
		Niche = { Temperature = MILD, Moisture = ANY, Fertility = ANY, Light = ANY, Slope = { 0, 0, 50, 68 } },
		Placement = { Abundance = 3, Spacing = 0.8, PatchStrength = 0, Collision = 0 },
		Wind = { Flexibility = 0.7 },
	},
	-- White stars over dark leaves, in drifts.
	["Fall Anemone"] = {
		Form = "Flower",
		Stratum = "Ground",
		Size = { Height = 0.3, Spread = 0.26, SizeVariation = 0.3, Stems = 7 },
		Stem = { StemRadius = 0.002, Lean = 18 },
		Blades = { BladeCount = 12, BladeWidth = 0.03, BladeBend = 0.8 },
		Leaves = { LeafColor = "#2c4a1e", LeafAccent = "#4a6a2c" },
		Flowers = { FlowerCount = 9, PetalCount = 7, PetalLength = 0.034, PetalWidth = 0.6, PetalCup = 24, PetalColor = "#d6d8d8", PetalAccent = "#e2e0e2", CenterColor = "#c8b040", CenterSize = 0.28, BloomStart = 0, BloomEnd = 1 },
		Niche = { Temperature = MILD, Moisture = ANY, Fertility = ANY, Light = ANY, Slope = { 0, 0, 40, 55 } },
		Placement = { Abundance = 0.9, Spacing = 0.22, PatchSize = 3.6, PatchStrength = 1, Collision = 0 },
		Wind = { Flexibility = 0.8 },
	},
	-- Pink and taller, a few together.
	["Fall Campion"] = {
		Form = "Flower",
		Stratum = "Ground",
		Size = { Height = 0.5, Spread = 0.24, SizeVariation = 0.35, Stems = 5 },
		Stem = { StemRadius = 0.0026, Lean = 16 },
		Blades = { BladeCount = 12, BladeWidth = 0.028, BladeBend = 0.7 },
		Leaves = { LeafColor = "#34501f", LeafAccent = "#55702f" },
		Flowers = { FlowerCount = 9, PetalCount = 5, PetalLength = 0.042, PetalWidth = 0.75, PetalCup = 30, PetalColor = "#d8749a", PetalAccent = "#eab0c4", CenterColor = "#e8dcc0", CenterSize = 0.22, BloomStart = 0, BloomEnd = 1 },
		Niche = { Temperature = MILD, Moisture = ANY, Fertility = ANY, Light = ANY, Slope = { 0, 0, 40, 55 } },
		Placement = { Abundance = 0.8, Spacing = 0.26, PatchSize = 3, PatchStrength = 1, Collision = 0 },
		Wind = { Flexibility = 0.8 },
	},
	-- Clouds of tiny white flowers over the rest.
	["Fall Spray"] = {
		Form = "Flower",
		Stratum = "Understory",
		Size = { Height = 0.95, Spread = 0.42, SizeVariation = 0.3, Stems = 4 },
		Stem = { StemRadius = 0.003, Lean = 18 },
		Blades = { BladeCount = 18, BladeWidth = 0.05, BladeBend = 0.8 },
		Leaves = { LeafColor = "#35521f", LeafAccent = "#56742f" },
		Flowers = { FlowerCount = 60, FlowerSpike = 0.12, PetalCount = 5, PetalLength = 0.014, PetalWidth = 0.8, PetalCup = 24, PetalColor = "#cfd1c9", PetalAccent = "#dcdcd6", CenterColor = "#c8c890", CenterSize = 0.2, BloomStart = 0, BloomEnd = 1 },
		Niche = { Temperature = MILD, Moisture = ANY, Fertility = ANY, Light = ANY, Slope = { 0, 0, 40, 55 } },
		Placement = { Abundance = 0.5, Spacing = 0.6, PatchSize = 4, PatchStrength = 0.9, Collision = 0 },
		Wind = { Flexibility = 0.8 },
	},
	["Fall Fern"] = {
		Form = "Fern",
		Stratum = "Understory",
		Size = { Height = 0.34, Spread = 0.42, SizeVariation = 0.5 },
		Leaves = { LeafCount = 11, LeafLength = 0.55, LeafWidth = 0.34, LeafDroop = 0.95, LeafColor = "#2f4c1c", LeafAccent = "#54702c", Translucency = 0.8 },
		Niche = { Temperature = MILD, Moisture = ANY, Fertility = ANY, Light = ANY, Slope = { 0, 0, 48, 64 } },
		Placement = { Abundance = 2, Spacing = 0.4, PatchSize = 2.2, PatchStrength = 0.6, SlopeAlign = 0.6, Collision = 0 },
		Wind = { Flexibility = 0.7 },
	},
	-- Leaves that stand up from those that are only painted.
	["Fall Leaves"] = {
		Form = "Litter",
		Stratum = "Ground",
		Size = { Height = 0.045, Spread = 0.8, SizeVariation = 0.35 },
		Blades = { BladeCount = 46, BladeWidth = 0.06 },
		Leaves = { LeafColor = "#41352a", LeafAccent = "#73634b", AutumnColor = "#5f442e", Evergreen = 1, Translucency = 0.1 },
		Niche = { Temperature = MILD, Moisture = ANY, Fertility = ANY, Light = ANY, Slope = { 0, 0, 50, 68 } },
		Placement = { Abundance = 5, Spacing = 0.2, PatchSize = 3, PatchStrength = 0.3, SlopeAlign = 1, Sink = 0, Collision = 0 },
		Wind = { Flexibility = 0 },
	},
	["Fall Ivy"] = {
		Form = "Grass",
		Stratum = "Ground",
		Size = { Height = 0.16, Spread = 0.36, SizeVariation = 0.5 },
		Blades = { BladeCount = 26, BladeWidth = 0.02, BladeBend = 1 },
		Leaves = { LeafColor = "#33501e", LeafAccent = "#5c7630", Translucency = 0.7 },
		Niche = { Temperature = MILD, Moisture = ANY, Fertility = ANY, Light = ANY, Slope = { 0, 0, 50, 68 } },
		Placement = { Abundance = 4, Spacing = 0.18, PatchSize = 1.6, PatchStrength = 0.7, SlopeAlign = 0.5, Collision = 0 },
		Wind = { Flexibility = 0.8 },
	},
}

-- The world's zero as it lies now.
local function now(): Vector3
	return WildScout.Zero()
end

local function smooth(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end
local function radius(angle: number): number
	local a = math.rad(angle)
	local bays = 1 - smooth(60, 90, math.abs(angle))
	return 13 + (0.9 + 0.6 * bays) * math.sin(2.3 * a + 0.8) + (0.6 + 0.3 * bays) * math.sin(5.1 * a + 2)
end
local function out(angle: number, metres: number, height: number): Vector3
	local a, r = math.rad(angle), radius(angle) - metres
	return Vector3.new(math.sin(a) * r, height, -math.cos(a) * r)
end

-- Whether a piece of the wall has its own shape already: there is rock, but not up to all four corners of its box.
local function isRead(wall: BasePart): boolean
	local only = RaycastParams.new()
	only.FilterType = "Include"
	only.FilterDescendantsInstances = { wall }
	local half = wall.Size / 2
	local function hit(x: number, z: number, down: number): boolean
		local over = wall.CFrame:PointToWorldSpace(Vector3.new(x * half.X * 0.98, half.Y + 1, z * half.Z * 0.98))
		return workspace:Raycast(over, Vector3.new(0, -down, 0), only) ~= nil
	end
	local corners = 0
	for _, corner in { Vector2.new(1, 1), Vector2.new(-1, 1), Vector2.new(1, -1), Vector2.new(-1, -1) } do
		corners += if hit(corner.X, corner.Y, 1.2) then 1 else 0
	end
	if corners == 4 then
		return false
	end
	-- In its first frame a part has no body at all.
	for x = -0.8, 0.8, 0.4 do
		for z = -0.8, 0.8, 0.4 do
			if hit(x, z, 2 * half.Y + 1) then
				return true
			end
		end
	end
	return false
end

-- The way each fall takes, from the middle of the shelf's water on.
local function wayOf(fall: Fall): { Vector3 }
	local way = {}
	local lip = out(fall.At, 0, LEVEL)
	local spring = Vector3.new(math.clamp(lip.X * 1.05, -13, 13), LEVEL, SHELF.Middle.Z + 2)
	table.insert(way, spring)
	-- Down to its notch, and out over the edge.
	for _, metres in { -5, -2.4, -0.35 } do
		table.insert(way, out(fall.At, metres, LEVEL - fall.Low * smooth(-5, 0, metres)))
	end
	-- It bends over the rock of the lip, and does not go on as a pane in the air.
	table.insert(way, out(fall.At, 0.4, LEVEL - fall.Low - 0.22))
	for _, step in fall.Way do
		table.insert(way, out(fall.At, step[1], step[2]))
	end
	return way
end

-- Metres from a point to a way, level, and how high the way is there.
local function beside(way: { Vector3 }, x: number, z: number): (number, number)
	local best, height = math.huge, 0
	for index = 2, #way do
		local a, b = way[index - 1], way[index]
		local ax, az, dx, dz = a.X, a.Z, b.X - a.X, b.Z - a.Z
		local along = math.clamp(((x - ax) * dx + (z - az) * dz) / math.max(dx * dx + dz * dz, 1e-6), 0, 1)
		local away = math.sqrt((x - ax - dx * along) ^ 2 + (z - az - dz * along) ^ 2)
		if away < best then
			best, height = away, a.Y + (b.Y - a.Y) * along
		end
	end
	return best, height
end

local CHANNELS = {} :: { { Way: { Vector3 }, Half: number, Deep: number } }
for _, fall in FALLS do
	local way = wayOf(fall)
	-- Up to the wall only: from there the rock is the bed.
	table.insert(CHANNELS, { Way = { way[1], way[2], way[3], out(fall.At, -1, LEVEL - fall.Low * smooth(-5, 0, -1)) }, Half = fall.Half, Deep = if fall.Low > 1 then 1 else 0 })
end

-- The way of the brook, and the part of it that runs on the hill.
local SOURCE = {} :: { Vector3 }
for _, at in BROOK do
	table.insert(SOURCE, Vector3.new(at[1], at[2], at[3]))
end
local RUN = table.move(SOURCE, 1, 5, 1, {}) :: { Vector3 }

-- The hill behind the upper rock: how high it is at a place, and how much of that counts there. It goes down to its
-- sides and into the land behind.
local function risen(x: number, z: number): (number, number)
	local across, back = x - UPPER.Middle.X, UPPER.Middle.Z - z
	local behind = math.sqrt(across * across + back * back) - UPPER.Radius
	local turn = math.deg(math.atan2(math.abs(across), back))
	if behind < 0.5 or turn > 80 then
		return 0, 0
	end
	local bumps = 0.5 * math.noise(x * 0.17, z * 0.17, 8.5) + 0.2 * math.noise(x * 0.5, z * 0.5, 3.1)
	local height = UPPER.Middle.Y + TOP + 0.35 + 0.5 * bumps + 0.03 * behind
	local off = beside(RUN, x, z)
	height = math.min(height, UPPER.Middle.Y + LEVEL - 0.35 + 0.035 * behind + 1.3 * smooth(UPPER.Half * 0.7, UPPER.Half + 2, off))
	return height, smooth(0.5, 1.4 + 0.12 * math.max(turn - 25, 0), behind) * (1 - smooth(30, 76, turn)) * (1 - smooth(14, 25, behind))
end

-- The height of the ground of the glade, before it goes over into the land.
local function laid(x: number, z: number): number
	local away = math.sqrt(x * x + z * z)
	local angle = math.deg(math.atan2(x, -z))
	local off = math.abs(angle + 2)
	local bumps = 0.5 * math.noise(x * 0.13, z * 0.13, 5.5) + 0.22 * math.noise(x * 0.4, z * 0.4, 9.1)
	-- The shelf ends behind the wall, and its two arms come down to the banks.
	local shelf = TOP - 6.2 * math.min(math.max(off - 58, 0) / 40, 1) ^ 1.3 + 0.25 + 0.6 * bumps + 0.05 * math.max(away - 16, 0)
	local bank = 0.55 + 0.05 * math.max(away - 12, 0) + 0.5 * bumps * smooth(11, 16, away)
	local high = bank + (shelf - bank) * smooth(118, 94, off)
	local edge = radius(angle) + 1.5
	if off > 96 then
		edge += (12.6 + 0.8 * math.sin(angle * 0.11) - edge) * smooth(96, 116, off)
	end
	local height = high
	if away < edge then
		-- Deep under the falls and shallow to the bank the viewer stands on.
		local floor = -2.8 + 2.6 * smooth(2, 13.5, away) * smooth(80, 130, off)
		local shore = smooth(edge - 3.5, edge, away) * smooth(88, 116, off)
		height = floor + (high - floor) * shore
	end
	-- Turf comes up over the back of both arms of the wall, whose meshes end in the air there.
	height += 0.28 * smooth(edge + 0.5, edge + 2, away) * smooth(edge + 7, edge + 4, away) * smooth(60, 68, off) * smooth(120, 110, off)
	if away > edge - 1 then
		local pond = ((x - SHELF.Middle.X) / SHELF.Half.X) ^ 2 + ((z - SHELF.Middle.Z) / SHELF.Half.Y) ^ 2
		height = math.min(height, LEVEL - 1.1 + 2.2 * smooth(0.45, 1.25, pond) + 9 * smooth(1.25, 1.6, pond))
		for _, channel in CHANNELS do
			local off, level = beside(channel.Way, x, z)
			height = math.min(height, level - 0.5 + 3 * smooth(channel.Half * 0.75, channel.Half + 2.2, off) + 9 * smooth(channel.Half + 2, channel.Half + 3, off))
			-- Beside a deep notch the mesh leans back, and the ground stays under it as far as it reaches.
			height -= channel.Deep * smooth(edge - 1.5, edge - 0.5, away) * smooth(edge + 2.4, edge + 1.4, away) * smooth(channel.Half + 4.5, channel.Half + 3, off)
		end
	end
	return height
end

-- Down from a place over the ground until it meets a river, a pond or the sea. Nil when it ends in a hollow.
local function trace(land: Land, from: Vector3, toward: Vector3): { Vector3 }?
	local way: { Vector3 } = { from }
	local at: Vector3 = from
	local heading: Vector3 = toward
	for _ = 1, 90 do
		local step, turned = at + Vector3.zero, heading + Vector3.zero
		local least = math.huge
		for turn = -70, 70, 10 do
			local ahead = CFrame.Angles(0, math.rad(turn), 0):VectorToWorldSpace(heading)
			local there = at + ahead * 4
			-- A creek would rather go on than turn.
			local height: number = land.Height(there.X, there.Z) + math.abs(turn) * 0.004
			if height < least then
				step, turned = Vector3.new(there.X, land.Height(there.X, there.Z), there.Z), ahead
				least = height
			end
		end
		if step.Y > at.Y + 0.45 then
			return nil
		end
		heading = turned
		at = Vector3.new(step.X, math.min(step.Y, at.Y - 0.03), step.Z)
		local water = workspace:GetWaterAt(now() + Vector3.new(at.X, step.Y + 3, at.Z))
		local level = if water ~= nil then water.RestHeight - now().Y else -math.huge
		if level > step.Y - 0.1 or step.Y < 0.4 then
			-- Two steps into it, at its height.
			local met = math.max(level, 0)
			table.insert(way, Vector3.new(at.X, met, at.Z))
			table.insert(way, Vector3.new(at.X + heading.X * 2, met, at.Z + heading.Z * 2))
			return way
		end
		table.insert(way, at)
	end
	return nil
end

-- The best place for the glade: a gentle slope in a closed wood that looks to the sun, with a way down for the creek.
function ForestFall.Find(land: Land, toSun: Vector3): Site?
	local sun = (toSun * Vector3.new(1, 0, 1)).Unit
	local found = {} :: { { Place: Place, Score: number } }
	for _, place in land.Places do
		if place.Height < 25 or place.Height > 150 or place.Inland < 4 or place.Wood < 0.52 or place.River < 4 or place.Slope < 0.07 or place.Slope > 0.24 then
			continue
		end
		local round = 0
		for turn = 0, 7 do
			local angle = turn / 4 * math.pi
			local near = land.At(place.X + math.sin(angle) * 60, place.Z + math.cos(angle) * 60)
			round += if near ~= nil then math.min(near.Wood, 0.6) / 8 else 0
		end
		local score = 2 * round - 4 * math.abs(place.Slope - 0.15) + 0.5 * math.min(place.Down:Dot(sun), 0.8)
		table.insert(found, { Place = place, Score = score })
	end
	table.sort(found, function(a: { Score: number }, b: { Score: number })
		return a.Score > b.Score
	end)
	for index = 1, math.min(#found, 60) do
		local place = found[index].Place
		local down = place.Down
		-- The pool lies as high as the land before it, so the creek starts level.
		local height = land.Height(place.X + down.X * 16, place.Z + down.Z * 16) - 0.6
		local frame = CFrame.lookAlong(Vector3.new(place.X, height, place.Z), -down)
		local mouth = frame:PointToWorldSpace(MOUTH)
		local first = frame:PointToWorldSpace(MOUTH * 2.2)
		local creek = trace(land, Vector3.new(first.X, height - 0.15, first.Z), frame:VectorToWorldSpace(Vector3.new(-0.35, 0, 1).Unit))
		if creek ~= nil then
			table.insert(creek, 1, Vector3.new(mouth.X, height - 0.02, mouth.Z))
			local inside = frame:PointToWorldSpace(MOUTH * 0.55)
			table.insert(creek, 1, Vector3.new(inside.X, height, inside.Z))
			return { Frame = frame, Creek = creek }
		end
	end
	return nil
end

local function water(name: string, shape: Enum.WaterShape): WaterBody
	local body = Instance.new("WaterBody")
	body.Name = name
	body.Shape = shape
	-- Clear mountain water over dark stone: red is gone after a metre and what comes back from the deep is blue.
	body.Absorption = Color3.new(0.46, 0.125, 0.085)
	body.Color = Color3.fromRGB(12, 62, 74)
	body.Turbidity = 0.07
	body.FoamColor = Color3.fromRGB(236, 242, 246)
	body.ShoreFoamDepth = 0.05
	body.Caustics = 0.8
	body.WaveModel = Enum.WaterWaveModel.Swell
	return body
end

local function river(name: string, points: { Bend }, parent: Instance): WaterBody
	local body = water(name, Enum.WaterShape.River)
	body.WaveHeight = 0.02
	body.WaveLength = 1.5
	for index, point in points do
		local at = Instance.new("WaterPoint")
		at.Name = string.format("%03d", index)
		at.Position = now() + point.At
		at.Width, at.Depth, at.Speed = point.Width, point.Depth, point.Speed
		at.Parent = body
	end
	body.Parent = parent
	return body
end

-- Lays the ground, the rock and the water, and takes away the plants of `woods` that would stand in them. With `lights`,
-- the ways to low suns, the trees that keep them from the glade go too, so it has light on its water when the wood round
-- it lies in the shade. A sun before the falls shines on them. One behind them shines over their edge, and on the bank.
function ForestFall.Build(site: Site, land: Land, woods: { VegetationLayer }, lights: { Vector3 }?): Folder
	local ground = workspace.Terrain
	local frame, zero = site.Frame, now()
	local home = CFrame.new(zero.X, zero.Y, zero.Z) * frame
	local folder = Instance.new("Folder")
	folder.Name = "Forest falls"

	-- --- ground --------------------------------------------------------------
	local side = 2 * REACH + 1
	local corner = Vector3.new(math.floor(frame.X) - REACH, 0, math.floor(frame.Z) - REACH)
	local heights = table.create(side * side) :: { number }
	local low, high = math.huge, -math.huge
	for row = 0, side - 1 do
		for column = 0, side - 1 do
			local x, z = corner.X + column, corner.Z + row
			local own: number = land.Height(x, z)
			local at = frame:PointToObjectSpace(Vector3.new(x, frame.Y, z))
			local away = math.sqrt(at.X * at.X + at.Z * at.Z)
			local share = 1 - smooth(25, 42, away)
			local height = own
			if share > 0 then
				height += (frame.Y + laid(at.X, at.Z) - own) * share
			end
			local hill, counts = risen(at.X, at.Z)
			if counts > 0 then
				height += (frame.Y + hill - height) * counts
			end
			table.insert(heights, height)
			low, high = math.min(low, height), math.max(high, own, height)
		end
	end
	-- What stands there goes first, for heights only add.
	local floor = math.floor(low) - 3
	local data = buffer.create(#heights * 4)
	for index, height in heights do
		buffer.writef32(data, (index - 1) * 4, height - floor)
	end
	local span = Vector3.new(side - 1, high + 4 - floor, side - 1)
	assert(ground:DigBlock(zero + Vector3.new(corner.X, floor, corner.Z) + span / 2, span), "the ground of the falls cannot be dug")
	assert(ground:FillHeights(zero + Vector3.new(corner.X, floor, corner.Z), 1, side, data), "the ground of the falls cannot be laid")
	-- The bed of the creek, from where the glade ends.
	for index = 2, #site.Creek - 2 do
		local a, b = site.Creek[index], site.Creek[index + 1]
		for step = 0, 2 do
			ground:DigBall(zero + a:Lerp(b, step / 3) + Vector3.new(0, 0.95, 0), 1.75, 0.6)
		end
	end

	-- Stones under all of the water, or the turf goes on below it and shines through as green as a lawn.
	local gravel = ground:FindFirstChild("River stones") :: TerrainLayer?
	if gravel ~= nil then
		local function bed(at: Vector3, metres: number)
			ground:PaintBall(home:PointToWorldSpace(at), metres, gravel.Index)
		end
		bed(Vector3.new(0, -6, 0), 12.6)
		-- Where the hill breaks off beside the upper rock it is the same stone.
		local plain = ground:FindFirstChild("Rock") :: TerrainLayer?
		if plain ~= nil then
			-- As dark as the meshes, and nowhere but where it is painted.
			local stone = plain:Clone() :: TerrainLayer
			stone.Name = "Fall rock"
			stone.Index = 15
			stone.Cover = 0
			stone.TileSize = 3
			stone.Color = Color3.new(0.17, 0.16, 0.145)
			stone.Parent = ground
			for step = 0, 4 do
				ground:PaintBall(home:PointToWorldSpace(Vector3.new(-1.5 + step * 1.6, 12.5 - step * 0.9, -31.5 + step * 0.6)), 3.4, stone.Index)
			end
			ground:PaintBall(home:PointToWorldSpace(Vector3.new(-17, 11, -31)), 4, stone.Index)
		end
		for x = -12, 12, 6 do
			bed(SHELF.Middle + Vector3.new(x, LEVEL - 2.4, 0), 6.2 - math.abs(x) * 0.12)
		end
		if ground:FindFirstChild("Fall rock") ~= nil then
			for _, fall in FALLS do
				for _, side in { -1, 1 } do
					-- Degrees from the water to where the edge is whole again.
					local aside = side * math.deg((fall.Half + 1.9) / 13)
					ground:PaintBall(home:PointToWorldSpace(out(fall.At + aside, -1.6, TOP - 0.4)), 1.9, 15)
				end
			end
		end
		for index = 1, #RUN - 1 do
			for step = 0, 3 do
				bed(RUN[index]:Lerp(RUN[index + 1], step / 4) - Vector3.new(0, 0.3, 0), 1.9)
			end
		end
		for index = 1, #site.Creek - 1 do
			for step = 0, 2 do
				ground:PaintBall(zero + site.Creek[index]:Lerp(site.Creek[index + 1], step / 3) - Vector3.new(0, 0.3, 0), 1.7, gravel.Index)
			end
		end
	end

	-- --- water ---------------------------------------------------------------
	local pool = water("Pool", Enum.WaterShape.Ellipse)
	pool.Size = Vector3.new(38, 4, 38)
	pool.Position = zero + frame.Position
	pool.WaveHeight = 0.03
	pool.WaveLength = 3
	pool.WaveSpread = 180
	pool.Ripples = 1.8
	pool.ShoreFade = 0.4
	pool.Parent = folder
	local spring = water("Spring", Enum.WaterShape.Ellipse)
	spring.Size = Vector3.new(SHELF.Half.X * 2.3, 2, SHELF.Half.Y * 2.3)
	spring.CFrame = CFrame.new(zero.X, zero.Y, zero.Z) * frame * CFrame.new(SHELF.Middle + Vector3.new(0, LEVEL, 0))
	spring.WaveHeight = 0.02
	-- Darker than the pool, for it lies under trees.
	spring.Absorption = Color3.new(0.5, 0.24, 0.2)
	spring.Color = Color3.fromRGB(16, 52, 54)
	spring.Caustics = 0.25
	spring.Parent = folder
	for number, fall in FALLS do
		local points: { Bend } = {}
		local way = wayOf(fall)
		for index, at in way do
			-- What has landed opens like a fan and carries its foam a few metres.
			local after = index - (#way - DRIFTS)
			-- Over the lip of a ledge it draws together, and spreads again as it falls.
			local own = index - (#way - #fall.Way)
			local lip = own > 1 and after < 0 and fall.Way[own][2] - fall.Way[own + 1][2] > 0.5
			local wide = if index == 1 then 3 elseif after > 0 then 1.9 + 0.9 * after elseif lip then 1.45 elseif fall.Low > 1 and index > 2 and own < 2 then 1.6 else 1.9
			-- Where it leaves the shelf down a chute to ledges it is as thin and white there as on them. The others go clear
			-- over the edge and whiten as they fall.
			local chute = fall.At > 0 and fall.Low > 1 and index > 2 and own < 1
			local thin: number = if own > 0 and fall.Way[own][3] ~= nil then fall.Way[own][3] elseif chute then 0.05 else fall.Depth
			table.insert(points, {
				At = frame:PointToWorldSpace(at),
				Width = fall.Half * wide,
				-- In deep water, for a thin and fast sheet would shoot on as clear as glass and foam only where it stops.
				Depth = if index == 1 then 0.6 elseif after > 0 then 1.8 elseif after == 0 then 0.5 else thin,
				Speed = if index < 3 then 0.6 elseif after == 0 then 2.6 elseif after == 1 then 1.7 elseif after == 2 then 0.9 elseif after == 3 then 0.35 else fall.Speed,
			})
		end
		local body = river(`Fall {number}`, points, folder)
		-- Its spray is thrown by the emitters below, which know the shade of the wood.
		body.Spray = 0
		-- Its sides fray, and it is not so white that the sun burns out its strands.
		body.ShoreFade = 0.7
		body.FoamColor = Color3.fromRGB(178, 190, 200)
	end
	-- The brook that feeds the shelf.
	local source: { Bend } = {}
	for index, at in SOURCE do
		local falls, lands = index > 5, index - 12
		table.insert(source, {
			At = frame:PointToWorldSpace(at),
			Width = if index == 1 then 1.2 elseif falls and lands < 0 then UPPER.Half * 1.8 else UPPER.Half * 1.9 + 0.7 * math.max(lands, 0),
			Depth = if lands >= 0 then 1 elseif index < 5 then 0.3 else BROOK[index][4] or 0.1,
			Speed = if lands >= 0 then 2 - 0.7 * lands elseif index < 4 then 0.8 else 1.5,
		})
	end
	local brook = river("Brook of the falls", source, folder)
	brook.Spray = 0
	brook.Caustics = 0.4
	brook.ShoreFade = 0.7
	brook.FoamColor = Color3.fromRGB(178, 190, 200)
	local creek = {}
	for index, at in site.Creek do
		table.insert(creek, { At = at, Width = if index == 1 then 5 elseif index == 2 then 3.6 else 2.6, Depth = 0.45, Speed = if index < 3 then 0.7 else 1.2 })
	end
	river("Creek of the falls", creek, folder)

	-- --- rock ----------------------------------------------------------------
	local shader = Instance.new("ShaderScript")
	shader.Name = "FallRock"
	shader.Source = require((script :: any).Face) :: any
	shader.Parent = ReplicatedStorage
	local rock = Instance.new("Material")
	rock.Name = "FallRock"
	rock.MaterialId = "demoassets/shared/image/ground/ledge.amat"
	rock.Shader = "FallRock"
	rock:SetMaterialTexture("scatter", GREEN)
	rock.Parent = ReplicatedStorage
	local drenched = rock:Clone() :: Material
	drenched.Name = "FallRockWet"
	drenched.Parent = ReplicatedStorage
	drenched:SetMaterialParameter("soak", 0.85)
	drenched:SetMaterialParameter("moss", 0.02)
	local sunken = drenched:Clone() :: Material
	sunken.Name = "FallRockSunken"
	sunken.Parent = ReplicatedStorage
	sunken:SetMaterialParameter("slime", 1)
	-- Below any moss: what looks up and is wet would still be green with it.
	sunken:SetMaterialParameter("moss", -2)
	local function lay(name: string, at: CFrame, scale: number): MeshPart
		local piece = PIECES[name]
		local part = Instance.new("MeshPart")
		part.Name = name
		part.MeshId = `demoassets/WildForest/mesh/fall/{piece.Mesh}.amesh`
		part.Size = piece.Size * scale
		part.CFrame = home * at * CFrame.new(piece.Middle.X * scale, piece.Middle.Y * scale, piece.Middle.Z * scale)
		part.Anchored = true
		part.CollisionShape = if string.sub(name, 1, 4) == "wall" then Enum.ShapeKind.Mesh else Enum.ShapeKind.Hull
		part.MaterialInstance = rock
		part.CollisionGeometry = part.MeshId
		part:SetAttribute("Step", "Stone")
		part.Parent = folder
		return part
	end
	local walls = {} :: { BasePart }
	for name in PIECES do
		if string.sub(name, 1, 4) == "wall" then
			-- Ferns and small green on its ledges, where the water leaves them alone. Until its mesh has been read a part
			-- is a box, and paint would lie on that.
			local wall = lay(name, if name == "wall_upper" then CFrame.new(UPPER.Middle) else CFrame.identity, 1)
			table.insert(walls, wall)
			task.spawn(function()
				for _ = 1, 200 do
					if isRead(wall) then
						MaskService:Fill(wall, LEDGES, 0.8)
						return
					end
					task.wait(0.1)
				end
				warn(`ForestFall: the mesh of {name} never came, so nothing grows on it`)
			end)
		end
	end
	for _, stone in BEARERS do
		lay(stone[1], CFrame.new(stone[2], stone[3], stone[4]) * CFrame.Angles(math.rad(stone[7]), math.rad(stone[5]), 0), stone[6]).MaterialInstance = sunken
	end
	for _, stone in STONES do
		local part = lay(stone[1], CFrame.new(stone[2], stone[3], stone[4]) * CFrame.Angles(math.rad(stone[7]), math.rad(stone[5]), 0), stone[6])
		-- Those near the falls never dry.
		part.MaterialInstance = if stone[4] < -2 and stone[3] < 1 then drenched else rock
	end

	-- --- splash -------------------------------------------------------------
	-- White water thrown up all along each foot, and mist that rises out of it and drifts off. Particles take the sun
	-- whole, whatever stands before it, and would glow red in the shade of the wood when the sun is low. So their own
	-- colour goes down with it to the blue that is left of the sky. The morning sun does reach the feet of the falls.
	local thrown = {} :: { ParticleEmitter }
	local function lit()
		local high = math.cos((Lighting.ClockTime - 12) / 12 * math.pi) * math.cos(math.rad(Lighting.GeographicLatitude))
		local share = smooth(0.25, 0.62, high)
		local low = if Lighting.ClockTime < 12 then Color3.new(0.2, 0.25, 0.31) else Color3.new(0.05, 0.095, 0.17)
		for _, emitter in thrown do
			emitter.Color = ColorSequence.new(low:Lerp(Color3.new(0.8, 0.86, 0.9), share))
		end
	end
	local function throw(foot: BasePart, wide: number, metres: number, nearer: number): ParticleEmitter
		local emitter = Instance.new("ParticleEmitter")
		emitter.Texture = SPRAY
		emitter.FlipbookLayout = Enum.ParticleFlipbookLayout.Grid4x4
		emitter.FlipbookMode = Enum.ParticleFlipbookMode.OneShot
		emitter.EmissionDirection = Enum.NormalId.Top
		emitter.Shape = Enum.ParticleEmitterShape.Box
		emitter.Rotation = NumberRange.new(0, 360)
		emitter.LightInfluence = 1
		-- As many for each metre, and as large as the fall is high.
		emitter.Rate = wide * metres
		-- A sheet is drawn a metre before its rock and its foot nearer still, and both would cut out what hangs before
		-- them even where they are clear.
		emitter.ZOffset = nearer
		emitter.Parent = foot
		table.insert(thrown, emitter)
		return emitter
	end
	local function splash(name: string, at: Vector3, angle: number, wide: number, size: number, nearer: number)
		local foot = Instance.new("Part")
		foot.Name = name
		foot.Size = Vector3.new(wide, 0.1, 0.5)
		foot.CFrame = home * CFrame.new(at) * CFrame.Angles(0, -math.rad(angle), 0)
		foot.Anchored = true
		foot.Transparency = 1
		foot.CanCollide, foot.CanTouch, foot.CanQuery, foot.CastShadow = false, false, false, false
		foot.Parent = folder
		local white = throw(foot, wide * 1.25, 60, nearer)
		white.Lifetime = NumberRange.new(0.35, 0.75)
		white.Speed = NumberRange.new(0.3 * size, 1.7 * size)
		white.SpreadAngle = Vector2.new(55, 55)
		white.Acceleration = Vector3.new(0, -6, 0)
		white.Size = NumberSequence.new({ NumberSequenceKeypoint.new(0, 0.4 * size, 0.2 * size), NumberSequenceKeypoint.new(1, 1.35 * size, 0.5 * size) })
		white.Transparency = NumberSequence.new({ NumberSequenceKeypoint.new(0, 0.4), NumberSequenceKeypoint.new(0.4, 0.72), NumberSequenceKeypoint.new(1, 1) })
		white.DepthFade = 0.7
		local mist = throw(foot, wide, 6, nearer)
		mist.Lifetime = NumberRange.new(2.5, 5)
		mist.Speed = NumberRange.new(0.3 * size, 0.9 * size)
		mist.SpreadAngle = Vector2.new(50, 50)
		mist.Drag = 0.4
		mist.Acceleration = home:VectorToWorldSpace(Vector3.new(0.05, 0.02, 0.12))
		mist.RotSpeed = NumberRange.new(-10, 10)
		mist.Size = NumberSequence.new({ NumberSequenceKeypoint.new(0, 1.6 * size, 0.4 * size), NumberSequenceKeypoint.new(1, 4.6 * size, 1 * size) })
		mist.Transparency = NumberSequence.new({ NumberSequenceKeypoint.new(0, 1), NumberSequenceKeypoint.new(0.25, 0.94), NumberSequenceKeypoint.new(0.5, 0.955), NumberSequenceKeypoint.new(1, 1) })
		mist.DepthFade = 1
	end
	for number, fall in FALLS do
		local foot = fall.Way[#fall.Way - DRIFTS]
		-- Before the sheet, which would hide it.
		splash(`Splash {number}`, out(fall.At, foot[1] + 0.45, 0.08), fall.At, fall.Half * 2, if fall.Half > 2 then 1.4 elseif fall.Half > 0.6 then 1 else 0.6, 2.2)
		-- And a small one on each ledge it strikes on its way down.
		for index = 1, #fall.Way - DRIFTS - 1, 2 do
			local ledge = fall.Way[index]
			-- None where the water has hardly begun to fall.
			if ledge[2] - fall.Way[index + 1][2] > 0.5 or LEVEL - fall.Low - ledge[2] < 1.2 then
				continue
			end
			splash(`Splash {number} on ledge {index}`, out(fall.At, ledge[1] + 0.2, ledge[2] + 0.05), fall.At, fall.Half * 1.3, 0.5, 1)
		end
	end
	splash("Splash of the brook", Vector3.new(SOURCE[12].X, LEVEL + 0.08, SOURCE[12].Z), 0, UPPER.Half * 2, 0.9, 1)
	Lighting:GetPropertyChangedSignal("ClockTime"):Connect(lit)
	lit()

	-- --- plants --------------------------------------------------------------
	for name, recipe in PLANTS do
		VegetationService:SetRecipe(name, recipe :: any)
	end
	-- An old oak on the right bank leans out over the pool to the light.
	local root = Vector3.new(16.2, 0, 3.4)
	local stand = ground:FindGround(home:PointToWorldSpace(root + Vector3.new(0, 12, 0)), Vector3.new(0, -24, 0))
	if stand ~= nil then
		local lean = home:VectorToWorldSpace(Vector3.new(-0.62, 1, 0.12)).Unit
		local oak = VegetationService:CreatePlant("Fall Oak", { Seed = 11, Age = 1, Season = 0.25, CFrame = CFrame.fromMatrix(stand - lean * 0.3, home.RightVector:Cross(lean):Cross(lean).Unit, lean), Collide = true })
		oak.Name = "Leaning oak"
		oak.Parent = folder
	end
	local middle = zero + frame.Position
	for _, wood in woods do
		VegetationService:Clear(middle, 12.4, wood)
		-- Nor does anything stand in the water of the shelf.
		for x = -12, 12, 6 do
			VegetationService:Clear(home:PointToWorldSpace(SHELF.Middle + Vector3.new(x, LEVEL, 0)), 5, wood)
		end
		for index = 1, #RUN - 1 do
			for step = 0, 2 do
				VegetationService:Clear(home:PointToWorldSpace(RUN[index]:Lerp(RUN[index + 1], step / 3)), 2.1, wood)
			end
		end
		VegetationService:Clear(home:PointToWorldSpace(UPPER.Middle + Vector3.new(0, 0, -UPPER.Radius)), 4.5, wood)
		for _, channel in CHANNELS do
			for index = 1, #channel.Way - 1 do
				VegetationService:Clear(home:PointToWorldSpace(channel.Way[index]:Lerp(channel.Way[index + 1], 0.5)), channel.Half + 1.2, wood)
			end
			VegetationService:Clear(home:PointToWorldSpace(channel.Way[#channel.Way]), channel.Half + 1, wood)
		end
	end
	-- No tree stands on the strip of rock between the shelf's water and the edge, and nothing before the upper fall.
	for _, wood in woods do
		for _, plant in VegetationService:GetPlantsNear(home:PointToWorldSpace(Vector3.new(0, LEVEL, -21)), 21, wood, { Ground = false }) do
			local at = home:PointToObjectSpace(plant.Position)
			local before = at.X > -11 and at.X < 1 and at.Z < -13
			if plant.Height > (if before then 0.7 else 3) and math.abs(at.X) < 19 and at.Z > -31 then
				VegetationService:Clear(plant.Position, 0.05, wood)
			end
		end
	end
	-- Nothing tall stands between the near bank and the falls.
	for _, wood in woods do
		for _, plant in VegetationService:GetPlantsNear(home:PointToWorldSpace(Vector3.new(4, 0, 8)), 15, wood, { Ground = false }) do
			local at = home:PointToObjectSpace(plant.Position)
			if plant.Height > 0.9 and at.Z > -4 and at.Z < 22 and math.abs(at.X - 3) < 13 then
				VegetationService:Clear(plant.Position, 0.05, wood)
			end
		end
	end
	task.spawn(function()
		for _, light in lights or {} do
			local sun = frame:VectorToObjectSpace(light)
			local level = Vector3.new(sun.X, 0, sun.Z)
			local toward, rise = level.Unit, sun.Y / level.Magnitude
			-- Heights that are to be lit, and how far they lie from the middle: low on the wall, or its edge and the bank.
			local rows = if sun.Z > 0 then { Vector3.new(0, 2, -10) } else { Vector3.new(0, 8, -11), Vector3.new(0, 0.5, 12) }
			for along = 24, LANE, 14 do
				local at = frame:PointToWorldSpace(toward * along)
				local height = land.Height(at.X, at.Z)
				-- Each piece takes some 30 ms to work out, so they come one by one and nobody waits for them. The world's
				-- zero may have gone elsewhere meanwhile.
				task.wait()
				local here = now()
				local stood, glade = here + Vector3.new(at.X, height, at.Z), CFrame.new(here) * frame
				for _, wood in woods do
					for _, plant in VegetationService:GetPlantsNear(stood, 17, wood, { Ground = false }) do
						local foot = glade:PointToObjectSpace(plant.Position)
						local head = foot.Y + plant.Height
						local stands = false
						for _, row in rows do
							for x = -12, 14, 4 do
								local from = foot - row - Vector3.new(x, 0, 0)
								local away = from:Dot(toward)
								local aside = (Vector3.new(from.X, 0, from.Z) - toward * away).Magnitude
								stands = stands or away > 0 and aside < 1.5 + 0.16 * plant.Height and head > row.Y + away * rise
							end
						end
						if stands and plant.Height > 2.5 then
							VegetationService:Clear(plant.Position, 0.05, wood)
						end
					end
				end
			end
		end
	end)
	local near = woods[1]
	local function grow(name: string, mask: string, species: string, density: number)
		local layer = near:Clone() :: VegetationLayer
		layer.Name = name
		layer.Mask = mask
		layer.Species = species
		layer.Density = density
		layer.Fertility, layer.FertilityVariation, layer.Moisture = 0.6, 0, 0.8
		layer.Temperature, layer.TemperatureVariation, layer.LapseRate = 14, 0, 0
		layer.WaterLevel = -10000
		layer.FarDistance = 0
		layer.Parent = workspace
	end
	-- Flowers on the banks. Paint does not hold on smooth ground, so it is on thin plates just under the turf.
	local beds = Instance.new("Folder")
	beds.Name = "Flower beds"
	beds.Parent = folder
	local function floorAt(x: number, z: number, from: number?): Vector3?
		return ground:FindGround(home:PointToWorldSpace(Vector3.new(x, from or 6, z)), Vector3.new(0, -14, 0))
	end
	-- `up` is how the ground lies there.
	local function bedAt(at: Vector3, up: Vector3, east: Vector3, size: number, mask: string, share: number)
		local bed = Instance.new("Part")
		bed.Size = Vector3.new(size, 0.05, size)
		bed.CFrame = CFrame.fromMatrix(at - up * 0.05, east, up)
		bed.Anchored = true
		bed.CanCollide, bed.CanTouch, bed.CanQuery, bed.CastShadow = false, false, false, false
		bed.Transparency = 1
		bed.Parent = beds
		MaskService:Fill(bed, mask, share, Vector3.yAxis)
	end
	for turn = 98, 252, 7 do
		for ring = 0, 2 do
			local a, away = math.rad(turn + 3 * ring), 13.4 + 2 * ring
			local x, z = math.sin(a) * away, -math.cos(a) * away
			local here, east, south = floorAt(x, z), floorAt(x + 0.8, z), floorAt(x, z + 0.8)
			if here == nil or east == nil or south == nil or home:PointToObjectSpace(here).Y < 0.12 then
				continue
			end
			bedAt(here, (south - here):Cross(east - here).Unit, (east - here).Unit, 2.1, BANK, 1 - 0.3 * ring)
		end
	end
	for _, bush in BUSHES do
		bedAt(home:PointToWorldSpace(out(bush[1], bush[2], TOP + 0.1)), Vector3.yAxis, home.RightVector, 1.2, EDGE, 1)
	end
	for _, slope in SLOPES do
		local here = floorAt(slope[1], slope[2], 20)
		if here ~= nil then
			bedAt(here + Vector3.new(0, 0.1, 0), Vector3.yAxis, home.RightVector, 1.2, EDGE, 1)
		end
	end
	-- --- soil and leaves -------------------------------------------------------
	-- They lie over the seams of ground and rock, so that a stone stands in the earth and not on it.
	local covers = GroundCover.Holder("Soil and leaves", home, folder)
	-- `share` is of the leaves, and the earth is `wide` times the size. `glade` is where the glade is by now, for the
	-- world's zero may have moved. It returns the frame of the ground there, whose Y is how the ground lies, if there is any.
	local function cover(glade: CFrame, x: number, z: number, from: number, size: number, share: number, depth: number, wide: number): CFrame?
		local function under(east: number, south: number): Vector3?
			local at = ground:FindGround(glade:PointToWorldSpace(Vector3.new(x + east, from, z + south)), Vector3.new(0, -14, 0))
			return if at ~= nil then glade:PointToObjectSpace(at) else nil
		end
		local here, east, south = under(0, 0), under(0.7, 0), under(0, 0.7)
		-- None where water stands.
		if here == nil or here.Y < 0.12 or (here.Y > TOP - 2.5 and here.Y < LEVEL + 0.05 and here.Z < -10) then
			return nil
		end
		local up = if east ~= nil and south ~= nil then (south - here):Cross(east - here).Unit else Vector3.yAxis
		local turn = (x * 97 + z * 53) % 360
		GroundCover.Lay("Soil", here, { Size = size * wide, Depth = depth, Up = up, Turn = turn, Parent = covers })
		GroundCover.Lay("Litter", here, { Size = size * 1.25, Depth = depth, Up = up, Turn = turn + 70, Share = share, Parent = covers })
		local right = Vector3.zAxis:Cross(up)
		return glade * CFrame.fromMatrix(here, if right.Magnitude > 0.1 then right.Unit else Vector3.xAxis, up)
	end
	for _, stone in STONES do
		local size = PIECES[stone[1]].Size * stone[6]
		cover(home, stone[2], stone[4], stone[3] + 3, 1.1 * math.max(size.X, size.Z) + 0.7, 0.62, 0.3 + 0.18 * size.Y, 1)
	end
	-- Along the line where the wall goes into the turf behind it, which only its meshes know.
	task.spawn(function()
		for _, wall in walls do
			for _ = 1, 200 do
				if isRead(wall) then
					break
				end
				task.wait(0.1)
			end
		end
		local only = RaycastParams.new()
		only.FilterType = "Include"
		only.FilterDescendantsInstances = walls :: any
		local here = now()
		local glade = CFrame.new(here) * frame
		local mould = ground:FindFirstChild("Wood floor") :: TerrainLayer?
		for angle = -128, 128, 5 do
			local open = math.huge
			for _, fall in FALLS do
				open = math.min(open, math.abs(angle - fall.At) - math.deg((fall.Half + 1.6) / 13))
			end
			if open <= 0 then
				continue
			end
			local seam = nil :: Vector3?
			for metres = 0, -6, -0.3 do
				local at = out(angle, metres, TOP + 3)
				local over, down = glade:PointToWorldSpace(at), Vector3.new(0, -14, 0)
				local rock, turf = workspace:Raycast(over, down, only), ground:FindGround(over, down)
				if rock ~= nil and turf ~= nil and rock.Position.Y > turf.Y then
					seam = out(angle, metres - 0.3, 0)
				end
			end
			if seam ~= nil then
				local lies = cover(glade, seam.X, seam.Z, TOP + 3, 3.8, 0.85, 1.3, 1.35)
				if lies ~= nil and mould ~= nil then
					-- The ground of the wood instead of the pale rock that comes out of steep ground by itself.
					ground:PaintBall(lies.Position, 2.2, mould.Index)
				end
				-- None on a steep place, where they would slide.
				if lies ~= nil and lies.UpVector.Y > 0.72 then
					bedAt(lies.Position, lies.UpVector, lies.RightVector, 1.1, SEAM, 0.6)
				end
			end
		end
	end)
	-- And on the steep earth beside the upper rock.
	for _, slope in SLOPES do
		cover(home, slope[1], slope[2], 20, 3.6, 0.35, 1, 1.2)
	end
	grow("Fall flowers", BANK, "Fall Anemone, Fall Campion, Fall Spray", 1)
	grow("Fall bushes", EDGE, "Fall Shrub", 1)
	grow("Fall leaves", SEAM, "Fall Leaves", 1)
	grow("Fall ferns", LEDGES, "Fall Fern, Fall Ivy, Lush Grass", 2.4)
	folder:SetAttribute("Frame", CFrame.new(frame.Position) * frame.Rotation)
	folder.Parent = workspace
	return folder
end

return ForestFall
