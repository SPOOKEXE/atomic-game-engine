--!strict
-- A quarry where loads of rubble fall and lie where they land.
--
--   * a floor with a ramp, a step, a boulder and a drum to fall on
--   * a bowl built in this script as a mesh, which collides as its triangles
--   * a lift that slides to and fro, carrying what lands on it
--   * every five seconds a load of bricks, pebbles, pipes and rocks drops on one
--     of them; now and then a blast throws them about, and once a minute the
--     quarry is swept clean
--
-- The rubble is simulated on the device that draws it. No tick reads it back,
-- so gameplay bodies do not feel it and a replay is the same without it.
-- `MaxBodies` bounds what lies about: past it the oldest make room.
--
-- Features exercised: `GpuBodyField` with `SetShape`, `SetHull`, `Burst`,
-- `Impulse`, `ClearBodies` and `CollideWithWorld`.
--
-- Run it:
--
--     client --script Rubble.luau

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

Lighting.ClockTime = 16
Lighting.Brightness = 2
Lighting.Ambient = Color3.fromRGB(46, 44, 42)
Lighting.OutdoorAmbient = Color3.fromRGB(96, 90, 84)

local sky = Instance.new("SkyboxCompute")
sky.Name = "QuarrySky"
sky.Seed = 4
sky.ZenithColor = Color3.fromRGB(70, 125, 205)
sky.HorizonColor = Color3.fromRGB(205, 190, 170)
sky.Parent = Lighting

-- Looking down into the quarry from its open side. The player's camera is made in
-- Rubble.client.luau. It is set before the hollow, because the script
-- waits for that mesh and a player may join.
game:GetService("Players").CharacterAutoLoads = false
local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
local eye = starterPlayerScripts and starterPlayerScripts:FindFirstChild("DemoCamera")
if eye then
	eye:SetAttribute("Name", "QuarryCamera")
	eye:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, 22, 42), Vector3.new(0, 0, 0)))
end

