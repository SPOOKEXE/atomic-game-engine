--!strict
-- A harbour festival yard on a stone quay, every piece of it cloth.
--
-- Front row, along the water's edge:
--   flag       a ClothLattice pinned along its left edge to a pole, in a
--              ClothGroup whose Wind gusts and swings
--   pennant    a MeshCloth on the built-in plane (Resolution 4), held to its
--              pole by ClothPins and blown with WindDrag
--   stall      two lattices joined by a ClothSeam and hung from one rail by
--              their top edges, so the seam is all that holds them together
--   tarp       a free lattice dropped over a buoy and a crate, with
--              SelfCollision and Thickness so it folds onto itself cleanly
--   dome       a MeshCloth over a ball: Body keeps it outside the ball,
--              Friction 1 stops it sliding. Every six seconds a hand finds the
--              vertex nearest a corner (FindNearestVertex), pins it
--              (PinVertex), drags it up and round (PlaceVertex), then lets go
--   windsock   a `math.mesh.tube` drawn as its own EditableMesh and
--              deformed in place, pinned round one end to a hoop, lifted and
--              flapped by a side wind
--   crane      a banner anchored to a swinging, turning jib, so the lattice
--              is carried by its anchor's target every tick
-- Middle of the yard:
--   vane       a MeshCloth cape pinned along one edge of a plane on a vane
--              that turns, so the pins follow their part
--   sail pile  six free lattices dropped on a lying spar; they drape and
--              stack in layers instead of merging
-- Back row, on gantries:
--   bow tie    a weightless sheet held by its short edges, the ends turned a
--              turn and a half against each other and back; self collision
--              keeps the knot from folding through itself
--   bunting    a long strip whose ends turn the same way while they close in,
--              winding it into coils that press against each other
--   banners    the five-sheet stress bench: weightless sheets pinned at their
--              corners (ClothAnchorRegion.Point) that are pushed, pulled,
--              bent, sheared and twisted and back. Each one's worst link
--              stretch is printed every three seconds
--   torn sail  a sheet on a rail with a TearStretch whose bottom corners are
--              pulled apart until it rips (GetTornCount), Reset every six
--              seconds and torn again
--
-- Run with `client --script examples/Cloth/Cloth.luau`.

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

Lighting.ClockTime = 15.5
Lighting.GeographicLatitude = 38
Lighting.Brightness = 2
Lighting.OutdoorAmbient = Color3.fromRGB(120, 135, 160)

local sky = Instance.new("SkyboxCompute")
sky.Name = "Harbour Sky"
sky.SunSize = 0.05
sky.Seed = 17
sky.Parent = Lighting

local atmosphere = Instance.new("AtmosphereProcedural")
atmosphere.Name = "Harbour Atmosphere"
atmosphere.Density = 0.12
atmosphere.Haze = 0.4
atmosphere.Glare = 0.4
atmosphere.Samples = 12
atmosphere.Parent = Lighting

local clouds = Instance.new("CloudCompute")
clouds.Name = "Harbour Clouds"
clouds.Cover = 0.42
clouds.Density = 0.6
clouds.WindSpeed = 14
clouds.WindDirection = Vector2.new(1, 0.2)
clouds.Seed = 29
clouds.Parent = Lighting

-- Clear of y = 0 so nothing standing at y = 0 shares a face with the quay.
local GROUND_LIFT = 0.01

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

local WOOD = Color3.fromRGB(96, 72, 52)
local IRON = Color3.fromRGB(46, 48, 54)

Block("Quay", Vector3.new(0, -0.5 + GROUND_LIFT, 0), Vector3.new(112, 1, 48), Color3.fromRGB(96, 92, 86))
Block("QuayEdge", Vector3.new(0, 0.15, 23.6), Vector3.new(112, 0.3, 0.8), Color3.fromRGB(70, 66, 62))
Block("Harbour", Vector3.new(0, -2, 140), Vector3.new(400, 1, 232), Color3.fromRGB(20, 56, 84))
Block("BackWater", Vector3.new(0, -2, -160), Vector3.new(400, 1, 272), Color3.fromRGB(20, 56, 84))

