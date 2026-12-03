--!strict
-- SoftTissue: a part whose surface follows it closely except in the regions
-- its SoftTissueRegion children mark, which lag, sag and jiggle as lumps.
--
--   a ball     a built-in sphere with a loose, heavy belly (high Softness, low
--              Jiggle) and a small firm lump on its side (lower Softness, high
--              Jiggle) that keeps its shape as it wobbles
--   a capsule  a lathed capsule drawing its own EditableMesh, deformed in
--              place: a very soft cap on top and a springy band round its
--              middle
--   a pear     a lathed teardrop, also its own EditableMesh, whose heavy
--              bottom swings as one loose lump
--
-- Every four seconds each part dashes six studs along its track with a hop
-- and stops dead; the lumps run on past the stop, then settle under gravity
-- for the rest of the beat while the part stands still.
--
-- Run with `client --script examples/scripts/SoftTissues.luau`.

local RunService = game:GetService("RunService")

local floor = Instance.new("Part")
floor.Name = "Floor"
floor.Anchored = true
floor.Size = Vector3.new(40, 1, 24)
floor.Position = Vector3.new(0, -0.5, 0)
floor.Color = Color3.fromRGB(105, 110, 120)
floor.Parent = workspace

local function Tissue(part: BasePart): SoftTissue
	local tissue = Instance.new("SoftTissue")
	tissue.Name = part.Name .. "Tissue"
	tissue.Gravity = Vector3.new(0, -40, 0)
	tissue.Recovery = 0.15
	tissue.Stiffness = 0.2
	tissue.Damping = 0.95
	tissue.Parent = part
	return tissue
end

local function Region(tissue: SoftTissue, name: string, center: Vector3, radius: number, softness: number, jiggle: number)
	local region = Instance.new("SoftTissueRegion")
	region.Name = name
	region.Center = center
	region.Radius = radius
	region.Softness = softness
	region.Jiggle = jiggle
	region.Parent = tissue
end

local function Place(part: BasePart, name: string, size: Vector3, color: Color3)
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	part.Size = size
	part.Color = color
	part.Parent = workspace
end

-- The ball.
local ball = Instance.new("MeshPart")
ball.MeshId = "engine.Sphere"
Place(ball, "Ball", Vector3.new(3, 3, 3), Color3.fromRGB(240, 170, 160))
local ballTissue = Tissue(ball)
Region(ballTissue, "Belly", Vector3.new(0, -0.6, 0), 0.9, 1, 0.4)
Region(ballTissue, "Lump", Vector3.new(0.9, 0.5, 0), 0.6, 0.5, 0.8)

-- The capsule: a half circle, a straight side and a half circle, lathed.
local profile = {}
for i = 0, 6 do
	local a = -math.pi / 2 + math.pi / 2 * i / 6
	table.insert(profile, Vector3.new(math.cos(a), -1.5 + math.sin(a), 0))
end
for i = 1, 4 do
	table.insert(profile, Vector3.new(1, -1.5 + 3 * i / 5, 0))
end
for i = 0, 6 do
	local a = math.pi / 2 * i / 6
	table.insert(profile, Vector3.new(math.cos(a), 1.5 + math.sin(a), 0))
end
local capsuleMesh = Instance.new("EditableMesh")
capsuleMesh.Name = "CapsuleMesh"
GeometryService:ApplyTo(GeometryService:Weld(GeometryService:Lathe(profile, 20), 1e-4), capsuleMesh)
local capsule = Instance.new("MeshPart")
capsule.MeshId = capsuleMesh.ContentId
Place(capsule, "Capsule", Vector3.new(2, 5, 2), Color3.fromRGB(150, 200, 120))
capsuleMesh.Parent = capsule
local capsuleTissue = Tissue(capsule)
Region(capsuleTissue, "Cap", Vector3.new(0, 1.8, 0), 1.0, 1, 0.3)
Region(capsuleTissue, "Band", Vector3.new(0, 0, 0), 0.9, 0.6, 0.7)

-- The pear: a teardrop profile, narrow at the top, lathed.
local pearProfile = {}
for i = 0, 12 do
	local a = -math.pi / 2 + math.pi * i / 12
	local y = math.sin(a)
	table.insert(pearProfile, Vector3.new(math.cos(a) * (0.75 - 0.3 * y), y, 0))
end
local pearMesh = Instance.new("EditableMesh")
pearMesh.Name = "PearMesh"
GeometryService:ApplyTo(GeometryService:Weld(GeometryService:Lathe(pearProfile, 20), 1e-4), pearMesh)
local pear = Instance.new("MeshPart")
pear.MeshId = pearMesh.ContentId
Place(pear, "Pear", Vector3.new(3, 3, 3), Color3.fromRGB(140, 160, 230))
pearMesh.Parent = pear
local pearTissue = Tissue(pear)
Region(pearTissue, "Bottom", Vector3.new(0, -0.7, 0), 1.1, 0.9, 0.6)

-- Each part's track: from `start`, six studs along +X and back.
local tracks: { { Part: BasePart, Start: Vector3 } } = {
	{ Part = ball, Start = Vector3.new(-12, 2, -4) },
	{ Part = capsule, Start = Vector3.new(-3, 3, 0) },
	{ Part = pear, Start = Vector3.new(6, 2, 4) },
}

local function Pose(elapsed: number)
	local beat = math.floor(elapsed / 4)
	-- 0.8 seconds of dash, then still for the rest of the beat.
	local s = math.min((elapsed % 4) / 0.8, 1)
	local along = if beat % 2 == 0 then s * 6 else 6 - s * 6
	local hop = math.sin(math.pi * s) * 1.5
	for _, track in tracks do
		track.Part.Position = track.Start + Vector3.new(along, hop, 0)
	end
end
Pose(0)

local elapsed = 0
RunService.Heartbeat:Connect(function(dt: number)
	elapsed += dt
	Pose(elapsed)
end)