local function Block(name: string, size: Vector3, frame: CFrame, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.CFrame = frame
	part.Color = colour
	part.Parent = workspace
	return part
end

local STONE = Color3.fromRGB(120, 112, 102)
Block("Floor", Vector3.new(80, 2, 60), CFrame.new(0, -1, 0), Color3.fromRGB(92, 86, 78))
Block("Ramp", Vector3.new(16, 1, 10), CFrame.new(-18, 3, -8) * CFrame.Angles(0, 0, math.rad(20)), STONE)
Block("Step", Vector3.new(10, 3, 10), CFrame.new(16, 1.5, -12), STONE)
local boulder = Block("Boulder", Vector3.new(6, 6, 6), CFrame.new(-4, 1, -14), Color3.fromRGB(104, 98, 92))
boulder.Shape = Enum.PartType.Ball
local drum = Block("Drum", Vector3.new(3, 8, 3), CFrame.new(6, 1.5, -4) * CFrame.Angles(0, 0, math.rad(90)), STONE)
drum.Shape = Enum.PartType.Cylinder

-- --- the hollow --------------------------------------------------------------
--
-- A bowl of triangles, open to the sky, with walls down to the floor so that what
-- rolls against it stops there. Its shape is baked on the tick after
-- the mesh is made, and a collider naming a shape not baked yet collides as
-- its whole box, so it collides only from the second Heartbeat.

local HOLLOW_CELLS = 16
local HOLLOW_SIZE = 20
local HOLLOW_RIM = 3
local hollowAt = Vector3.new(-16, 0, 14)

-- How high the bowl is above the floor, with its middle just clear of it.
local function HollowHeight(x: number, z: number): number
	local r = math.sqrt(x * x + z * z) / (HOLLOW_SIZE / 2)
	return HOLLOW_RIM - 2.5 * math.max(1 - r * r, 0) + 0.25 * math.sin(x * 0.9) * math.cos(z * 0.7)
end

local vertices = {}
for gz = 0, HOLLOW_CELLS do
	for gx = 0, HOLLOW_CELLS do
		local x = (gx / HOLLOW_CELLS - 0.5) * HOLLOW_SIZE
		local z = (gz / HOLLOW_CELLS - 0.5) * HOLLOW_SIZE
		table.insert(vertices, { Position = Vector3.new(x, HollowHeight(x, z), z), Normal = Vector3.yAxis })
	end
end
-- Wound counter-clockwise seen from above, so the surface faces the sky.
local indices: { number } = {}
local span = HOLLOW_CELLS + 1
for gz = 0, HOLLOW_CELLS - 1 do
	for gx = 0, HOLLOW_CELLS - 1 do
		local a = gz * span + gx
		local b, c = a + 1, a + span
		local d = c + 1
		for _, corner in { a, c, b, b, c, d } do
			table.insert(indices, corner)
		end
	end
end

-- A wall from the rim to the floor along each side, facing out. `along` goes to
-- the right of somebody who looks at the wall from outside.
local tallest = 0
for _, vertex in vertices do
	tallest = math.max(tallest, vertex.Position.Y)
end
for _, out in { Vector3.xAxis, -Vector3.xAxis, Vector3.zAxis, -Vector3.zAxis } do
	local along = Vector3.yAxis:Cross(out)
	for step = 0, HOLLOW_CELLS do
		local at = (out * 0.5 + along * (step / HOLLOW_CELLS - 0.5)) * HOLLOW_SIZE
		table.insert(vertices, { Position = at, Normal = out })
		table.insert(vertices, { Position = at + Vector3.yAxis * HollowHeight(at.X, at.Z), Normal = out })
		if step > 0 then
			local top = #vertices - 1
			for _, corner in { top - 3, top - 1, top - 2, top - 2, top - 1, top } do
				table.insert(indices, corner)
			end
		end
	end
end
local hollowMesh = Instance.new("EditableMesh")
assert(hollowMesh:SetGeometry(vertices, indices), "the hollow's mesh was refused")
-- Content a script makes reaches a client only from a place that is sent to it.
hollowMesh.Parent = game:GetService("ReplicatedStorage")
local hollow = Instance.new("MeshPart")
hollow.Name = "Hollow"
hollow.Anchored = true
-- A mesh is stretched into its part's box, so the box is the mesh's own.
hollow.Size = Vector3.new(HOLLOW_SIZE, tallest, HOLLOW_SIZE)
hollow.Position = hollowAt + Vector3.yAxis * (tallest / 2)
hollow.MeshId = hollowMesh.ContentId
hollow.Color = Color3.fromRGB(110, 96, 80)
hollow.Parent = workspace
hollow.CanCollide = false

-- --- the lift ----------------------------------------------------------------

local LIFT_HOME = Vector3.new(14, 3, 14)
local lift = Block("Lift", Vector3.new(8, 1, 8), CFrame.new(LIFT_HOME), Color3.fromRGB(70, 110, 170))

-- --- the rubble --------------------------------------------------------------

local field = Instance.new("GpuBodyField")
field.Name = "Rubble"
field.Position = Vector3.new(0, 14, 0)
field.Bounds = Vector3.new(40, 16, 30)
field.MaxBodies = 30000
field.CollideWithWorld = true
field.SolidBounds = false
field.Friction = 0.7
field.Parent = workspace

field:SetShape(0, "Box", Vector3.new(0.5, 0.25, 0.25), { Color = Color3.fromRGB(150, 70, 52) })
field:SetShape(1, "Sphere", Vector3.new(0.3, 0.3, 0.3), { Color = Color3.fromRGB(140, 136, 128) })
field:SetShape(2, "Capsule", Vector3.new(0.3, 1.2, 0.3), { Color = Color3.fromRGB(90, 96, 104) })
field:SetHull(3, {
	Vector3.new(0.35, 0, 0),
	Vector3.new(-0.3, 0.05, 0.1),
	Vector3.new(0, 0.3, -0.05),
	Vector3.new(0.05, -0.25, 0.1),
	Vector3.new(0.1, 0.05, 0.32),
	Vector3.new(-0.05, -0.05, -0.3),
	Vector3.new(0.22, 0.2, 0.2),
}, { Color = Color3.fromRGB(122, 110, 96) })

-- Where loads drop, in turn: over each thing that catches them.
local drops = {
	Vector3.new(-18, 12, -8),
	Vector3.new(16, 12, -12),
	Vector3.new(-4, 12, -14),
	Vector3.new(6, 12, -4),
	Vector3.new(-16, 12, 14),
	LIFT_HOME + Vector3.new(0, 9, 0),
}
-- Bodies of each shape in one load. A burst spaces its bodies by the largest
-- shape in it, so each shape falls as its own.
local LOAD = { 600, 500, 80, 400 }
local DROP_SECONDS = 5
local BLAST_SECONDS = 11
local SWEEP_SECONDS = 60

local elapsed = 0
local nextDrop = 0
local nextBlast = BLAST_SECONDS
local nextSweep = SWEEP_SECONDS
local dropped = 0
local beats = 0

local loads = Instance.new("IntValue")
loads.Name = "Loads"
loads.Parent = field

RunService.Heartbeat:Connect(function(deltaTime: number)
	elapsed += deltaTime
	beats += 1
	if beats == 2 then
		local part = hollow :: any
		part.CollisionShape = Enum.ShapeKind.Mesh
		part.CollisionGeometry = hollowMesh.ContentId
		part.CanCollide = true
	end

	lift.CFrame = CFrame.new(LIFT_HOME + Vector3.new(8 * math.sin(elapsed * 0.4), 0, 0))

	if elapsed >= nextDrop then
		nextDrop += DROP_SECONDS
		dropped += 1
		local over = drops[(dropped - 1) % #drops + 1]
		for shape, count in LOAD do
			field:Burst(count, CFrame.new(over + Vector3.new(0, shape * 1.5, 0)), Vector3.new(4, 2, 4), {
				Shape = shape - 1,
				Velocity = Vector3.new(0, -4, 0),
				Spread = 1.5,
				Seed = dropped * 4 + shape,
			})
		end
		loads.Value = dropped
	end
	if elapsed >= nextBlast then
		nextBlast += BLAST_SECONDS
		field:Impulse(drops[(dropped % #drops) + 1] - Vector3.new(0, 10, 0), 6, 9)
	end
	if elapsed >= nextSweep then
		nextSweep += SWEEP_SECONDS
		field:ClearBodies()
	end
end)
