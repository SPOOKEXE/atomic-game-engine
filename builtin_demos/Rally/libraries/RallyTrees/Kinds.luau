--!strict
-- Every individual that grows along the road: its meshes at three levels, and how the renderer treats it.

local Barks = require(script.Parent.Barks)
local Broadleaves = require(script.Parent.Broadleaves)
local Conifers = require(script.Parent.Conifers)
local Deadwood = require(script.Parent.Deadwood)
local Weave = require(script.Parent.Weave)

local Kinds = {}

-- Four of the six tall spruces have outlines that are no cones, and the second pine is old and open. Without it all six
-- are cones that differ by height and breadth.
local SHAPES = true

export type Kind = {
	Name: string,
	Make: (level: number) -> Weave.Weave,
	Trunk: number, -- radius of what a car would hit, 0 for what it may drive over
	Tall: number?, -- metres, for what falls when it is hit
	Crown: { number }?, -- metres of its stem below the boughs, and how far these reach
	Stump: string?, -- the species of what is left of it then
	Glow: number, -- light that passes through a leaf
	Shade: number, -- how much light its crown takes from what is below
	-- The share of the rays' light it stops, as the scale of the unseen plant that does it for it. Nothing for dead wood.
	Heft: number?,
	-- Metres at which the two coarser levels begin, for a lens of 70 degrees and a picture of 1440 lines.
	Levels: { number },
	Steps: { number }?, -- what `Make` is asked for, finest first; `STEPS` if not given
	Near: boolean?, -- whether one that the car passes is a finer mesh still, `Make`'s level 0
	Ends: number?,
	Flat: boolean, -- whether far ones are pictures; the engine has room for 16 kinds in all
}

-- Both for a lens of 70 degrees, as the levels are. A narrower lens moves them out: real metres are these times
-- tan(35) / tan(half the lens), so pictures begin at 178 m for a lens of 43 and at 121 m for one of 60. A tree is little taller
-- there than the 64 pixels of its picture, and more than half of it is haze. The coarsest meshes cost more than all that
-- stands nearer, so they end early.
local FLAT_FROM = 100
-- 340 m for a lens of 60 and 500 m for one of 43, where the haze leaves 7 and 2 parts of a hundred. The pictures cost more
-- than the crowns near the road: 7000 of them stood in the view from the seat when they went on to 480.
local GONE_FROM = 280

-- The engine brings levels nearer in a picture of fewer lines: to half of these metres at 720 and, as the demo draws half
-- the lines and has them scaled up, at 1080 too. So a lens of 60 there sees the finest needles up to 20 m and the
-- coarsest from 45 m on. `FLAT_FROM` and `GONE_FROM` do not move.
local TALL = { 36, 75 }
local SMALL = { 32, 60 }
local LOW = { 32, 60 }
-- `Make` can also draw a level 0. Only leaves need it, where one can see their shape: closer than `NEAR`, which is as
-- the levels are. With rays its place is taken by the empty mesh that keeps a kind from them.
local NEAR = 20
local STEPS = { 1, 2, 3 }
local DEAD_STEPS = { 0, 1, 3 }

-- To the rays each kind in a square of 64 metres is two boxes of haze, whether it is drawn or not. Twenty kinds made
-- 11,000 of them, and a mirror ray off the road went through 19. So the kinds themselves are nothing to the rays, and
-- one that no camera ever draws stands beside every tree for them all: with rays the engine leaves `CrownShade` out, and
-- the wood would be as light inside as a field.
Kinds.Unseen = "RallyShade"

local function Spruce(name: string, seed: number, heft: number, shape: Conifers.Spruce, levels: { number }?): Kind
	return {
		Name = name,
		Flat = true,
		Heft = heft,
		Trunk = if shape.Height > 7 then 0.02 + shape.Height * 0.008 else 0.022 + shape.Height * 0.005,
		Tall = shape.Height * (shape.Snapped or 1),
		Crown = if shape.Dies == 0 then nil else { shape.Foot, shape.Spread },
		Stump = if shape.Dies == 0 then "RallyBroken4" else "RallyBroken1",
		Glow = 0.12,
		Shade = 0.45,
		Levels = levels or TALL,
		Make = function(level)
			return Conifers.Spruce(seed, shape, level)
		end,
	}
end

