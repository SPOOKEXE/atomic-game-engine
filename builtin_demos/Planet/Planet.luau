--!strict
-- Aurelia: a round world of 1,000 km that is flown to from space and walked on, with nothing to load in between.
--
-- The keys are in Planet.client.luau. F flies from space down to the ground, along it and out again.
--
-- Attributes: `Map` (another baked map, or "noise" for a ball without one), `Seed`, `Radius` and `Relief` (metres), `Latitude`,
-- `Longitude` and `Heading` (degrees, where the low part of the flight begins and which way it goes), and `View`,
-- `Second`, `Held` and `Labels`, which the client reads.
local Lighting = game:GetService("Lighting")
local Players = game:GetService("Players")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local WorldStreamingService = game:GetService("WorldStreamingService")

local PlanetFlight = require((script :: any).PlanetFlight)
local PlanetGround = require((script :: any).PlanetGround)

local function number(name: string, default: number): number
	local value = script:GetAttribute(name)
	return if type(value) == "number" then value else default
end

local MAP = "demoassets/Planet/planet/aurelia.planet"
local map = script:GetAttribute("Map")
local radius = number("Radius", 1000000)
local course = {
	Latitude = number("Latitude", 18.36),
	Longitude = number("Longitude", -45.03),
	Heading = number("Heading", 328),
}

-- --- the ball ----------------------------------------------------------------

local ground = workspace.Terrain
ground.Smooth = true

local aurelia = Instance.new("TerrainPlanet")
aurelia.Name = "Aurelia"
aurelia.Map = if map == "noise" then "" elseif type(map) == "string" then map else MAP
aurelia.Seed = number("Seed", 1)
aurelia.Radius = radius
aurelia.Relief = number("Relief", 6000)
aurelia.Position = Vector3.new(0, -radius, 0)
aurelia.Parent = ground

-- Ice, moss, needles, leaves, grass, red earth and sand, each where the climate has it.
PlanetGround.Cover(ground)

-- --- light -------------------------------------------------------------------

-- From behind and to the right of the flight, low enough to shape the land. The clock and the latitude that put the
-- sun there turn it about the world's own axes.
local sun = PlanetFlight.Sun(course, 34, 118)
local side = if sun.Y >= 0 then 1 else -1
local across = math.sqrt(sun.Y ^ 2 + sun.Z ^ 2) * side
Lighting.ClockTime = (12 + math.atan2(sun.X, across) * 12 / math.pi) % 24
Lighting.GeographicLatitude = math.deg(math.atan2(sun.Z * side, sun.Y * side))
Lighting.Brightness = 1.6
Lighting.Ambient = Color3.new(0.004, 0.005, 0.008)
Lighting.OutdoorAmbient = Color3.new(0.2, 0.23, 0.28)
local stars = Instance.new("StarsEffect")
-- Points and no discs.
stars.Density = 0.09
stars.Size = 0.75
stars.Parent = Lighting
-- Fair weather between fronts and storms. Whoever flies sees more sky through it than one who stands below.
local clouds = Instance.new("CloudCompute")
clouds.Cover = 0.36
clouds.WindSpeed = 12
clouds.ShadowStrength = 0.8
clouds.Parent = Lighting

-- --- on foot -----------------------------------------------------------------

-- Nobody has a body until they ask for one with 0. It then stands under their eye.
Players.CharacterAutoLoads = false
local spawn = Instance.new("SpawnLocation")
spawn.Name = "Landing"
spawn.Size = Vector3.new(4, 0.2, 4)
spawn.Transparency = 1
spawn.CanCollide = false
spawn.Anchored = true
spawn.Position = aurelia:PointAt(course.Latitude, course.Longitude, 0)
spawn.Parent = workspace

local walk = Instance.new("RemoteEvent")
walk.Name = "PlanetWalk"
walk.Parent = ReplicatedStorage
walk.OnServerEvent:Connect(function(player: Player, latitude: any, longitude: any)
	if type(latitude) ~= "number" or type(longitude) ~= "number" or math.abs(latitude) > 90 or math.abs(longitude) > 180 then
		return
	end
	local above = aurelia:PointAt(latitude, longitude, 14000)
	local up = workspace:GetUpAt(above)
	local found = ground:FindGround(above, up * -26000)
	if found ~= nil then
		spawn.CFrame = CFrame.lookAt(found + up * 0.5, found + up * 0.5 + aurelia:PointAt(latitude + (if latitude > 0 then -1 else 1), longitude, 0) - aurelia:PointAt(latitude, longitude, 0), up)
		player:LoadCharacter()
	end
end)

local shot = ((game:GetService("StarterPlayer") :: any).StarterPlayerScripts :: Instance):FindFirstChild("DemoCamera")
if shot ~= nil then
	(script :: any).PlanetFlight:Clone().Parent = shot
	shot:SetAttribute("Latitude", course.Latitude)
	shot:SetAttribute("Longitude", course.Longitude)
	shot:SetAttribute("Heading", course.Heading)
	for _, name in { "View", "Second", "Held", "Labels" } do
		shot:SetAttribute(name, script:GetAttribute(name))
	end
end
