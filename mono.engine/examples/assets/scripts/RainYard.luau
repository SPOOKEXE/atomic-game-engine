--!strict
-- A plain rain test bench: stations on one floor, each showing one thing water
-- on surfaces must do, and printing what it measures every two seconds.
--
--   yard      a roof over half a floor; a leather ball and a skin-coloured
--             capsule in the open, a second ball under the roof, a cotton
--             sheet on a slope, and a puddle hollow in the floor's height map
--             beside a few shallow holes. Rain falls at 10 mm/h for 30 s,
--             then 5 mm/h for 10 s (to compare drop counts), then stops and
--             everything dries
--   sprinkler a jet sweeping back and forth over a sheer cotton sheet and a
--             patent leather shoe-like shape (`Splash`); only what it crosses
--             wets, and the soaked sheet goes darker and sheerer
--   wipe      a wet ball with a cloth pad wiping a band across its top
--             (`Wipe`); the band dries and the pad soaks
--   mirror    a wet, glossy floor with coloured blocks and a lamp on it, for
--             screen-space reflections (`Lighting.ScreenSpaceReflections`)
--   storm     150 mm/h over sixty wet, dropped balls and a flooding floor: the
--             cost case
--
-- Run with `client --script examples/scripts/RainYard.luau`. `VIEW` picks the
-- camera and the station that runs: "overview" or a station's name.
--
-- This script builds the stations and moves them. The water is the client's:
-- `SurfaceWetness` state lives with the renderer, so the companion
-- `client/DemoCameras/RainYard.client.luau` makes the splashes and wipes and
-- prints the measures, from the attributes this script publishes on it.

local VIEW = "yard"

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

Lighting.ClockTime = 15.5
Lighting.Brightness = 1.6
Lighting.Ambient = Color3.fromRGB(40, 44, 52)
Lighting.OutdoorAmbient = Color3.fromRGB(105, 112, 124)
-- Wet surfaces need something to mirror; the mirror station shows it plainest.
Lighting.ScreenSpaceReflections = Enum.ScreenSpaceReflectionsQuality.Full

local CONCRETE = Color3.fromRGB(96, 94, 90)
local IRON = Color3.fromRGB(46, 48, 54)
local LEATHER = Color3.fromRGB(92, 52, 30)
local SKIN = Color3.fromRGB(214, 160, 128)
local COTTON = Color3.fromRGB(200, 196, 184)
local PATENT = Color3.fromRGB(24, 18, 16)

local YARD = Vector3.new(0, 0, 0)
local SPRINKLER = Vector3.new(40, 0, 0)
local WIPE = Vector3.new(70, 0, 0)
local MIRROR = Vector3.new(100, 0, 0)
local STORM = Vector3.new(0, 0, 60)

-- Close-up views run their station: "ball" and "puddle" the yard, "shoe"
-- the sprinkler.
local CLOSE_UPS: { [string]: string } = { ball = "yard", puddle = "yard", shoe = "sprinkler" }
local STATION = CLOSE_UPS[VIEW :: string] or VIEW
local function Shown(station: string): boolean
	return STATION == station or STATION == "overview"
end

-- Rain only where the station shown needs it; the others wet by hand.
local RAINING = Shown("yard") or STATION == "storm"
local RATE = if STATION == "storm" then 150 else 10

-- The yard's schedule: 10 mm/h for 30 s, 5 mm/h for 10 s, then dry.
local function RainAt(seconds: number): number
	if not RAINING then return 0 end
	if STATION == "storm" then return RATE end
	if seconds < 30 then return RATE end
	if seconds < 40 then return RATE / 2 end
	return 0
end

local function Mesh(name: string, mesh: string, position: Vector3, size: Vector3, color: Color3): MeshPart
	local part = Instance.new("MeshPart")
	part.Name = name
	part.MeshId = mesh
	part.Anchored = true
	part.Size = size
	part.Position = position
	part.Color = color
	part.Parent = workspace
	return part
end

local function Block(name: string, position: Vector3, size: Vector3, color: Color3): MeshPart
	return Mesh(name, "engine.Cube", position, size, color)
end

