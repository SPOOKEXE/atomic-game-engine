--!strict
-- A rotating glass ball of triangle mirrors over a disco floor.
--
-- The ball is a geodesic ico-sphere: every vertex lies exactly on the sphere and
-- every facet is one triangular mirror cell that shares its three edges with its
-- neighbours, so the shell is closed with no gaps and no overlaps. The floor is a
-- disc of 1x1-stud glowing tiles whose colours ripple outward, which gives every
-- facet a bright, moving picture to reflect.
--
-- Run with client --script StressMirrors.luau, or import it from Studio's example menu.
-- SUBDIVISIONS controls the facet count: 20, 80, 320, then 1,280, each level doubling the
-- facets along every great circle. Three is the most `scene::MAX_SURFACES` mirrors.
-- RADIUS scales the ball.

local SUBDIVISIONS = 3
local RADIUS = 12

-- Zero mirrors every facet. A positive count limits cameras for a smaller stress scene.
local MIRROR_LIMIT = 0

-- The largest texture each mirror renders into. The renderer sizes each capture to
-- the screen area its facet covers, so this is a ceiling rather than the usual size.
local SURFACE_SIZE = Vector3.new(512, 512, 0)

-- How deep each mirror cell reaches towards the centre, in studs.
local SHELL = 0.6

-- How high the ball hangs, measured to its centre, and how fast it turns.
local HEIGHT = RADIUS + 5
local SPIN = 0.35

-- The disco floor: a disc of 1x1-stud tiles centred under the ball.
local FLOOR_RADIUS = 22
local TILE_HEIGHT = 0.2
local BEAT = 0.5

local RunService = game:GetService("RunService")
local ReplicatedStorage = game:GetService("ReplicatedStorage")

-- One level of mirror-in-mirror. Every pane of a ball can see most of the others,
-- so the measured depth would climb at every level and the passes would multiply.
workspace.SurfaceBounces = 1

-- --- the facets --------------------------------------------------------------
--
-- Built by the `MirrorFacets` module this scene shares with
-- `Mirrors-1-world.luau`, so the flat net there is made the same way as these cells.

local MirrorFacets = require((script :: any).MirrorFacets)

local GLASS = Color3.new(0.88, 0.90, 0.94)

local facets, mirrored = MirrorFacets.Build({
	Subdivisions = SUBDIVISIONS,
	Radius = RADIUS,
	Shell = SHELL,
	SurfaceSize = SURFACE_SIZE,
	Colour = GLASS,
	MirrorLimit = MIRROR_LIMIT,
	Parent = workspace,
	MeshParent = ReplicatedStorage,
})

workspace.MaxSurfaces = #facets

type Tile = { Body: MeshPart, Local: CFrame }

local tiles: { Tile } = {}

-- The two lists `BulkMoveTo` takes. The bodies never change; the placements are
-- overwritten in place every frame.
local bodies: { Instance } = {}
local placements: { CFrame } = {}

