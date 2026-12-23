--!strict
-- A quarry yard at dusk where every loose thing in the air is one particle of a
-- `ParticleEmitter` with a `Mesh`: stones, leaves, sparks and paper darts.
--
-- Features exercised:
--
--   * `Mesh` with an `EditableMesh` made here and with engine meshes
--   * `RotSpeed` with no `MeshSpinAxis`, so each stone tumbles about an axis of its own
--   * `Orientation`: sparks and hail lie along the way they fly, darts point along it
--   * `Size`, `Squash` and `Color` over a life
--   * `LightEmission` and `Brightness` on sparks that bloom, `MeshMetalness` on swarf
--   * `FarMesh`: stones past `MeshFarDistance` are drawn as a cheaper shape
--   * the sun's shadow of each mesh particle, and a mirror that shows them all
--
-- Run it:
--
--     client --script Effects.luau

local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

Lighting.ClockTime = 15.9
Lighting.GeographicLatitude = 44
Lighting.Brightness = 1.25
Lighting.Ambient = Color3.fromRGB(18, 20, 26)
Lighting.OutdoorAmbient = Color3.fromRGB(44, 50, 62)

local sky = Instance.new("SkyboxCompute")
sky.Name = "YardSky"
sky.Seed = 5
sky.ZenithColor = Color3.fromRGB(44, 74, 132)
sky.HorizonColor = Color3.fromRGB(224, 176, 132)
sky.Parent = Lighting

-- --- camera ------------------------------------------------------------------

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "StarterPlayerScripts is missing")
local demoCamera = starterPlayerScripts:FindFirstChild("DemoCamera")
assert(demoCamera ~= nil, "DemoCamera is missing")
demoCamera:SetAttribute("Name", "YardCamera")
demoCamera:SetAttribute("FieldOfView", 48)
demoCamera:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(-0.5, 4.4, 8.5), Vector3.new(-0.5, 3.4, -8)))

-- --- meshes ------------------------------------------------------------------

type Point = { number }

