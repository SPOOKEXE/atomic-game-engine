--!strict
--!native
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
--   catch net a net held along its sides and top between two posts, a free
--             ball thrown into it every four seconds at 15 and then 40 studs
--             a second; it pushes the ball, takes its speed and keeps it
--   tear wall the same net with TearStretch, a ball driven through it at 80
--             studs a second: it cuts a hole and the scrap falls free
--   shared ball two small flat nets side by side, a free ball dropped on
--             the gap between them so it rests on both
--   metal    a heavy, unstretching sheet (MeshCloth, Metal material) and a
--             light silk one dropped over two balls side by side, to compare
--             how weight and stiffness drape
--   soft ball a soft ball (MeshSoftBody) in a cloth cover sewn at its poles,
--             thrown up with a spin every 8.5 seconds; it bounces, the soft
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
--   flag field 64 flags of 32 x 32 on poles in gusting wind, which nothing
--             but the picture depends on, so a client solves them on the GPU
--   weight ladder a trampoline and balls of 0.5 to 16 kg dropped on it one
--             after another from 20 studs: each stretches it more, all but
--             the heaviest bounce, the heaviest tears it and falls through
--
-- Every station checks one promise and prints `PASS <station>: <numbers>` or
-- `FAIL <station>: <numbers>`; the e2e case `ClothBench stations pass` fails
-- on any FAIL and on a station that says nothing in 30 seconds. It leaves the
-- weight ladder out, whose first verdict comes 9 seconds in and its tear's
-- about 50 (cloth-pieces.md D6). Each threshold's comment says where it comes
-- from.
--
-- Run with `client --script examples/ClothBench/ClothBench.luau`. `VIEW` picks
-- the camera: "overview" or a station's name; V in the client steps through
-- them. `SHOW_PARTICLES` draws every simulated particle as a sphere of the
-- size it collides at (white free, red pinned, yellow touching), so clipping
-- between them shows. `SOLVER` steps every station's cloth with XPBD or VBD,
-- but the wring's, whose promise is VBD's.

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

-- The fall every measure here was taken at, twenty times what parts get.
local CLOTH_GRAVITY = Vector3.new(0, -196.2, 0)

local function Group(name: string): ClothGroup
	local group = Instance.new("ClothGroup")
	group.Gravity = CLOTH_GRAVITY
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

-- The stations whose cloth this run steps and judges, named in Workspace's
-- ClothBenchStations attribute ("tablecloth, flag field"); every one when it
-- is unset. The e2e case runs each in a world of its own, side by side.
local ONLY: { [string]: boolean }? = nil
do
	local listed = workspace:GetAttribute("ClothBenchStations")
	if type(listed) == "string" and listed ~= "" then
		local only: { [string]: boolean } = {}
		for name in string.gmatch(listed, "[^,]+") do
			only[(string.gsub(name, "^%s*(.-)%s*$", "%1"))] = true
		end
		ONLY = only
	end
end

-- Prints a station's verdict. The e2e case reads these lines.
local function Verdict(station: string, ok: boolean, numbers: string)
	if ONLY and not ONLY[station] then
		return
	end
	print(`{if ok then "PASS" else "FAIL"} {station}: {numbers}`)
end

-- Which station built each cloth, strand and soft body: the one building
-- when it was made. `BuildStation` closes the last station and opens the
-- next (none at the end).
local stationOf: { [Instance]: string } = {}
local building: string? = nil
local function BuildStation(name: string?)
	if building ~= nil then
		for _, item in workspace:GetDescendants() do
			if stationOf[item] == nil and (item:IsA("ClothGroup") or item:IsA("MeshCloth") or item:IsA("MeshSoftBody") or item:IsA("SoftTissue") or item:IsA("ClothStrand")) then
				stationOf[item] = building
			end
		end
	end
	building = name
end

local function Fixed3(x: number): string
	return string.format("%.3f", x)
end

-- Where particle (column, row) of a lattice is built: rows run up its
-- Height, so row Rows - 1 is the top edge.
local function Built(lattice: ClothLattice, column: number, row: number): Vector3
	local x = (column / (lattice.Columns - 1) - 0.5) * lattice.Width
	local y = (row / (lattice.Rows - 1) - 0.5) * lattice.Height
	return lattice.CFrame:PointToWorldSpace(Vector3.new(x, y, 0))
end

-- The furthest any particle in `columns` or `rows` is from where it was
-- built: what anchors that hold their particles still let them drift. 0
-- while the lattice has no particles, as on the beat it is put back.
local function EdgeError(lattice: ClothLattice, columns: { number }, rows: { number }): number
	local p = lattice:GetParticles()
	local C, R = lattice.Columns, lattice.Rows
	if #p < C * R then
		return 0
	end
	local worst = 0
	for r = 0, R - 1 do
		for c = 0, C - 1 do
			if table.find(columns, c) or table.find(rows, r) then
				worst = math.max(worst, (p[r * C + c + 1] - Built(lattice, c, r)).Magnitude)
			end
		end
	end
	return worst
end

Block("Floor", Vector3.new(0, -0.5, 0), Vector3.new(96, 1, 40), GREY)

BuildStation("lengths")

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

BuildStation("glide")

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

BuildStation("rubbing")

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

-- A net 8 x 6 studs of 32 x 24 particles between two posts and a bar, its
-- left, right and top edges held: the catch net and the tear wall.
local function PostedNet(name: string, at: Vector3, color: Color3): (ClothGroup, ClothLattice)
	local leftPost = Block(`{name}PostLeft`, at + Vector3.new(-4.25, 3.75, 0), Vector3.new(0.5, 7.5, 0.5), IRON)
	local rightPost = Block(`{name}PostRight`, at + Vector3.new(4.25, 3.75, 0), Vector3.new(0.5, 7.5, 0.5), IRON)
	local bar = Block(`{name}Bar`, at + Vector3.new(0, 7.25, 0), Vector3.new(9, 0.3, 0.3), IRON)
	bar.CanCollide = false
	local group = Group(name)
	group.CollideWithParts = true
	group.Substeps = 12
	group.Iterations = 4
	group.Thickness = 0.05
	local lattice = Lattice(group, name, CFrame.new(at + Vector3.new(0, 4, 0)), Vector2.new(8, 6), Vector2.new(32, 24), color)
	lattice.Elasticity = 0.15
	lattice.Rigidity = 0.02
	Edge(lattice, Enum.ClothEdge.Left, leftPost)
	Edge(lattice, Enum.ClothEdge.Right, rightPost)
	Edge(lattice, Enum.ClothEdge.Top, bar)
	return group, lattice
end

-- A free ball of 1.6 studs.
local function FreeBall(name: string, at: Vector3, color: Color3): Part
	local ball = Instance.new("Part")
	ball.Name = name
	ball.Shape = Enum.PartType.Ball
	ball.Size = Vector3.new(1.6, 1.6, 1.6)
	ball.Position = at
	ball.Color = color
	ball.Anchored = false
	ball.Parent = workspace
	return ball
end

BuildStation("catch net")

