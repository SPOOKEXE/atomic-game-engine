--!strict
-- What a place sounds like, from numbers alone: no world, no clock, no sound. `Tests` in the demo `WildSoundTests` holds
-- it to the places it was written for.

local Choose = {}

export type Place = {
	-- Metres a second, gusts and all.
	Wind: number,
	-- 0 to 24.
	Hour: number,
	-- 0 dry to 1 a downpour.
	Rain: number,
	-- 0 under the sky to 1 indoors.
	Roof: number,
	-- How much of each stands round the ear, 0 to 1.
	Broadleaf: number,
	Needle: number,
	Grass: number,
	-- 0 in a hollow or a wood to 1 on a bare top.
	Exposed: number,
	-- Degrees Celsius.
	Temperature: number,
	-- Metres to the sea, `math.huge` without one.
	Sea: number,
}

export type Rule = {
	Index: number,
	Material: string,
	MinimumSlope: number,
	MaximumSlope: number,
	MinimumHeight: number,
	MaximumHeight: number,
	NearWater: number,
	-- Layers that are drawn only from afar are no ground to walk on.
	From: number,
}

local function ramp(value: number, from: number, to: number): number
	return math.clamp((value - from) / (to - from), 0, 1)
end

-- 1 between `from` and `to` o'clock, with an hour or `soft` of them to come and go. `to` may lie past midnight.
local function hours(hour: number, from: number, to: number, soft: number): number
	local since = (hour - from) % 24
	local length = (to - from) % 24
	if since <= length then
		return math.min(ramp(since, 0, soft), ramp(length - since, 0, soft))
	end
	return 0
end

-- How dark it is to an animal, 0 by day to 1 by night.
function Choose.Night(hour: number): number
	return hours(hour, 19.5, 5.5, 1.5)
end

-- The level of every bed, 0 to 1 and a little over in a storm. Only what is heard is in the table.
function Choose.Beds(place: Place): { [string]: number }
	local out: { [string]: number } = {}
	local outside = 1 - 0.8 * place.Roof
	local wind = math.max(place.Wind, 0)
	local crowns = math.min(place.Broadleaf + place.Needle, 1)
	local warm = ramp(place.Temperature, 9, 18)
	local dry = 1 - ramp(place.Rain, 0.02, 0.25)
	local open = 1 - crowns
	local function bed(name: string, level: number)
		if level > 0.015 then
			out[name] = level
		end
	end
	-- Leaves need a breeze to touch each other; needles sing in any air.
	bed("wind-leaves", outside * place.Broadleaf * math.min((ramp(wind, 0.4, 11) ^ 0.8) * 1.05 + 0.02, 1.2))
	bed("wind-needles", outside * place.Needle * math.min((wind / 10) ^ 0.75, 1.2))
	bed("wind-grass", outside * place.Grass * (1 - 0.8 * crowns) * math.min(ramp(wind, 0.8, 9) ^ 0.8, 1))
	bed("wind-ridge", outside * math.max(place.Exposed * open, 0.35 * ramp(wind, 7, 16)) * math.min(ramp(wind, 1, 11) ^ 0.9, 1.2))
	bed("rain", outside * ramp(place.Rain, 0, 1) ^ 0.5)
	local grown = place.Grass * open * warm * dry
	bed("meadow", outside * grown * hours(place.Hour, 8.5, 20, 2) * (1 - ramp(wind, 7, 13)))
	bed("crickets", outside * math.max(grown, 0.3 * place.Grass * warm * dry) * hours(place.Hour, 19.5, 4.5, 1.5) * (1 - ramp(wind, 7, 13)))
	bed("dawn", outside * ramp(crowns, 0.05, 0.6) * dry * hours(place.Hour, 3.8, 8.2, 1.3) * ramp(place.Temperature, 0, 8))
	bed("cabin", place.Roof * (0.35 + 0.65 * ramp(wind, 1, 11)))
	return out
end

-- Who may sing here now, and how readily: weights to draw from, empty when nobody does.
function Choose.Birds(place: Place): { [string]: number }
	local out: { [string]: number } = {}
	local quiet = (1 - ramp(place.Rain, 0.05, 0.3)) * (1 - 0.8 * ramp(place.Wind, 9, 16))
	local wood = ramp(place.Broadleaf + place.Needle, 0.03, 0.4)
	local broad, needle = place.Broadleaf, place.Needle
	local day, night = 1 - Choose.Night(place.Hour), Choose.Night(place.Hour)
	local edges = math.max(hours(place.Hour, 3.8, 10, 1.2), hours(place.Hour, 17.5, 21, 1))
	local coast = 1 - ramp(place.Sea, 60, 350)
	local function may(name: string, weight: number)
		if weight * quiet > 0.02 then
			out[name] = weight * quiet
		end
	end
	may("chaffinch", 1.0 * wood * day)
	may("tit", 0.8 * wood * day)
	may("wren", 0.5 * wood * day)
	may("robin", 0.9 * wood * math.max(edges, 0.35 * day))
	may("blackbird", 1.1 * wood * math.max(edges, 0.15 * day))
	may("cuckoo", 0.22 * wood * broad * day)
	may("woodpecker", 0.3 * wood * day * (0.4 + needle + 0.4 * broad))
	may("pigeon", 0.4 * wood * day)
	may("crow", 0.22 * day * (1 - 0.7 * coast))
	may("gull", 1.6 * coast * day)
	may("owl", 0.5 * wood * hours(place.Hour, 21, 4.5, 0.8))
	if night > 0.7 then
		out.gull = nil
	end
	return out
end

