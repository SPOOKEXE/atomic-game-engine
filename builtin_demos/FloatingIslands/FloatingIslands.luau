--!strict
-- Islands of rock that hang in the air over a misty valley of firs. Ivy runs over their rims, curtains of stone spikes
-- hang below them, ropes of old roots go from one to the next, and a brook falls off the largest and is mist before it
-- reaches the trees. To the west tall crags of limestone stand over a sea of cloud.
--
-- The rock is carved by `source/make.py`. All that grows on it, the ropes, the mist and the valley are made here.
--
-- Keys 1 to 9 go to a view, F flies between the islands and X puts you on foot (W A S D, Shift to run): the ropes carry
-- you. T changes the air, G lets the sea of cloud rise and fall.
--
-- Run it: `client --script FloatingIslands.luau --stats`
-- Attributes: `Air`, one of `AIRS`, and on `DemoCamera` the `View` that comes first.
local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local VegetationService = game:GetService("VegetationService")

local IslandFalls = require((script :: any).IslandFalls)
local IslandMist = require((script :: any).IslandMist)
local IslandRock = require((script :: any).IslandRock)
local IslandVines = require((script :: any).IslandVines)
local WildSky = require((script :: any).WildSky)
local Wildwood = require((script :: any).Wildwood)

local VIEW = "Islands"

-- --- the valley ----------------------------------------------------------------

local ground = workspace.Terrain
ground.Generator = "Isles"
ground.Seed = 3
ground.VerticalExtent = 1000
ground.Horizon = 12000
ground.Smooth = true
local isle = Instance.new("TerrainIsland")
isle.Name = "The valley"
isle.Seed = 3
-- Its flattest place that has mountains to the north comes to lie under the islands.
isle.Position = Vector3.new(0, 0, -1380)
isle.Radius = 3900
isle.Height = 620
isle.Mountains = 0.75
isle.Ruggedness = 0.6
isle.Lowland = 0.6
isle.Terraces = 0.5
isle.Parent = ground
Wildwood.Ground(ground, { LowestTree = 6 })
-- A valley under mist and firs has no bright lawns.
for _, cover in ground:GetChildren() do
	if cover:IsA("TerrainLayer") then
		local layer, floor = cover :: TerrainLayer, cover.Name == "Wood floor"
		local is = layer.Color
		layer.Color = Color3.new(is.R * (if floor then 0.6 else 0.66), is.G * (if floor then 0.75 else 0.62), is.B * 0.7)
	end
end
ground.Enabled = true
-- The islands stand still while one looks at them, so their world keeps its zero.
game:GetService("WorldStreamingService").OriginDistance = 6000

VegetationService:SetRecipe("Mist Fir", {
	Form = "Tree", Stratum = "Canopy", Crown = "Cone", Leaf = "Needle",
	Size = { Height = 25, Spread = 5.6, SizeVariation = 0.45 },
	Stem = { StemRadius = 0.36, RootFlare = 0.6, BareStem = 0.08, Lean = 3, Crook = 0.12, BarkColor = "#54483c", BarkAccent = "#332b24" },
	Branches = { BranchCount = 74, BranchAngleLow = 104, BranchAngleHigh = 48, BranchDroop = 0.2, LightSeeking = 0.25, TwigCount = 10, TwigLength = 0.4, TwigDroop = 0.25 },
	Leaves = { LeafCount = 9000, LeafLength = 0.62, LeafWidth = 0.34, LeafDroop = 0.2, LeafColor = "#1c3020", LeafAccent = "#35503a", Translucency = 0.3, Evergreen = 1 },
	Niche = { Temperature = { -20, -10, 30, 40 }, Fertility = { 0.3, 0.52, 1, 1 }, Moisture = { 0, 0, 1, 1 }, Slope = { 0, 0, 40, 50 } },
	Placement = { Spacing = 7, Abundance = 1.4, PatchSize = 42, PatchStrength = 1, Shade = 0.8, GroundTint = 0.08 },
	Wind = { Flexibility = 0.22 },
} :: any)
local wood = Wildwood.Grow({ Seed = 5, Wooded = 0.8, PatchSize = 300, Species = { "Mist Fir", "Bracken", "Lush Grass", "Edge Grass", "Leaf Litter" }, Density = 1.4 })
Wildwood.Sea()

