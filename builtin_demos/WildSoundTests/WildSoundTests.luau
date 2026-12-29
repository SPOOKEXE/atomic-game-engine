--!strict
-- Holds the choices of `WildSound` to the places it was written for: with closed eyes one should know a beech wood from
-- a meadow, a beach from a ridge, a cabin from the open, day from night. Only `Choose` is asked, so it needs no sound.
--
-- A failure raises, so `LoadScene` returns false with it. `mono.engine/examples/tests/Scene.cpp` loads this scene.
local Choose = require((script :: any).WildSound.Choose)

type Place = { [string]: number }
type Rule = { [string]: any }

local failures: { string } = {}
local checks = 0

local function check(what: string, holds: boolean)
	checks += 1
	if not holds then
		table.insert(failures, what)
	end
end

local QUIET: Place = {
	Wind = 3,
	Hour = 13,
	Rain = 0,
	Roof = 0,
	Broadleaf = 0,
	Needle = 0,
	Grass = 0,
	Exposed = 0,
	Temperature = 18,
	Sea = math.huge,
}

local function at(changes: { [string]: number }): Place
	local place = table.clone(QUIET)
	for key, value in changes do
		assert(place[key] ~= nil, `no such thing as {key}`)
		place[key] = value
	end
	return place
end

local function loudest(beds: { [string]: number }): string
	local best, name = 0, "nothing"
	for each, level in beds do
		if level > best then
			best, name = level, each
		end
	end
	return name
end

-- Each place, and the bed that leads there.
local PLACES: { { any } } = {
	{ "a beech wood in a wind", at({ Broadleaf = 0.9, Wind = 8 }), "wind-leaves" },
	{ "a pine wood in a wind", at({ Needle = 0.9, Wind = 8 }), "wind-needles" },
	{ "a meadow at noon", at({ Grass = 1 }), "meadow" },
	{ "a meadow at night", at({ Grass = 1, Hour = 23.5, Wind = 1 }), "crickets" },
	{ "a bare top in a gale", at({ Exposed = 1, Wind = 13, Grass = 0.3 }), "wind-ridge" },
	{ "a cabin", at({ Roof = 1, Broadleaf = 0.6, Wind = 5 }), "cabin" },
	{ "a wood at first light", at({ Broadleaf = 0.8, Hour = 5.6, Wind = 1 }), "dawn" },
	{ "a downpour", at({ Rain = 1, Grass = 1, Wind = 4 }), "rain" },
}
for _, each in PLACES do
	local found = loudest(Choose.Beds(each[2]))
	check(`{each[1]} is led by {found} and not by {each[3]}`, found == each[3])
end

-- No level leaps or is lost over a whole day, in any wind, and nothing is louder than the mix allows.
for _, name in { "wind-leaves", "meadow", "crickets", "dawn" } do
	for step = 0, 24 * 60 do
		local function level(hour: number): number
			return Choose.Beds(at({ Grass = 1, Broadleaf = 0.5, Hour = hour }))[name] or 0
		end
		local here = level(step / 60)
		if math.abs(here - level((step + 1) / 60 % 24)) > 0.05 or here > 1.3 then
			check(`{name} leaps at {step // 60}:{step % 60}`, false)
			break
		end
	end
end
local before = 0
for wind = 0, 30, 0.5 do
	local level = Choose.Beds(at({ Broadleaf = 1, Wind = wind }))["wind-leaves"] or 0
	check(`leaves grow with the wind, not at {wind} m/s`, level >= before and level <= 1.2)
	before = level
end

-- Who sings where and when.
local wood = Choose.Birds(at({ Broadleaf = 0.9, Hour = 9 }))
check("a wood by day has finches, tits and a cuckoo", wood.chaffinch ~= nil and wood.tit ~= nil and wood.cuckoo ~= nil)
check("a wood far from the sea has no gulls", wood.gull == nil)
check("a wood by day has no owl", wood.owl == nil)
local night = Choose.Birds(at({ Broadleaf = 0.9, Hour = 0.5 }))
check("a wood by night has an owl alone", night.owl ~= nil and night.chaffinch == nil and night.blackbird == nil)
local beach = Choose.Birds(at({ Sea = 4 }))
check("a beach has gulls", beach.gull ~= nil and beach.chaffinch == nil)
check("a beach by night is without them", Choose.Birds(at({ Sea = 4, Hour = 1 })).gull == nil)
check("rain silences the birds", next(Choose.Birds(at({ Broadleaf = 0.9, Rain = 0.6 }))) == nil)
check("a flock is never more than five", Choose.Flock(at({ Broadleaf = 1, Sea = 0, Hour = 6 })) <= 5)
check("nobody is about in an empty night", Choose.Flock(at({ Hour = 1 })) == 0)
check("midnight is night", Choose.Night(0) == 1 and Choose.Night(12) == 0)

-- A draw follows the weights, always the same way.
check("nobody is drawn from nothing", Choose.Draw({}, 0.5) == nil)
local drawn: { [string]: number } = { crow = 0, gull = 0 }
for step = 0, 999 do
	local name = Choose.Draw({ crow = 1, gull = 3 }, step / 1000) :: string
	drawn[name] += 1
