--!strict
-- Native soft bodies, three ways.
--
--   a jelly    a piston presses down into it and lifts away; it dents under
--              the piston and springs back, because the part pushes particles
--              out and ShapeRetention pulls them home
--   a cushion  a SoftBodyLayer makes its middle give way far more than its
--              rim; PreviewMode Both draws the rest shape as a faint ghost so
--              the "true position" and the deformed one can be seen together
--   a blob     its Mesh part is carried round a circle, and the soft copy
--              wobbles behind it; every few seconds it is poked from the side
--   primitives a plain block and a ball made soft by a MeshSoftBody parented
--              under each; a press dents them and Recovery brings them back
--   a pillow   a block of memory foam: low Recovery and heavy Damping, so the
--              dent a weight leaves fills back in slowly
--   tissue     a ball bounced up and down with a SoftTissue whose region (its
--              lower half) lags and jiggles as a lump while the rest follows
--
-- Each body is the soft copy of a MeshPart drawing an EditableMesh, built here
-- with GeometryService: half a circle lathed into a sphere, welded at its poles.
--
-- Run with `client --script examples/scripts/SoftBodies.luau`.

local RunService = game:GetService("RunService")

local floor = Instance.new("Part")
floor.Name = "Floor"
floor.Anchored = true
floor.Size = Vector3.new(60, 1, 30)
floor.Position = Vector3.new(0, -0.5, 0)
floor.Color = Color3.fromRGB(105, 110, 120)
floor.Parent = workspace

-- A sphere mesh of radius 1, from a lathed half circle.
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

local function Blob(name: string, position: Vector3, size: Vector3, color: Color3): (MeshPart, SoftBody)
	local part = Instance.new("MeshPart")
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	part.MeshId = SphereMesh().ContentId
	part.Size = size
	part.Position = position
	part.Color = color
	part.Parent = workspace

	local body = Instance.new("SoftBody")
	body.Name = name .. "Soft"
	body.Mesh = part
	body.Color = color
	body.Gravity = Vector3.zero
	body.Parent = workspace
	return part, body
end

-- The jelly, and the piston above it.
local _, jelly = Blob("Jelly", Vector3.new(-16, 2, 0), Vector3.new(4, 4, 4), Color3.fromRGB(90, 200, 120))
jelly.Stiffness = 0.35
jelly.ShapeRetention = 0.08
local piston = Instance.new("Part")
piston.Name = "Piston"
piston.Anchored = true
piston.Size = Vector3.new(2, 2, 2)
piston.Position = Vector3.new(-16, 6, 0)
piston.Color = Color3.fromRGB(70, 70, 75)
piston.Parent = workspace

-- The cushion, soft in the middle, drawn with its rest ghost.
local _, cushion = Blob("Cushion", Vector3.new(0, 1.2, 0), Vector3.new(6, 2.4, 6), Color3.fromRGB(200, 120, 160))
cushion.PreviewMode = Enum.SoftBodyPreview.Both
local middle = Instance.new("SoftBodyLayer")
middle.Center = Vector3.new(0, 1, 0)
middle.Radius = 0.8
middle.Softness = 0.9
middle.Crease = 0.6
middle.Parent = cushion
local weight = Instance.new("MeshPart")
weight.Name = "Weight"
weight.MeshId = "engine.Sphere"
weight.CollisionShape = Enum.ShapeKind.Sphere
weight.Anchored = true
weight.Size = Vector3.new(1.6, 1.6, 1.6)
weight.Position = Vector3.new(0, 4, 0)
weight.Color = Color3.fromRGB(230, 200, 90)
weight.Parent = workspace

-- The blob, carried round a circle.
local carrier, blob = Blob("Blob", Vector3.new(16, 3, 0), Vector3.new(3, 3, 3), Color3.fromRGB(120, 150, 230))
blob.ShapeRetention = 0.05
blob.Damping = 0.7

-- Primitives: a MeshSoftBody under any part makes that part soft.
local function Primitive(name: string, position: Vector3, size: Vector3, ball: boolean, color: Color3): BasePart
	local part: BasePart
	if ball then
		local mesh = Instance.new("MeshPart")
		mesh.MeshId = "engine.Sphere"
		part = mesh
	else
		part = Instance.new("Part")
	end
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	part.Size = size
	part.Position = position
	part.Color = color
	part.Parent = workspace
	return part