-- The floor of the valley under the islands, from which all heights below are counted.
local function floor(x: number, z: number): number
	local found = ground:FindGround(Vector3.new(x, 3000, z), Vector3.new(0, -4000, 0))
	return if found ~= nil then math.max(found.Y, 0) else 0
end
local sum = 0
for x = -200, 200, 100 do
	for z = -400, 100, 100 do
		sum += floor(x, z) / 30
	end
end
-- Low enough that one sees single trees between the spikes.
local LEVEL = math.round(sum) - 24
print(`floating islands: the valley lies {LEVEL + 24} m over the sea`)

-- Plants take a while to grow and the camera's script does not wait for them, so it gets what it needs first.
local shot = ((game:GetService("StarterPlayer") :: any).StarterPlayerScripts :: Instance):FindFirstChild("DemoCamera")
if shot ~= nil then
	for _, name in { "DemoViews", "IslandBirds", "WildSky", "WildSound", "WildWalk" } do
		(script :: any)[name]:Clone().Parent = shot
	end
	shot:SetAttribute("Name", "Floating islands camera")
	shot:SetAttribute("View", script:GetAttribute("View") or VIEW)
	shot:SetAttribute("Labels", script:GetAttribute("Labels"))
	shot:SetAttribute("Level", LEVEL)
	shot:SetAttribute("FieldOfView", 60)
	shot:SetAttribute("NearPlaneZ", 0.1)
	shot:SetAttribute("FarPlaneZ", 12000)
end

-- No tree looks out of the cloud that the crags stand in.
for _, spot in { Vector3.new(-430, LEVEL, -60), Vector3.new(-470, LEVEL, -210), Vector3.new(-380, LEVEL, -230) } do
	VegetationService:Clear(spot, 150, wood)
end

-- --- the islands -----------------------------------------------------------------

local function at(rock: string, x: number, y: number, z: number, turn: number, scale: number, tilt: number?)
	return { Rock = rock, At = Vector3.new(x, LEVEL + y, z), Turn = turn, Scale = scale, Tilt = tilt }
end
local PLACES = {
	-- Round the large one with the brook.
	at("great", 0, 115, 0, 0, 1),
	at("shelf", -72, 155, -19, 20, 1, 7),
	at("shelf", -39, 176, -48, 200, 1, -6),
	at("shelf", -106, 149, -84, 110, 1, 5),
	at("shelf", -78, 119, -64, 250, 0.75),
	at("great", 53, 180, -136, 130, 0.95, 6),
	at("clod", 84, 137, -73, 0, 1.3, -8),
	at("shelf", 94, 129, -27, 60, 1),
	at("great", 141, 182, -131, 200, 1, -5),
	at("shelf", 75, 145, 20, 300, 1),
	at("shelf", 178, 138, -30, 70, 1.1, 6),
	at("clod", -30, 108, 62, 80, 1),
	-- The crags in the west.
	at("crag", -452, 126, -134, 0, 1.18),
	at("spire", -365, 98, -290, 40, 1.2),
	at("crag", -464, 160, -42, 140, 1.3),
	at("crag", -384, 122, -72, 250, 1.1),
	at("spire", -520, 118, -330, 200, 1.4),
	at("crag", -300, 116, -420, 90, 1.2),
	-- What still stands on the ground.
	at("stack", 185, 158, -214, 0, 1),
	at("stack", -150, 112, -520, 120, 0.8),
}
local isles = IslandRock.Build(PLACES)

local walked = {}
local function rope(from: number, to: number, sag: number, thick: number, ivy: number, curtain: number?, walk: boolean?)
	local a, aOut = isles.Rim(from, PLACES[to].At)
	local b, bOut = isles.Rim(to, PLACES[from].At)
	-- Its ends are in the rock.
	local made = { From = a - aOut * 1.4, To = b - bOut * 1.4, Sag = sag, Thick = thick, Ivy = ivy, Curtain = curtain, Walk = walk }
	if walk then
		table.insert(walked, { Rope = made, From = from, To = to })
	end
	return made
