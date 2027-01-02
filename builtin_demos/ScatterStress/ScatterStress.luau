--!strict
-- Many parts that wear stacks of biomes, to see what a thing costs when there are thousands of it.
--
-- A field of balls in every ready stack stands on ground that is a meadow. Each attribute turns one
-- thing up, so that what grows with it can be told apart:
--
--   * `Balls`   how many balls there are (4096)
--   * `Stacks`  how many different stacks they wear (14). Past the ready ones each is a ready one with
--               another seed, so it has pieces and pictures of its own
--   * `Sizes`   how many different sizes they have (3). Balls of one stack and size share their pieces
--   * `Tiles`   how many tiles of ground are on a side, each 16 m wide (0 leaves the ground bare)
--   * `Joined`  true lays one meadow over all tiles, so each has pieces of its own. Otherwise they
--               repeat one tile
--   * `Bare`    true leaves every shader off: what the parts cost without this
--   * `View`    `Over` sees all of it, `In` stands among the balls, and `Behind` too with a wall in front
--               of the eye that hides all of them
--
-- Run it, and with other numbers:
--
--     client --script builtin_demos/ScatterStress/ScatterStress.luau
--     client --script builtin_demos/ScatterStress/ScatterStress.luau \
--         --flag "demo.attributes=Balls=16384,View=In"

local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local ScatterService = game:GetService("ScatterService")
if RunService:IsReplica() then
	return
end

local function Number(name: string, usual: number, most: number): number
	local value = tonumber(script:GetAttribute(name))
	return if value then math.clamp(math.floor(value), 0, most) else usual
end
local function Switch(name: string): boolean
	return tostring(script:GetAttribute(name)) == "true"
end

local BALLS = Number("Balls", 4096, 65536)
local STACKS = math.max(Number("Stacks", 14, 1024), 1)
local SIZES = math.max(Number("Sizes", 3, 4096), 1)
local TILES = Number("Tiles", 16, 64)
local JOINED, BARE = Switch("Joined"), Switch("Bare")
local APART, TILE = 2.6, 16

local side = math.max(math.ceil(math.sqrt(BALLS)), 1)
local wide = math.max(side * APART, TILES * TILE)

local Lighting = game:GetService("Lighting")
Lighting.ClockTime = 9.5
Lighting.Brightness = 2.6
Lighting.Ambient = Color3.fromRGB(60, 66, 70)
Lighting.OutdoorAmbient = Color3.fromRGB(80, 86, 90)

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "ScatterStressCamera")
eye:SetAttribute("FieldOfView", 50)
eye:SetAttribute("FarPlaneZ", 4000)
local view = script:GetAttribute("View")
if view == "In" or view == "Behind" then
	-- Between two rows of balls.
	local lane = if side % 2 == 0 then 0 else APART / 2
	local stand = side * APART * 0.25
	eye:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(lane, 2.6, stand), Vector3.new(lane, 1.2, 0)))
	if view == "Behind" then
		local wall = Instance.new("Part")
		wall.Name = "Wall"
		wall.Anchored = true
		wall.Size = Vector3.new(12, 8, 0.2)
		wall.Position = Vector3.new(lane, 2.6, stand - 1)
		wall.Color = Color3.fromRGB(120, 112, 104)
		wall.Parent = workspace
	end
else
	eye:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, wide * 0.42, wide * 0.72), Vector3.new(0, 0, wide * 0.05)))
end

local store = Instance.new("Folder")
store.Name = "ScatterStress"
store.Parent = ReplicatedStorage

-- A material that `stack` grows on, or a plain one.
local function Grown(name: string, size: number, height: number, stack: ScatterStack | string, joined: boolean): Material
	local material = Instance.new("Material")
	material.Name = name
	if not BARE then
		material.Shader = "engine.Scatter"
	end
	material.Parent = store
	if not BARE then
		material:SetMaterialParameter("size", size)
		material:SetMaterialParameter("height", height)
		material:SetMaterialParameter("world", if joined then 1 else 0)
		material:SetMaterialTexture("scatter", ScatterService:Write(stack))
	end
	return material
end

local presets = ScatterService:GetPresets()
local worn: { Material } = {}
for index = 1, STACKS do
	local preset = presets[(index - 1) % #presets + 1]
	local stack = ScatterService:Read(preset.Name)
	stack.Seed += math.floor((index - 1) / #presets)
	table.insert(worn, Grown(`{preset.Name} {index}`, preset.Size, preset.Height, stack, false))
end

local spawn = Instance.new("SpawnLocation")
spawn.Anchored = true
spawn.Size = Vector3.new(4, 0.2, 4)
spawn.Position = Vector3.new(0, 0.1, wide / 2 + 8)
spawn.Parent = workspace

local GREEN = Color3.fromRGB(52, 74, 34)
if TILES > 0 then
	local meadow = Grown("Ground", 2, 0.12, "Meadow", JOINED)
	for x = 1, TILES do
		for z = 1, TILES do
			local tile = Instance.new("Part")
			tile.Name = "Tile"
			tile.Anchored = true
			tile.Size = Vector3.new(TILE, 1, TILE)
			tile.Position = Vector3.new((x - (TILES + 1) / 2) * TILE, -0.5, (z - (TILES + 1) / 2) * TILE)
			tile.Color = GREEN
			tile.MaterialInstance = meadow
			tile.Parent = workspace
		end
	end
end

local random = Random.new(7)
for index = 0, BALLS - 1 do
	local ball = Instance.new("Part")
	ball.Name = "Ball"
	ball.Shape = Enum.PartType.Ball
	ball.Anchored = true
	-- Every size of every stack, by turns and not in step.
	local size = 1 + 0.8 * (math.floor(index / STACKS) % SIZES) / math.max(SIZES - 1, 1)
	ball.Size = Vector3.one * size
	local x, z = index % side - (side - 1) / 2, math.floor(index / side) - (side - 1) / 2
	ball.CFrame = CFrame.new(x * APART + random:NextNumber(-0.3, 0.3), size / 2, z * APART + random:NextNumber(-0.3, 0.3))
		* CFrame.Angles(0, random:NextNumber(0, math.pi * 2), 0)
	ball.Color = Color3.fromRGB(92, 84, 72)
	ball.MaterialInstance = worn[index % STACKS + 1]
	ball.Parent = workspace
end
workspace:SetAttribute("Ready", true)
print(`{BALLS} balls in {STACKS} stacks and {SIZES} sizes on {TILES * TILES} tiles`)
