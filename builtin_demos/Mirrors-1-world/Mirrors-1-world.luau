--!strict
-- A hall of mirrors under an open sky: one walled room in which every kind of
-- planar mirror this engine draws is visible from the demo camera at once.
--
-- Features:
--   - four mirror walls, each with its own `SurfaceEffect` grade (night vision,
--     thermal, CCTV, swirl), each on a surface slot of its own;
--   - shadows from 24 bobbing, turning casters onto the floor;
--   - a facing-pane corridor around the camera, whose far pane shows the nested
--     rectangles of mirror-in-mirror recursion;
--   - a cube moving through that corridor on 60 FPS surface cameras, so the
--     deepest level, which samples the previous frame, is seen to update;
--   - a three-mirror chain whose first pane is behind the camera, so the last
--     pane is only reachable three reflections deep (surface visibility);
--   - a flat mirror made of triangle facet cells from the `MirrorFacets` module
--     that `StressMirrors.luau` builds its ball from, laid on one plane so it
--     must reflect like one large pane;
--   - a ring of emissive hue lamps that gives every reflection colour to read, and the only
--     light there is at night, traced onto a polished floor;
--   - two free gates of one wormhole, one at each side of the hall. What goes in at one comes out
--     at the other, so a train of lit blocks goes through the hall in the mirrors and in the gates;
--   - a glass prism and a glass ball, which the mirrors show as well.
--
-- Run with `client --script Mirrors-1-world.luau`.
--
-- A pane is a mirror because a `SurfaceCamera` is parented to it. The engine
-- places that camera every frame from the eye mirrored through the face (see
-- `scene/SurfaceCameras.hpp`), fits its frustum to the pane, and hands out the
-- texture slots, so nothing here names a slot, a field of view or a matrix.
-- A mirror seen in a mirror is resolved same-frame down to
-- `workspace.SurfaceBounces` levels; past that it shows the previous frame.

local RunService = game:GetService("RunService")
local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local MirrorFacets = require((script :: any).MirrorFacets)
local DemoSet = require((script :: any).DemoSet)

-- The room. Everything is placed off these numbers so the walls cannot drift
-- out of agreement with the floor they stand on.
local PLATE = 80
local PLATE_HALF = PLATE / 2
local WALL_HEIGHT = 22
local WALL_THICKNESS = 0.4

-- The wall's inward face lands exactly on the plate's edge, so the floor runs
-- to the glass with no seam of background between them.
local WALL_OFFSET = PLATE_HALF + WALL_THICKNESS / 2

-- Clear of a baseplate's top face at y = 0: coplanar surfaces resolve stably to
-- whichever one the draw order favours. `scripts/demos/zfight-scan.sh` holds
-- the control for that.
local GROUND_LIFT = 0.01

-- How far from the middle the casters wander. Well inside every pane, because
-- a caster clipping through a mirror reads as a broken reflection.
local CASTER_SPREAD = 12

-- Three levels: the length of the chain below, and the depth the automatic
-- rule settles on in a corridor, stated so every frame from the first is drawn
-- at it. `--surface-bounces N` overrides it from outside.
workspace.SurfaceBounces = 3

-- --- sky and light ------------------------------------------------------------

Lighting.ClockTime = 19.4
Lighting.GeographicLatitude = 30
Lighting.Brightness = 1.2
Lighting.Ambient = Color3.fromRGB(10, 11, 18)
Lighting.OutdoorAmbient = Color3.fromRGB(14, 16, 28)
Lighting.RaytraceProfile = Enum.RaytraceProfile.Quality
local bloom = Instance.new("BloomEffect")
bloom.Intensity = 0.12
bloom.Threshold = 1
bloom.Radius = 12
bloom.Parent = Lighting

local sky = Instance.new("SkyboxCompute")
sky.Name = "Mirror Sky"
sky.Shader = Enum.SkyboxComputeShader.Gradient
sky.ZenithColor = Color3.fromRGB(7, 9, 24)
sky.HorizonColor = Color3.fromRGB(70, 48, 86)
sky.GroundColor = Color3.fromRGB(12, 12, 22)
sky.SunSize = 0
sky.Seed = 17
sky.Parent = Lighting

local atmosphere = Instance.new("AtmosphereProcedural")
atmosphere.Name = "Mirror Atmosphere"
atmosphere.Density = 0.06
atmosphere.Haze = 0.2
atmosphere.Glare = 0
atmosphere.Samples = 12
atmosphere.Parent = Lighting

