--!strict
-- What a kind of animal is, as the libraries of the biomes write it down, and what the kit makes of it.

local Kinds = {}

-- The least and the most of something.
export type Range = { number }

-- How a kind moves its body.
--
-- | Rig | For | What `Speed` and `Stride` mean |
-- |---|---|---|
-- | `Legs` | four legs, lizards and frogs too | metres a second, and metres for one turn of the legs, at a walk, a trot and a gallop |
-- | `Bird` | two legs, and wings if it has any | the same on foot, the third for a run; `Air` has the flight |
-- | `Snake` | no legs | the stride is the length of one bend of its body |
-- | `Fish` | a tail that beats from side to side | the stride is how far one beat takes it |
-- | `Whale` | a tail that beats up and down | the same |
-- | `Swarm` | a cloud of insects, one mesh | not read |
export type Rig = "Legs" | "Bird" | "Snake" | "Fish" | "Whale" | "Swarm"

-- What a kind does all day.
--
-- | Way | What |
-- |---|---|
-- | `Herd` | feeds together, walks on together and rests, on the ground. A group of one is a loner |
-- | `Burrow` | a colony that stands at its holes and is gone when somebody comes near |
-- | `Flock` | birds that feed on the ground and fly on together to the next place |
-- | `Circle` | birds that soar in rings and hardly beat their wings |
-- | `Wing` | birds that fly on and on, in a wedge or a cloud |
-- | `Swim` | under water: at `Water.Depth` below the surface |
-- | `Hover` | swarms of insects over one place |
export type Way = "Herd" | "Burrow" | "Flock" | "Circle" | "Wing" | "Swim" | "Hover"

-- A look within a kind: a male, a calf. `Share` is of the group, 0 to 1.
export type Variant = { Share: number, Size: number? }

export type Coat = {
	-- The colour of a place on the skin: light, not a colour picked on a screen, so a pale coat is 0.6 and a black one
	-- 0.02. `place` is in metres on the standing animal, which looks along -Z with its feet at 0, and `out` is the way
	-- out of the skin. `part` is "Body", "Leg", "Tail", "Ear", "Wing", "Horn", "Eye" or the name that `Build` gave.
	Paint: (place: Vector3, out: Vector3, part: string, variant: number) -> Color3,
	-- "None", "Stripes" (across the body), "Spots", "Patches" (as of a giraffe), "Rosettes", "Scales" or "Feathers".
	Pattern: string?,
	-- How much of the pattern lies there, 0 to 1. Everywhere without it.
	Marks: ((place: Vector3, out: Vector3, part: string, variant: number) -> number)?,
	-- Metres from one stripe, spot, scale or feather to the next.
	PatternSize: number?,
	-- What lies in the pattern. Scales and feathers use it at their edges.
	PatternColour: Color3?,
	-- 0.9 dull fur, 0.5 sleek hair, 0.25 wet skin.
	Roughness: number?,
	-- How long the hairs look: 0 smooth skin, 1 an antelope, 3 a musk ox.
	Shag: number?,
}

