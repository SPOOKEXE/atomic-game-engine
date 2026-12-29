--!strict
-- The weather suite: a small town in farm country, and every kind of weather over it. The buttons at the
-- right pick a weather, and the air goes over to it as real weather does: cloud comes up, rain follows,
-- the road gets wet and dries again. You walk about in it, and a gale blows you along.
--
-- - Sky: clear, fair cumulus, broken cloud, overcast, fog
-- - Rain: drizzle, rain, downpour
-- - Wind only: breeze, gale, dust storm
-- - Winter: snow, blizzard
-- - Storms: thunderstorm, dry lightning, hail, shelf cloud, squall line, supercell, hurricane
-- - Stories: storms that build up, break and pass, with a tornado in one of them
--
-- The sliders change what is there now. "Reset scene" puts back the town, the trees and the ground.
-- The `Tornado` demo is the same town with tornadoes to steer.
--
-- A run without a mouse takes attributes, a name with "_" for each space:
--
--     client --script Weather.luau --flag demo.attributes=Look=Squall_line,Hour=17
local Air = require((script :: any).StormKit.Air)
local Stage = require((script :: any).StormKit.Stage)
local Twister = require((script :: any).StormKit.Twister)

-- Seconds one weather takes to turn into another that a button asked for.
local TURN = 9

-- One stage of a story: a weather, the seconds it takes to come, and how long it stays after that.
type Chapter = { Look: string, In: number, For: number, Tornado: string?, Lift: boolean?, Heading: number? }

local STORIES: { [string]: { Chapter } } = {
	["Passing storm"] = {
		{ Look = "Broken cloud", In = 6, For = 8 },
		{ Look = "Shelf cloud", In = 14, For = 12 },
		{ Look = "Squall line", In = 6, For = 28 },
		{ Look = "Thunderstorm", In = 14, For = 30 },
		{ Look = "Rain", In = 16, For = 20 },
		{ Look = "Fair cumulus", In = 24, For = 0 },
	},
	["Tornado outbreak"] = {
		{ Look = "Shelf cloud", In = 12, For = 8 },
		{ Look = "Hail storm", In = 8, For = 18 },
		{ Look = "Supercell", In = 10, For = 55, Tornado = "EF3" },
		{ Look = "Thunderstorm", In = 12, For = 22, Lift = true },
		{ Look = "Broken cloud", In = 26, For = 0 },
	},
	["Hurricane landfall"] = {
		{ Look = "Gale", In = 12, For = 14, Heading = 20 },
		{ Look = "Hurricane", In = 16, For = 40 },
		-- The eye: calm and blue, with the worst still to come from the other side.
		{ Look = "Clear", In = 14, For = 16, Heading = 200 },
		{ Look = "Hurricane", In = 10, For = 40 },
		{ Look = "Rain", In = 20, For = 20 },
		{ Look = "Broken cloud", In = 22, For = 0 },
	},
	["Cold front"] = {
		{ Look = "Breeze", In = 8, For = 10 },
		{ Look = "Downpour", In = 12, For = 20 },
		{ Look = "Snow", In = 18, For = 45 },
		{ Look = "Blizzard", In = 14, For = 40 },
		{ Look = "Clear", In = 24, For = 0 },
	},
}

local story: { Chapter }? = nil
local chapter, left = 0, 0

local function show(name: string, seconds: number)
	Air.Turn(Air.Looks[name], seconds)
	Stage.Tell("Look", name)
end

-- Begins the next chapter of the story, or ends it.
local function turnPage()
	local told = story :: { Chapter }
	chapter += 1
	local page = told[chapter]
	if page == nil then
		story = nil
		Stage.Tell("Story", "")
		return
	end
	left = page.In + page.For
	show(page.Look, page.In)
	if page.Heading ~= nil then
		Air.SetHeading(page.Heading)
		Stage.Tell("Heading", page.Heading)
	end
	if page.Tornado ~= nil then
		local size = assert(Twister.SizeNamed(page.Tornado))
		Stage.Drop(size, Twister.Shapes[1], Vector3.new(-430, 0, -110), Vector3.new(1, 0, 0.22))
	elseif page.Lift then
		Stage.Lift()
	end
end

local function start(name: string)
	story, chapter = STORIES[name], 0
	Stage.Tell("Story", name)
	turnPage()
end

local function named(key: string): string?
	local value = script:GetAttribute(key)
	return if type(value) == "string" then (string.gsub(value, "_", " ")) else nil
end

local first = named("Look") or "Fair cumulus"
if Air.Looks[first] == nil then
	warn(`there is no weather '{first}'`)
	first = "Fair cumulus"
end
local hour = script:GetAttribute("Hour")

local companion = Stage.Share({ (script :: any).DemoPanel, (script :: any).DemoBoard }, CFrame.lookAt(Vector3.new(62, 9, 5), Vector3.new(-100, 32, -14)))
companion:SetAttribute("Still", script:GetAttribute("Still"))
companion:SetAttribute("Panel", script:GetAttribute("Panel"))

Stage.On("Look", function(name)
	if type(name) == "string" and Air.Looks[name] ~= nil then
		story = nil
		Stage.Tell("Story", "")
		Stage.Lift()
		show(name, TURN)
	end
end)
Stage.On("Story", function(name)
	if type(name) == "string" and STORIES[name] ~= nil then
		Stage.Lift()
		start(name)
	end
end)

Stage.Start(Air.Looks[first], if type(hour) == "number" then hour else 15.5, CFrame.lookAt(Vector3.new(44, 0.4, 0), Vector3.new(-100, 0.4, 0)), function(delta: number)
	if story ~= nil then
		left -= delta
		if left <= 0 then
			turnPage()
		end
	end
end)
Stage.Tell("Look", first)
Stage.Tell("Story", "")
local asked = named("Story")
if asked ~= nil and STORIES[asked] ~= nil then
	start(asked)
end
