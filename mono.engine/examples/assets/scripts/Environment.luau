--!strict
-- Lantern Causeway: a checkered terracotta causeway runs across a lake at golden
-- hour, straight toward the low sun, between hills that fade into warm fog.
-- Paper lanterns float over the water and slowly bob while the sun sinks and
-- rises again on a ten minute clock.
--
-- Features in one frame from the demo camera:
-- - every Lighting service property: Ambient, OutdoorAmbient, Brightness,
--   GeographicLatitude and ClockTime, which Heartbeat animates
-- - FogEffect: the hills and the causeway's far end fade into warm haze
-- - the built-in environment compute programs: SkyboxCompute (Sunset) with
--   its sun, AtmosphereProcedural (Earth) scattering, CloudCompute (Cumulus)
--   clouds drifting on the wind, and StarsEffect
-- - an optional CDN cubemap sky (SkyboxTextures) kept in ReplicatedStorage
-- - HDR bloom on 512 emissive lanterns and on the sun
-- - depth of field: the near causeway and posts are sharp, the hills and
--   sky soften
-- - god rays from the low sun through the clouds
-- - a 9 x 90 grid of `engine.Checker` tiles running to the horizon, the one
--   surface where a texture mip chain is visible
--
-- Run it: `client --script Environment.luau`
--
-- The mip chain probe: the far tiles are a few pixels each, so without a mip
-- chain that strip speckles (high variance between neighbouring pixels) and
-- with one it goes smooth. Compare the mean absolute neighbour difference of
-- the far strip between two builds; a working chain drops it. The red post by
-- the camera is the control: a chain must leave it unchanged. Disable
-- `Causeway Focus` and `Golden Haze` first, so blur and fog do not smooth the
-- far strip in both builds.
--
-- The cubemap sky: bake and publish the six Allsky faces under
-- `allsky/cartoon-blue/`, add that store under Edit > Preferences > Content,
-- then move `ReplicatedStorage.SkyPresets.Cubemap Sky` into Lighting and
-- delete `Golden Sky`. The first sky under Lighting wins, and faces that never
-- arrive fall back to the procedural sky colours, so nothing breaks without
-- the store.

local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

-- Lighting service. The causeway runs along +X, which is where the sun sets at
-- this latitude, so the camera looks into the sun.
local CLOCK_DUSK = 17.25
local CLOCK_SWING = 0.3
Lighting.Ambient = Color3.fromRGB(34, 28, 36)
Lighting.OutdoorAmbient = Color3.fromRGB(128, 104, 92)
Lighting.Brightness = 3
Lighting.ClockTime = CLOCK_DUSK
Lighting.GeographicLatitude = 34

local fog = Instance.new("FogEffect")
fog.Name = "Golden Haze"
fog.Parent = Lighting
fog.Enabled = true
fog.Color = Color3.fromRGB(214, 160, 118)
fog.Start = 70
fog.End = 520

local bloom = Instance.new("BloomEffect")
bloom.Name = "Lantern Bloom"
bloom.Parent = Lighting
bloom.Enabled = true
bloom.Threshold = 1.2
bloom.Intensity = 0.6
bloom.Radius = 8

local depthOfField = Instance.new("DepthOfFieldEffect")
depthOfField.Name = "Causeway Focus"
depthOfField.Parent = Lighting
depthOfField.Enabled = true
depthOfField.Intensity = 0.8
depthOfField.FocusDistance = 40
depthOfField.FocusRange = 25
depthOfField.Radius = 6

local godRays = Instance.new("GodRaysEffect")
godRays.Name = "Sun Shafts"
godRays.Parent = Lighting
godRays.Enabled = true
godRays.Intensity = 0.5
godRays.Threshold = 0.8
godRays.Radius = 32

-- Environment providers. The first of each category under Lighting is drawn.
local sky = Instance.new("SkyboxCompute")
sky.Name = "Golden Sky"
sky.Parent = Lighting
sky.Shader = Enum.SkyboxComputeShader.Sunset
sky.SunSize = 0.003
sky.Seed = 91