-- One face with its own UVs: a floor, a sheet. A box shares one UV square
-- across its six faces, so its wetness is the wettest face's.
local function Sheet(name: string, position: Vector3, size: Vector2, color: Color3): MeshPart
	return Mesh(name, "engine.Plane", position, Vector3.new(size.X, 1, size.Y), color)
end

local function Ball(name: string, position: Vector3, size: number, color: Color3): MeshPart
	local ball = Mesh(name, "engine.Sphere", position, Vector3.new(size, size, size), color)
	ball.CollisionShape = Enum.ShapeKind.Sphere
	return ball
end

-- Parts whose `Wet` layer holds standing water. The layer's parameter can be
-- set once the stack is composed, a frame after the layers arrive.
local puddleParts: { MeshPart } = {}

-- A `SurfaceWetness` and the stock layers over it.
type Wet = {
	Resolution: number?,
	Porosity: number?,
	Absorb: number?,
	Bead: number?,
	DryTime: number?,
	SoakTime: number?,
	Drops: boolean?,
	Puddles: boolean?,
}
local function Wetten(part: MeshPart, settings: Wet): SurfaceWetness
	local wetness = Instance.new("SurfaceWetness")
	wetness.Name = "Wetness"
	wetness.Resolution = settings.Resolution or 256
	wetness.Porosity = settings.Porosity or -1
	wetness.Absorb = settings.Absorb or 0
	wetness.Bead = settings.Bead or 0.5
	wetness.DryTime = settings.DryTime or 120
	wetness.SoakTime = settings.SoakTime or 600
	wetness.Parent = part
	local wet = Instance.new("MaterialLayer")
	wet.Name = "Wet"
	wet.Shader = "Wet"
	wet.Order = 1
	wet.Parent = part
	if settings.Puddles then table.insert(puddleParts, part) end
	if settings.Drops ~= false then
		local drops = Instance.new("MaterialLayer")
		drops.Name = "RainDrops"
		drops.Shader = "RainDrops"
		drops.Order = 2
		drops.Parent = part
	end
	return wetness
end

-- A sky and air to reflect, so wet surfaces have something to mirror.
local sky = Instance.new("SkyboxCompute")
sky.Name = "Rain Sky"
sky.Seed = 21
sky.Parent = Lighting
local atmosphere = Instance.new("AtmosphereProcedural")
atmosphere.Name = "Rain Air"
atmosphere.Shader = Enum.AtmosphereProceduralShader.Earth
atmosphere.Color = Color3.fromRGB(128, 146, 170)
atmosphere.Decay = Color3.fromRGB(70, 82, 104)
atmosphere.Samples = 16
atmosphere.Parent = Lighting

-- Weather: warm air, so all of it falls as rain, with a light wind.
local weather = Instance.new("WeatherCompute")
weather.Name = "Rain"
weather.Seed = 7
weather.LayerName = "rain-yard"
weather.Mode = Enum.WeatherMode.Procedural
weather.CellSizeMetres = 64
weather.BaseHeightMetres = 900
weather.ThicknessMetres = 600
weather.ExtentMetres = Vector3.new(2048, 1024, 2048)
weather.Domain = Enum.WeatherDomain.Horizon
weather.HorizonDistanceMetres = 16384
weather.FeatureCells = 16
weather.TickRate = 20
weather.MaximumResidentBricks = 256
weather.MaximumLod = 3
weather.BaseTemperatureCelsius = 18
weather.TemperatureVariationCelsius = 0
weather.IceFraction = 0
weather.HailIntensity = 0
weather.StormIntensity = 0
weather.LightningRate = 0
weather.Coverage = 0.85
weather.WindMetresPerSecond = Vector3.new(1.5, 0, 0.8)
weather.PrecipitationRate = RainAt(0)
weather.Parent = Lighting

local clouds = Instance.new("CloudCompute")
clouds.Name = "Rain Clouds"
clouds.Source = weather
clouds.Color = Color3.fromRGB(96, 104, 118)
clouds.Parent = Lighting

Block("Ground", Vector3.new(50, -1.5, 20), Vector3.new(200, 1, 140), Color3.fromRGB(58, 60, 64))

