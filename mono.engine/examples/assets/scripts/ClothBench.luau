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
--
-- A second row behind the first:
--
--   trampoline a sheet stretched on a frame that pushes back on what it
--             meets (PushParts): bricks fired at it from all sides for half a
--             minute bounce off it, then lie in a heap on it, sagging it
--   tablecloth a cloth on a table under four cups that rest on it, pulled
--             slowly by one edge (the cups ride along) and then yanked (the
--             cups stay), the cloth put back between
--   layers    a shirt and a coat (MeshCloth layers 0 and 1) dropped over one
--             ball: the coat rests on the shirt, kept off by both thicknesses
--   pinch     a sheet held between two halves of one body (two spheres
--             labelled as two regions) that close until they overlap: the
--             sheet lies on the middle of the fold, as cloth in a hip crease
--   spinner   eight thin strips round a ball's middle, each with a heavy
--             patch sewn to its end, hang still, then the ball spins up to
--             two turns a second and they fly out, and it slows again: seen
--             from above, how far the strips stretch when flung
--   wring     two towels one over the other, held at both ends by handles
--             that turn opposite ways a turn and a half each (three between
--             them) while coming in, then back: whether a particle of one
--             ever gets to the wrong side of the other's faces
--   flag storm a flag on a pole and a sheet on a line in gusting wind whose
--             direction turns, for minutes: whether anything blows up
--   turntable a post spun at two turns a second, reversing every two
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
-- pinned, yellow touching), so clipping between them shows. `SOLVER` steps
-- every station's cloth with XPBD or VBD.

local VIEW = "overview"
local SHOW_PARTICLES = true
local SOLVER = "XPBD"
local SOLVER_ENUM = if SOLVER == "VBD" then Enum.ClothSolver.VBD else Enum.ClothSolver.XPBD
-- Only simulate what is near the viewed station, so a run studying one
-- station is not slowed by the rest.
local FOCUS = false

local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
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
	if target ~= nil then anchor.Target = target end
	anchor.Parent = lattice
end

local function Edge(lattice: ClothLattice, edge: Enum.ClothEdge, target: Instance?)
	local anchor = Instance.new("ClothAnchor")
	anchor.Edge = edge
	if target ~= nil then anchor.Target = target end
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

-- The second row, on a floor of its own behind the first.
Block("BackFloor", Vector3.new(0, -0.5, 40), Vector3.new(96, 1, 36), GREY)

-- Trampoline: a sheet held along all four sides on a frame, pushing back on
-- the bricks it meets.
local TRAMPOLINE = Vector3.new(-30, 0, 40)
local TRAMPOLINE_SIZE = 10
local TRAMPOLINE_CORNERS: { Vector3 } = { Vector3.new(-1, 0, -1), Vector3.new(1, 0, -1), Vector3.new(-1, 0, 1), Vector3.new(1, 0, 1) }
for k, corner in TRAMPOLINE_CORNERS do
	Block(`TrampolineLeg{k}`, TRAMPOLINE + corner * (TRAMPOLINE_SIZE / 2 + 0.2) + Vector3.new(0, 2.5, 0), Vector3.new(0.4, 5, 0.4), IRON)
end
local trampolineGroup = Group("Trampoline")
trampolineGroup.PushParts = true
trampolineGroup.Substeps = 12
trampolineGroup.Iterations = 3
trampolineGroup.Thickness = 0.08
local trampoline = Lattice(trampolineGroup, "TrampolineSheet", CFrame.new(TRAMPOLINE + Vector3.new(0, 5, 0)) * FLAT, Vector2.new(TRAMPOLINE_SIZE, TRAMPOLINE_SIZE), Vector2.new(30, 30), Color3.fromRGB(70, 160, 120))
trampoline.Elasticity = 0.35
for _, edge in { Enum.ClothEdge.Top, Enum.ClothEdge.Bottom, Enum.ClothEdge.Left, Enum.ClothEdge.Right } do
	Edge(trampoline, edge, nil)
end
local bricks: { Part } = {}
local BRICK_COUNT, BRICK_PERIOD = 120, 0.25
local function FireBrick(k: number)
	-- From somewhere above the sheet, at 10 to 120 studs a second toward a
	-- point on it.
	local angle, lift = (k * 2.39996) % (2 * math.pi), 0.4 + 0.5 * ((k * 0.618) % 1)
	local from = TRAMPOLINE + Vector3.new(math.cos(angle) * 12 * (1 - lift), 5 + 12 * lift, math.sin(angle) * 12 * (1 - lift))
	local aim = TRAMPOLINE + Vector3.new(((k * 0.37) % 1 - 0.5) * 6, 5, ((k * 0.71) % 1 - 0.5) * 6)
	local brick = Instance.new("Part")
	brick.Name = `Brick{k}`
	brick.Size = Vector3.new(0.6, 0.3, 0.4)
	brick.Position = from
	brick.Color = Color3.fromRGB(180, 80 + (k * 37) % 120, 60)
	brick.Anchored = false
	brick.Parent = workspace
	local speed = 10 + (k * 53) % 111
	brick:SetLinearVelocity((aim - from).Unit * speed)
	table.insert(bricks, brick)
end

-- Tablecloth: a cloth on a table, four cups resting on it; one edge pulled.
local TABLE = Vector3.new(-8, 0, 40)
local TABLE_TOP = 4
-- A polished table (the cloth slides on it, though not so freely that the
-- part hanging past its edge drags the rest off) under grippy cups (the cups
-- ride the cloth): each part's own friction meets the cloth's.
local tableTop = Block("Table", TABLE + Vector3.new(0, TABLE_TOP / 2, 0), Vector3.new(8, TABLE_TOP, 5), Color3.fromRGB(120, 90, 60))
tableTop.CustomPhysicalProperties = true
tableTop.Friction = 0.25
local tableGroup = Group("Tablecloth")
tableGroup.PushParts = true
tableGroup.Friction = 0.8
tableGroup.Substeps = 10
tableGroup.Thickness = 0.05
local CLOTH_AT = CFrame.new(TABLE + Vector3.new(0.5, TABLE_TOP + 0.1, 0)) * FLAT
local tablecloth = Lattice(tableGroup, "Tablecloth", CLOTH_AT, Vector2.new(9, 6), Vector2.new(36, 24), Color3.fromRGB(235, 235, 240))
local puller = Handle("TableclothPuller", TABLE + Vector3.new(5, TABLE_TOP + 0.1, 0))
Edge(tablecloth, Enum.ClothEdge.Right, puller)
local CUP_PLACES = { Vector3.new(-2, 0, -1.2), Vector3.new(-2, 0, 1.2), Vector3.new(1, 0, -1.2), Vector3.new(1, 0, 1.2) }
local cups: { Part } = {}
local function PlaceCups()
	for k, place in CUP_PLACES do
		local cup = cups[k]
		if cup == nil then
			cup = Instance.new("Part")
			cup.Name = `Cup{k}`
			cup.Shape = Enum.PartType.Cylinder
			cup.Size = Vector3.new(1, 0.8, 0.8)
			cup.Color = Color3.fromRGB(240, 210, 90)
			cup.Anchored = false
			cup.CustomPhysicalProperties = true
			cup.Friction = 1
			cup.Parent = workspace
			cups[k] = cup
		end
		cup.CFrame = CFrame.new(TABLE + place + Vector3.new(0, TABLE_TOP + 0.65, 0)) * CFrame.Angles(0, 0, math.pi / 2)
		cup:SetLinearVelocity(Vector3.zero)
		cup:SetAngularVelocity(Vector3.zero)
	end
