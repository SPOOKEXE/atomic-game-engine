--!strict
-- A floor, a spawn pad and things to jump on. The world the character was built
-- for.
--
-- **Every scene this repository shipped before v0.14 was a scene to look at.**
-- The slide runs itself, the mirrors reflect whatever orbits past them, the
-- portals are walked through by a camera on rails. None of them has a floor a
-- person can stand on, and none has anywhere to put a player - so the first
-- character had nowhere to be.
--
-- This one is deliberately dull, and that is the point:
--
--   * a floor wide enough that walking off it takes a while;
--   * a `SpawnLocation`, which is what `scene::FindSpawn` looks for;
--   * steps, because a jump that clears nothing proves nothing;
--   * a wall, because a character that walks through geometry looks exactly
--     like one that does not until it meets some.
--
-- **It is also the local-server demo.** `scripts/demos/run-local-server.sh`
-- hosts this file and connects two clients to it, which is the smallest
-- arrangement that shows a character walking on one screen and moving on
-- another.
--
-- The place around that test floor is a meadow on a clear spring morning: a
-- spiral of slabs climbs the shorter tower, stepping stones cross the lawn, a
-- balance beam runs off the staircase, and a ring of trees and hills closes the
-- horizon. Arena.luau is the other end of the teleport pair, at dusk.
--
-- Features in one frame from the demo camera:
-- - a `SpawnLocation` and anchored scenery a character can climb
-- - SkyboxCompute (Gradient) with a morning sun, AtmosphereProcedural (Earth)
--   and CloudCompute (Cumulus) clouds drifting on Heartbeat wind
-- - FogEffect that softens the hills on the horizon
-- - a demo camera that hands itself to the character once one spawns
--
-- Run it: `client --script Playground.luau`

local FLOOR_SIZE = 240
local FLOOR_THICKNESS = 4

local workspace = game:GetService("Workspace")
local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

-- Sky and sun ---------------------------------------------------------------

-- Mid-morning, so the sun is low enough to throw long shadows off the towers
-- and high enough that the lawn is bright.
Lighting.ClockTime = 9.5
Lighting.GeographicLatitude = 42
Lighting.Brightness = 1.5
Lighting.Ambient = Color3.fromRGB(36, 40, 48)
Lighting.OutdoorAmbient = Color3.fromRGB(78, 88, 108)

local sky = Instance.new("SkyboxCompute")
sky.Name = "MorningSky"
sky.Shader = Enum.SkyboxComputeShader.Gradient
sky.SunSize = 0.04
sky.Seed = 14
sky.Parent = Lighting

local atmosphere = Instance.new("AtmosphereProcedural")
atmosphere.Name = "MorningAir"
atmosphere.Shader = Enum.AtmosphereProceduralShader.Earth
atmosphere.Density = 0.14
atmosphere.Haze = 0.35
atmosphere.Glare = 0.3
atmosphere.Samples = 12
atmosphere.Parent = Lighting

local clouds = Instance.new("CloudCompute")
clouds.Name = "MorningClouds"
clouds.Shader = Enum.CloudComputeShader.Cumulus
clouds.Cover = 0.4
clouds.Density = 0.6
clouds.WindSpeed = 4
clouds.Seed = 9
clouds.Parent = Lighting

local fog = Instance.new("FogEffect")
fog.Name = "MorningHaze"
fog.Color = Color3.fromRGB(176, 198, 222)
fog.Start = 160
fog.End = 900
fog.Parent = Lighting

-- Colours picked so the three kinds of surface are told apart without reading
-- anything: ground, the thing you spawn on, the things you climb.
local GROUND = Color3.new(0.20, 0.36, 0.12)
local PAD = Color3.new(0.15, 0.45, 0.85)
local STEP = Color3.new(0.55, 0.42, 0.28)
local WALL = Color3.new(0.35, 0.35, 0.40)