-- Yard ------------------------------------------------------------------------

-- The floor's height map: a deep, wide hollow in the open (dark is low) and
-- four small, shallower holes, on a plain level.
local HOLLOW = Vector2.new(0.74, 0.35)
local HOLES = { Vector2.new(0.62, 0.72), Vector2.new(0.86, 0.7), Vector2.new(0.9, 0.18), Vector2.new(0.58, 0.14) }
local HEIGHT_SIDE = 256
local function HeightAt(uv: Vector2): number
	local height = 0.8
	local hollow = (uv - HOLLOW).Magnitude / 0.12
	if hollow < 1 then height = math.min(height, 0.1 + 0.7 * hollow * hollow) end
	for _, hole in HOLES do
		local inside = (uv - hole).Magnitude / 0.035
		if inside < 1 then height = math.min(height, 0.45 + 0.35 * inside * inside) end
	end
	return height
end

if Shown("yard") then
	local heights = Instance.new("EditableImage")
	heights.Name = "YardHeights"
	assert(heights:Resize(HEIGHT_SIDE, HEIGHT_SIDE), "the height map resize was refused")
	for y = 0, HEIGHT_SIDE - 1, 2 do
		for x = 0, HEIGHT_SIDE - 1, 2 do
			local value = HeightAt(Vector2.new((x + 1) / HEIGHT_SIDE, (y + 1) / HEIGHT_SIDE))
			heights:DrawRectangle(Vector2.new(x, y), Vector2.new(2, 2), Color3.new(value, value, value))
		end
	end
	-- Content a script makes reaches a client only from a place that is sent to it.
	heights.Parent = game:GetService("ReplicatedStorage")

	Block("YardBase", YARD + Vector3.new(0, -0.51, 0), Vector3.new(24, 1, 16), CONCRETE)
	local floor = Sheet("YardFloor", YARD, Vector2.new(24, 16), CONCRETE)
	local relief = Instance.new("Material")
	relief.HeightMap = heights.ContentId
	relief.Parent = floor
	Wetten(floor, { Resolution = 512, Porosity = 0.5, Absorb = 0.1, DryTime = 40, SoakTime = 150, Drops = false, Puddles = true })

	-- The roof over the floor's west half, on four posts.
	Block("Roof", YARD + Vector3.new(-6, 4.2, 0), Vector3.new(12.4, 0.3, 16.4), IRON)
	for _, corner in { Vector3.new(-11.8, 0, -7.8), Vector3.new(-11.8, 0, 7.8), Vector3.new(-0.2, 0, -7.8), Vector3.new(-0.2, 0, 7.8) } do
		Block("Post", YARD + corner + Vector3.new(0, 2.05, 0), Vector3.new(0.25, 4.1, 0.25), IRON)
	end

	Wetten(Ball("LeatherBall", YARD + Vector3.new(4, 0.6, -3), 1.2, LEATHER), { Porosity = 0.35, Bead = 0.8, DryTime = 120 })
	Wetten(Ball("ShelteredBall", YARD + Vector3.new(-4, 0.6, -3), 1.2, LEATHER), { Porosity = 0.35, Bead = 0.8 })

	local sheet = Sheet("CottonSheet", YARD, Vector2.new(2.4, 2.4), COTTON)
	sheet.CFrame = CFrame.new(YARD + Vector3.new(7.5, 0.9, 3)) * CFrame.Angles(0, 0, math.rad(28))
	Wetten(sheet, { Porosity = 1, Absorb = 0.4, Bead = 0.1, SoakTime = 400 })

	local capsule = Mesh("SkinCapsule", "engine.Cylinder", YARD + Vector3.new(2, 0.9, 3.5), Vector3.new(0.7, 1.4, 0.7), SKIN)
	Wetten(capsule, { Porosity = 0.15, Bead = 0.25, DryTime = 90 })
	Wetten(Ball("CapsuleTop", YARD + Vector3.new(2, 1.6, 3.5), 0.7, SKIN), { Porosity = 0.15, Bead = 0.25, DryTime = 90 })
end

