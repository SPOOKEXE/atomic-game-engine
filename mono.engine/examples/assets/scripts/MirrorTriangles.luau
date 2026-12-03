--!strict
-- The mirror ball's facets laid flat: one flat mirror made of triangle cells.
--
-- The cells are built by the `MirrorFacets` module `StressMirrors.luau` uses, so
-- they are the ball's own facets: the same triangles, winding, mesh shapes and
-- frames. Each one is turned about its centroid until its outward normal faces
-- +Z and set on a grid on the plane z = 0, which keeps every facet's rotation in
-- its own plane. Every cell then lies on one plane, so together they must
-- reflect exactly like one large flat mirror, and a cell whose picture is
-- shifted or turned shows which construction the mirror path mishandles. A hue
-- wheel and a checker wall in front of the mirror give the reflection detail to
-- check by eye.
--
-- Run with client --script MirrorTriangles.luau. Set SINGLE to true to draw one
-- large mirror part over the same rectangle instead, for comparing the two.

local SINGLE = false

-- The ball's construction, at a radius that keeps the net about the size of a wall.
local SUBDIVISIONS = 3
local RADIUS = 4
local SHELL = 0.2

-- The net's rectangle on z = 0, centred at CENTRE.
local CENTRE = Vector3.new(0, 13, 0)
local DEPTH = 0.3

local ReplicatedStorage = game:GetService("ReplicatedStorage")
local MirrorFacets = require((script :: any).MirrorFacets)

workspace.SurfaceBounces = 1

-- The demo camera's eye, shared with the test so it can check what each cell reflects.
local EYE = Vector3.new(5, 13, 34)

local function hueColour(hue: number): Color3
	local function channel(offset: number): number
		local at = (hue * 6 + offset) % 6
		return math.clamp(math.abs(at - 3) - 1, 0, 1)
	end
	return Color3.new(channel(0), channel(4), channel(2))
end

-- --- the mirror --------------------------------------------------------------

local GLASS = Color3.new(0.92, 0.94, 0.96)
local SURFACE_SIZE = Vector3.new(1024, 1024, 0)

local facets = MirrorFacets.Build({
	Subdivisions = SUBDIVISIONS,
	Radius = RADIUS,
	Shell = SHELL,
	SurfaceSize = SURFACE_SIZE,
	Colour = GLASS,
	MirrorLimit = if SINGLE then 1 else 0,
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
local width = columns * pitch
local height = rows * pitch

if SINGLE then
	for _, facet in facets do
		facet.Part:Destroy()
	end
	local pane = Instance.new("Part")
	pane.Name = "Mirror"
	pane.Anchored = true
	pane.Size = Vector3.new(width, height, DEPTH)
	pane.CFrame = CFrame.lookAt(CENTRE - Vector3.new(0, 0, DEPTH / 2), CENTRE - Vector3.new(0, 0, DEPTH / 2) + Vector3.zAxis)
	pane.Color = GLASS
	pane.Parent = workspace
	local eye = Instance.new("SurfaceCamera")
	eye.SurfaceSize = SURFACE_SIZE
	eye.Face = Enum.NormalId.Front
	eye.Parent = pane
	workspace.MaxSurfaces = 1
else
	workspace.MaxSurfaces = #facets
	local corner = CENTRE - Vector3.new(width / 2, height / 2, 0)
	for index, facet in facets do
		local column = (index - 1) % columns
		local row = math.floor((index - 1) / columns)
		local at = corner + Vector3.new((column + 0.5) * pitch, (row + 0.5) * pitch, 0)
		-- Turned about the centroid so the outward normal faces +Z: the outer
		-- triangle's plane, which passes through the centroid, lands on z = 0.
		local turn = CFrame.fromRotationBetweenVectors(facet.Outward, Vector3.zAxis)
		local offset: Vector3 = facet.Local.Position - facet.Centroid
		facet.Part.CFrame = CFrame.new(at) * turn * CFrame.new(offset) * facet.Local.Rotation
	end
end

-- --- what it reflects --------------------------------------------------------

local floor = Instance.new("Part")
floor.Name = "Floor"
floor.Anchored = true
floor.Size = Vector3.new(120, 1, 120)
floor.CFrame = CFrame.new(0, -0.49, 20)
floor.Color = Color3.new(0.18, 0.18, 0.2)
floor.Parent = workspace

-- A hue wheel around the space in front of the mirror, above the camera.
local WHEEL_SEGMENTS = 72
local WHEEL_RADIUS = 22
local WHEEL_CENTRE = Vector3.new(0, CENTRE.Y + 12, 24)
for index = 1, WHEEL_SEGMENTS do
	local angle = ((index - 0.5) / WHEEL_SEGMENTS) * math.pi * 2
	local segment = Instance.new("Part")
	segment.Name = `Wheel_{index}`
	segment.Anchored = true
	segment.CastShadow = false
	segment.Size = Vector3.new(1, 3, 2 * math.pi * WHEEL_RADIUS / WHEEL_SEGMENTS + 0.05)
	segment.CFrame = CFrame.new(WHEEL_CENTRE + Vector3.new(math.cos(angle), 0, math.sin(angle)) * WHEEL_RADIUS)
		* CFrame.fromOrientation(0, -angle, 0)
	local colour = hueColour((index - 0.5) / WHEEL_SEGMENTS)
	segment.Color = colour
	segment.EmissiveTint = colour
	segment.EmissiveStrength = 0.6
	segment.Parent = workspace
end

-- A checker wall facing the mirror, behind the camera.
local CHECKS = 16
for column = 0, CHECKS - 1 do
	for row = 0, CHECKS / 2 - 1 do
		local check = Instance.new("Part")
		check.Name = "Check"
		check.Anchored = true
		check.CastShadow = false
		check.Size = Vector3.new(3, 3, 0.5)
		check.CFrame = CFrame.new((column - CHECKS / 2 + 0.5) * 3, row * 3 + 1.5, 52)
		check.Color = if (column + row) % 2 == 0 then Color3.new(0.95, 0.95, 0.95) else Color3.new(0.1, 0.1, 0.12)
		check.Parent = workspace
	end
end

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "StarterPlayerScripts is missing")
local demoCamera = starterPlayerScripts:FindFirstChild("DemoCamera")
assert(demoCamera ~= nil, "DemoCamera is missing")
demoCamera:SetAttribute("Name", "Camera")
demoCamera:SetAttribute("FieldOfView", 50)
demoCamera:SetAttribute("CFrame", CFrame.lookAt(EYE, CENTRE))