end
PlaceCups()
-- A 12 second cycle: settle 1 s, a slow pull of 2.4 studs over 6 s (the near
-- cups stop short of the table's edge), put back at 8 s, then a yank of 9
-- studs in 0.15 s at 9 s.
local function PullerAt(t: number): Vector3
	local c = t % 12
	local start = TABLE + Vector3.new(5, TABLE_TOP + 0.1, 0)
	if c < 1 then
		return start
	elseif c < 7 then
		return start + Vector3.new((c - 1) * 0.4, 0, 0)
	elseif c < 8 then
		return start + Vector3.new(2.4, 0, 0)
	elseif c < 9 then
		return start
	end
	return start + Vector3.new(math.min((c - 9) / 0.15, 1) * 9, 0, 0)
end
local cupStart: { Vector3 } = {}
local tablePhase = ""

-- Layers: a shirt and a coat of the same mesh dropped over one ball.
local LAYERS = Vector3.new(12, 0, 40)
local layerBall = Ball("LayerBall", LAYERS + Vector3.new(0, 2.5, 0), 4, Color3.fromRGB(200, 150, 120))
local layerCloths: { MeshCloth } = {}
local LAYER_SPECS: { { Name: string, Size: number, Color: Color3, Layer: number } } = {
	{ Name = "Shirt", Size = 6, Color = Color3.fromRGB(240, 240, 240), Layer = 0 },
	{ Name = "Coat", Size = 6.6, Color = Color3.fromRGB(60, 80, 140), Layer = 1 },
}
for k, spec in LAYER_SPECS do
	local plane = Instance.new("MeshPart")
	plane.Name = `Layer{spec.Name}`
	plane.MeshId = "engine.Plane"
	plane.Anchored = true
	plane.CanCollide = false
	plane.Size = Vector3.new(spec.Size, 0.1, spec.Size)
	plane.CFrame = CFrame.new(LAYERS + Vector3.new(0, 5.2 + k * 0.6, 0))
	plane.Color = spec.Color
	plane.Parent = workspace
	local cloth = Instance.new("MeshCloth")
	cloth.Name = `{spec.Name}Cloth`
	cloth.Resolution = 4
	cloth.Body = layerBall
	cloth.Layer = spec.Layer
	cloth.Friction = 0.7
	cloth.Thickness = 0.06
	cloth.Substeps = 10
	cloth.ShowParticles = SHOW_PARTICLES
	cloth.Parent = plane
	table.insert(layerCloths, cloth)
end

-- Pinch: one body of two spheres, labelled 1 and 2 in attribute 0's fourth
-- component, closing until they overlap 0.2, a sheet between them.
local PINCH = Vector3.new(32, 0, 40)
local PINCH_CENTRE = PINCH + Vector3.new(0, 5, 0)
local pinchMesh = Instance.new("EditableMesh")
local PINCH_ROWS, PINCH_COLUMNS = 12, 24
local pinchLocal: { Vector3 } = {}
for side = 1, 2 do
	local first = (side - 1) * (PINCH_ROWS + 1) * (PINCH_COLUMNS + 1)
	for r = 0, PINCH_ROWS do
		for c = 0, PINCH_COLUMNS do
			local theta, phi = math.pi * r / PINCH_ROWS, 2 * math.pi * c / PINCH_COLUMNS
			local unit = Vector3.new(math.sin(theta) * math.cos(phi), math.cos(theta), math.sin(theta) * math.sin(phi))
			local v = pinchMesh:AddVertex(unit * 1.5, unit)
			pinchMesh:SetVertexAttribute(v, 0, { 0, 0, 0, side })
			table.insert(pinchLocal, unit * 1.5)
		end
	end
	local stride = PINCH_COLUMNS + 1
	for r = 0, PINCH_ROWS - 1 do
		for c = 0, PINCH_COLUMNS - 1 do
			local a = first + r * stride + c
			pinchMesh:AddTriangle(a, a + stride, a + 1)
			pinchMesh:AddTriangle(a + 1, a + stride, a + stride + 1)
		end
	end
end
-- Two loose corners (in no triangle) hold the mesh's box at 7 x 3 x 3, so
-- fitting it to the part's size never rescales the halves as they move.
pinchMesh:AddVertex(Vector3.new(-3.5, -1.5, -1.5))
pinchMesh:AddVertex(Vector3.new(3.5, 1.5, 1.5))
local pinchBody = Instance.new("MeshPart")
pinchBody.Name = "PinchBody"
pinchBody.MeshId = pinchMesh.ContentId
pinchBody.Anchored = true
pinchBody.CanCollide = false
pinchBody.Size = Vector3.new(7, 3, 3)
pinchBody.Position = PINCH_CENTRE
pinchBody.Color = Color3.fromRGB(220, 170, 140)
pinchBody.Parent = workspace
-- Each half's centre this far either side of the middle (1.5 radius).
local function PinchGap(t: number): number
	local c = t % 8
	local closed = if c < 3 then c / 3 elseif c < 5 then 1 else 1 - (c - 5) / 3
	return 1.5 + 0.4 - closed * 0.5
end
local function PlacePinch(offset: number)
	local half = (PINCH_ROWS + 1) * (PINCH_COLUMNS + 1)
	for i, p in pinchLocal do
		local side = if i <= half then -1 else 1
		pinchMesh:SetVertexPosition(i - 1, p + Vector3.new(side * offset, 0, 0))
	end
end
PlacePinch(PinchGap(0))
local pinchSheetPart = Instance.new("MeshPart")
pinchSheetPart.Name = "PinchSheet"
pinchSheetPart.MeshId = "engine.Plane"
pinchSheetPart.Anchored = true
pinchSheetPart.CanCollide = false
pinchSheetPart.Size = Vector3.new(4, 0.05, 4)
pinchSheetPart.CFrame = CFrame.new(PINCH_CENTRE) * CFrame.Angles(0, 0, math.pi / 2)
pinchSheetPart.Color = Color3.fromRGB(90, 140, 230)
pinchSheetPart.Parent = workspace
local pinchCloth = Instance.new("MeshCloth")
pinchCloth.Name = "PinchCloth"
pinchCloth.Resolution = 3
pinchCloth.Body = pinchBody
pinchCloth.RegionAttribute = 0
pinchCloth.Gravity = Vector3.zero
pinchCloth.Thickness = 0.04
pinchCloth.Substeps = 8
pinchCloth.ShowParticles = SHOW_PARTICLES
pinchCloth.Parent = pinchSheetPart
-- Wider than the halves, held past them, so its edges show either side.
for _, y in { -1.9, 1.9 } do
	local pin = Instance.new("ClothPin")
	pin.Center = Vector3.new(y, 0, 0)
	pin.Radius = 0.15
	pin.Parent = pinchCloth
end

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

-- Wring: two towels one over the other between two handles that turn
-- opposite ways about the towels' length.
local WRING = Vector3.new(-42, 0, 14)
local WRING_AXIS = WRING + Vector3.new(0, 6, 0)
local WRING_LENGTH, WRING_WIDTH, WRING_APART = 8, 0.8, 0.2
local WRING_COLUMNS, WRING_ROWS = 32, 5
local wringGroup = Group("Wring")
wringGroup.SelfCollision = true
wringGroup.CollideWithParts = false
wringGroup.CollisionMode = Enum.ClothCollisionMode.Point
wringGroup.Thickness = 0.04
wringGroup.Substeps = 8
wringGroup.Iterations = 2
local wringHands: { Part } = {}
for side = -1, 1, 2 do
	local hand = Handle(`WringHand{side}`, WRING_AXIS + Vector3.new(side * WRING_LENGTH / 2 * 0.95, 0, 0))
	hand.Size = Vector3.new(0.3, 0.6, WRING_WIDTH + 0.3)
	table.insert(wringHands, hand)
end
local towels: { ClothLattice } = {}
for k, colour in { Color3.fromRGB(240, 240, 235), Color3.fromRGB(80, 160, 230) } do
	local towel = Lattice(wringGroup, `Towel{k}`, CFrame.new(WRING_AXIS + Vector3.new(0, (k - 1.5) * WRING_APART, 0)) * FLAT, Vector2.new(WRING_LENGTH, WRING_WIDTH), Vector2.new(WRING_COLUMNS, WRING_ROWS), colour)
	towel.Mass = 0.5
	towel.Elasticity = 0.05
	towel.Rigidity = 0.1
	Edge(towel, Enum.ClothEdge.Left, wringHands[1])
	Edge(towel, Enum.ClothEdge.Right, wringHands[2])
	table.insert(towels, towel)
end
-- Handle `side` (-1 left, 1 right) at `t`: hangs for a second, then turns a
-- turn and a half (its own way) over three seconds while coming in from 95%
-- to 65% of the towels' length apart, then back over three; every eight.
local function WringHand(side: number, t: number): CFrame
	local turning = math.clamp(t % 8 - 1, 0, 6)
	local share = if turning < 3 then turning / 3 else 2 - turning / 3
	local eased = 0.5 - 0.5 * math.cos(share * math.pi)
	local at = WRING_AXIS + Vector3.new(side * WRING_LENGTH / 2 * (0.95 - 0.3 * eased), 0, 0)
	return CFrame.new(at) * CFrame.Angles(side * 1.5 * 2 * math.pi * eased, 0, 0)
end
-- Particles of one towel that crossed a face of the other since the last
-- look: each particle over a face (its projection inside it) and near it
-- notes its side in `now`, and is counted when it was over the same face at
-- the last look and on the other side, as the deform tests count. A particle
-- that went round the other towel's edge was not over the face in between.
local wringSides: { [string]: boolean } = {}
local wringCrossed = 0
local function WringCrossings(a: { Vector3 }, b: { Vector3 }, tag: string, band: number, now: { [string]: boolean }): number
	local crossed = 0
	for r = 0, WRING_ROWS - 2 do
		for c = 0, WRING_COLUMNS - 2 do
			local i = r * WRING_COLUMNS + c + 1
			for t, corners in { { i, i + 1, i + WRING_COLUMNS + 1 }, { i, i + WRING_COLUMNS + 1, i + WRING_COLUMNS } } do
				local p0, p1, p2 = b[corners[1]], b[corners[2]], b[corners[3]]
				local n = (p1 - p0):Cross(p2 - p0)
				local area = n:Dot(n)
				if area < 1e-12 then
					continue
				end
				local low = Vector3.new(math.min(p0.X, p1.X, p2.X), math.min(p0.Y, p1.Y, p2.Y), math.min(p0.Z, p1.Z, p2.Z)) - Vector3.one * band
				local high = Vector3.new(math.max(p0.X, p1.X, p2.X), math.max(p0.Y, p1.Y, p2.Y), math.max(p0.Z, p1.Z, p2.Z)) + Vector3.one * band
				for j, p in a do
					if p.X < low.X or p.X > high.X or p.Y < low.Y or p.Y > high.Y or p.Z < low.Z or p.Z > high.Z then
						continue
					end
					local d = (p - p0):Dot(n) / math.sqrt(area)
					if math.abs(d) > band then
						continue
					end
					local q = p - n * ((p - p0):Dot(n) / area)
					local u = (p1 - q):Cross(p2 - q):Dot(n) / area
					local v = (p2 - q):Cross(p0 - q):Dot(n) / area
					if u < 0 or v < 0 or u + v > 1 then
						continue
					end
					local key = `{tag}{j}:{i}:{t}`
					local was = wringSides[key]
					if was ~= nil and was ~= (d > 0) then
						crossed += 1
					end
					now[key] = d > 0
				end
			end
		end
	end
	return crossed
end

-- Flag storm: a flag on a pole and a sheet hung from a line, in wind that
-- gusts and turns.
local FLAG = Vector3.new(44, 0, 14)
local flagGroup = Group("FlagStorm")
flagGroup.CollisionMode = Enum.ClothCollisionMode.Point
flagGroup.Substeps = 8
flagGroup.Iterations = 2
flagGroup.WindDrag = 2
Block("FlagPole", FLAG + Vector3.new(-4, 4, 0), Vector3.new(0.3, 8, 0.3), IRON)
local flagMast = Handle("FlagMast", FLAG + Vector3.new(-4, 6.5, 0))
local flag = Lattice(flagGroup, "Flag", CFrame.new(FLAG + Vector3.new(-2, 6.5, 0)), Vector2.new(4, 2.5), Vector2.new(24, 16), Color3.fromRGB(220, 60, 60))
flag.Elasticity = 0.05
flag.Mass = 0.5
Edge(flag, Enum.ClothEdge.Left, flagMast)
for side = -1, 1, 2 do
	Block(`SheetPost{side}`, FLAG + Vector3.new(4 + side * 3.2, 4, 0), Vector3.new(0.3, 8, 0.3), IRON)
end
local sheetLine = Handle("SheetLine", FLAG + Vector3.new(4, 7.8, 0))
sheetLine.Size = Vector3.new(6.4, 0.1, 0.1)
local stormSheet = Lattice(flagGroup, "StormSheet", CFrame.new(FLAG + Vector3.new(4, 4.8, 0)), Vector2.new(6, 6), Vector2.new(24, 24), Color3.fromRGB(240, 220, 150))
stormSheet.Elasticity = 0.1
stormSheet.Mass = 1.5
Edge(stormSheet, Enum.ClothEdge.Top, sheetLine)
-- The wind at `t`: its direction turns round once a minute; its speed gusts
-- between 10 and 70 studs a second on two overlapping beats.
local function StormWind(t: number): Vector3
	local turn = t * 2 * math.pi / 60
	local gust = 40 + 20 * math.sin(t * 1.7) + 10 * math.sin(t * 4.3 + 1)
	return Vector3.new(math.cos(turn), 0.15 * math.sin(t * 0.9), math.sin(turn)) * gust
end
local stormLast: { [ClothLattice]: { Vector3 } } = {}
local stormEnergy, stormFarthest, stormBroken = 0, 0, false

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
skirtMesh:SetGeometryFromMesh(math.mesh.weld(math.mesh.lathe(skirtProfile, 24), 1e-4))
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

-- Stretchy ------------------------------------------------------------------
-- Lattices that change size, textured with a seamless galaxy, on their own
-- floor past the bench's east end:
--
--   rest, unrolled  two Spring sheets, 3 studs square, their corners on
--                   handles that pull them out to three times that size,
--                   shear them and bring them back every 20 seconds. Rest
--                   UVs stretch the one image with the sheet; Unrolled ones
--                   keep it one image per 3 studs, so more tiles show as it
--                   grows and no texel grows with it
--   hanging         a Spring sheet hung from its top edge over a ball, its
--                   StretchStrength swinging from 2 to 30 and back every 8
--                   seconds so it lengthens and shortens, and CollideParticles
--                   off for 4 seconds in every 12 (9 to 13 first), so it
--                   falls through the ball and is pushed back out when it
--                   comes on
--   fixed           a Fixed sheet hung by its top corners whose CellWidth and
--                   CellHeight are changed live, every 10 seconds, between
--                   0.6 and 1.6 times their own; its handles keep its top
--                   row's new width and it holds each size exactly
local STRETCHY = Vector3.new(66, 0, 0)
local STRETCHY_SIZE, STRETCHY_CELLS = 3, 13
Block("StretchyFloor", STRETCHY + Vector3.new(0, -0.5, 0), Vector3.new(44, 1, 24), GREY)

-- The Materials demo's galaxy made seamless: every noise, voronoi, warp, blur
-- and normal node tiles, and the turned layers are gone (a turned tile does
-- not tile), so the image repeats with no seam. No noise is coarser than two
-- cells across: a one-cell lattice that wraps has one value at every corner,
-- which reads as a repeat inside each tile.
local SEAMLESS_GALAXY = [==[{"version":2,"nodes":[{"id":"cloud","kind":"image.noise","inputs":[],"position":[0,0],"properties":{"width":512,"height":512,"type":"gradient","scale":2,"octaves":7,"lacunarity":2,"gain":0.55,"seed":1,"seamless":true}},{"id":"flowx","kind":"image.noise","inputs":[],"position":[0,150],"properties":{"width":512,"height":512,"type":"value","scale":2,"octaves":3,"lacunarity":2,"gain":0.5,"seed":11,"seamless":true}},{"id":"flowy","kind":"image.noise","inputs":[],"position":[0,300],"properties":{"width":512,"height":512,"type":"value","scale":2,"octaves":3,"lacunarity":2,"gain":0.5,"seed":12,"seamless":true}},{"id":"flow","kind":"image.channels","inputs":["flowx","flowy"],"position":[240,0],"properties":{"picks":["0.r","1.r","zero","one"]}},{"id":"swirl","kind":"image.warp","inputs":["cloud","flow"],"position":[480,0],"properties":{"strength":160,"filter":"bilinear","seamless":true}},{"id":"spread","kind":"image.levels","inputs":["swirl"],"position":[720,0],"properties":{"input_minimum":0.28,"input_maximum":0.72,"output_minimum":0,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"nebula","kind":"image.ramp","inputs":["spread"],"position":[960,0],"properties":{"factor":"luminance","interpolation":"smooth","stops":[{"position":0,"colour":[3,3,15,255]},{"position":0.32,"colour":[11,10,46,255]},{"position":0.48,"colour":[42,22,112,255]},{"position":0.6,"colour":[75,56,200,255]},{"position":0.72,"colour":[63,123,224,255]},{"position":0.86,"colour":[127,208,255,255]},{"position":1,"colour":[232,244,255,255]}]}},{"id":"glowsrc","kind":"image.noise","inputs":[],"position":[0,450],"properties":{"width":512,"height":512,"type":"gradient","scale":2,"octaves":5,"lacunarity":2,"gain":0.5,"seed":21,"seamless":true}},{"id":"glowwarp","kind":"image.warp","inputs":["glowsrc","flow"],"position":[480,150],"properties":{"strength":120,"filter":"bilinear","seamless":true}},{"id":"glowspread","kind":"image.levels","inputs":["glowwarp"],"position":[720,150],"properties":{"input_minimum":0.3,"input_maximum":0.7,"output_minimum":0,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"glow","kind":"image.ramp","inputs":["glowspread"],"position":[960,150],"properties":{"factor":"luminance","interpolation":"smooth","stops":[{"position":0,"colour":[0,0,0,255]},{"position":0.5,"colour":[0,0,0,255]},{"position":0.66,"colour":[106,26,138,255]},{"position":0.8,"colour":[192,64,192,255]},{"position":0.9,"colour":[48,192,112,255]},{"position":1,"colour":[160,255,176,255]}]}},{"id":"colour","kind":"image.blend","inputs":["nebula","glow"],"position":[1200,0],"properties":{"opacity":0.6,"mode":"screen"}},{"id":"dustn","kind":"image.noise","inputs":[],"position":[0,600],"properties":{"width":512,"height":512,"type":"gradient","scale":6,"octaves":6,"lacunarity":2,"gain":0.5,"seed":31,"seamless":true}},{"id":"dust","kind":"image.levels","inputs":["dustn"],"position":[240,450],"properties":{"input_minimum":0.25,"input_maximum":0.75,"output_minimum":0.35,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"dusty","kind":"image.blend","inputs":["colour","dust"],"position":[1440,0],"properties":{"opacity":1,"mode":"multiply"}},{"id":"fine","kind":"image.voronoi","inputs":[],"position":[0,750],"properties":{"width":512,"height":512,"scale":70,"randomness":1,"feature":"f1","seed":3,"seamless":true}},{"id":"finedot","kind":"image.levels","inputs":["fine"],"position":[240,600],"properties":{"input_minimum":0,"input_maximum":0.12,"output_minimum":1,"output_maximum":0,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"finecell","kind":"image.voronoi","inputs":[],"position":[0,900],"properties":{"width":512,"height":512,"scale":70,"randomness":1,"feature":"cell","seed":3,"seamless":true}},{"id":"finemask","kind":"image.levels","inputs":["finecell"],"position":[240,750],"properties":{"input_minimum":0.55,"input_maximum":1,"output_minimum":0,"output_maximum":1,"gamma":0.6,"clamp":true,"channels":"rgb"}},{"id":"finestars","kind":"image.math","inputs":["finedot","finemask"],"position":[480,300],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"big","kind":"image.voronoi","inputs":[],"position":[0,1050],"properties":{"width":512,"height":512,"scale":12,"randomness":1,"feature":"f1","seed":9,"seamless":true}},{"id":"bigdot","kind":"image.levels","inputs":["big"],"position":[240,900],"properties":{"input_minimum":0,"input_maximum":0.09,"output_minimum":1,"output_maximum":0,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"bigcell","kind":"image.voronoi","inputs":[],"position":[0,1200],"properties":{"width":512,"height":512,"scale":12,"randomness":1,"feature":"cell","seed":9,"seamless":true}},{"id":"bigmask","kind":"image.levels","inputs":["bigcell"],"position":[240,1050],"properties":{"input_minimum":0.6,"input_maximum":1,"output_minimum":0,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"bigstars","kind":"image.math","inputs":["bigdot","bigmask"],"position":[480,450],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"halo","kind":"image.blur","inputs":["bigstars"],"position":[720,300],"properties":{"radius":10,"seamless":true}},{"id":"bloom","kind":"image.levels","inputs":["halo"],"position":[960,300],"properties":{"input_minimum":0,"input_maximum":0.35,"output_minimum":0,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"stars1","kind":"image.math","inputs":["finestars","bigstars"],"position":[720,450],"properties":{"operation":"add","value":[1,1,1,1],"channels":"rgb"}},{"id":"stars","kind":"image.math","inputs":["stars1","bloom"],"position":[1200,150],"properties":{"operation":"add","value":[1,1,1,1],"channels":"rgb"}},{"id":"galaxy","kind":"image.blend","inputs":["dusty","stars"],"position":[1680,0],"properties":{"opacity":1,"mode":"screen"}},{"id":"emit","kind":"image.levels","inputs":["galaxy"],"position":[1920,0],"properties":{"input_minimum":0.1,"input_maximum":1,"output_minimum":0,"output_maximum":1,"gamma":0.8,"clamp":true,"channels":"rgb"}},{"id":"bumps","kind":"image.math","inputs":["dustn","stars"],"position":[1440,150],"properties":{"operation":"maximum","value":[1,1,1,1],"channels":"rgb"}},{"id":"normal","kind":"image.normal","inputs":["bumps"],"position":[1680,150],"properties":{"strength":2,"height":"red","flip_y":false,"seamless":true}},{"id":"rough","kind":"image.levels","inputs":["stars"],"position":[1440,300],"properties":{"input_minimum":0,"input_maximum":1,"output_minimum":0.85,"output_maximum":0.25,"gamma":1,"clamp":true,"channels":"rgb"}}],"outputs":[{"name":"TextureID","node":"galaxy","space":"srgb"},{"name":"EmissiveMap","node":"emit","space":"srgb"},{"name":"NormalMap","node":"normal","space":"linear"},{"name":"RoughnessMap","node":"rough","space":"linear"}],"parameters":[{"name":"swirl","type":"number","default":160},{"name":"twinkle","type":"number","default":0.55}],"bindings":[{"node":"swirl","property":"strength","input":"swirl"},{"node":"finemask","property":"input_minimum","input":"twinkle"}]}]==]
local stretchyGalaxy = Instance.new("ImageGraph")
stretchyGalaxy.Name = "SeamlessGalaxy"
stretchyGalaxy.InstanceKey = "seamless-galaxy"
stretchyGalaxy.Parent = workspace
stretchyGalaxy:SetGraphDocument(SEAMLESS_GALAXY)

-- Every galaxy lattice wears this one Material.
local galaxyMaterial = Instance.new("Material")
galaxyMaterial.Name = "SeamlessGalaxyMaterial"
galaxyMaterial.ColorMap = stretchyGalaxy:GetImage("TextureID")
galaxyMaterial.EmissiveMap = stretchyGalaxy:GetImage("EmissiveMap")
galaxyMaterial.NormalMap = stretchyGalaxy:GetImage("NormalMap")
galaxyMaterial.RoughnessMap = stretchyGalaxy:GetImage("RoughnessMap")
galaxyMaterial.Parent = ReplicatedStorage

local function Galaxy(lattice: ClothLattice, uvs: Enum.ClothUVMode)
	lattice.Color = Color3.new(1, 1, 1)
	lattice.MaterialInstance = galaxyMaterial
	lattice.EmissiveStrength = 1.5
	lattice.UVMode = uvs
	lattice.TextureScale = STRETCHY_SIZE
end

local stretchyGroup = Group("Stretchy")
stretchyGroup.ShowParticles = true
stretchyGroup.Substeps = 8
stretchyGroup.Iterations = 2
stretchyGroup.Damping = 0.5

-- The two sheets the corners stretch, standing upright facing +Z.
local STRETCH_HEIGHT = 8
local function StretchCentre(k: number): Vector3
	return STRETCHY + Vector3.new(if k == 1 then -6 else 6, STRETCH_HEIGHT, 0)
end
local stretchSheets: { ClothLattice } = {}
local stretchCorners: { { Part } } = {}
for k, uvs in { Enum.ClothUVMode.Rest, Enum.ClothUVMode.Unrolled } do
	local sheet = Lattice(stretchyGroup, `Stretch{uvs.Name}`, CFrame.new(StretchCentre(k)), Vector2.new(STRETCHY_SIZE, STRETCHY_SIZE), Vector2.new(STRETCHY_CELLS, STRETCHY_CELLS), Color3.new(1, 1, 1))
	sheet.StretchMode = Enum.ClothStretchMode.Spring
	-- Stiff enough that its weight barely bows it between its corners.
	sheet.StretchStrength = 60
	Galaxy(sheet, uvs)
	local corners: { Part } = {}
	for c = 1, 4 do
		local handle = Handle(`Stretch{uvs.Name}Corner{c}`, StretchCentre(k))
		table.insert(corners, handle)
		Corner(sheet, if c % 2 == 1 then 0 else STRETCHY_CELLS - 1, if c <= 2 then 0 else STRETCHY_CELLS - 1, handle)
	end
	table.insert(stretchSheets, sheet)
	table.insert(stretchCorners, corners)
end

local function Ease(t: number): number
	return 0.5 - 0.5 * math.cos(math.clamp(t, 0, 1) * math.pi)
end

-- How far the corners have pulled a sheet out (1 to 3) and how far its top
-- has slid past its bottom, at `t`: out over 5 seconds, sheared and back
-- over 5, in over 5, in a 20 second cycle.
local function StretchAt(t: number): (number, number)
	local c = t % 20
	local scale = 1 + 2 * Ease((c - 1) / 5) - 2 * Ease((c - 13) / 5)
	local shear = math.sin(math.pi * math.clamp((c - 7) / 5, 0, 1)) * 0.3 * STRETCHY_SIZE * scale
	return scale, shear
end

-- Hanging: a Spring sheet on a bar, over a ball just behind it.
local HANG = STRETCHY + Vector3.new(-16.5, 0, 0)
local HANG_TOP = 11
local HANG_COLUMNS, HANG_ROWS, HANG_LENGTH = 10, 16, 5
local hangBar = Handle("HangBar", HANG + Vector3.new(0, HANG_TOP, 0))
hangBar.Size = Vector3.new(3.4, 0.3, 0.3)
local HANG_BALL_RADIUS = 1.5
local hangBall = Ball("HangBall", HANG + Vector3.new(0, 7, -1.2), HANG_BALL_RADIUS * 2, Color3.fromRGB(230, 200, 90))
local hanging = Lattice(stretchyGroup, "Hanging", CFrame.new(HANG + Vector3.new(0, HANG_TOP - HANG_LENGTH / 2, 0)), Vector2.new(3, HANG_LENGTH), Vector2.new(HANG_COLUMNS, HANG_ROWS), Color3.new(1, 1, 1))
hanging.StretchMode = Enum.ClothStretchMode.Spring
Galaxy(hanging, Enum.ClothUVMode.Unrolled)
Edge(hanging, Enum.ClothEdge.Top, hangBar)

-- Fixed: a sheet on two handles whose cells are resized live.
local FIXED = STRETCHY + Vector3.new(16.5, 0, 0)
local FIXED_TOP, FIXED_CELLS = 11, 9
local fixedBase = STRETCHY_SIZE / (FIXED_CELLS - 1)
local fixed = Lattice(stretchyGroup, "Fixed", CFrame.new(FIXED + Vector3.new(0, FIXED_TOP - STRETCHY_SIZE / 2, 0)), Vector2.new(STRETCHY_SIZE, STRETCHY_SIZE), Vector2.new(FIXED_CELLS, FIXED_CELLS), Color3.new(1, 1, 1))
Galaxy(fixed, Enum.ClothUVMode.Unrolled)
local fixedHands: { Part } = {}
for k = 1, 2 do
	local side = if k == 1 then -1 else 1
	local handle = Handle(`FixedHand{k}`, FIXED + Vector3.new(side * STRETCHY_SIZE / 2, FIXED_TOP, 0))
	table.insert(fixedHands, handle)
	Corner(fixed, if k == 1 then 0 else FIXED_CELLS - 1, FIXED_CELLS - 1, handle)
end

-- The fixed sheet's cell size as a share of its own, at `t`.
local function FixedScale(t: number): number
	return 1.1 + 0.5 * math.sin(t * 2 * math.pi / 10)
end

-- Every link of a `columns` x `rows` sheet along its rows and columns, with
-- its length in studs and in UV.
local function EachEdge(sheet: ClothLattice, columns: number, rows: number, visit: (number, number, boolean) -> ())
	local p, uv = sheet:GetParticles(), sheet:GetParticleUVs()
	if #p < columns * rows or #uv < columns * rows then
		return
	end
	for r = 0, rows - 1 do
		for c = 0, columns - 1 do
			local i = r * columns + c + 1
			if c + 1 < columns then
				visit((p[i + 1] - p[i]).Magnitude, (uv[i + 1] - uv[i]).Magnitude, true)
			end
			if r + 1 < rows then
				visit((p[i + columns] - p[i]).Magnitude, (uv[i + columns] - uv[i]).Magnitude, false)
			end
		end
	end
end

-- A stretched sheet's size along its links, how many rest-size images a
-- rest-size span of it carries (1 while texels keep their size), and the
-- spread of UV per stud, the largest over the smallest, by edge and by cell
-- area (shear shrinks a cell's area but not its edges).
local function SheetReport(sheet: ClothLattice): string
	local n = STRETCHY_CELLS
	local across, along, rows, columns = 0, 0, 0, 0
	local lowest, highest, total, count = math.huge, 0, 0, 0
	EachEdge(sheet, n, n, function(studs: number, uv: number, isRow: boolean)
		if isRow then
			across += studs
			rows += 1
		else
			along += studs
			columns += 1
		end
		local rate = uv / math.max(studs, 1e-6)
		lowest, highest = math.min(lowest, rate), math.max(highest, rate)
		total += rate
		count += 1
	end)
	if count == 0 then
		return "not stepped yet"
	end
	local p, uv = sheet:GetParticles(), sheet:GetParticleUVs()
	local cellLow: number, cellHigh: number = math.huge, 0
	for r = 0, n - 2 do
		for c = 0, n - 2 do
			local i = r * n + c + 1
			local a, b, d, e = p[i], p[i + 1], p[i + n], p[i + n + 1]
			local world = (b - a):Cross(e - a).Magnitude / 2 + (e - a):Cross(d - a).Magnitude / 2
			local ua, ub, ud, ue = uv[i], uv[i + 1], uv[i + n], uv[i + n + 1]
			local flat = (ub - ua):Cross(ue - ua).Magnitude / 2 + (ue - ua):Cross(ud - ua).Magnitude / 2
			local rate: number = math.sqrt(flat / math.max(world, 1e-9))
			cellLow, cellHigh = math.min(cellLow, rate), math.max(cellHigh, rate)
		end
	end
	local width = across / rows * (n - 1)
	local height = along / columns * (n - 1)
	return `{string.format("%.2f", width)} x {string.format("%.2f", height)} studs, {string.format("%.2f", total / count * STRETCHY_SIZE)} images per {STRETCHY_SIZE} studs, UV per stud spread {string.format("%.3f", highest / lowest)} by edge, {string.format("%.3f", cellHigh / cellLow)} by cell`
end

local function MeasureStretchy(now: number)
	local scale, shear = StretchAt(now)
	print(`stretchy: corners at {string.format("%.2f", scale)}x, shear {string.format("%.2f", shear)}; rest sheet {SheetReport(stretchSheets[1])}; unrolled sheet {SheetReport(stretchSheets[2])}`)
	local hangLength = 0
	EachEdge(hanging, HANG_COLUMNS, HANG_ROWS, function(studs: number, _uv: number, isRow: boolean)
		if not isRow then
			hangLength += studs / HANG_COLUMNS
		end
	end)
	print(`stretchy: hanging StretchStrength {string.format("%.1f", hanging.StretchStrength)}, {string.format("%.2f", hangLength)} studs long (rest {HANG_LENGTH}), CollideParticles {hanging.CollideParticles}, deepest inside the ball {string.format("%.3f", Deepest(hanging:GetParticles(), hangBall.Position, HANG_BALL_RADIUS))}`)
	local rowLinks, columnLinks, rowCount, columnCount = 0, 0, 0, 0
	EachEdge(fixed, FIXED_CELLS, FIXED_CELLS, function(studs: number, _uv: number, isRow: boolean)
		if isRow then
			rowLinks += studs
			rowCount += 1
		else
			columnLinks += studs
			columnCount += 1
		end
	end)
	if rowCount > 0 then
		print(`stretchy: fixed cells asked {string.format("%.3f", fixed.CellWidth)} x {string.format("%.3f", fixed.CellHeight)}, held {string.format("%.3f", rowLinks / rowCount)} x {string.format("%.3f", columnLinks / columnCount)}`)
	end
end

local stretchyMeasured = 0
-- Moves the stretchy station's handles, retunes its lattices, and prints
-- its measures every two seconds.
local function StepStretchy(now: number)
	local scale, shear = StretchAt(now)
	for k, corners in stretchCorners do
		local half = STRETCHY_SIZE / 2 * scale
		for c, handle in corners do
			local top = c > 2
			local x = (if c % 2 == 1 then -half else half) + (if top then shear else -shear) / 2
			handle.Position = StretchCentre(k) + Vector3.new(x, if top then half else -half, 0)
		end
	end

	hanging.StretchStrength = 16 - 14 * math.cos(now * 2 * math.pi / 8)
	hanging.CollideParticles = (now - 1) % 12 < 8

	local cell = fixedBase * FixedScale(now)
	fixed.CellWidth = cell
	fixed.CellHeight = cell
	for k, handle in fixedHands do
		local side = if k == 1 then -1 else 1
		handle.Position = FIXED + Vector3.new(side * cell * (FIXED_CELLS - 1) / 2, FIXED_TOP, 0)
	end

	if now - stretchyMeasured > 2 then
		stretchyMeasured = now
		MeasureStretchy(now)
	end
end

local function Measure(now: number)
	-- Trampoline: bricks under the sheet (below the sheet particle nearest
	-- them across), how far it sags, its largest stretch.
	local sheet = trampoline:GetParticles()
	local below = 0
	for _, brick in bricks do
		local p = brick.Position
		local q = p - TRAMPOLINE
		if math.abs(q.X) < TRAMPOLINE_SIZE / 2 and math.abs(q.Z) < TRAMPOLINE_SIZE / 2 then
			local nearest, height = math.huge, math.huge
			for _, s in sheet do
				local d = (s.X - p.X) ^ 2 + (s.Z - p.Z) ^ 2
				if d < nearest then
					nearest, height = d, s.Y
				end
			end
			if p.Y < height - 0.3 then
				below += 1
			end
		end
	end
	local sag = 0
	for _, p in sheet do
		sag = math.max(sag, TRAMPOLINE.Y + 5 - p.Y)
	end
	print(`trampoline: {#bricks} bricks, {below} through the sheet, sag {string.format("%.2f", sag)}, largest stretch {string.format("%.1f", Strain(trampoline, 30, 30, TRAMPOLINE_SIZE / 29, TRAMPOLINE_SIZE / 29) * 100)}%`)
	-- Layers: the coat's crown over the shirt's.
	local shirt, coat = layerCloths[1]:GetDeformedVertices(), layerCloths[2]:GetDeformedVertices()
	print(`layers: coat crown {string.format("%.3f", Top(coat) - Top(shirt))} above the shirt's (both thicknesses 0.12), shirt deepest inside the ball {string.format("%.3f", Deepest(shirt, layerBall.Position, 2))}`)
	-- Pinch: how far the sheet strays from the middle of the fold.
	local widest = 0
	for _, p in pinchCloth:GetDeformedVertices() do
		local local_ = p - PINCH_CENTRE
		if math.abs(local_.Y) < 0.8 and math.abs(local_.Z) < 0.8 then
			widest = math.max(widest, math.abs(local_.X))
		end
	end
	print(`pinch: halves {string.format("%.2f", PinchGap(now) * 2 - 3)} apart, sheet strays {string.format("%.3f", widest)} from the middle`)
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
	for k, hung in sheets do
		on[k] = if Top(hung:GetParticles()) > 7.5 then "on" else "off"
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
	-- Trampoline: a brick every quarter second for half a minute.
	if #bricks < BRICK_COUNT and elapsed > #bricks * BRICK_PERIOD + 1 then
		FireBrick(#bricks + 1)
	end
	-- Tablecloth: pull, put back, yank; the cups' travel against the pull's.
	puller.Position = PullerAt(elapsed)
	local cycle = elapsed % 12
	local phase = if cycle < 8 then "slow" elseif cycle < 9 then "back" else "yank"
	if phase ~= tablePhase then
		if tablePhase == "slow" or tablePhase == "yank" then
			local moved = 0
			for k, cup in cups do
				moved += (cup.Position - cupStart[k]).Magnitude / #cups
			end
			print(`tablecloth: {tablePhase} pull of {if tablePhase == "slow" then 2.4 else 9} studs moved the cups {string.format("%.2f", moved)} on average`)
		end
		-- Both pulls end with the handle put back at once, and the cloth and
		-- cups with it, so a cup is moved by a pull and never by the return.
		if phase ~= "yank" then
			tablecloth:Reset()
			PlaceCups()
		end
		for k, cup in cups do
			cupStart[k] = cup.Position
		end
		tablePhase = phase
	end
	-- Pinch: the two halves close and open.
	PlacePinch(PinchGap(elapsed))
	spinAngle += SpinRate(elapsed) * 2 * math.pi * dt
	spinBall.CFrame = CFrame.new(SPIN_CENTRE) * CFrame.Angles(0, spinAngle, 0)
	StepStretchy(elapsed)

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

-- The wring and flag storm stations' own heartbeat and measures.
local stationElapsed, stationMeasured, wringFrame = 0, 0, 0
RunService.Heartbeat:Connect(function(dt: number)
	stationElapsed += dt
	for k, hand in wringHands do
		hand.CFrame = WringHand(if k == 1 then -1 else 1, stationElapsed)
	end
	-- Every other frame, so a crossing still shows as a change of side.
	wringFrame += 1
	if wringFrame % 2 == 0 then
		local a, b = towels[1]:GetParticles(), towels[2]:GetParticles()
		if #a == WRING_COLUMNS * WRING_ROWS and #b == #a then
			local now = {}
			wringCrossed += WringCrossings(a, b, "a", 0.16, now) + WringCrossings(b, a, "b", 0.16, now)
			wringSides = now
		end
	end

	flagGroup.Wind = StormWind(stationElapsed)
	stormEnergy, stormFarthest = 0, 0
	for _, lattice in { flag, stormSheet } do
		local now = lattice:GetParticles()
		local last = stormLast[lattice]
		local mass = lattice.Mass / math.max(#now, 1)
		for i, p in now do
			if p ~= p or p.Magnitude > 1e6 then
				stormBroken = true
			end
			stormFarthest = math.max(stormFarthest, (p - FLAG).Magnitude)
			if last and last[i] and dt > 0 then
				local v = (p - last[i]) / dt
				stormEnergy += 0.5 * mass * v:Dot(v)
			end
		end
		stormLast[lattice] = now
	end

	if stationElapsed - stationMeasured > 2 then
		stationMeasured = stationElapsed
		local towelStretch = 0
		for _, towel in towels do
			towelStretch = math.max(towelStretch, (Strain(towel, WRING_COLUMNS, WRING_ROWS, WRING_LENGTH / (WRING_COLUMNS - 1), WRING_WIDTH / (WRING_ROWS - 1))))
		end
		print(`wring ({SOLVER}): {wringCrossed} particles crossed the other towel so far, largest stretch {string.format("%.1f", towelStretch * 100)}%`)
		local wind = StormWind(stationElapsed)
		print(`flag storm ({SOLVER}): wind {string.format("%.0f", wind.Magnitude)} studs a second toward {string.format("%.0f", math.deg(math.atan2(wind.Z, wind.X)))} degrees, energy {string.format("%.1f", stormEnergy)}, farthest particle {string.format("%.1f", stormFarthest)} from the stand{if stormBroken then ", BLOWN UP" else ""}`)
	end
end)

-- Every station's cloth steps with SOLVER.
for _, item in workspace:GetDescendants() do
	if item:IsA("ClothGroup") or item:IsA("MeshCloth") then
		(item :: any).Solver = SOLVER_ENUM
	end
end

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
	wring = CFrame.lookAt(WRING_AXIS + Vector3.new(3, 2.5, 8), WRING_AXIS),
	["flag storm"] = CFrame.lookAt(FLAG + Vector3.new(2, 8, 18), FLAG + Vector3.new(1, 5, 0)),
	trampoline = CFrame.lookAt(TRAMPOLINE + Vector3.new(12, 12, 14), TRAMPOLINE + Vector3.new(0, 4, 0)),
	tablecloth = CFrame.lookAt(TABLE + Vector3.new(8, 9, 9), TABLE + Vector3.new(0, 4, 0)),
	layers = CFrame.lookAt(LAYERS + Vector3.new(0, 7, 10), LAYERS + Vector3.new(0, 3, 0)),
	pinch = CFrame.lookAt(PINCH_CENTRE + Vector3.new(-3.5, 3, 5), PINCH_CENTRE),
	turntable = CFrame.lookAt(TURN + Vector3.new(0, 7.5, 7), TURN + Vector3.new(0, 4.5, 0)),
	fringe = CFrame.lookAt(FRINGE + Vector3.new(0, 6.5, 6), FRINGE + Vector3.new(0, 5.5, 0)),
	stretchy = CFrame.lookAt(STRETCHY + Vector3.new(0, 9, 24), STRETCHY + Vector3.new(0, 9.5, 0)),
}
local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "ClothBenchCamera")
eye:SetAttribute("FieldOfView", 60)
eye:SetAttribute("CFrame", VIEWS[VIEW] or VIEWS.overview)

if FOCUS and VIEWS[VIEW] then
	-- The point the view looks at: a little ahead of the eye along its look.
	local view = VIEWS[VIEW] :: CFrame
	local target = view.Position + view.LookVector * 14
	for _, item in workspace:GetDescendants() do
		local place: Vector3? = nil
		if item:IsA("ClothGroup") then
			local lattice = item:FindFirstChildWhichIsA("ClothLattice")
			place = if lattice then (lattice :: any).CFrame.Position else nil
		elseif item:IsA("MeshCloth") or item:IsA("MeshSoftBody") or item:IsA("SoftTissue") or item:IsA("ClothStrand") then
			local parent = item.Parent
			place = if parent ~= nil and parent:IsA("BasePart") then (parent :: BasePart).Position else nil
		end
		if place and (place - target).Magnitude > 15 then
			(item :: any).Enabled = false
		end
	end
end