-- A bent, forked, broken or dead spruce. So few stand along the road that they stay meshes to the end, which leaves the
-- pictures to the others.
local function Odd(name: string, seed: number, shape: Conifers.Spruce): Kind
	local kind = Spruce(name, seed, if shape.Dies == 0 then 0.4 else 1, shape)
	kind.Flat = false
	if shape.Dies == 0 then
		kind.Glow, kind.Shade = 0, 0.05
	end
	return kind
end

local function Pine(name: string, seed: number, heft: number, height: number, open: boolean?): Kind
	return {
		Name = name,
		Flat = true,
		Heft = heft,
		Trunk = height * 0.0094,
		Tall = height,
		Crown = { height * 0.5, height * 0.17 },
		Stump = "RallyBroken2",
		Glow = 0.15,
		Shade = 0.35,
		Levels = TALL,
		Make = function(level)
			return Conifers.Pine(seed, height, level, open)
		end,
	}
end

local function Leafy(name: string, seed: number, heft: number, kind: Broadleaves.Kind): Kind
	return {
		Name = name,
		Flat = true,
		Heft = heft,
		Trunk = kind.Thick,
		Tall = kind.Height,
		Crown = { kind.Height * kind.Foot, kind.Height * kind.Spread },
		Stump = if kind.Sprays then "RallyBroken1" else "RallyBroken3",
		Glow = 0.5,
		Shade = 0.3,
		-- The tallest birches keep further back than a leaf can be told apart.
		Near = not kind.Sprays and kind.Height < 16,
		Levels = if kind.Height > 8 then TALL else SMALL,
		Make = function(level)
			return Broadleaves.Tree(seed, kind, level)
		end,
	}
end

-- Lower than a man can reach, so it ends in the haze before it would need a picture.
local shoot = Leafy("Shoot1", 23, 0.32, Broadleaves.YoungBirch(3.2, 0.4))
shoot.Flat = false
shoot.Ends = 200

local ALIKE: { Kind } = {
	-- Only the first is green to the ground. The others grew among trees: bare below, with dead twigs.
	-- They are straight and full to the tip, and differ in height, breadth, density and age.
	Spruce("Edge1", 3, 1.25, { Height = 21, Foot = 0.7, Bare = 1, Spread = 3.2, Full = 0.9, Hang = 1, Blunt = 0.1, Ragged = 0.2 }),
	Spruce("Edge2", 29, 0.89, { Height = 18, Foot = 5.2, Bare = 0.7, Spread = 2.8, Full = 1, Hang = 0.8, Ragged = 0.25, Bald = 0.3, Snarl = 0.9 }),
	Spruce("Deep1", 5, 0.9, { Height = 24, Foot = 7, Bare = 0.8, Spread = 2, Full = 1, Hang = 1.2, Ragged = 0.15, Snarl = 1 }),
	Spruce("Deep2", 37, 0.92, { Height = 19.5, Foot = 5.5, Bare = 0.6, Spread = 2.3, Full = 1, Hang = 1.1, Blunt = 0.2, Ragged = 0.2 }),
	Spruce("Deep3", 83, 1.2, { Height = 22, Foot = 5, Bare = 0.8, Spread = 3.1, Full = 0.9, Hang = 1.15, Blunt = 0.15, Ragged = 0.3, Snarl = 0.7 }),
	Spruce("Deep4", 43, 0.98, { Height = 25, Foot = 9.5, Bare = 1.2, Spread = 2.5, Full = 1, Hang = 0.9, Ragged = 0.35, Snarl = 1 }),
}

-- The second and third are cones as above. The others are not: a broad old one, a thin one that swings from side to side, one
-- with a rough round head on a long bare stem, and a tall one with holes in its crown.
local UNLIKE: { Kind } = {
	Spruce("Deep1", 5, 1.2, { Height = 19, Foot = 3.4, Bare = 0.7, Spread = 3.9, Full = 1.1, Hang = 1.25, Blunt = 0.45, Ragged = 0.4, Gaps = 0.25, Snarl = 1 }),
	ALIKE[1],
	ALIKE[2],
	Spruce("Deep2", 37, 0.7, { Height = 17.5, Foot = 5, Bare = 0.6, Spread = 2.5, Full = 1.05, Hang = 1.1, Blunt = 0.35, Ragged = 0.45, Gaps = 0.2, Bow = 0.85, Snarl = 0.8 }),
	Spruce("Deep3", 83, 1, { Height = 22, Foot = 9.5, Bare = 0.8, Spread = 3, Full = 1.15, Hang = 1, Blunt = 0.35, Ragged = 0.45, Gaps = 0.25, Snarl = 1 }),
	Spruce("Deep4", 43, 0.98, { Height = 25, Foot = 8.5, Bare = 1.2, Spread = 3, Full = 1.1, Hang = 0.9, Blunt = 0.25, Ragged = 0.55, Gaps = 0.38, Bow = 0.35, Snarl = 1 }),
}