local floor = Instance.new("Part")
floor.Name = "Baseplate"
floor.Anchored = true
floor.Size = Vector3.new(PLATE, 0.5, PLATE)
floor.Position = Vector3.new(0, -0.25 + GROUND_LIFT, 0)
floor.Color = Color3.fromRGB(58, 60, 68)
floor.Parent = workspace

local set = DemoSet.New(workspace)
local POLISHED = set:Finish("Polished", 44, 0)
local BRASS = set:Finish("Brass", 70, 255)
local SATIN = set:Finish("Satin", 140, 0)
floor.MaterialInstance = POLISHED

-- A plain pane made into a mirror by the `SurfaceCamera` parented to it.
-- `Front` is the part's -Z, so `frame` decides which way the pane reflects.
local function mirror(name: string, size: Vector3, frame: CFrame, surfaceSize: Vector3): (Part, SurfaceCamera)
	local pane = Instance.new("Part")
	pane.Name = name
	pane.Anchored = true
	pane.Size = size
	pane.CFrame = frame

	-- White, because the colour multiplies whatever the reflection carries.
	pane.Color = Color3.new(1, 1, 1)

	-- Tall panes would rake the floor with their own shadows and bury the
	-- caster shadows. `CastShadow` takes a part out of the shadow pass only.
	pane.CastShadow = false
	pane.Parent = workspace

	local reflection = Instance.new("SurfaceCamera")
	reflection.Name = "Reflection"
	reflection.SurfaceSize = surfaceSize
	reflection.Face = Enum.NormalId.Front
	reflection.Parent = pane
	return pane, reflection
end

local mirrorCount = 0

-- --- the four walls -----------------------------------------------------------
--
-- Axis-aligned, so each wall picks the face that already points at the origin:
-- `Back` is +Z, `Front` is -Z, `Right` is +X, `Left` is -X. The X walls run the
-- plate's depth and the Z walls overrun by a thickness at each end, so the
-- corners meet flush. Each grade is applied once by the pane that shows it,
-- because the texture holds an ungraded picture; a corridor of reflections
-- between two walls carries both grades without compounding.
local WALLS = {
	{
		Name = "MirrorNorth",
		Position = Vector3.new(0, WALL_HEIGHT / 2, -WALL_OFFSET),
		Size = Vector3.new(PLATE + WALL_THICKNESS * 2, WALL_HEIGHT, WALL_THICKNESS),
		Face = Enum.NormalId.Back,
		Effect = Enum.SurfaceEffect.NightVision,
	},
	{
		Name = "MirrorEast",
		Position = Vector3.new(WALL_OFFSET, WALL_HEIGHT / 2, 0),
		Size = Vector3.new(WALL_THICKNESS, WALL_HEIGHT, PLATE),
		Face = Enum.NormalId.Left,
		Effect = Enum.SurfaceEffect.Thermal,
	},
	{
		Name = "MirrorWest",
		Position = Vector3.new(-WALL_OFFSET, WALL_HEIGHT / 2, 0),
		Size = Vector3.new(WALL_THICKNESS, WALL_HEIGHT, PLATE),
		Face = Enum.NormalId.Right,
		Effect = Enum.SurfaceEffect.Cctv,
	},
	{
		Name = "MirrorSouth",
		Position = Vector3.new(0, WALL_HEIGHT / 2, WALL_OFFSET),
		Size = Vector3.new(PLATE + WALL_THICKNESS * 2, WALL_HEIGHT, WALL_THICKNESS),
		Face = Enum.NormalId.Front,
		Effect = Enum.SurfaceEffect.Swirl,
	},
}

-- Wide rather than square at the same texel count: a wall is four times as
-- wide as it is tall, so a square target would spend half its texels on sky.
local WALL_SURFACE = Vector3.new(2048, 512)

for _, wall in WALLS do
	local _, reflection = mirror(wall.Name, wall.Size, CFrame.new(wall.Position), WALL_SURFACE)
	reflection.Face = wall.Face

	-- The image's own opacity, not the pane's: at 0 the reflection is solid
	-- whatever the pane's `Transparency` is.
	reflection.ImageTransparency = 0

	-- A grade applied where the pane samples its texture, so a graded wall
	-- costs the same to render as a plain one.
	reflection.Effect = wall.Effect
	mirrorCount += 1
end

