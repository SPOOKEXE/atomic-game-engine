--!strict
--!native
-- A temperate wood as one library: the plants and the ground they stand on. `WildSky` has the air over it.
-- `WildForest` and `SurvivalIsles` are both made of it.
--
--   local Wildwood = require((script :: any).Wildwood)
--   Wildwood.Ground(workspace.Terrain, {})
--   local wood = Wildwood.Grow({ Seed = 4 })
--
-- Call `Ground` before `Grow`: grass ends where the turf of the ground begins, and both take
-- `GrassReach` for that.
--
-- Colours are those of leaves in sun, on the dark side: a crown gets its light from the sun
-- and the sky, and one that starts out bright has no shade left to show.


local Wildwood = {}

-- Metres from the eye to the last grass blade.
local GRASS_REACH = 56
-- And to the last tree drawn one by one.
local TREE_REACH = 4000

-- --- plants ------------------------------------------------------------------

type Recipe = { [string]: any }

-- Every kind here stands in the climate `Grow` sets: 14 degrees, give or take four.
local WARMTH = { 0, 6, 22, 30 }
-- Trees stand where the soil is good and end within a few metres where it is not, which makes
-- woods with an edge and open meadows between them. Shrubs go a little further out.
local WOODED = { 0.47, 0.52, 1, 1 }
-- Broad trees with low boughs close a wood from outside. Behind them stand the tall ones, bare to well over a
-- man's height, so that one can see and walk between the trunks.
local RIM = { 0.47, 0.52, 0.57, 0.64 }
local HALL = { 0.52, 0.58, 1, 1 }
local EDGE = { 0.42, 0.5, 1, 1 }

