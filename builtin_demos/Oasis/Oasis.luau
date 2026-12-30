--!strict
-- A small island in the open ocean with a different shore on every side, and an oasis in
-- its middle. One sea from the south-south-west meets all of them:
--
--   south       a flat beach: lines of breakers, and a thin sheet that runs up and back
--   south-east  a steep beach of pebbles, with a short hard run-up
--   north-east  a lagoon behind a reef, clear and almost still
--   north-west  a cliff with a stack before it
--   south-west  low rocks and boulders that the waves wash over
--   middle      a pool of fresh water with reeds and palms
--
-- Two wormholes lead to the far sides of it: a stone arch by the pool opens on top of the
-- cliff, and a round mouth on the beach over the breakers.
--
-- The sea is one `WaterBody` with `ShoreWaves` on. It finds the ground by itself, so
-- nothing here says where a wave breaks. `docs/engine/WATER.md` tells how.
--
-- Keys 1 to 9 step through fixed views, F flies the same way round the island every time
-- and 0 goes on foot. Select `Sea` for its wind: `WaveDirection` says which way it
-- blows, and with more `WindSpeed` or more `Fetch`, the open water it has crossed, the
-- waves are higher.
--
-- Attributes to start it with: `View` is the name of a view with `_` for a space, or "Flight", and
-- `Wormholes` set to false leaves the island whole.
--
-- Run it: `client --script Oasis.luau --stats`
-- The ground wears the materials of `builtin_demos/shared/assets/image/ground`, which the build bakes, so nothing
-- has to be downloaded first.

local Lighting = game:GetService("Lighting")
local StarterPlayer = game:GetService("StarterPlayer")
local vegetation = game:GetService("VegetationService")

-- What is shown first: the name of a view, or "Flight". The views are in
-- `Oasis.client.luau`.
local VIEW = "Beach"

Lighting.ClockTime = 15.4
Lighting.GeographicLatitude = 21
Lighting.Brightness = 2
Lighting.Ambient = Color3.fromRGB(60, 66, 72)
Lighting.OutdoorAmbient = Color3.fromRGB(124, 138, 156)

local sky = Instance.new("SkyboxCompute")
sky.Name = "Ocean Sky"
sky.Shader = Enum.SkyboxComputeShader.Gradient
sky.SunSize = 0.0012
sky.Parent = Lighting

local air = Instance.new("AtmosphereProcedural")
air.Name = "Sea Air"
air.Density = 0.25
air.Haze = 0.7
air.Parent = Lighting

-- Salt air, in the colour the sky has at the horizon, so that the sea ends in the sky and
-- not in a line.
local haze = Instance.new("FogEffect")
haze.Name = "Sea Haze"
haze.Color = Color3.fromRGB(201, 209, 216)
haze.Start = 0
haze.HazeDistance = 1500
haze.Enabled = true
haze.Parent = Lighting

-- A fair day. The sky with its clouds is made once and kept, for as long as they stand
-- still.
local clouds = Instance.new("CloudCompute")
clouds.Name = "Fair Weather"
clouds.Shader = Enum.CloudComputeShader.Cumulus
clouds.Color = Color3.fromRGB(250, 251, 255)
clouds.Cover = 0.42
clouds.Density = 0.9
clouds.CellSize = 2
clouds.Detail = 1
clouds.Thickness = 0.05
clouds.Steps = 4
clouds.WindSpeed = 0
clouds.Seed = 4
clouds.Parent = Lighting

-- --- the shape of the land ---------------------------------------------------