export type Species = {
	-- Its own among all biomes, for instance "Savanna Kob".
	Name: string,
	Rig: Rig,
	Way: Way,
	-- Groups on a square kilometre where the biome is whole. Reach 400 m holds half a square kilometre, 60 m a hundredth.
	PerKm2: number,
	-- How many there are in a group.
	Count: Range,
	-- Metres from the middle of a group to its outermost, and how far the group wanders from its home.
	Spread: number,
	Roam: number,
	-- Metres from nose to rump of one of size 1, and the sizes there are.
	Length: number,
	Size: Range,
	Speed: { number },
	Stride: { number },
	-- Metres that a foot is lifted at a walk.
	Lift: number?,
	-- True for what goes in leaps with both feet at once: a hare, a frog, a kangaroo, a sparrow. A leap is a stride long
	-- and some three times `Lift` high.
	Hops: boolean?,
	-- How many radians it leans to each side at every step: 0.12 for a penguin.
	Waddle: number?,
	-- For a `Herd`: on the way from one stop to the next they go one behind the other, and spread out where they stop.
	File: boolean?,
	-- Radians that the neck goes down to feed, that the head then turns back up (below 0), and, for one whose neck is too
	-- short, that the body bows (0 to 0.99). Then metres that the body sinks to lie down. The muzzle has to reach the
	-- ground: the sheet shows it and the check says how high it is.
	Feed: { number }?,
	Lie: number?,
	-- Seconds a group stays at one place, the share of that time spent feeding, and of the groups' stays lying down.
	Stay: number?,
	Feeding: number?,
	Lying: number?,
	-- Metres at which it runs from the eye, 0 for never, and metres at which it is no longer drawn.
	Shy: number,
	Reach: number,
	-- The steepest ground it stands on, in degrees.
	Slope: number?,
	-- Metres of water that it walks through: none without it. For a heron, a moose, a hippo.
	Wade: number?,
	-- For what lives by the water, whether sea, lake or river: metres over its surface. Groups have their homes at the
	-- water's edge and stop only within some 40 m of it and no higher than this, with `Wade` in the shallows as well. Where
	-- a cell of 320 m has no shore it has none of them, so `PerKm2` counts the ground of the cells that have one.
	Shore: number?,
	-- With `Shore`: the least it lives over the water, for what rests on the open sand behind the reeds. It then goes up to
	-- some 55 m from the water and never into it.
	Bank: number?,
	-- For what flies: metres over the ground or over the water on it, metres a second, beats of the wings a second. `Wedge` false flies in a cloud.
	-- `Neck` is how many radians a neck that stands up is laid forward in the air: 1.3 for a stork or a goose.
	Air: { Height: Range, Speed: number, Beat: number, Wedge: boolean?, Neck: number? }?,
	-- For what swims: metres under the surface, and how much deeper than that the water has to be. `Breath` is
	-- how many seconds lie between two times that it comes up, or nil. `Fresh` keeps it out of the sea, and `Salt` out of
	-- lakes and rivers. `Warm` is the coldest and the warmest climate it lives in, in degrees Celsius.
	Water: { Depth: Range, Under: number, Breath: number?, Fresh: boolean?, Salt: boolean?, Warm: Range? }?,
	Variants: { Variant }?,
	-- With `Variants`: a whole group is of one of them, as a pair of white or of grey geese, and `Share` counts groups.
	Alike: boolean?,
	Coat: Coat,
	-- Builds the body with the tools of `Body`. `level` is 1 near by, 2 and 3 far off. Leave small things out there.
	Build: (body: any, level: number, variant: number) -> (),
}

-- The biomes, as `GetBiomeAt` names them, and the library with the animals of each.
Kinds.Biomes = {
	{ Name = "Ice", Library = "PlanetLifeIce" },
	{ Name = "Tundra", Library = "PlanetLifeTundra" },
	{ Name = "Boreal Forest", Library = "PlanetLifeBorealForest" },
	{ Name = "Cold Steppe", Library = "PlanetLifeColdSteppe" },
	{ Name = "Temperate Forest", Library = "PlanetLifeTemperateForest" },
	{ Name = "Temperate Rain Forest", Library = "PlanetLifeTemperateRainForest" },
	{ Name = "Meadow", Library = "PlanetLifeMeadow" },
	{ Name = "Dry Scrub", Library = "PlanetLifeDryScrub" },
	{ Name = "Desert", Library = "PlanetLifeDesert" },
	{ Name = "Savanna", Library = "PlanetLifeSavanna" },
	{ Name = "Dry Tropical Forest", Library = "PlanetLifeDryTropicalForest" },
	{ Name = "Rain Forest", Library = "PlanetLifeRainForest" },
	{ Name = "Wetland", Library = "PlanetLifeWetland" },
	{ Name = "Tropical Shore", Library = "PlanetLifeTropicalShore" },
}

