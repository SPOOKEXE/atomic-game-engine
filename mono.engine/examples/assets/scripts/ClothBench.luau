--!strict
-- A plain cloth test bench: small stations on one floor, each showing one
-- thing cloth must do well, without the harbour yard's scenery.
--
--   lengths   three sheets of one width and three lengths (3, 6 and 10)
--             dropped across three bars, so each wraps and hangs its own
--             way; put back and dropped again every eight seconds
--   glide     a flat sheet held by its four corners over a ball: the corners
--             pull it down over the ball, then turn round it together, rising
--             and falling in a spiral without end, so the cloth slides over
--             the ball's surface
--   rubbing   a strip over a bar, its ends held below on either side and
--             worked up and down in turn, so it saws back and forth over the
--             bar
--   net       a sheet held along its sides and top between two posts, a ball
--             fired through it every five seconds, slow (15 studs a second,
--             under its radius a frame) and fast (80) in turn; the links it
--             stretches past TearStretch tear, and it is put back
--   metal     a heavy, unstretching sheet (MeshCloth, Metal material) and a
--             light silk one dropped over two balls side by side, to compare
--             how weight and stiffness drape
--   soft ball a soft ball (MeshSoftBody) in a cloth cover sewn at its poles,
--             thrown up with a spin every ten seconds; it bounces, the soft
--             body wobbles and the cover flaps and settles round it
--   spinner   eight thin strips round a ball's middle, each with a heavy
--             patch sewn to its end, hang still, then the ball spins up to
--             two turns a second and they fly out, and it slows again: seen
--             from above, how far the strips stretch when flung
----   turntable a post spun at two turns a second, reversing every two
--             seconds, with a skirt (a MeshCloth cone pinned at its waist)
--             and a fringe of sixteen ClothStrands on a ring below it; every
--             four seconds the inertia block changes: the post's turn carried
--             (a speed limit near 0), limited to 2 studs a second at the
--             hem, or felt in full, each with CentrifugalScale 0 and 1
--   fringe    twenty ClothStrands hanging from a hem round a capsule leg (a
--             DeformCollider) that swings from the hip; the threads meet the
--             leg as segments, so none ends inside it
--
-- Run with `client --script examples/scripts/ClothBench.luau`. `VIEW` picks
-- the camera: "overview" or a station's name. `SHOW_PARTICLES` draws every
-- simulated particle as a sphere of the size it collides at (white free, red
-- pinned, yellow touching), so clipping between them shows.

local VIEW = "overview"
local SHOW_PARTICLES = true

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

Lighting.ClockTime = 14
Lighting.Brightness = 2
Lighting.OutdoorAmbient = Color3.fromRGB(110, 115, 125)

local GREY = Color3.fromRGB(70, 72, 78)
local IRON = Color3.fromRGB(46, 48, 54)