-- How many birds are about at once, 0 to 5.
function Choose.Flock(place: Place): number
	local weight = 0
	for _, each in Choose.Birds(place) do
		weight += each
	end
	return math.clamp(math.ceil(weight * 1.1), 0, 5)
end

-- Draws one name of a table of weights with `at` from 0 to 1. The same table and number give the same name.
function Choose.Draw(weights: { [string]: number }, at: number): string?
	local names: { string } = {}
	local total = 0
	for name, weight in weights do
		table.insert(names, name)
		total += weight
	end
	table.sort(names)
	local left = at * total
	for _, name in names do
		left -= weights[name]
		if left <= 0 then
			return name
		end
	end
	return names[#names]
end

-- Which creek a stream of this depth (metres) and speed (metres a second) sounds like.
function Choose.Creek(depth: number, speed: number, rapids: number): string
	local power = math.max(depth, 0.03) * math.max(speed, 0.1) * (1 + 2 * rapids)
	return if power < 0.18 then "creek-small" elseif power < 1.1 then "creek" else "creek-big"
end

-- Words in the names of materials and surfaces, the first that fits wins.
local WORDS: { { string } } = {
	{ "boards", "wood_plank", "woodplank", "plank", "board", "timber", "deck", "log", "roofing" },
	{ "sand", "sand", "beach", "dune" },
	{ "gravel", "gravel", "pebble", "stones", "shingle", "scree", "road", "dirt", "track", "rubble" },
	{ "rock", "rock", "crag", "cliff", "ledge", "stone", "concrete", "slate", "brick", "granite", "basalt", "asphalt", "cobble", "marble" },
	{ "litter", "woodland", "litter", "forest", "floor", "needle", "leaf", "bark", "mud" },
	{ "grass", "grass", "meadow", "moss", "turf", "heath" },
	{ "boards", "wood" },
}

-- Which step a material's name stands for: "grass", "litter", "sand", "gravel", "rock", "boards", or nil for a stranger.
function Choose.Material(name: string): string?
	local lower = string.lower(name)
	for _, words in WORDS do
		for at = 2, #words do
			if string.find(lower, words[at], 1, true) then
				return words[1]
			end
		end
	end
	return nil
end

-- The material on smooth ground: the last layer whose rules hold, as the ground is painted.
--
-- @param slope Degrees from level.
-- @param height Metres over the world's zero.
-- @param water Metres to fresh water.
function Choose.Layer(rules: { Rule }, slope: number, height: number, water: number): string?
	local best, index = nil :: string?, -1
	for _, rule in rules do
		if
			rule.Index > index
			and rule.From <= 0
			and slope >= rule.MinimumSlope
			and slope <= rule.MaximumSlope
			and height >= rule.MinimumHeight
			and height <= rule.MaximumHeight
			and (rule.NearWater <= 0 or water <= rule.NearWater)
		then
			best, index = rule.Material, rule.Index
		end
	end
	return best
end

-- Roads and yards by the squares of eight metres they lie in: four numbers and names for each spot that is covered,
-- x, z, how far it reaches (at most eight metres) and the name of its cover.
export type Ways = { [number]: { any } }
local SQUARE = 8

local function square(x: number, z: number): number
	return math.floor(x / SQUARE) * 1048576 + math.floor(z / SQUARE)
end

-- Covers the ground round a place.
function Choose.Cover(ways: Ways, x: number, z: number, reach: number, name: string)
	local key = square(x, z)
	local spots = ways[key]
	if spots == nil then
		spots = {}
		ways[key] = spots
	end
	table.insert(spots, x)
	table.insert(spots, z)
	table.insert(spots, reach)
	table.insert(spots, name)
end

-- The name of what covers the ground at a place, or nil off the road.
function Choose.Covered(ways: Ways, x: number, z: number): string?
	for besideX = -1, 1 do
		for besideZ = -1, 1 do
			local spots = ways[square(x + besideX * SQUARE, z + besideZ * SQUARE)]
			if spots ~= nil then
				for at = 1, #spots, 4 do
					if (spots[at] - x) ^ 2 + (spots[at + 1] - z) ^ 2 <= spots[at + 2] ^ 2 then
						return spots[at + 3]
					end
				end
			end
		end
	end
	return nil
end

-- Which step is heard: water takes over from the ground, and grass under trees is litter.
--
-- @param ground What `Material` made of the ground.
-- @param crowns How closed the wood is, 0 to 1.
-- @param depth Metres of water over the foot, 0 or less when dry.
-- @return The name of the clip, or nil for a swimmer.
function Choose.Step(ground: string?, crowns: number, depth: number): string?
	if depth > 1.5 then
		return nil
	elseif depth > 0.35 then
		return "wade"
	elseif depth > 0.02 then
		return "step-water"
	end
	local kind = ground or "grass"
	return "step-" .. (if kind == "grass" and crowns > 0.45 then "litter" else kind)
end

-- Which brush a plant answers with, or nil for one too small or a trunk.
function Choose.Brush(form: string, height: number, speed: number): string?
	local how = if speed > 5.5 then "hard" else "soft"
	if form == "Shrub" and height > 0.4 then
		return "brush-bush-" .. how
	elseif form == "Fern" and height > 0.25 then
		return "brush-fern-" .. how
	elseif (form == "Grass" or form == "Flower") and height > 0.3 then
		return "brush-grass-" .. how
	end
	return nil
end

-- Metres from one foot to the other at this speed: three quarters of one in a walk, 1.15 in a run.
function Choose.Stride(speed: number): number
	return math.clamp(0.6 + 0.11 * speed, 0.5, 1.4)
end

return Choose
