--!strict
-- Every kind that grows on the reef: its meshes, its colours, how large it gets and where it likes to be.

local Mesh = require(script.Parent.Parent.ReefKit.Mesh)
local Stony = require(script.Parent.Stony)
local Tender = require(script.Parent.Tender)

local Kinds = {}

-- What a place on the rock is like. `Up` is how level it is, 1 on top to -1 under a ledge.
export type Place = { At: Vector3, Normal: Vector3, Open: number, Up: number, High: number }

export type Kind = {
	Name: string,
	Make: (seed: number, level: number) -> Mesh.Builder,
	Skin: string,
	Seeds: number,
	-- Metres from its middle to its side at a scale of 1, and to its top.
	Wide: number,
	Tall: number,
	Size: { number },
	-- Which way it stands: how much of the rock's normal and how much of straight up. A `Flat` one stands across Z.
	Out: number,
	Rise: number,
	Flat: boolean?,
	-- Metres of room for what sways.
	Reach: number?,
	-- Scales how far away its two finest meshes are used, for a kind that takes many triangles.
	Fine: number?,
	Smooth: boolean?,
	-- How flat it lies, as a share of its height.
	Squash: number?,
	Colours: { Color3 },
	-- How well a place suits it, from 0.
	Likes: (place: Place) -> number,
}

local rgb = Color3.fromRGB

