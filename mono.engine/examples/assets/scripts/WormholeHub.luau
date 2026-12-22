--!strict
-- Four worlds joined by six two-way wormhole doorways: every world has three
-- gates, one to each of the others, and each gate shows its destination live.
--
-- One script in all four worlds; it reads `game.JobId` to know which it is:
--
-- | World     | Client (`--worlds 4`) | Server or Studio | Time of day       |
-- |-----------|-----------------------|------------------|-------------------|
-- | Meadow    | client.world          | hub.meadow       | dawn, windmill    |
-- | Dunes     | client.world.1        | hub.dunes        | noon, pyramid     |
-- | Lagoon    | client.world.2        | hub.lagoon       | dusk, lighthouse  |
-- | Starfield | client.world.3        | hub.starfield    | night, crystal    |
--
-- Run it in one client (`--view-spacing 0`, because the worlds share one
-- coordinate frame and spacing would move each stand-in off its partner):
--
--     client --worlds 4 --view-spacing 0 --script WormholeHub.luau
--
-- or on four servers, one per world:
--
--     server --world hub.meadow --script WormholeHub.luau
--     server --world hub.dunes --script WormholeHub.luau
--     server --world hub.lagoon --script WormholeHub.luau
--     server --world hub.starfield --script WormholeHub.luau
--
-- or in Studio: tick the four "Wormhole hub" rows under Preferences > Default
-- worlds, start a new game and Play.
--
-- Layout: each world is an island plaza with its landmark in the middle and
-- its gates on a ring of radius 16. The gate to world `v` stands in the
-- direction `v * 90` degrees in every world; the empty slot at the world's
-- own direction holds the spawn pad and the demo camera. The islands sit 100
-- studs apart vertically, so no world's stand-ins land inside another's plaza
-- (each stand-in occupies the place where its partner's real mouth is).
--
-- A gate's real mouth looks outward from its plaza when it leads to a later
-- world and inward when it leads to an earlier one, so walking out of a plaza
-- through any gate walks you into the far plaza, heading and momentum carried.
--
-- Features: twelve cross-world box mouths (three per world, the render's live
-- pair cap is four), a per-world Lighting setup (ClockTime, SkyboxCompute
-- shader, fog, bloom, stars), emissive gate trim and SurfaceGui labels tinted
-- by destination, and Heartbeat motion (a landmark that turns and a rover
-- that rolls round the plaza) that is visible through every gate.

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

type World = {
	Title: string,
	Client: string,
	Server: string,
	Tone: Color3,
}

local WORLDS: { World } = {
	{ Title = "Meadow", Client = "client.world", Server = "hub.meadow", Tone = Color3.fromRGB(255, 120, 150) },
	{ Title = "Dunes", Client = "client.world.1", Server = "hub.dunes", Tone = Color3.fromRGB(255, 196, 40) },
	{ Title = "Lagoon", Client = "client.world.2", Server = "hub.lagoon", Tone = Color3.fromRGB(170, 100, 255) },
	{ Title = "Starfield", Client = "client.world.3", Server = "hub.starfield", Tone = Color3.fromRGB(60, 225, 255) },
}

-- Which world this is, and whether the peers go by client or server names. A
-- Studio play replica carries a suffix after the world name, hence the find.
-- Any other name (a server driver's own world) builds the meadow with gates
-- into the four hub servers.
local THIS_WORLD = game.JobId
local USE_CLIENT_NAMES = string.sub(THIS_WORLD, 1, #"client.world") == "client.world"
local HERE = 1
for index, world in WORLDS do
	if THIS_WORLD == world.Client or string.find(THIS_WORLD, world.Server, 1, true) ~= nil then
		HERE = index
		break
	end
end

local function nameOf(index: number): string
	local world = WORLDS[index]
	return if USE_CLIENT_NAMES then world.Client else world.Server
end

local RING = 16
local ISLAND_STEP = 100
-- Half extents of a 5 wide, 7 tall doorway: a character is four wide at its
-- arms and five tall.
local DOOR = Vector3.new(2.5, 3.5, 0.05)
local MOUTH_HEIGHT = DOOR.Y + 0.01
local GROUND_LIFT = 0.01

local function centreOf(index: number): Vector3
	return Vector3.new(0, -(index - 1) * ISLAND_STEP, 0)
end

-- The unit direction of slot `index`: +X, +Z, -X, -Z.
local function slotOf(index: number): Vector3
	local angle = (index - 1) * math.pi / 2
	return Vector3.new(math.cos(angle), 0, math.sin(angle))
end

-- World `from`'s real mouth to world `to`. Looking outward when `to` is the
-- later world, inward otherwise, so the pair maps out of one plaza into the other.
local function mouthFrame(from: number, to: number): CFrame
	local slot = slotOf(to)
	local at = centreOf(from) + slot * RING + Vector3.new(0, MOUTH_HEIGHT, 0)
	return if from < to then CFrame.lookAt(at, at + slot) else CFrame.lookAt(at, at - slot)
end

local function block(name: string, size: Vector3, at: CFrame, colour: Color3, parent: Instance): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.CFrame = at
	part.Color = colour
	part.Anchored = true
	part.Parent = parent
	return part
end

local function glow(part: Part, tint: Color3, strength: number)
	part.EmissiveTint = tint
	part.EmissiveStrength = strength
end

local ME = WORLDS[HERE]
local CENTRE = centreOf(HERE)

-- --- the island --------------------------------------------------------------

type Palette = { Ground: Color3, Rim: Color3, Path: Color3, Trim: Color3 }

local PALETTES: { Palette } = {
	{
		Ground = Color3.fromRGB(92, 138, 70),
		Rim = Color3.fromRGB(110, 84, 64),
		Path = Color3.fromRGB(214, 190, 160),
		Trim = Color3.fromRGB(240, 226, 210),
	},
	{
		Ground = Color3.fromRGB(196, 150, 92),
		Rim = Color3.fromRGB(176, 128, 76),
		Path = Color3.fromRGB(244, 222, 170),
		Trim = Color3.fromRGB(196, 150, 90),
	},
	{
		Ground = Color3.fromRGB(64, 70, 96),
		Rim = Color3.fromRGB(46, 40, 60),
		Path = Color3.fromRGB(150, 140, 170),
		Trim = Color3.fromRGB(230, 220, 240),
	},
	{
		Ground = Color3.fromRGB(26, 30, 44),
		Rim = Color3.fromRGB(16, 18, 28),
		Path = Color3.fromRGB(60, 70, 96),
		Trim = Color3.fromRGB(120, 140, 190),
	},
}
local PALETTE = PALETTES[HERE]

local island = Instance.new("Folder")
island.Name = "Island"
island.Parent = workspace

-- A thick slab, so the stand-ins of the islands below are under rock.
block("Ground", Vector3.new(120, 6, 120), CFrame.new(CENTRE + Vector3.new(0, -3 + GROUND_LIFT, 0)), PALETTE.Ground, island)
block("Cliff", Vector3.new(110, 30, 110), CFrame.new(CENTRE + Vector3.new(0, -21, 0)), PALETTE.Rim, island)
-- The plaza and the four paths out to the slots sit a hair above the ground.
block("Plaza", Vector3.new(26, 0.2, 26), CFrame.new(CENTRE + Vector3.new(0, 0.1, 0)), PALETTE.Path, island)
for index = 1, 4 do
	local slot = slotOf(index)
	block(
		`Path{index}`,
		Vector3.new(6, 0.2, 16),
		CFrame.lookAt(CENTRE + slot * 15 + Vector3.new(0, 0.09, 0), CENTRE + slot * 30 + Vector3.new(0, 0.09, 0)),
		PALETTE.Path,
		island
	)
end

-- Low trim posts round the ring between the slots, each with a lamp.
for index = 0, 15 do
	local angle = (index + 0.5) * math.pi / 8
	local slotGap = math.abs(((angle / (math.pi / 2)) % 1) - 0.5)
	if slotGap > 0.2 then
		local at = CENTRE + Vector3.new(math.cos(angle), 0, math.sin(angle)) * (RING + 4)
		block(`Post{index}`, Vector3.new(0.8, 2.4, 0.8), CFrame.new(at + Vector3.new(0, 1.2, 0)), PALETTE.Trim, island)
		local lamp = block(`Lamp{index}`, Vector3.new(0.9, 0.9, 0.9), CFrame.new(at + Vector3.new(0, 2.8, 0)), ME.Tone, island)
		lamp.Shape = Enum.PartType.Ball
		glow(lamp, ME.Tone, 2)
	end
end

-- The spawn pad in this world's own slot.
local spawnAt = CENTRE + slotOf(HERE) * RING
block("SpawnLocation", Vector3.new(6, 0.4, 6), CFrame.new(spawnAt + Vector3.new(0, 0.2, 0)), ME.Tone, island)

-- --- the gates ---------------------------------------------------------------

local gates = Instance.new("Folder")
gates.Name = "Gates"
gates.Parent = workspace

local function label(sign: Part, face: Enum.NormalId, text: string, colour: Color3)
	local surface = Instance.new("SurfaceGui")
	surface.Name = `Label{face.Name}`
	surface.Adornee = sign
	surface.Face = face
	surface.SizingMode = Enum.SurfaceSizingMode.PixelsPerStud
	surface.PixelsPerStud = 40
	surface.Parent = sign
	local words = Instance.new("TextLabel")
	words.Name = "Destination"
	words.Size = UDim2.new(1, 0, 1, 0)
	words.BackgroundTransparency = 1
	words.TextColor3 = colour
	words.TextSize = 36
	words.Text = text
	words.Parent = surface
end

-- One gate: the real mouth, a stand-in where the destination's mouth to this
-- world is, and a frame round the opening in the destination's colour.
local function gate(to: number)
	local destination = WORLDS[to]
	local folder = Instance.new("Folder")
	folder.Name = `Gate{destination.Title}`
	folder.Parent = gates

	local frame = mouthFrame(HERE, to)
	-- The frame is built in the gate's own outward-facing frame, whichever way
	-- the mouth looks, so every gate's front reads the same.
	local slot = slotOf(to)
	local base = CENTRE + slot * RING
	local facing = CFrame.lookAt(base, base - slot)
	local function piece(name: string, size: Vector3, offset: Vector3, colour: Color3): Part
		return block(name, size, facing * CFrame.new(offset), colour, folder)
	end
	-- The pillars and lintel start 0.02 past the opening, so a camera has no gap
	-- beside the doorway to stand in.
	for _, side in { -1, 1 } do
		piece(`Pillar{side}`, Vector3.new(1, 8.2, 1.2), Vector3.new(side * (DOOR.X + 0.52), 4.1, 0), PALETTE.Trim)
		local strip = piece(`Strip{side}`, Vector3.new(0.3, 7.2, 1.3), Vector3.new(side * (DOOR.X + 0.34), 3.6, 0), destination.Tone)
		glow(strip, destination.Tone, 2.5)
		strip.CanCollide = false
	end
	piece("Lintel", Vector3.new(DOOR.X * 2 + 2.4, 1, 1.2), Vector3.new(0, 7.54, 0), PALETTE.Trim)
	local sign = piece("Sign", Vector3.new(6, 1.4, 0.3), Vector3.new(0, 9, 0), Color3.fromRGB(20, 20, 24))
	label(sign, Enum.NormalId.Front, string.upper(destination.Title), destination.Tone)
	label(sign, Enum.NormalId.Back, string.upper(destination.Title), destination.Tone)
	local step = piece("Step", Vector3.new(DOOR.X * 2 + 2.4, 0.2, 2.4), Vector3.new(0, 0.1, 0), destination.Tone)
	step.CanCollide = false

	local standIn = Instance.new("Wormhole")
	standIn.Name = `StandIn{destination.Title}`
	standIn.CFrame = mouthFrame(to, HERE)
	standIn.Parent = folder

	local mouth = Instance.new("Wormhole")
	mouth.Name = `Mouth{destination.Title}`
	mouth.CFrame = frame
	mouth.Shape = Enum.WormholeShape.Box
	mouth.Size = DOOR
	mouth.Depth = 0.001
	mouth.Softness = 0.001
	mouth.DestinationWorld = nameOf(to)
	mouth.Destination = standIn
	mouth.Parent = folder
end

for to = 1, #WORLDS do
	if to ~= HERE then
		gate(to)
	end
end

-- --- the landmark and the rover ----------------------------------------------

local landmark = Instance.new("Folder")
landmark.Name = "Landmark"
landmark.Parent = workspace

-- The part Heartbeat turns, and its pivot. Every world has one.
local spinner: Part
local spinPivot: CFrame
local spinRate = 0.6

if HERE == 1 then
	-- Meadow: a windmill facing its own slot, whose sails turn.
	local tower = block("Tower", Vector3.new(12, 4.4, 4.4), CFrame.new(CENTRE + Vector3.new(0, 6, 0)) * CFrame.Angles(0, 0, math.pi / 2), Color3.fromRGB(236, 224, 206), landmark)
	tower.Shape = Enum.PartType.Cylinder
	local roof = block("Roof", Vector3.new(5.4, 5.4, 5.4), CFrame.new(CENTRE + Vector3.new(0, 12, 0)), Color3.fromRGB(170, 70, 60), landmark)
	roof.Shape = Enum.PartType.Ball
	spinPivot = CFrame.lookAt(CENTRE + Vector3.new(2.6, 11, 0), CENTRE + Vector3.new(10, 11, 0))
	spinner = block("Spinner", Vector3.new(1, 1, 1), spinPivot, Color3.fromRGB(90, 60, 40), landmark)
	for arm = 0, 3 do
		local sail = block(`Sail{arm}`, Vector3.new(1.6, 7, 0.2), spinPivot, Color3.fromRGB(250, 244, 236), landmark)
		sail:SetAttribute("Arm", arm)
	end
elseif HERE == 2 then
	-- Dunes: a stepped pyramid with a golden capstone that turns.
	for level = 0, 4 do
		local width = 12 - level * 2.2
		block(`Step{level}`, Vector3.new(width, 1.6, width), CFrame.new(CENTRE + Vector3.new(0, 0.8 + level * 1.6, 0)), Color3.fromRGB(214 - level * 6, 170 - level * 6, 104), landmark)
	end
	spinPivot = CFrame.new(CENTRE + Vector3.new(0, 9.2, 0))
	spinner = block("Spinner", Vector3.new(2, 2, 2), spinPivot, Color3.fromRGB(255, 200, 60), landmark)
	glow(spinner, Color3.fromRGB(255, 190, 60), 1.5)
elseif HERE == 3 then
	-- Lagoon: a lighthouse whose lamp arm sweeps.
	block("Tower", Vector3.new(3.4, 14, 3.4), CFrame.new(CENTRE + Vector3.new(0, 7, 0)), Color3.fromRGB(236, 236, 240), landmark)
	for band = 0, 2 do
		block(`Band{band}`, Vector3.new(3.6, 1.4, 3.6), CFrame.new(CENTRE + Vector3.new(0, 2.5 + band * 4, 0)), Color3.fromRGB(200, 50, 70), landmark)
	end
	local lamp = block("Lamp", Vector3.new(2.4, 2.4, 2.4), CFrame.new(CENTRE + Vector3.new(0, 15.2, 0)), Color3.fromRGB(255, 240, 200), landmark)
	lamp.Shape = Enum.PartType.Ball
	glow(lamp, Color3.fromRGB(255, 230, 170), 4)
	local light = Instance.new("PointLight")
	light.Color = Color3.fromRGB(255, 220, 160)
	light.Brightness = 30
	light.Range = 40
	light.Parent = lamp
	spinPivot = CFrame.new(CENTRE + Vector3.new(0, 15.2, 0))
	spinner = block("Spinner", Vector3.new(9, 0.6, 0.6), spinPivot, Color3.fromRGB(255, 236, 190), landmark)
	glow(spinner, Color3.fromRGB(255, 220, 150), 3)
	spinRate = 1.2
	-- A lip of still water round the island.
	block("Water", Vector3.new(150, 1, 150), CFrame.new(CENTRE + Vector3.new(0, -2, 0)), Color3.fromRGB(70, 60, 110), island)
else
	-- Starfield: a crystal that turns and bobs over a ring of shards.
	for shard = 0, 5 do
		local angle = shard * math.pi / 3
		local at = CENTRE + Vector3.new(math.cos(angle), 0, math.sin(angle)) * 4
		local piece = block(`Shard{shard}`, Vector3.new(1, 3 + (shard % 3), 1), CFrame.new(at + Vector3.new(0, 1.5, 0)) * CFrame.Angles(0.2, angle, 0.25), Color3.fromRGB(80, 200, 255), landmark)
		glow(piece, Color3.fromRGB(60, 180, 255), 2)
	end
	spinPivot = CFrame.new(CENTRE + Vector3.new(0, 8, 0))
	spinner = block("Spinner", Vector3.new(3, 3, 3), spinPivot, Color3.fromRGB(160, 240, 255), landmark)
	glow(spinner, Color3.fromRGB(110, 220, 255), 3)
	spinRate = 0.9
end

-- A ball in this world's colour rolls round the plaza inside the gate ring.
local rover = Instance.new("Part")
rover.Name = "Rover"
rover.Shape = Enum.PartType.Ball
rover.Size = Vector3.new(2, 2, 2)
rover.Color = ME.Tone
rover.Anchored = true
rover.CanCollide = false
rover.CFrame = CFrame.new(CENTRE + Vector3.new(9, 1, 0))
rover.Parent = landmark
glow(rover, ME.Tone, 1.2)

-- --- light and sky -----------------------------------------------------------

type Sky = {
	Clock: number,
	Shader: Enum.SkyboxComputeShader,
	Ambient: Color3,
	Outdoor: Color3,
	Brightness: number,
	Fog: Color3,
	Stars: number,
}

local SKIES: { Sky } = {
	{
		Clock = 6.4,
		Shader = Enum.SkyboxComputeShader.Sunset,
		Ambient = Color3.fromRGB(60, 46, 56),
		Outdoor = Color3.fromRGB(150, 120, 130),
		Brightness = 1.8,
		Fog = Color3.fromRGB(240, 180, 170),
		Stars = 0,
	},
	{
		Clock = 12.5,
		Shader = Enum.SkyboxComputeShader.Gradient,
		Ambient = Color3.fromRGB(46, 42, 36),
		Outdoor = Color3.fromRGB(110, 100, 86),
		Brightness = 2,
		Fog = Color3.fromRGB(220, 196, 150),
		Stars = 0,
	},
	{
		Clock = 18.1,
		Shader = Enum.SkyboxComputeShader.Sunset,
		Ambient = Color3.fromRGB(48, 36, 64),
		Outdoor = Color3.fromRGB(130, 100, 140),
		Brightness = 1.8,
		Fog = Color3.fromRGB(170, 120, 170),
		Stars = 0.05,
	},
	{
		Clock = 0.5,
		Shader = Enum.SkyboxComputeShader.Nebula,
		Ambient = Color3.fromRGB(30, 36, 60),
		Outdoor = Color3.fromRGB(60, 70, 110),
		Brightness = 1,
		Fog = Color3.fromRGB(20, 26, 48),
		Stars = 0.4,
	},
}
local SKY = SKIES[HERE]

Lighting.ClockTime = SKY.Clock
Lighting.Ambient = SKY.Ambient
Lighting.OutdoorAmbient = SKY.Outdoor
Lighting.Brightness = SKY.Brightness

local sky = Instance.new("SkyboxCompute")
sky.Name = `{ME.Title}Sky`
sky.Shader = SKY.Shader
sky.Seed = 17 + HERE
sky.Parent = Lighting

if SKY.Stars > 0 then
	local stars = Instance.new("StarsEffect")
	stars.Name = "Stars"
	stars.Density = SKY.Stars
	stars.Brightness = 0.8
	stars.Seed = 29 + HERE
	stars.Parent = Lighting
end

-- Haze by day; the night is clear, so the stars reach the horizon.
if HERE ~= 4 then
	local fog = Instance.new("FogEffect")
	fog.Name = "Haze"
	fog.Color = SKY.Fog
	fog.Start = 120
	fog.End = 900
	fog.Enabled = true
	fog.Parent = Lighting
end

local bloom = Instance.new("BloomEffect")
bloom.Name = "Glow"
bloom.Threshold = 1.4
bloom.Intensity = 0.35
bloom.Radius = 6
bloom.Enabled = true
bloom.Parent = Lighting

-- --- where you stand ---------------------------------------------------------
--
-- Above the ring a little past this world's own slot, looking across the
-- plaza: the landmark in the middle and all three gates in frame.
local view = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
local camera = if view then view:FindFirstChild("DemoCamera") else nil
if camera then
	local angle = (HERE - 1) * math.pi / 2 + math.rad(40)
	local eye = CENTRE + Vector3.new(math.cos(angle), 0, math.sin(angle)) * 32 + Vector3.new(0, 9, 0)
	camera:SetAttribute("Name", `{ME.Title}Camera`)
	camera:SetAttribute("FieldOfView", 75)
	camera:SetAttribute("FarPlaneZ", 2000)
	camera:SetAttribute("CFrame", CFrame.lookAt(eye, CENTRE + Vector3.new(0, 2, 0)))
end

-- --- motion ------------------------------------------------------------------
--
-- Time is summed from ticks, so a replay is the same. The rover's spin matches
-- its roll: distance travelled over its radius.
local ROVER_ORBIT = 9
local ROVER_SPEED = 0.35
local elapsed = 0
local sails: { Part } = {}
for _, child in landmark:GetChildren() do
	if child:IsA("Part") and child:GetAttribute("Arm") ~= nil then
		table.insert(sails, child :: Part)
	end
end

RunService.Heartbeat:Connect(function(deltaTime: number)
	elapsed += math.clamp(deltaTime, 0, 0.1)
	local turn = elapsed * spinRate
	local bob = if HERE == 4 then math.sin(elapsed * 1.3) * 0.6 else 0
	if HERE == 1 then
		spinner.CFrame = spinPivot * CFrame.Angles(0, 0, turn)
		for _, sail in sails do
			local arm = sail:GetAttribute("Arm") :: number
			sail.CFrame = spinPivot * CFrame.Angles(0, 0, turn + arm * math.pi / 2) * CFrame.new(0, 3.6, 0.4)
		end
	elseif HERE == 4 then
		spinner.CFrame = spinPivot * CFrame.new(0, bob, 0) * CFrame.Angles(math.pi / 4, turn, math.pi / 4)
	else
		spinner.CFrame = spinPivot * CFrame.Angles(0, turn, 0)
	end
	local angle = elapsed * ROVER_SPEED
	local at = CENTRE + Vector3.new(math.cos(angle) * ROVER_ORBIT, 1, math.sin(angle) * ROVER_ORBIT)
	local heading = Vector3.new(-math.sin(angle), 0, math.cos(angle))
	local roll = angle * ROVER_ORBIT / (rover.Size.X / 2)
	rover.CFrame = CFrame.lookAt(at, at + heading) * CFrame.Angles(-roll, 0, 0)
end)

workspace:KeepWorldAwake("wormhole hub: every gate looks into a live world")

local destinations: { string } = {}
for index = 1, #WORLDS do
	if index ~= HERE then
		table.insert(destinations, `'{nameOf(index)}'`)
	end
end
print(`wormhole hub: this is '{THIS_WORLD}' ({ME.Title}), gates lead to {table.concat(destinations, ", ")}`)
