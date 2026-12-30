--!strict
-- Islands to survive on, a new one for every number: land, creeks and beaches, woods and meadows, a harbour town, hamlets
-- and lone places joined by roads, all grown from one seed and all to be changed while you stand on them.
--
-- You come ashore on foot. W A S D walks, Shift runs, C crouches, Space jumps, E takes what you look at, the left button
-- swings an axe once you have found one, B builds a fire, L lights the
-- lantern, 1 eats and 2 drinks. Bushes bend where you go through and
-- stay bent for a while. Escape lets the mouse go, for the panel at the side; H hides that.
--
-- Nothing of an island is stored. `IslePlan` reads the land and says where people would have lived on it, `IsleTown` puts
-- that on the ground, `IsleKit` builds the houses from some two hundred pieces, `Wildwood` grows what is green, and
-- `IsleLife` has the rules of staying alive.
--
-- Run it: `client --script SurvivalIsles.luau --stats`
-- Attributes: any of `SET` below, and on `DemoCamera` the `Place` to look from: a name in the panel, or "On foot".
local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local VegetationService = game:GetService("VegetationService")

local IsleKit = require((script :: any).IsleKit)
local IsleLife = require((script :: any).IsleLife)
local IslePlan = require((script :: any).IslePlan)
local IsleTown = require((script :: any).IsleTown)
local WildScout = require((script :: any).WildScout)
local WildSky = require((script :: any).WildSky)
local Wildwood = require((script :: any).Wildwood)

local HORIZON = 60000
-- Metres over the sea to the top of the beaches.
local BEACH = 2.6

type Settings = { [string]: any }

-- What the panel sets. The first group makes another island, the second only changes the one there is.
local LAND: Settings = {
	Seed = 7,
	-- Metres.
	Radius = 1200,
	Height = 150,
	-- Shares from 0 to 1.
	Mountains = 0.25,
	Ruggedness = 0.3,
	Coast = 0.55,
	Cliffs = 0.25,
	Lowland = 0.5,
	Woods = 0.66,
	Towns = 3,
	TownSize = 0.5,
}
local AIR: Settings = {
	Hour = 9,
	-- Hours that pass in a minute.
	Pace = 0,
	Clouds = 0.45,
	Mist = 0.1,
	Wind = 0.3,
	-- 0 spring, 0.25 summer, 0.6 the height of autumn.
	Season = 0.25,
}
local BASE: Settings = table.clone(LAND)

-- Islands with a character of their own. What one leaves out is as in `LAND`.
local KINDS: { [string]: Settings } = {
	["Green isle"] = {},
	["High isle"] = { Radius = 1700, Height = 420, Mountains = 0.75, Ruggedness = 0.5, Lowland = 0.3, Cliffs = 0.4 },
	["Skerries"] = { Radius = 900, Height = 60, Mountains = 0, Coast = 1, Lowland = 0.6, Woods = 0.45, Towns = 2, Cliffs = 0.1 },
	["Sheep moor"] = { Height = 190, Woods = 0.2, Ruggedness = 0.2, Lowland = 0.6, Towns = 4 },
	["Deep wood"] = { Woods = 0.95, Towns = 1, TownSize = 0.2 },
	["Fishing towns"] = { Radius = 1500, Height = 110, Lowland = 0.7, Towns = 6, TownSize = 0.9, Woods = 0.55 },
}

local state = Instance.new("Folder")
state.Name = "Isle"
local asked = tostring(script:GetAttribute("Kind"))
local kind: string = if KINDS[asked] ~= nil then asked else "Green isle"
for _, group in { LAND, AIR } do
	for name, value in group do
		state:SetAttribute(name, script:GetAttribute(name) or KINDS[kind][name] or value)
	end
end
state:SetAttribute("Kind", kind)
state:SetAttribute("Built", 0)
state.Parent = ReplicatedStorage
local control = Instance.new("RemoteEvent")
control.Name = "IsleControl"
control.Parent = ReplicatedStorage

local function set(name: string): number
	return state:GetAttribute(name) :: number
end

-- --- the island --------------------------------------------------------------

local ground = workspace.Terrain
ground.Generator = "Isles"
ground.VerticalExtent = 1200
ground.Horizon = HORIZON
ground.RiverCatchment = 0.05
ground.Smooth = true
game:GetService("WorldStreamingService").OriginDistance = 1024

