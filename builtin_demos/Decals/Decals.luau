--!strict
-- A firing range where everything that marks a surface is a `ProjectedDecal`.
--
-- Features exercised:
--
--   * `Stamp`: a gun peppers a ball, a column, a stepped wall and a swinging
--     board. Each hit is one stamp of one authored decal, which holds at most
--     `MaxStamps` of them and fades the oldest out
--   * a stamp that sticks to the moving part it hit
--   * colour, normal, roughness and metalness: a chipped hole that shows metal
--   * emission and `Lifetime`: scorches whose embers die before the soot does
--   * footprints a walker leaves, each fading by itself
--   * `Flatness`: a puddle that is level over uneven paving
--   * an area marker that travels over steps and does not paint the person
--     standing in it, because `Receivers` is `Scenery`
--   * `TileSize` and `HeightMix`: earth and fallen leaves heaped over the floor and
--     the feet of what stands on it, which thin out clod by clod and leaf by leaf
--   * a mirror behind the targets that shows the same marks from the other side
--
-- The stamps are made in `Decals.client.luau`. A stamp belongs
-- to the machine that made it, so a game sends the hit and each client stamps.
--
-- Run it:
--
--     client --script Decals.luau

local CharacterService = game:GetService("CharacterService")
local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

Lighting.ClockTime = 16.4
Lighting.Brightness = 1.3
Lighting.Ambient = Color3.fromRGB(16, 18, 22)
Lighting.OutdoorAmbient = Color3.fromRGB(34, 39, 48)

local sky = Instance.new("SkyboxCompute")
sky.Name = "RangeSky"
sky.Seed = 11
sky.ZenithColor = Color3.fromRGB(64, 112, 188)
sky.HorizonColor = Color3.fromRGB(188, 200, 214)
sky.Parent = Lighting

-- --- pictures ----------------------------------------------------------------