local function block(name: string, size: Vector3, at: Vector3, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.Position = at
	part.Color = colour

	-- **Anchored, all of it.** Scenery the solver may move is scenery that ends
	-- up somewhere else after a character has leaned on it for a minute, and an
	-- anchored part carries no rigid body at all - so this is a cheaper world as
	-- well as a stiller one.
	part.Anchored = true
	part.Parent = workspace
	return part
end

-- Clear of a baseplate's top face at y = 0: coplanar surfaces do not flicker in
-- this engine, they resolve stably to whichever one the draw order happens to
-- favour. `scripts/demos/zfight-scan.sh` holds the control for that.
local GROUND_LIFT = 0.01

block(
	"Ground",
	Vector3.new(FLOOR_SIZE, FLOOR_THICKNESS, FLOOR_SIZE),
	Vector3.new(0, -FLOOR_THICKNESS / 2 + GROUND_LIFT, 0),
	GROUND
)

-- **A part still *named* `SpawnLocation`, which v0.15 kept working on purpose.**
-- `SpawnLocation` is a class now - `Instance.new("SpawnLocation")` gives one
-- with a `TeamColor`, a `Neutral` flag and an `Enabled` flag - and a plain block
-- wearing the name is read as an enabled, neutral spawn so that every scene
-- written before the class keeps spawning people. `scene::FindSpawn` puts a
-- character on the top face; a world with no spawn at all starts everybody at
-- the origin, which here is inside the floor.
block("SpawnLocation", Vector3.new(12, 1, 12), Vector3.new(0, 0.5, 0), PAD)

-- A staircase of four, each one a little under the jump height, so walking up it
-- works and so does jumping the whole run.
for index = 1, 4 do
	local height = index * 2
	block(
		"Step" .. index,
		Vector3.new(10, height, 6),
		Vector3.new(-24, height / 2, -10 - index * 8),
		STEP
	)
end

-- Two towers far enough apart to be a target rather than a wall.
block("TowerA", Vector3.new(8, 24, 8), Vector3.new(40, 12, 40), WALL)
block("TowerB", Vector3.new(8, 36, 8), Vector3.new(62, 18, 40), WALL)

-- A wall to walk into. **The one piece of geometry here that is a test rather
-- than scenery**: a character controller that replaces horizontal velocity
-- every tick will happily push itself through a thin box if the solver is not
-- given something to solve, and this is where that shows.
block("Wall", Vector3.new(60, 14, 2), Vector3.new(0, 7, 60), WALL)

-- Scenery ---------------------------------------------------------------------
--
-- Everything below keeps clear of the spawn pad at the origin and of the
-- teleport pad `PlaygroundPad.luau` adds at (28, -28).

local STONE = Color3.new(0.62, 0.60, 0.56)
local SLAB = Color3.new(0.80, 0.56, 0.30)
local BARK = Color3.new(0.36, 0.25, 0.16)
local LEAVES = Color3.new(0.22, 0.42, 0.18)

-- The meadow past the floor's edge, a little below it so the two tops never
-- share a plane.
block("Meadow", Vector3.new(1600, 1, 1600), Vector3.new(0, -0.8, 0), Color3.new(0.18, 0.32, 0.11))

-- A spiral of slabs up `TowerA`, two studs a turn step so each is one jump.
-- Eleven slabs reach 22; the tower top is 24.
local TOWER_A = Vector3.new(40, 0, 40)
for index = 1, 11 do
	local angle = math.rad(200 + index * 40)
	local top = index * 2
	block(
		"SpiralSlab" .. index,
		Vector3.new(4, 1, 4),
		TOWER_A + Vector3.new(math.cos(angle) * 9, top - 0.5, math.sin(angle) * 9),
		SLAB
	)
end

-- Stepping stones across the lawn from the spawn toward the wall, low enough
-- to hop along without a run-up.
for index = 1, 7 do
	local x = -6 + math.sin(index * 0.9) * 6
	local height = 1 + (index % 3) * 0.5
	block("SteppingStone" .. index, Vector3.new(4, height, 4), Vector3.new(x, height / 2, 10 + index * 6), STONE)
end

-- A balance beam off the top of the staircase, out to a landing platform.
block("Beam", Vector3.new(1.5, 1, 26), Vector3.new(-24, 7.5, -59), SLAB)
block("Landing", Vector3.new(10, 8, 10), Vector3.new(-24, 4, -76), STONE)

-- Trees in a loose ring around the floor: a trunk and a round canopy each,
-- placed on a fixed golden-angle walk so every run grows the same wood.
for index = 1, 28 do
	local angle = index * 2.39996
	local radius = 92 + (index % 5) * 7
	local at = Vector3.new(math.cos(angle) * radius, 0, math.sin(angle) * radius)
	local height = 7 + (index % 4) * 2
	block("Trunk" .. index, Vector3.new(1.4, height, 1.4), at + Vector3.new(0, height / 2, 0), BARK)
	local crown = block(
		"Canopy" .. index,
		Vector3.new(8, 8, 8) * (0.8 + (index % 3) * 0.2),
		at + Vector3.new(0, height + 2.5, 0),
		LEAVES
	)
	crown.Shape = Enum.PartType.Ball
end

-- Hills on the horizon, sunk so only their crowns show above the meadow.
local HILLS = { { 260, -120, 90 }, { -280, 60, 110 }, { 120, 300, 100 }, { -160, -310, 120 }, { 340, 200, 80 } }
for index, hill in HILLS do
	local mound = block(
		"Hill" .. index,
		Vector3.new(hill[3] * 2, hill[3], hill[3] * 2),
		Vector3.new(hill[1], -hill[3] * 0.25, hill[2]),
		Color3.new(0.30 + index * 0.02, 0.44, 0.24)
	)
	mound.Shape = Enum.PartType.Ball
end

-- The view ------------------------------------------------------------------

-- From behind the spawn, across the lawn to the towers and the wall. The
-- companion hands this camera to the character the moment one exists.
local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "PlaygroundCamera")
eye:SetAttribute("FieldOfView", 62)
eye:SetAttribute("FarPlaneZ", 1500)
eye:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(-14, 16, -30), Vector3.new(30, 8, 40)))

-- Heartbeat: the clouds' wind veers slowly so the sky is never a still frame.
local elapsed = 0
RunService.Heartbeat:Connect(function(deltaTime: number)
	elapsed += math.clamp(deltaTime, 0, 0.1)
	clouds.WindDirection = Vector2.new(math.cos(elapsed * 0.05), math.sin(elapsed * 0.05))
end)