end

local block = Primitive("SoftBlock", Vector3.new(-16, 1.5, -10), Vector3.new(3, 3, 3), false, Color3.fromRGB(230, 140, 70))
local blockSoft = Instance.new("MeshSoftBody")
blockSoft.Stiffness = 0.5
blockSoft.Rigidity = 0.3
blockSoft.Recovery = 0.15
blockSoft.Parent = block
local ball = Primitive("SoftBall", Vector3.new(-8, 1.5, -10), Vector3.new(3, 3, 3), true, Color3.fromRGB(240, 220, 90))
local ballSoft = Instance.new("MeshSoftBody")
ballSoft.Recovery = 0.2
ballSoft.Parent = ball
local presses: { Part } = {}
for i, x in { -16, -8 } do
	local press = Instance.new("Part")
	press.Name = `Press{i}`
	press.Anchored = true
	press.Size = Vector3.new(1.2, 1.2, 1.2)
	press.Position = Vector3.new(x, 5, -10)
	press.Color = Color3.fromRGB(70, 70, 75)
	press.Parent = workspace
	table.insert(presses, press)
end

-- The memory foam pillow and the weight that rests on it now and then.
local pillow = Primitive("Pillow", Vector3.new(4, 0.8, -10), Vector3.new(6, 1.6, 4), false, Color3.fromRGB(235, 235, 245))
local foam = Instance.new("MeshSoftBody")
foam.Stiffness = 0.3
foam.Rigidity = 0.15
foam.Recovery = 0.02
foam.Damping = 0.3
foam.Resolution = 3
foam.Parent = pillow
local hand = Instance.new("MeshPart")
hand.Name = "Hand"
hand.MeshId = "engine.Sphere"
hand.CollisionShape = Enum.ShapeKind.Sphere
hand.Anchored = true
hand.Size = Vector3.new(1.8, 1.8, 1.8)
hand.Position = Vector3.new(4, 4, -10)
hand.Color = Color3.fromRGB(200, 150, 120)
hand.Parent = workspace

-- Soft tissue: the lower half of a bouncing ball jiggles.
local bouncer = Primitive("Bouncer", Vector3.new(12, 3, -10), Vector3.new(3, 3, 3), true, Color3.fromRGB(240, 170, 160))
local tissue = Instance.new("SoftTissue")
tissue.Gravity = Vector3.zero
tissue.Parent = bouncer
local belly = Instance.new("SoftTissueRegion")
belly.Center = Vector3.new(0, -0.3, 0)
belly.Radius = 0.45
belly.Softness = 0.9
belly.Jiggle = 0.4
belly.Parent = tissue

local elapsed, poked = 0, 0
RunService.Heartbeat:Connect(function(dt: number)
	elapsed += dt
	-- The piston dips 1.5 into the jelly and lifts out, every four seconds.
	piston.Position = Vector3.new(-16, 4.5 + 1.5 * math.cos(elapsed * math.pi / 2), 0)
	-- The weight settles onto the cushion's middle and lifts away.
	weight.Position = Vector3.new(0, 3.1 + 0.9 * math.cos(elapsed * 0.9), 0)
	carrier.Position = Vector3.new(16 + 4 * math.cos(elapsed), 3, 4 * math.sin(elapsed))
	-- The presses dip into the block and the ball together.
	for _, press in presses do
		press.Position = Vector3.new(press.Position.X, 3.8 + 1.4 * math.cos(elapsed * 1.3), -10)
	end
	-- The ball bounces, its belly a beat behind.
	bouncer.Position = Vector3.new(12, 3 + math.abs(math.sin(elapsed * 2.2)) * 2, -10)
	-- The hand rests on the pillow for two seconds out of every six, then lifts.
	local phase = elapsed % 6
	hand.Position = Vector3.new(4, if phase < 2 then 1.9 else 4, -10)
	if elapsed - poked > 3 then
		poked = elapsed
		blob:Poke(carrier.Position + Vector3.new(1.5, 0, 0), 1.5, Vector3.new(-12, 4, 0))
	end
end)