local function Smooth(low: number, high: number, at: number): number
	local t = math.clamp((at - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- A ring of `count` random heights read round a circle, for ragged outlines.
local function Ragged(seed: number, count: number): (number) -> number
	local random = Random.new(seed)
	local heights = {}
	for index = 1, count do
		heights[index] = random:NextNumber()
	end
	return function(angle: number): number
		local at = (angle / (2 * math.pi)) % 1 * count
		local first = math.floor(at)
		return heights[first % count + 1]
			+ (heights[(first + 1) % count + 1] - heights[first % count + 1]) * Smooth(0, 1, at - first)
	end
end

type Texel = (u: number, v: number) -> (number, number, number, number)

-- Paints a square picture. `u` and `v` run from -1 to 1 with `v` up.
local function Picture(name: string, side: number, space: string, texel: Texel): string
	local image = Instance.new("EditableImage")
	image.Name = name
	image.ColorSpace = space
	image.Parent = ReplicatedStorage
	assert(image:Resize(side, side), `{name} size was refused`)
	local pixels = buffer.create(side * side * 4)
	for y = 0, side - 1 do
		for x = 0, side - 1 do
			local red, green, blue, alpha =
				texel((x + 0.5) / side * 2 - 1, 1 - (y + 0.5) / side * 2)
			local at = (y * side + x) * 4
			buffer.writeu8(pixels, at, math.clamp(red, 0, 1) * 255 // 1)
			buffer.writeu8(pixels, at + 1, math.clamp(green, 0, 1) * 255 // 1)
			buffer.writeu8(pixels, at + 2, math.clamp(blue, 0, 1) * 255 // 1)
			buffer.writeu8(pixels, at + 3, math.clamp(alpha, 0, 1) * 255 // 1)
		end
	end
	assert(image:FromBuffer(pixels), `{name} pixels were refused`)
	return image.ContentId
end

-- The normal map of a height field, `depth` being how steep a full step is.
local function Relief(name: string, side: number, depth: number, height: (number, number) -> number): string
	local step = 2 / side
	return Picture(name, side, "linear", function(u: number, v: number)
		local x = (height(u - step, v) - height(u + step, v)) * depth
		local y = (height(u, v - step) - height(u, v + step)) * depth
		local length = math.sqrt(x * x + y * y + 1)
		return x / length * 0.5 + 0.5, y / length * 0.5 + 0.5, 1 / length * 0.5 + 0.5, 1
	end)
end

-- A hole punched through paint to bare metal, with a chipped rim.
local chips = Ragged(3, 23)
local function HoleRadius(u: number, v: number): number
	return math.sqrt(u * u + v * v) / (0.78 + 0.34 * chips(math.atan2(v, u)))
end
local function HoleHeight(u: number, v: number): number
	local radius = HoleRadius(u, v)
	return Smooth(0.1, 0.42, radius) + 0.3 * (1 - math.abs(math.clamp((radius - 0.5) / 0.16, -1, 1)))
end
local holeColour = Picture("HoleColour", 128, "srgb", function(u: number, v: number)
	local radius = HoleRadius(u, v)
	local bare = 0.1 + 0.62 * Smooth(0.16, 0.5, radius)
	return bare, bare * 0.99, bare * 0.97, 1 - Smooth(0.68, 0.78, radius)
end)
local holeNormal = Relief("HoleNormal", 128, 1.4, HoleHeight)

-- Soot thrown outwards, and the embers left in the middle of it.
local rays = Ragged(8, 61)
local clumps = Ragged(21, 17)
local function Soot(u: number, v: number): number
	local radius, angle = math.sqrt(u * u + v * v), math.atan2(v, u)
	local reach = 0.36 + 0.3 * rays(angle) + 0.28 * clumps(angle)
	return 1 - Smooth(0.35 * reach, reach, radius)
end
local sootColour = Picture("SootColour", 256, "srgb", function(u: number, v: number)
	local radius = math.sqrt(u * u + v * v)
	local grey = 0.045 + 0.12 * Smooth(0.2, 0.8, radius)
	return grey * 1.1, grey, grey * 0.92, Soot(u, v) * 0.96
end)
local emberGlow = Picture("EmberGlow", 128, "srgb", function(u: number, v: number)
	local radius = math.sqrt(u * u + v * v)
	-- Cracks run where a noise field crosses zero, and a second one breaks them up.
	local crack = 1 - Smooth(0.02, 0.17, math.abs(math.noise(u * 5.3 + 9.1, v * 5.3, 2.7)))
	local bed = Smooth(-0.35, 0.3, math.noise(u * 9, v * 9 + 4.2, 7.3))
	local heat = math.max(crack * bed, 0.35 * bed * bed) * (1 - Smooth(0.12, 0.46, radius))
	return heat, heat * 0.42, heat * 0.08, 1
end)

-- A boot: a sole and a heel, with bars across them.
local function Boot(u: number, v: number): number
	local sole = math.sqrt((u / 0.42) ^ 2 + ((v - 0.3) / 0.58) ^ 2)
	local heel = math.sqrt((u / 0.34) ^ 2 + ((v + 0.66) / 0.26) ^ 2)
	return 1 - Smooth(0.86, 1, math.min(sole, heel))
end
local function Tread(u: number, v: number): number
	return -Boot(u, v) * (0.55 + 0.45 * Smooth(-0.3, 0.3, math.sin(v * 26 + math.abs(u) * 5)))
end
local bootColour = Picture("BootColour", 128, "srgb", function(u: number, v: number)
	return 0.13, 0.1, 0.075, Boot(u, v) * (0.35 - 0.5 * Tread(u, v))
end)
local bootNormal = Relief("BootNormal", 128, 0.8, Tread)

-- Standing water: a lobed outline that thins towards the edge.
local shore = Ragged(5, 9)
local water = Picture("Water", 256, "srgb", function(u: number, v: number)
	local radius = math.sqrt(u * u + v * v)
	local reach = 0.62 + 0.34 * shore(math.atan2(v, u))
	return 0.05, 0.055, 0.06, 1 - Smooth(reach - 0.09, reach, radius)
end)

-- The marker: a rim, a thinner ring inside it and four ticks.
local marker = Picture("Marker", 512, "srgb", function(u: number, v: number)
	local radius = math.sqrt(u * u + v * v)
	local function Band(at: number, half: number): number
		return 1 - Smooth(half, half + 0.012, math.abs(radius - at))
	end
	local tick = (1 - Smooth(0.03, 0.042, math.min(math.abs(u), math.abs(v)))) * Smooth(0.6, 0.62, radius)
	local shape = math.max(Band(0.93, 0.03), Band(0.8, 0.008), tick * (1 - Smooth(0.94, 0.96, radius)), 0.16)
	return 1, 1, 1, shape * (1 - Smooth(0.95, 0.965, radius))
end)

-- --- the range ---------------------------------------------------------------

local function Block(name: string, size: Vector3, at: CFrame, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.CFrame = at
	part.Color = colour
	part.Parent = workspace
	return part
end

local CONCRETE = Color3.fromRGB(104, 105, 104)
local PAINT = Color3.fromRGB(150, 44, 26)

Block("Floor", Vector3.new(44, 1, 34), CFrame.new(0, -0.5, 0), Color3.fromRGB(88, 85, 79))

local range = Instance.new("Folder")
range.Name = "Range"
range.Parent = workspace

local ball = Block("Ball", Vector3.new(4.4, 4.4, 4.4), CFrame.new(-10.5, 2.6, -4), PAINT)
ball.Shape = Enum.PartType.Ball
ball.Parent = range
Block("BallStand", Vector3.new(2.4, 0.8, 2.4), CFrame.new(-10.5, 0.4, -4), CONCRETE)

local column = Block("Column", Vector3.new(2.6, 5.4, 2.6), CFrame.new(-5.2, 2.7, -4), Color3.fromRGB(34, 82, 96))
column.Shape = Enum.PartType.Cylinder
column.Parent = range

-- Courses set back by turns, so a hit near a ledge falls over its edge.
for course = 0, 5 do
	local back = if course % 2 == 0 then 0 else 0.35
	Block("Course", Vector3.new(6, 0.9, 1.2), CFrame.new(0.4, 0.45 + course * 0.9, -4.4 - back), CONCRETE).Parent = range
end

local board = Block("Board", Vector3.new(3, 3, 0.2), CFrame.new(7, 3, -4), Color3.fromRGB(166, 152, 120))
board.Parent = range
Block("Gallows", Vector3.new(4.6, 0.25, 0.25), CFrame.new(7, 5.6, -4), Color3.fromRGB(58, 56, 54))
Block("GallowsPost", Vector3.new(0.25, 5.6, 0.25), CFrame.new(9.2, 2.8, -4), Color3.fromRGB(58, 56, 54))

-- Paving, each stone a little higher, lower and leaned.
local laying = Random.new(4)
for row = 0, 4 do
	for column_ = 0, 6 do
		local lean = CFrame.Angles((laying:NextNumber() - 0.5) * 0.09, 0, (laying:NextNumber() - 0.5) * 0.09)
		local shade = 70 + laying:NextInteger(0, 26)
		Block(
			"Paver",
			Vector3.new(1.16, 0.4, 1.16),
			CFrame.new(-11 + column_ * 1.2, -0.05 + laying:NextNumber() * 0.07, 3 + row * 1.2) * lean,
			Color3.fromRGB(shade, shade - 4, shade - 10)
		)
	end
end

local glass = Block("Glass", Vector3.new(26, 5.4, 0.2), CFrame.lookAt(Vector3.new(0, 2.9, -9), Vector3.new(0, 2.3, 0)), Color3.new(1, 1, 1))
glass.CastShadow = false
local reflection = Instance.new("SurfaceCamera")
reflection.Face = Enum.NormalId.Front
reflection.SurfaceSize = Vector3.new(1024, 212, 0)
reflection.Parent = glass

-- Two steps for the marker to climb.
Block("LowStep", Vector3.new(5, 0.5, 5), CFrame.new(8.5, 0.25, 4), CONCRETE)
Block("HighStep", Vector3.new(2.5, 1, 5), CFrame.new(9.75, 0.5, 4), Color3.fromRGB(112, 116, 120))

local person = CharacterService:CreateCharacter({ Name = "Bystander" })
if person ~= nil then
	local root = person:FindFirstChild("HumanoidRootPart") :: BasePart?
	if root ~= nil then
		root.CFrame = CFrame.lookAt(Vector3.new(5.4, 3, 5.2), Vector3.new(0, 3, 14))
	end
end

-- --- the decals --------------------------------------------------------------

-- A decal's `LookVector` points out of the surface, so facing up lies on a floor.
local UP = CFrame.Angles(math.pi / 2, 0, 0)

local function Decal(name: string, size: Vector3, picture: string, place: CFrame, on: Instance): ProjectedDecal
	local decal = Instance.new("ProjectedDecal")
	decal.Name = name
	decal.Size = size
	decal.ColorMap = picture
	decal.CFrame = place
	decal.Parent = on
	return decal
end

local anchor = Block("DecalAnchor", Vector3.one, CFrame.new(0, 0, 0), CONCRETE)
anchor.Visible = false
anchor.CanCollide = false

-- Kept only to stamp from.
local hole = Decal("Hole", Vector3.new(0.42, 0.42, 0.5), holeColour, CFrame.identity, anchor)
hole.Enabled = false
hole.NormalMap = holeNormal
hole.SurfaceWeight = 1
hole.Roughness = 0.34
hole.Metalness = 0.9
hole.MaxStamps = 240
hole.RandomSpin = true
hole.SizeVariation = 0.25
hole.FadeOutTime = 0.6

local soot = Decal("Soot", Vector3.new(4.2, 4.2, 1.6), sootColour, CFrame.identity, anchor)
soot.Enabled = false
soot.SurfaceWeight = 0.9
soot.Roughness = 0.95
soot.RandomSpin = true
soot.Lifetime = 7
soot.FadeOutTime = 3
soot.SortOrder = -1

local embers = Decal("Embers", Vector3.new(4.2, 4.2, 1.6), sootColour, CFrame.identity, anchor)
embers.Enabled = false
embers.ColorWeight = 0
embers.EmissiveMap = emberGlow
embers.EmissiveStrength = 9
embers.RandomSpin = true
embers.Lifetime = 0.4
embers.FadeOutTime = 3.2

local print_ = Decal("Print", Vector3.new(0.72, 0.95, 0.5), bootColour, CFrame.identity, anchor)
print_.Enabled = false
print_.NormalMap = bootNormal
print_.Lifetime = 5
print_.FadeOutTime = 2.5
print_.MaxStamps = 64

local puddle = Decal("Puddle", Vector3.new(6.4, 4.6, 0.9), water, CFrame.new(-7.4, 0.2, 5.4) * UP, anchor)
puddle.ColorWeight = 0.7
puddle.SurfaceWeight = 1
puddle.Roughness = 0.05
puddle.Flatness = 1

local target = Decal("Target", Vector3.new(5, 5, 4), marker, CFrame.new(4.6, 0, 4) * UP, anchor)
target.Color = Color3.fromRGB(28, 150, 190)
target.EmissiveMap = marker
target.EmissiveTint = Color3.fromRGB(40, 190, 255)
target.EmissiveStrength = 1.6
target.DepthFade = 0

-- Two pictures that repeat at their true size on every side of what they lie on.
local function Cover(kind: string, size: Vector3, tile: number, place: CFrame): ProjectedDecal
	local path = "demoassets/shared/image/ground/" .. kind
	local cover = Decal(kind, size, path .. ".colour.atex", place, anchor)
	cover.NormalMap = path .. ".normal.atex"
	cover.RoughnessMap = path .. ".surface.atex"
	cover.SurfaceWeight, cover.Roughness = 1, 1
	cover.TileSize, cover.HeightMix = tile, 1
	cover.EdgeFade, cover.DepthFade = 0.6, 0.6
	cover.Shape = Enum.DecalShape.Ellipse
	return cover
end
local earth = Cover("soil", Vector3.new(11, 6, 3), 2.3, CFrame.new(-8, 0, -3.6) * UP)
-- Earth sticks to the side of a thing. Leaves slide off it.
earth.AngleFadeStart, earth.AngleFadeEnd = 95, 150
earth.SortOrder = -3
-- Below the clods a stain, which mostly fades, so that they do not end on clean paint.
local dirt = Cover("soil", Vector3.new(11.6, 6.6, 4), 2.3, CFrame.new(-8, 0, -3.6) * UP)
dirt.AngleFadeStart, dirt.AngleFadeEnd = 95, 150
dirt.HeightMix, dirt.NormalWeight, dirt.Transparency = 0.15, 0, 0.25
dirt.EdgeFade, dirt.DepthFade = 1, 1
dirt.SortOrder = -4
local leaves = Cover("litter", Vector3.new(10, 6, 2), 1.5, CFrame.new(-7, 0, -2.6) * UP)
leaves.Color = Color3.fromRGB(190, 180, 185)
leaves.Transparency = 0.15
leaves.SortOrder = -2

-- --- motion ------------------------------------------------------------------

local elapsed = 0
RunService.Heartbeat:Connect(function(delta: number)
	elapsed += delta
	local swing = CFrame.new(7, 5.6, -4) * CFrame.Angles(0, 0, math.sin(elapsed * 1.7) * 0.42)
	board.CFrame = swing * CFrame.new(0, -2.6, 0)
	target.CFrame = CFrame.new(6.4 + math.sin(elapsed * 0.7) * 2.4, 0, 4) * CFrame.Angles(0, elapsed * 0.5, 0) * UP
end)

-- --- camera ------------------------------------------------------------------

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "StarterPlayerScripts is missing")
local demoCamera = starterPlayerScripts:FindFirstChild("DemoCamera")
assert(demoCamera ~= nil, "DemoCamera is missing")
demoCamera:SetAttribute("Name", "RangeCamera")
demoCamera:SetAttribute("FieldOfView", 50)
demoCamera:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, 9.5, 17), Vector3.new(-0.6, 1.2, -0.5)))