-- Catch net: a free ball thrown into the net's middle from 1.6 studs in
-- front of it, every four seconds, at 15 and then 40 studs a second; the
-- net pushes it (PushParts) and never tears. As the deform case `ball thrown
-- into an anchored net is caught`. Judged two seconds after each throw (the
-- deform case's window) on the plan's promises P1 to P3: every held edge
-- particle within 0.001 of its post, the ball centre no more than 2.5 past
-- the net's plane, and back out at no more than 15% of the speed it came in
-- at. Returns the station's heartbeat.
local CATCH = Vector3.new(12, 0, 0)
local function CatchNetStation(): (number) -> ()
	local centre = CATCH + Vector3.new(0, 4, 0)
	local group, net = PostedNet("CatchNet", CATCH, Color3.fromRGB(235, 235, 225))
	group.PushParts = true
	-- The deform case's rebound at Damping 0.01 at 30 ticks a second, so
	-- under XPBD on a 30 tick server the net steps as one typed with Damping
	-- 0.01 to the bit: it keeps 1% of its speed a second, and the links give
	-- back little of what the ball stretched them by. Here the ball comes
	-- back at 10.8% from 15 studs a second at 30 and 60 ticks, and at 3.6%
	-- (30) and 3.7% (60) from 40.
	group.Bounciness = 0.111
	local SPEEDS, PERIOD, HANG, WINDOW = { 15, 40 }, 4, 0.5, 2
	local PARK = CATCH + Vector3.new(6, 0.8, 4)
	local ball = FreeBall("CatchBall", PARK, Color3.fromRGB(200, 40, 40))
	local throws, speed = 0, 0
	local clock, thrown, judged = math.huge, false, false
	-- Since the net was put back: anchor drift, the ball centre's furthest
	-- past the net's plane and its fastest back out (+z).
	local anchor, depth, rebound = 0, 0, 0
	return function(dt: number)
		clock += dt
		if clock >= PERIOD then
			clock, thrown, judged = 0, false, false
			net:Reset()
			ball.CFrame = CFrame.new(PARK)
			ball:SetLinearVelocity(Vector3.zero)
			ball:SetAngularVelocity(Vector3.zero)
			anchor, depth, rebound = 0, 0, 0
		end
		anchor = math.max(anchor, EdgeError(net, { 0, net.Columns - 1 }, { net.Rows - 1 }))
		if not thrown and clock >= HANG then
			thrown = true
			throws += 1
			speed = SPEEDS[(throws - 1) % #SPEEDS + 1]
			ball.CFrame = CFrame.new(centre + Vector3.new(0, 0, 1.6))
			ball:SetLinearVelocity(Vector3.new(0, 0, -speed))
			ball:SetAngularVelocity(Vector3.zero)
		end
		if not thrown then
			return
		end
		depth = math.max(depth, centre.Z - ball.Position.Z)
		rebound = math.max(rebound, ball:GetLinearVelocity().Z)
		if judged or clock < HANG + WINDOW then
			return
		end
		judged = true
		local ok = anchor <= 0.001 and depth <= 2.5 and rebound <= 0.15 * speed
		Verdict("catch net", ok, `at {speed} studs a second: anchors within {string.format("%.2e", anchor)} of their posts, ball {string.format("%.2f", depth)} past the plane, back out at {string.format("%.2f", rebound)} ({string.format("%.1f", rebound / speed * 100)}% of its speed)`)
	end
end
local CatchNet = CatchNetStation()

BuildStation("tear wall")

-- Tear wall: a Fixed net that tears past 1.35 times its rest length, and a
-- ball driven along -z through its middle at 80 studs a second every four
-- seconds (at 15 it only slits it). Judged a second after the shot's first
-- tear on P5's promise for the bench: links tore, some particles lie at the
-- posts' feet (the net's own bottom edge hangs a stud up, so only torn-off
-- cloth gets within 0.25 of the floor), and none is within 0.5 of the ball.
local TEAR = Vector3.new(12, 0, -16)
local function TearWallStation(): (number) -> ()
	local centre = TEAR + Vector3.new(0, 4, 0)
	local _, wall = PostedNet("TearWall", TEAR, Color3.fromRGB(235, 225, 200))
	wall.TearStretch = 1.35
	local SPEED, PERIOD, FROM = 80, 4, 10
	local ball = Ball("TearBall", centre + Vector3.new(0, 0, FROM), 1.6, Color3.fromRGB(200, 40, 40))
	-- When this shot's first link tore, and whether its verdict is out.
	local clock, first: number?, judged = math.huge, nil, false
	return function(dt: number)
		clock += dt
		if clock >= PERIOD then
			clock, first, judged = 0, nil, false
			wall:Reset()
		end
		ball.Position = centre + Vector3.new(0, 0, math.max(FROM - clock * SPEED, -FROM))
		local torn = wall:GetTornCount()
		if first == nil and torn > 0 then
			first = clock
		end
		local tore = first
		local due = if tore ~= nil then clock >= tore + 1 else clock >= 2
		if judged or not due then
			return
		end
		judged = true
		local lowest, nearest = math.huge, math.huge
		for _, p in wall:GetParticles() do
			lowest = math.min(lowest, p.Y)
			nearest = math.min(nearest, (p - ball.Position).Magnitude - 0.8)
		end
		local ok = torn > 0 and lowest < TEAR.Y + 0.25 and nearest >= 0.5
		Verdict("tear wall", ok, `at {SPEED} studs a second: {torn} links torn, lowest particle {string.format("%.2f", lowest - TEAR.Y)} over the posts' feet, nearest {string.format("%.2f", nearest)} from the ball a second after the first tear`)
	end
end
local TearWall = TearWallStation()

BuildStation("shared ball")

-- Shared ball: two flat nets 4 studs square side by side, half a stud
-- apart, each in its own group and held on its three outer sides, and a
-- free ball dropped on the gap every four seconds: the free edges sag under
-- it together, so it rests on both at once.
-- Judged three seconds after each drop: the ball met both nets (each had a
-- particle within its Thickness and 0.1 of the ball's surface), never sank
-- its radius below their plane, still lies over them, and both nets' held
-- edges stayed within 0.001 of where they were built. It need not be still:
-- a ball held by two sides rolls along the trough (the plan's U3).
local SHARED = Vector3.new(-19, 0, -12)
local function SharedBallStation(): (number) -> ()
	local HEIGHT, SIZE, CELLS, PERIOD = 4, 4, 16, 4
	-- Each net and the column of its outer held edge.
	local nets: { ClothLattice } = {}
	local outer: { number } = {}
	for k, side in { -1, 1 } do
		local centre = SHARED + Vector3.new(side * (SIZE / 2 + 0.25), HEIGHT, 0)
		for _, z in { -1, 1 } do
			local rail = Block(`Shared{k}Rail{z}`, centre + Vector3.new(0, -0.15, z * (SIZE / 2 + 0.15)), Vector3.new(SIZE, 0.3, 0.3), IRON)
			rail.CanCollide = false
		end
		local group = Group(`Shared{k}`)
		group.PushParts = true
		group.Substeps = 12
		group.Iterations = 4
		group.Thickness = 0.05
		local sheet = Lattice(group, `SharedNet{k}`, CFrame.new(centre) * FLAT, Vector2.new(SIZE, SIZE), Vector2.new(CELLS, CELLS), Color3.fromRGB(235, 235, 225))
		sheet.Elasticity = 0.15
		sheet.Rigidity = 0.02
		for _, edge in { Enum.ClothEdge.Top, Enum.ClothEdge.Bottom, if side < 0 then Enum.ClothEdge.Left else Enum.ClothEdge.Right } do
			Edge(sheet, edge, nil)
		end
		table.insert(nets, sheet)
		table.insert(outer, if side < 0 then 0 else CELLS - 1)
	end
	for _, x in { -1, 1 } do
		Block(`SharedLeg{x}`, SHARED + Vector3.new(x * (SIZE + 0.5), HEIGHT / 2, 0), Vector3.new(0.3, HEIGHT, 0.3), IRON)
	end
	local DROP, ROWS = SHARED + Vector3.new(0, HEIGHT + 2.5, 0), { 0, CELLS - 1 }
	local ball = FreeBall("SharedBall", DROP, Color3.fromRGB(240, 160, 40))
	local clock, judged = math.huge, false
	-- Since the drop: anchor drift, the ball centre's lowest from the nets'
	-- plane and how near it came to each net's particles.
	local anchor, lowest, nearest = 0, math.huge, { math.huge, math.huge }
	return function(dt: number)
		clock += dt
		if clock >= PERIOD then
			clock, judged = 0, false
			for _, sheet in nets do
				sheet:Reset()
			end
			ball.CFrame = CFrame.new(DROP)
			ball:SetLinearVelocity(Vector3.zero)
			ball:SetAngularVelocity(Vector3.zero)
			anchor, lowest, nearest = 0, math.huge, { math.huge, math.huge }
		end
		for k, sheet in nets do
			anchor = math.max(anchor, EdgeError(sheet, { outer[k] }, ROWS))
			for _, p in sheet:GetParticles() do
				nearest[k] = math.min(nearest[k], (p - ball.Position).Magnitude - 0.8)
			end
		end
		lowest = math.min(lowest, ball.Position.Y - (SHARED.Y + HEIGHT))
		if judged or clock < 3 then
			return
		end
		judged = true
		local met = 0
		for k, sheet in nets do
			local group = sheet.Parent :: ClothGroup
			met += if nearest[k] <= group.Thickness + 0.1 then 1 else 0
		end
		local at = ball.Position - SHARED
		local over = math.abs(at.X) < SIZE + 0.25 and math.abs(at.Z) < SIZE / 2
		local ok = met == 2 and lowest >= -0.8 and over and anchor <= 0.001
		Verdict("shared ball", ok, `ball came {Fixed3(nearest[1])} and {Fixed3(nearest[2])} from the two nets, lowest {string.format("%.2f", lowest)} from their plane, now at ({string.format("%.2f, %.2f", at.X, at.Z)}) {if over then "over" else "off"} them at {string.format("%.2f", ball:GetLinearVelocity().Magnitude)} studs a second; anchors within {string.format("%.2e", anchor)}`)
	end
end
local SharedBall = SharedBallStation()

BuildStation("metal")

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
	cloth.Gravity = CLOTH_GRAVITY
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

BuildStation("soft ball")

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
coverCloth.Gravity = CLOTH_GRAVITY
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
-- The ball bounces to rest at its resting height, to the hundredth, 8.03 s
-- after a throw (60 ticks a second), so a throw is judged at the next.
local THROW_PERIOD = 8.5
-- The spins the ball is thrown with, in turn, so every run throws alike. A
-- spin about a level axis rolls the ball away as it lands, 3 studs a radian
-- a second, and with random spins it rolled off the floor's edge, 6 studs
-- from the station, on the third or fourth throw; spun about the vertical it
-- comes down where it went up.
local SOFT_SPINS = { 1, -2, 8, -5, 4, -8 }
local softThrows = 0

-- The second row, on a floor of its own behind the first.
Block("BackFloor", Vector3.new(0, -0.5, 40), Vector3.new(96, 1, 36), GREY)

BuildStation("trampoline")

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
-- A brick the sheet throws over its rim leaves the station once it is this
-- far out across the floor, past the ring the bricks are fired from (7.2):
-- one bounced 22 studs onto the tablecloth and knocked a cup 2.5 studs during
-- the yank. The nearest other station is 22 studs off.
local BRICK_RANGE = 12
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

BuildStation("tablecloth")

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
-- A 10 second cycle: settle 1 s, a slow pull of 2.4 studs over 6 s (the near
-- cups stop short of the table's edge), put back at 8 s, then a yank of 9
-- studs in 0.15 s at 9 s, judged as the cycle ends: the cups are still 0.6 s
-- after the yank ends (60 ticks a second). Workspace's
-- ClothBenchTableclothYank starts the cycle at its put-back, so the first
-- verdict is a yank's, at 2 s; the e2e case judges the slow pull and the
-- yank in a world each.
local TABLE_YANK_AT, TABLE_CYCLE = 9, 10
local TABLE_FROM = if workspace:GetAttribute("ClothBenchTableclothYank") == true then 8 else 0
local function PullerAt(t: number): Vector3
	local c = (t + TABLE_FROM) % TABLE_CYCLE
	local start = TABLE + Vector3.new(5, TABLE_TOP + 0.1, 0)
	if c < 1 then
		return start
	elseif c < 7 then
		return start + Vector3.new((c - 1) * 0.4, 0, 0)
	elseif c < 8 then
		return start + Vector3.new(2.4, 0, 0)
	elseif c < TABLE_YANK_AT then
		return start
	end
	return start + Vector3.new(math.min((c - TABLE_YANK_AT) / 0.15, 1) * 9, 0, 0)
end
local cupStart: { Vector3 } = {}
local tablePhase = ""

BuildStation("layers")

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
	cloth.Gravity = CLOTH_GRAVITY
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

BuildStation("pinch")

-- Pinch: one body of two spheres, labelled 1 and 2 in attribute 0's fourth
-- component, closing until they overlap 0.2, a sheet between them.
local PINCH = Vector3.new(32, 0, 40)
local PINCH_CENTRE = PINCH + Vector3.new(0, 5, 0)
local pinchMesh = Instance.new("EditableMesh")
pinchMesh.Parent = ReplicatedStorage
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

BuildStation("spinner")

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

BuildStation("wring")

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

BuildStation("flag storm")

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

BuildStation("turntable")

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
skirtCloth.Gravity = CLOTH_GRAVITY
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
	strand.Gravity = CLOTH_GRAVITY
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
-- The furthest any of `points` is from the post's axis.
local function FromAxis(points: { Vector3 }): number
	local furthest = 0
	for _, p in points do
		local d = Vector3.new(p.X - TURN.X, 0, p.Z - TURN.Z).Magnitude
		furthest = math.max(furthest, if d ~= d then math.huge else d)
	end
	return furthest
end
-- Furthest from the axis over the current mode, and whether its verdict is
-- out.
local turnReach = { Skirt = 0, Fringe = 0 }
local turnJudged = false
-- A turntable mode's verdict, 3.5 seconds into its 4 (1.5 after the post
-- last reversed). Nothing is flung off: every skirt vertex stays within
-- its waist radius plus its slant length of the axis (it cannot reach
-- further without stretching), and every fringe particle within the ring
-- plus the strand's length. CentrifugalScale is the measured promise: at 0,
-- with the turn carried or limited, the fringe hangs at the ring (mean
-- radius within 0.1 of it; 0.75 to 0.80 measured); at 1 it is flung out
-- past the ring by more than 0.3 (1.41 to 1.44 measured against 0.8). With
-- the inertia block off the turn itself flings the fringe, so only the
-- reach is held there.
local SKIRT_REACH = SKIRT_RADIUS + math.sqrt((SKIRT_HEM - SKIRT_RADIUS) ^ 2 + SKIRT_LENGTH ^ 2)
local FRINGE_REACH = FRINGE_RING + FRINGE_LENGTH
local function TurntableVerdict()
	local mode = TURN_MODES[turnMode]
	local radius = FringeRadius()
	local held = turnReach.Skirt <= SKIRT_REACH * 1.05 and turnReach.Fringe <= FRINGE_REACH * 1.05
	local hangs = true
	if mode.Limit > 0 then
		hangs = if mode.Centrifugal == 0 then math.abs(radius - FRINGE_RING) <= 0.1 else radius > FRINGE_RING + 0.3
	end
	local limit = if mode.Limit > 0 then string.format("%.2f", mode.Limit) else "off"
	Verdict("turntable", held and hangs, `[{mode.Name}, centrifugal {mode.Centrifugal}] fringe mean radius {string.format("%.2f", radius)} (ring {FRINGE_RING}); furthest from the axis: skirt {string.format("%.2f", turnReach.Skirt)} (reach {string.format("%.2f", SKIRT_REACH)}), fringe {string.format("%.2f", turnReach.Fringe)} (reach {string.format("%.2f", FRINGE_REACH)}); fastest relative to the post: skirt {string.format("%.2f", turnFastest.Skirt)}, fringe {string.format("%.2f", turnFastest.Fringe)} studs a second (limit {limit})`)
end
local function Turntable(t: number, dt: number)
	-- The particles read now are the last step's, taken at the angle the
	-- last heartbeat set.
	local turned = turnAngle - turnStepAngle
	turnStepAngle = turnAngle
	local skirtPoints = skirtCloth:GetDeformedVertices()
	turnFastest.Skirt = math.max(turnFastest.Skirt, RelativeFastest(skirtCloth, skirtPoints, turned, dt))
	local fringePoints = {}
	for _, strand in turnStrands do
		for _, p in strand:GetParticles() do
			table.insert(fringePoints, p)
		end
	end
	turnFastest.Fringe = math.max(turnFastest.Fringe, RelativeFastest(fringeRing, fringePoints, turned, dt))
	turnReach.Skirt = math.max(turnReach.Skirt, FromAxis(skirtPoints))
	turnReach.Fringe = math.max(turnReach.Fringe, FromAxis(fringePoints))
	if not turnJudged and t % TURN_PHASE >= 3.5 then
		turnJudged = true
		TurntableVerdict()
	end
	local mode = math.floor(t / TURN_PHASE) % #TURN_MODES + 1
	if mode ~= turnMode then
		SetTurnMode(mode)
		turnFastest.Skirt, turnFastest.Fringe = 0, 0
		turnReach.Skirt, turnReach.Fringe = 0, 0
		turnJudged = false
	end
	turnAngle += TurnRate(t) * 2 * math.pi * dt
	local spin = CFrame.new(TURN) * CFrame.Angles(0, turnAngle, 0)
	turnPost.CFrame = spin * CFrame.new(0, 3.75, 0)
	skirt.CFrame = spin * CFrame.new(0, SKIRT_CENTRE.Y - TURN.Y, 0)
	fringeRing.CFrame = spin * CFrame.new(0, FRINGE_HEIGHT, 0)
end

BuildStation("fringe")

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
-- No thread ends inside the leg: the deepest any segment sampled along its
-- length went inside the leg's capsule since the last verdict is under 0.01
-- studs (a third of a thread's radius). Measured: none inside, the nearest
-- 0.027 clear.
local function FringeVerdict()
	local inside = if fringeDeepest > 0
		then string.format("%.3f", fringeDeepest)
		else `none (the nearest {string.format("%.3f", -fringeDeepest)} clear of it)`
	Verdict("fringe", fringeDeepest < 0.01, `deepest segment inside the leg {inside}`)
	fringeDeepest = -math.huge
end
fringeDeepest = -math.huge

BuildStation("flag field")

-- Flag field: 8 x 8 poles, each flying a flag of 32 x 32 particles, 6 by 4
-- studs, by its left edge in gusts of its own phase. Nothing but the picture
-- depends on them, so a presenting client solves them on the GPU: no
-- tearing, pushing, self collision, inertia block or unrolled UVs, and no
-- script reads or pins their particles there (a read keeps a group on the
-- CPU for good). The device cloth bench times the same field.
local FIELD = Vector3.new(-40, 0, -34)
type FlagField = {
	-- The flags' groups, which stay XPBD whatever SOLVER says.
	Groups: { ClothGroup },
	-- Sets every flag's wind for `t` seconds in.
	Blow: (t: number) -> (),
	-- The verdict: every flag finite and within its width (plus 10%) of its
	-- pole's held edge. Reads every flag's particles.
	Judge: () -> (),
}
local function FlagFieldStation(): FlagField
	local SIDE, ACROSS, DEEP = 8, 9, 8
	local WIDTH, HEIGHT, TOP = 6, 4, 12
	Block("FieldFloor", FIELD + Vector3.new((SIDE - 1) * ACROSS / 2 + 3, -0.5, -(SIDE - 1) * DEEP / 2), Vector3.new(SIDE * ACROSS + 8, 1, SIDE * DEEP + 4), GREY)
	local groups: { ClothGroup } = {}
	local flags: { ClothLattice } = {}
	local feet: { Vector3 } = {}
	for k = 0, SIDE * SIDE - 1 do
		local foot = FIELD + Vector3.new((k % SIDE) * ACROSS, 0, -math.floor(k / SIDE) * DEEP)
		local pole = Instance.new("MeshPart")
		pole.Name = `FieldPole{k}`
		pole.MeshId = "engine.Cylinder"
		pole.CollisionShape = Enum.ShapeKind.Cylinder
		pole.Anchored = true
		pole.Size = Vector3.new(0.3, TOP, 0.3)
		pole.Position = foot + Vector3.new(0, TOP / 2, 0)
		pole.Color = IRON
		pole.Parent = workspace
		local group = Group(`Field{k}`)
		group.ShowParticles = false
		group.CollisionMode = Enum.ClothCollisionMode.Point
		group.Thickness = 0.05
		-- Carried toward the wind three times a second, so the gusts below
		-- (3 x 20 to 3 x 60 against gravity's 196) swing a flag between a
		-- droop and nearly level.
		group.WindDrag = 3
		local flag = Lattice(group, `Flag{k}`, CFrame.new(foot + Vector3.new(0.2 + WIDTH / 2, TOP - HEIGHT / 2, 0)), Vector2.new(WIDTH, HEIGHT), Vector2.new(32, 32), Color3.fromHSV((k % 7) / 7, 0.6, 0.9))
		Edge(flag, Enum.ClothEdge.Left, pole)
		table.insert(groups, group)
		table.insert(flags, flag)
		table.insert(feet, foot)
	end
	local reach = WIDTH * 1.1
	return {
		Groups = groups,
		-- Along the flags, gusting from 20 to 60 studs a second, and 8 either
		-- way across, each flag on its own phase.
		Blow = function(t: number)
			for k, group in groups do
				local phase = k * 0.7
				group.Wind = Vector3.new(40 + 20 * math.sin(0.9 * t + phase), 0, 8 * math.sin(1.7 * t + phase))
			end
		end,
		Judge = function()
			local strays, furthest = 0, 0
			for k, flag in flags do
				local foot = feet[k]
				for _, p in flag:GetParticles() do
					local d = Vector3.new(p.X - (foot.X + 0.2), p.Y - math.clamp(p.Y, TOP - HEIGHT, TOP), p.Z - foot.Z).Magnitude
					if d ~= d or d > reach then
						strays += 1
					end
					furthest = math.max(furthest, if d ~= d then math.huge else d)
				end
			end
			Verdict("flag field", strays == 0, `{#flags} flags, {strays} particles astray, furthest {string.format("%.2f", furthest)} from its pole's held edge (reach {string.format("%.1f", reach)})`)
		end,
	}
end
local flagField = FlagFieldStation()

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

BuildStation("stretchy")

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
-- Builds the stretchy station and returns its heartbeat: it moves the
-- handles, retunes the lattices and judges them every two seconds.
local function StretchyStation(): (number) -> ()
	local STRETCHY_SIZE, STRETCHY_CELLS = 3, 13
	Block("StretchyFloor", STRETCHY + Vector3.new(0, -0.5, 0), Vector3.new(44, 1, 24), GREY)

	-- The Materials demo's galaxy made seamless: every noise, voronoi, warp, blur
	-- and normal node tiles, and the turned layers are gone (a turned tile does
	-- not tile), so the image repeats with no seam. No noise is coarser than two
	-- cells across: a one-cell lattice that wraps has one value at every corner,
	-- which reads as a repeat inside each tile.
	local SEAMLESS_GALAXY = [==[{"version":2,"nodes":[{"id":"cloud","kind":"image.noise","inputs":[],"position":[0,0],"properties":{"width":512,"height":512,"type":"gradient","scale":2,"octaves":7,"lacunarity":2,"gain":0.55,"seed":1,"seamless":true}},{"id":"flowx","kind":"image.noise","inputs":[],"position":[0,150],"properties":{"width":512,"height":512,"type":"value","scale":2,"octaves":3,"lacunarity":2,"gain":0.5,"seed":11,"seamless":true}},{"id":"flowy","kind":"image.noise","inputs":[],"position":[0,300],"properties":{"width":512,"height":512,"type":"value","scale":2,"octaves":3,"lacunarity":2,"gain":0.5,"seed":12,"seamless":true}},{"id":"flow","kind":"image.channels","inputs":["flowx","flowy"],"position":[240,0],"properties":{"picks":["0.r","1.r","zero","one"]}},{"id":"swirl","kind":"image.warp","inputs":["cloud","flow"],"position":[480,0],"properties":{"strength":160,"filter":"bilinear","seamless":true}},{"id":"spread","kind":"image.levels","inputs":["swirl"],"position":[720,0],"properties":{"input_minimum":0.28,"input_maximum":0.72,"output_minimum":0,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"nebula","kind":"image.ramp","inputs":["spread"],"position":[960,0],"properties":{"factor":"luminance","interpolation":"smooth","stops":[{"position":0,"colour":[3,3,15,255]},{"position":0.32,"colour":[11,10,46,255]},{"position":0.48,"colour":[42,22,112,255]},{"position":0.6,"colour":[75,56,200,255]},{"position":0.72,"colour":[63,123,224,255]},{"position":0.86,"colour":[127,208,255,255]},{"position":1,"colour":[232,244,255,255]}]}},{"id":"glowsrc","kind":"image.noise","inputs":[],"position":[0,450],"properties":{"width":512,"height":512,"type":"gradient","scale":2,"octaves":5,"lacunarity":2,"gain":0.5,"seed":21,"seamless":true}},{"id":"glowwarp","kind":"image.warp","inputs":["glowsrc","flow"],"position":[480,150],"properties":{"strength":120,"filter":"bilinear","seamless":true}},{"id":"glowspread","kind":"image.levels","inputs":["glowwarp"],"position":[720,150],"properties":{"input_minimum":0.3,"input_maximum":0.7,"output_minimum":0,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"glow","kind":"image.ramp","inputs":["glowspread"],"position":[960,150],"properties":{"factor":"luminance","interpolation":"smooth","stops":[{"position":0,"colour":[0,0,0,255]},{"position":0.5,"colour":[0,0,0,255]},{"position":0.66,"colour":[106,26,138,255]},{"position":0.8,"colour":[192,64,192,255]},{"position":0.9,"colour":[48,192,112,255]},{"position":1,"colour":[160,255,176,255]}]}},{"id":"colour","kind":"image.blend","inputs":["nebula","glow"],"position":[1200,0],"properties":{"opacity":0.6,"mode":"screen"}},{"id":"dustn","kind":"image.noise","inputs":[],"position":[0,600],"properties":{"width":512,"height":512,"type":"gradient","scale":6,"octaves":6,"lacunarity":2,"gain":0.5,"seed":31,"seamless":true}},{"id":"dust","kind":"image.levels","inputs":["dustn"],"position":[240,450],"properties":{"input_minimum":0.25,"input_maximum":0.75,"output_minimum":0.35,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"dusty","kind":"image.blend","inputs":["colour","dust"],"position":[1440,0],"properties":{"opacity":1,"mode":"multiply"}},{"id":"fine","kind":"image.voronoi","inputs":[],"position":[0,750],"properties":{"width":512,"height":512,"scale":70,"randomness":1,"feature":"f1","seed":3,"seamless":true}},{"id":"finedot","kind":"image.levels","inputs":["fine"],"position":[240,600],"properties":{"input_minimum":0,"input_maximum":0.12,"output_minimum":1,"output_maximum":0,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"finecell","kind":"image.voronoi","inputs":[],"position":[0,900],"properties":{"width":512,"height":512,"scale":70,"randomness":1,"feature":"cell","seed":3,"seamless":true}},{"id":"finemask","kind":"image.levels","inputs":["finecell"],"position":[240,750],"properties":{"input_minimum":0.55,"input_maximum":1,"output_minimum":0,"output_maximum":1,"gamma":0.6,"clamp":true,"channels":"rgb"}},{"id":"finestars","kind":"image.math","inputs":["finedot","finemask"],"position":[480,300],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"big","kind":"image.voronoi","inputs":[],"position":[0,1050],"properties":{"width":512,"height":512,"scale":12,"randomness":1,"feature":"f1","seed":9,"seamless":true}},{"id":"bigdot","kind":"image.levels","inputs":["big"],"position":[240,900],"properties":{"input_minimum":0,"input_maximum":0.09,"output_minimum":1,"output_maximum":0,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"bigcell","kind":"image.voronoi","inputs":[],"position":[0,1200],"properties":{"width":512,"height":512,"scale":12,"randomness":1,"feature":"cell","seed":9,"seamless":true}},{"id":"bigmask","kind":"image.levels","inputs":["bigcell"],"position":[240,1050],"properties":{"input_minimum":0.6,"input_maximum":1,"output_minimum":0,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"bigstars","kind":"image.math","inputs":["bigdot","bigmask"],"position":[480,450],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"halo","kind":"image.blur","inputs":["bigstars"],"position":[720,300],"properties":{"radius":10,"seamless":true}},{"id":"bloom","kind":"image.levels","inputs":["halo"],"position":[960,300],"properties":{"input_minimum":0,"input_maximum":0.35,"output_minimum":0,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"stars1","kind":"image.math","inputs":["finestars","bigstars"],"position":[720,450],"properties":{"operation":"add","value":[1,1,1,1],"channels":"rgb"}},{"id":"stars","kind":"image.math","inputs":["stars1","bloom"],"position":[1200,150],"properties":{"operation":"add","value":[1,1,1,1],"channels":"rgb"}},{"id":"galaxy","kind":"image.blend","inputs":["dusty","stars"],"position":[1680,0],"properties":{"opacity":1,"mode":"screen"}},{"id":"emit","kind":"image.levels","inputs":["galaxy"],"position":[1920,0],"properties":{"input_minimum":0.1,"input_maximum":1,"output_minimum":0,"output_maximum":1,"gamma":0.8,"clamp":true,"channels":"rgb"}},{"id":"bumps","kind":"image.math","inputs":["dustn","stars"],"position":[1440,150],"properties":{"operation":"maximum","value":[1,1,1,1],"channels":"rgb"}},{"id":"normal","kind":"image.normal","inputs":["bumps"],"position":[1680,150],"properties":{"strength":2,"height":"red","flip_y":false,"seamless":true}},{"id":"rough","kind":"image.levels","inputs":["stars"],"position":[1440,300],"properties":{"input_minimum":0,"input_maximum":1,"output_minimum":0.85,"output_maximum":0.25,"gamma":1,"clamp":true,"channels":"rgb"}}],"outputs":[{"name":"ColorMap","node":"galaxy","space":"srgb"},{"name":"EmissiveMap","node":"emit","space":"srgb"},{"name":"NormalMap","node":"normal","space":"linear"},{"name":"RoughnessMap","node":"rough","space":"linear"}],"parameters":[{"name":"swirl","type":"number","default":160},{"name":"twinkle","type":"number","default":0.55}],"bindings":[{"node":"swirl","property":"strength","input":"swirl"},{"node":"finemask","property":"input_minimum","input":"twinkle"}]}]==]
	local stretchyGalaxy = Instance.new("ImageGraph")
	stretchyGalaxy.Name = "SeamlessGalaxy"
	stretchyGalaxy.InstanceKey = "seamless-galaxy"
	stretchyGalaxy.Parent = workspace
	stretchyGalaxy:SetGraphDocument(SEAMLESS_GALAXY)

	-- Every galaxy lattice wears this one Material.
	local galaxyMaterial = Instance.new("Material")
	galaxyMaterial.Name = "SeamlessGalaxyMaterial"
	galaxyMaterial.ColorMap = stretchyGalaxy:GetImage("ColorMap")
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
	local function SheetReport(sheet: ClothLattice): (string, number)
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
			return "not stepped yet", 0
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
		local images = total / count * STRETCHY_SIZE
		return `{string.format("%.2f", width)} x {string.format("%.2f", height)} studs, {string.format("%.2f", images)} images per {STRETCHY_SIZE} studs, UV per stud spread {string.format("%.3f", highest / lowest)} by edge, {string.format("%.3f", cellHigh / cellLow)} by cell`, images
	end

	-- Three promises. Unrolled UVs keep one image per 3 studs however far the
	-- corners pull (1.00 measured from 1.19x to 3x): within 0.03. The hanging
	-- sheet, its CollideParticles on for a second or more, lies outside the ball
	-- (0.000 measured): no deeper than the group's Thickness. The Fixed sheet
	-- holds the cell size asked of it, live (within 1.9% measured): within 3%.
	local function StretchyVerdict(now: number)
		local scale, shear = StretchAt(now)
		local restReport = SheetReport(stretchSheets[1])
		local unrolledReport, images = SheetReport(stretchSheets[2])
		local hangLength = 0
		EachEdge(hanging, HANG_COLUMNS, HANG_ROWS, function(studs: number, _uv: number, isRow: boolean)
			if not isRow then
				hangLength += studs / HANG_COLUMNS
			end
		end)
		local deepest = Deepest(hanging:GetParticles(), hangBall.Position, HANG_BALL_RADIUS)
		local settled = (now - 1) % 12 >= 1 and (now - 1) % 12 < 8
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
		local heldWidth = if rowCount > 0 then rowLinks / rowCount else 0
		local heldHeight = if columnCount > 0 then columnLinks / columnCount else 0
		local fixedError = math.max(math.abs(heldWidth / fixed.CellWidth - 1), math.abs(heldHeight / fixed.CellHeight - 1))
		local ok = math.abs(images - 1) <= 0.03 and (not settled or deepest <= stretchyGroup.Thickness) and fixedError <= 0.03
		Verdict("stretchy", ok, `corners at {string.format("%.2f", scale)}x, shear {string.format("%.2f", shear)}; rest sheet {restReport}; unrolled sheet {unrolledReport}; hanging StretchStrength {string.format("%.1f", hanging.StretchStrength)}, {string.format("%.2f", hangLength)} studs long (rest {HANG_LENGTH}), CollideParticles {hanging.CollideParticles}, deepest inside the ball {Fixed3(deepest)}{if settled then "" else " (not judged)"}; fixed cells asked {Fixed3(fixed.CellWidth)} x {Fixed3(fixed.CellHeight)}, held {Fixed3(heldWidth)} x {Fixed3(heldHeight)}`)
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
			StretchyVerdict(now)
		end
	end
	return StepStretchy
end
local StepStretchy = StretchyStation()

BuildStation("weight ladder")

-- Weight ladder (cloth-pieces.md P7, the user's video of balls of doubling
-- mass dropped on a trampoline): a Spring sheet 10 studs square of 30 by 30
-- particles held on its four edges 15 studs over a floor of its own,
-- StretchStrength 20 and TearStretch 3.55, and one ball after another let go
-- at rest 20 studs over its middle, each twice the last: 0.5 to 16 kg, the
-- video's 1 to 32 halved. The sheet is put back and left a second before
-- each drop. A ball is watched for 8 seconds after its drop (two hits), the
-- heaviest until 2 seconds after its first tear, as in the deform case `a
-- trampoline takes heavier balls until one tears through`, whose thresholds
-- these are: every ball but the heaviest leaves the sheet whole, stretches it
-- more than the ball before (read with GetStretch, as a share of the tear
-- limit) and comes back up to half its drop under XPBD (0.66 to 0.88
-- measured) or a quarter under VBD (0.30 to 0.36, under the plan's "most");
-- the heaviest tears it and is 5 studs under every held particle within 2
-- seconds of the tear. Every anchored particle stays in one held piece, and a
-- tear leaves no lone particle. Out of `ClothBench stations pass`, which has
-- no time left for it (cloth-pieces.md D6). Returns the station's heartbeat,
-- or nil where the run leaves the station out.
local LADDER = Vector3.new(66, 0, 40)
local LADDER_HEIGHT, LADDER_DROP, LADDER_SIZE, LADDER_SIDE = 15, 20, 10, 30
local LADDER_MASSES = { 0.5, 1, 2, 4, 8, 16 }
local function LadderStation(): ((number) -> ())?
	if ONLY and not ONLY["weight ladder"] then
		return nil
	end
	local SETTLE, WINDOW, AFTER_TEAR = 1, 8, 2
	local BOUNCE = if SOLVER == "VBD" then 0.25 else 0.5
	local plane = LADDER.Y + LADDER_HEIGHT
	Block("LadderFloor", LADDER + Vector3.new(0, -0.5, 0), Vector3.new(24, 1, 24), GREY)
	-- The frame: legs at the corners and a rim along each held edge, which
	-- nothing meets, as the deform case has none.
	local frame: { Part } = {}
	local frameCorners: { Vector3 } = { Vector3.new(-1, 0, -1), Vector3.new(1, 0, -1), Vector3.new(-1, 0, 1), Vector3.new(1, 0, 1) }
	for k, corner in frameCorners do
		table.insert(frame, Block(`LadderLeg{k}`, LADDER + corner * (LADDER_SIZE / 2 + 0.25) + Vector3.new(0, LADDER_HEIGHT / 2, 0), Vector3.new(0.4, LADDER_HEIGHT, 0.4), IRON))
	end
	local frameSides: { Vector3 } = { Vector3.new(0, 0, -1), Vector3.new(0, 0, 1), Vector3.new(-1, 0, 0), Vector3.new(1, 0, 0) }
	for k, side in frameSides do
		local long = if side.X == 0 then Vector3.new(LADDER_SIZE + 0.9, 0.3, 0.3) else Vector3.new(0.3, 0.3, LADDER_SIZE + 0.9)
		table.insert(frame, Block(`LadderRim{k}`, LADDER + side * (LADDER_SIZE / 2 + 0.25) + Vector3.new(0, LADDER_HEIGHT, 0), long, IRON))
	end
	for _, part in frame do
		part.CanCollide = false
	end
	local group = Group("Ladder")
	group.PushParts = true
	-- Each vertex tinted from white at rest toward red as its most stretched
	-- link nears the tear limit; only the picture changes.
	group.ShowStress = true
	group.Substeps = 12
	group.Iterations = 3
	group.Thickness = 0.08
	local sheet = Lattice(group, "LadderSheet", CFrame.new(LADDER + Vector3.new(0, LADDER_HEIGHT, 0)) * FLAT, Vector2.new(LADDER_SIZE, LADDER_SIZE), Vector2.new(LADDER_SIDE, LADDER_SIDE), Color3.fromRGB(70, 120, 200))
	sheet.StretchMode = Enum.ClothStretchMode.Spring
	sheet.StretchStrength = 20
	sheet.TearStretch = 3.55
	for _, edge in { Enum.ClothEdge.Top, Enum.ClothEdge.Bottom, Enum.ClothEdge.Left, Enum.ClothEdge.Right } do
		Edge(sheet, edge, nil)
	end
	-- The video's readout, over the frame.
	local billboard = Instance.new("BillboardGui")
	billboard.Name = "LadderReadout"
	billboard.Adornee = frame[#frame]
	billboard.Size = UDim2.new(0, 320, 0, 40)
	billboard.StudsOffset = Vector3.new(0, 3, 0)
	billboard.AlwaysOnTop = true
	billboard.Parent = frame[#frame]
	local readout = Instance.new("TextLabel")
	readout.Name = "Stretch"
	readout.Size = UDim2.new(1, 0, 1, 0)
	readout.BackgroundTransparency = 1
	readout.TextColor3 = Color3.new(1, 1, 1)
	readout.TextScaled = true
	readout.Text = ""
	readout.Parent = billboard

	-- One ball, parked on the floor beside the frame between drops and
	-- given each rung's mass by its density over a 1.6 stud sphere's volume.
	-- Made once and moved, as the catch net's is: a body made and destroyed
	-- each rung moved the rest of the bench's bodies, and the trampoline let
	-- a brick through at 60 ticks.
	local VOLUME = 4 / 3 * math.pi * 0.8 ^ 3
	local PARK = LADDER + Vector3.new(LADDER_SIZE / 2 + 3, 0.8, 0)
	local ball = FreeBall("LadderBall", PARK, Color3.fromRGB(200, 40, 40))
	ball.CustomPhysicalProperties = true
	local function Place(at: Vector3)
		ball.CFrame = CFrame.new(at)
		ball:SetLinearVelocity(Vector3.zero)
		ball:SetAngularVelocity(Vector3.zero)
	end

	-- The particle labels of the held pieces, and the lowest such particle.
	local function Held(): ({ [number]: boolean }, number)
		local held: { [number]: boolean } = {}
		for _, piece in group:GetPieces() do
			held[piece.Id] = piece.Held
		end
		local lowest = math.huge
		local labels, points = sheet:GetParticlePieces(), sheet:GetParticles()
		for i, p in points do
			if held[labels[i]] then
				lowest = math.min(lowest, p.Y)
			end
		end
		return held, lowest
	end

	-- This rung's state: its index into LADDER_MASSES, seconds since the
	-- sheet was put back, whether the ball is let go, and what was read
	-- since.
	local rung, clock, dropped = 0, 0, false
	local dropFrom, top, rising = 0, 0, false
	local peak, bounces = 0, {} :: { number }
	local tore: number?, through: number?, judged = nil, nil, false
	local shown = -1
	-- The last rung's peak, which this one must pass.
	local before = 0
	return function(dt: number)
		clock += dt
		if judged or rung == 0 then
			rung = rung % #LADDER_MASSES + 1
			if rung == 1 then
				before = 0
			end
			clock, judged = 0, false
			dropFrom, top, rising = 0, 0, false
			peak, bounces = 0, {}
			tore, through = nil, nil
			dropped = false
			Place(PARK)
			sheet:Reset()
		end
		local mass = LADDER_MASSES[rung]
		if not dropped then
			if clock >= SETTLE then
				dropped = true
				ball.Density = mass / VOLUME
				Place(LADDER + Vector3.new(0, LADDER_HEIGHT + LADDER_DROP, 0))
			end
			return
		end
		local since = clock - SETTLE
		local at = ball.Position
		local height, up = at.Y - plane, ball:GetLinearVelocity().Y
		if dropFrom == 0 then
			dropFrom = height
		end
		-- A turn inside the sheet's dip is the sheet, not a bounce.
		if not rising and up > 0 then
			rising, top = true, height
		end
		if rising then
			top = math.max(top, height)
			if up <= 0 then
				if top > 0 then
					table.insert(bounces, top / dropFrom)
				end
				rising = false
			end
		end
		for _, share in sheet:GetStretch() do
			peak = math.max(peak, share)
		end
		local torn = sheet:GetTornCount()
		if tore == nil and torn > 0 then
			tore = since
		end
		-- Through: over the sheet's square and 5 studs under every held
		-- particle, which needs the ball 5 under the plane first.
		local q = at - LADDER
		if through == nil and math.abs(q.X) < LADDER_SIZE / 2 and math.abs(q.Z) < LADDER_SIZE / 2 and height <= -5 then
			local _, lowest = Held()
			if at.Y <= lowest - 5 then
				through = since
			end
		end
		local percent = math.floor(peak * 100 + 0.5)
		if percent ~= shown then
			shown = percent
			readout.Text = `{mass * 2} kg ball: fabric stretch {percent}% of tear limit`
		end
		local tear = tore
		local heaviest = rung == #LADDER_MASSES
		local due = if tear ~= nil then since >= tear + AFTER_TEAR else since >= WINDOW
		if not due then
			return
		end
		judged = true
		-- The rim: every anchored particle in one piece, and it held.
		local held = Held()
		local labels = sheet:GetParticlePieces()
		local rim = labels[1]
		local rimWhole = held[rim] == true
		for r = 0, LADDER_SIDE - 1 do
			for c = 0, LADDER_SIDE - 1 do
				if r == 0 or c == 0 or r == LADDER_SIDE - 1 or c == LADDER_SIDE - 1 then
					rimWhole = rimWhole and labels[r * LADDER_SIDE + c + 1] == rim
				end
			end
		end
		local pieces, lone, sizes = group:GetPieces(), 0, {}
		for _, piece in pieces do
			lone += if piece.Particles == 1 and not piece.Held then 1 else 0
			table.insert(sizes, `{piece.Particles}{if piece.Held then " held" else ""}`)
		end
		local name = `{mass} kg (the video's {mass * 2})`
		local stretch = `stretch peaked at {string.format("%.0f", peak * 100)}% of the tear limit`
		local rimText = if rimWhole then "rim one held piece" else "RIM BROKEN"
		if heaviest then
			local after = if tear ~= nil and through ~= nil then through - tear else nil
			local ok = torn > 0 and after ~= nil and after <= AFTER_TEAR and rimWhole and lone == 0
			local fell = if after ~= nil then `through {string.format("%.2f", after)} s after the tear` else "NOT THROUGH"
			Verdict("weight ladder", ok, `{name}: {torn} links torn{if tear ~= nil then ` {string.format("%.2f", tear)} s after the drop` else ""}, {stretch}, {fell}, {rimText}, {#pieces} pieces ({table.concat(sizes, ", ")}), {lone} lone particles`)
		else
			local bounce = bounces[1] or 0
			local ok = torn == 0 and through == nil and peak < 1 and peak > before and bounce >= BOUNCE and rimWhole and lone == 0
			Verdict("weight ladder", ok, `{name}: {stretch} ({if peak > before then "over" else "NOT OVER"} the last ball's {string.format("%.0f", before * 100)}%), {torn} links torn, back up to {string.format("%.2f", bounce)} of its drop (at least {BOUNCE}), {if through ~= nil then "THROUGH, " else ""}{rimText}`)
			before = peak
		end
	end
end
local StepLadder = LadderStation()
BuildStation(nil)

local function Measure(now: number, dt: number)
	-- Trampoline: bricks under the sheet (below the sheet particle nearest
	-- them across), how far it sags, its largest stretch. ROADMAP's promise
	-- for this sheet (and the deform case `bricks fired at a trampoline from
	-- all sides never pass through it`): no brick through, stretch under 5%.
	-- The heartbeat runs after physics has moved each brick this tick and
	-- before cloth has met it, so a brick is judged where it was as the last
	-- tick ended, its position less its speed for a tick, against the sheet
	-- as that tick left it. Read as it stands, a brick at 36 studs a second
	-- that the sheet then throws back reads 1.07 under it at 30 ticks.
	local sheet = trampoline:GetParticles()
	local below, where = 0, ""
	for _, brick in bricks do
		if brick.Parent == nil then
			continue
		end
		local p = brick.Position - brick:GetLinearVelocity() * dt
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
				where ..= ` {brick.Name} at ({string.format("%.2f, %.2f, %.2f", q.X, q.Y, q.Z)}) under {string.format("%.2f", height - TRAMPOLINE.Y)}`
			end
		end
	end
	local sag = 0
	for _, p in sheet do
		sag = math.max(sag, TRAMPOLINE.Y + 5 - p.Y)
	end
	local stretch = Strain(trampoline, 30, 30, TRAMPOLINE_SIZE / 29, TRAMPOLINE_SIZE / 29)
	Verdict("trampoline", below == 0 and stretch < 0.05, `{#bricks} bricks, {below} through the sheet{where}, sag {string.format("%.2f", sag)}, largest stretch {string.format("%.1f", stretch * 100)}%`)

	-- Layers: the coat rests on the shirt, kept off it by both thicknesses
	-- (0.109 at 60 ticks a second, 0.120 at 30): its crown at least 0.10 over
	-- the shirt's. The shirt stays out of the ball: no deeper than its
	-- Thickness.
	local shirt, coat = layerCloths[1]:GetDeformedVertices(), layerCloths[2]:GetDeformedVertices()
	local crown = Top(coat) - Top(shirt)
	local shirtDeepest = Deepest(shirt, layerBall.Position, 2)
	Verdict("layers", crown >= 0.10 and shirtDeepest <= layerCloths[1].Thickness, `coat crown {Fixed3(crown)} above the shirt's (both thicknesses 0.12), shirt deepest inside the ball {Fixed3(shirtDeepest)}`)

	-- Pinch: the sheet lies on the middle of the fold however far the halves
	-- close: within 0.05 of it (0.018 measured, the sheet 0.04 thick).
	local widest = 0
	for _, p in pinchCloth:GetDeformedVertices() do
		local local_ = p - PINCH_CENTRE
		if math.abs(local_.Y) < 0.8 and math.abs(local_.Z) < 0.8 then
			widest = math.max(widest, math.abs(local_.X))
		end
	end
	Verdict("pinch", widest <= 0.05, `halves {string.format("%.2f", PinchGap(now) * 2 - 3)} apart, sheet strays {Fixed3(widest)} from the middle`)

	-- Lengths: every sheet dropped across its bar stays hung on it (its top
	-- above the bar's middle), short or long.
	local on, allOn = {}, true
	for k, hung in sheets do
		local isOn = Top(hung:GetParticles()) > 7.5
		on[k] = if isOn then "on" else "off"
		allOn = allOn and isOn
	end
	Verdict("lengths", allOn, `3 {on[1]}, 6 {on[2]}, 10 {on[3]} the bar`)

	-- Glide, metal and silk: cloth over a ball stays outside it, no deeper
	-- than its Thickness (0.000 measured for all three).
	local glideDeepest = Deepest(glide:GetParticles(), GLIDE_BALL, 2)
	Verdict("glide", glideDeepest <= glideGroup.Thickness, `deepest inside the ball {Fixed3(glideDeepest)}`)
	local drapes, drapesOk = {}, true
	for _, drape in { { "metal", metalCloth, metalBall }, { "silk", silkCloth, silkBall } } do
		local cloth, ball = drape[2] :: MeshCloth, drape[3] :: MeshPart
		local points = cloth:GetDeformedVertices()
		local deepest = Deepest(points, ball.Position, 2)
		drapesOk = drapesOk and deepest <= cloth.Thickness
		table.insert(drapes, `{drape[1]} deepest inside the ball {Fixed3(deepest)}, top {string.format("%.2f", Top(points) - (ball.Position.Y + 2))} above it`)
	end
	Verdict("metal", drapesOk, table.concat(drapes, "; "))

	-- Rubbing: the strip saws over the bar without passing into it, no
	-- deeper than its group's Thickness. Its stretch is shown, not judged:
	-- the ends pull it 2 studs either way.
	local rubStrain, rubRow = Strain(rub, 10, 56, 2.5 / 9, RUB_LENGTH / 55)
	local rubDeepest = 0
	for _, p in rub:GetParticles() do
		if math.abs(p.X - RUB_BAR.X) <= 3 then
			rubDeepest = math.max(rubDeepest, RUB_RADIUS - Vector3.new(0, p.Y - RUB_BAR.Y, p.Z - RUB_BAR.Z).Magnitude)
		end
	end
	Verdict("rubbing", rubDeepest <= rubGroup.Thickness, `deepest inside the bar {Fixed3(rubDeepest)}, largest link stretch {string.format("%.1f", rubStrain * 100)}% on row {rubRow} of 56`)

	FringeVerdict()
end
local measured = 0

-- Spinner: at the end of each full-speed hold the strips are flung out to
-- their length and no further: mean tip reach within 0.9 to 1.05 of the
-- rest reach (4.72 to 4.89 measured against 5).
local spinJudged = -1
local function SpinnerVerdict(now: number)
	local cycle = math.floor(now / 15)
	if now % 15 < 11.5 or spinJudged == cycle then
		return
	end
	spinJudged = cycle
	local worst, reach = 0, 0
	for _, strip in strips do
		worst = math.max(worst, (Strain(strip, 3, 20, STRIP_WIDTH / 2, STRIP_LENGTH / 19)))
		local p = strip:GetParticles()
		if #p > 0 then
			local tip = p[#p] - SPIN_CENTRE
			reach += Vector3.new(tip.X, 0, tip.Z).Magnitude / #strips
		end
	end
	local rest = SPIN_RADIUS + STRIP_LENGTH
	Verdict("spinner", reach >= 0.9 * rest and reach <= 1.05 * rest, `{string.format("%.2f", SpinRate(now))} turns a second, mean tip reach {string.format("%.2f", reach)} (rest {rest}), largest strip stretch {string.format("%.1f", worst * 100)}%`)
end

-- Soft ball, just before each throw but the first: back on the floor (its
-- centre within 0.3 of resting height) with its cover round it, no cover
-- point deeper inside the ball than the cover's Thickness (0.000 measured at
-- rest).
local softHighest = 0
local function SoftVerdict()
	local deepest = Deepest(coverCloth:GetDeformedVertices(), soft.Position, SOFT_SIZE / 2)
	local ok = soft.Position.Y <= SOFT_SIZE / 2 + 0.3 and deepest <= coverCloth.Thickness
	Verdict("soft ball", ok, `ball at height {string.format("%.2f", soft.Position.Y)} (rests at {SOFT_SIZE / 2}), highest {string.format("%.1f", softHighest)} since the last throw, deepest cover point inside it {Fixed3(deepest)}`)
	softHighest = 0
end

-- How far the cloth under a cup has moved along X since the cloth was last
-- put back: the particle nearest the cup now, against where it was built.
local function ClothTravelUnder(cup: Part): number
	local p = tablecloth:GetParticles()
	local C = tablecloth.Columns
	local best, travel = math.huge, 0
	for i, q in p do
		local d = Vector3.new(q.X - cup.Position.X, 0, q.Z - cup.Position.Z).Magnitude
		if d < best then
			best = d
			travel = q.X - Built(tablecloth, (i - 1) % C, (i - 1) // C).X
		end
	end
	return travel
end

-- Tablecloth, after each pull. The slow pull carries every cup with the
-- cloth: each moves at least 75% of the handle's 2.4 studs, and slips on the
-- cloth under it by under 10% of that (0.24), the deform case `cups on a
-- tablecloth rest on it, ride a slow pull, stay for a yank and are never
-- thrown` (1.5 to 2.2 of its 2); 0.05 measured. The cloth itself runs past
-- the handle (2.9 under the cups for 2.4 at 60 ticks a second) as more of it
-- drapes over the table's edge, so the handle is no bound on the cups. The
-- yank leaves them: each moves under 1.5, that case's bound (0.79 measured).
-- None falls off the table or tips over.
local function TableclothVerdict(phase: string)
	local moved, least, slip, fallen, tipped = 0, math.huge, 0, 0, 0
	local most = 0
	local each = {}
	for k, cup in cups do
		local d = (cup.Position - cupStart[k]).Magnitude
		moved += d / #cups
		least, most = math.min(least, d), math.max(most, d)
		fallen += if cup.Position.Y < TABLE_TOP then 1 else 0
		-- A cup's axis is its part X, stood up.
		tipped += if math.abs(cup.CFrame.RightVector.Y) < 0.9 then 1 else 0
		local along = cup.Position - cupStart[k]
		local under = if phase == "slow" then ClothTravelUnder(cup) else 0
		slip = math.max(slip, math.abs(along.X - under))
		local on = if phase == "slow" then string.format(" on cloth moved %.2f", under) else ""
		table.insert(each, string.format("%.2f (%.2f, %.2f, %.2f)%s", d, along.X, along.Y, along.Z, on))
	end
	local ok = fallen == 0 and tipped == 0 and if phase == "slow" then least >= 0.75 * 2.4 and slip <= 0.1 * 2.4 else most < 1.5
	local slipped = if phase == "slow" then `, largest slip on the cloth {string.format("%.2f", slip)}` else ""
	Verdict("tablecloth", ok, `{phase} pull of {if phase == "slow" then 2.4 else 9} studs moved the cups {string.format("%.2f", moved)} on average ({table.concat(each, ", ")}){slipped}, {fallen} off the table, {tipped} tipped over`)
end

local elapsed, dropped, thrown = 0, 0, 0
RunService.Heartbeat:Connect(function(dt: number)
	elapsed += dt
	if elapsed - measured > 2 then
		measured = elapsed
		Measure(elapsed, dt)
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
	for _, brick in bricks do
		if brick.Parent ~= nil then
			local q = brick.Position - TRAMPOLINE
			if q.X * q.X + q.Z * q.Z > BRICK_RANGE * BRICK_RANGE then
				brick:Destroy()
			end
		end
	end
	-- Tablecloth: pull, put back, yank; the cups' travel against the pull's.
	puller.Position = PullerAt(elapsed)
	local cycle = (elapsed + TABLE_FROM) % TABLE_CYCLE
	local phase = if cycle < 8 then "slow" elseif cycle < TABLE_YANK_AT then "back" else "yank"
	if phase ~= tablePhase then
		if tablePhase == "slow" or tablePhase == "yank" then
			TableclothVerdict(tablePhase)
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
	SpinnerVerdict(elapsed)
	StepStretchy(elapsed)

	-- The turntable spins and the thigh swings under the fringe.
	Turntable(elapsed, dt)
	Fringe(elapsed)

	-- The cover rides the ball (its pins hold it at the poles); a quarter
	-- second in (the ball rests at 0.13 s) and then every THROW_PERIOD the
	-- ball is thrown up with a spin, 15 studs a second: about 11 studs high
	-- under the world's 9.8 studs a second squared, and down again in three
	-- seconds. Each throw is judged as the next begins, so the e2e case's
	-- first soft ball verdict, at 8.75 seconds, is of a throw.
	cover.CFrame = soft.CFrame
	softHighest = math.max(softHighest, soft.Position.Y)
	if elapsed - thrown > (if softThrows == 0 then 0.25 else THROW_PERIOD) then
		thrown = elapsed
		if softThrows > 0 then
			SoftVerdict()
		end
		soft:SetLinearVelocity(Vector3.new(0, 15, 0))
		soft:SetAngularVelocity(Vector3.new(0, SOFT_SPINS[softThrows % #SOFT_SPINS + 1], 0))
		softThrows += 1
	end

	CatchNet(dt)
	TearWall(dt)
	SharedBall(dt)
	if StepLadder then
		StepLadder(dt)
	end
end)

-- The wring, flag storm and flag field stations' own heartbeat and measures.
local stationElapsed, stationMeasured, wringFrame, wringJudged = 0, 0, 0, 0
-- Whether this process draws the cloth: a client, a standalone client
-- running this script (its own server, with a local player) or Studio.
local presenting = RunService:IsClient() or RunService:IsStudio() or game:GetService("Players").LocalPlayer ~= nil
RunService.Heartbeat:Connect(function(dt: number)
	stationElapsed += dt
	for k, hand in wringHands do
		hand.CFrame = WringHand(if k == 1 then -1 else 1, stationElapsed)
	end
	-- Every 1/30 s whatever the tick rate, so a crossing still shows as a
	-- change of side but a particle that went round the other towel's edge
	-- is not read as one: every other tick of a 30 tick server counted 2
	-- such where every tick counted none.
	wringFrame += 1
	if wringFrame % math.max(1, math.round(1 / (30 * dt))) == 0 then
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

	flagField.Blow(stationElapsed)

	if stationElapsed - stationMeasured > 2 then
		stationMeasured = stationElapsed
		-- Wring: the deform case `under VBD two towels wrung together never
		-- pass through each other` holds VBD to no crossing and a stretch
		-- under 10%; XPBD's particle against particle contact lets them
		-- through, so this station always steps VBD.
		local towelStretch = 0
		for _, towel in towels do
			towelStretch = math.max(towelStretch, (Strain(towel, WRING_COLUMNS, WRING_ROWS, WRING_LENGTH / (WRING_COLUMNS - 1), WRING_WIDTH / (WRING_ROWS - 1))))
		end
		local crossed = wringCrossed - wringJudged
		wringJudged = wringCrossed
		Verdict("wring", crossed == 0 and towelStretch < 0.1, `{crossed} particles crossed the other towel in the last two seconds ({wringCrossed} so far), largest stretch {string.format("%.1f", towelStretch * 100)}%`)
		-- Flag storm: nothing blows up and nothing leaves its stand: no
		-- particle further from the stand's middle than the sheet's far
		-- corner can reach on its links (12.1, plus 3%).
		local wind = StormWind(stationElapsed)
		Verdict("flag storm", not stormBroken and stormFarthest <= 12.5, `wind {string.format("%.0f", wind.Magnitude)} studs a second toward {string.format("%.0f", math.deg(math.atan2(wind.Z, wind.X)))} degrees, energy {string.format("%.1f", stormEnergy)}, farthest particle {string.format("%.1f", stormFarthest)} from the stand{if stormBroken then ", BLOWN UP" else ""}`)
		-- Flag field: every flag finite and within its width (plus 10%) of
		-- its pole. Checked only where nothing is on the GPU: reading a
		-- flag's particles where it is drawn would keep it on the CPU.
		if not presenting then
			flagField.Judge()
		end
	end
end)
if presenting then
	print("flag field: the flags' shape is checked where they are not drawn; here they are left on the GPU")
end

-- Every station's cloth steps with SOLVER, but the wring's (VBD, its
-- promise) and the flag field's (XPBD, which the device solves).
local fixedSolver: { [Instance]: boolean } = { [wringGroup] = true }
for _, group in flagField.Groups do
	fixedSolver[group] = true
end
wringGroup.Solver = Enum.ClothSolver.VBD
for _, item in workspace:GetDescendants() do
	if (item:IsA("ClothGroup") or item:IsA("MeshCloth")) and not fixedSolver[item] then
		(item :: any).Solver = SOLVER_ENUM
	end
end

-- Cameras: the whole bench, or one station close up.
local VIEWS: { [string]: CFrame } = {
	overview = CFrame.lookAt(Vector3.new(0, 26, 50), Vector3.new(0, 3, -4)),
	lengths = CFrame.lookAt(LENGTHS + Vector3.new(16, 10, 0), LENGTHS + Vector3.new(0, 5, 0)),
	glide = CFrame.lookAt(GLIDE + Vector3.new(0, 9, 13), GLIDE + Vector3.new(0, 3, 0)),
	rubbing = CFrame.lookAt(RUB + Vector3.new(14, 9, 0), RUB + Vector3.new(0, 6, 0)),
	["catch net"] = CFrame.lookAt(CATCH + Vector3.new(9, 6, 10), CATCH + Vector3.new(0, 3.5, -0.5)),
	["tear wall"] = CFrame.lookAt(TEAR + Vector3.new(11, 7, 6), TEAR + Vector3.new(0, 3, -1)),
	["shared ball"] = CFrame.lookAt(SHARED + Vector3.new(0, 10, 10), SHARED + Vector3.new(0, 4, 0)),
	metal = CFrame.lookAt(METAL + Vector3.new(0, 8, 15), METAL + Vector3.new(0, 2.5, 0)),
	soft = CFrame.lookAt(SOFT + Vector3.new(4, 9, -20), SOFT + Vector3.new(0, 6, 0)),
	spinner = CFrame.lookAt(SPIN_CENTRE + Vector3.new(0, 16, 0.01), SPIN_CENTRE),
	wring = CFrame.lookAt(WRING_AXIS + Vector3.new(3, 2.5, 8), WRING_AXIS),
	["flag storm"] = CFrame.lookAt(FLAG + Vector3.new(2, 8, 18), FLAG + Vector3.new(1, 5, 0)),
	["flag field"] = CFrame.lookAt(FIELD + Vector3.new(-14, 22, 16), FIELD + Vector3.new(34, 6, -30)),
	trampoline = CFrame.lookAt(TRAMPOLINE + Vector3.new(12, 12, 14), TRAMPOLINE + Vector3.new(0, 4, 0)),
	tablecloth = CFrame.lookAt(TABLE + Vector3.new(8, 9, 9), TABLE + Vector3.new(0, 4, 0)),
	layers = CFrame.lookAt(LAYERS + Vector3.new(0, 7, 10), LAYERS + Vector3.new(0, 3, 0)),
	pinch = CFrame.lookAt(PINCH_CENTRE + Vector3.new(-3.5, 3, 5), PINCH_CENTRE),
	turntable = CFrame.lookAt(TURN + Vector3.new(0, 7.5, 7), TURN + Vector3.new(0, 4.5, 0)),
	fringe = CFrame.lookAt(FRINGE + Vector3.new(0, 6.5, 6), FRINGE + Vector3.new(0, 5.5, 0)),
	stretchy = CFrame.lookAt(STRETCHY + Vector3.new(0, 9, 24), STRETCHY + Vector3.new(0, 9.5, 0)),
	["weight ladder"] = CFrame.lookAt(LADDER + Vector3.new(16, 22, 30), LADDER + Vector3.new(0, 14, 0)),
}
-- The order V steps through them in the client.
local VIEW_ORDER = { "overview", "lengths", "glide", "rubbing", "catch net", "tear wall", "shared ball", "metal", "soft", "trampoline", "tablecloth", "layers", "pinch", "spinner", "wring", "flag storm", "turntable", "fringe", "stretchy", "weight ladder", "flag field" }
local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "ClothBenchCamera")
eye:SetAttribute("FieldOfView", 60)
eye:SetAttribute("CFrame", VIEWS[VIEW] or VIEWS.overview)
eye:SetAttribute("Views", table.concat(VIEW_ORDER, ","))
for k, name in VIEW_ORDER do
	eye:SetAttribute(`View{k}`, VIEWS[name])
end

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

-- Only the chosen stations' cloth steps.
if ONLY then
	for item, station in stationOf do
		if not ONLY[station] then
			(item :: any).Enabled = false
		end
	end
end

-- The stations whose verdicts the e2e case waits for: every one chosen on a
-- server, all but the flag field where the cloth is drawn.
local STATIONS: { string } = {}
for _, station in { "lengths", "glide", "rubbing", "catch net", "tear wall", "shared ball", "metal", "soft ball", "trampoline", "tablecloth", "layers", "pinch", "spinner", "wring", "flag storm", "turntable", "fringe", "stretchy", "flag field" } do
	if (station ~= "flag field" or not presenting) and (ONLY == nil or ONLY[station]) then
		table.insert(STATIONS, station)
	end
end
print(`ClothBench stations: {table.concat(STATIONS, ", ")}`)
