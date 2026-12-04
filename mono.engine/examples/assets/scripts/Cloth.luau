--!strict
-- Native cloth: four ClothGroups, each showing one thing a lattice can do.
--
--   a flag    pinned along its left edge to a pole, streaming in a gusting wind
--   a curtain two lattices joined by a ClothSeam and hung from a rail by their
--             top edges, so the seam is the only thing holding them together
--   a drape   a free sheet dropped onto a ball and a block, held by nothing
--   a banner  pinned to a part that swings back and forth, so the cloth is
--             carried by its anchor's target every tick
--   a cape    any mesh as cloth: a MeshCloth under a plain plane part, split
--             into a fine sheet and held along one edge by ClothPins, so it
--             follows its part as the part turns
--
-- Run with `client --script examples/scripts/Cloth.luau`. Each lattice draws as
-- its own mesh on this side; the server would simulate the same rows for its
-- own queries without sending a particle.

local RunService = game:GetService("RunService")

local floor = Instance.new("Part")
floor.Name = "Floor"
floor.Anchored = true
floor.Size = Vector3.new(80, 1, 40)
floor.Position = Vector3.new(0, -0.5, 0)
floor.Color = Color3.fromRGB(110, 112, 118)
floor.Parent = workspace

local function Post(name: string, position: Vector3, size: Vector3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.Position = position
	part.Color = Color3.fromRGB(90, 70, 55)
	part.Parent = workspace
	return part
end

local function Group(name: string): ClothGroup
	local group = Instance.new("ClothGroup")
	group.Name = name
	group.Parent = workspace
	return group
end

local function Lattice(group: Instance, name: string, at: CFrame, width: number, height: number, color: Color3): ClothLattice
	local lattice = Instance.new("ClothLattice")
	lattice.Name = name
	lattice.CFrame = at
	lattice.Width = width
	lattice.Height = height
	lattice.Columns = 20
	lattice.Rows = 14
	lattice.Color = color
	lattice.Parent = group
	return lattice
end

local function Anchor(lattice: Instance, edge: Enum.ClothEdge, target: Instance?)
	local anchor = Instance.new("ClothAnchor")
	anchor.Edge = edge
	-- No target holds the edge where it was built.
	if target then
		anchor.Target = target
	end
	anchor.Parent = lattice
end

-- The flag: its left edge on the pole, the wind blowing down +X.
local pole = Post("FlagPole", Vector3.new(-30, 6, 0), Vector3.new(0.4, 12, 0.4))
local flags = Group("Flag")
flags.Wind = Vector3.new(30, 0, 4)
flags.WindDrag = 1.5
local flag = Lattice(flags, "Flag", CFrame.new(-27, 10, 0), 6, 4, Color3.fromRGB(200, 40, 50))
flag.Rigidity = 0.1
Anchor(flag, Enum.ClothEdge.Left, pole)

-- The curtain: two panels, the seam joining the first's right edge to the
-- second's left, both hung from one rail.
local rail = Post("CurtainRail", Vector3.new(-10, 9, 0), Vector3.new(10, 0.3, 0.3))
local curtains = Group("Curtain")
local left = Lattice(curtains, "LeftPanel", CFrame.new(-12.5, 6, 0), 5, 6, Color3.fromRGB(60, 90, 160))
local right = Lattice(curtains, "RightPanel", CFrame.new(-7.5, 6, 0), 5, 6, Color3.fromRGB(70, 110, 180))
Anchor(left, Enum.ClothEdge.Top, rail)
Anchor(right, Enum.ClothEdge.Top, rail)
local seam = Instance.new("ClothSeam")
seam.LatticeA = left
seam.LatticeB = right
seam.EdgeA = Enum.ClothEdge.Right
seam.EdgeB = Enum.ClothEdge.Left
seam.Parent = curtains

-- The drape: a sheet laid flat above a ball and a block and let go.
local ball = Instance.new("MeshPart")
ball.Name = "DrapeBall"
ball.MeshId = "engine.Sphere"
ball.CollisionShape = Enum.ShapeKind.Sphere
ball.Anchored = true
ball.Size = Vector3.new(4, 4, 4)
ball.Position = Vector3.new(8, 2, 0)
ball.Color = Color3.fromRGB(220, 200, 120)
ball.Parent = workspace
Post("DrapeBlock", Vector3.new(13, 1.5, 0), Vector3.new(3, 3, 3))
local drapes = Group("Drape")
drapes.SelfCollision = true
drapes.Thickness = 0.08
local sheet = Lattice(drapes, "Sheet", CFrame.new(10, 7, 0) * CFrame.Angles(-math.pi / 2, 0, 0), 10, 8, Color3.fromRGB(235, 235, 230))
sheet.Rigidity = 0.05

-- The banner: pinned to a part that swings, so it is carried every tick.
local swing = Post("BannerArm", Vector3.new(28, 8, 0), Vector3.new(4, 0.4, 0.4))
local banners = Group("Banner")
local banner = Lattice(banners, "Banner", CFrame.new(28, 6, 0), 4, 4, Color3.fromRGB(80, 160, 90))
Anchor(banner, Enum.ClothEdge.Top, swing)

-- The cape: the built-in plane (two triangles) split four times.
local cape = Instance.new("MeshPart")
cape.Name = "Cape"
cape.MeshId = "engine.Plane"
cape.Anchored = true
cape.CanCollide = false
cape.Size = Vector3.new(4, 0.1, 5)
cape.CFrame = CFrame.new(0, 9, 12)
cape.Color = Color3.fromRGB(150, 30, 60)
cape.Parent = workspace
local capeCloth = Instance.new("MeshCloth")
capeCloth.Resolution = 4
capeCloth.Rigidity = 0.1
capeCloth.Wind = Vector3.new(0, 0, 10)
capeCloth.Parent = cape
-- Pins along the plane's -Z edge, in studs in the part's frame (Size 4 by 5).
for k = 0, 8 do
	local pin = Instance.new("ClothPin")
	pin.Center = Vector3.new(-2 + k / 2, 0, -2.5)
	pin.Radius = 0.15
	pin.Parent = capeCloth
end

local elapsed = 0
RunService.Heartbeat:Connect(function(dt: number)
	elapsed += dt
	swing.CFrame = CFrame.new(28 + math.sin(elapsed * 1.5) * 4, 8, 0) * CFrame.Angles(0, elapsed * 0.6, 0)
	cape.CFrame = CFrame.new(0, 9, 12) * CFrame.Angles(0, math.sin(elapsed * 0.7) * 0.8, 0)
	-- Gusts: the wind swells and drops every few seconds.
	flags.Wind = Vector3.new(20 + 15 * math.sin(elapsed * 0.8), 0, 6 * math.sin(elapsed * 1.7))
end)