-- The key under which kinds of the water are asked for. They live wherever the water is deep enough, whatever the biome.
Kinds.Water = "Water"
-- Where those are: the module `Animals` in the library of the sea.
Kinds.WaterLibrary = "PlanetSea.Animals"

-- Same words, same number, on every machine.
function Kinds.Hash(words: string): number
	local h = 2166136261
	for index = 1, #words do
		h = bit32.bxor(h, string.byte(words, index))
		h = (h % 65536 * 16777619 + (bit32.rshift(h, 16) * 16777619) % 65536 * 65536) % 4294967296
	end
	return h
end

-- What is wrong with a kind, or an empty list. Everything `check.sh` can say without building it.
function Kinds.Faults(one: Species): { string }
	local faults: { string } = {}
	local function want(good: boolean, what: string)
		if not good then
			table.insert(faults, what)
		end
	end
	local function range(name: string, value: Range, least: number)
		want(#value == 2 and value[1] >= least and value[2] >= value[1], `{name} is the least and the most, from {least} on`)
	end
	want(#one.Name > 2, "it needs a Name")
	range("Count", one.Count, 1)
	range("Size", one.Size, 0.01)
	want(one.PerKm2 > 0 and one.PerKm2 <= 300, "PerKm2 is over 0 and at most 300")
	local met = one.PerKm2 * (one.Count[1] + one.Count[2]) / 2 * math.pi * (one.Reach / 1000) ^ 2
	want(met <= 70, `{math.floor(met)} of them would be in reach at once, and 70 is the most: lower PerKm2, Count or Reach`)
	want(#one.Speed == 3 and #one.Stride == 3, "Speed and Stride have three numbers: walk, trot, run")
	for index = 1, math.min(#one.Speed, #one.Stride) do
		want(one.Speed[index] > 0 and one.Stride[index] > 0, "Speed and Stride are over 0")
		want(index == 1 or one.Speed[index] > one.Speed[index - 1], "each of the three Speeds is higher than the last")
	end
	want(one.Length > 0, "Length is over 0")
	want(one.Reach >= 20 and one.Reach <= 1500, "Reach is 20 to 1500 m")
	want(one.Roam <= 400 and one.Spread <= 200, "Roam is at most 400 m and Spread 200 m")
	want(one.Count[2] < 2 or one.Way == "Circle" or one.Way == "Wing" or one.Way == "Swim" or one.Way == "Hover"
		or one.Spread * 1.77 / math.sqrt(one.Count[2]) > one.Length * 1.5, "Spread is too small for so many: they would stand in each other")
	want(one.Shore == nil or one.Shore > 0 and one.Way ~= "Swim", "Shore is over 0, and not for what swims")
	want(one.Bank == nil or one.Shore ~= nil and one.Bank < one.Shore, "Bank needs a Shore that is higher")
	want(one.Shy < one.Reach, "Shy is less than Reach")
	local flies = one.Way == "Flock" or one.Way == "Circle" or one.Way == "Wing"
	want(not flies or one.Air ~= nil, `a {one.Way} needs Air`)
	want(one.Way ~= "Hover" or one.Air ~= nil, "a swarm needs Air.Height")
	want(one.Way ~= "Swim" or one.Water ~= nil, "what swims needs Water")
	want(one.Way ~= "Hover" or one.Rig == "Swarm", "what hovers has the rig Swarm")
	local shares = 0
	for _, variant in one.Variants or {} do
		shares += variant.Share
	end
	want(one.Variants == nil or math.abs(shares - 1) < 0.01, "the Shares of the Variants add up to 1")
	want(not one.File or one.Way == "Herd", "File is for a Herd")
	want(not one.Alike or one.Variants ~= nil, "Alike needs Variants")
	want(one.Variants == nil or #one.Variants <= 3, "there are at most three Variants")
	return faults
end

return Kinds