local RECIPES: { [string]: Recipe } = {
	-- The tree of the wood's edge: a broad crown that comes down nearly to the ground.
	["Wild Oak"] = {
		Form = "Tree",
		Stratum = "Canopy",
		Crown = "Round",
		Leaf = "Ovate",
		Size = { Height = 15, Spread = 7.8, SizeVariation = 0.34 },
		Stem = { StemRadius = 0.42, RootFlare = 0.75, BareStem = 0.13, Lean = 6, Crook = 0.46, BarkColor = "#5d5246", BarkAccent = "#38312a" },
		Branches = { BranchCount = 58, BranchAngleLow = 94, BranchAngleHigh = 25, BranchDroop = 0.12, LightSeeking = 0.35, TwigCount = 11, TwigLength = 0.48, TwigDroop = 0.1 },
		Leaves = { LeafCount = 7500, LeafLength = 0.64, LeafWidth = 0.62, LeafDroop = 0.28, LeafColor = "#1c290f", LeafAccent = "#33441d", AutumnColor = "#a8602a", Translucency = 0.45 },
		Niche = { Temperature = WARMTH, Fertility = RIM, Moisture = { 0.2, 0.35, 1, 1 }, WaterDistance = { 1.4, 3, 10000, 10000 }, Slope = { 0, 0, 34, 43 } },
		Placement = { Spacing = 6.6, Abundance = 1.8, PatchSize = 40, PatchStrength = 0.4, Shade = 0.86, GroundTint = 0.08 },
		Wind = { Flexibility = 0.28 },
	},
	-- The tree of the closed wood: smooth grey trunks under a roof of leaves.
	["Wild Beech"] = {
		Form = "Tree",
		Stratum = "Canopy",
		Crown = "Round",
		Leaf = "Ovate",
		Size = { Height = 20, Spread = 6.6, SizeVariation = 0.26 },
		Stem = { StemRadius = 0.4, RootFlare = 0.9, BareStem = 0.42, Lean = 4, Crook = 0.24, BarkColor = "#7c786d", BarkAccent = "#4c4a42" },
		Branches = { BranchCount = 46, BranchAngleLow = 78, BranchAngleHigh = 24, BranchDroop = 0.16, LightSeeking = 0.4, TwigCount = 12, TwigLength = 0.46, TwigDroop = 0.1 },
		Leaves = { LeafCount = 6800, LeafLength = 0.64, LeafWidth = 0.62, LeafDroop = 0.24, LeafColor = "#1f2e11", LeafAccent = "#394c1f", AutumnColor = "#b0702c", Translucency = 0.6 },
		Niche = { Temperature = WARMTH, Fertility = HALL, Moisture = { 0.2, 0.35, 1, 1 }, WaterDistance = { 1.4, 3, 10000, 10000 }, Slope = { 0, 0, 34, 43 } },
		Placement = { Spacing = 6.8, Abundance = 1.6, PatchSize = 40, PatchStrength = 0.4, Shade = 0.8, GroundTint = 0.08 },
		Wind = { Flexibility = 0.28 },
	},
	-- Taller and narrower, with a paler trunk: it stands out of the oaks.
	["Wild Ash"] = {
		Form = "Tree",
		Stratum = "Canopy",
		Crown = "Column",
		Leaf = "Ovate",
		Size = { Height = 19, Spread = 5.8, SizeVariation = 0.3 },
		Stem = { StemRadius = 0.32, RootFlare = 0.6, BareStem = 0.3, Lean = 5, Crook = 0.34, BarkColor = "#7d776b", BarkAccent = "#4d483f" },
		Branches = { BranchCount = 54, BranchAngleLow = 84, BranchAngleHigh = 24, BranchDroop = 0.2, LightSeeking = 0.35, TwigCount = 14, TwigLength = 0.4 },
		Leaves = { LeafCount = 7500, LeafLength = 0.62, LeafWidth = 0.6, LeafDroop = 0.45, LeafColor = "#203013", LeafAccent = "#3c5024", AutumnColor = "#b98d2e", Translucency = 0.5 },
		Niche = { Temperature = WARMTH, Fertility = WOODED, Moisture = { 0.25, 0.42, 1, 1 }, WaterDistance = { 1.2, 2.6, 10000, 10000 }, Slope = { 0, 0, 34, 43 } },
		Placement = { Spacing = 6, Abundance = 0.7, PatchSize = 40, PatchStrength = 0.6, Shade = 0.78, GroundTint = 0.08 },
		Wind = { Flexibility = 0.4 },
	},
	-- Their young, branched to the ground: they close the edge of a wood, so nobody looks in
	-- between bare trunks from a meadow.
	["Oak Sapling"] = {
		Form = "Tree",
		Stratum = "Understory",
		Crown = "Round",
		Leaf = "Lobed",
		Size = { Height = 5.2, Spread = 2.1, SizeVariation = 0.5 },
		Stem = { StemRadius = 0.055, RootFlare = 0.2, BareStem = 0.05, Lean = 12, Crook = 0.4, BarkColor = "#6e6455", BarkAccent = "#4a4238" },
		Branches = { BranchCount = 28, BranchAngleLow = 82, BranchAngleHigh = 34, TwigCount = 5 },
		Leaves = { LeafCount = 4200, LeafLength = 0.17, LeafWidth = 0.62, LeafColor = "#22351a", LeafAccent = "#3c5226", AutumnColor = "#a8682c", Translucency = 0.85 },
		Niche = { Temperature = WARMTH, Fertility = EDGE, Moisture = { 0.2, 0.35, 1, 1 }, WaterDistance = { 1.2, 2.4, 10000, 10000 }, Slope = { 0, 0, 36, 45 }, Light = { 0.05, 0.22, 0.8, 0.97 } },
		Placement = { Abundance = 0.45, Spacing = 2.3, PatchSize = 12, PatchStrength = 0.7, Shade = 0.45, GroundTint = 0.1, Collision = 0 },
		Wind = { Flexibility = 0.5 },
	},
	-- A shrub to a man's height with leaves big enough to look at.
	["Wayfaring Bush"] = {
		Form = "Shrub",
		Stratum = "Understory",
		Leaf = "Ovate",
		Size = { Height = 2.1, Spread = 1.25, SizeVariation = 0.4, Stems = 7 },
		Stem = { StemRadius = 0.022, BareStem = 0.06, Lean = 40, Crook = 0.35, BarkColor = "#6b5c4a", BarkAccent = "#463b30" },
		Branches = { BranchCount = 46, BranchAngleLow = 70, BranchAngleHigh = 40, TwigCount = 4 },
		Leaves = { LeafCount = 2300, LeafLength = 0.115, LeafWidth = 0.55, LeafDroop = 0.3, LeafColor = "#2c431d", LeafAccent = "#4c642c", AutumnColor = "#9c4a2a", Translucency = 0.8 },
		Niche = { Temperature = WARMTH, Fertility = EDGE, Moisture = { 0.2, 0.35, 1, 1 }, WaterDistance = { 0.6, 1.4, 10000, 10000 }, Light = { 0.06, 0.25, 0.85, 1 }, Slope = { 0, 0, 36, 46 } },
		Placement = { Abundance = 0.6, Spacing = 1.9, PatchSize = 10, PatchStrength = 0.75, Shade = 0.5, GroundTint = 0.1, Collision = 0 },
		Wind = { Flexibility = 0.6 },
	},
	-- Tall yellow spikes in stands along the water and in wet hollows.
	["Goldenrod"] = {
		Form = "Flower",
		Stratum = "Understory",
		Size = { Height = 1.05, Spread = 0.4, SizeVariation = 0.35, Stems = 3 },
		Stem = { StemRadius = 0.0022, Lean = 14 },
		Blades = { BladeCount = 26, BladeWidth = 0.026, BladeBend = 0.6 },
		Leaves = { LeafColor = "#3c5222", LeafAccent = "#5a6e30", AutumnColor = "#8a7a3a" },
		Flowers = { FlowerCount = 64, FlowerSpike = 0.3, PetalCount = 5, PetalLength = 0.013, PetalWidth = 0.75, PetalCup = 30, PetalColor = "#c8a01e", PetalAccent = "#dab83c", CenterSize = 0.2, CenterColor = "#a07818", BloomStart = 0, BloomEnd = 0.7 },
		Niche = { Temperature = WARMTH, Moisture = { 0.4, 0.6, 1, 1 }, WaterDistance = { 0.15, 0.4, 5, 14 }, Light = { 0.4, 0.6, 1, 1 } },
		Placement = { Abundance = 0.7, Spacing = 0.7, PatchSize = 7, PatchStrength = 0.95, GroundTint = 0.1, Collision = 0 },
		Wind = { Flexibility = 0.8 },
	},
	["Bracken"] = {
		Form = "Fern",
		Stratum = "Understory",
		Size = { Height = 0.75, Spread = 0.7, SizeVariation = 0.45 },
		Leaves = { LeafCount = 13, LeafLength = 0.95, LeafWidth = 0.42, LeafDroop = 0.6, LeafColor = "#2f4720", LeafAccent = "#50662f", AutumnColor = "#7a5630", Translucency = 0.7 },
		Niche = { Temperature = WARMTH, Moisture = { 0.35, 0.5, 1, 1 }, Light = { 0, 0.06, 0.5, 0.75 }, Slope = { 0, 0, 40, 55 } },
		Placement = { Abundance = 1.7, Spacing = 0.7, PatchSize = 8, PatchStrength = 0.85, Shade = 0.3, SlopeAlign = 0.5, GroundTint = 0.1, Collision = 0 },
		Wind = { Flexibility = 0.7 },
	},
	-- The grass of the open slopes, to the knee, in clumps that lie over. They stand with the slope: upright ones
	-- would sink into a steep hill on their upper side, and only the tips of their blades would look out.
	["Lush Grass"] = {
		Form = "Grass",
		Stratum = "Ground",
		Size = { Height = 0.5, Spread = 0.5, SizeVariation = 0.45 },
		Blades = { BladeCount = 46, BladeWidth = 0.0125, BladeBend = 0.85 },
		Leaves = { LeafColor = "#30421f", LeafAccent = "#4f5d2f", AutumnColor = "#8f8648", Translucency = 0.45, Evergreen = 0.6 },
		Niche = { Temperature = WARMTH, Moisture = { 0.1, 0.25, 1, 1 }, Fertility = { 0, 0.1, 1, 1 }, Slope = { 0, 0, 34, 45 }, Light = { 0.25, 0.55, 1, 1 } },
		Placement = { Abundance = 7, Spacing = 0.12, PatchSize = 3, PatchStrength = 0.22, Shade = 0, SlopeAlign = 0.8, GroundTint = 0.35, Collision = 0 },
		Wind = { Flexibility = 1 },
	},
	-- Shorter and wider between it, and thin into the wood's edge.
	["Edge Grass"] = {
		Form = "Grass",
		Stratum = "Ground",
		Size = { Height = 0.26, Spread = 0.46, SizeVariation = 0.35 },
		Blades = { BladeCount = 48, BladeWidth = 0.0135, BladeBend = 0.95 },
		Leaves = { LeafColor = "#2b3c1f", LeafAccent = "#45542b", AutumnColor = "#847c44", Translucency = 0.45, Evergreen = 0.6 },
		Niche = { Temperature = WARMTH, Moisture = { 0.1, 0.25, 1, 1 }, Fertility = { 0, 0, 1, 1 }, Slope = { 0, 0, 34, 45 }, Light = { 0.12, 0.34, 1, 1 } },
		Placement = { Abundance = 5, Spacing = 0.12, PatchSize = 2, PatchStrength = 0.2, Shade = 0, SlopeAlign = 0.8, GroundTint = 0.35, Collision = 0 },
		Wind = { Flexibility = 1 },
	},
	-- Broad leaves close to the ground: what a wood floor has where a little sun gets in.
	["Wood Sorrel"] = {
		Form = "Grass",
		Stratum = "Ground",
		Leaf = "Lobed",
		Size = { Height = 0.2, Spread = 0.42, SizeVariation = 0.5 },
		Blades = { BladeCount = 15, BladeWidth = 0.085 },
		Leaves = { LeafColor = "#304a1c", LeafAccent = "#4b662a", AutumnColor = "#6c6a34", Translucency = 0.8, Evergreen = 0.6 },
		Niche = { Temperature = WARMTH, Moisture = { 0.2, 0.35, 1, 1 }, Fertility = { 0, 0, 1, 1 }, Slope = { 0, 0, 40, 52 }, Light = { 0, 0.03, 0.5, 0.75 } },
		Placement = { Abundance = 1.3, Spacing = 0.2, PatchSize = 5, PatchStrength = 0.92, SlopeAlign = 0.6, GroundTint = 0.15, Collision = 0 },
		Wind = { Flexibility = 0.4 },
	},
	-- Leaves of last autumn and the one before, from three kinds of tree.
	["Leaf Litter"] = {
		Form = "Litter",
		Stratum = "Ground",
		Size = { Height = 0.045, Spread = 0.8, SizeVariation = 0.35 },
		Blades = { BladeCount = 72, BladeWidth = 0.068 },
		Leaves = { LeafColor = "#41352a", LeafAccent = "#73634b", AutumnColor = "#6a452c", Evergreen = 1, Translucency = 0.1 },
		Niche = { Temperature = WARMTH, Moisture = { 0, 0, 1, 1 }, Fertility = { 0, 0, 1, 1 }, Slope = { 0, 0, 34, 44 }, Light = { 0, 0, 0.3, 0.6 } },
		Placement = { Abundance = 7, Spacing = 0.16, PatchSize = 3, PatchStrength = 0.3, SlopeAlign = 1, Sink = 0, Collision = 0 },
		Wind = { Flexibility = 0 },
	},
	["Dead Twigs"] = {
		Form = "Log",
		Stratum = "Ground",
		Size = { Height = 1.4, Spread = 0.42, SizeVariation = 0.7 },
		Stem = { StemRadius = 0.016, Crook = 1, BarkColor = "#6a5c4c", BarkAccent = "#463c32" },
		Branches = { BranchCount = 8 },
		Leaves = { LeafColor = "#5a4e3e", LeafAccent = "#5a4e3e", Evergreen = 1 },
		Flowers = { CenterColor = "#8a7458" },
		Niche = { Temperature = WARMTH, Moisture = { 0, 0, 1, 1 }, Fertility = { 0, 0, 1, 1 }, Slope = { 0, 0, 30, 40 }, Light = { 0, 0, 0.3, 0.6 } },
		Placement = { Abundance = 1.1, Spacing = 0.9, PatchSize = 5, PatchStrength = 0.7, SlopeAlign = 1, Sink = 0, Collision = 0 },
		Wind = { Flexibility = 0 },
	},
	-- Yellow heads over the grass, in drifts some metres wide.
	["Hawkbit"] = {
		Form = "Flower",
		Stratum = "Ground",
		Size = { Height = 0.52, Spread = 0.2, SizeVariation = 0.3, Stems = 4 },
		Stem = { StemRadius = 0.0026, Lean = 16 },
		Blades = { BladeCount = 8, BladeWidth = 0.022, BladeBend = 0.8 },
		Leaves = { LeafColor = "#45601f", LeafAccent = "#62782e" },
		Flowers = { FlowerCount = 4, PetalCount = 21, PetalLength = 0.022, PetalWidth = 0.32, PetalCup = 16, PetalColor = "#dcb62a", PetalAccent = "#e6cc54", CenterColor = "#c49a20", CenterSize = 0.35, BloomStart = 0, BloomEnd = 0.6 },
		Niche = { Temperature = WARMTH, Moisture = { 0.1, 0.25, 0.95, 1 }, Fertility = { 0, 0.1, 1, 1 }, Light = { 0.55, 0.8, 1, 1 }, Slope = { 0, 0, 38, 50 } },
		Placement = { Abundance = 1.5, Spacing = 0.2, PatchSize = 9, PatchStrength = 1, GroundTint = 0.1, Collision = 0 },
		Wind = { Flexibility = 0.9 },
	},
	-- Stiff pale tufts that hold the dunes, from where the storms reach up to the first turf.
	["Marram Grass"] = {
		Form = "Grass",
		Stratum = "Ground",
		Size = { Height = 0.78, Spread = 0.42, SizeVariation = 0.4 },
		Blades = { BladeCount = 60, BladeWidth = 0.0075, BladeBend = 0.6 },
		Leaves = { LeafColor = "#6f7a45", LeafAccent = "#a39a62", AutumnColor = "#a8965e", Translucency = 0.5, Evergreen = 0.7 },
		Niche = { Temperature = WARMTH, Slope = { 0, 0, 34, 46 }, Light = { 0.3, 0.6, 1, 1 } },
		Placement = { Abundance = 2.2, Spacing = 0.34, PatchSize = 9, PatchStrength = 0.92, SlopeAlign = 0.2, GroundTint = 0.05, Collision = 0 },
		Wind = { Flexibility = 0.8 },
	},
	["Fallen Log"] = {
		Leaves = { LeafColor = "#35401f" },
		Niche = { Temperature = WARMTH, Moisture = { 0, 0.2, 1, 1 }, Slope = { 0, 0, 20, 30 } },
		Placement = { Abundance = 0.17 },
	},
	["Bulrush"] = {
		Size = { Height = 1.05 },
		Leaves = { LeafColor = "#40592a", LeafAccent = "#6b7a3a" },
		Flowers = { PetalColor = "#3b2415", PetalAccent = "#4a2f1c" },
		Placement = { Abundance = 1.2, PatchSize = 9, PatchStrength = 1 },
	},
}

