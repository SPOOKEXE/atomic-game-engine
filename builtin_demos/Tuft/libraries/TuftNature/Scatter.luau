--!strict
--!optimize 2
-- Plants a whole surface from a recipe: which kinds, how many to a square metre, on what paint, in what drifts.

local Ground = require(script.Parent.Ground)
local Plants = require(script.Parent.Plants)
local Rocks = require(script.Parent.Rocks)
local Shapes = require(script.Parent.Shapes)

local Scatter = {}

export type Layer = {
	-- A plant, or with `Size` a rock of so many metres.
	Kind: string,
	Size: NumberRange?,
	-- To a square metre where it grows thickest.
	Density: number,
	-- How much of that on each paint. Paint not named counts as 1, `Path` as 0.
	On: { [string]: number }?,
	-- Drifts so many metres wide, and what part of the land they cover.
	Drift: number?,
	Share: number?,
	-- Which part of the land it holds, 0 to 1. All layers of a recipe ask one noise, `ZONE` metres wide, so
	-- that ferns stand where the clover ends and do not grow through it.
	Zone: NumberRange?,
	-- Metres kept free beside the path, and how much thicker it grows along the path's edge.
	Clear: number?,
	Edge: number?,
	-- Grows on the bare litter round trunks too.
	Litter: boolean?,
	Steep: number?,
	-- 0 grows straight up, 1 stands out of the slope.
	Follow: number?,
	Scale: number?,
}

export type Options = {
	Seed: number?,
	Density: number?,
	-- How much grows at a place, 0 to 1. Leaves room for a pond, a trunk or a house.
	Keep: ((x: number, z: number) -> number)?,
	-- Where the camera goes, in the surface's space. Beyond `Near` metres from it plants thin out, to a third.
	Focus: { Vector2 }?,
	Near: number?,
	-- Leave out these kinds.
	Without: { string }?,
}