end
check(`three gulls come for one crow, not {drawn.gull} for {drawn.crow}`, math.abs(drawn.gull - 750) <= 2)

-- Water by its size, and the foot on every ground.
check("a trickle", Choose.Creek(0.08, 0.4, 0) == "creek-small")
check("a brook", Choose.Creek(0.4, 1, 0.1) == "creek")
check("a torrent", Choose.Creek(1.2, 2.5, 0.8) == "creek-big")
local GROUNDS = {
	["demoassets/shared/image/ground/meadow.amat Grass"] = "grass",
	["demoassets/shared/image/ground/woodland.amat Wood floor"] = "litter",
	["demoassets/shared/image/ground/beach.amat Sand"] = "sand",
	["demoassets/shared/image/ground/stones.amat River stones"] = "gravel",
	["demoassets/shared/image/ground/crag.amat Rock"] = "rock",
	["demoassets/SurvivalIsles/plank_oak.amat"] = "boards",
	["Wood"] = "boards",
	["Concrete"] = "rock",
}
for name, kind in GROUNDS :: { [string]: string } do
	check(`{name} is {kind}, not {Choose.Material(name)}`, Choose.Material(name) == kind)
end
check("a strange name is nothing", Choose.Material("Neon") == nil and Choose.Material("") == nil)
check("grass under trees is litter", Choose.Step("grass", 0.8, 0) == "step-litter" and Choose.Step("grass", 0, 0) == "step-grass")
check("shallow water takes over", Choose.Step("sand", 0, 0.2) == "step-water")
check("a leg in deep water wades", Choose.Step("sand", 0, 0.6) == "wade")
check("a swimmer has no step", Choose.Step("sand", 0, 1.6) == nil)

local function rule(index: number, material: string, changes: { [string]: number }): Rule
	local made = {
		Index = index,
		Material = material,
		MinimumSlope = 0,
		MaximumSlope = 90,
		MinimumHeight = -10000,
		MaximumHeight = 10000,
		NearWater = 0,
		From = 0,
	} :: Rule
	for key, value in changes do
		made[key] = value
	end
	return made
end
local rules = {
	rule(4, "crag", { MinimumSlope = 42 }),
	rule(0, "meadow", {}),
	rule(2, "beach", { MaximumHeight = 3 }),
	rule(3, "stones", { NearWater = 1.2 }),
	rule(5, "canopy", { From = 800 }),
}
check("a meadow is grass, and not the wood drawn far off", Choose.Layer(rules, 5, 60, 500) == "meadow")
check("low ground is sand", Choose.Layer(rules, 5, 1, 500) == "beach")
check("a bank is stones", Choose.Layer(rules, 5, 60, 0.5) == "stones")
check("a steep face is rock", Choose.Layer(rules, 60, 1, 0.5) == "crag")
check("no layers, no ground", Choose.Layer({}, 5, 1, 1) == nil)

check("a bush answers a runner hard", Choose.Brush("Shrub", 1.5, 8) == "brush-bush-hard")
check("a fern answers a walker softly", Choose.Brush("Fern", 0.6, 2) == "brush-fern-soft")
check("a lawn and a trunk are silent", Choose.Brush("Grass", 0.1, 8) == nil and Choose.Brush("Tree", 18, 8) == nil)
check("who runs takes longer strides", Choose.Stride(8) > Choose.Stride(2) and Choose.Stride(100) <= 1.4)
check("a walk is three quarters of a metre a step", math.abs(Choose.Stride(1.4) - 0.75) < 0.02)
check("the floor of a house says what it is", Choose.Material("Stone") == "rock" and Choose.Material("Gravel") == "gravel")

local ways: { [number]: { any } } = {}
for along = -20, 20 do
	Choose.Cover(ways, along * 1.5, -0.5, 1.7, "woodland Track")
end
Choose.Cover(ways, 100, 100, 7, "yard")
check("a road is under the feet on it", Choose.Covered(ways, -13.2, 0.9) == "woodland Track")
check("and not beside it", Choose.Covered(ways, -13.2, 1.6) == nil and Choose.Covered(ways, 60, 0) == nil)
check("a wide yard reaches into the next square", Choose.Covered(ways, 106, 97) == "yard")
check("a worn road is gravel", Choose.Material("ground/woodland.amat Track") == "gravel")

print(`wild sound tests: {checks} checks, {#failures} failed`)
local marker = Instance.new("Part")
marker.Name = if #failures > 0 then "WildSoundTestsFailed" else "WildSoundTestsPassed"
marker.Anchored = true
marker.Size = Vector3.new(4, 4, 4)
marker.Color = if #failures > 0 then Color3.new(0.8, 0.2, 0.2) else Color3.new(0.2, 0.75, 0.35)
marker.Parent = workspace
-- Raised last, so the marker and the log survive a failing run.
assert(#failures == 0, `{#failures} failed: {table.concat(failures, "; ")}`)