Kinds.All = {
	-- And the odd ones, which `Stands` puts one at a time and far apart. Small ones of the last also hang and lie there.
	Odd("Odd1", 31, { Height = 22, Foot = 8, Bare = 0.9, Spread = 2.6, Full = 1, Hang = 1, Ragged = 0.4, Crook = 1.7, Bald = 0.4 }),
	Odd("Odd2", 61, { Height = 21, Foot = 6, Bare = 0.7, Spread = 2.5, Full = 1.05, Hang = 1.1, Ragged = 0.25, Fork = 0.58 }),
	Odd("Odd3", 71, { Height = 23, Foot = 6, Bare = 0.9, Spread = 2.8, Full = 1, Hang = 1.05, Ragged = 0.35, Snapped = 0.76 }),
	Odd("Odd4", 97, { Height = 18, Foot = 4.5, Bare = 0.8, Spread = 1.7, Full = 0.7, Hang = 0.9, Ragged = 0.5, Dies = 0 }),
	Pine("Pine1", 7, 0.93, 19),
	Pine("Pine2", 47, 1, if SHAPES then 20 else 22, SHAPES),
	Leafy("Birch1", 11, 0.87, Broadleaves.Birch(15, 0.22)),
	Leafy("Birch2", 53, 0.81, Broadleaves.Birch(12.5, 0.5)),
	Leafy("Birch3", 59, 0.97, Broadleaves.Birch(16.5, 0.72)),
	Leafy("Aspen1", 17, 0.69, Broadleaves.Aspen(9.5, 0.8)),
	Leafy("Rowan1", 13, 0.59, Broadleaves.Rowan(6.2, 0.45)),
	Leafy("Rowan2", 61, 0.66, Broadleaves.Rowan(7.5, 0.75)),
	Spruce("Young1", 19, 0.36, { Height = 3.4, Foot = 0.1, Bare = 1, Spread = 1.05, Full = 1.1, Hang = 0.5 }, LOW),
	Spruce("Young2", 67, 0.56, { Height = 6.2, Foot = 0.12, Bare = 1, Spread = 1.5, Full = 1.05, Hang = 0.6 }, SMALL),
	shoot,
	{
		Name = "Snag1", Flat = false, Trunk = 0.15, Tall = 11, Stump = "RallyBroken4", Glow = 0, Shade = 0, Levels = { 11, 30 }, Steps = DEAD_STEPS,
		Make = function(level) return Deadwood.Snag(71, 11, level) end,
	},
	{
		Name = "Snag2", Flat = false, Trunk = 0.12, Tall = 7.5, Stump = "RallyBroken4", Glow = 0, Shade = 0, Levels = { 11, 30 }, Steps = DEAD_STEPS,
		Make = function(level) return Deadwood.Snag(73, 7.5, level) end,
	},
	{
		Name = "Log1", Flat = false, Trunk = 0, Glow = 0, Shade = 0, Levels = { 10, 30 }, Steps = DEAD_STEPS, Ends = 130,
		Make = function(level) return Deadwood.Log(79, 5.2, 0.17, level) end,
	},
	{
		Name = "Brush1", Flat = false, Trunk = 0, Glow = 0, Shade = 0, Levels = { 14, 34 }, Ends = 130,
		Make = function(level) return Deadwood.Brush(89, level) end,
	},
	{
		Name = "Murk1", Flat = false, Trunk = 0, Glow = 0, Shade = 0, Levels = { 24, 45 }, Ends = 170,
		Make = function(level) return Deadwood.Murk(131, level) end,
	},
	{
		Name = "Tangle1", Flat = false, Trunk = 0, Glow = 0, Shade = 0, Levels = { 20, 45 }, Ends = 75,
		Make = function(level) return Deadwood.Thicket(101, level) end,
	},
	{
		Name = "Tangle2", Flat = false, Trunk = 0, Glow = 0, Shade = 0, Levels = { 20, 45 }, Ends = 75,
		Make = function(level) return Deadwood.Thicket(107, level) end,
	},
	{
		Name = "Stump1", Flat = false, Trunk = 0, Glow = 0, Shade = 0, Levels = { 8, 24 }, Steps = DEAD_STEPS, Ends = 130,
		Make = function(level) return Deadwood.Stump(83, 0.21, level) end,
	},
} :: { Kind }
-- What is left of a tree that a car broke, by its bark, and the broken end of the stem.
Kinds.Broken = { "RallyBroken1", "RallyBroken2", "RallyBroken3", "RallyBroken4", "RallyTorn1" }
for index, bark in { Barks.Spruce(7, 18, 9), Barks.Pine(7, 19), Barks.Birch(7, 15), Barks.Dead(7, 18) } do
	table.insert(Kinds.All, {
		Name = `Broken{index}`, Flat = false, Trunk = 0, Glow = 0, Shade = 0, Levels = { 8, 24 }, Steps = DEAD_STEPS, Ends = 130,
		Make = function(level) return Deadwood.Broken(140 + index, 0.2, bark, level) end,
	})