-- Sprinkler -------------------------------------------------------------------
local jet: MeshPart? = nil
if Shown("sprinkler") then
	Block("SprinklerTable", SPRINKLER + Vector3.new(0, 0.45, 0), Vector3.new(6, 0.9, 3.4), IRON)
	local sheet = Sheet("SprinklerSheet", SPRINKLER + Vector3.new(-1.4, 0.91, 0), Vector2.new(2.6, 2.6), COTTON)
	sheet.Transparency = 0.35
	Wetten(sheet, { Porosity = 1, Absorb = 0.5, Bead = 0.05, SoakTime = 300 })
	local shoe = Ball("Shoe", SPRINKLER + Vector3.new(1.6, 1.25, 0), 1, PATENT)
	shoe.Size = Vector3.new(2.2, 0.7, 0.9)
	Wetten(shoe, { Porosity = 0.1, Bead = 0.9 })
	local nozzle = Block("Nozzle", SPRINKLER + Vector3.new(0, 4, -2.5), Vector3.new(0.3, 0.3, 0.6), Color3.fromRGB(150, 40, 30))
	nozzle.CanCollide = false
	local stream = Block("Jet", SPRINKLER, Vector3.new(0.08, 0.08, 1), Color3.fromRGB(170, 200, 255))
	stream.Transparency = 0.5
	stream.CanCollide = false
	jet = stream
end

-- Wipe ------------------------------------------------------------------------
local pad: MeshPart? = nil
if Shown("wipe") then
	Block("WipeStand", WIPE + Vector3.new(0, 0.3, 0), Vector3.new(1.4, 0.6, 1.4), IRON)
	Wetten(Ball("WipeBall", WIPE + Vector3.new(0, 1.4, 0), 1.6, Color3.fromRGB(40, 90, 150)), { Porosity = 0.2, Bead = 0.6, DryTime = 600 })
	local cloth = Block("WipePad", WIPE + Vector3.new(0, 2.3, 0), Vector3.new(0.5, 0.08, 0.35), COTTON)
	cloth.CanCollide = false
	Wetten(cloth, { Porosity = 1, Absorb = 0.6, Bead = 0.05, SoakTime = 900, Drops = false })
	pad = cloth
end

-- Mirror floor ----------------------------------------------------------------
if Shown("mirror") then
	local floor = Sheet("MirrorFloor", MIRROR, Vector2.new(16, 16), Color3.fromRGB(34, 36, 40))
	Wetten(floor, { Porosity = 0.3, DryTime = 86400, Drops = false })
	local colours = { Color3.fromRGB(200, 60, 50), Color3.fromRGB(60, 170, 80), Color3.fromRGB(60, 90, 200), Color3.fromRGB(230, 200, 60) }
	for index, colour in colours do
		Block(`MirrorBlock{index}`, MIRROR + Vector3.new(-5 + index * 2, 1, -2 - (index % 2) * 2), Vector3.new(1, 2, 1), colour)
	end
	Ball("MirrorBall", MIRROR + Vector3.new(3, 0.8, 1), 1.6, Color3.fromRGB(240, 240, 240))
	local lamp = Block("MirrorLamp", MIRROR + Vector3.new(-4, 3, 2), Vector3.new(0.4, 0.4, 0.4), Color3.fromRGB(255, 230, 190))
	lamp.EmissiveTint = lamp.Color
	lamp.EmissiveStrength = 8
	local light = Instance.new("PointLight")
	light.Color = lamp.Color
	light.Brightness = 40
	light.Range = 14
	light.Parent = lamp
end

-- Storm -----------------------------------------------------------------------
if STATION == "storm" then
	local floor = Sheet("StormFloor", STORM, Vector2.new(40, 40), CONCRETE)
	Wetten(floor, { Resolution = 512, Absorb = 0.06, SoakTime = 900, Drops = false, Puddles = true })
	for row = 0, 5 do
		for column = 0, 9 do
			local ball = Ball(`StormBall{row}_{column}`, STORM + Vector3.new(-13.5 + column * 3, 0.6, -7.5 + row * 3), 1.2, LEATHER)
			Wetten(ball, { Bead = 0.7 })
		end
	end
end