-- What the wood grows, trees first. A shorter list costs less and mixes less.
local SPECIES = {
	"Wild Beech", "Wild Oak", "Wild Ash", "Oak Sapling", "Wayfaring Bush", "Goldenrod", "Bracken", "Fallen Log",
	"Lush Grass", "Edge Grass", "Wood Sorrel", "Leaf Litter", "Dead Twigs", "Hawkbit",
}

export type WoodOptions = {
	Seed: number?,
	-- Share of the land under trees, 0 to 1. A half is a land of woods and meadows.
	Wooded: number?,
	-- Metres from one wood to the next.
	PatchSize: number?,
	-- Plants to a square metre, 1 as the recipes have it.
	Density: number?,
	Season: number?,
	Wind: number?,
	-- Metres over the sea to the top of the beach, as `Ground` has it. Nothing grows on the lower half of it.
	Beach: number?,
	GrassReach: number?,
	TreeReach: number?,
	-- Seconds that a way through the plants can be seen, 90 without it.
	Trail: number?,
	-- Species to grow besides or instead of the usual ones.
	Species: { string }?,
}

-- Registers the recipes of this wood and grows them on the ground of the world.
function Wildwood.Grow(options: WoodOptions): VegetationLayer
	local vegetation = game:GetService("VegetationService")
	local beach = options.Beach or 0
	-- Over the reach of the waves of a storm, for grass in the sea looks drowned.
	RECIPES["Marram Grass"].Niche.WaterDistance = { beach * 0.7, beach * 0.9, beach * 1.2, beach * 1.6 }
	for name, recipe in RECIPES do
		vegetation:SetRecipe(name, recipe :: any)
	end
	local wood = Instance.new("VegetationLayer")
	wood.Name = "Wildwood"
	wood.Species = table.concat(options.Species or SPECIES, ", ")
	wood.Seed = options.Seed or 1
	wood.Temperature = 14
	wood.TemperatureVariation = 3
	wood.Moisture = 0.6
	-- Good and poor soil change places every few hundred metres; the middle of it says how much is wooded.
	wood.Fertility = 0.5 + ((options.Wooded or 0.6) - 0.5) * 0.5
	wood.FertilityVariation = 0.4
	wood.ClimateScale = options.PatchSize or 420
	wood.WaterLevel = beach * 0.55
	wood.Season = options.Season or 0.25
	wood.Wind = options.Wind or 1
	wood.ViewDistance = 300
	wood.FarDistance = options.TreeReach or TREE_REACH
	wood.GroundDistance = options.GrassReach or GRASS_REACH
	wood.Density = options.Density or 1.6
	wood.TrailSeconds = options.Trail or 90
	-- Leaves shade the leaves behind them, so a crown is dark inside.
	wood.CrownShade = 0.9
	wood.LushColor = Color3.fromRGB(64, 88, 30)
	wood.MossColor = Color3.fromRGB(50, 66, 32)
	wood.DryColor = Color3.fromRGB(92, 100, 44)
	wood.ColdColor = Color3.fromRGB(70, 92, 48)
	wood.Parent = workspace

	-- Reeds stand in fresh water and not in surf, so their layer knows of no sea. A creek runs out over the beach all the
	-- same. No rule of a plant goes by height alone, so here it gets a degree colder with every metre, and reeds
	-- cannot stand the heat of the beach, nor the cold 110 metres up.
	RECIPES["Bulrush"].Niche = { Temperature = { -60, -50, 60 - beach, 60 - beach * 0.7 } }
	vegetation:SetRecipe("Bulrush", RECIPES["Bulrush"] :: any)
	local reeds = wood:Clone() :: VegetationLayer
	reeds.Name = "Wildwood reeds"
	reeds.Species = "Bulrush"
	reeds.WaterLevel = -10000
	reeds.Temperature, reeds.TemperatureVariation, reeds.LapseRate = 60, 0, 100
	-- That climate is for its place only and has no say in its colour.
	reeds.ColdColor, reeds.DryColor, reeds.MossColor = reeds.LushColor, reeds.LushColor, reeds.LushColor
	reeds.Parent = workspace
	if beach > 0 then
		local dunes = wood:Clone() :: VegetationLayer
		dunes.Name = "Wildwood dunes"
		dunes.Species = "Marram Grass"
		dunes.WaterLevel = 0
		dunes.Parent = workspace
	end
	return wood