local stars = Instance.new("StarsEffect")
stars.Name = "Evening Stars"
stars.Parent = Lighting
stars.Density = 0.1
stars.Brightness = 0.6
stars.Seed = 41

local atmosphere = Instance.new("AtmosphereProcedural")
atmosphere.Name = "Golden Scattering"
atmosphere.Parent = Lighting
atmosphere.Shader = Enum.AtmosphereProceduralShader.Earth
atmosphere.Density = 0.24
atmosphere.Haze = 0.6
atmosphere.Glare = 0.2
atmosphere.Rayleigh = 1.0
atmosphere.Mie = 0.12
atmosphere.Samples = 12

local clouds = Instance.new("CloudCompute")
clouds.Name = "Drifting Clouds"
clouds.Parent = Lighting
clouds.Shader = Enum.CloudComputeShader.Cumulus
clouds.Color = Color3.fromRGB(255, 168, 132)
clouds.Cover = 0.55
clouds.Density = 0.85
clouds.WindSpeed = 9
clouds.WindDirection = Vector2.new(-0.4, 1)
clouds.CellSize = 1.5
clouds.Detail = 0.5
clouds.Height = 0.72
clouds.Thickness = 0.18
clouds.Steps = 28
clouds.Seed = 73

-- The CDN cubemap, parked outside Lighting so the computed sky draws. The
-- renderer demands only the six names of the selected sky.
local presets = Instance.new("Folder")
presets.Name = "SkyPresets"
presets.Parent = ReplicatedStorage
local cubemap = Instance.new("SkyboxTextures")
cubemap.Name = "Cubemap Sky"
cubemap.Front = "allsky/cartoon-blue/front.atex"
cubemap.Back = "allsky/cartoon-blue/back.atex"
cubemap.Left = "allsky/cartoon-blue/left.atex"
cubemap.Right = "allsky/cartoon-blue/right.atex"
cubemap.Up = "allsky/cartoon-blue/up.atex"
cubemap.Down = "allsky/cartoon-blue/down.atex"
cubemap.Parent = presets

local function part(name: string, size: Vector3, at: CFrame, colour: Color3, parent: Instance): Part
	local block = Instance.new("Part")
	block.Name = name
	block.Size = size
	block.CFrame = at
	block.Color = colour
	block.Anchored = true
	block.Parent = parent
	return block
end

-- The causeway. Each tile wears the whole checker sheet, so a far tile a few
-- pixels wide is the sheet minified into those pixels. Tile tops sit at
-- y = 0.25, clear of the lake surface below.
local TILE = 4
local TILES_ACROSS = 9
local TILES_DEEP = 90
local causeway = Instance.new("Folder")
causeway.Name = "Causeway"
causeway.Parent = workspace
local checker = Instance.new("Material")
checker.Name = "Checker"
checker.ColorMap = "engine.Checker"
checker.Parent = ReplicatedStorage
for row = 1, TILES_DEEP do
	for column = 1, TILES_ACROSS do
		local tile = Instance.new("MeshPart")
		tile.Name = `Tile{row}_{column}`
		tile.Anchored = true
		tile.MeshId = "engine.Cube"
		tile.MaterialInstance = checker
		tile.Color = Color3.fromRGB(255, 210, 170)
		tile.Size = Vector3.new(TILE, 0.5, TILE)
		tile.CFrame = CFrame.new((row - 1) * TILE, 0, (column - (TILES_ACROSS + 1) / 2) * TILE)
		tile.Parent = causeway
	end
end

local scenery = Instance.new("Folder")
scenery.Name = "Scenery"
scenery.Parent = workspace

-- The lake: one wide sheet whose top is half a stud under the tiles.
part("Lake", Vector3.new(1400, 1, 1400), CFrame.new(300, -1.25, 0), Color3.fromRGB(38, 64, 86), scenery)