-- The companion, and what it reads: the view on it, and the yard's height
-- samples, the clock, the rain rate and where the jet and pad touch on a folder.
local VIEWS = {
	overview = CFrame.lookAt(Vector3.new(50, 40, 70), Vector3.new(50, 0, 10)),
	yard = CFrame.lookAt(YARD + Vector3.new(9, 6.5, 13), YARD + Vector3.new(1, 0.5, 0)),
	sprinkler = CFrame.lookAt(SPRINKLER + Vector3.new(0, 4.2, 4.2), SPRINKLER + Vector3.new(0, 0.9, 0)),
	wipe = CFrame.lookAt(WIPE + Vector3.new(0.4, 3.6, 1.5), WIPE + Vector3.new(0, 2, 0)),
	mirror = CFrame.lookAt(MIRROR + Vector3.new(0, 2.2, 9), MIRROR + Vector3.new(0, 0.5, 0)),
	storm = CFrame.lookAt(STORM + Vector3.new(0, 9, 18), STORM + Vector3.new(0, 0, 0)),
	ball = CFrame.lookAt(YARD + Vector3.new(4.35, 1.55, -2.35), YARD + Vector3.new(4.05, 1.1, -2.85)),
	puddle = CFrame.lookAt(YARD + Vector3.new(7.5, 1.6, 2.5), YARD + Vector3.new(5.8, 0, 0.6)),
	shoe = CFrame.lookAt(SPRINKLER + Vector3.new(2.4, 2.1, 1.5), SPRINKLER + Vector3.new(1.6, 1.4, 0)),
}
local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "RainYardCamera")
eye:SetAttribute("FieldOfView", 55)
eye:SetAttribute("CFrame", VIEWS[VIEW] or VIEWS.overview)
eye:SetAttribute("View", VIEW)
-- What changes as it runs goes on a folder in the world, which replicates.
local board = Instance.new("Folder")
board.Name = "RainYard"
board:SetAttribute("HollowUV", HOLLOW)
board:SetAttribute("HollowHeight", HeightAt(HOLLOW))
board:SetAttribute("HoleUV", HOLES[1])
board:SetAttribute("HoleHeight", HeightAt(HOLES[1]))
board.Parent = workspace

-- The heartbeat: the rain's schedule, the jet's sweep and the pad's stroke.
local clock = 0
RunService.Heartbeat:Connect(function(step: number)
	clock += step
	local rate = RainAt(clock)
	if weather.PrecipitationRate ~= rate then weather.PrecipitationRate = rate end
	board:SetAttribute("Clock", clock)
	board:SetAttribute("Rate", rate)

	local stream = jet
	if stream ~= nil then
		-- Back and forth along X over the sheet and the shoe every 6 s.
		local along = math.sin(clock * math.pi / 3) * 2.8
		-- On the shoe's top where it crosses the shoe, else just over the sheet.
		local overShoe = math.abs(along - 1.6) / 1.1
		local height = if overShoe < 1 then 1.25 + 0.35 * math.sqrt(1 - overShoe * overShoe) else 0.95
		local hit = SPRINKLER + Vector3.new(along, height, 0)
		local nozzle = SPRINKLER + Vector3.new(0, 4, -2.5)
		stream.Size = Vector3.new(0.08, 0.08, (hit - nozzle).Magnitude)
		stream.CFrame = CFrame.lookAt((nozzle + hit) / 2, hit)
		board:SetAttribute("JetHit", hit)
	end

	local wiper = pad
	if wiper ~= nil and clock > 2 then
		-- Over the ball's top and back, as a hand would wipe it.
		local across = math.sin((clock - 2) * 0.8) * 0.6
		local angle = math.asin(across / 0.82)
		local contact = WIPE + Vector3.new(across, 1.4 + math.cos(angle) * 0.8, 0)
		wiper.CFrame = CFrame.new(contact + Vector3.new(0, 0.05, 0)) * CFrame.Angles(0, 0, -angle)
		board:SetAttribute("PadContact", contact)
	end

	for index = #puddleParts, 1, -1 do
		if pcall(function()
			puddleParts[index]:SetMaterialParameter("wetPuddles", 1)
		end) then
			table.remove(puddleParts, index)
		end
	end
end)