for _, facet in facets do
	facet.Part.CFrame = CFrame.new(Vector3.new(0, HEIGHT, 0)) * facet.Local
	table.insert(tiles, { Body = facet.Part, Local = facet.Local })
	bodies[#tiles] = facet.Part
	placements[#tiles] = facet.Part.CFrame
end

-- --- the room ----------------------------------------------------------------
--
-- Coloured pillars in a ring and a glowing floor give each facet a recognisable
-- slice of the room, so a facet showing the wrong slice is visible by eye.

-- Clear of a baseplate's top face at y = 0, so the two never share a plane.
local GROUND_LIFT = 0.01

local floor = Instance.new("Part")
floor.Name = "Floor"
floor.Anchored = true
floor.Size = Vector3.new(160, 1, 160)
floor.CFrame = CFrame.new(Vector3.new(0, -0.5 + GROUND_LIFT, 0))
floor.Color = Color3.new(0.16, 0.17, 0.20)
floor.Parent = workspace

-- Walls and a ceiling close the room, so every facet reflects lit geometry
-- rather than the black void a room with no sky would show.
local ROOM = 80
local ROOF = 60
local WALL = Color3.fromRGB(38, 30, 62)
for index, place in
	{
		{ Vector3.new(0, ROOF + 0.5, 0), Vector3.new(ROOM * 2, 1, ROOM * 2) },
		{ Vector3.new(ROOM + 0.5, ROOF / 2, 0), Vector3.new(1, ROOF, ROOM * 2) },
		{ Vector3.new(-ROOM - 0.5, ROOF / 2, 0), Vector3.new(1, ROOF, ROOM * 2) },
		{ Vector3.new(0, ROOF / 2, ROOM + 0.5), Vector3.new(ROOM * 2, ROOF, 1) },
		{ Vector3.new(0, ROOF / 2, -ROOM - 0.5), Vector3.new(ROOM * 2, ROOF, 1) },
	}
do
	local wall = Instance.new("Part")
	wall.Name = `Wall_{index}`
	wall.Anchored = true
	wall.Size = place[2]
	wall.CFrame = CFrame.new(place[1])
	wall.Color = WALL
	wall.CastShadow = false
	wall.Parent = workspace
end

local PILLARS = 10
for index = 1, PILLARS do
	local angle = (index / PILLARS) * math.pi * 2
	local pillar = Instance.new("Part")
	pillar.Name = `Pillar_{index}`
	pillar.Anchored = true
	pillar.Size = Vector3.new(3, 6 + index * 1.6, 3)
	pillar.CFrame = CFrame.new(Vector3.new(math.cos(angle) * 42, (6 + index * 1.6) / 2, math.sin(angle) * 42))
	pillar.Color = Color3.new(0.15 + index * 0.08, 0.85 - index * 0.06, 0.35 + index * 0.05)
	pillar.Parent = workspace
end

-- A hue wheel overhead: a ring of glowing segments whose hue runs once around
-- the full circle. Its reflection shows how direction changes from facet to
-- facet, so a facet showing the wrong hue, a jump or a reversed order stands out.
local WHEEL_SEGMENTS = 96
local WHEEL_RADIUS = 26
local WHEEL_HEIGHT = HEIGHT + 18

-- Fully saturated colour at `hue` turns around the wheel, 0 to 1.
local function hueColour(hue: number): Color3
	local function channel(offset: number): number
		local at = (hue * 6 + offset) % 6
		return math.clamp(math.abs(at - 3) - 1, 0, 1)
	end
	return Color3.new(channel(0), channel(4), channel(2))
end

for index = 1, WHEEL_SEGMENTS do
	local angle = ((index - 0.5) / WHEEL_SEGMENTS) * math.pi * 2
	local segment = Instance.new("Part")
	segment.Name = `Wheel_{index}`
	segment.Anchored = true
	segment.CanCollide = false
	segment.CastShadow = false
	segment.Size = Vector3.new(1.5, 1.5, 2 * math.pi * WHEEL_RADIUS / WHEEL_SEGMENTS + 0.05)
	segment.CFrame = CFrame.new(Vector3.new(math.cos(angle) * WHEEL_RADIUS, WHEEL_HEIGHT, math.sin(angle) * WHEEL_RADIUS))
		* CFrame.fromOrientation(0, -angle, 0)
	local colour = hueColour((index - 0.5) / WHEEL_SEGMENTS)
	segment.Color = colour
	segment.EmissiveTint = colour
	segment.EmissiveStrength = 1
	segment.Parent = workspace
end

-- --- the disco floor ---------------------------------------------------------
--
-- Every tile shows the palette colour for its ring and the current beat, so the
-- colours ripple outward from under the ball. The tiles are kept nearest-first,
-- and each frame repaints the next slice of that list, so one beat's repaint is
-- spread over the beat instead of rewriting every tile on one frame.

local PALETTE = {
	Color3.fromRGB(255, 40, 120),
	Color3.fromRGB(255, 150, 20),
	Color3.fromRGB(250, 240, 40),
	Color3.fromRGB(40, 240, 90),
	Color3.fromRGB(30, 200, 255),
	Color3.fromRGB(120, 60, 255),
}

type DiscoTile = { Body: Part, Ring: number, Distance: number }

local disco: { DiscoTile } = {}
local floorTop = GROUND_LIFT
for x = -FLOOR_RADIUS, FLOOR_RADIUS - 1 do
	for z = -FLOOR_RADIUS, FLOOR_RADIUS - 1 do
		local centreX, centreZ = x + 0.5, z + 0.5
		local distance = math.sqrt(centreX * centreX + centreZ * centreZ)
		if distance <= FLOOR_RADIUS then
			local tile = Instance.new("Part")
			tile.Name = "DiscoTile"
			tile.Anchored = true
			tile.Size = Vector3.new(1, TILE_HEIGHT, 1)
			tile.CFrame = CFrame.new(Vector3.new(centreX, floorTop + TILE_HEIGHT / 2, centreZ))
			tile.EmissiveStrength = 0.35
			tile.Parent = workspace
			table.insert(disco, { Body = tile, Ring = math.floor(distance / 2), Distance = distance })
		end
	end
end

table.sort(disco, function(left: DiscoTile, right: DiscoTile): boolean
	return left.Distance < right.Distance
end)

-- The glow is tinted with the tile's colour; an untinted glow is white.
local function paint(tile: DiscoTile, beat: number)
	local colour = PALETTE[(tile.Ring - beat) % #PALETTE + 1]
	tile.Body.Color = colour
	tile.Body.EmissiveTint = colour
end

for _, tile in disco do
	paint(tile, 0)
end

print(
	string.format(
		"stressmirrors: %d facets at subdivision %d, %d of them mirrors, %d disco tiles",
		#facets,
		SUBDIVISIONS,
		mirrored,
		#disco
	)
)

-- --- the camera --------------------------------------------------------------
--
-- Inside the pillar ring and a little below the ball's middle, so most facets
-- in view face down far enough to show the disco floor.

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "StarterPlayerScripts is missing")
local demoCamera = starterPlayerScripts:FindFirstChild("DemoCamera")
assert(demoCamera ~= nil, "DemoCamera is missing")
demoCamera:SetAttribute("Name", "Camera")
demoCamera:SetAttribute("FieldOfView", 60)
demoCamera:SetAttribute("FarPlaneZ", 600)
demoCamera:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, HEIGHT - 3, 44), Vector3.new(0, HEIGHT - 4, 0)))