end
table.insert(Kinds.All, {
	Name = "Torn1", Flat = false, Trunk = 0, Glow = 0, Shade = 0, Levels = { 8, 24 }, Steps = DEAD_STEPS, Ends = 130,
	Make = function(level) return Deadwood.Torn(151, 0.2, level) end,
})
table.move(if SHAPES then UNLIKE else ALIKE, 1, 6, #Kinds.All + 1, Kinds.All)

-- Makes the species and their meshes under `parent`, for a day with rays or without. Answers each kind by name.
function Kinds.Build(parent: Instance, traced: boolean): { [string]: Kind }
	local folder = Instance.new("Folder")
	folder.Name = "RallyTreeKinds"
	local byName: { [string]: Kind } = {}
	local empty = Instance.new("EditableMesh")
	empty.Name = "NothingToTheRays"
	empty.Parent = folder
	local coarse = ""
	for _, kind in Kinds.All do
		local species = Instance.new("FoliageSpecies")
		species.Name = `Rally{kind.Name}`
		-- Rays read the first mesh alone. The camera, the crowns' shade and the far pictures take the first that has triangles.
		local ids = {}
		for index, step in kind.Steps or STEPS do
			ids[index] = Weave.Finish(kind.Make(step), `{kind.Name}L{step}`, folder)
		end
		species.MeshId, species.Lod1MeshId, species.Lod2MeshId, species.Lod3MeshId = empty.ContentId, ids[1], ids[2], ids[3]
		if kind.Near and not traced then
			species.MeshId = Weave.Finish(kind.Make(0), `{kind.Name}L0`, folder)
			species.Lod1Distance = NEAR
		end
		species.Lod2Distance, species.Lod3Distance = kind.Levels[1], kind.Levels[2]
		if kind.Name == "Edge2" then
			coarse = ids[2]
		end
		-- The engine's own pictures of far plants are 64 pixels wide, so they wait until a tree is no larger in the haze.
		-- The engine makes a picture only once the camera has that kind past this distance, so a huge one gets none.
		species.ImpostorDistance = if kind.Flat then FLAT_FROM else -1
		species.CullDistance = kind.Ends or GONE_FROM
		species.Translucency = kind.Glow
		species.CrownShade = kind.Shade
		-- The day is overcast and its sun weak, but its three maps drew up to 41 million triangles of trees a frame. The
		-- dark under the wood is the sky's light that is missing there: `CrownShade` without rays, `Kinds.Unseen` with them.
		species.CastShadow = false
		species.Roughness = 0.52
		species.Parent = folder
		byName[kind.Name] = kind
	end
	-- `Heft` is measured against this mesh: the root of the shade a tree throws over the shade this one throws.
	local unseen = Instance.new("FoliageSpecies")
	unseen.Name = Kinds.Unseen
	unseen.MeshId = coarse
	unseen.CullDistance = 0.01
	unseen.ImpostorDistance = -1
	unseen.CastShadow = false
	unseen.Translucency = 0.12
	unseen.Roughness = 0.52
	unseen.Parent = folder
	folder.Parent = parent
	return byName
end

return Kinds