end

-- --- ground ------------------------------------------------------------------

export type GroundOptions = {
	GrassReach: number?,
	TreeReach: number?,
	-- Metres over the sea to the top of the beach, 0 for a land with no sea.
	Beach: number?,
	-- The heights far trees stand between, so no crowns are drawn on a beach or a bare top.
	LowestTree: number?,
	HighestTree: number?,
}

-- Covers `ground` with turf of several kinds, leaf mould under trees, sand and shingle, river stones, scree and rock.
function Wildwood.Ground(ground: Terrain, options: GroundOptions)
	local grassReach = options.GrassReach or GRASS_REACH
	local treeReach = options.TreeReach or TREE_REACH
	local index = 0
	local function layer(name: string, material: string, tile: number, color: Color3, rules: { [string]: any })
		local cover = Instance.new("TerrainLayer")
		cover.Name = name
		cover.Index = index
		cover.MaterialId = `demoassets/shared/image/ground/{material}.amat`
		cover.TileSize = tile
		cover.Color = color
		for property, value in rules do
			(cover :: any)[property] = value
		end
		cover.Parent = ground
		index += 1
	end
	-- Later layers lie over earlier ones. The turf is the ground itself drawn a few times more,
	-- so a meadow does not go bald where its real grass stops.
	local function turf(name: string, color: Color3, rules: { [string]: any })
		rules.TurfHeight = 0.22
		-- Among the last thousand leaves of the real grass, so no bare ring lies between.
		rules.TurfFrom = grassReach * 0.45
		rules.TurfSize = 0.1
		rules.TurfColor = Color3.new(0.95, 0.95, 0.9)
		layer(name, "meadow", 3.4, color, rules)
	end
	-- The map is olive, the leaves of the grass are not: these take the red out of it.
	turf("Meadow", Color3.new(0.46, 0.7, 0.74), {})
	-- No hill is one lawn, but its greens differ in how light they are and hardly in hue: thin soil bleaches grass
	-- a little and wet hollows darken it.
	turf("Dry turf", Color3.new(0.52, 0.8, 0.82), { Cover = 0.4, PatchSize = 64 })
	turf("Lush turf", Color3.new(0.37, 0.61, 0.64), { Cover = 0.34, PatchSize = 32, MaximumSlope = 26, SlopeBlend = 8 })
	turf("High turf", Color3.new(0.52, 0.72, 0.78), { Cover = 0.5, PatchSize = 64, MinimumHeight = 140, HeightBlend = 90 })
	-- Where turf cannot hold, the hill itself comes out: stones first, then ledges of rock.
	layer("Scree", "stones", 2.9, Color3.new(0.4, 0.44, 0.44), { MinimumSlope = 37, SlopeBlend = 6, Cover = 0.3, PatchSize = 8 })
	layer("Outcrop", "ledge", 5, Color3.new(0.44, 0.47, 0.46), { MinimumSlope = 33, SlopeBlend = 7, Cover = 0.2, PatchSize = 16 })
	-- Leaf mould, where crowns keep the light off: what a wood floor is before anything grows on it.
	layer("Wood floor", "woodland", 1.7, Color3.new(0.27, 0.29, 0.29), { UnderTrees = 0.28, MaximumSlope = 41, SlopeBlend = 6 })
	local beach = options.Beach or 0
	if beach > 0 then
		layer("Sand", "sand", 2.6, Color3.new(0.7, 0.77, 0.94), { MaximumHeight = beach, HeightBlend = beach * 0.6 })
		-- Banks of it, as the last storm left them.
		layer("Shingle", "pebbles", 2.2, Color3.new(0.76, 0.72, 0.67), {
			MaximumHeight = beach * 0.9,
			HeightBlend = beach * 0.4,
			Cover = 0.32,
			PatchSize = 16,
		})
	end
	-- Gravel bars here and there, dark with wet, and turf down to the water between them.
	layer("River stones", "stones", 2.9, Color3.new(0.42, 0.43, 0.41), { NearWater = 1.1, Cover = 0.45, PatchSize = 8 })
	layer("Rock", "ledge", 5, Color3.new(0.48, 0.5, 0.48), { MinimumSlope = 45, SlopeBlend = 7 })
	layer("Crag", "crag", 14, Color3.new(0.54, 0.57, 0.62), { MinimumSlope = 43, MaximumSlope = 66, SlopeBlend = 6, Cover = 0.45, PatchSize = 16 })
	-- The wood where a tree is a pixel or two: the tops of its crowns, on to the horizon.
	layer("Far canopy", "meadow", 48, Color3.new(0.4, 0.5, 0.36), {
		From = treeReach * 0.95,
		CrownSize = 8,
		MaximumSlope = 34,
		SlopeBlend = 10,
		MinimumHeight = options.LowestTree or 1,
		MaximumHeight = options.HighestTree or 4000,
		HeightBlend = 2,
	})