-- --- the corridor -------------------------------------------------------------
--
-- Two plain panes facing each other along Z with the viewer between them. The
-- near one is behind the camera, so the far one shows a corridor of nested
-- rectangles, one per resolved level. Their cameras refresh at 60 FPS so the
-- moving cube is fresh at every level, including the deepest, which samples
-- the previous frame's completed image.
local CORRIDOR_SIZE = Vector3.new(22, 13, 0.4)
local CORRIDOR_SURFACE = Vector3.new(1024, 640)

local _, farCamera = mirror(
	"CorridorFar",
	CORRIDOR_SIZE,
	CFrame.new(0, CORRIDOR_SIZE.Y / 2 + 0.5, -24) * CFrame.Angles(0, math.rad(180), 0),
	CORRIDOR_SURFACE
)
local _, nearCamera = mirror("CorridorNear", CORRIDOR_SIZE, CFrame.new(0, CORRIDOR_SIZE.Y / 2 + 0.5, 33), CORRIDOR_SURFACE)
farCamera.FPS = 60
nearCamera.FPS = 60
mirrorCount += 2

local cube = Instance.new("Part")
cube.Name = "RecursiveCube"
cube.Anchored = true
cube.Size = Vector3.new(3, 3, 3)
cube.Color = Color3.fromRGB(238, 88, 58)
cube.Parent = workspace

-- --- the chain ----------------------------------------------------------------
--
-- A ray from the eye hits ChainB, bounces to ChainC, then to ChainA. ChainA is
-- behind the viewer's right shoulder and off screen, so it appears only as the
-- third level inside ChainB. Each yaw turns the pane's -Z face onto the bisector
-- of the two legs of that ray, which is the law of reflection laid out by hand.
local CHAIN_SIZE = Vector3.new(12, 9, 0.4)
local CHAIN_SURFACE = Vector3.new(512, 512)
local CHAIN = {
	{ Name = "ChainB", Position = Vector3.new(26, 6, -20), Yaw = 180 },
	{ Name = "ChainC", Position = Vector3.new(34, 6, 0), Yaw = 90 },
	{ Name = "ChainA", Position = Vector3.new(26, 6, 22), Yaw = -20 },
}
for _, link in CHAIN do
	local pane = mirror(link.Name, CHAIN_SIZE, CFrame.new(link.Position) * CFrame.Angles(0, math.rad(link.Yaw), 0), CHAIN_SURFACE)
	pane.Color = Color3.new(0.85, 0.9, 1)
	mirrorCount += 1
end

-- --- the facet net ------------------------------------------------------------
--
-- The mirror ball's construction with no subdivision: the 20 triangle cells of
-- an icosahedron, each turned about its centroid until its outward normal is
-- the net's +Z and set on a grid in the net's plane. Every cell lies on that
-- plane, so together they must reflect exactly like one flat mirror; a cell
-- whose picture is shifted or turned shows which part of the facet
-- construction the mirror path mishandles. Every pane here can see most of the
-- others, and the capture tree for three bounces grows as the cube of the pane
-- count: 80 cells already overflow its 2048 entries from some viewpoints, and
-- an overflow drops every mirror in the frame.
--
-- The net turns towards the viewer and leans forward a little, so the viewer
-- sees the casters and the lamp ring in it rather than the CCTV wall's grey.
local NET_FRAME = CFrame.new(-22, 8, -27) * CFrame.Angles(0, math.rad(33), 0) * CFrame.Angles(math.rad(4), 0, 0)
local NET_SUBDIVISIONS = 0

local facets = MirrorFacets.Build({
	Subdivisions = NET_SUBDIVISIONS,
	Radius = 2.4,
	Shell = 0.25,
	SurfaceSize = Vector3.new(512, 512, 0),
	Colour = Color3.new(0.92, 0.94, 0.96),
	MirrorLimit = 0,
	Parent = workspace,
	MeshParent = ReplicatedStorage,
})

-- A grid wide enough that no turned facet reaches into its neighbour's cell.
local reach = 0
for _, facet in facets do
	for _, corner in facet.Corners do
		reach = math.max(reach, (corner - facet.Centroid).Magnitude)
	end