local function Smooth(low: number, high: number, value: number): number
	local t = math.clamp((value - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

local function Mix(a: number, b: number, share: number): number
	return a + (b - a) * share
end

-- Rock lies in beds: flat steps with steep fronts between them.
local function Stepped(height: number, step: number, share: number): number
	local bed = math.floor(height / step)
	local front = Smooth(0.45, 1, height / step - bed)
	return Mix(height, (bed + front) * step, share)
end

-- Metres over the sea of the land in the middle, where all coasts meet.
local INLAND = 3.4

-- The height over the sea `s` metres inland of the water's edge, for each kind of coast.
local KINDS: { [string]: (number, number, number) -> number } = {
	-- One in nineteen under water, one in eleven above, then a low dune. A bar of sand lies
	-- off it, as the surf leaves one, with a trough behind: waves break along the bar in one
	-- line. It is steep, for on a gentle rise they would have spent themselves before its top.
	sand = function(s, x, z)
		if s < 0 then
			-- It ends slowly on both sides, or all the surf would stand at its ends.
			local out = s + math.noise(x * 0.025, z * 0.025, 4.9) * 9
			local bar = 1.2 * Smooth(54, 32, math.abs(x)) * math.exp(-((out + 33) / 3.8) ^ 2) * (0.97 + math.noise(x * 0.045, z * 0.045, 2.6) * 0.28)
			local trough = 0.5 * math.exp(-((out + 20) / 5) ^ 2)
			return (if s < -50 then -2.63 + (s + 50) / 9 else s / 19) + bar - trough * Smooth(0, 8, -s)
		end
		local dune = 1.1 * math.exp(-((s - 27) / 7) ^ 2) * (0.7 + math.noise(x * 0.07, z * 0.07, 8.2))
		return math.min(s / 11, 1.9) + Smooth(22, 40, s) * (INLAND - 1.9) + dune
	end,
	-- Its ridge goes on rising past the highest waves. A level top would let them run on to the
	-- first hummocks, and their squares would show in the wet line as a row of teeth.
	pebble = function(s, _x, _z)
		if s < -10 then
			return -2 + (s + 10) / 9
		elseif s < 0 then
			return s / 5
		end
		return math.min(s / 4.5, 2.1 + s / 23, INLAND)
	end,
	-- A shelf a hand or two over the water, broken by gullies, that drops into it.
	rock = function(s, x, z)
		local bump = math.noise(x * 0.16, z * 0.16, 4.4) * 1.3 + math.noise(x * 0.5, z * 0.5, 9.1) * 0.45
		local shelf = Mix(0.4 + bump, INLAND, Smooth(8, 24, s))
		local bed = -3.4 + bump * 0.8 + math.min(s + 12, 0) / 10
		return Stepped(Mix(shelf, bed, Smooth(0, 4, -s)), 0.7, 0.75 * Smooth(26, 14, s))
	end,
	cliff = function(s, x, z)
		local jut = math.noise(x * 0.09, z * 0.09, 2.2) * 5 + math.abs(math.noise(x * 0.23, z * 0.23, 6.1)) * 3.4 - 1
		local top = Mix(11.5 + jut * 0.5, INLAND, Smooth(9, 48, s))
		local foot = -3.6 + math.min(s + 6, 0) / 12 + jut * 0.3
		return Stepped(Mix(foot, top, Smooth(-2, 4.5, s + jut)), 2.6, 0.9 * Smooth(14, 7, s))
	end,
	-- A sand bed a metre and a half down, a reef that shows between two waves, and the drop
	-- behind it.
	lagoon = function(s, x, z)
		if s > 0 then
			return math.min(s / 9, 1.8) + Smooth(20, 36, s) * (INLAND - 1.8)
		end
		local reef = -0.12 + math.noise(x * 0.3, z * 0.3, 7.7) * 0.4 + math.noise(x * 0.8, z * 0.8, 1.7) * 0.2
		local bed = math.max(s / 8, -1.5 + math.noise(x * 0.1, z * 0.1, 3.3) * 0.3)
		bed = Mix(bed, reef, Smooth(-30, -37, s))
		return if s < -44 then Mix(bed, -5 + (s + 60) / 9, Smooth(-46, -58, s)) else bed
	end,
}

-- The coast round the island: degrees from north, clockwise, what it is there, and how far
-- the water's edge is from the middle.
local COAST: { { Bearing: number, Kind: string, Radius: number } } = {
	{ Bearing = 20, Kind = "lagoon", Radius = 74 },
	{ Bearing = 70, Kind = "lagoon", Radius = 76 },
	{ Bearing = 108, Kind = "pebble", Radius = 90 },
	{ Bearing = 135, Kind = "pebble", Radius = 88 },
	{ Bearing = 170, Kind = "sand", Radius = 76 },
	{ Bearing = 200, Kind = "sand", Radius = 74 },
	{ Bearing = 230, Kind = "rock", Radius = 94 },
	{ Bearing = 254, Kind = "rock", Radius = 92 },
	{ Bearing = 285, Kind = "cliff", Radius = 82 },
	{ Bearing = 325, Kind = "cliff", Radius = 78 },
}
local POOL = Vector3.new(4, 2.3, -6)
local POOL_RADIUS = 13
local STACK = Vector3.new(-99, 8.5, -44)

-- What is at a place: the height of its ground over the sea, the metres it lies inland, and
-- the share of the kind of coast that comes after `COAST[n]`, going round.
local function CoastAt(x: number, z: number): (number, string, string, number)
	local bearing = math.deg(math.atan2(x, -z)) % 360
	local after = 1
	while after <= #COAST and COAST[after].Bearing < bearing do
		after += 1
	end
	local a, b = COAST[if after == 1 then #COAST else after - 1], COAST[if after > #COAST then 1 else after]
	local share = ((bearing - a.Bearing) % 360) / ((b.Bearing - a.Bearing) % 360)
	local radius = Mix(a.Radius, b.Radius, Smooth(0, 1, share)) + math.noise(x * 0.03, z * 0.03, 5.5) * 7
	return radius - math.sqrt(x * x + z * z), a.Kind, b.Kind, Smooth(0.3, 0.7, share)
end

local function GroundAt(x: number, z: number): number
	local s, one, other, share = CoastAt(x, z)
	local height = KINDS[one](s, x, z)
	if other ~= one then
		height = Mix(height, KINDS[other](s, x, z), share)
	end
	height += math.noise(x * 0.05, z * 0.05, 1.2) * 0.9 * Smooth(18, 40, s)
	-- Hummocks where the sand ends, large and small: the grass follows them, not a contour.
	height += (math.noise(x * 0.09, z * 0.09, 3.1) * 0.8 + math.noise(x * 0.31, z * 0.31, 7.9) * 0.5) * Smooth(16, 24, s) * Smooth(58, 44, s)
	-- A stack that the sea left standing before the cliff.
	local off = math.sqrt((x - STACK.X) ^ 2 + ((z - STACK.Z) * 1.35) ^ 2) + math.noise(x * 0.35, z * 0.35, 3.9) * 2.4
	height = math.max(height, Stepped(Mix(STACK.Y, -8, Smooth(1.5, 7, off)), 1.4, 0.8))
	-- Past the shallows the bed drops out of sight before the ground ends, nearer in one place
	-- than in the next: from above, the light water would end in a circle.
	local away = math.sqrt(x * x + z * z) + math.noise(x * 0.021, z * 0.021, 4.4) * 20 + math.noise(x * 0.06, z * 0.06, 8.2) * 7
	height = math.max(height, -12) - 24 * Smooth(114, 162, away)
	local pool = math.sqrt((x - POOL.X) ^ 2 + (z - POOL.Z) ^ 2) / POOL_RADIUS
	pool += math.noise(x * 0.12, z * 0.12, 6.6) * 0.25
	local bowl = math.min(POOL.Y - 2.4 * (1 - pool ^ 2), height)
	return Mix(bowl, height, Smooth(1.05, 1.7, pool))
end

-- What covers a place, or "Sand" where nothing does: pebbles and bare rock by the side of the
-- island it is on, and in the middle grass, some of it dry. Paint ends in
-- steps as wide as a voxel. So grass starts only where the grass that grows by its own rule is
-- dense already, and stones thin out over some metres, a voxel here and there.
local function CoverAt(x: number, z: number, slope: number): string
	local s, one, other, share = CoastAt(x, z)
	-- Off the lines of each other, or the edge would show the squares of the noise.
	local wide, strewn = math.noise(x * 0.083 + z * 0.041, z * 0.083 - x * 0.041, 5.1), math.noise(x * 1.37, z * 1.37, 8.8)
	local kind = if share + math.noise(x * 0.2, z * 0.2, 0.4) * 0.3 + strewn * 0.25 < 0.5 then one else other
	local stony = s + wide * 3 + math.noise(x * 0.43, z * 0.43, 6.4) * 1.6 + strewn * 4
	s += math.noise(x * 0.3, z * 0.3, 5.1) * 3
	if kind == "pebble" and stony < 13 then
		return "Shingle"
	elseif (kind == "rock" and stony < 15) or (kind == "cliff" and stony < 1) or (kind == "lagoon" and stony < -31 and stony > -56) then
		return "Rock"
	end
	local edge = (if kind == "cliff" then 3 elseif kind == "rock" then 17 else 23)
		+ math.noise(x * 0.07, z * 0.07, 7.3) * 9
		+ math.noise(x * 0.45, z * 0.45, 2.9) * 4
	if s < edge + 7 or slope > 0.65 then
		return "Sand"
	end
	local patch = math.noise(x * 0.05, z * 0.05, 3.7) + math.noise(x * 0.17, z * 0.17, 1.1) * 0.45 + math.noise(x * 0.45, z * 0.45, 6.2) * 0.2
	return if patch > 0.2 then "Dry" else "Grass"
end

-- The land goes in as one grid of heights, a step to each voxel. The same heights once
-- more, only where one cover lies, change no shape and paint it.
local VOXEL, SIDE = 0.5, 320
local CORNER = Vector3.new(-SIDE / 2, -40, -SIDE / 2)
-- The layer of each cover, and the depth under which nobody sees it.
local COVERS: { [string]: { Layer: number, From: number } } = {
	Shingle = { Layer = 4, From = -9 },
	Rock = { Layer = 5, From = -9 },
	Grass = { Layer = 2, From = 1 },
	Dry = { Layer = 6, From = 1 },
}
local columns = SIDE / VOXEL + 1
local heights = buffer.create(columns * columns * 4)
-- The heights under each cover, and the rows and columns of the grid it reaches over.
type Cover = { Heights: buffer, West: number, North: number, East: number, South: number }
local covered: { [string]: Cover } = {}
for name in COVERS do
	covered[name] =
		{ Heights = buffer.create(columns * columns * 4), West = columns, North = columns, East = 0, South = 0 }
	-- Where it does not lie it is six metres under its own floor: these bytes are -6.02. A
	-- floor at 0 would paint the ground wherever that is just as high.
	buffer.fill(covered[name].Heights, 0, 0xC0)
end
for row = 0, columns - 1 do
	for column = 0, columns - 1 do
		local x, z = CORNER.X + column * VOXEL, CORNER.Z + row * VOXEL
		local height, at = GroundAt(x, z), (row * columns + column) * 4
		-- Against the places before it, which are in the grid already.
		local west = if column > 0 then buffer.readf32(heights, at - 4) + CORNER.Y else height
		local north = if row > 0 then buffer.readf32(heights, at - columns * 4) + CORNER.Y else height
		local slope = math.max(math.abs(height - west), math.abs(height - north)) / VOXEL
		buffer.writef32(heights, at, height - CORNER.Y)
		local name = if x * x + z * z < 135 ^ 2 then CoverAt(x, z, slope) else "Sand"
		local cover = covered[name]
		if cover and height > COVERS[name].From then
			buffer.writef32(cover.Heights, at, height - COVERS[name].From)
			cover.West, cover.East = math.min(cover.West, column), math.max(cover.East, column)
			cover.North, cover.South = math.min(cover.North, row), math.max(cover.South, row)
		end
	end
end
local ground = workspace.Terrain
ground.VoxelSize = VOXEL
ground.Smooth = true
ground.Enabled = false
assert(ground:FillHeights(CORNER, VOXEL, columns, heights), "the ground was refused")
for name, cover in covered do
	-- Only the part of the grid the cover is in, with the bare places round it.
	local west, north = math.max(cover.West - 1, 0), math.max(cover.North - 1, 0)
	local across, along = math.min(cover.East + 2, columns) - west, math.min(cover.South + 2, columns) - north
	local part = buffer.create(across * along * 4)
	for row = 0, along - 1 do
		buffer.copy(part, row * across * 4, cover.Heights, ((north + row) * columns + west) * 4, across * 4)
	end
	local corner = Vector3.new(CORNER.X + west * VOXEL, COVERS[name].From, CORNER.Z + north * VOXEL)
	assert(ground:FillHeights(corner, VOXEL, across, part, COVERS[name].Layer), "a cover was refused")
end

local function Layer(index: number, name: string, material: string, tile: number, color: Color3, rules: { [string]: any })
	local layer = Instance.new("TerrainLayer")
	layer.Name = name
	layer.Index = index
	layer.MaterialId = `demoassets/shared/image/ground/{material}.amat`
	layer.TileSize = tile
	layer.Color = color
	for property, value in rules do
		(layer :: any)[property] = value
	end
	layer.Parent = ground
end

-- Later layers lie over earlier ones. No height bears those with 900: they are only painted.
-- Fine sand at one's feet. Further off, where the sea comes, the ripples it leaves. They
-- lie under every other cover and on no steep ground, so that no sand hangs on a cliff.
Layer(0, "Sand", "sand", 2.6, Color3.new(1.15, 1.15, 1.2), {})
Layer(1, "Rippled sand", "ripples", 8, Color3.new(1.25, 1.25, 1.3), {
	From = 9,
	MaximumHeight = 1.7,
	HeightBlend = 0.6,
	MaximumSlope = 24,
	SlopeBlend = 8,
})
-- Thin on the dune and dense behind it. Real grass thins out and stops at `GRASS_REACH`; as it does
-- the hills put on slices of grass, which are the ground drawn a few times more and no plant.
local GRASS_REACH = 120
-- What makes the paint of the ground as dark and green as the blades that stand on it.
local GRASS_BLADES = Color3.new(0.56, 0.78, 0.52)
Layer(COVERS.Grass.Layer, "Grass", "meadow", 2.4, Color3.new(1.18, 1.30, 1.20), {
	MinimumHeight = 3.15,
	HeightBlend = 1.6,
	MaximumSlope = 26,
	SlopeBlend = 10,
	TurfHeight = 0.9,
	TurfFrom = GRASS_REACH * 0.75,
	TurfSize = 0.45,
	TurfColor = GRASS_BLADES,
})
-- Not on the bed, which is as steep where it drops away: a dark ring would show through the water.
Layer(3, "Cliff", "cliff", 12, Color3.new(1.25, 1.25, 1.25), { MinimumSlope = 36, SlopeBlend = 8, MinimumHeight = -2.5, HeightBlend = 2 })
Layer(COVERS.Shingle.Layer, "Shingle", "pebbles", 2.2, Color3.new(0.8, 0.8, 0.8), { MinimumHeight = 900 })
Layer(COVERS.Rock.Layer, "Shelf", "ledge", 5, Color3.new(0.9, 0.9, 0.9), { MinimumHeight = 900 })
Layer(COVERS.Dry.Layer, "Dry grass", "meadow", 3.1, Color3.new(1.45, 1.25, 1.40), {
	MinimumHeight = 900,
	TurfHeight = 0.9,
	TurfFrom = GRASS_REACH * 0.75,
	TurfSize = 0.45,
	TurfColor = GRASS_BLADES,
})

local random = Random.new(3)

-- --- the water -----------------------------------------------------------------

local sea = Instance.new("WaterBody")
sea.Name = "Sea"
sea.Shape = Enum.WaterShape.Ocean
-- The box the shore is looked for in, and the depth of the sea.
sea.Size = Vector3.new(SIDE, 40, SIDE)
sea.ShoreWaves = true
sea.Density = 1025
-- The wind raises the waves and the ripples on them. Over 45 kilometres of open water it
-- makes them a metre high; no wave is longer than `WaveLength`.
sea.WaveModel = Enum.WaterWaveModel.WindSea
sea.WindSpeed = 9
sea.Fetch = 45
sea.WaveLength = 42
sea.WaveCount = 16
-- Toward the north-north-east.
sea.WaveDirection = -62
-- Under full white, or the sun burns out the dents and folds in it.
sea.FoamColor = Color3.fromRGB(206, 215, 219)
sea.Parent = workspace

local pool = Instance.new("WaterBody")
pool.Name = "Pool"
pool.Shape = Enum.WaterShape.Ellipse
pool.Position = POOL
pool.Size = Vector3.new(POOL_RADIUS * 2.6, 2.8, POOL_RADIUS * 2.6)
pool.WaveModel = Enum.WaterWaveModel.Calm
pool.Color = Color3.fromRGB(22, 52, 40)
pool.Turbidity = 0.4
pool.Ripples = 0.35
pool.ShoreFoamDepth = 0
pool.Parent = workspace

-- --- where one starts ----------------------------------------------------------

local start = Instance.new("SpawnLocation")
start.Name = "By the pool"
start.Size = Vector3.new(4, 0.4, 4)
local spawnAt = Vector3.new(24, GroundAt(24, 20), 20)
start.CFrame = CFrame.lookAt(spawnAt, Vector3.new(POOL.X, spawnAt.Y, POOL.Z))
start.Transparency = 1
start.CanCollide = false
start.CastShadow = false
start.Anchored = true
start.Parent = workspace

local starterPlayerScripts = StarterPlayer:FindFirstChild("StarterPlayerScripts")
local shot = starterPlayerScripts and starterPlayerScripts:FindFirstChild("DemoCamera")
if shot then
	(script :: any).DemoViews.Parent = shot
	shot:SetAttribute("Name", "Oasis Camera")
	local view = script:GetAttribute("View")
	shot:SetAttribute("View", if type(view) == "string" then view else VIEW)
	shot:SetAttribute("Labels", script:GetAttribute("Labels"))
	shot:SetAttribute("FieldOfView", 65)
	shot:SetAttribute("FarPlaneZ", 20000)
end

-- --- the wormholes -------------------------------------------------------------

local mouths = script:FindFirstChild("OasisMouths")
if mouths ~= nil and script:GetAttribute("Wormholes") ~= false then
	require(mouths :: any)(script, GroundAt)
end

-- --- what grows ----------------------------------------------------------------

vegetation:SetRecipe("Palm", { Leaves = { LeafColor = "#33561f", LeafAccent = "#5a7030", AutumnColor = "#7a7440" } })
vegetation:SetRecipe("Bulrush", { Size = { Height = 1.7 }, Leaves = { LeafColor = "#4b6630", LeafAccent = "#77863f" } })
-- The leathery bush that holds the sand of warm shores.
vegetation:SetRecipe("Hazel", {
	Size = { Height = 1.7 },
	Leaves = { LeafColor = "#3a5a2a", LeafAccent = "#6a7a3a", AutumnColor = "#7a6a3a" },
})
-- Driftwood: a log bleached by salt and sun.
vegetation:SetRecipe("Fallen Log", {
	Stem = { BarkColor = "#f2e8d6", BarkAccent = "#cfc4b0" },
	Leaves = { LeafColor = "#8f877a", LeafAccent = "#8f877a" },
})
vegetation:SetRecipe("Short Grass", {
	Leaves = { LeafColor = "#4a6128", LeafAccent = "#66753a", AutumnColor = "#7d7a48" },
	Placement = { PatchSize = 9, PatchStrength = 0.4 },
	-- By itself it leaves out ground as wet as that round the pool, in a bare belt.
	Niche = { Moisture = { 0.2, 0.35, 1, 1 }, WaterDistance = { 0, 0.35, 10000, 10000 } },
})

-- One field holds every plant that has a place of its own. Plants of one shape are drawn
-- together, however many they are; a plant from `CreatePlant` is drawn by itself.
local field = Instance.new("FoliageField")
field.Name = "Plants"
local SHAPES = { ["Short Grass"] = 4, Palm = 5, Bulrush = 3, Hazel = 3, Agave = 2, ["Fallen Log"] = 3, ["Feather Grass"] = 4 }
local LEVELS = { "MeshId", "Lod1MeshId", "Lod2MeshId", "Lod3MeshId" }
for species, shapes in SHAPES do
	for shape = 1, shapes do
		local kind: any = Instance.new("FoliageSpecies")
		kind.Name = `{species} {shape}`
		for level, property in LEVELS do
			local mesh = (vegetation :: any):CreatePlantMesh(species, { Seed = shape, Level = level - 1 })
			mesh.Parent = kind
			kind[property] = mesh.ContentId
		end
		-- A log has no crown that could take the light of the sky.
		kind.CrownShade = if species == "Fallen Log" then 0 else 0.5
		kind.Parent = field
	end
end
field.Parent = workspace

type Plant = { Place: Vector3, Turn: number, Scale: number }
local grown: { [string]: { Plant } } = {}
-- What decides on each plant's shape, turn and colour.
local dice = random
local function Grow(species: string, x: number, z: number, scale: number, sunk: number)
	local name = `{species} {dice:NextInteger(1, SHAPES[species])}`
	grown[name] = grown[name] or {}
	table.insert(grown[name], {
		Place = Vector3.new(x, GroundAt(x, z) - sunk, z),
		Turn = dice:NextNumber(0, math.pi * 2),
		Scale = scale,
	})
end

local function AwayFromPool(x: number, z: number): number
	return math.sqrt((x - POOL.X) ^ 2 + (z - POOL.Z) ^ 2)
end

-- Palms stand round the pool and in groves, with bushes between them, and leave the rest
-- open. A trunk is a post nobody sees, for whoever walks into it.
local GROVES: { { Place: Vector3, Reach: number, Palms: number, Bushes: number } } = {
	{ Place = POOL + Vector3.new(-17, 0, 4), Reach = 9, Palms = 7, Bushes = 9 },
	{ Place = POOL + Vector3.new(6, 0, -21), Reach = 10, Palms = 8, Bushes = 10 },
	{ Place = POOL + Vector3.new(19, 0, -3), Reach = 7, Palms = 4, Bushes = 5 },
	{ Place = POOL + Vector3.new(-5, 0, 24), Reach = 8, Palms = 4, Bushes = 6 },
	{ Place = Vector3.new(34, 0, 30), Reach = 11, Palms = 7, Bushes = 12 },
	{ Place = Vector3.new(-26, 0, 42), Reach = 10, Palms = 6, Bushes = 10 },
	{ Place = Vector3.new(46, 0, -22), Reach = 10, Palms = 7, Bushes = 9 },
	{ Place = Vector3.new(16, 0, -52), Reach = 8, Palms = 5, Bushes = 8 },
	{ Place = Vector3.new(-42, 0, 14), Reach = 12, Palms = 3, Bushes = 14 },
}
for _, grove in GROVES do
	local palms: { Vector3 } = {}
	for index = 1, (grove.Palms + grove.Bushes) * 4 do
		local isPalm = #palms < grove.Palms
		if not isPalm and index > grove.Palms * 4 + grove.Bushes then
			break
		end
		local turn, away = random:NextNumber(0, math.pi * 2), grove.Reach * math.sqrt(random:NextNumber())
		local place = grove.Place + Vector3.new(math.cos(turn) * away, 0, math.sin(turn) * away)
		if CoastAt(place.X, place.Z) < 19 or AwayFromPool(place.X, place.Z) < POOL_RADIUS * 1.18 then
			continue
		end
		if not isPalm then
			Grow("Hazel", place.X, place.Z, random:NextNumber(0.6, 1.25), 0.05)
			continue
		end
		local crowded = false
		for _, other in palms do
			crowded = crowded or ((other - place) * Vector3.new(1, 0, 1)).Magnitude < 2.6
		end
		if not crowded then
			table.insert(palms, place)
			Grow("Palm", place.X, place.Z, random:NextNumber(0.7, 1.15), 0.15)
			local trunk = Instance.new("Part")
			trunk.Name = "Trunk"
			trunk.Size = Vector3.new(0.4, 3, 0.4)
			trunk.CFrame = CFrame.new(place.X, GroundAt(place.X, place.Z) + 1.4, place.Z)
			trunk.Transparency = 1
			trunk.CastShadow = false
			trunk.Anchored = true
			trunk.Parent = workspace
		end
	end
end
-- Bushes and agaves where the sand ends.
for _ = 1, 150 do
	local bearing, away = math.rad(random:NextNumber(0, 360)), random:NextNumber(38, 66)
	local x, z = math.sin(bearing) * away, -math.cos(bearing) * away
	local s = CoastAt(x, z)
	if s > 17 and s < 36 and GroundAt(x, z) < 6 and math.noise(x * 0.09, z * 0.09, 7.3) > 0.02 then
		Grow(if random:NextNumber() < 0.35 then "Agave" else "Hazel", x, z, random:NextNumber(0.45, 1), 0.05)
	end
end
-- Low ones in loose clumps on the hills over the cliff, where the wind leaves nothing tall.
for _ = 1, 700 do
	local bearing, away = math.rad(random:NextNumber(255, 375)), random:NextNumber(24, 74)
	local x, z = math.sin(bearing) * away, -math.cos(bearing) * away
	local clump = math.noise(x * 0.11, z * 0.11, 4.6) + math.noise(x * 0.4, z * 0.4, 8.4) * 0.4
	if CoastAt(x, z) > 7 and GroundAt(x, z) > 4.5 and clump > 0.16 then
		Grow("Hazel", x, z, random:NextNumber(0.3, 0.7), 0.08)
	end
end
-- Reeds stand in the shallows in a few thick stands, with open bank between them.
for _ = 1, 420 do
	local turn = random:NextNumber(0, math.pi * 2)
	local reach = POOL_RADIUS * random:NextNumber(0.84, 1.12)
	local x, z = POOL.X + math.cos(turn) * reach, POOL.Z + math.sin(turn) * reach
	local depth = POOL.Y - GroundAt(x, z)
	if math.noise(math.cos(turn) * 1.7, math.sin(turn) * 1.7, 2.7) > 0.02 and depth > -0.15 and depth < 0.6 then
		Grow("Bulrush", x, z, random:NextNumber(0.7, 1.15), 0)
	end
end

-- Driftwood lies along the line that only the highest waves reach.
for _ = 1, 26 do
	local bearing = math.rad(if random:NextNumber() < 0.6 then random:NextNumber(148, 214) else random:NextNumber(15, 80))
	local x, z = math.sin(bearing), -math.cos(bearing)
	local away = 75
	for _ = 1, 3 do
		away += CoastAt(x * away, z * away) - random:NextNumber(12, 15)
	end
	Grow("Fallen Log", x * away, z * away, random:NextNumber(0.22, 0.6), 0.1)
end

-- Puts everything grown so far into the field.
local function PlantAll()
	for name, plants in grown do
		-- 32 bytes a plant; `docs/engine/FOLIAGE.md` says which is what.
		local rows = buffer.create(32 * #plants)
		for index, plant in plants do
			local at = (index - 1) * 32
			buffer.writef32(rows, at, plant.Place.X)
			buffer.writef32(rows, at + 4, plant.Place.Y)
			buffer.writef32(rows, at + 8, plant.Place.Z)
			buffer.writef32(rows, at + 12, plant.Scale)
			buffer.writei16(rows, at + 18, math.round(math.sin(plant.Turn / 2) * 32767))
			buffer.writei16(rows, at + 22, math.round(math.cos(plant.Turn / 2) * 32767))
			local green = dice:NextInteger(205, 255)
			buffer.writeu32(rows, at + 24, bit32.bor(dice:NextInteger(205, 255), green * 256, 225 * 65536, 0xFF000000))
			buffer.writeu16(rows, at + 28, if string.find(name, "Log") then 0 else 65535)
			buffer.writeu16(rows, at + 30, dice:NextInteger(0, 65535))
		end
		field:AddPlants(name, rows)
	end
	table.clear(grown)
end
PlantAll()

-- Tufts and low plants stand in the sand before the grass, fewer the nearer the sea. They
-- have dice of their own: more or fewer of them move nothing else.
dice = Random.new(11)
for _ = 1, 40000 do
	local bearing, away = math.rad(dice:NextNumber(0, 360)), dice:NextNumber(40, 78)
	local x, z = math.sin(bearing) * away, -math.cos(bearing) * away
	local s = CoastAt(x, z)
	if s < 13 or s > 40 then
		continue
	end
	local height = GroundAt(x, z)
	-- One where the grass begins, zero down where the highest waves come.
	local share = Smooth(1.7, 2.35, height) * Smooth(13, 20, s)
	local clump = math.noise(x * 0.13, z * 0.13, 5.7) + math.noise(x * 0.5, z * 0.5, 1.9) * 0.5
	if height > 2.9 or share * (0.5 + clump) < dice:NextNumber(0, 0.75) then
		continue
	end
	local isBush = dice:NextNumber() < 0.02
	Grow(if isBush then "Hazel" else "Feather Grass", x, z, if isBush then dice:NextNumber(0.2, 0.4) else dice:NextNumber(0.6, 1.2), 0.04)
end
-- Lush grass and some tall tufts between the reeds, on the last step down to the water, where
-- the layer below does not grow any.
for _ = 1, 3200 do
	local turn, reach = dice:NextNumber(0, math.pi * 2), POOL_RADIUS * math.sqrt(dice:NextNumber(0.75, 1.75))
	local x, z = POOL.X + math.cos(turn) * reach, POOL.Z + math.sin(turn) * reach
	local over = GroundAt(x, z) - POOL.Y
	if over > 0.02 and over < dice:NextNumber(0.3, 0.7) then
		local isTall = math.noise(x * 0.3, z * 0.3, 9.4) > 0.12 and dice:NextNumber() < 0.3
		Grow(if isTall then "Feather Grass" else "Short Grass", x, z, dice:NextNumber(0.7, 1.25), 0.02)
	end
end
PlantAll()

local green = Instance.new("VegetationLayer")
green.Name = "Island green"
green.Species = "Short Grass, Feather Grass"
green.Seed = 5
green.Temperature = 24
green.Moisture = 0.36
green.MoistureVariation = 0.3
green.ClimateScale = 45
green.WaterLevel = 2.4
green.ViewDistance = 220
-- Over the pool to the hills behind it.
green.GroundDistance = GRASS_REACH
green.Density = 1
green.LushColor = Color3.fromRGB(70, 90, 44)
green.DryColor = Color3.fromRGB(142, 130, 72)
green.Parent = workspace

-- --- loose rocks ---------------------------------------------------------------

-- Last, because each mesh is made while the script sleeps, and the camera does not wait.
-- A stone as water leaves it: a ball of triangles, cut flat by a few planes and roughened.
local function StoneMesh(seed: number): EditableMesh
	local ROWS, COLUMNS = 18, 28
	local draw = Random.new(seed)
	local cuts: { { Way: Vector3, Out: number } } = {}
	for _ = 1, 9 do
		table.insert(cuts, { Way = draw:NextUnitVector3(), Out = draw:NextNumber(0.34, 0.46) })
	end
	local function at(row: number, column: number): Vector3
		local down, round = math.pi * row / ROWS, 2 * math.pi * column / COLUMNS
		local way = Vector3.new(math.sin(down) * math.cos(round), math.cos(down), math.sin(down) * math.sin(round))
		local out = 0.5
		for _, cut in cuts do
			local facing = way:Dot(cut.Way)
			if facing > 0.1 then
				out = math.min(out, cut.Out / facing)
			end
		end
		return way * (out + math.noise(way.X * 4 + seed, way.Y * 4, way.Z * 4) * 0.05)
	end
	local function normalAt(row: number, column: number): Vector3
		local across = at(row, column + 0.35) - at(row, column - 0.35)
		local along = at(math.min(row + 0.35, ROWS), column) - at(math.max(row - 0.35, 0), column)
		local normal = across:Cross(along)
		return if normal.Magnitude > 1e-6 then normal.Unit else at(row, column).Unit
	end
	-- The stone's picture is laid on from three sides, each triangle from the side it faces
	-- most, so it runs together nowhere. No two stones have it in the same place.
	local slide, turned = Vector3.new(draw:NextNumber(), draw:NextNumber(), draw:NextNumber()), draw:NextNumber(0, 6.28)
	local vertices, indices = {}, {}
	local function triangle(corners: { { number } })
		local places = {}
		for _, corner in corners do
			table.insert(places, at(corner[1], corner[2]))
		end
		local flat = (places[2] - places[1]):Cross(places[3] - places[1])
		local x, y, z = math.abs(flat.X), math.abs(flat.Y), math.abs(flat.Z)
		for index, corner in corners do
			local place = places[index] + slide
			local u, v = place.X, -place.Y
			if y >= x and y >= z then
				v = place.Z
			elseif x > z then
				u = place.Z
			end
			table.insert(vertices, {
				Position = places[index],
				Normal = normalAt(corner[1], corner[2]),
				UV = Vector2.new(u * math.cos(turned) - v * math.sin(turned), u * math.sin(turned) + v * math.cos(turned)) * 1.15,
			})
			table.insert(indices, #vertices - 1)
		end
	end
	for row = 0, ROWS - 1 do
		for column = 0, COLUMNS - 1 do
			local a, b = { row, column }, { row, column + 1 }
			local c, d = { row + 1, column }, { row + 1, column + 1 }
			if row > 0 then
				triangle({ a, b, c })
			end
			if row < ROWS - 1 then
				triangle({ b, d, c })
			end
		end
	end
	local mesh = Instance.new("EditableMesh")
	mesh.Name = "Stone " .. seed
	mesh.Parent = game:GetService("ReplicatedStorage")
	assert(mesh:SetGeometry(vertices, indices), "a stone was refused")
	return mesh
end

local stones: { EditableMesh } = {}
for seed = 1, 7 do
	table.insert(stones, StoneMesh(seed))
end
local function LayStone(x: number, z: number, size: number, sunk: number)
	local stone = Instance.new("MeshPart")
	stone.Name = "Boulder"
	stone.Anchored = true
	stone.Size = Vector3.new(size * random:NextNumber(1, 1.4), size * random:NextNumber(0.6, 0.85), size)
	stone.CFrame = CFrame.new(x, GroundAt(x, z) + size * sunk, z)
		* CFrame.Angles(random:NextNumber(-0.3, 0.3), random:NextNumber(0, math.pi * 2), random:NextNumber(-0.3, 0.3))
	stone.MeshId = stones[random:NextInteger(1, #stones)].ContentId
	stone.CollisionShape = Enum.ShapeKind.Hull
	stone.Color = Color3.fromRGB(255, 251, 242):Lerp(Color3.fromRGB(200, 200, 196), random:NextNumber())
	local material = Instance.new("Material")
	material.MaterialId = "demoassets/shared/image/ground/ledge.amat"
	material.Parent = stone
	stone.Parent = workspace
end

-- Boulders before and on the shelf, and what fell from the cliff at its foot. Each lies so
-- many metres inland of the water's edge, below zero in the water.
local function Scatter(count: number, from: number, to: number, outer: number, inner: number, largest: number)
	for _ = 1, count do
		local bearing = math.rad(random:NextNumber(from, to))
		local x, z = math.sin(bearing), -math.cos(bearing)
		local inland = random:NextNumber(outer, inner)
		-- The edge wanders with the place itself, so the second look is nearer than the first.
		local away = 85
		for _ = 1, 3 do
			away += CoastAt(x * away, z * away) - inland
		end
		LayStone(x * away, z * away, 0.8 + (largest - 0.8) * random:NextNumber() ^ 2.2, 0.16)
	end
end
Scatter(60, 220, 264, -12, 8, 5)
Scatter(44, 270, 336, -6.5, -1.5, 4.8)
Scatter(16, 96, 146, -7, 6, 1.8)