local RECIPES: { [string]: { Layer } } = {
	ForestFloor = {
		{ Kind = "Clover", Density = 11, Drift = 3, Share = 0.72, Zone = NumberRange.new(0, 0.46), On = { Soil = 0.25, Path = 0.03 }, Edge = 0.3, Follow = 0.6 },
		{ Kind = "Grass", Density = 9, Drift = 3, Share = 0.72, Zone = NumberRange.new(0.3, 0.68), On = { Soil = 0.25, Moss = 0.8, Path = 0.03 }, Edge = 0.7, Follow = 0.3 },
		{ Kind = "Fern", Density = 2.1, Drift = 3, Share = 0.8, Zone = NumberRange.new(0.56, 1), On = { Soil = 0.8 }, Clear = 0.35, Follow = 0.4, Scale = 1.2 },
		{ Kind = "Fern", Density = 0.16, Clear = 0.5, Follow = 0.4, Scale = 1.1, Litter = true },
		{ Kind = "TallGrass", Density = 4, Drift = 3.5, Share = 0.16, On = { Soil = 0.3 }, Edge = 0.45, Follow = 0.2 },
		{ Kind = "Broadleaf", Density = 1.3, Drift = 3, Share = 0.3, Zone = NumberRange.new(0.34, 0.6), Clear = 0.15, Follow = 0.4 },
		{ Kind = "Daisy", Density = 6, Drift = 2.6, Share = 0.18, Scale = 0.85, Zone = NumberRange.new(0, 0.55), On = { Soil = 0.1 }, Follow = 0.4 },
		{ Kind = "Lupin", Density = 3.4, Drift = 3.4, Share = 0.12, On = { Soil = 0.1 }, Clear = 0.15, Follow = 0.2 },
		{ Kind = "Poppy", Density = 0.5, Drift = 2.4, Share = 0.05, Zone = NumberRange.new(0.2, 0.7), On = { Soil = 0.1 }, Follow = 0.2, Scale = 0.65 },
		{ Kind = "Bush", Density = 0.07, Drift = 7, Share = 0.4, Clear = 1.2 },
		{ Kind = "Stick", Density = 0.55, On = { Path = 0.3 }, Follow = 1, Litter = true },
		{ Kind = "Pebbles", Density = 5, Drift = 2, Share = 0.6, On = { Path = 1, Moss = 0, Soil = 0.04, Turf = 0 }, Follow = 1, Litter = true },
		{ Kind = "Mossy", Size = NumberRange.new(0.25, 0.9), Density = 0.05, Clear = 0.1 },
	},
	MossBank = {
		{ Kind = "Clover", Density = 10, Drift = 4, Share = 0.6, On = { Soil = 0.25 }, Follow = 0.8 },
		{ Kind = "Fern", Density = 1.5, Drift = 5, Share = 0.55, Follow = 0.5 },
		{ Kind = "Grass", Density = 3, Drift = 4, Share = 0.4, On = { Moss = 0.5 }, Follow = 0.4 },
		{ Kind = "Mossy", Size = NumberRange.new(0.3, 1.3), Density = 0.09 },
	},
	Meadow = {
		{ Kind = "Grass", Density = 13, Drift = 14, Share = 0.85, On = { Soil = 0.3 }, Edge = 0.3, Follow = 0.2 },
		{ Kind = "GoldenGrass", Density = 4, Drift = 16, Share = 0.42, On = { Soil = 0.5 }, Clear = 0.2, Follow = 0.2 },
		{ Kind = "Daisy", Density = 2.2, Drift = 6, Share = 0.45, Follow = 0.2 },
		{ Kind = "Poppy", Density = 0.9, Drift = 7, Share = 0.35, Follow = 0.1 },
		{ Kind = "Lupin", Density = 0.7, Drift = 9, Share = 0.25, Clear = 0.3 },
		{ Kind = "Clover", Density = 3, Drift = 5, Share = 0.4, Edge = 1, Follow = 0.4 },
	},
	StreamEdge = {
		{ Kind = "Reed", Density = 1.4, Drift = 5, Share = 0.4 },
		{ Kind = "Lily", Density = 1, Drift = 4, Share = 0.4 },
		{ Kind = "Grass", Density = 8, Drift = 4, Share = 0.6, Follow = 0.3 },
		{ Kind = "Fern", Density = 0.8, Drift = 5, Share = 0.4, Follow = 0.3 },
		{ Kind = "Clover", Density = 6, Drift = 3, Share = 0.5, Follow = 0.6 },
		{ Kind = "Pebbles", Density = 3, Drift = 3, Share = 0.5, Follow = 1 },
		{ Kind = "River", Size = NumberRange.new(0.15, 0.7), Density = 0.5 },
	},
	CaveFloor = {
		{ Kind = "Cave", Size = NumberRange.new(0.2, 1.1), Density = 0.22, Drift = 5, Share = 0.6, Clear = 0.3 },
		{ Kind = "Fern", Density = 0.12, Drift = 5, Share = 0.3, Clear = 0.4 },
	},
	LakeBed = {
		{ Kind = "Weed", Density = 1.6, Drift = 5, Share = 0.5 },
		{ Kind = "River", Size = NumberRange.new(0.2, 0.9), Density = 0.25, Drift = 6, Share = 0.6 },
	},
}
Scatter.Recipes = RECIPES

-- Metres from one clump to the next.
local ZONE = 6.5
-- What a clump's light and hue lie between: deep and cool, or bright and a little yellow.
local COOL, WARM = Vector3.new(0.62, 0.76, 0.86), Vector3.new(1.2, 1.1, 0.86)