end
local pitch = reach * 2.02
local columns = math.ceil(math.sqrt(#facets))
local rows = math.ceil(#facets / columns)
for index, facet in facets do
	local column = (index - 1) % columns
	local row = math.floor((index - 1) / columns)
	local at = NET_FRAME:PointToWorldSpace(Vector3.new((column + 0.5 - columns / 2) * pitch, (row + 0.5 - rows / 2) * pitch, 0))
	-- Turned about the centroid: the outer triangle's plane, which passes
	-- through the centroid, lands on the net's plane.
	local turn = CFrame.fromRotationBetweenVectors(facet.Outward, Vector3.zAxis)
	local offset: Vector3 = facet.Local.Position - facet.Centroid
	facet.Part.CFrame = CFrame.new(at) * NET_FRAME.Rotation * turn * CFrame.new(offset) * facet.Local.Rotation
	mirrorCount += 1
end

-- Every pane is drawn: the budget is the pane count, not the default.
workspace.MaxSurfaces = mirrorCount

-- --- the casters --------------------------------------------------------------

-- Deterministic placement: a hash of the index rather than a shared generator,
-- so the scene does not depend on the order things were created in.
local function hashed(index: number, salt: number): number
	local value = bit32.bxor(index * 0x9E3779B1, salt * 0x85EBCA77)
	value = bit32.bxor(value, bit32.rshift(value, 15))
	value = (value * 0x2545F491) % 0x100000000
	value = bit32.bxor(value, bit32.rshift(value, 13))
	return (value % 100000) / 100000
end

local function range(index: number, salt: number, low: number, high: number): number
	return low + hashed(index, salt) * (high - low)
end

type Caster = { Part: Part, Base: Vector3, Phase: number, Rate: number }
local casters: { Caster } = {}

for index = 0, 23 do
	local part = Instance.new("Part")
	part.Name = "Caster"
	part.Anchored = true

	local edge = range(index, 31, 0.8, 2.0)
	part.Size = Vector3.new(edge, edge, edge)
	part.Color = Color3.fromHSV(range(index, 19, 0, 1), range(index, 23, 0.55, 0.9), range(index, 29, 0.7, 1))

	local base = Vector3.new(
		range(index, 3, -CASTER_SPREAD, CASTER_SPREAD),
		range(index, 5, 1.5, 8),
		range(index, 7, -CASTER_SPREAD, CASTER_SPREAD)
	)
	part.Position = base
	part.Parent = workspace

	table.insert(casters, {
		Part = part,
		Base = base,
		Phase = range(index, 11, 0, 6.283185),
		Rate = range(index, 13, 0.4, 1.3),
	})
end

-- --- the hue lamps ------------------------------------------------------------
--
-- A ring of emissive lamps above the room. Every mirror has a bright, ordered
-- band of colour to show, so a reflection that is shifted, flipped or stale is
-- visible by eye.
local LAMPS = 48
local LAMP_RADIUS = 30
local LAMP_HEIGHT = 17

local function hueColour(hue: number): Color3
	local function channel(offset: number): number
		local at = (hue * 6 + offset) % 6
		return math.clamp(math.abs(at - 3) - 1, 0, 1)
	end
	return Color3.new(channel(0), channel(4), channel(2))
end

for index = 1, LAMPS do
	local angle = ((index - 0.5) / LAMPS) * math.pi * 2
	local lamp = Instance.new("Part")
	lamp.Name = "Lamp"
	lamp.Anchored = true
	lamp.CastShadow = false
	lamp.Size = Vector3.new(0.8, 1.2, 2 * math.pi * LAMP_RADIUS / LAMPS - 0.6)
	lamp.CFrame = CFrame.new(Vector3.new(math.cos(angle), 0, math.sin(angle)) * LAMP_RADIUS + Vector3.new(0, LAMP_HEIGHT, 0))
		* CFrame.fromOrientation(0, -angle, 0)
	local colour = hueColour((index - 0.5) / LAMPS)
	lamp.Color = colour
	lamp.EmissiveTint = colour
	lamp.EmissiveStrength = 4
	lamp.Parent = workspace
end

-- --- the gates ----------------------------------------------------------------
--
-- Two mouths of one wormhole that stand free, clear of the corridor and of what the chain needs.
-- Each frame is at the foot of its gate and looks the way you come out.
local GATE, GATE_HEIGHT = 7, 7
local GATE_WEST = CFrame.new(-27, 0, 6) * CFrame.Angles(0, math.rad(-90), 0)
local GATE_EAST = CFrame.new(17, 0, -14) * CFrame.Angles(0, math.rad(110), 0)
for index, gate in { GATE_WEST, GATE_EAST } do
	local glow = if index == 1 then Color3.fromRGB(80, 200, 255) else Color3.fromRGB(255, 130, 60)
	for _, side in { -1, 1 } do
		set:Block("GatePost", Vector3.new(0.8, GATE_HEIGHT + 0.8, 0.8), gate * CFrame.new(side * (GATE / 2 + 0.4), GATE_HEIGHT / 2 + 0.4, 0), Color3.fromRGB(214, 150, 78), BRASS)
		set:Neon("GateLight", Vector3.new(0.14, GATE_HEIGHT, 0.14), gate * CFrame.new(side * (GATE / 2 + 0.07), GATE_HEIGHT / 2, 0.48), glow, 2.5)
		set:Neon("GateLight", Vector3.new(0.14, GATE_HEIGHT, 0.14), gate * CFrame.new(side * (GATE / 2 + 0.07), GATE_HEIGHT / 2, -0.48), glow, 2.5)
	end
	set:Block("GateTop", Vector3.new(GATE, 0.8, 0.8), gate * CFrame.new(0, GATE_HEIGHT + 0.4, 0), Color3.fromRGB(214, 150, 78), BRASS)
end
set:Doorway("Gate", GATE_WEST, GATE_EAST, GATE, GATE_HEIGHT)

-- The train goes from the east gate's way in to where the west gate lets it out, round and round.
-- `GATE_WEST` lets out to its -Z, which is to the middle of the hall.
local TRAIN = 9
local train: { Part } = {}
for index = 1, TRAIN do
	local colour = Color3.fromHSV(index / TRAIN, 0.95, 1)
	local block: Part = set:Neon("TrainBlock", Vector3.new(1.3, 1.3, 1.3), CFrame.new(0, 3, 0), colour, 1.4)
	block.CanCollide = false
	table.insert(train, block)
end
local OUT = GATE_WEST:PointToWorldSpace(Vector3.new(0, 3.4, 0.9))
local OUT_ON = GATE_WEST:PointToWorldSpace(Vector3.new(0, 3.4, -14))
local IN = GATE_EAST:PointToWorldSpace(Vector3.new(0, 3.4, 0.9))
local IN_ON = GATE_EAST:PointToWorldSpace(Vector3.new(0, 3.4, -14))
-- A smooth way from one gate into the other.
local function way(share: number): Vector3
	local left = 1 - share
	return OUT * left ^ 3 + OUT_ON * (3 * left ^ 2 * share) + IN_ON * (3 * left * share ^ 2) + IN * share ^ 3
end

-- --- glass --------------------------------------------------------------------

local clear = set:Glass("Clear", 2)
local ball: Part = set:Ball("GlassBall", 5, Vector3.new(-8.5, 2.6, 17), Color3.fromRGB(226, 246, 255), clear)
ball.CastShadow = false
local prism: Part = set:Block("GlassPrism", Vector3.new(2.2, 6, 2.2), CFrame.new(13.5, 3.4, 12), Color3.fromRGB(255, 214, 226), clear)
prism.CastShadow = false
set:Block("Foot", Vector3.new(3, 0.4, 3), CFrame.new(13.5, 0.2, 12), Color3.fromRGB(40, 42, 50), SATIN)

-- --- the viewer ---------------------------------------------------------------

DemoSet.HandTour(script, (script :: any).DemoTour)

-- The casters bob and turn so the shadows and their reflections move, and the
-- cube crosses the corridor between the casters and the far pane.
local phase = 0
RunService.Heartbeat:Connect(function(deltaTime: number)
	for _, caster in casters do
		caster.Phase += caster.Rate * deltaTime
		caster.Part.Position = caster.Base + Vector3.new(0, math.sin(caster.Phase) * 1.5, 0)
		caster.Part.CFrame *= CFrame.Angles(0, caster.Rate * deltaTime, 0)
	end

	phase += deltaTime
	local x = math.sin(phase * 1.4) * 6
	local z = -17 + math.cos(phase * 0.9) * 4
	cube.CFrame = CFrame.new(x, 2.5, z) * CFrame.Angles(phase * 0.3, phase, 0)

	for index, block in train do
		local at = way((phase / 9 + index / TRAIN) % 1)
		block.CFrame = CFrame.new(at) * CFrame.Angles(0, phase + index, 0)
	end
	prism.CFrame = CFrame.new(13.5, 3.4, 12) * CFrame.Angles(0, phase * 0.5, 0)
end)

print(`mirrors: {mirrorCount} mirrors ({#WALLS} graded walls, a corridor, a chain of {#CHAIN}, {#facets} facets), {#casters} casters`)