-- Hills on both shores, sunk into the lake so only their crowns show.
local HILLS = {
	{ 160, -150, 70 }, { 240, 170, 90 }, { 320, -230, 110 }, { 420, 120, 130 },
	{ 470, -60, 80 }, { 380, 300, 120 }, { 90, 170, 50 }, { 120, -160, 45 },
}
for index, hill in HILLS do
	local mound = part(
		`Hill{index}`,
		Vector3.new(hill[3] * 2, hill[3], hill[3] * 2),
		CFrame.new(hill[1], -hill[3] * 0.2, hill[2]),
		Color3.fromRGB(78 + index * 4, 92 + index * 3, 58),
		scenery
	)
	mound.Shape = Enum.PartType.Ball
end

-- Stone posts along both edges of the causeway, each crowned by a lit lamp.
local lamps: { Part } = {}
for index = 0, 11 do
	local x = 20 + index * 14
	for _, side in { -1, 1 } do
		local z = side * (TILES_ACROSS * TILE * 0.5 - 1)
		part(`Post{index}_{side}`, Vector3.new(1.2, 6, 1.2), CFrame.new(x, 3.25, z), Color3.fromRGB(196, 176, 150), scenery)
		local lamp = part(`Lamp{index}_{side}`, Vector3.new(1.6, 1.6, 1.6), CFrame.new(x, 7.1, z), Color3.fromRGB(255, 196, 120), scenery)
		lamp.Shape = Enum.PartType.Ball
		lamp.EmissiveTint = Color3.fromRGB(255, 170, 90)
		lamp.EmissiveStrength = 3
		table.insert(lamps, lamp)
	end
end

-- The control post, close to the camera and in frame.
part("Marker", Vector3.new(2, 5, 2), CFrame.new(16, 2.75, -13), Color3.new(0.85, 0.25, 0.30), scenery)

-- 512 floating lanterns over the water, 256 on each side of the causeway,
-- laid out on a fixed grid with a fixed phase each so the motion replays.
local LANTERN_COUNT = 512
local lanternFolder = Instance.new("Folder")
lanternFolder.Name = "Lanterns"
lanternFolder.Parent = workspace
local lanterns: { Instance } = {}
local homes: { Vector3 } = {}
local phases: { number } = {}
for index = 1, LANTERN_COUNT do
	local slot = index - 1
	local side = if slot % 2 == 0 then -1 else 1
	local cell = slot // 2
	local column = cell % 16
	local row = cell // 16
	local home = Vector3.new(8 + row * 14 + (column % 2) * 6, 1.5 + (column % 3) * 1.2, side * (26 + column * 7))
	local lantern = part(`Lantern{index}`, Vector3.new(0.8, 1.1, 0.8), CFrame.new(home), Color3.fromRGB(255, 140, 60), lanternFolder)
	lantern.EmissiveTint = Color3.fromRGB(255, 120, 40)
	lantern.EmissiveStrength = 1.6
	lantern.CanCollide = false
	table.insert(lanterns, lantern)
	table.insert(homes, home)
	table.insert(phases, (index * 0.618) % 1 * math.pi * 2)
end

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "CausewayCamera")
eye:SetAttribute("FieldOfView", 60)
eye:SetAttribute("FarPlaneZ", 2000)
eye:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(-10, 9, 0), Vector3.new(TILES_DEEP * TILE, 0, 0)))

-- Heartbeat: the sun swings around dusk on a ten minute period, lanterns bob
-- and drift sideways, and lamp glow breathes. Time comes from summed ticks.
local SUN_PERIOD = 600
local elapsed = 0
local placements: { CFrame } = {}
RunService.Heartbeat:Connect(function(deltaTime: number)
	elapsed += math.clamp(deltaTime, 0, 0.1)
	Lighting.ClockTime = CLOCK_DUSK + math.sin(elapsed * math.pi * 2 / SUN_PERIOD) * CLOCK_SWING
	for index, home in homes do
		local phase = phases[index] + elapsed * 0.7
		placements[index] = CFrame.new(home + Vector3.new(math.sin(phase * 0.5) * 0.8, math.sin(phase) * 0.5, 0))
			* CFrame.Angles(0, phase * 0.3, 0)
	end
	workspace:BulkMoveTo(lanterns, placements)
	local glow = 3 + math.sin(elapsed * 1.3) * 0.8
	for _, lamp in lamps do
		lamp.EmissiveStrength = glow
	end
end)

print("environment: lantern causeway at golden hour")
