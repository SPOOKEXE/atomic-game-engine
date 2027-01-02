--!strict
-- Nineteen square kilometres of wooded hills that end in the sea: beech halls behind an oak edge, open meadows, creeks
-- in the valley floors, fair clouds, and a forest floor of litter, ferns and sorrel to walk on. In one valley a brook
-- comes over a curved wall of mossy rock in six falls, into a deep pool among flowers, and runs on down to other water.
--
-- No tree and no hill of it is stored. The land grows from one seed, the wood from another, and both are placed and drawn on the
-- graphics card: every tree on every hill is there, near ones to the last leaf and far ones as a picture of themselves
-- lit by the same sun.
--
-- Keys 1 to 9 and 0 go to a view, F flies over the land and X puts you on foot (W A S D, Shift to run). T turns the hour,
-- G brings fog, H takes the shade of small things away and back (`ContactShadowLength` and `MicroShadows`), and
-- J shortens how far trees cast shade (`ShadowDistance`), and K draws every pixel anew instead of building the picture
-- up over frames. The line at the top says what is on.
--
-- Run it: `client --script WildForest.luau --stats`
-- Attributes: `Seed`, `Radius` (metres), `Wooded` (0 to 1), `PatchSize` (metres from wood to wood), `Air`, and on `DemoCamera` the `View`
-- that comes first.
local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")

local ForestFall = require((script :: any).ForestFall)
local WildScout = require((script :: any).WildScout)
local WildSky = require((script :: any).WildSky)
local Wildwood = require((script :: any).Wildwood)

local HORIZON = 60000
-- What is shown first: the name of a view, or "Flight". The views are in `WildForest.client.luau`.
local VIEW = "Hills"

local function number(name: string, otherwise: number): number
	return tonumber(script:GetAttribute(name)) or otherwise
end

-- Metres from the middle to the shore, more or less.
local RADIUS = math.clamp(number("Radius", 2500), 400, 4000)

local ground = workspace.Terrain
ground.Generator = "Isles"
ground.Seed = number("Seed", 7)
ground.VerticalExtent = 1000
ground.Horizon = HORIZON
ground.RiverCatchment = 0.05
ground.Smooth = true

local isle = Instance.new("TerrainIsland")
isle.Name = "The wild land"
isle.Seed = number("Seed", 7)
isle.Radius = RADIUS
isle.Height = 230
isle.Mountains = 0.05
isle.Ruggedness = 0.22
isle.Lowland = 0.55
isle.Parent = ground
Wildwood.Ground(ground, { Beach = 5, LowestTree = 6 })
ground.Enabled = true
game:GetService("WorldStreamingService").OriginDistance = 1024

local wood = Wildwood.Grow({ Seed = number("Seed", 7) + 3, Wooded = number("Wooded", 0.7), PatchSize = number("PatchSize", 420), Beach = 5 })
Wildwood.Sea()

-- Under trees the evening is over before the sun is down, and behind the falls it lights nothing. So here it stands where
-- it shines across them from the right, as low as on an evening: at noon in the far north.
WildSky.Change("Evening", { Hour = 12.5, Clock = 18.5, Latitude = 76, Sight = 4200, Sun = 2.1, Open = 0.6, Warm = 0.65 })
local air = script:GetAttribute("Air")
WildSky.Air(if type(air) == "string" then air else "Noon")

-- The falls lie where the land has a place for them, and look to the sun of a late morning. That of the early morning
-- comes to them up the valley.
local land = WildScout.Survey({ Radius = RADIUS, Step = 45, Layer = wood })
local site = ForestFall.Find(land, Vector3.new(-0.36, 0.71, 0.6))
if site ~= nil then
	ForestFall.Build(site, land, { wood }, { WildSky.SunIn("Morning"), WildSky.SunIn("Evening") })
else
	warn("wild forest: this land has no place for the falls")
end
local clearSight = WildSky.Now().Sight

-- Small things and far trees cast shade here as far as they can be seen.
local SHADE = { Contact = 0.6, Micro = 1, Reach = 1500 }
Lighting.ContactShadowLength = SHADE.Contact
Lighting.MicroShadows = SHADE.Micro
Lighting.ShadowDistance = SHADE.Reach
-- Leaves are finer than pixels and one level of a tree gives way to the next pixel by pixel: a picture that is built up
-- over some frames shows neither.
local SMOOTH, PLAIN = Enum.RenderingProfile.RasterUpscaled, Enum.RenderingProfile.DefaultPBR
Lighting.RenderingProfile = SMOOTH

-- Only the world's own script may change its light, so the keys of a player come here.
local wishes = Instance.new("RemoteEvent")
wishes.Name = "WildForestWish"
wishes.Parent = ReplicatedStorage
local hour, fog, small, reach = table.find(WildSky.Airs, air :: any) or 2, false, true, true
local function tell()
	wishes:SetAttribute("Says", `T {WildSky.Airs[hour]}   G fog {if fog then "on" else "off"}   H small shade {if small then "on" else "off"}   J tree shade to {Lighting.ShadowDistance} m   K smooth {if Lighting.RenderingProfile == SMOOTH then "on" else "off"}   X on foot`)
end
wishes.OnServerEvent:Connect(function(_player, wish)
	if wish == "Hour" then
		hour = hour % #WildSky.Airs + 1
		WildSky.Air(WildSky.Airs[hour])
		clearSight = WildSky.Now().Sight
	elseif wish == "Fog" then
		fog = not fog
	elseif wish == "Small" then
		small = not small
		Lighting.ContactShadowLength = if small then SHADE.Contact else 0
		Lighting.MicroShadows = if small then SHADE.Micro else 0
	elseif wish == "Reach" then
		reach = not reach
		Lighting.ShadowDistance = if reach then SHADE.Reach else 512
	elseif wish == "Smooth" then
		Lighting.RenderingProfile = if Lighting.RenderingProfile == SMOOTH then PLAIN else SMOOTH
	end
	WildSky.Set({ Sight = if fog then 260 else clearSight })
	tell()
end)
tell()

local shot = ((game:GetService("StarterPlayer") :: any).StarterPlayerScripts :: Instance):FindFirstChild("DemoCamera")
if shot ~= nil then
	for _, name in { "DemoViews", "GroundCover", "WildScout", "WildSky", "WildSound", "WildWalk" } do
		(script :: any)[name]:Clone().Parent = shot
	end
	shot:SetAttribute("Radius", RADIUS)
	shot:SetAttribute("Name", "Wild forest camera")
	shot:SetAttribute("View", script:GetAttribute("View") or VIEW)
	shot:SetAttribute("Labels", script:GetAttribute("Labels"))
	shot:SetAttribute("FieldOfView", 66)
	shot:SetAttribute("NearPlaneZ", 0.1)
	shot:SetAttribute("FarPlaneZ", HORIZON)
end