-- Grows a recipe over a surface and answers how many plants and stones there are.
function Scatter.Scatter(parent: Instance?, surface: Ground.Surface, recipe: string | { Layer }, options: Options?): number
	local layers = if type(recipe) == "string" then assert(RECIPES[recipe], `TuftNature has no recipe "{recipe}"`) else recipe
	local wish: Options = options or {}
	local bed = Plants.Bed(parent, surface.Frame, "Growth")
	local size, path = surface.Size, surface.Path
	local count = 0
	for number_, layer in layers do
		if wish.Without and table.find(wish.Without, layer.Kind) then
			continue
		end
		local seed = (wish.Seed or 1) * 911 + number_ * 53
		local spacing = 1 / math.sqrt(layer.Density * (wish.Density or 1))
		local drift, share = 1 / (layer.Drift or 1), layer.Share or 1
		-- Noise lies between about -0.7 and 0.7. This is the level that `share` of the land is above.
		local level = (0.5 - share) * 0.85
		local on: { number } = {}
		for index, name in surface.Paint do
			on[index] = if layer.On and layer.On[name] then layer.On[name] elseif name == "Path" then 0 else 1
		end
		local zone = layer.Zone
		local index = 0
		for row = 0, math.floor(size.Y / spacing) - 1 do
			for column = 0, math.floor(size.X / spacing) - 1 do
				index += 1
				local x = (column + Shapes.Chance(seed, index, 1)) * spacing - size.X / 2
				local z = (row + Shapes.Chance(seed, index, 2)) * spacing - size.Y / 2
				local chance = 1
				if share < 1 then
					local high = math.noise(x * drift + seed, seed * 0.37, z * drift) + 0.3 * math.noise(x * drift * 3.3, seed * 0.71, z * drift * 3.3)
					chance = math.clamp((high - level) * 5 + 0.5, 0, 1)
				end
				if zone then
					local place = 0.5 + (math.noise(x / ZONE, 51.3, z / ZONE) + 0.35 * math.noise(x / ZONE * 2.7, 77.1, z / ZONE * 2.7)) / 0.95
					chance *= math.clamp((place - zone.Min) * 9 + (if zone.Min <= 0 then 9 else 0.5), 0, 1)
						* math.clamp((zone.Max - place) * 9 + (if zone.Max >= 1 then 9 else 0.5), 0, 1)
				end
				local edge = 0
				if path and (layer.Edge or layer.Clear) then
					local from = (path.Distance(x, z)) - path.Width * 0.5
					if from < (layer.Clear or -100) then
						continue
					end
					edge = (layer.Edge or 0) * math.clamp(1 - math.abs(from - 0.15) / 0.7, 0, 1)
				end
				chance = math.min(chance + edge, 1)
				if chance <= 0 then
					continue
				end
				local a, b, c, d = surface.Shown(x, z)
				chance *= a * on[1] + b * on[2] + c * on[3] + d * on[4]
				if surface.Bare and not layer.Litter then
					chance *= 1 - 0.94 * surface.Bare(x, z)
				end
				if wish.Keep then
					chance *= wish.Keep(x, z)
				end
				if wish.Focus and chance > 0 then
					local best = math.huge
					for _, place in wish.Focus do
						best = math.min(best, (place.X - x) ^ 2 + (place.Y - z) ^ 2)
					end
					local near = wish.Near or 14
					chance *= math.clamp(near / math.max(math.sqrt(best), near), 0.33, 1)
				end
				if Shapes.Chance(seed, index, 3) >= chance then
					continue
				end
				local y, normal = surface.At(x, z)
				if normal.Y < (layer.Steep or 0.62) then
					continue
				end
				count += 1
				local turn = Shapes.Chance(seed, index, 4) * 2 * math.pi
				if layer.Size then
					local range = layer.Size
					local wide = range.Min + (range.Max - range.Min) * Shapes.Chance(seed, index, 5) ^ 2.2
					Rocks.Rock(layer.Kind, seed + index, wide, surface.Frame * CFrame.new(x, y, z), parent)
				else
					local up = Vector3.yAxis:Lerp(normal, layer.Follow or 0).Unit
					local face = Vector3.new(math.cos(turn), 0, math.sin(turn))
					local right = face:Cross(up).Unit
					local at = CFrame.fromMatrix(Vector3.new(x, y - 0.01, z), right, up, right:Cross(up))
					-- Neighbours share a hue, and each kind drifts its own way.
					local hue = math.clamp(0.5 + math.noise(x * 0.31 + number_ * 5.3, 33.7, z * 0.31) * 1.1, 0, 1)
					Plants.Put(bed, layer.Kind, seed + index, at, layer.Scale, COOL:Lerp(WARM, hue))
				end
			end
		end
	end
	Plants.Flush(bed)
	return count
end

return Scatter
