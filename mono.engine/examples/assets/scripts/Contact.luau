--!strict
-- Contact under stress: cloth and soft bodies twisted, piled, torn and spun,
-- to show they hold their thickness instead of passing through themselves or
-- each other.
--
--   bow tie   a sheet held by its two short edges, one end turned a turn and
--             a half one way and the other end the other way, then back; self
--             collision keeps the knot in the middle from folding through
--   ribbon    a long narrow strip whose ends both turn the same way, so it
--             winds into coils that press against each other
--   pile      six sheets dropped one above another onto a lying cylinder;
--             they drape and stack in layers instead of merging
--   tear      a sheet hung from a rail whose bottom corners are pulled apart
--             until the middle rips open; every twelve seconds it is Reset
--             and torn again
--   spinner   two soft balls on a turntable arm that swing through posts,
--             squashing round them and springing back; the red one has a
--             TearStretch, so a hard hit splits it, and it Mends itself
--             every six seconds
--
-- Run with `client --script examples/scripts/Contact.luau`.

local RunService = game:GetService("RunService")

local floor = Instance.new("Part")
floor.Name = "Floor"
floor.Anchored = true
floor.Size = Vector3.new(120, 1, 50)
floor.Position = Vector3.new(0, -0.5, 0)
floor.Color = Color3.fromRGB(110, 112, 118)
floor.Parent = workspace