end

-- --- water -------------------------------------------------------------------

-- The sea at height zero with surf on its beaches, and one body for every river and creek the ground has.
--
-- @param wind Metres a second over the sea: 4 for a mild day, 9 for a fresh one with white crests, 15 for a storm.
function Wildwood.Sea(wind: number?): (WaterBody, WaterBody)
	local sea = Instance.new("WaterBody")
	sea.Name = "Sea"
	sea.Shape = Enum.WaterShape.Ocean
	-- The box its shore is looked for in, which goes along with whoever looks.
	sea.Size = Vector3.new(512, 600, 512)
	sea.CellSize = 512 / 384
	sea.ShoreWaves = true
	sea.ShoreFollowsViewer = true
	sea.Density = 1025
	-- The wind raises the waves and the ripples on them alike: a `Swell` with no wind over it is glass.
	sea.WaveModel = Enum.WaterWaveModel.WindSea
	sea.WindSpeed = wind or 7
	sea.Fetch = 40
	sea.WaveLength = 48
	sea.WaveDirection = 325
	sea.WaveCount = 16
	sea.Ripples = 1.5
	-- A northern sea, green grey with what grows and drifts in it: sand goes out of sight in a few metres and shows
	-- little of the net of sunlight.
	sea.Absorption = Color3.new(0.42, 0.17, 0.2)
	sea.Color = Color3.fromRGB(38, 58, 54)
	sea.Turbidity = 0.3
	sea.Caustics = 0.35
	-- Under full white, or the sun burns out the dents and folds in it, and warm against the blue of the sky on it.
	sea.FoamColor = Color3.fromRGB(216, 218, 214)
	sea.Parent = workspace

	local fresh = Instance.new("WaterBody")
	fresh.Name = "Rivers"
	fresh.Shape = Enum.WaterShape.Terrain
	fresh.WaveModel = Enum.WaterWaveModel.Swell
	fresh.WaveHeight = 0.03
	fresh.WaveLength = 2
	fresh.ShoreFade = 1
	fresh.Turbidity = 0.08
	-- Creeks are a hand or two deep: with the usual third of a metre they would be all foam.
	fresh.ShoreFoamDepth = 0.04
	fresh.FoamColor = sea.FoamColor
	-- Drops are lit as if they stood in the open, and most falls here are in the shade of a wood, where they would glow.
	fresh.Spray = 0
	fresh.Parent = workspace
	return sea, fresh
end

return Wildwood