-- A mesh of flat triangles, each with its own normal, facing out from its middle.
-- `sheet` gives every triangle a second side instead.
local function Facets(name: string, points: { Point }, faces: { { number } }, sheet: boolean?): string
	local vertices, indices = {}, {}
	local function Add(a: Point, b: Point, c: Point)
		local first = Vector3.new(a[1], a[2], a[3])
		local along, across = Vector3.new(b[1], b[2], b[3]) - first, Vector3.new(c[1], c[2], c[3]) - first
		local normal = along:Cross(across).Unit
		for _, point in { a, b, c } do
			table.insert(vertices, { Position = Vector3.new(point[1], point[2], point[3]), Normal = normal })
			table.insert(indices, #vertices - 1)
		end
	end
	for _, face in faces do
		local a, b, c = points[face[1]], points[face[2]], points[face[3]]
		local middle = Vector3.new(a[1] + b[1] + c[1], a[2] + b[2] + c[2], a[3] + b[3] + c[3])
		local normal = Vector3.new(b[1] - a[1], b[2] - a[2], b[3] - a[3]):Cross(
			Vector3.new(c[1] - a[1], c[2] - a[2], c[3] - a[3])
		)
		if sheet then
			Add(a, b, c)
			Add(a, c, b)
		elseif normal:Dot(middle) < 0 then
			Add(a, c, b)
		else
			Add(a, b, c)
		end
	end
	local mesh = Instance.new("EditableMesh")
	mesh.Name = name
	mesh.Parent = ReplicatedStorage
	assert(mesh:SetGeometry(vertices, indices), `{name} was refused`)
	return mesh.ContentId
end

-- An icosahedron knocked out of shape: twenty flat faces that read as a broken stone.
local GOLDEN = (1 + math.sqrt(5)) / 2
local function Stone(name: string, seed: number, flat: number): string
	local random = Random.new(seed)
	local points: { Point } = {}
	for _, corner in
		{
			{ -1, GOLDEN, 0 }, { 1, GOLDEN, 0 }, { -1, -GOLDEN, 0 }, { 1, -GOLDEN, 0 },
			{ 0, -1, GOLDEN }, { 0, 1, GOLDEN }, { 0, -1, -GOLDEN }, { 0, 1, -GOLDEN },
			{ GOLDEN, 0, -1 }, { GOLDEN, 0, 1 }, { -GOLDEN, 0, -1 }, { -GOLDEN, 0, 1 },
		}
	do
		local reach = random:NextNumber(0.62, 1.15)
		table.insert(points, { corner[1] * reach, corner[2] * reach * flat, corner[3] * reach })
	end
	return Facets(name, points, {
		{ 1, 12, 6 }, { 1, 6, 2 }, { 1, 2, 8 }, { 1, 8, 11 }, { 1, 11, 12 },
		{ 2, 6, 10 }, { 6, 12, 5 }, { 12, 11, 3 }, { 11, 8, 7 }, { 8, 2, 9 },
		{ 4, 10, 5 }, { 4, 5, 3 }, { 4, 3, 7 }, { 4, 7, 9 }, { 4, 9, 10 },
		{ 5, 10, 6 }, { 3, 5, 12 }, { 7, 3, 11 }, { 9, 7, 8 }, { 10, 9, 2 },
	})
end
local stone, chip = Stone("Stone", 4, 0.8), Stone("Chip", 9, 0.35)

-- A leaf folded along its rib and curled at the tip.
local leaf = Facets("Leaf", {
	{ 0, 0, -1 }, { -0.42, 0.16, -0.2 }, { 0.42, 0.16, -0.2 },
	{ 0, 0, 0 }, { -0.3, 0.2, 0.45 }, { 0.3, 0.2, 0.45 }, { 0, 0.22, 1 },
}, {
	{ 1, 4, 2 }, { 1, 3, 4 }, { 2, 4, 5 }, { 4, 3, 6 }, { 5, 4, 7 }, { 4, 6, 7 },
}, true)

-- A paper dart. Its nose is its front, -Z.
local dart = Facets("Dart", {
	{ 0, 0, -1 }, { -0.62, 0.12, 0.8 }, { 0.62, 0.12, 0.8 }, { 0, 0, 0.8 }, { 0, -0.34, 0.8 },
}, {
	{ 1, 4, 2 }, { 1, 3, 4 }, { 1, 5, 4 },
}, true)

-- --- the yard ----------------------------------------------------------------

local function Block(name: string, size: Vector3, place: CFrame, colour: Color3, mesh: string?): MeshPart
	local part = Instance.new("MeshPart")
	part.Name = name
	part.MeshId = mesh or "engine.Cube"
	part.Anchored = true
	part.Size = size
	part.CFrame = place
	part.Color = colour
	part.Parent = workspace
	return part
end

local STEEL, TIMBER = Color3.fromRGB(70, 76, 84), Color3.fromRGB(96, 70, 48)
Block("Yard", Vector3.new(90, 1, 90), CFrame.new(0, -0.5, 12), Color3.fromRGB(104, 92, 78))
Block("Face", Vector3.new(70, 14, 4), CFrame.new(0, 6, -22), Color3.fromRGB(138, 112, 86))
for index = 0, 6 do
	-- Ledges, so the quarry's wall is not one flat sheet.
	Block(
		"Ledge",
		Vector3.new(9, 2.5 + index * 1.3 % 4, 2),
		CFrame.new(-30 + index * 10, 1.25 + index * 1.7 % 6, -19.5),
		Color3.fromRGB(124 + index * 5 % 18, 102, 80)
	)
end

local function Emitter(name: string, on: Instance, mesh: string): ParticleEmitter
	local emitter = Instance.new("ParticleEmitter")
	emitter.Name = name
	emitter.Mesh = mesh
	emitter.Parent = on
	return emitter
end

local function Keys(...: number): NumberSequence
	local given, points = { ... }, {}
	for index = 1, #given, 2 do
		table.insert(points, NumberSequenceKeypoint.new(given[index], given[index + 1]))
	end
	return NumberSequence.new(points)
end

-- --- the crusher: stones ------------------------------------------------------

Block("Hopper", Vector3.new(3.6, 2.2, 3), CFrame.new(-10, 1.1, -8), STEEL)
local mouth = Block("Mouth", Vector3.new(2.4, 0.3, 1.8), CFrame.new(-10, 2.3, -8), Color3.fromRGB(30, 32, 36))
for index, mesh in { stone, chip } do
	local stones = Emitter("Stones", mouth, mesh)
	stones.FarMesh = "engine.Cube"
	stones.MeshFarDistance = 60
	stones.MeshRoughness = 0.95
	stones.Rate = if index == 1 then 16 else 40
	stones.Lifetime = NumberRange.new(1.25, 1.6)
	stones.Speed = NumberRange.new(9, 13)
	stones.SpreadAngle = Vector2.new(16, 16)
	stones.Acceleration = Vector3.new(0, -17, 0)
	stones.RotSpeed = NumberRange.new(-420, 420)
	stones.Rotation = NumberRange.new(0, 360)
	stones.Size = if index == 1 then Keys(0, 0.7, 0.86, 0.7, 1, 0) else Keys(0, 0.34, 0.8, 0.3, 1, 0)
	stones.Color = ColorSequence.new(Color3.fromRGB(158, 146, 130), Color3.fromRGB(126, 114, 100))
end

-- --- the grinder: sparks and swarf --------------------------------------------

Block("Bench", Vector3.new(4, 1.6, 2), CFrame.new(-1.5, 0.8, -6), TIMBER)
local wheel = Block("Wheel", Vector3.new(1.5, 0.3, 1.5), CFrame.new(-1.5, 2.3, -6) * CFrame.Angles(math.pi / 2, 0, 0), STEEL, "engine.Cylinder")
local nib = Block("Nib", Vector3.new(0.1, 0.1, 0.1), CFrame.new(-0.95, 2.75, -5.9) * CFrame.Angles(0, 0, 0.25), STEEL)
nib.Visible = false

local sparks = Emitter("Sparks", nib, "engine.Cube")
sparks.EmissionDirection = Enum.NormalId.Right
sparks.Orientation = Enum.ParticleOrientation.VelocityParallel
sparks.Rate = 420
sparks.Lifetime = NumberRange.new(0.3, 0.75)
sparks.Speed = NumberRange.new(6, 12)
sparks.SpreadAngle = Vector2.new(13, 13)
sparks.Acceleration = Vector3.new(0, -14, 0)
sparks.Drag = 0.8
-- Stretched along the flight: a cube drawn as a streak.
sparks.Squash = NumberSequence.new(2.6)
sparks.Size = Keys(0, 0.09, 1, 0.03)
sparks.LightEmission = 1
sparks.Brightness = 3.5
sparks.MeshCastShadow = false
sparks.Color = ColorSequence.new({
	ColorSequenceKeypoint.new(0, Color3.fromRGB(255, 226, 150)),
	ColorSequenceKeypoint.new(0.4, Color3.fromRGB(255, 132, 34)),
	ColorSequenceKeypoint.new(1, Color3.fromRGB(120, 18, 4)),
})
local swarf = Emitter("Swarf", nib, chip)
swarf.EmissionDirection = Enum.NormalId.Right
swarf.Rate = 26
swarf.Lifetime = NumberRange.new(0.5, 0.75)
swarf.Speed = NumberRange.new(3, 6)
swarf.SpreadAngle = Vector2.new(28, 28)
swarf.Acceleration = Vector3.new(0, -14, 0)
swarf.RotSpeed = NumberRange.new(-900, 900)
swarf.Rotation = NumberRange.new(0, 360)
swarf.Size = NumberSequence.new(0.16)
swarf.MeshMetalness = 1
swarf.MeshRoughness = 0.25
swarf.Color = ColorSequence.new(Color3.fromRGB(214, 220, 228))

-- --- the tree: leaves ----------------------------------------------------------

Block("Trunk", Vector3.new(0.9, 5, 0.9), CFrame.new(6.6, 2.5, -9) * CFrame.Angles(0, 0, 0.06), TIMBER, "engine.Cylinder")
local crown = Block("Crown", Vector3.new(6, 4.2, 5), CFrame.new(6.4, 6, -9), Color3.fromRGB(150, 84, 30), "engine.Sphere")
crown.Visible = false
local function Leaves(name: string): ParticleEmitter
	local leaves = Emitter(name, crown, leaf)
	leaves.Shape = Enum.ParticleEmitterShape.Sphere
	leaves.MeshRoughness = 0.75
	leaves.Rotation = NumberRange.new(0, 360)
	leaves.Color = ColorSequence.new({
		ColorSequenceKeypoint.new(0, Color3.fromRGB(206, 122, 34)),
		ColorSequenceKeypoint.new(1, Color3.fromRGB(150, 62, 26)),
	})
	return leaves
end
-- The crown itself: leaves that stay where they grew and only shiver.
local held = Leaves("Crown")
held.Rate = 340
held.Lifetime = NumberRange.new(5, 5)
held.Speed = NumberRange.new(0, 0.05)
held.RotSpeed = NumberRange.new(-14, 14)
held.Size = Keys(0, 0, 0.08, 0.62, 0.92, 0.62, 1, 0)
local falling = Leaves("Falling")
falling.Rate = 14
falling.Lifetime = NumberRange.new(5, 6)
falling.Speed = NumberRange.new(0.1, 0.4)
falling.Acceleration = Vector3.new(-0.22, -0.4, 0.3)
falling.NoiseStrength = 1.6
falling.NoiseFrequency = 0.4
falling.RotSpeed = NumberRange.new(-160, 160)
falling.Size = Keys(0, 0, 0.06, 0.46, 0.94, 0.46, 1, 0)

-- --- paper darts ---------------------------------------------------------------

local hand = Block("Hand", Vector3.new(0.2, 1.2, 4), CFrame.new(-16, 5.4, -4) * CFrame.Angles(0, 0, 0.12), STEEL)
hand.Visible = false
local darts = Emitter("Darts", hand, dart)
darts.EmissionDirection = Enum.NormalId.Right
darts.Orientation = Enum.ParticleOrientation.VelocityPerpendicular
darts.Rate = 1.6
darts.Lifetime = NumberRange.new(5.5, 5.5)
darts.Speed = NumberRange.new(5, 6)
darts.SpreadAngle = Vector2.new(4, 7)
darts.Acceleration = Vector3.new(0, -0.35, 0.1)
darts.NoiseStrength = 1.2
darts.NoiseFrequency = 0.18
darts.MeshRoughness = 0.9
darts.Size = Keys(0, 0, 0.03, 0.95, 0.97, 0.95, 1, 0)
darts.Color = ColorSequence.new(Color3.fromRGB(238, 236, 228))

-- --- a mirror behind them -------------------------------------------------------

local glass = Block("Glass", Vector3.new(9, 5, 0.2), CFrame.lookAt(Vector3.new(14, 2.8, -11), Vector3.new(2, 0.4, 2)), Color3.new(1, 1, 1))
glass.CastShadow = false
local reflection = Instance.new("SurfaceCamera")
reflection.Face = Enum.NormalId.Front
reflection.SurfaceSize = Vector3.new(640, 356, 0)
reflection.Parent = glass

RunService.Heartbeat:Connect(function(delta: number)
	wheel.CFrame *= CFrame.Angles(0, delta * 30, 0)
end)