-- A handle a lattice or strip is anchored to: moved by the heartbeat, never collided with.
local function Handle(name: string, at: CFrame, size: Vector3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	part.Size = size
	part.CFrame = at
	part.Color = IRON
	part.Parent = workspace
	return part
end

-- Two posts and a beam framing a back-row exhibit `width` wide with its top at `top`.
local function Gantry(name: string, centre: Vector3, width: number, top: number)
	for side = -1, 1, 2 do
		Block(`{name}Post{side}`, Vector3.new(centre.X + side * width / 2, top / 2, centre.Z - 1.2), Vector3.new(0.5, top, 0.5), WOOD)
	end
	Block(`{name}Beam`, Vector3.new(centre.X, top + 0.25, centre.Z - 1.2), Vector3.new(width + 0.5, 0.5, 0.5), WOOD)
end

-- The fall this demo was tuned at, twenty times what parts get.
local CLOTH_GRAVITY = Vector3.new(0, -196.2, 0)

local function Group(name: string): ClothGroup
	local group = Instance.new("ClothGroup")
	group.Gravity = CLOTH_GRAVITY
	group.Name = name
	group.Parent = workspace
	return group
end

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

-- Holds `edge` of `lattice` to `target`, or where it was built with no target.
local function Anchor(lattice: Instance, edge: Enum.ClothEdge, target: Instance?)
	local anchor = Instance.new("ClothAnchor")
	anchor.Edge = edge
	if target then
		anchor.Target = target
	end
	anchor.Parent = lattice
end

-- Holds the one particle at (`column`, `row`) to `target`.
local function Corner(lattice: ClothLattice, column: number, row: number, target: Instance)
	local anchor = Instance.new("ClothAnchor")
	anchor.Region = Enum.ClothAnchorRegion.Point
	anchor.Column = column
	anchor.Row = row
	anchor.Target = target
	anchor.Parent = lattice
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

-- A plane MeshPart that a MeshCloth turns into cloth.
local function Plane(name: string, at: CFrame, size: Vector3, color: Color3): MeshPart
	local plane = Instance.new("MeshPart")
	plane.Name = name
	plane.MeshId = "engine.Plane"
	plane.Anchored = true
	plane.CanCollide = false
	plane.Size = size
	plane.CFrame = at
	plane.Color = color
	plane.Parent = workspace
	return plane
end

local function Pin(cloth: MeshCloth, name: string, centre: Vector3, radius: number)
	local pin = Instance.new("ClothPin")
	pin.Name = name
	pin.Center = centre
	pin.Radius = radius
	pin.Parent = cloth
end

-- 0 to 1 and back over `period` seconds, easing at both ends.
local function Swing(t: number, period: number): number
	return 0.5 - 0.5 * math.cos(t * 2 * math.pi / period)
end

local FRONT = 12

-- The flag: its left edge on the pole, the wind blowing down +X.
local flagPole = Block("FlagPole", Vector3.new(-41, 6, FRONT), Vector3.new(0.4, 12, 0.4), WOOD)
local flags = Group("Flag")
flags.Wind = Vector3.new(30, 0, 4)
flags.WindDrag = 1.5
local flag = Lattice(flags, "Flag", CFrame.new(-38, 10, FRONT), Vector2.new(6, 4), Vector2.new(20, 14), Color3.fromRGB(200, 40, 50))
flag.Rigidity = 0.1
Anchor(flag, Enum.ClothEdge.Left, flagPole)

-- The pennant: a 6 by 4 plane stood upright beside its pole, pinned down its -X edge.
local PENNANT = Vector3.new(-28, 8, FRONT)
Block("PennantPole", Vector3.new(PENNANT.X - 3.2, 5, FRONT), Vector3.new(0.4, 10, 0.4), WOOD)
local pennant = Plane("Pennant", CFrame.new(PENNANT) * CFrame.Angles(math.pi / 2, 0, 0), Vector3.new(6, 0.1, 4), Color3.fromRGB(40, 90, 200))
local pennantCloth = Instance.new("MeshCloth")
pennantCloth.Gravity = CLOTH_GRAVITY
pennantCloth.Name = "PennantCloth"
pennantCloth.Resolution = 4
pennantCloth.Rigidity = 0.1
pennantCloth.WindDrag = 0.6
pennantCloth.Parent = pennant
for k = 0, 8 do
	Pin(pennantCloth, `PennantPin{k}`, Vector3.new(-3, 0, -2 + k / 2), 0.35)
end

-- The stall: two panels seamed down the middle, both hung from one rail.
local STALL = Vector3.new(-15, 0, FRONT)
local rail = Block("StallRail", STALL + Vector3.new(0, 9, 0), Vector3.new(10.6, 0.3, 0.3), WOOD)
for side = -1, 1, 2 do
	Block(`StallPost{side}`, STALL + Vector3.new(side * 5.3, 4.5, 0), Vector3.new(0.4, 9, 0.4), WOOD)
end
local stall = Group("Stall")
local leftPanel = Lattice(stall, "LeftPanel", CFrame.new(STALL + Vector3.new(-2.5, 6, 0)), Vector2.new(5, 6), Vector2.new(20, 14), Color3.fromRGB(60, 90, 160))
local rightPanel = Lattice(stall, "RightPanel", CFrame.new(STALL + Vector3.new(2.5, 6, 0)), Vector2.new(5, 6), Vector2.new(20, 14), Color3.fromRGB(230, 200, 120))
Anchor(leftPanel, Enum.ClothEdge.Top, rail)
Anchor(rightPanel, Enum.ClothEdge.Top, rail)
local seam = Instance.new("ClothSeam")
seam.Name = "StallSeam"
seam.LatticeA = leftPanel
seam.LatticeB = rightPanel
seam.EdgeA = Enum.ClothEdge.Right
seam.EdgeB = Enum.ClothEdge.Left
seam.Parent = stall

-- The tarp: a sheet laid flat above a buoy and a crate and let go.
local TARP = Vector3.new(0, 0, FRONT)
Ball("Buoy", TARP + Vector3.new(-2, 2, 0), 4, Color3.fromRGB(220, 90, 50))
Block("Crate", TARP + Vector3.new(3, 1.5, 0), Vector3.new(3, 3, 3), Color3.fromRGB(170, 130, 80))
local tarps = Group("Tarp")
tarps.SelfCollision = true
tarps.Thickness = 0.08
local tarp = Lattice(tarps, "Tarp", CFrame.new(TARP + Vector3.new(0, 7, 0)) * CFrame.Angles(-math.pi / 2, 0, 0), Vector2.new(10, 8), Vector2.new(20, 14), Color3.fromRGB(235, 235, 230))
tarp.Rigidity = 0.05

-- The dome: a plane dropped over a ball it is told to stay outside of.
local DOME = Vector3.new(14, 0, FRONT)
local domeBall = Ball("DomeBall", DOME + Vector3.new(0, 2, 0), 4, Color3.fromRGB(230, 200, 90))
local dome = Plane("Dome", CFrame.new(DOME + Vector3.new(0, 4.4, 0)), Vector3.new(7, 0.1, 7), Color3.fromRGB(235, 235, 245))
local domeCloth = Instance.new("MeshCloth")
domeCloth.Gravity = CLOTH_GRAVITY
domeCloth.Name = "DomeCloth"
domeCloth.Resolution = 4
domeCloth.Body = domeBall
domeCloth.Friction = 1
domeCloth.Thickness = 0.05
domeCloth.Parent = dome
local HAND_REST = DOME + Vector3.new(0, 10, 0)
local hand = Instance.new("MeshPart")
hand.Name = "Hand"
hand.MeshId = "engine.Sphere"
hand.Anchored = true
hand.CanCollide = false
hand.Size = Vector3.new(0.6, 0.6, 0.6)
hand.Position = HAND_REST
hand.Color = Color3.fromRGB(200, 150, 120)
hand.Parent = workspace

-- The windsock: a tube along X, pinned round its -X end to a hoop.
local SOCK = Vector3.new(27, 7, FRONT)
local path = {}
for i = 0, 10 do
	table.insert(path, Vector3.new(-2.5 + i / 2, 0, 0))
end
local sockMesh = Instance.new("EditableMesh")
sockMesh.Name = "WindsockMesh"
sockMesh:SetGeometryFromMesh(math.mesh.tube(path, 0.8, 12))
local sock = Instance.new("MeshPart")
sock.Name = "Windsock"
sock.Anchored = true
sock.CanCollide = false
sock.MeshId = sockMesh.ContentId
sock.Size = Vector3.new(5, 1.6, 1.6)
sock.Position = SOCK
sock.Color = Color3.fromRGB(240, 120, 40)
sock.Parent = workspace
sockMesh.Parent = sock
local sockCloth = Instance.new("MeshCloth")
sockCloth.Gravity = CLOTH_GRAVITY
sockCloth.Name = "WindsockCloth"
sockCloth.Rigidity = 0.3
sockCloth.WindDrag = 0.8
sockCloth.Parent = sock
Pin(sockCloth, "Cuff", Vector3.new(-2.5, 0, 0), 0.9)
Block("Hoop", SOCK - Vector3.new(2.7, 0, 0), Vector3.new(0.2, 2, 2), IRON)
Block("HoopStand", Vector3.new(SOCK.X - 2.7, 3, FRONT), Vector3.new(0.3, 6, 0.3), IRON)

-- The crane: a banner pinned to a jib that swings and turns.
local CRANE = Vector3.new(40, 0, FRONT)
Block("CraneMast", CRANE + Vector3.new(0, 5.5, -3), Vector3.new(0.8, 11, 0.8), IRON)
local jib = Handle("CraneJib", CFrame.new(CRANE + Vector3.new(0, 8, 0)), Vector3.new(4, 0.4, 0.4))
local banners = Group("CraneBanner")
local craneBanner = Lattice(banners, "CraneBanner", CFrame.new(CRANE + Vector3.new(0, 6, 0)), Vector2.new(4, 4), Vector2.new(20, 14), Color3.fromRGB(80, 160, 90))
Anchor(craneBanner, Enum.ClothEdge.Top, jib)

-- The vane: the built-in plane (two triangles) split four times, pinned
-- along its -Z edge in studs in the part's frame (Size 4 by 5).
local VANE = Vector3.new(4, 9, 0)
Block("VaneMast", Vector3.new(VANE.X, 4.4, VANE.Z - 2.5), Vector3.new(0.3, 8.8, 0.3), IRON)
local cape = Plane("Cape", CFrame.new(VANE), Vector3.new(4, 0.1, 5), Color3.fromRGB(150, 30, 60))
local capeCloth = Instance.new("MeshCloth")
capeCloth.Gravity = CLOTH_GRAVITY
capeCloth.Name = "CapeCloth"
capeCloth.Resolution = 4
capeCloth.Rigidity = 0.1
capeCloth.Wind = Vector3.new(0, 0, 10)
capeCloth.Parent = cape
for k = 0, 8 do
	Pin(capeCloth, `CapePin{k}`, Vector3.new(-2 + k / 2, 0, -2.5), 0.15)
end

-- The sail pile: a spar lying across Z and six free sheets above it.
local PILE = Vector3.new(-24, 0, 0)
local spar = Instance.new("MeshPart")
spar.Name = "Spar"
spar.MeshId = "engine.Cylinder"
spar.CollisionShape = Enum.ShapeKind.Cylinder
spar.Anchored = true
spar.Size = Vector3.new(3, 8, 3)
spar.CFrame = CFrame.new(PILE + Vector3.new(0, 1.5, 0)) * CFrame.Angles(math.pi / 2, 0, 0)
spar.Color = Color3.fromRGB(200, 170, 120)
spar.Parent = workspace
local pile = Group("SailPile")
pile.SelfCollision = true
pile.Thickness = 0.08
pile.Substeps = 6
pile.Iterations = 2
local PILE_COLOURS = {
	Color3.fromRGB(230, 80, 70),
	Color3.fromRGB(240, 170, 60),
	Color3.fromRGB(240, 230, 90),
	Color3.fromRGB(90, 200, 110),
	Color3.fromRGB(70, 160, 230),
	Color3.fromRGB(160, 100, 220),
}
for layer, color in PILE_COLOURS do
	-- Each sheet lies flat, offset a little so the layers slide off unevenly.
	local at = CFrame.new(PILE + Vector3.new(layer * 0.25 - 1, 4 + layer * 0.6, 0)) * CFrame.Angles(-math.pi / 2, 0, 0)
	local sheet = Lattice(pile, `Sail{layer}`, at, Vector2.new(7, 6), Vector2.new(22, 18), color)
	sheet.Rigidity = 0.08
end

local BACK = -12

-- The bow tie: weightless, so only the twist shapes it.
local BOW = Vector3.new(-37, 7, BACK)
Gantry("BowGantry", BOW, 12, 10)
local bowGroup = Group("BowTie")
bowGroup.Gravity = Vector3.zero
bowGroup.CollideWithParts = false
bowGroup.SelfCollision = true
bowGroup.Thickness = 0.05
bowGroup.Substeps = 8
bowGroup.Iterations = 4
local bow = Lattice(bowGroup, "BowTie", CFrame.new(BOW), Vector2.new(10, 4), Vector2.new(40, 16), Color3.fromRGB(220, 60, 170))
bow.Rigidity = 0.05
local bowLeft = Handle("BowLeft", CFrame.new(BOW - Vector3.new(5, 0, 0)), Vector3.new(0.2, 4.2, 0.2))
local bowRight = Handle("BowRight", CFrame.new(BOW + Vector3.new(5, 0, 0)), Vector3.new(0.2, 4.2, 0.2))
Anchor(bow, Enum.ClothEdge.Left, bowLeft)
Anchor(bow, Enum.ClothEdge.Right, bowRight)

-- The bunting: both ends turn the same way, so the twist has nowhere to go
-- but into coils.
local BUNTING = Vector3.new(-20, 6, BACK)
Gantry("BuntingGantry", BUNTING, 16, 9)
local buntingGroup = Group("Bunting")
buntingGroup.Gravity = Vector3.new(0, -20, 0)
buntingGroup.CollideWithParts = false
buntingGroup.SelfCollision = true
buntingGroup.Thickness = 0.05
buntingGroup.Substeps = 8
buntingGroup.Iterations = 4
local bunting = Lattice(buntingGroup, "Bunting", CFrame.new(BUNTING), Vector2.new(14, 0.8), Vector2.new(70, 4), Color3.fromRGB(40, 140, 230))
bunting.Rigidity = 0.3
local buntingLeft = Handle("BuntingLeft", CFrame.new(BUNTING - Vector3.new(7, 0, 0)), Vector3.new(0.2, 1, 0.2))
local buntingRight = Handle("BuntingRight", CFrame.new(BUNTING + Vector3.new(7, 0, 0)), Vector3.new(0.2, 1, 0.2))
Anchor(bunting, Enum.ClothEdge.Left, buntingLeft)
Anchor(bunting, Enum.ClothEdge.Right, buntingRight)

-- The banners: the stress bench. Corner `c` (1 is -X -Y, 2 is +X -Y, 3 is
-- -X +Y, 4 is +X +Y) of a SIZE square goes `f` (0 to 1) of the way through
-- its stress, in the sheet's own frame. A good lattice holds its size when
-- pulled, folds when pushed, bends and shears smoothly, and never folds
-- through itself or blows up.
local SIZE = 4
local HALF = SIZE / 2
local BENCH_CELLS = 24
local BENCH_PERIOD = 6
local STRESSES: { [string]: (number, number) -> Vector3 } = {
	-- Pushed together along X by a third: it should fold, not shrink.
	compression = function(c, f)
		local x = if c % 2 == 1 then -HALF else HALF
		local y = if c <= 2 then -HALF else HALF
		return Vector3.new(x * (1 - f / 3), y, 0)
	end,
	-- Pulled apart by a tenth past its size: it should barely stretch.
	tension = function(c, f)
		local x = if c % 2 == 1 then -HALF else HALF
		local y = if c <= 2 then -HALF else HALF
		return Vector3.new(x * (1 + f / 10), y, 0)
	end,
	-- The top edge brought forward and over, along the round a sheet that
	-- curls by `a` from edge to edge ends on: it has to bow, not to swing
	-- over flat.
	bending = function(c, f)
		local x = if c % 2 == 1 then -HALF else HALF
		if c <= 2 or f <= 0 then
			return Vector3.new(x, if c <= 2 then -HALF else HALF, 0)
		end
		local a = f * math.pi * 0.8
		local round = SIZE / a
		return Vector3.new(x, -HALF + round * math.sin(a), round * (1 - math.cos(a)))
	end,
	-- The top edge slid sideways by a third.
	shear = function(c, f)
		local x = if c % 2 == 1 then -HALF else HALF
		local y = if c <= 2 then -HALF else HALF
		return Vector3.new(x + (if c > 2 then SIZE * f / 3 else 0), y, 0)
	end,
	-- The top edge turned a third of the way round, and drawn in by what the
	-- slant of the sides takes: they keep their length, so it winds up and
	-- does not have to stretch.
	torsion = function(c, f)
		local x = if c % 2 == 1 then -HALF else HALF
		if c <= 2 then
			return Vector3.new(x, -HALF, 0)
		end
		local a = f * math.pi * 2 / 3
		return Vector3.new(x * math.cos(a), -HALF + SIZE * math.cos(a / 2), x * math.sin(a))
	end,
}
local BENCH_ORDER = { "compression", "tension", "bending", "shear", "torsion" }
local BENCH_COLOURS = {
	Color3.fromRGB(230, 120, 110),
	Color3.fromRGB(230, 200, 110),
	Color3.fromRGB(130, 210, 120),
	Color3.fromRGB(110, 170, 230),
	Color3.fromRGB(190, 130, 220),
}
local BENCH = Vector3.new(6, 6, BACK)
Gantry("BannerGantry", BENCH, 36, 10)

type Bench = { name: string, origin: CFrame, corners: { Part }, lattice: ClothLattice }
local benches: { Bench } = {}
local benchGroup = Group("StressBanners")
benchGroup.Gravity = Vector3.zero
benchGroup.CollideWithParts = false
benchGroup.SelfCollision = true
-- Four corner pins hold a 576-particle sheet, so it needs more solver work
-- per tick than a sheet hung along a whole edge.
benchGroup.Substeps = 12
benchGroup.Iterations = 6
for index, name in BENCH_ORDER do
	local origin = CFrame.new(BENCH + Vector3.new((index - 3) * (SIZE + 3), 0, 0))
	local lattice = Lattice(benchGroup, name, origin, Vector2.new(SIZE, SIZE), Vector2.new(BENCH_CELLS, BENCH_CELLS), BENCH_COLOURS[index])
	lattice.Elasticity = 0.02
	lattice.Rigidity = 0.15
	local corners = {}
	for c = 1, 4 do
		local handle = Handle(`{name}Corner{c}`, origin * CFrame.new(STRESSES[name](c, 0)), Vector3.new(0.3, 0.3, 0.3))
		table.insert(corners, handle)
		Corner(lattice, if c % 2 == 1 then 0 else BENCH_CELLS - 1, if c <= 2 then 0 else BENCH_CELLS - 1, handle)
	end
	table.insert(benches, { name = name, origin = origin, corners = corners, lattice = lattice })
end

-- The most a link between neighbouring particles has stretched, as a ratio
-- of the lattice's rest spacing.
local function Stretch(lattice: ClothLattice): number
	local particles = lattice:GetParticles()
	local rest = SIZE / (BENCH_CELLS - 1)
	local worst = 0
	for i = 1, #particles do
		if (i - 1) % BENCH_CELLS < BENCH_CELLS - 1 then
			worst = math.max(worst, (particles[i + 1] - particles[i]).Magnitude / rest)
		end
		if i + BENCH_CELLS <= #particles then
			worst = math.max(worst, (particles[i + BENCH_CELLS] - particles[i]).Magnitude / rest)
		end
	end
	return worst
end

-- The torn sail: a sheet on a rail, its bottom corners pulled apart until the
-- links in its middle pass TearStretch and give.
local TEAR = Vector3.new(36, 6.5, BACK)
local TEAR_PERIOD = 6
Gantry("SailGantry", TEAR, 12, 10)
local tearRail = Handle("SailRail", CFrame.new(TEAR + Vector3.new(0, 2.6, 0)), Vector3.new(6, 0.3, 0.3))
local tearGroup = Group("TornSail")
tearGroup.CollideWithParts = false
tearGroup.SelfCollision = true
tearGroup.Thickness = 0.05
tearGroup.Substeps = 8
tearGroup.Iterations = 4
local torn = Lattice(tearGroup, "TornSail", CFrame.new(TEAR), Vector2.new(5, 5), Vector2.new(24, 24), Color3.fromRGB(240, 236, 220))
torn.TearStretch = 1.6
torn.Elasticity = 0.05
Anchor(torn, Enum.ClothEdge.Top, tearRail)
local pullLeft = Handle("PullLeft", CFrame.new(TEAR + Vector3.new(-2.5, -2.5, 0)), Vector3.new(0.3, 0.3, 0.3))
local pullRight = Handle("PullRight", CFrame.new(TEAR + Vector3.new(2.5, -2.5, 0)), Vector3.new(0.3, 0.3, 0.3))
Corner(torn, 0, 0, pullLeft)
Corner(torn, 23, 0, pullRight)

local elapsed, reported, tearCycle = 0, 0, 0
local held: number? = nil
local grabbedAt, grabStart = 0, Vector3.zero
RunService.Heartbeat:Connect(function(dt: number)
	elapsed += dt

	-- Gusts: the wind on the flags swells and drops every few seconds, and a
	-- side wind lifts the windsock.
	flags.Wind = Vector3.new(20 + 15 * math.sin(elapsed * 0.8), 0, 6 * math.sin(elapsed * 1.7))
	pennantCloth.Wind = Vector3.new(18 + 12 * math.sin(elapsed * 0.8), 0, 6 * math.sin(elapsed * 1.7))
	sockCloth.Wind = Vector3.new(30, 120 + 60 * math.sin(elapsed * 1.1), 40 * math.sin(elapsed * 2.3))

	jib.CFrame = CFrame.new(CRANE + Vector3.new(math.sin(elapsed * 1.5) * 4, 8, 0)) * CFrame.Angles(0, elapsed * 0.6, 0)
	cape.CFrame = CFrame.new(VANE) * CFrame.Angles(0, math.sin(elapsed * 0.7) * 0.8, 0)

	-- The hand grabs a dome corner for two seconds of every six.
	local phase = elapsed % 6
	if held == nil and phase >= 3 and phase < 5 then
		local nearest = domeCloth:FindNearestVertex(DOME + Vector3.new(3.5, 0, 3.5))
		if nearest then
			held = nearest.Vertex
			grabbedAt = elapsed
			-- Vertex ids count from 0; the deformed list from 1.
			grabStart = domeCloth:GetDeformedVertices()[nearest.Vertex + 1] or (DOME + Vector3.new(3.5, 1, 3.5))
			domeCloth:PinVertex(nearest.Vertex, true)
		end
	end
	local vertex = held
	if vertex ~= nil then
		local t = elapsed - grabbedAt
		if t < 2 then
			-- Up four studs and a quarter turn round the ball.
			local a = t * math.pi / 4
			local r = grabStart - DOME
			local turned = Vector3.new(r.X * math.cos(a) - r.Z * math.sin(a), 0, r.X * math.sin(a) + r.Z * math.cos(a))
			local at = DOME + turned + Vector3.new(0, r.Y + 2 * t, 0)
			domeCloth:PlaceVertex(vertex, at)
			hand.Position = at + Vector3.new(0, 0.4, 0)
		else
			domeCloth:PinVertex(vertex, false)
			held = nil
			hand.Position = HAND_REST
		end
	end

	-- A turn and a half each way, out and back every twelve seconds.
	local twist = Swing(elapsed, 12) * 3 * math.pi
	bowLeft.CFrame = CFrame.new(BOW - Vector3.new(5, 0, 0)) * CFrame.Angles(twist, 0, 0)
	bowRight.CFrame = CFrame.new(BOW + Vector3.new(5, 0, 0)) * CFrame.Angles(-twist, 0, 0)

	-- Both bunting ends turn together while they close in by a third.
	local wind = Swing(elapsed, 16)
	local gap = 7 * (1 - wind / 3)
	buntingLeft.CFrame = CFrame.new(BUNTING - Vector3.new(gap, 0, 0)) * CFrame.Angles(wind * 6 * math.pi, 0, 0)
	buntingRight.CFrame = CFrame.new(BUNTING + Vector3.new(gap, 0, 0)) * CFrame.Angles(wind * 6 * math.pi, 0, 0)

	-- The banners go out through their stress and back, over and over.
	local f = Swing(elapsed, BENCH_PERIOD)
	for _, bench in benches do
		for c, corner in bench.corners do
			corner.CFrame = bench.origin * CFrame.new(STRESSES[bench.name](c, f))
		end
	end
	if elapsed - reported > 3 then
		reported = elapsed
		for _, bench in benches do
			print(`{bench.name}: worst stretch {string.format("%.3f", Stretch(bench.lattice))}`)
		end
	end

	-- The sail's corners part over three seconds and hold, then it is put
	-- back whole and the corners close for the next pull.
	if elapsed - tearCycle > TEAR_PERIOD then
		tearCycle = elapsed
		print(`torn sail: {torn:GetTornCount()} links torn, reset`)
		torn:Reset()
	end
	local pull = math.min((elapsed - tearCycle) / 3, 1) * 5
	pullLeft.CFrame = CFrame.new(TEAR + Vector3.new(-2.5 - pull, -2.5 - pull * 0.4, 0))
	pullRight.CFrame = CFrame.new(TEAR + Vector3.new(2.5 + pull, -2.5 - pull * 0.4, 0))
end)

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "HarbourCamera")
eye:SetAttribute("FieldOfView", 70)
eye:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, 17, 47), Vector3.new(0, 3, -2)))