local function Block(name: string, position: Vector3, size: Vector3, color: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.Position = position
	part.Color = color
	part.Parent = workspace
	return part
end

-- A handle a lattice is anchored to: moved by the heartbeat, never collided with.
local function Handle(name: string, at: Vector3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	part.Size = Vector3.new(0.3, 0.3, 0.3)
	part.Position = at
	part.Color = IRON
	part.Parent = workspace
	return part
end

local function Ball(name: string, position: Vector3, size: number, color: Color3): MeshPart
	local ball = Instance.new("MeshPart")
	ball.Name = name
	ball.MeshId = "engine.Sphere"
	ball.CollisionShape = Enum.ShapeKind.Sphere
	ball.Anchored = true
	ball.Size = Vector3.new(size, size, size)
	ball.Position = position
	ball.Color = color
	ball.Parent = workspace
	return ball
end

local function Group(name: string): ClothGroup
	local group = Instance.new("ClothGroup")
	group.Name = name
	-- Links as well as particles meet the bars and balls.
	group.CollisionMode = Enum.ClothCollisionMode.Edge
	group.ShowParticles = SHOW_PARTICLES
	group.Parent = workspace
	return group
end

-- A sheet built in its own XY plane at `at`; turned by -90 degrees about X
-- it lies flat, Width along X and Height along Z.
local function Lattice(group: Instance, name: string, at: CFrame, size: Vector2, cells: Vector2, color: Color3): ClothLattice
	local lattice = Instance.new("ClothLattice")
	lattice.Name = name
	lattice.CFrame = at
	lattice.Width = size.X
	lattice.Height = size.Y
	lattice.Columns = cells.X
	lattice.Rows = cells.Y
	lattice.Color = color
	lattice.Parent = group
	return lattice
end

local function Corner(lattice: ClothLattice, column: number, row: number, target: Instance)
	local anchor = Instance.new("ClothAnchor")
	anchor.Region = Enum.ClothAnchorRegion.Point
	anchor.Column = column
	anchor.Row = row
	anchor.Target = target
	anchor.Parent = lattice
end

local function Edge(lattice: ClothLattice, edge: Enum.ClothEdge, target: Instance)
	local anchor = Instance.new("ClothAnchor")
	anchor.Edge = edge
	anchor.Target = target
	anchor.Parent = lattice
end

local FLAT = CFrame.Angles(-math.pi / 2, 0, 0)

Block("Floor", Vector3.new(0, -0.5, 0), Vector3.new(96, 1, 40), GREY)

-- Lengths: three bars along X, a sheet 4 wide across each.
local LENGTHS = Vector3.new(-30, 0, 0)
local lengthsGroup = Group("Lengths")
lengthsGroup.SelfCollision = true
lengthsGroup.Thickness = 0.06
lengthsGroup.Substeps = 6
local sheets: { ClothLattice } = {}
local SHEET_COLOURS = { Color3.fromRGB(230, 120, 90), Color3.fromRGB(120, 200, 110), Color3.fromRGB(150, 120, 230) }
for k, length in { 3, 6, 10 } do
	local z = LENGTHS.Z + (k - 2) * 12
	local bar = Instance.new("MeshPart")
	bar.Name = `Bar{length}`
	bar.MeshId = "engine.Cylinder"
	bar.CollisionShape = Enum.ShapeKind.Cylinder
	bar.Anchored = true
	bar.Size = Vector3.new(2, 6, 2)
	bar.CFrame = CFrame.new(LENGTHS.X, 7, z) * CFrame.Angles(0, 0, math.pi / 2)
	bar.Color = Color3.fromRGB(200, 170, 120)
	bar.Parent = workspace
	for side = -1, 1, 2 do
		Block(`Bar{length}Leg{side}`, Vector3.new(LENGTHS.X + side * 3.2, 3.5, z), Vector3.new(0.3, 7, 0.3), IRON)
	end
	-- Laid across the bar (its length along Z), a little above it.
	local cells = math.max(math.floor(length * 4), 8)
	local sheet = Lattice(lengthsGroup, `Sheet{length}`, CFrame.new(LENGTHS.X, 9, z) * FLAT, Vector2.new(4, length), Vector2.new(16, cells), SHEET_COLOURS[k])
	sheet.Rigidity = 0.08
	table.insert(sheets, sheet)
end

-- Glide: a sheet whose corners carry it down onto a ball and round it.
local GLIDE = Vector3.new(-8, 0, 0)
local GLIDE_BALL = GLIDE + Vector3.new(0, 3, 0)
Ball("GlideBall", GLIDE_BALL, 4, Color3.fromRGB(230, 200, 90))
local glideGroup = Group("Glide")
glideGroup.Friction = 0.05
glideGroup.SelfCollision = true
glideGroup.Thickness = 0.06
glideGroup.Substeps = 8
glideGroup.Iterations = 3
local GLIDE_SIZE, GLIDE_CELLS = 7, 24
local glide = Lattice(glideGroup, "GlideSheet", CFrame.new(GLIDE + Vector3.new(0, 8, 0)) * FLAT, Vector2.new(GLIDE_SIZE, GLIDE_SIZE), Vector2.new(GLIDE_CELLS, GLIDE_CELLS), Color3.fromRGB(90, 170, 230))
glide.Rigidity = 0.05
glide.Elasticity = 0.05
local glideCorners: { Part } = {}
for c = 1, 4 do
	local handle = Handle(`GlideCorner{c}`, GLIDE + Vector3.new(0, 8, 0))
	table.insert(glideCorners, handle)
	Corner(glide, if c % 2 == 1 then 0 else GLIDE_CELLS - 1, if c <= 2 then 0 else GLIDE_CELLS - 1, handle)
end
-- Corner `c` at `t` seconds: the square (half side `h`) starts flat over
-- the ball and is pulled down round it over three seconds; from then on the
-- corners turn round the ball together, a turn every six seconds, while
-- they rise and fall 2.5 studs every eight.
local function GlideCorner(c: number, t: number): Vector3
	local h = GLIDE_SIZE / 2 * 0.8
	local x = if c % 2 == 1 then -h else h
	local z = if c <= 2 then h else -h
	local down = math.clamp(t / 3, 0, 1)
	local eased = 0.5 - 0.5 * math.cos(down * math.pi)
	local after = math.max(t - 3, 0)
	local spin = CFrame.Angles(0, after * 2 * math.pi / 6, 0)
	local rise = 1.25 - 1.25 * math.cos(after * 2 * math.pi / 8)
	return GLIDE_BALL + spin:VectorToWorldSpace(Vector3.new(x, 0, z)) + Vector3.new(0, 5 - 6 * eased + rise, 0)
end

-- Rubbing: a strip over a bar, its two ends held below either side.
local RUB = Vector3.new(-8, 0, -14)
local RUB_BAR = RUB + Vector3.new(0, 9, 0)
local RUB_RADIUS = 1.25
local rubBar = Instance.new("MeshPart")
rubBar.Name = "RubBar"
rubBar.MeshId = "engine.Cylinder"
rubBar.CollisionShape = Enum.ShapeKind.Cylinder
rubBar.Anchored = true
rubBar.Size = Vector3.new(RUB_RADIUS * 2, 6, RUB_RADIUS * 2)
rubBar.CFrame = CFrame.new(RUB_BAR) * CFrame.Angles(0, 0, math.pi / 2)
rubBar.Color = Color3.fromRGB(200, 170, 120)
rubBar.Parent = workspace
for side = -1, 1, 2 do
	Block(`RubLeg{side}`, RUB + Vector3.new(side * 3.2, 4.5, 0), Vector3.new(0.3, 9, 0.3), IRON)
end
local rubGroup = Group("Rubbing")
rubGroup.Substeps = 16
rubGroup.Iterations = 2
rubGroup.Thickness = 0.06
rubGroup.CollisionMode = Enum.ClothCollisionMode.Point
-- Laid flat over the bar, across it (its length along Z).
local RUB_LENGTH = 14
local rub = Lattice(rubGroup, "RubStrip", CFrame.new(RUB_BAR + Vector3.new(0, RUB_RADIUS + 0.2, 0)) * FLAT, Vector2.new(2.5, RUB_LENGTH), Vector2.new(10, 56), Color3.fromRGB(230, 150, 60))
rub.Rigidity = 0.05
rub.Elasticity = 0.03
-- The ends hang this far below the bar's centre, a little slack.
local RUB_DROP = (RUB_LENGTH - math.pi * RUB_RADIUS) / 2 - 0.4
local rubEnds: { Part } = {}
for k, edge in { Enum.ClothEdge.Top, Enum.ClothEdge.Bottom } do
	local side = if k == 1 then -1 else 1
	local handle = Handle(`RubHand{k}`, RUB_BAR + Vector3.new(0, 0, side * (RUB_RADIUS + 0.1)))
	handle.Size = Vector3.new(2.7, 0.3, 0.3)
	table.insert(rubEnds, handle)
	local anchor = Instance.new("ClothAnchor")
	anchor.Edge = edge
	anchor.Target = handle
	anchor.Parent = rub
end
-- Where end `k` is at `t`: from the strip's flat ends down to its drop over
-- two seconds, then up and down 2 studs in turn, a stroke a second.
local function RubEnd(k: number, t: number): Vector3
	local side = if k == 1 then -1 else 1
	local settle = math.clamp(t / 2, 0, 1)
	local stroke = math.sin(math.max(t - 2, 0) * 2 * math.pi) * 2 * (if k == 1 then 1 else -1)
	local flat = RUB_BAR + Vector3.new(0, RUB_RADIUS + 0.2, side * RUB_LENGTH / 2)
	local hung = RUB_BAR + Vector3.new(0, -RUB_DROP + stroke, side * (RUB_RADIUS + 0.1))
	return flat:Lerp(hung, settle)
end

-- Net: a sheet between two posts, fired through.
local NET = Vector3.new(12, 0, 0)
local NET_CENTRE = NET + Vector3.new(0, 4, 0)
local leftPost = Block("NetPostLeft", NET + Vector3.new(-4.25, 3.75, 0), Vector3.new(0.5, 7.5, 0.5), IRON)
local rightPost = Block("NetPostRight", NET + Vector3.new(4.25, 3.75, 0), Vector3.new(0.5, 7.5, 0.5), IRON)
local netTop = Block("NetBar", NET + Vector3.new(0, 7.25, 0), Vector3.new(9, 0.3, 0.3), IRON)
netTop.CanCollide = false
local netGroup = Group("Net")
netGroup.CollideWithParts = true
netGroup.Substeps = 12
netGroup.Iterations = 4
netGroup.Thickness = 0.05
local net = Lattice(netGroup, "Net", CFrame.new(NET_CENTRE), Vector2.new(8, 6), Vector2.new(32, 24), Color3.fromRGB(235, 235, 225))
net.TearStretch = 1.35
net.Elasticity = 0.15
net.Rigidity = 0.02
Edge(net, Enum.ClothEdge.Left, leftPost)
Edge(net, Enum.ClothEdge.Right, rightPost)
Edge(net, Enum.ClothEdge.Top, netTop)
local SHOT_SPEEDS, SHOT_PERIOD, SHOT_FROM = { 15, 80 }, 5, 18
local shots = 0
local shot = Ball("Shot", NET_CENTRE + Vector3.new(0, 0, SHOT_FROM), 1.6, Color3.fromRGB(200, 40, 40))

-- Metal and silk: the same sheet, heavy and stiff to stretch, then light.
local METAL = Vector3.new(32, 0, 0)
local function Drape(name: string, at: Vector3, color: Color3, mass: number, rigidity: number, material: Enum.Material): (MeshCloth, MeshPart)
	local ball = Ball(`{name}Ball`, at + Vector3.new(0, 2.5, 0), 4, Color3.fromRGB(200, 40, 50))
	local plane = Instance.new("MeshPart")
	plane.Name = name
	plane.MeshId = "engine.Plane"
	plane.Anchored = true
	plane.CanCollide = false
	plane.Size = Vector3.new(7, 0.1, 7)
	plane.CFrame = CFrame.new(at + Vector3.new(0, 6, 0))
	plane.Color = color
	plane.Material = material
	plane.Parent = workspace
	local cloth = Instance.new("MeshCloth")
	cloth.Name = `{name}Cloth`
	cloth.Resolution = 4
	cloth.Body = ball
	cloth.Mass = mass
	cloth.Elasticity = 0
	cloth.Rigidity = rigidity
	cloth.Friction = 0.6
	cloth.Thickness = 0.06
	cloth.SelfCollision = true
	cloth.Substeps = 8
	cloth.Iterations = 4
	cloth.CollisionMode = Enum.ClothCollisionMode.Edge
	cloth.ShowParticles = SHOW_PARTICLES
	cloth.Parent = plane
	return cloth, ball
end
local metalCloth, metalBall = Drape("Metal", METAL + Vector3.new(-4.5, 0, 0), Color3.fromRGB(200, 200, 205), 6, 0.04, Enum.Material.Metal)
local silkCloth, silkBall = Drape("Silk", METAL + Vector3.new(4.5, 0, 0), Color3.fromRGB(230, 90, 150), 0.3, 0.02, Enum.Material.SmoothPlastic)

-- Soft ball: a ball that is soft and loose (it falls and bounces), in a
-- cover a little larger than it, sewn to it at its poles.
local SOFT = Vector3.new(32, 0, -14)
local SOFT_SIZE = 3
local soft = Instance.new("MeshPart")
soft.Name = "SoftBall"
soft.MeshId = "engine.Sphere"
soft.CollisionShape = Enum.ShapeKind.Sphere
soft.Anchored = false
soft.Size = Vector3.new(SOFT_SIZE, SOFT_SIZE, SOFT_SIZE)
soft.Position = SOFT + Vector3.new(0, SOFT_SIZE / 2 + 0.05, 0)
soft.Color = Color3.fromRGB(240, 200, 60)
soft.CustomPhysicalProperties = true
soft.Elasticity = 0.6
soft.Parent = workspace
local softBody = Instance.new("MeshSoftBody")
softBody.Name = "SoftBallBody"
softBody.Parent = soft
local cover = Instance.new("MeshPart")
cover.Name = "SoftCover"
cover.MeshId = "engine.Sphere"
cover.Anchored = true
cover.CanCollide = false
cover.Size = Vector3.new(SOFT_SIZE, SOFT_SIZE, SOFT_SIZE) * 1.06
cover.CFrame = soft.CFrame
cover.Color = Color3.fromRGB(60, 120, 220)
cover.Parent = workspace
local coverCloth = Instance.new("MeshCloth")
coverCloth.Name = "SoftCoverCloth"
coverCloth.Resolution = 1
coverCloth.Body = soft
coverCloth.Thickness = 0.05
coverCloth.Friction = 0.5
coverCloth.SelfCollision = true
coverCloth.Substeps = 8
coverCloth.ShowParticles = SHOW_PARTICLES
coverCloth.Parent = cover
for k, pole in { 1, -1 } do
	local pin = Instance.new("ClothPin")
	pin.Name = `CoverPin{k}`
	pin.Center = Vector3.new(0, pole * SOFT_SIZE * 1.06 / 2, 0)
	pin.Radius = 0.35
	pin.Parent = coverCloth
end
local THROW_PERIOD = 10

-- Spinner: a ball on a post, eight strips round its middle with weights.
local SPIN = Vector3.new(-20, 0, 13)
local SPIN_CENTRE = SPIN + Vector3.new(0, 8, 0)
local SPIN_RADIUS, STRIP_LENGTH, STRIP_WIDTH = 1, 4, 0.5
Block("SpinPost", SPIN + Vector3.new(0, 3.5, 0), Vector3.new(0.4, 7, 0.4), IRON)
local spinBall = Ball("SpinBall", SPIN_CENTRE, SPIN_RADIUS * 2, Color3.fromRGB(90, 200, 160))
local spinGroup = Group("Spinner")
spinGroup.Substeps = 10
spinGroup.Iterations = 2
spinGroup.Thickness = 0.04
local strips: { ClothLattice } = {}
for k = 0, 7 do
	local turn = CFrame.Angles(0, k * math.pi / 4, 0)
	local out = turn:VectorToWorldSpace(Vector3.new(0, 0, -1))
	-- Built flat and pointing out: its rows run from the ball outward.
	local strip = Lattice(spinGroup, `Strip{k}`, CFrame.new(SPIN_CENTRE + out * (SPIN_RADIUS + STRIP_LENGTH / 2)) * turn * FLAT, Vector2.new(STRIP_WIDTH, STRIP_LENGTH), Vector2.new(3, 20), Color3.fromRGB(110, 220, 240))
	strip.Mass = 0.08
	strip.Elasticity = 0.05
	strip.Rigidity = 0.05
	Edge(strip, Enum.ClothEdge.Bottom, spinBall)
	local weight = Lattice(spinGroup, `Weight{k}`, CFrame.new(SPIN_CENTRE + out * (SPIN_RADIUS + STRIP_LENGTH + 0.35)) * turn * FLAT, Vector2.new(STRIP_WIDTH, 0.6), Vector2.new(3, 3), Color3.fromRGB(220, 50, 50))
	weight.Mass = 0.6
	weight.Elasticity = 0
	local seam = Instance.new("ClothSeam")
	seam.LatticeA = strip
	seam.EdgeA = Enum.ClothEdge.Top
	seam.LatticeB = weight
	seam.EdgeB = Enum.ClothEdge.Bottom
	seam.CloseGap = true
	seam.Parent = spinGroup
	table.insert(strips, strip)
end
-- Turns a second at time `t`: still for 3 s, up to two over 3 s, held 6 s,
-- down over 3 s, a 15 second cycle.
local SPIN_TOP = 2
local function SpinRate(t: number): number
	local c = t % 15
	if c < 3 then
		return 0
	elseif c < 6 then
		return SPIN_TOP * (c - 3) / 3
	elseif c < 12 then
		return SPIN_TOP
	end
	return SPIN_TOP * (15 - c) / 3
end
local spinAngle = 0

-- Turntable: a post spun at two turns a second, reversing every two
-- seconds, a skirt round its top and a fringe of strands on a ring below.
local TURN = Vector3.new(2, 0, 14)
local TURN_RATE = 2
local SKIRT_RADIUS, SKIRT_LENGTH = 1, 2.5
local FRINGE_RING, FRINGE_LENGTH, FRINGE_COUNT = 0.8, 1.6, 16
local turnPost = Instance.new("MeshPart")
turnPost.Name = "TurnPost"
turnPost.MeshId = "engine.Cylinder"
turnPost.CollisionShape = Enum.ShapeKind.Cylinder
turnPost.Anchored = true
turnPost.Size = Vector3.new(0.5, 7.5, 0.5)
turnPost.Position = TURN + Vector3.new(0, 3.75, 0)
turnPost.Color = IRON
turnPost.Parent = workspace
-- The skirt: a cone lathed from its hem up to its waist, pinned at the
-- waist. Its hem is wider than its waist, so it can flare as a skirt does;
-- a straight tube would have to stretch to open.
local SKIRT_HEM = 1.8
local skirtProfile = {}
for row = 10, 0, -1 do
	local along = row / 10
	table.insert(skirtProfile, Vector3.new(SKIRT_RADIUS + (SKIRT_HEM - SKIRT_RADIUS) * along, SKIRT_LENGTH / 2 - SKIRT_LENGTH * along, 0))
end
local skirtMesh = Instance.new("EditableMesh")
skirtMesh.Name = "SkirtMesh"
GeometryService:ApplyTo(GeometryService:Weld(GeometryService:Lathe(skirtProfile, 24), 1e-4), skirtMesh)
local skirt = Instance.new("MeshPart")
skirt.Name = "Skirt"
skirt.Anchored = true
skirt.CanCollide = false
skirt.MeshId = skirtMesh.ContentId
skirt.Size = Vector3.new(SKIRT_HEM * 2, SKIRT_LENGTH, SKIRT_HEM * 2)
skirt.Color = Color3.fromRGB(220, 90, 120)
skirt.Parent = workspace
skirtMesh.Parent = skirt
local SKIRT_CENTRE = TURN + Vector3.new(0, 7 - SKIRT_LENGTH / 2, 0)
local skirtCloth = Instance.new("MeshCloth")
skirtCloth.Name = "SkirtCloth"
skirtCloth.Thickness = 0.05
skirtCloth.Rigidity = 0.05
skirtCloth.Elasticity = 0.05
skirtCloth.SelfCollision = true
skirtCloth.Substeps = 8
skirtCloth.Iterations = 2
skirtCloth.ShowParticles = SHOW_PARTICLES
skirtCloth.Parent = skirt
local waist = Instance.new("ClothPin")
waist.Name = "Waist"
waist.Center = Vector3.new(0, SKIRT_LENGTH / 2, 0)
waist.Radius = SKIRT_RADIUS * 1.01
waist.Parent = skirtCloth
-- The fringe: sixteen strands from a ring part below the skirt.
local fringeRing = Instance.new("Part")
fringeRing.Name = "FringeRing"
fringeRing.Anchored = true
fringeRing.CanCollide = false
fringeRing.Size = Vector3.new(FRINGE_RING * 2 + 0.2, 0.1, FRINGE_RING * 2 + 0.2)
fringeRing.Color = IRON
fringeRing.Parent = workspace
local FRINGE_HEIGHT = 3
local turnStrands: { ClothStrand } = {}
local function Strand(parent: Instance, name: string, from: Vector3, count: number, length: number, color: Color3): ClothStrand
	local strand = Instance.new("ClothStrand")
	strand.Name = name
	strand.Radius = 0.03
	strand.Mass = 0.05
	strand.Bending = 0.1
	strand.Damping = 0.6
	strand.Held = 1
	strand.Sides = 4
	strand.Color = color
	strand.ShowParticles = SHOW_PARTICLES
	local points = {}
	for k = 0, count - 1 do
		table.insert(points, from + Vector3.new(0, -length * k / (count - 1), 0))
	end
	strand:SetPoints(points)
	strand.Parent = parent
	return strand
end
for k = 0, FRINGE_COUNT - 1 do
	local a = k * 2 * math.pi / FRINGE_COUNT
	local from = Vector3.new(FRINGE_RING * math.cos(a), 0, FRINGE_RING * math.sin(a))
	table.insert(turnStrands, Strand(fringeRing, `TurnStrand{k}`, from, 8, FRINGE_LENGTH, Color3.fromRGB(240, 200, 80)))
end
-- Every four seconds the next of six inertia settings: the turn carried
-- (a speed limit near 0), limited to 2 studs a second at the hem, or felt in
-- full, each with CentrifugalScale 0 and then 1. A limit in studs a second
-- is also a turn rate: the one that moves the skirt's hem that fast.
local TURN_MODES = {
	{ Name = "carried", Limit = 0.01, Centrifugal = 0 },
	{ Name = "carried", Limit = 0.01, Centrifugal = 1 },
	{ Name = "limit 2", Limit = 2, Centrifugal = 0 },
	{ Name = "limit 2", Limit = 2, Centrifugal = 1 },
	{ Name = "off", Limit = 0, Centrifugal = 0 },
	{ Name = "off", Limit = 0, Centrifugal = 1 },
}
local TURN_PHASE = 4
local turnMode = 0
local function SetTurnMode(index: number)
	turnMode = index
	local mode = TURN_MODES[index]
	local degrees = mode.Limit / SKIRT_HEM * 180 / math.pi
	for _, target in { skirtCloth :: Instance, table.unpack(turnStrands) } do
		local inertia = target :: any
		inertia.WorldSpeedLimit = mode.Limit
		inertia.WorldRotationLimit = degrees
		inertia.CentrifugalScale = mode.Centrifugal
	end
end
SetTurnMode(1)
local turnAngle = 0
-- The post's turn rate at `t`: two turns a second, its sign flipping every
-- two seconds.
local function TurnRate(t: number): number
	return if math.floor(t / 2) % 2 == 0 then TURN_RATE else -TURN_RATE
end
-- Each particle's speed relative to the post, from one read to the next:
-- where it is now against where the post's turn since the last read carried
-- its last place.
local turnLast: { [Instance]: { Vector3 } } = {}
local turnFastest = { Skirt = 0, Fringe = 0 }
local turnStepAngle = 0
local function RelativeFastest(target: Instance, points: { Vector3 }, turned: number, dt: number): number
	local last = turnLast[target]
	turnLast[target] = points
	if last == nil or #last ~= #points or dt <= 0 then
		return 0
	end
	local spin = CFrame.Angles(0, turned, 0)
	local fastest = 0
	for i, p in points do
		local carried = TURN + spin:VectorToWorldSpace(last[i] - TURN)
		fastest = math.max(fastest, (p - carried).Magnitude / dt)
	end
	return fastest
end
-- The fringe's mean distance from the post's axis, over every particle.
local function FringeRadius(): number
	local sum, count = 0, 0
	for _, strand in turnStrands do
		for _, p in strand:GetParticles() do
			sum += Vector3.new(p.X - TURN.X, 0, p.Z - TURN.Z).Magnitude
			count += 1
		end
	end
	return if count > 0 then sum / count else 0
end
local function Turntable(t: number, dt: number)
	-- The particles read now are the last step's, taken at the angle the
	-- last heartbeat set.
	local turned = turnAngle - turnStepAngle
	turnStepAngle = turnAngle
	turnFastest.Skirt = math.max(turnFastest.Skirt, RelativeFastest(skirtCloth, skirtCloth:GetDeformedVertices(), turned, dt))
	local fringePoints = {}
	for _, strand in turnStrands do
		for _, p in strand:GetParticles() do
			table.insert(fringePoints, p)
		end
	end
	turnFastest.Fringe = math.max(turnFastest.Fringe, RelativeFastest(fringeRing, fringePoints, turned, dt))
	local mode = math.floor(t / TURN_PHASE) % #TURN_MODES + 1
	if mode ~= turnMode then
		SetTurnMode(mode)
	end
	turnAngle += TurnRate(t) * 2 * math.pi * dt
	local spin = CFrame.new(TURN) * CFrame.Angles(0, turnAngle, 0)
	turnPost.CFrame = spin * CFrame.new(0, 3.75, 0)
	skirt.CFrame = spin * CFrame.new(0, SKIRT_CENTRE.Y - TURN.Y, 0)
	fringeRing.CFrame = spin * CFrame.new(0, FRINGE_HEIGHT, 0)
end
local function MeasureTurntable()
	local mode = TURN_MODES[turnMode]
	local limit = if mode.Limit > 0 then string.format("%.2f", mode.Limit) else "off"
	print(`turntable [{mode.Name}, centrifugal {mode.Centrifugal}]: fastest particle relative to the post: skirt {string.format("%.2f", turnFastest.Skirt)}, fringe {string.format("%.2f", turnFastest.Fringe)} studs a second (limit {limit}); fringe mean radius {string.format("%.2f", FringeRadius())} (ring {FRINGE_RING})`)
	turnFastest.Skirt, turnFastest.Fringe = 0, 0
end

-- Fringe: twenty strands from a hem round a capsule leg that swings from the
-- hip. The leg is a DeformCollider in the strands' model and ColliderGroup.
local FRINGE = Vector3.new(20, 0, 14)
local HIP = FRINGE + Vector3.new(0, 8, 0)
local LEG_RADIUS, LEG_LENGTH = 0.5, 3
local HEM_RADIUS, HEM_COUNT, THREAD_LENGTH = 1, 20, 2.4
local fringeRig = Instance.new("Model")
fringeRig.Name = "FringeRig"
fringeRig.Parent = workspace
local thigh = Instance.new("MeshPart")
thigh.Name = "Thigh"
thigh.MeshId = "engine.Cylinder"
thigh.Anchored = true
thigh.CanCollide = false
thigh.Size = Vector3.new(LEG_RADIUS * 2, LEG_LENGTH + LEG_RADIUS * 2, LEG_RADIUS * 2)
thigh.Color = Color3.fromRGB(210, 170, 140)
thigh.Parent = fringeRig
local legCollider = Instance.new("DeformCollider")
legCollider.Name = "Leg"
legCollider.Shape = Enum.DeformColliderShape.Capsule
legCollider.Radius = LEG_RADIUS
legCollider.Length = LEG_LENGTH
legCollider.Group = "Legs"
legCollider.Parent = thigh
local hem = Instance.new("Part")
hem.Name = "Hem"
hem.Anchored = true
hem.CanCollide = false
hem.Size = Vector3.new(HEM_RADIUS * 2 + 0.2, 0.1, HEM_RADIUS * 2 + 0.2)
hem.Position = HIP + Vector3.new(0, -0.4, 0)
hem.Color = IRON
hem.Parent = fringeRig
local hemStrands: { ClothStrand } = {}
for k = 0, HEM_COUNT - 1 do
	local a = k * 2 * math.pi / HEM_COUNT
	local from = Vector3.new(HEM_RADIUS * math.cos(a), 0, HEM_RADIUS * math.sin(a))
	local strand = Strand(hem, `HemStrand{k}`, from, 13, THREAD_LENGTH, Color3.fromRGB(120, 210, 240))
	strand.ColliderGroup = "Legs"
	table.insert(hemStrands, strand)
end
-- The thigh hangs from the hip and swings half a radian either way about Z,
-- a swing every two seconds; the hem's held points stay clear of it.
local function ThighFrame(t: number): CFrame
	return CFrame.new(HIP) * CFrame.Angles(0, 0, 0.5 * math.sin(t * math.pi)) * CFrame.new(0, -LEG_LENGTH / 2 - 0.3, 0)
end
thigh.CFrame = ThighFrame(0)
-- How far a point is from the leg's core segment.
local function FromLegCore(p: Vector3, a: Vector3, b: Vector3): number
	local d = b - a
	local t = math.clamp((p - a):Dot(d) / d:Dot(d), 0, 1)
	return (p - (a + d * t)).Magnitude
end
local fringeDeepest = 0
local function Fringe(t: number)
	-- The particles read now were stepped with the leg where the last
	-- heartbeat put it.
	local axis = thigh.CFrame
	local a, b = axis:PointToWorldSpace(Vector3.new(0, -LEG_LENGTH / 2, 0)), axis:PointToWorldSpace(Vector3.new(0, LEG_LENGTH / 2, 0))
	for _, strand in hemStrands do
		local p = strand:GetParticles()
		for k = 1, #p - 1 do
			-- Each segment sampled along its length.
			for s = 0, 8 do
				local point = p[k]:Lerp(p[k + 1], s / 8)
				fringeDeepest = math.max(fringeDeepest, LEG_RADIUS - FromLegCore(point, a, b))
			end
		end
	end
	thigh.CFrame = ThighFrame(t)
end
local function MeasureFringe()
	local inside = if fringeDeepest > 0
		then string.format("%.3f", fringeDeepest)
		else `none (the nearest {string.format("%.3f", -fringeDeepest)} clear of it)`
	print(`fringe: deepest segment inside the leg {inside}`)
	fringeDeepest = -math.huge
end
fringeDeepest = -math.huge

-- Measures, printed every two seconds, for the checks each station gates.

-- The largest stretch of a row or column link, as a share of its rest.
-- Also the row it is on.
local function Strain(lattice: ClothLattice, columns: number, rows: number, across: number, along: number): (number, number)
	local p = lattice:GetParticles()
	if #p < columns * rows then
		return 0, 0
	end
	local worst, at = 0, 0
	for r = 0, rows - 1 do
		for c = 0, columns - 1 do
			local i = r * columns + c + 1
			if c + 1 < columns and (p[i + 1] - p[i]).Magnitude / across - 1 > worst then
				worst, at = (p[i + 1] - p[i]).Magnitude / across - 1, r
			end
			if r + 1 < rows and (p[i + columns] - p[i]).Magnitude / along - 1 > worst then
				worst, at = (p[i + columns] - p[i]).Magnitude / along - 1, r
			end
		end
	end
	return worst, at
end

-- How far the deepest point is inside a ball (0 when none is).
local function Deepest(points: { Vector3 }, centre: Vector3, radius: number): number
	local deepest = 0
	for _, p in points do
		deepest = math.max(deepest, radius - (p - centre).Magnitude)
	end
	return deepest
end

-- The highest point.
local function Top(points: { Vector3 }): number
	local top = -math.huge
	for _, p in points do
		top = math.max(top, p.Y)
	end
	return top
end

local function Measure(now: number)
	local spinWorst, spinReach = 0, 0
	for _, strip in strips do
		spinWorst = math.max(spinWorst, (Strain(strip, 3, 20, STRIP_WIDTH / 2, STRIP_LENGTH / 19)))
		local p = strip:GetParticles()
		if #p > 0 then
			local tip = p[#p] - SPIN_CENTRE
			spinReach += Vector3.new(tip.X, 0, tip.Z).Magnitude / #strips
		end
	end
	print(`spinner: {string.format("%.2f", SpinRate(now))} turns a second, largest strip stretch {string.format("%.1f", spinWorst * 100)}%, mean tip reach {string.format("%.2f", spinReach)} (rest {SPIN_RADIUS + STRIP_LENGTH})`)
	local on = {}
	for k, sheet in sheets do
		on[k] = if Top(sheet:GetParticles()) > 7.5 then "on" else "off"
	end
	print(`lengths: 3 {on[1]}, 6 {on[2]}, 10 {on[3]} the bar`)
	print(`glide: deepest inside the ball {string.format("%.3f", Deepest(glide:GetParticles(), GLIDE_BALL, 2))}`)
	local rubStrain, rubRow = Strain(rub, 10, 56, 2.5 / 9, RUB_LENGTH / 55)
	print(`rubbing: largest link stretch {string.format("%.1f", rubStrain * 100)}% on row {rubRow} of 56`)
	for _, drape in { { "metal", metalCloth, metalBall }, { "silk", silkCloth, silkBall } } do
		local cloth, ball = drape[2] :: MeshCloth, drape[3] :: MeshPart
		local points = cloth:GetDeformedVertices()
		local top = Top(points) - (ball.Position.Y + 2)
		print(`{drape[1]}: deepest inside the ball {string.format("%.3f", Deepest(points, ball.Position, 2))}, top {string.format("%.2f", top)} above the ball`)
	end
	print(`soft: deepest cover point inside the ball {string.format("%.3f", Deepest(coverCloth:GetDeformedVertices(), soft.Position, SOFT_SIZE / 2))}, ball at height {string.format("%.1f", soft.Position.Y)}`)	-- Turntable and fringe.
	MeasureTurntable()
	MeasureFringe()
end
local measured = 0

local elapsed, dropped, fired, thrown = 0, 0, -SHOT_PERIOD, 0
RunService.Heartbeat:Connect(function(dt: number)
	elapsed += dt
	if elapsed - measured > 2 then
		measured = elapsed
		Measure(elapsed)
	end

	if elapsed - dropped > 8 then
		dropped = elapsed
		for _, sheet in sheets do
			sheet:Reset()
		end
	end

	for c, corner in glideCorners do
		corner.Position = GlideCorner(c, elapsed)
	end
	for k, hand in rubEnds do
		hand.Position = RubEnd(k, elapsed)
	end
	spinAngle += SpinRate(elapsed) * 2 * math.pi * dt
	spinBall.CFrame = CFrame.new(SPIN_CENTRE) * CFrame.Angles(0, spinAngle, 0)

	-- The turntable spins and the thigh swings under the fringe.
	Turntable(elapsed, dt)
	Fringe(elapsed)

	-- The cover rides the ball (its pins hold it at the poles); every ten
	-- seconds the ball is thrown up with a spin.
	cover.CFrame = soft.CFrame
	if elapsed - thrown > THROW_PERIOD then
		thrown = elapsed
		soft:SetLinearVelocity(Vector3.new(math.random(-6, 6), 70, math.random(-6, 6)))
		soft:SetAngularVelocity(Vector3.new(math.random(-8, 8), math.random(-8, 8), math.random(-8, 8)))
	end

	-- A shot every five seconds; the net is put back just before the next.
	local since = elapsed - fired
	if since > SHOT_PERIOD then
		if shots > 0 then
			print(`net: a shot at {SHOT_SPEEDS[(shots - 1) % 2 + 1]} studs a second tore {net:GetTornCount()} links`)
		end
		net:Reset()
		shots += 1
		fired = elapsed
		since = 0
	end
	local speed = SHOT_SPEEDS[(shots - 1) % 2 + 1]
	shot.Position = NET_CENTRE + Vector3.new(0, 0, math.max(SHOT_FROM - since * speed, -SHOT_FROM))
end)

-- Cameras: the whole bench, or one station close up.
local VIEWS = {
	overview = CFrame.lookAt(Vector3.new(0, 26, 50), Vector3.new(0, 3, -4)),
	lengths = CFrame.lookAt(LENGTHS + Vector3.new(16, 10, 0), LENGTHS + Vector3.new(0, 5, 0)),
	glide = CFrame.lookAt(GLIDE + Vector3.new(0, 9, 13), GLIDE + Vector3.new(0, 3, 0)),
	rubbing = CFrame.lookAt(RUB + Vector3.new(14, 9, 0), RUB + Vector3.new(0, 6, 0)),
	net = CFrame.lookAt(NET + Vector3.new(11, 7, 12), NET + Vector3.new(0, 4, 0)),
	metal = CFrame.lookAt(METAL + Vector3.new(0, 8, 15), METAL + Vector3.new(0, 2.5, 0)),
	soft = CFrame.lookAt(SOFT + Vector3.new(4, 9, -20), SOFT + Vector3.new(0, 6, 0)),
	spinner = CFrame.lookAt(SPIN_CENTRE + Vector3.new(0, 16, 0.01), SPIN_CENTRE),
	turntable = CFrame.lookAt(TURN + Vector3.new(0, 7.5, 7), TURN + Vector3.new(0, 4.5, 0)),
	fringe = CFrame.lookAt(FRINGE + Vector3.new(0, 6.5, 6), FRINGE + Vector3.new(0, 5.5, 0)),
}
local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "ClothBenchCamera")
eye:SetAttribute("FieldOfView", 60)
eye:SetAttribute("CFrame", VIEWS[VIEW] or VIEWS.overview)
