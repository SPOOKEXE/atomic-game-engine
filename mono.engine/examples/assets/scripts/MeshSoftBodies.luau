--!strict
-- MeshSoftBody: any part made soft by a MeshSoftBody child.
--
--   primitives a Part block and engine.Sphere, engine.Cylinder and
--              engine.Wedge MeshParts, each soft with its own Stiffness,
--              Rigidity, Recovery and Damping; presses dip into the first
--              three and a swinging weight dents the wedge, so the stiff ones
--              barely give while the loose ones squash and wobble back
--   foam       a memory-foam slab (low Recovery, low Damping, Resolution 3):
--              a hand rests on it, lifts, and the dent fills back in slowly
--   in place   a lathed vase drawing its own EditableMesh; the soft body
--              deforms that mesh where it is instead of drawing a split copy
--   tear       a ball with a TearStretch, struck hard every three seconds so
--              its surface splits, and Mended every six
--
-- Run with `client --script examples/scripts/MeshSoftBodies.luau`.

local RunService = game:GetService("RunService")

local floor = Instance.new("Part")
floor.Name = "Floor"
floor.Anchored = true
floor.Size = Vector3.new(64, 1, 24)
floor.Position = Vector3.new(0, -0.5, 0)
floor.Color = Color3.fromRGB(105, 110, 120)
floor.Parent = workspace

-- A part of `meshId` ("" for a plain Part block), made soft.
local function Soft(name: string, meshId: string, position: Vector3, size: Vector3, color: Color3): (BasePart, MeshSoftBody)
	local part: BasePart
	if meshId == "" then
		part = Instance.new("Part")
	else
		local mesh = Instance.new("MeshPart")
		mesh.MeshId = meshId
		part = mesh
	end
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	part.Size = size
	part.Position = position
	part.Color = color
	part.Parent = workspace
	local soft = Instance.new("MeshSoftBody")
	soft.Name = name .. "Soft"
	soft.Parent = part
	return part, soft
end

local function Mover(name: string, shape: "Block" | "Ball", size: number, position: Vector3): BasePart
	local part: BasePart
	if shape == "Ball" then
		local mesh = Instance.new("MeshPart")
		mesh.MeshId = "engine.Sphere"
		mesh.CollisionShape = Enum.ShapeKind.Sphere
		part = mesh
	else
		part = Instance.new("Part")
	end
	part.Name = name
	part.Anchored = true
	part.Size = Vector3.new(size, size, size)
	part.Position = position
	part.Color = Color3.fromRGB(70, 70, 75)
	part.Parent = workspace
	return part
end

-- The primitives, stiff to loose from left to right.
local _, block = Soft("Block", "", Vector3.new(-24, 1.5, 0), Vector3.new(3, 3, 3), Color3.fromRGB(230, 140, 70))
block.Stiffness = 0.9
block.Rigidity = 0.8
block.Recovery = 0.3
local _, sphere = Soft("Sphere", "engine.Sphere", Vector3.new(-17, 1.5, 0), Vector3.new(3, 3, 3), Color3.fromRGB(240, 220, 90))
sphere.Stiffness = 0.5
sphere.Rigidity = 0.3
sphere.Recovery = 0.15
local _, cylinder = Soft("Cylinder", "engine.Cylinder", Vector3.new(-10, 1.5, 0), Vector3.new(3, 3, 3), Color3.fromRGB(110, 200, 150))
cylinder.Stiffness = 0.3
cylinder.Rigidity = 0.1
cylinder.Recovery = 0.1
cylinder.Damping = 0.6
local _, wedge = Soft("Wedge", "engine.Wedge", Vector3.new(-3, 1.5, 0), Vector3.new(3, 3, 3), Color3.fromRGB(120, 150, 230))
wedge.Stiffness = 0.4
wedge.Recovery = 0.12
wedge.Damping = 0.5

local presses = {}
for i, x in { -24, -17, -10 } do
	table.insert(presses, Mover(`Press{i}`, "Block", 1.2, Vector3.new(x, 5, 0)))
end
local pendulum = Mover("Pendulum", "Ball", 1.4, Vector3.new(-3, 2, 0))

-- The memory-foam slab and the hand that rests on it.
local _, foam = Soft("Foam", "", Vector3.new(6, 0.8, 0), Vector3.new(6, 1.6, 4), Color3.fromRGB(235, 235, 245))
foam.Stiffness = 0.3
foam.Rigidity = 0.15
foam.Recovery = 0.02
foam.Damping = 0.3
foam.Resolution = 3
local hand = Mover("Hand", "Ball", 1.8, Vector3.new(6, 4, 0))
hand.Color = Color3.fromRGB(200, 150, 120)

-- The vase: a lathed profile drawn as its own EditableMesh, deformed in place.
local profile = {}
for i = 0, 10 do
	local y = -1 + i / 5
	table.insert(profile, Vector3.new(0.55 + 0.35 * math.sin(y * 2.4 + 0.6), y, 0))
end
local vaseMesh = Instance.new("EditableMesh")
vaseMesh.Name = "VaseMesh"
GeometryService:ApplyTo(GeometryService:Lathe(profile, 24), vaseMesh)
local vase = Instance.new("MeshPart")
vase.Name = "Vase"
vase.Anchored = true
vase.CanCollide = false
vase.MeshId = vaseMesh.ContentId
vase.Size = Vector3.new(3, 4, 3)
vase.Position = Vector3.new(14, 2, 0)
vase.Color = Color3.fromRGB(200, 110, 160)
vase.Parent = workspace
vaseMesh.Parent = vase
local vaseSoft = Instance.new("MeshSoftBody")
vaseSoft.Name = "VaseSoft"
vaseSoft.Stiffness = 0.4
vaseSoft.Recovery = 0.1
vaseSoft.KeepVolume = false
vaseSoft.Parent = vase
local poker = Mover("Poker", "Ball", 1, Vector3.new(16.5, 2, 0))

-- The ball that tears.
local _, tear = Soft("Tear", "engine.Sphere", Vector3.new(22, 1.5, 0), Vector3.new(3, 3, 3), Color3.fromRGB(220, 60, 60))
tear.Stiffness = 0.6
tear.Recovery = 0.05
tear.TearStretch = 1.4
tear.Resolution = 3

local elapsed, struck, mended = 0, 0, 0
RunService.Heartbeat:Connect(function(dt: number)
	elapsed += dt
	-- The presses dip 1.4 into their primitives, a beat apart.
	for i, press in presses do
		press.Position = Vector3.new(press.Position.X, 3.8 + 1.4 * math.cos(elapsed * 1.3 + i * 0.7), 0)
	end
	-- The weight swings on a 5-stud arm through the wedge's slope.
	local swing = 1.1 * math.sin(elapsed * 1.6)
	pendulum.Position = Vector3.new(-3 + 5 * math.sin(swing), 7.4 - 5 * math.cos(swing), 0)
	-- The hand rests on the foam two seconds of every seven.
	hand.Position = Vector3.new(6, if elapsed % 7 < 2 then 2.1 else 4, 0)
	-- The poker pushes into the vase's side and draws back.
	poker.Position = Vector3.new(16.2 - 0.8 * math.max(0, math.sin(elapsed * 1.5)), 2.2, 0)
	if elapsed - struck > 3 then
		struck = elapsed
		tear:Poke(Vector3.new(22, 3, 0), 1.2, Vector3.new(0, -120, 0))
	end
	if elapsed - mended > 6 then
		mended = elapsed
		tear:Mend()
	end
end)