local function Handle(name: string, at: CFrame, size: Vector3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	part.Size = size
	part.CFrame = at
	part.Color = Color3.fromRGB(40, 40, 45)
	part.Parent = workspace
	return part
end

local function Group(name: string): ClothGroup
	local group = Instance.new("ClothGroup")
	group.Name = name
	group.SelfCollision = true
	group.Thickness = 0.05
	group.Parent = workspace
	return group
end

local function Sheet(group: Instance, name: string, at: CFrame, size: Vector2, cells: Vector2, color: Color3): ClothLattice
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

local function Anchor(lattice: Instance, edge: Enum.ClothEdge, target: Instance?): ClothAnchor
	local anchor = Instance.new("ClothAnchor")
	anchor.Edge = edge
	if target then
		anchor.Target = target
	end
	anchor.Parent = lattice
	return anchor
end

local function Corner(lattice: ClothLattice, column: number, row: number, target: Instance)
	local anchor = Instance.new("ClothAnchor")
	anchor.Region = Enum.ClothAnchorRegion.Point
	anchor.Column = column
	anchor.Row = row
	anchor.Target = target
	anchor.Parent = lattice
end

-- 0 to 1 and back over `period` seconds, easing at both ends.
local function Swing(t: number, period: number): number
	return 0.5 - 0.5 * math.cos(t * 2 * math.pi / period)
end

-- The bow tie: weightless, so only the twist shapes it.
local BOW = Vector3.new(-40, 8, 0)
local bowGroup = Group("BowTie")
bowGroup.Gravity = Vector3.zero
bowGroup.CollideWithParts = false
bowGroup.Substeps = 8
bowGroup.Iterations = 4
local bow = Sheet(bowGroup, "BowTie", CFrame.new(BOW), Vector2.new(10, 4), Vector2.new(40, 16), Color3.fromRGB(220, 60, 170))
bow.Rigidity = 0.05
local bowLeft = Handle("BowLeft", CFrame.new(BOW - Vector3.new(5, 0, 0)), Vector3.new(0.2, 4.2, 0.2))
local bowRight = Handle("BowRight", CFrame.new(BOW + Vector3.new(5, 0, 0)), Vector3.new(0.2, 4.2, 0.2))
Anchor(bow, Enum.ClothEdge.Left, bowLeft)
Anchor(bow, Enum.ClothEdge.Right, bowRight)

-- The ribbon: both ends turn the same way, so the twist has nowhere to go
-- but into coils.
local RIBBON = Vector3.new(-18, 6, 0)
local ribbonGroup = Group("Ribbon")
ribbonGroup.Gravity = Vector3.new(0, -20, 0)
ribbonGroup.CollideWithParts = false
ribbonGroup.Substeps = 8
ribbonGroup.Iterations = 4
local ribbon = Sheet(ribbonGroup, "Ribbon", CFrame.new(RIBBON), Vector2.new(14, 0.8), Vector2.new(70, 4), Color3.fromRGB(40, 140, 230))
ribbon.Rigidity = 0.3
local ribbonLeft = Handle("RibbonLeft", CFrame.new(RIBBON - Vector3.new(7, 0, 0)), Vector3.new(0.2, 1, 0.2))
local ribbonRight = Handle("RibbonRight", CFrame.new(RIBBON + Vector3.new(7, 0, 0)), Vector3.new(0.2, 1, 0.2))
Anchor(ribbon, Enum.ClothEdge.Left, ribbonLeft)
Anchor(ribbon, Enum.ClothEdge.Right, ribbonRight)

-- The pile: a log lying across Z and six free sheets above it.
local PILE = Vector3.new(4, 0, 0)
local log = Instance.new("MeshPart")
log.Name = "Log"
log.MeshId = "engine.Cylinder"
log.CollisionShape = Enum.ShapeKind.Cylinder
log.Anchored = true
log.Size = Vector3.new(3, 8, 3)
log.CFrame = CFrame.new(PILE + Vector3.new(0, 1.5, 0)) * CFrame.Angles(math.pi / 2, 0, 0)
log.Color = Color3.fromRGB(230, 215, 140)
log.Parent = workspace
local pileGroup = Group("Pile")
pileGroup.Thickness = 0.08
pileGroup.Substeps = 6
pileGroup.Iterations = 2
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
	local sheet = Sheet(pileGroup, `Layer{layer}`, at, Vector2.new(7, 6), Vector2.new(22, 18), color)
	sheet.Rigidity = 0.08
end

-- The tear: a sheet on a rail, its bottom corners pulled apart until the
-- links in its middle pass TearStretch and give.
local TEAR = Vector3.new(24, 7, 0)
local rail = Handle("TearRail", CFrame.new(TEAR + Vector3.new(0, 2.6, 0)), Vector3.new(6, 0.3, 0.3))
local tearGroup = Group("Tear")
tearGroup.CollideWithParts = false
tearGroup.Substeps = 8
tearGroup.Iterations = 4
local torn = Sheet(tearGroup, "Torn", CFrame.new(TEAR), Vector2.new(5, 5), Vector2.new(24, 24), Color3.fromRGB(235, 235, 225))
torn.TearStretch = 1.6
torn.Elasticity = 0.05
Anchor(torn, Enum.ClothEdge.Top, rail)
local pullLeft = Handle("PullLeft", CFrame.new(TEAR + Vector3.new(-2.5, -2.5, 0)), Vector3.new(0.3, 0.3, 0.3))
local pullRight = Handle("PullRight", CFrame.new(TEAR + Vector3.new(2.5, -2.5, 0)), Vector3.new(0.3, 0.3, 0.3))
Corner(torn, 0, 0, pullLeft)
Corner(torn, 23, 0, pullRight)

-- The spinner: a turntable arm carrying two soft balls through four posts.
local SPIN = Vector3.new(44, 0, 0)
local function SphereMesh(): EditableMesh
	local profile = {}
	for i = 0, 12 do
		local a = -math.pi / 2 + math.pi * i / 12
		table.insert(profile, Vector3.new(math.cos(a), math.sin(a), 0))
	end
	local geometry = GeometryService:Weld(GeometryService:Lathe(profile, 20), 1e-4)
	local mesh = Instance.new("EditableMesh")
	GeometryService:ApplyTo(geometry, mesh)
	return mesh
end
local carriers: { MeshPart } = {}
local spinners: { SoftBody } = {}
for index, color in { Color3.fromRGB(240, 110, 90), Color3.fromRGB(110, 210, 160) } do
	local part = Instance.new("MeshPart")
	part.Name = `Spinner{index}`
	part.Anchored = true
	part.CanCollide = false
	part.MeshId = SphereMesh().ContentId
	part.Size = Vector3.new(3, 3, 3)
	part.Position = SPIN + Vector3.new(if index == 1 then 5 else -5, 2, 0)
	part.Color = color
	part.Parent = workspace
	local body = Instance.new("SoftBody")
	body.Name = `Spinner{index}Soft`
	body.Mesh = part
	body.Color = color
	body.Gravity = Vector3.zero
	body.Stiffness = 0.4
	body.ShapeRetention = 0.06
	body.Damping = 0.8
	if index == 1 then
		body.TearStretch = 1.8
	end
	body.Parent = workspace
	table.insert(carriers, part)
	table.insert(spinners, body)
end
for k = 0, 3 do
	local a = k * math.pi / 2 + math.pi / 4
	local post = Instance.new("Part")
	post.Name = `Post{k}`
	post.Anchored = true
	post.Size = Vector3.new(0.6, 4, 0.6)
	post.Position = SPIN + Vector3.new(5 * math.cos(a), 2, 5 * math.sin(a))
	post.Color = Color3.fromRGB(70, 70, 75)
	post.Parent = workspace
end
local hub = Handle("Hub", CFrame.new(SPIN + Vector3.new(0, 2, 0)), Vector3.new(10, 0.3, 0.3))

local elapsed, cycle, mended = 0, 0, 0
RunService.Heartbeat:Connect(function(dt: number)
	elapsed += dt

	-- A turn and a half each way, out and back every twelve seconds.
	local twist = Swing(elapsed, 12) * 3 * math.pi
	bowLeft.CFrame = CFrame.new(BOW - Vector3.new(5, 0, 0)) * CFrame.Angles(twist, 0, 0)
	bowRight.CFrame = CFrame.new(BOW + Vector3.new(5, 0, 0)) * CFrame.Angles(-twist, 0, 0)

	-- Both ribbon ends turn together while they close in by a third.
	local wind = Swing(elapsed, 16)
	local gap = 7 * (1 - wind / 3)
	ribbonLeft.CFrame = CFrame.new(RIBBON - Vector3.new(gap, 0, 0)) * CFrame.Angles(wind * 6 * math.pi, 0, 0)
	ribbonRight.CFrame = CFrame.new(RIBBON + Vector3.new(gap, 0, 0)) * CFrame.Angles(wind * 6 * math.pi, 0, 0)

	-- The tear: the corners part over eight seconds and hold, then the sheet
	-- is put back whole and the corners close for the next pull.
	if elapsed - cycle > 12 then
		cycle = elapsed
		print(`tear: {torn:GetTornCount()} links torn, reset`)
		torn:Reset()
	end
	local pull = math.min((elapsed - cycle) / 8, 1) * 5
	pullLeft.CFrame = CFrame.new(TEAR + Vector3.new(-2.5 - pull, -2.5 - pull * 0.4, 0))
	pullRight.CFrame = CFrame.new(TEAR + Vector3.new(2.5 + pull, -2.5 - pull * 0.4, 0))

	-- The turntable: a full turn every three seconds.
	local spin = elapsed * 2 * math.pi / 3
	hub.CFrame = CFrame.new(SPIN + Vector3.new(0, 2, 0)) * CFrame.Angles(0, -spin, 0)
	for index, part in carriers do
		local a = spin + (index - 1) * math.pi
		part.Position = SPIN + Vector3.new(5 * math.cos(a), 2, 5 * math.sin(a))
	end
	if elapsed - mended > 6 then
		mended = elapsed
		local split = spinners[1]:Mend()
		if split > 0 then
			print(`spinner: mended {split} edges, volume {string.format("%.2f", spinners[1]:GetVolumeRatio() or 1)}`)
		end
	end
end)