local isle = Instance.new("TerrainIsland")
isle.Name = "Isle"
isle.Beach = 28
Wildwood.Ground(ground, { Beach = BEACH, LowestTree = 6 })
-- What roads are covered with. No slope or height brings it about by itself.
local track = Instance.new("TerrainLayer")
track.Name = "Track"
track.Index = #ground:GetChildren()
track.MaterialId = "demoassets/shared/image/ground/track.amat"
track.TileSize = 3
track.Color = Color3.new(0.46, 0.51, 0.5)
track.MinimumHeight = 100000
track.Parent = ground

local function shape()
	ground.Seed = set("Seed")
	isle.Seed = set("Seed")
	isle.Radius = set("Radius")
	isle.Height = set("Height")
	isle.Mountains = set("Mountains")
	isle.Ruggedness = set("Ruggedness")
	isle.Coast = set("Coast")
	isle.Cliffs = set("Cliffs")
	isle.Lowland = set("Lowland")
end
shape()
isle.Parent = ground
ground.Enabled = true

local wood = Wildwood.Grow({ Seed = set("Seed") + 3, Wooded = set("Woods"), PatchSize = 420, Beach = BEACH })
-- Reeds in the creeks and tufts on the dunes are layers of their own, which go along with the wood.
local others = { workspace:WaitForChild("Wildwood reeds", 10), workspace:WaitForChild("Wildwood dunes", 10) } :: { VegetationLayer }
local sea = Wildwood.Sea()
local town = IsleTown.New(ground, IsleKit)

-- Metres of open ground round what has to see far or be seen from afar.
local OPEN = { Lookout = 24, Lighthouse = 34 } :: { [string]: number }
-- Trees that were felled there long ago. Grass and flowers stay.
local function fell(x: number, z: number, radius: number)
	local floor = ground:FindGround(WildScout.Zero() + Vector3.new(x, 900, z), Vector3.new(0, -1200, 0))
	if floor == nil then
		return
	end
	for _, plant in VegetationService:GetPlantsNear(floor, radius, wood, { Ground = false }) do
		if plant.Height > 2.5 then
			VegetationService:Clear(plant.Position, 0.05, wood)
		end
	end
end

