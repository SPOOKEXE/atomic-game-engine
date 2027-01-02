--!strict
-- A physics park: a giant slide, two welded machines and a scoreboard.
--
-- Blocks drop from a hopper, run down a curved ramp, launch off the lip and land
-- on a pad where a welded sweeper arm pushes them around. A crane slews over the
-- park on a legacy `Weld`. The scoreboard counts landings in typed value objects,
-- and 3D adornments mark the hopper, the launch, the pad, the last landing and
-- the machines.
--
-- Features exercised:
--   * physics: integrate, broad phase, narrow phase and solver on unanchored
--     blocks, per-part friction, a reaper so the world stays bounded
--   * kinematic movers: anchored roots moved by CFrame every Heartbeat, carrying
--     a legacy `Weld` (C0 offset) and a two-link `WeldConstraint` chain
--   * every concrete 3D adornment: SelectionBox (follows the last lander,
--     pointer events in the client companion), SelectionSphere, Box, Sphere,
--     Cylinder (animated angle), Line and Cone handle adornments, Handles and
--     ArcHandles
--   * every concrete ValueBase leaf: Int, Number, String, Bool, Color3, Vector3,
--     CFrame and Object values, written by the simulation and read back by the
--     scene through `Changed`
--   * a SurfaceGui scoreboard, procedural sky and atmosphere
--
-- Run it:
--
--     client --script Slide.luau
--     SCENE=Slide.luau scripts/demos/run-local-server.sh

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

-- --- sky and ground ----------------------------------------------------------

Lighting.ClockTime = 14
Lighting.GeographicLatitude = 30
Lighting.Brightness = 2
Lighting.Ambient = Color3.fromRGB(40, 44, 52)
Lighting.OutdoorAmbient = Color3.fromRGB(70, 80, 100)

local sky = Instance.new("SkyboxCompute")
sky.Name = "ParkSky"
sky.SunSize = 0.05
sky.Seed = 17
sky.ZenithColor = Color3.fromRGB(60, 120, 210)
sky.HorizonColor = Color3.fromRGB(170, 195, 225)
sky.Parent = Lighting

local atmosphere = Instance.new("AtmosphereProcedural")
atmosphere.Name = "ParkAtmosphere"
atmosphere.Density = 0.08
atmosphere.Haze = 0.3
atmosphere.Parent = Lighting

-- Clear of a baseplate's top face at y = 0: coplanar surfaces resolve stably to
-- whichever one the draw order favours. `scripts/demos/zfight-scan.sh` holds the
-- control for that.
local GROUND_LIFT = 0.01

local function SetFriction(part: Part, friction: number)
	part.CustomPhysicalProperties = true
	part.Friction = friction
end