end
isles.Dress(IslandVines.Hang(isles.Folder, {
	rope(1, 10, 0.05, 0.8, 0.1, 1.5, true),
	rope(2, 3, 0.16, 0.4, 0.2),
	rope(1, 5, 0.14, 0.6, 0.4, 3, true),
	rope(8, 11, 0.12, 0.5, 0.2, 2, true),
	rope(7, 8, 0.14, 0.45, 0.4, 2, true),
	rope(6, 9, 0.12, 0.6, 0.3),
	rope(1, 12, 0.1, 0.45, 0.5, 3, true),
	rope(13, 15, 0.12, 0.35, 0.9, 9),
	rope(13, 16, 0.1, 0.35, 0.9, 11),
	rope(14, 16, 0.1, 0.3, 0.8, 11),
	rope(13, 14, 0.1, 0.3, 0.8, 9),
}))
for _, way in walked do
	for index, island in { way.From, way.To } do
		local rock = isles.Parts[island]
		IslandRock.WhenRead(rock, function()
			IslandVines.Land(isles.Folder, way.Rope, index == 2, rock)
		end)
	end
end
IslandRock.Grow(isles)
IslandFalls.Pour(isles.Folder, isles.Frames[1])
for _, high in { 9, 4 } do
	local rim, out = isles.Rim(high, PLACES[high].At + Vector3.new(-60, 0, 90))
	IslandFalls.Veil(isles.Folder, rim, out, 46, 0.5)
end

-- --- the air ---------------------------------------------------------------------

local AIRS: { { Name: string, Sky: { [string]: number }, Mist: { [string]: number } } } = {
	{ Name = "White", Sky = { Hour = 14.3, Latitude = -26, Cover = 0, Sight = 5000 }, Mist = { Cover = 0.42, Wisps = 0.42, Bright = 1, Streaks = 1 } },
	{ Name = "Grey", Sky = { Hour = 11, Latitude = -40, Cover = 0, Sight = 2600 }, Mist = { Cover = 0.6, Wisps = 0.3, Bright = 0.8, Streaks = 1 } },
	{ Name = "Clear", Sky = { Hour = 14.3, Latitude = -26, Cover = 0.35, Sight = 9000 }, Mist = { Cover = 0.2, Wisps = 0.12, Bright = 1, Streaks = 0 } },
	{ Name = "Gold", Sky = { Hour = 17.3, Latitude = -30, Cover = 0, Sight = 4200 }, Mist = { Cover = 0.55, Wisps = 0.4, Bright = 1, Streaks = 0.85 } },
}
local FILL = 2.4
local current = 1
local risen = false
local wishes = Instance.new("RemoteEvent")
wishes.Name = "FloatingIslandsWish"
wishes.Parent = ReplicatedStorage
local function breathe()
	local air = AIRS[current]
	WildSky.Set({ Sun = 1, Open = 0, Warm = 0 })
	WildSky.Set(air.Sky)
	IslandMist.Set({ Top = LEVEL + (if risen then 100 else 64) })
	-- Water has the colour of the haze and less of it.
	local haze = IslandMist.Set(air.Mist)
	local grey = (haze.R + haze.G + haze.B) / 3
	local white = haze:Lerp(Color3.new(grey, grey, grey), 0.6)
	local bright = 1.25 * air.Mist.Bright
	IslandFalls.Light(Color3.new(white.R * bright, white.G * bright, white.B * bright), Color3.new(white.R * 0.56, white.G * 0.58, white.B * 0.6))
	-- Mist all round sends light to the shaded side of a rock too.
	local out, under = Lighting.OutdoorAmbient, Lighting.Ambient
	Lighting.OutdoorAmbient = Color3.new(out.R * FILL, out.G * FILL, out.B * FILL)
	Lighting.Ambient = Color3.new(under.R * FILL, under.G * FILL, under.B * FILL)
	wishes:SetAttribute("Says", `T air: {air.Name}   G cloud {if risen then "high" else "low"}   X on foot`)
end
for index, air in AIRS do
	if air.Name == script:GetAttribute("Air") then
		current = index
	end
end
breathe()
wishes.OnServerEvent:Connect(function(_player, wish)
	if wish == "Air" then
		current = current % #AIRS + 1
	elseif wish == "Cloud" then
		risen = not risen
	end
	breathe()
end)

Lighting.ContactShadowLength = 0.6
Lighting.MicroShadows = 1
Lighting.ShadowDistance = 600
Lighting.RenderingProfile = Enum.RenderingProfile.RasterUpscaled