local function Smooth(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- Level places that see the sky, and steep or hanging ones.
local function Top(p: Place): number
	return Smooth(0.35, 0.8, p.Up) * Smooth(0.25, 0.6, p.Open)
end
local function Side(p: Place): number
	return Smooth(0.72, 0.35, p.Up) * Smooth(0.15, 0.45, p.Open)
end
-- Not where the current is caught behind the rock.
local function Across(p: Place): number
	return Smooth(0.9, 0.6, math.abs(p.Normal.Z))
end
local function Low(p: Place): number
	return Smooth(-8.2, -10.5, p.At.Y)
end

-- The kinds that make the reef's shape. Sizes that are not in a range come from `Size`.
Kinds.Large = {
	{
		Name = "Table", Make = Stony.Table, Skin = "Branch", Seeds = 3, Wide = 0.85, Tall = 0.75, Size = { 0.55, 1.25 }, Out = 0.12, Rise = 1,
		Colours = { rgb(150, 122, 78), rgb(122, 128, 74), rgb(146, 104, 88), rgb(86, 90, 140) },
		Likes = function(p) return (1.2 + 0.7 * Smooth(-6.5, -5, p.At.Y)) * Top(p) * Smooth(0.4, 0.7, p.Open) end,
	},
	{
		Name = "Staghorn", Make = Stony.Staghorn, Skin = "Branch", Seeds = 3, Wide = 0.52, Tall = 0.72, Size = { 0.75, 1.4 }, Out = 0.35, Rise = 1,
		Colours = { rgb(172, 132, 74), rgb(92, 118, 176), rgb(148, 142, 66), rgb(176, 112, 128) },
		Likes = function(p) return (1.1 + 0.4 * Smooth(-6.5, -5, p.At.Y)) * Top(p) end,
	},
	{
		Name = "Elkhorn", Make = Stony.Elkhorn, Skin = "Branch", Seeds = 2, Wide = 0.65, Tall = 0.8, Size = { 0.7, 1.2 }, Out = 0.4, Rise = 1,
		Colours = { rgb(182, 138, 66), rgb(162, 116, 62) },
		Likes = function(p) return 0.75 * Top(p) * Smooth(-10, -7, p.At.Y) end,
	},
	{
		Name = "Boulder", Make = Stony.Boulder, Skin = "Star", Seeds = 3, Wide = 0.5, Tall = 0.45, Size = { 0.7, 1.7 }, Out = 0.6, Rise = 0.6, Smooth = true,
		Colours = { rgb(158, 146, 82), rgb(120, 134, 96), rgb(166, 118, 92), rgb(126, 100, 140) },
		Likes = function(p) return 0.8 * Smooth(-0.1, 0.4, p.Up) end,
	},
	{
		Name = "Brain", Make = Stony.Brain, Skin = "Brain", Seeds = 2, Wide = 0.5, Tall = 0.42, Size = { 0.6, 1.6 }, Out = 0.6, Rise = 0.6, Smooth = true,
		Colours = { rgb(136, 146, 70), rgb(166, 132, 78), rgb(86, 138, 110) },
		Likes = function(p) return (0.55 + 0.4 * Low(p)) * Smooth(0, 0.5, p.Up) end,
	},
	{
		Name = "Lettuce", Make = Stony.Lettuce, Skin = "Branch", Seeds = 3, Wide = 0.48, Tall = 0.42, Size = { 0.7, 1.35 }, Out = 0.8, Rise = 0.6,
		Colours = { rgb(168, 132, 72), rgb(182, 108, 116), rgb(118, 140, 84), rgb(134, 104, 158) },
		Likes = function(p) return 1.05 * Smooth(-0.15, 0.2, p.Up) * Smooth(0.95, 0.6, p.Up) end,
	},
	{
		Name = "Barrel", Make = Stony.Barrel, Skin = "Sponge", Seeds = 2, Wide = 0.38, Tall = 0.85, Size = { 0.7, 1.35 }, Out = 0.35, Rise = 1, Smooth = true,
		Colours = { rgb(158, 84, 72), rgb(142, 92, 108) },
		Likes = function(p) return 0.68 * Low(p) * Smooth(0.2, 0.6, p.Up) end,
	},
	{
		Name = "Fan", Make = Tender.Fan, Skin = "Fan", Seeds = 3, Wide = 0.42, Tall = 1, Size = { 0.8, 1.7 }, Out = 1, Rise = 0.45, Flat = true, Reach = 0.2,
		Colours = { rgb(206, 62, 44), rgb(226, 132, 34), rgb(156, 66, 164), rgb(214, 84, 104) },
		Likes = function(p) return 1.25 * Side(p) * Across(p) * Smooth(0.35, 0.65, p.Open) end,
	},
	{
		Name = "Tree", Make = Tender.Tree, Skin = "Flesh", Fine = 0.72, Seeds = 3, Wide = 0.3, Tall = 0.6, Size = { 0.7, 1.5 }, Out = 1, Rise = 0.25, Reach = 0.15,
		Colours = { rgb(224, 62, 96), rgb(236, 106, 48), rgb(190, 78, 178), rgb(228, 88, 130) },
		Likes = function(p) return 1.05 * Side(p) end,
	},
	{
		Name = "Leather", Make = Tender.Leather, Skin = "Flesh", Seeds = 2, Wide = 0.32, Tall = 0.35, Size = { 0.7, 1.5 }, Out = 0.6, Rise = 0.8, Reach = 0.08,
		Colours = { rgb(186, 168, 110), rgb(150, 156, 92), rgb(192, 150, 132) },
		Likes = function(p) return 0.75 * Smooth(0.2, 0.6, p.Up) end,
	},
} :: { Kind }

-- What stands between them.
Kinds.Middling = {
	{
		Name = "Bush", Make = Stony.Bush, Skin = "Branch", Seeds = 3, Wide = 0.25, Tall = 0.28, Size = { 0.6, 1.35 }, Out = 0.7, Rise = 0.5,
		Colours = { rgb(206, 96, 128), rgb(182, 140, 82), rgb(212, 122, 96), rgb(150, 92, 160) },
		Likes = function(p) return 1.1 * Smooth(0, 0.5, p.Up) end,
	},
	{
		Name = "Fingers", Make = Stony.Fingers, Skin = "Branch", Seeds = 3, Wide = 0.23, Tall = 0.3, Size = { 0.6, 1.1 }, Out = 0.6, Rise = 0.8,
		Colours = { rgb(186, 172, 72), rgb(102, 128, 178), rgb(152, 144, 96), rgb(184, 134, 84) },
		Likes = function(p) return 0.8 * Smooth(0.1, 0.6, p.Up) end,
	},
	{
		Name = "Plume", Make = Tender.Plume, Skin = "Flesh", Seeds = 2, Wide = 0.3, Tall = 0.85, Size = { 0.6, 1.15 }, Out = 0.6, Rise = 0.9, Reach = 0.3,
		Colours = { rgb(158, 104, 156), rgb(186, 158, 92), rgb(200, 128, 96) },
		Likes = function(p) return 0.72 * Smooth(-0.1, 0.35, p.Up) * Smooth(0.4, 0.7, p.Open) end,
	},
	{
		Name = "Whips", Make = Tender.Whips, Skin = "Flesh", Seeds = 2, Wide = 0.3, Tall = 1.2, Size = { 0.6, 1.1 }, Out = 0.8, Rise = 0.7, Reach = 0.35,
		Colours = { rgb(206, 70, 46), rgb(196, 96, 60) },
		Likes = function(p) return 0.42 * Side(p) end,
	},
	{
		Name = "Tubes", Make = Stony.Tubes, Skin = "Sponge", Seeds = 3, Wide = 0.2, Tall = 0.55, Size = { 0.6, 1.3 }, Out = 0.7, Rise = 0.8, Smooth = true,
		Colours = { rgb(222, 176, 40), rgb(120, 86, 176), rgb(210, 96, 50) },
		Likes = function(p) return 0.7 * Smooth(0.9, 0.5, p.Up) * Smooth(-0.3, 0.1, p.Up) end,
	},
	{
		Name = "SmallTree", Make = Tender.Tree, Skin = "Flesh", Fine = 0.72, Seeds = 3, Wide = 0.26, Tall = 0.6, Size = { 0.4, 0.8 }, Out = 1, Rise = 0.3, Reach = 0.15,
		Colours = { rgb(232, 74, 110), rgb(240, 124, 60), rgb(200, 92, 186), rgb(236, 176, 70) },
		Likes = function(p) return 0.95 * Side(p) end,
	},
	{
		Name = "SmallLettuce", Make = Stony.Lettuce, Skin = "Branch", Seeds = 3, Wide = 0.45, Tall = 0.42, Size = { 0.35, 0.8 }, Out = 0.85, Rise = 0.5,
		Colours = { rgb(178, 142, 82), rgb(194, 112, 126), rgb(112, 146, 96), rgb(144, 112, 172) },
		Likes = function(p) return 0.85 * Smooth(-0.2, 0.2, p.Up) end,
	},
	{
		Name = "SmallBoulder", Make = Stony.Boulder, Skin = "Star", Seeds = 3, Wide = 0.5, Tall = 0.45, Size = { 0.3, 0.7 }, Out = 0.8, Rise = 0.3, Smooth = true,
		Colours = { rgb(168, 154, 82), rgb(106, 142, 104), rgb(184, 120, 92), rgb(136, 104, 156) },
		Likes = function(p) return 0.7 * Smooth(-0.4, 0.2, p.Up) end,
	},
	{
		Name = "SmallTable", Make = Stony.Table, Skin = "Branch", Seeds = 3, Wide = 0.8, Tall = 0.7, Size = { 0.25, 0.5 }, Out = 0.3, Rise = 1,
		Colours = { rgb(166, 134, 84), rgb(132, 140, 82), rgb(120, 116, 160), rgb(186, 122, 116) },
		Likes = function(p) return 0.75 * Top(p) end,
	},
} :: { Kind }

-- What fills the last gaps, so that hardly any stone is bare.
Kinds.Small = {
	{
		Name = "SmallBush", Make = Stony.Bush, Skin = "Branch", Seeds = 3, Wide = 0.24, Tall = 0.28, Size = { 0.35, 0.65 }, Out = 0.9, Rise = 0.2,
		Colours = { rgb(212, 106, 140), rgb(186, 150, 90), rgb(214, 134, 100), rgb(162, 104, 172) },
		Likes = function(p) return 0.9 * Smooth(-0.2, 0.3, p.Up) end,
	},
	{
		Name = "SmallFingers", Make = Stony.Fingers, Skin = "Branch", Seeds = 3, Wide = 0.23, Tall = 0.3, Size = { 0.4, 0.7 }, Out = 0.9, Rise = 0.4,
		Colours = { rgb(192, 180, 82), rgb(112, 136, 184), rgb(158, 150, 100), rgb(190, 140, 90) },
		Likes = function(p) return 0.85 * Smooth(-0.1, 0.4, p.Up) end,
	},
	{
		Name = "SmallBrain", Make = Stony.Brain, Skin = "Brain", Seeds = 2, Wide = 0.48, Tall = 0.42, Size = { 0.2, 0.42 }, Out = 1, Rise = 0.1, Smooth = true,
		Colours = { rgb(146, 156, 76), rgb(176, 134, 84), rgb(92, 146, 116) },
		Likes = function(p) return 0.7 * Smooth(-0.5, 0.2, p.Up) end,
	},
	{
		Name = "SmallBoulder", Make = Stony.Boulder, Skin = "Star", Seeds = 3, Wide = 0.45, Tall = 0.16, Size = { 0.25, 0.75 }, Out = 1, Rise = 0, Smooth = true, Squash = 0.35,
		Colours = { rgb(214, 128, 52), rgb(196, 78, 92), rgb(150, 160, 86), rgb(150, 110, 170) },
		Likes = function(p) return 0.8 * Smooth(1, 0.3, p.Up) end,
	},
	{
		Name = "SmallLettuce", Make = Stony.Lettuce, Skin = "Branch", Seeds = 3, Wide = 0.45, Tall = 0.42, Size = { 0.25, 0.45 }, Out = 1, Rise = 0.3,
		Colours = { rgb(178, 142, 82), rgb(194, 112, 126), rgb(112, 146, 96), rgb(144, 112, 172) },
		Likes = function(p) return 0.7 * Smooth(-0.4, 0.1, p.Up) end,
	},
	{
		Name = "SmallTree", Make = Tender.Tree, Skin = "Flesh", Fine = 0.72, Seeds = 3, Wide = 0.26, Tall = 0.6, Size = { 0.25, 0.45 }, Out = 1, Rise = 0.2, Reach = 0.15,
		Colours = { rgb(232, 74, 110), rgb(240, 124, 60), rgb(200, 92, 186), rgb(236, 176, 70) },
		Likes = function(p) return 0.8 * Side(p) end,
	},
} :: { Kind }

-- What is low enough to grow where a camera passes close over the rock.
Kinds.Crust = {
	{
		Name = "SmallBoulder", Make = Stony.Boulder, Skin = "Star", Seeds = 3, Wide = 0.45, Tall = 0.16, Size = { 0.16, 0.42 }, Out = 1, Rise = 0, Smooth = true, Squash = 0.35,
		Colours = { rgb(206, 104, 44), rgb(120, 150, 78), rgb(178, 74, 96), rgb(128, 104, 164) },
		Likes = function() return 0.8 end,
	},
	{
		Name = "SmallFingers", Make = Stony.Fingers, Skin = "Branch", Seeds = 3, Wide = 0.23, Tall = 0.3, Size = { 0.24, 0.42 }, Out = 0.9, Rise = 0.4,
		Colours = { rgb(196, 176, 70), rgb(100, 128, 188), rgb(206, 120, 86) },
		Likes = function(p) return 0.8 * Smooth(-0.1, 0.4, p.Up) end,
	},
	{
		Name = "SmallBush", Make = Stony.Bush, Skin = "Branch", Seeds = 3, Wide = 0.24, Tall = 0.28, Size = { 0.24, 0.42 }, Out = 0.9, Rise = 0.2,
		Colours = { rgb(212, 106, 140), rgb(150, 160, 84), rgb(162, 104, 172) },
		Likes = function(p) return 0.8 * Smooth(-0.2, 0.3, p.Up) end,
	},
} :: { Kind }

Kinds.Clam = {
	Name = "Clam", Make = Tender.Clam, Skin = "Star", Seeds = 1, Wide = 0.36, Tall = 0.3, Size = { 1, 1 }, Out = 0.4, Rise = 0.8,
	Colours = { rgb(170, 158, 132) }, Likes = function() return 0 end,
} :: Kind
Kinds.Mantle = {
	Name = "Mantle", Make = Tender.Mantle, Skin = "Mantle", Seeds = 1, Wide = 0.36, Tall = 0.3, Size = { 1, 1 }, Out = 0.4, Rise = 0.8, Reach = 0.03, Smooth = true,
	Colours = { rgb(30, 96, 206), rgb(38, 150, 150), rgb(120, 92, 40) }, Likes = function() return 0 end,
} :: Kind
Kinds.Anemone = {
	Name = "Anemone", Make = Tender.Anemone, Skin = "Flesh", Seeds = 1, Wide = 0.45, Tall = 0.25, Size = { 0.55, 0.9 }, Out = 0.7, Rise = 0.6, Reach = 0.12,
	Colours = { rgb(196, 150, 92), rgb(150, 168, 96), rgb(170, 128, 176) }, Likes = function() return 0 end,
} :: Kind
Kinds.Urchin = {
	Name = "Urchin", Make = Tender.Urchin, Skin = "Star", Seeds = 1, Wide = 0.2, Tall = 0.25, Size = { 0.7, 1.1 }, Out = 0.9, Rise = 0.2,
	Colours = { rgb(24, 18, 30), rgb(48, 20, 36) }, Likes = function() return 0 end,
} :: Kind
Kinds.Star = {
	Name = "Star", Make = Tender.Star, Skin = "Star", Seeds = 2, Wide = 0.15, Tall = 0.03, Size = { 0.8, 1.2 }, Out = 1, Rise = 0,
	Colours = { rgb(38, 88, 196), rgb(214, 96, 42) }, Likes = function() return 0 end,
} :: Kind
Kinds.Feathers = {
	Name = "Feathers", Make = Tender.Feathers, Skin = "Flesh", Seeds = 2, Wide = 0.2, Tall = 0.28, Size = { 0.8, 1.35 }, Out = 0.7, Rise = 0.6, Reach = 0.1,
	Colours = { rgb(228, 190, 44), rgb(190, 40, 40), rgb(40, 60, 44) }, Likes = function() return 0 end,
} :: Kind
Kinds.Grass = {
	Name = "Grass", Make = Tender.Grass, Skin = "Grass", Seeds = 2, Wide = 0.26, Tall = 0.35, Size = { 0.8, 1.5 }, Out = 0, Rise = 1, Reach = 0.18,
	Colours = { rgb(92, 124, 48), rgb(112, 130, 58) }, Likes = function() return 0 end,
} :: Kind
Kinds.Rubble = {
	Name = "Rubble", Make = Stony.Rubble, Skin = "Star", Seeds = 3, Wide = 0.5, Tall = 0.05, Size = { 0.7, 1.5 }, Out = 1, Rise = 0,
	Colours = { rgb(196, 176, 148), rgb(176, 150, 132) }, Likes = function() return 0 end,
} :: Kind

return Kinds