-- Which island is being made: a newer wish stops an older one.
local making = 0
local function make()
	making += 1
	local mine = making
	state:SetAttribute("Making", true)
	town.Clear()
	VegetationService:Restore(wood)
	shape()
	wood.Seed = set("Seed") + 3
	wood.Fertility = 0.5 + (set("Woods") - 0.5) * 0.5
	for _, layer in others do
		layer.Seed, layer.Fertility = wood.Seed, wood.Fertility
	end
	-- The ground works its rivers out in the step after.
	task.wait(0.1)
	if mine ~= making then
		return
	end
	local land = WildScout.Survey({ Radius = set("Radius") * 1.25, Step = math.max(set("Radius") / 38, 24), Layer = wood })
	local plan = IslePlan.Make(land, { Seed = set("Seed"), Towns = set("Towns"), Size = set("TownSize") }, IsleKit.Buildings)
	town.Near(WildScout.Zero() + Vector3.new(plan.Spawn.X, 0, plan.Spawn.Y))
	town.Raise(plan, land, track.Index)
	for _, site in plan.Sites do
		if OPEN[site.Kind] ~= nil then
			fell(site.X, site.Z, OPEN[site.Kind])
		end
	end
	-- Boats and houses see each other.
	state:SetAttribute("PierFoot", nil)
	for _, building in plan.Buildings do
		if building.Name == "Pier" then
			for _, site in plan.Sites do
				if site.Name == building.Site then
					local off = Vector2.new(building.X - site.X, building.Z - site.Z)
					for out = 25, off.Magnitude, 40 do
						fell(site.X + off.Unit.X * out, site.Z + off.Unit.Y * out, 40)
					end
				end
			end
			local angle = math.rad(building.Turn)
			local out = Vector3.new(-math.sin(angle), 0, -math.cos(angle))
			local middle = Vector3.new(building.X, 0, building.Z)
			state:SetAttribute("PierHead", middle + out * ((building.Length or 24) - building.Size.Y / 2))
			state:SetAttribute("PierFoot", middle - out * building.Size.Y / 2)
		end
	end

	-- What the players' machines want to know of the plan.
	local sites = {}
	for _, site in plan.Sites do
		-- Two places on its street to look along, or the ground before its door.
		local way = site.Street or site.Ends
		local first, last = way[math.ceil(#way * 0.3)], way[math.ceil(#way * 0.85)]
		table.insert(sites, string.format("%s|%s|%.1f|%.1f|%.1f|%.1f|%.1f|%.1f", site.Name, site.Kind, site.X, site.Z, first.X, first.Y, last.X, last.Y))
	end
	state:SetAttribute("Sites", table.concat(sites, ";"))
	state:SetAttribute("Spawn", Vector3.new(plan.Spawn.X, 0, plan.Spawn.Y))
	state:SetAttribute("Facing", plan.Facing)
	state:SetAttribute("Houses", #plan.Buildings)
	state:SetAttribute("Making", false)
	state:SetAttribute("Made", (state:GetAttribute("Made") :: number? or 0) + 1)
	print(string.format("isle %d: %d places, %d buildings, %d roads", set("Seed"), #plan.Sites, #plan.Buildings, #plan.Roads))
end

-- --- the air -----------------------------------------------------------------

local function blow()
	local wind = set("Wind")
	wood.Wind = 0.4 + 2.2 * wind
	sea.WindSpeed = 3.5 + 11.5 * wind
	-- A gale that has blown long over open water brings longer and higher waves than a breeze.
	sea.Fetch = 40 + 60 * wind * wind
	sea.WaveLength = 36 + 54 * wind
	wood.Season = set("Season")
	for _, layer in others do
		layer.Wind, layer.Season = wood.Wind, wood.Season
	end
end
local function air()
	WildSky.Set({ Hour = set("Hour"), Cover = set("Clouds"), Sight = 16000 * (1 - set("Mist")) ^ 3 + 160, Seed = set("Seed") })
end
Lighting.ContactShadowLength = 0.6
Lighting.MicroShadows = 1
Lighting.ShadowDistance = 1200
-- Leaves are finer than pixels, so the picture is built up over some frames.
Lighting.RenderingProfile = Enum.RenderingProfile.RasterUpscaled
blow()
air()

-- --- wishes of the panel -----------------------------------------------------

local wanted = 0
local function again()
	-- A slider sends many values, and only the last is worth an island.
	wanted += 1
	local mine = wanted
	task.delay(0.35, function()
		if mine == wanted then
			make()
		end
	end)
end

local LIMITS: { [string]: { number } } = {
	Seed = { 1, 999999 }, Radius = { 400, 2500 }, Height = { 30, 600 }, Towns = { 0, 8 }, Hour = { 0, 24 }, Pace = { 0, 12 }, Clouds = { 0, 1 }, Season = { 0, 0.6 },
}
local dice = Random.new()
control.OnServerEvent:Connect(function(player: Player, key: any, value: any)
	if type(key) ~= "string" then
		return
	end
	if key == "Kind" and KINDS[value] ~= nil then
		state:SetAttribute("Kind", value)
		for name, usual in BASE do
			if name ~= "Seed" then
				state:SetAttribute(name, KINDS[value][name] or usual)
			end
		end
		again()
	elseif key == "Dice" or key == "Reset" then
		state:SetAttribute("Seed", dice:NextInteger(1, 9999))
		again()
	elseif key == "Place" and type(value) == "string" then
		-- Back to whoever asked: only their eyes move.
		control:FireClient(player, "Place", value)
	elseif (LAND[key] ~= nil or AIR[key] ~= nil) and type(value) == "number" and value == value then
		local limits = LIMITS[key] or { 0, 1 }
		state:SetAttribute(key, math.clamp(if key == "Seed" or key == "Towns" then math.round(value) else value, limits[1], limits[2]))
		if LAND[key] ~= nil then
			again()
		else
			blow()
			air()
		end
	elseif key == "Here" and typeof(value) == "Vector3" and value == value then
		town.Near(value)
		IsleLife.Here(player, value)
	else
		IsleLife.Wish(player, key, value)
	end
end)

IsleLife.Start({ Layer = wood, Houses = town.Houses })

local told = 0
RunService.Heartbeat:Connect(function(passed: number)
	local pace = set("Pace")
	if pace > 0 then
		state:SetAttribute("Hour", (set("Hour") + passed * pace / 60) % 24)
		air()
	end
	told += passed
	if told > 0.25 then
		told = 0
		local built, all = town.Count()
		state:SetAttribute("Built", built)
		state:SetAttribute("Houses", all)
	end
end)

local shot = ((game:GetService("StarterPlayer") :: any).StarterPlayerScripts :: Instance):FindFirstChild("DemoCamera")
if shot ~= nil then
	for _, name in { "DemoBoard", "DemoPanel", "GroundCover", "IsleBoats", "IsleHands", "IsleHud", "IsleKit", "IsleLamps", "WildScout", "WildSky", "WildSound", "WildWalk" } do
		(script :: any)[name]:Clone().Parent = shot
	end
	for _, name in { "Place", "Panel" } do
		shot:SetAttribute(name, script:GetAttribute(name))
	end
	shot:SetAttribute("FarPlaneZ", HORIZON)
end
make()
