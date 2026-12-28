--!strict
-- A quarry yard where every loose thing in the air is one particle of a
-- `ParticleEmitter` with a `Mesh`: stones, leaves, sparks and paper darts. Among them
-- three effects made of parts that a `VisualEffect` plays in time.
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
--   * `VisualEffect` and `EffectEvent`, looping by themselves with no script:
--       - a blast: a flash, fire, stones that raise dust where each one dies, smoke
--         that starts late and a scorch stamped on the ground
--       - a firework: a shell, and at its death a burst, a light and falling sparks
--       - a coil: a beam that flickers three times with a light and sparks at each end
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

-- The effects are watched from one fixed place, where a body would stand in the view.
game:GetService("Players").CharacterAutoLoads = false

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

-- --- effects -------------------------------------------------------------------

-- A soft round picture, for what is smoke and not a solid.
local function Puff(name: string, side: number, texel: (number, number) -> number): string
	local image = Instance.new("EditableImage")
	image.Name = name
	image.Parent = ReplicatedStorage
	assert(image:Resize(side, side), `{name} size was refused`)
	local pixels = buffer.create(side * side * 4)
	for y = 0, side - 1 do
		for x = 0, side - 1 do
			local at = (y * side + x) * 4
			buffer.fill(pixels, at, 255, 3)
			local alpha = texel((x + 0.5) / side * 2 - 1, (y + 0.5) / side * 2 - 1)
			buffer.writeu8(pixels, at + 3, math.clamp(alpha, 0, 1) * 255 // 1)
		end
	end
	assert(image:FromBuffer(pixels), `{name} pixels were refused`)
	return image.ContentId
end
local smoke = Puff("Smoke", 64, function(u: number, v: number)
	local lumps = 0.16 * math.noise(u * 2.3 + 7, v * 2.3, 1) + 0.1 * math.noise(u * 5, v * 5 + 3, 2)
	return math.clamp(1 - math.sqrt(u * u + v * v) * 1.08 + lumps, 0, 1) ^ 1.3 * 0.8
end)
local glow = Puff("Glow", 64, function(u: number, v: number)
	return math.clamp(1 - math.sqrt(u * u + v * v), 0, 1) ^ 2
end)
local rays = Random.new(8)
local reach = {}
for index = 1, 41 do
	reach[index] = rays:NextNumber(0.5, 0.96)
end
local soot = Puff("Soot", 128, function(u: number, v: number)
	local turn = (math.atan2(v, u) / (2 * math.pi)) % 1 * 41
	local first = math.floor(turn)
	local edge = reach[first % 41 + 1] + (reach[(first + 1) % 41 + 1] - reach[first % 41 + 1]) * (turn - first)
	return math.clamp((edge - math.sqrt(u * u + v * v)) / (edge * 0.7), 0, 1) * 0.92
end)

-- The parts of an effect are ordinary instances, authored off. Nothing here writes
-- them again: the events ask them.
local function Effect(name: string, at: Vector3, every: number): VisualEffect
	local host = Block(name, Vector3.new(0.4, 0.2, 0.4), CFrame.new(at), STEEL)
	local effect = Instance.new("VisualEffect")
	effect.Name = name
	effect.Duration = every
	effect.Looped = true
	effect.AutoPlay = true
	effect.Parent = host
	return effect
end
local function Off(name: string, effect: VisualEffect, mesh: string?): ParticleEmitter
	local emitter = Emitter(name, effect, mesh or "")
	emitter.Enabled = false
	return emitter
end
local function At(effect: VisualEffect, time: number, target: Instance): EffectEvent
	local event = Instance.new("EffectEvent")
	event.Name = target.Name
	event.Target = target
	event.Time = time
	event.Parent = effect
	return event
end
local function WhenDies(effect: VisualEffect, source: ParticleEmitter, target: Instance): EffectEvent
	local event = At(effect, 0, target)
	event.Trigger = Enum.EffectTrigger.ParticleDied
	event.Source = source
	return event
end
local function Lamp(name: string, effect: Instance, colour: Color3, bright: number, range: number): PointLight
	local light = Instance.new("PointLight")
	light.Name = name
	light.Color = colour
	light.Brightness = bright
	light.Range = range
	light.Enabled = false
	light.Parent = effect
	return light
end
local FIRE = ColorSequence.new({
	ColorSequenceKeypoint.new(0, Color3.fromRGB(255, 232, 170)),
	ColorSequenceKeypoint.new(0.35, Color3.fromRGB(255, 128, 30)),
	ColorSequenceKeypoint.new(1, Color3.fromRGB(70, 20, 10)),
})

-- The blast.
local blast = Effect("Blast", Vector3.new(3.2, 0.1, -3), 3.4)
local flash = Lamp("Flash", blast, Color3.fromRGB(255, 176, 92), 14, 16)
local burn = At(blast, 0, flash)
burn.Duration = 0.06
burn.FadeTime = 0.4

-- Above the ground by what a ball of it reaches, so that no picture is cut off by it.
local core = Instance.new("Attachment")
core.Name = "Core"
core.Position = Vector3.new(0, 0.95, 0)
core.Parent = blast
local fire = Off("Fire", blast)
fire.Parent = core
fire.Texture = glow
fire.Lifetime = NumberRange.new(0.18, 0.42)
fire.Speed = NumberRange.new(1.5, 5)
fire.SpreadAngle = Vector2.new(100, 100)
fire.Drag = 5
fire.Size = Keys(0, 0.7, 0.25, 1.9, 1, 0.9)
fire.Transparency = Keys(0, 0, 0.5, 0.2, 1, 1)
fire.Color = FIRE
fire.Additive = true
fire.LightEmission = 1
fire.Brightness = 1.2
At(blast, 0, fire).Count = 16

local rubble = Off("Rubble", blast, stone)
rubble.Lifetime = NumberRange.new(0.75, 1.05)
rubble.Speed = NumberRange.new(5, 9)
rubble.SpreadAngle = Vector2.new(58, 58)
rubble.Acceleration = Vector3.new(0, -16, 0)
rubble.RotSpeed = NumberRange.new(-600, 600)
rubble.Rotation = NumberRange.new(0, 360)
rubble.Size = Keys(0, 0.42, 0.9, 0.42, 1, 0.3)
rubble.Color = ColorSequence.new(Color3.fromRGB(120, 104, 88))
rubble.MeshRoughness = 0.95
At(blast, 0.02, rubble).Count = 18

-- Each stone raises dust where it comes down.
local dust = Off("Dust", blast)
dust.Texture = smoke
dust.Lifetime = NumberRange.new(0.5, 0.9)
dust.Speed = NumberRange.new(0.3, 1)
dust.SpreadAngle = Vector2.new(75, 75)
dust.Drag = 2
dust.Rotation = NumberRange.new(0, 360)
dust.Size = Keys(0, 0.25, 1, 1.3)
dust.Transparency = Keys(0, 0.45, 1, 1)
dust.Color = ColorSequence.new(Color3.fromRGB(170, 152, 128))
dust.LightInfluence = 1
WhenDies(blast, rubble, dust).Count = 3

local plume = Off("Plume", blast)
plume.Texture = smoke
plume.Rate = 30
plume.Lifetime = NumberRange.new(1, 1.6)
plume.Speed = NumberRange.new(1, 2)
plume.SpreadAngle = Vector2.new(18, 18)
plume.Acceleration = Vector3.new(0.4, 0.5, 0)
plume.Rotation = NumberRange.new(0, 360)
plume.RotSpeed = NumberRange.new(-30, 30)
plume.Size = Keys(0, 0.4, 1, 2.6)
plume.Transparency = Keys(0, 1, 0.12, 0.15, 0.5, 0.45, 1, 1)
plume.Color = ColorSequence.new(Color3.fromRGB(66, 60, 56), Color3.fromRGB(120, 114, 110))
plume.LightInfluence = 1
At(blast, 0.12, plume).Duration = 0.9

local scorch = Instance.new("ProjectedDecal")
scorch.Name = "Scorch"
scorch.Enabled = false
scorch.Size = Vector3.new(4.6, 4.6, 1)
scorch.CFrame = CFrame.Angles(math.pi / 2, 0, 0)
scorch.ColorMap = soot
scorch.Color = Color3.fromRGB(16, 13, 12)
scorch.RandomSpin = true
scorch.Lifetime = 3
scorch.FadeOutTime = 1.6
scorch.Parent = blast
At(blast, 0.03, scorch)

-- The firework.
local mortar = Effect("Mortar", Vector3.new(-5.6, 1, -13), 2.8)
Block("Tube", Vector3.new(0.7, 1.2, 0.7), CFrame.new(-5.6, 0.6, -13), STEEL, "engine.Cylinder")
local shell = Off("Shell", mortar, "engine.Sphere")
shell.Lifetime = NumberRange.new(0.85, 0.95)
shell.Speed = NumberRange.new(13, 14.5)
shell.SpreadAngle = Vector2.new(9, 5)
shell.Acceleration = Vector3.new(0, -9, 0)
shell.Size = NumberSequence.new(0.26)
shell.LightEmission = 1
shell.Brightness = 4
shell.Color = ColorSequence.new(Color3.fromRGB(255, 214, 150))
At(mortar, 0, shell).Count = 1
local thump = Off("Thump", mortar)
thump.Texture = smoke
thump.Lifetime = NumberRange.new(0.5, 0.9)
thump.Speed = NumberRange.new(1, 4)
thump.SpreadAngle = Vector2.new(24, 24)
thump.Drag = 3
thump.Size = Keys(0, 0.4, 1, 1.5)
thump.Transparency = Keys(0, 0.4, 1, 1)
thump.Color = ColorSequence.new(Color3.fromRGB(196, 190, 182))
At(mortar, 0, thump).Count = 10

local stars = Off("Stars", mortar, "engine.Cube")
stars.Orientation = Enum.ParticleOrientation.VelocityParallel
stars.Lifetime = NumberRange.new(0.7, 1.15)
stars.Speed = NumberRange.new(6.5, 8)
stars.SpreadAngle = Vector2.new(180, 180)
stars.Drag = 2.2
stars.Acceleration = Vector3.new(0, -3, 0)
stars.Squash = NumberSequence.new(2)
stars.Size = Keys(0, 0.17, 0.6, 0.13, 1, 0)
stars.LightEmission = 1
stars.Brightness = 4
stars.MeshCastShadow = false
stars.Color = ColorSequence.new({
	ColorSequenceKeypoint.new(0, Color3.fromRGB(255, 244, 200)),
	ColorSequenceKeypoint.new(0.2, Color3.fromRGB(80, 190, 255)),
	ColorSequenceKeypoint.new(1, Color3.fromRGB(60, 60, 255)),
})
WhenDies(mortar, shell, stars).Count = 130
local bang = WhenDies(mortar, shell, Lamp("Bang", mortar, Color3.fromRGB(120, 190, 255), 10, 22))
bang.Duration = 0.08
bang.FadeTime = 0.5
-- One star in six leaves an ember that drifts down.
local ember = Off("Ember", mortar, "engine.Cube")
ember.Lifetime = NumberRange.new(0.5, 0.9)
ember.Speed = NumberRange.new(0, 0.3)
ember.Acceleration = Vector3.new(0, -2.5, 0)
ember.Size = Keys(0, 0.1, 1, 0)
ember.LightEmission = 1
ember.Brightness = 3
ember.Color = ColorSequence.new(Color3.fromRGB(255, 170, 70))
local left = WhenDies(mortar, stars, ember)
left.Count = 2
left.Chance = 1 / 6

-- The coil. A thin crooked line, bright in the middle.
local crooks = {}
for index = 0, 9 do
	crooks[index] = if index % 9 == 0 then 0 else rays:NextNumber(-0.55, 0.55)
end
local bolt = Puff("Bolt", 128, function(u: number, v: number)
	local along = (u + 1) / 2 * 9
	local index = math.min(math.floor(along), 8)
	local middle = crooks[index] + (crooks[index + 1] - crooks[index]) * (along - index)
	local off = math.abs(v - middle)
	return math.clamp(1 - off / 0.07, 0, 1) + 0.35 * math.clamp(1 - off / 0.4, 0, 1) ^ 2
end)
local coil = Effect("Coil", Vector3.new(-6.4, 0.1, -3.4), 1.9)
local ends = {}
for index, x in { -1.5, 1.5 } do
	local top = Vector3.new(-6.4 + x, 2.5, -3.4)
	Block("Post", Vector3.new(0.24, 2.3, 0.24), CFrame.new(top - Vector3.new(0, 1.35, 0)), TIMBER, "engine.Cylinder")
	Block("Knob", Vector3.one * 0.5, CFrame.new(top), Color3.fromRGB(180, 120, 70), "engine.Sphere")
	local tip = Instance.new("Attachment")
	tip.Name = "Tip" .. index
	tip.Position = Vector3.new(x * 0.86, 2.4, 0)
	tip.Parent = coil
	ends[index] = tip
	local crackle = Off("Crackle" .. index, coil, "engine.Cube")
	crackle.Orientation = Enum.ParticleOrientation.VelocityParallel
	crackle.EmissionDirection = if x < 0 then Enum.NormalId.Right else Enum.NormalId.Left
	crackle.Lifetime = NumberRange.new(0.12, 0.35)
	crackle.Speed = NumberRange.new(2, 6)
	crackle.SpreadAngle = Vector2.new(70, 70)
	crackle.Acceleration = Vector3.new(0, -12, 0)
	crackle.Squash = NumberSequence.new(2)
	crackle.Size = Keys(0, 0.07, 1, 0.02)
	crackle.LightEmission = 1
	crackle.Brightness = 6
	crackle.MeshCastShadow = false
	crackle.Color = ColorSequence.new(Color3.fromRGB(170, 200, 255))
	crackle.Parent = tip
	local burst = At(coil, 0.5, crackle)
	burst.Count = 14
	burst.Repeat = 3
	burst.Interval = 0.17
end
local arc = Instance.new("Beam")
arc.Name = "Arc"
arc.Enabled = false
arc.Attachment0 = ends[1]
arc.Attachment1 = ends[2]
arc.Texture = bolt
arc.TextureLength = 2.6
arc.Width0 = 0.9
arc.Width1 = 0.9
arc.FaceCamera = true
arc.Additive = true
arc.Color = ColorSequence.new(Color3.fromRGB(150, 190, 255))
arc.Parent = coil
for _, target in { arc :: Instance, Lamp("Spark", coil, Color3.fromRGB(130, 170, 255), 6, 12) } do
	local strike = At(coil, 0.5, target)
	strike.Duration = 0.07
	strike.FadeTime = 0.06
	strike.Repeat = 3
	strike.Interval = 0.17
end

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