local function Block(name: string, size: Vector3, frame: CFrame, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.CFrame = frame
	part.Color = colour
	part.Parent = workspace
	return part
end

Block(
	"Baseplate",
	Vector3.new(140, 2, 70),
	CFrame.new(28, -1 + GROUND_LIFT, -5),
	Color3.fromRGB(58, 84, 52)
)

-- --- the slide ---------------------------------------------------------------
--
-- A quarter circle from vertical at the top to flat at the bottom. There is no
-- mesh collider, so the curve is a run of boxes rotated to the local tangent.
-- They overlap rather than abut: a seam is a lip a block catches on, which reads
-- as the solver being wrong when it is the geometry.

local TOP = Vector3.new(-26, 30, 0)
local RADIUS = 26
local CENTRE = Vector3.new(TOP.X + RADIUS, TOP.Y, 0)

-- Enough segments that a facet is shorter than a block is wide; below that a
-- block bridges two segments and rocks between them.
local SEGMENTS = 24
local RAMP_WIDTH = 10
local RAMP_THICKNESS = 2
local SPAN = (RADIUS * (math.pi / 2) / SEGMENTS) * 1.35

-- Where along the curve segment `index` sits and which way it faces. The
-- tangent of the circle is `(-sin, cos)`; its inclination is the Z rotation.
local function SegmentFrame(index: number): (Vector3, number, number)
	local t = (index + 0.5) / SEGMENTS
	local angle = math.pi + t * (math.pi / 2)
	local position = CENTRE + Vector3.new(math.cos(angle) * RADIUS, math.sin(angle) * RADIUS, 0)
	local slope = math.atan2(math.cos(angle), -math.sin(angle))
	return position, slope, t
end

for index = 0, SEGMENTS - 1 do
	local position, slope, t = SegmentFrame(index)
	-- A gradient down the slide, so which way it runs reads in a still.
	local shade = 0.35 + t * 0.45
	local segment = Block(
		`Segment_{index + 1}`,
		Vector3.new(SPAN, RAMP_THICKNESS, RAMP_WIDTH),
		CFrame.new(position) * CFrame.Angles(0, 0, slope),
		Color3.new(shade, shade * 0.35, shade * 0.32)
	)
	SetFriction(segment, 0.05)

	-- Low walls, so a block that arrives crooked stays on the ramp.
	for _, side in { -1, 1 } do
		local rail = Block(
			`Rail_{side < 0 and "L" or "R"}_{index + 1}`,
			Vector3.new(SPAN, 2, 1),
			CFrame.new(position + Vector3.new(0, 1.4, side * (RAMP_WIDTH / 2))) * CFrame.Angles(0, 0, slope),
			Color3.fromRGB(150, 60, 55)
		)
		SetFriction(rail, 0.05)
	end
end

-- Stilts under the curve, so the slide stands on something.
for index = 0, SEGMENTS - 1, 4 do
	local position = SegmentFrame(index)
	local height = position.Y - RAMP_THICKNESS
	if height > 1 then
		for _, side in { -1, 1 } do
			Block(
				`Stilt_{index + 1}_{side < 0 and "L" or "R"}`,
				Vector3.new(0.8, height, 0.8),
				CFrame.new(position.X, height / 2, side * (RAMP_WIDTH / 2 - 0.5)),
				Color3.fromRGB(70, 70, 78)
			)
		end
	end
end

-- The lip, where blocks leave the ramp. "It left the slide" is a comparison
-- against this X rather than a guess.
local LAUNCH_X = TOP.X + RADIUS - 1
local launchLip = Block(
	"LaunchLip",
	Vector3.new(1, 0.4, RAMP_WIDTH),
	CFrame.new(LAUNCH_X + 0.5, TOP.Y - RADIUS + 1.2, 0),
	Color3.fromRGB(235, 200, 60)
)
launchLip.CanCollide = false

-- --- the hopper --------------------------------------------------------------

local SPAWN_AT = Vector3.new(TOP.X + 2.5, TOP.Y + 2, 0)
local hopper = Block("Hopper", Vector3.new(4, 4, 4), CFrame.new(SPAWN_AT + Vector3.new(-3.5, 1, 0)), Color3.fromRGB(60, 90, 150))
hopper.Shape = Enum.PartType.Ball

-- --- the landing pad ---------------------------------------------------------

local PAD_CENTRE = Vector3.new(26, 0.05 + GROUND_LIFT, 0)
local PAD_SIZE = Vector3.new(30, 0.1, 22)
local pad = Block("LandingPad", PAD_SIZE, CFrame.new(PAD_CENTRE), Color3.fromRGB(52, 58, 72))
SetFriction(pad, 0.4)

local landingMarker = Block("LandingMarker", Vector3.new(0.6, 0.6, 0.6), CFrame.new(PAD_CENTRE + Vector3.new(0, 0.4, 0)), Color3.fromRGB(255, 255, 255))
landingMarker.CanCollide = false

-- --- the machines ------------------------------------------------------------
--
-- Each machine is an anchored root the Heartbeat moves by CFrame, carrying
-- unanchored parts through welds. The physics step keeps the welded parts on
-- the root; nothing here writes their positions.

-- The crane: a legacy `Weld` whose C0 holds the boom out from the slewing head.
local CRANE_AT = Vector3.new(12, 14, -16)
Block("CraneMast", Vector3.new(1.4, CRANE_AT.Y - 0.5, 1.4), CFrame.new(CRANE_AT.X, (CRANE_AT.Y - 0.5) / 2, CRANE_AT.Z), Color3.fromRGB(80, 80, 88))
local craneRoot = Block("CraneRoot", Vector3.new(2.4, 1.4, 2.4), CFrame.new(CRANE_AT), Color3.fromRGB(240, 170, 40))
local craneBoom = Block("CraneBoom", Vector3.new(12, 0.8, 0.8), CFrame.new(CRANE_AT + Vector3.new(6.5, 0, 0)), Color3.fromRGB(250, 205, 70))
craneBoom.Anchored = false

local craneWeld = Instance.new("Weld")
craneWeld.Name = "CraneWeld"
craneWeld.Part0 = craneRoot
craneWeld.Part1 = craneBoom
craneWeld.C0 = CFrame.new(6.5, 0, 0)
craneWeld.C1 = CFrame.new()
craneWeld.Parent = craneRoot

-- The sweeper: a hub turning on the pad with an arm and a paddle chained to it
-- by `WeldConstraint`s, which keep the offsets the parts had when linked.
local SWEEPER_AT = Vector3.new(30, 1.1 + GROUND_LIFT, 0)
local sweeperHub = Block("SweeperHub", Vector3.new(2, 2, 2), CFrame.new(SWEEPER_AT), Color3.fromRGB(40, 140, 220))
local sweeperArm = Block("SweeperArm", Vector3.new(7, 0.8, 0.8), CFrame.new(SWEEPER_AT + Vector3.new(4.5, -0.3, 0)), Color3.fromRGB(70, 190, 240))
local sweeperPaddle = Block("SweeperPaddle", Vector3.new(1, 1.4, 4), CFrame.new(SWEEPER_AT + Vector3.new(8.5, -0.2, 0)), Color3.fromRGB(110, 230, 200))
sweeperArm.Anchored = false
sweeperPaddle.Anchored = false

local firstLink = Instance.new("WeldConstraint")
firstLink.Name = "FirstLink"
firstLink.Part0 = sweeperHub
firstLink.Part1 = sweeperArm
firstLink.Parent = sweeperHub

local secondLink = Instance.new("WeldConstraint")
secondLink.Name = "SecondLink"
secondLink.Part0 = sweeperArm
secondLink.Part1 = sweeperPaddle
secondLink.Parent = sweeperArm

-- --- the scoreboard ----------------------------------------------------------
--
-- Every ValueBase leaf, each holding one fact the park produces. The board's
-- text and lamp are driven from the values, not from the locals that wrote them.

local scoreboard = Block("Scoreboard", Vector3.new(14, 6, 0.6), CFrame.new(40, 9, -20), Color3.fromRGB(28, 30, 36))
Block("ScoreboardPost", Vector3.new(0.8, 6, 0.8), CFrame.new(40, 3, -20), Color3.fromRGB(70, 70, 78))
local lamp = Block("ScoreLamp", Vector3.new(1.6, 1.6, 1.6), CFrame.new(40, 13, -20), Color3.fromRGB(255, 255, 255))
lamp.Shape = Enum.PartType.Ball
lamp.EmissiveStrength = 2

local function Value(value: any, name: string): any
	value.Name = name
	value.Parent = scoreboard
	return value
end

-- Above 32 bits on purpose: a narrowed IntValue store shows as a different seed.
local seed = Value(Instance.new("IntValue"), "Seed")
seed.Value = 9000000000
local landed = Value(Instance.new("IntValue"), "Landed")
local lastRunSeconds = Value(Instance.new("NumberValue"), "LastRunSeconds")
local lastLanderName = Value(Instance.new("StringValue"), "LastLanderName")
lastLanderName.Value = "waiting for the first block"
local hopperOpen = Value(Instance.new("BoolValue"), "HopperOpen")
hopperOpen.Value = true
local lastColour = Value(Instance.new("Color3Value"), "LastColour")
lastColour.Value = Color3.fromRGB(255, 255, 255)
local lastLanding = Value(Instance.new("Vector3Value"), "LastLanding")
lastLanding.Value = landingMarker.Position
local cranePose = Value(Instance.new("CFrameValue"), "CranePose")
cranePose.Value = craneRoot.CFrame
local lastLander = Value(Instance.new("ObjectValue"), "LastLander")

local board = Instance.new("SurfaceGui")
board.Name = "ScoreSurface"
board.Adornee = scoreboard
-- Back is the +Z face, the one the camera looks at.
board.Face = Enum.NormalId.Back
board.SizingMode = Enum.SurfaceSizingMode.PixelsPerStud
board.PixelsPerStud = 24
board.Parent = scoreboard

local boardText = Instance.new("TextLabel")
boardText.Name = "ScoreText"
boardText.Size = UDim2.new(1, 0, 1, 0)
boardText.BackgroundTransparency = 1
boardText.TextColor3 = Color3.new(1, 1, 1)
boardText.TextSize = 34
boardText.Parent = board

local function RefreshBoard()
	boardText.Text = `LANDED {landed.Value}\nLAST {lastLanderName.Value} {string.format("%.1f", lastRunSeconds.Value)}s`
		.. `\nHOPPER {hopperOpen.Value and "OPEN" or "SHUT"}`
end
RefreshBoard()

landed.Changed:Connect(RefreshBoard)
hopperOpen.Changed:Connect(RefreshBoard)
lastColour.Changed:Connect(function()
	lamp.Color = lastColour.Value
end)
lastLanding.Changed:Connect(function()
	landingMarker.Position = lastLanding.Value + Vector3.new(0, 0.4, 0)
end)
cranePose.Changed:Connect(function()
	craneRoot.CFrame = cranePose.Value
end)

-- --- adornments --------------------------------------------------------------

local function Adorn(decoration: any, adornee: Part, colour: Color3): any
	decoration.Adornee = adornee
	decoration.Color3 = colour
	decoration.Parent = adornee
	return decoration
end

-- The last lander, selected. It follows `LastLander`, so it lives on the
-- scoreboard rather than on any one block. Its pointer handlers are in the
-- client companion, because mouse input only reaches the player's client.
local selection = Instance.new("SelectionBox")
selection.Name = "LanderSelection"
selection.Color3 = Color3.fromRGB(255, 240, 120)
selection.LineThickness = 0.08
selection.SurfaceColor3 = Color3.fromRGB(255, 240, 120)
selection.SurfaceTransparency = 0.8
selection.InteractionEnabled = true
selection.AlwaysOnTop = true
selection.Parent = scoreboard
lastLander.Changed:Connect(function()
	selection.Adornee = lastLander.Value
end)

local hopperRing = Adorn(Instance.new("SelectionSphere"), hopper, Color3.fromRGB(120, 180, 255))
hopperRing.LineThickness = 0.06

-- The hopper's gate timer: the arc fills while the gate is open.
local gateGauge = Adorn(Instance.new("CylinderHandleAdornment"), hopper, Color3.fromRGB(120, 255, 160))
gateGauge.Radius = 3
gateGauge.InnerRadius = 2.5
gateGauge.Height = 0.3
gateGauge.Angle = 0
gateGauge.CFrame = CFrame.Angles(math.pi / 2, 0, 0)
gateGauge.AlwaysOnTop = true

local padZone = Adorn(Instance.new("BoxHandleAdornment"), pad, Color3.fromRGB(90, 200, 255))
padZone.Size = PAD_SIZE + Vector3.new(0, 0.2, 0)
padZone.Transparency = 0.75

local landingDot = Adorn(Instance.new("SphereHandleAdornment"), landingMarker, Color3.fromRGB(255, 120, 60))
landingDot.Radius = 0.9
landingDot.AlwaysOnTop = true

-- The launch arrow: a line along the lip's travel direction and a cone tip.
local launchLine = Adorn(Instance.new("LineHandleAdornment"), launchLip, Color3.fromRGB(255, 220, 90))
launchLine.Length = 6
launchLine.Thickness = 4
launchLine.CFrame = CFrame.new(0, 1.5, 0) * CFrame.Angles(0, -math.pi / 2, 0)
launchLine.AlwaysOnTop = true

local launchTip = Adorn(Instance.new("ConeHandleAdornment"), launchLip, Color3.fromRGB(255, 220, 90))
launchTip.Height = 1.6
launchTip.Radius = 0.7
launchTip.Hollow = false
launchTip.CFrame = CFrame.new(6, 1.5, 0) * CFrame.Angles(0, -math.pi / 2, 0)
launchTip.AlwaysOnTop = true

local craneHandles = Adorn(Instance.new("Handles"), craneRoot, Color3.fromRGB(255, 150, 60))
craneHandles.Faces = 63

local sweeperArcs = Adorn(Instance.new("ArcHandles"), sweeperHub, Color3.fromRGB(110, 230, 200))
sweeperArcs.Axes = 7

-- --- blocks ------------------------------------------------------------------

-- Deterministic jitter, so two runs of this park are the same park. Salted by
-- the scoreboard's seed, read back through the value.
local SALT = seed.Value % 1000003
local function Hashed(index: number, lane: number): number
	local value = bit32.bxor(index * 0x9E3779B1, (lane + SALT) * 0x85EBCA77)
	value = bit32.bxor(value, bit32.rshift(value, 15))
	value = (value * 0x2545F491) % 0x100000000
	value = bit32.bxor(value, bit32.rshift(value, 13))
	return (value % 100000) / 100000
end

-- How long a block lives and how often one arrives while the gate is open.
-- The reaper keeps the world bounded; ten seconds is longer than a run takes.
local BLOCK_LIFETIME = 10
local SPAWN_EVERY = 0.45
local GATE_OPEN_SECONDS = 4
local GATE_SHUT_SECONDS = 1.5

type Rider = { Part: Part, Age: number, Landed: boolean }

local riders: { Rider } = {}
local spawned = 0

local function SpawnBlock()
	spawned += 1

	local part = Instance.new("Part")
	part.Name = `Block_{spawned}`
	-- Unanchored is what gives a part a rigid body.
	part.Anchored = false

	local edge = 1.4 + Hashed(spawned, 31) * 1.0
	part.Size = Vector3.new(edge, edge, edge)
	-- Spread across the ramp so blocks do not stack into one column.
	part.Position = SPAWN_AT + Vector3.new(0, 0, (Hashed(spawned, 7) - 0.5) * (RAMP_WIDTH - 3))
	part.Color = Color3.fromRGB(
		140 + Hashed(spawned, 19) * 100,
		70 + Hashed(spawned, 23) * 120,
		55 + Hashed(spawned, 29) * 150
	)
	SetFriction(part, 0.2)
	part.Parent = workspace

	table.insert(riders, { Part = part, Age = 0, Landed = false })
end

-- A block has landed once it is past the lip and resting near the ground.
local function RecordLanding(rider: Rider)
	rider.Landed = true
	local part = rider.Part
	landed.Value += 1
	lastRunSeconds.Value = rider.Age
	lastLanderName.Value = part.Name
	lastColour.Value = part.Color
	lastLanding.Value = Vector3.new(part.Position.X, PAD_CENTRE.Y, part.Position.Z)
	lastLander.Value = part
	if landed.Value == 1 then
		print(`slide: first landing - {part.Name} after {string.format("%.1f", rider.Age)}s at x {string.format("%.1f", part.Position.X)}`)
	end
end

-- One block at load, so the scene simulates from its first tick.
SpawnBlock()

local elapsed = 0
local sinceSpawn = 0
local gateClock = 0

RunService.Heartbeat:Connect(function(deltaTime: number)
	elapsed += deltaTime

	-- The hopper gate: open, then shut, on a fixed cycle the gauge shows.
	gateClock += deltaTime
	local phaseLength = hopperOpen.Value and GATE_OPEN_SECONDS or GATE_SHUT_SECONDS
	if gateClock >= phaseLength then
		gateClock -= phaseLength
		hopperOpen.Value = not hopperOpen.Value
		phaseLength = hopperOpen.Value and GATE_OPEN_SECONDS or GATE_SHUT_SECONDS
	end
	gateGauge.Angle = if hopperOpen.Value then 360 * (1 - gateClock / phaseLength) else 0

	if hopperOpen.Value then
		sinceSpawn += deltaTime
		if sinceSpawn >= SPAWN_EVERY then
			sinceSpawn -= SPAWN_EVERY
			SpawnBlock()
		end
	end

	-- The machines. The crane's pose goes through its CFrameValue, which moves
	-- the root; the sweeper hub is moved directly.
	cranePose.Value = CFrame.new(CRANE_AT + Vector3.new(0, math.sin(elapsed * 0.8) * 1.2, 0)) * CFrame.Angles(0, math.sin(elapsed * 0.35) * 1.1, 0)
	sweeperHub.CFrame = CFrame.new(SWEEPER_AT) * CFrame.Angles(0, -elapsed * 0.7, 0)

	-- Walked backwards, because this removes as it goes.
	for index = #riders, 1, -1 do
		local rider = riders[index]
		rider.Age += deltaTime

		local position = rider.Part.Position
		if not rider.Landed and position.X > LAUNCH_X and position.Y < rider.Part.Size.Y + 0.5 then
			RecordLanding(rider)
		end

		if rider.Age >= BLOCK_LIFETIME then
			local selected = lastLander.Value
			if selected ~= nil and selected:Equals(rider.Part) then
				lastLander.Value = nil
			end
			rider.Part:Destroy()
			table.remove(riders, index)
		end
	end
end)

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "SlideCamera")
eye:SetAttribute("FieldOfView", 60)
eye:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(12, 20, 46), Vector3.new(6, 8, -2)))

print(`slide: {SEGMENTS} segments, a block every {SPAWN_EVERY}s living {BLOCK_LIFETIME}s - all unanchored`)