-- --- the turn ----------------------------------------------------------------
--
-- The ball turns so each facet sweeps through the whole room: a reflection
-- placed wrongly slides the wrong way, and a facet that is not reflecting stays
-- the same colour while its neighbours change.

local elapsed = 0
local painted = 0
local paintedBeat = 0

RunService.Heartbeat:Connect(function(delta: number)
	elapsed += delta

	local ball = CFrame.new(Vector3.new(0, HEIGHT, 0)) * CFrame.fromOrientation(0, elapsed * SPIN, elapsed * SPIN * 0.4)

	for at, tile in tiles do
		placements[at] = ball * tile.Local
	end

	-- One call moves every facet; a per-facet `CFrame =` crosses the language
	-- boundary once per facet.
	workspace:BulkMoveTo(bodies, placements)

	-- Repaint up to where this beat's ripple has reached, first finishing the
	-- previous beat's ripple if a new beat has started.
	local beat = math.floor(elapsed / BEAT)
	if beat ~= paintedBeat then
		for at = painted + 1, #disco do
			paint(disco[at], paintedBeat)
		end
		painted = 0
		paintedBeat = beat
	end
	local reached = math.floor((elapsed / BEAT - beat) * #disco)
	for at = painted + 1, reached do
		paint(disco[at], beat)
	end
	painted = math.max(painted, reached)
end)
