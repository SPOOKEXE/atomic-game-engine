--!strict
-- Water that carries, falls, floods and is rained on, in one small valley.
--
--   lake   an ellipse of swell with a boat, crates and barrels afloat on it.
--          Rain and the river's `Inflow` raise it to its `OverflowLevel`
--   river  `WaterPoint`s from a spring on the hill, over a waterfall and into
--          the lake. Crates dropped in at the top are carried down
--   flood  a `Simulated` body over two hollows with a stone dam between them. A
--          `WaterSource` fills the upper one. Every 40 s the dam is pulled out,
--          the water runs into the lower hollow, and the dam is put back
--
-- Run with `client --script examples/scripts/Water.luau`. `VIEW` picks the
-- camera: "overview", "boat", "shore", "fall", "river", "flood" or "under".
-- `RAIN` is millimetres an hour.

local VIEW = "overview"
local RAIN = 12

local Lighting = game:GetService("Lighting")
-- Content a script makes reaches a client only from a place that is sent to it.
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")

Lighting.ClockTime = 15.5
Lighting.Brightness = 2
Lighting.Ambient = Color3.fromRGB(46, 50, 58)
Lighting.OutdoorAmbient = Color3.fromRGB(112, 122, 136)

local sky = Instance.new("SkyboxCompute")
sky.Name = "Valley Sky"
sky.Seed = 12
sky.Parent = Lighting
local atmosphere = Instance.new("AtmosphereProcedural")
atmosphere.Name = "Valley Air"
atmosphere.Shader = Enum.AtmosphereProceduralShader.Earth
atmosphere.Color = Color3.fromRGB(150, 170, 198)
atmosphere.Decay = Color3.fromRGB(88, 104, 130)
atmosphere.Samples = 16
atmosphere.Parent = Lighting

-- The rain, and the wind the waves of a `WindSea` would read.
local weather = Instance.new("WeatherCompute")
weather.Name = "Rain"
weather.Seed = 7
weather.LayerName = "valley"
weather.Mode = Enum.WeatherMode.Procedural
weather.CellSizeMetres = 64
weather.BaseHeightMetres = 900
weather.ThicknessMetres = 600
weather.ExtentMetres = Vector3.new(2048, 1024, 2048)
weather.Domain = Enum.WeatherDomain.Horizon
weather.HorizonDistanceMetres = 16384
weather.FeatureCells = 16
weather.TickRate = 20
weather.MaximumResidentBricks = 256
weather.MaximumLod = 3
weather.BaseTemperatureCelsius = 16
weather.TemperatureVariationCelsius = 0
weather.IceFraction = 0
weather.HailIntensity = 0
weather.StormIntensity = 0
weather.LightningRate = 0
weather.Coverage = 0.6
weather.WindMetresPerSecond = Vector3.new(3, 0, 1.5)
weather.PrecipitationRate = RAIN
weather.Parent = Lighting
local drops = Instance.new("GpuParticleField")
drops.Name = "Drops"
drops.Source = weather
drops:SetLayer(0, Color3.new(0.75, 0.82, 0.95), 0.4, 0.02, Vector3.zero)
drops.Parent = workspace

-- --- the shape of the valley -------------------------------------------------

local LAKE = Vector3.new(-26, 0, 16)
local LAKE_SIZE = Vector3.new(60, 6, 46)

-- --- the camera --------------------------------------------------------------

-- Told before the valley is built: that takes long enough on a slow machine to
-- go on into the next tick, and the companion reads this once.
local VIEWS: { [string]: CFrame } = {
	overview = CFrame.lookAt(Vector3.new(-14, 31, 72), Vector3.new(12, 0, 0)),
	boat = CFrame.lookAt(LAKE + Vector3.new(13, 2.6, 13), LAKE + Vector3.new(3, 0.6, 1)),
	shore = CFrame.lookAt(Vector3.new(-2, 2.6, 36), Vector3.new(-14, 0, 24)),
	fall = CFrame.lookAt(Vector3.new(15, 5.5, -1), Vector3.new(28, 3.4, -13.5)),
	river = CFrame.lookAt(Vector3.new(30, 12.5, -10), Vector3.new(50, 7.5, -34)),
	flood = CFrame.lookAt(Vector3.new(34, 14, 50), Vector3.new(47, 1.5, 22)),
	under = CFrame.lookAt(LAKE + Vector3.new(7, -2.6, 9), LAKE + Vector3.new(4, 1.2, 2)),
}
local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "WaterCamera")
eye:SetAttribute("FieldOfView", 55)
eye:SetAttribute("CFrame", VIEWS[VIEW] or VIEWS.overview)

-- Where the river runs: the surface, then width, depth and speed.
type Bend = { At: Vector3, Width: number, Depth: number, Speed: number }
local RIVER: { Bend } = {
	{ At = Vector3.new(74, 9.2, -44), Width = 4, Depth = 0.8, Speed = 1 },
	{ At = Vector3.new(56, 8.4, -38), Width = 5, Depth = 1, Speed = 1.4 },
	{ At = Vector3.new(40, 7.6, -24), Width = 5.5, Depth = 1, Speed = 1.8 },
	{ At = Vector3.new(29, 7.1, -14.5), Width = 5, Depth = 0.8, Speed = 2.6 },
	{ At = Vector3.new(26.6, 0.9, -12.6), Width = 6, Depth = 1.4, Speed = 5 },
	{ At = Vector3.new(16, 0.35, -5), Width = 8, Depth = 1.4, Speed = 1.8 },
	{ At = Vector3.new(4, 0.05, 6), Width = 10, Depth = 1.6, Speed = 1 },
	{ At = Vector3.new(-6, 0, 11), Width = 12, Depth = 2, Speed = 0.6 },
}
-- The line the water takes through those points, in short straight pieces, so
-- that its bed is dug where it runs.
local COURSE: { Bend } = {}
do
	local places = {}
	for _, bend in RIVER do
		-- The channel is a curve on the map. Its heights have no say in where it runs.
		table.insert(places, Vector3.new(bend.At.X, 0, bend.At.Z))
	end
	local line = Spline.new(places, "CatmullRom")
	local PIECES = 6
	for index = 1, #RIVER - 1 do
		local a, b = RIVER[index], RIVER[index + 1]
		for piece = 0, if index == #RIVER - 1 then PIECES else PIECES - 1 do
			local share = piece / PIECES
			local at = line:Position((index - 1 + share) / (#RIVER - 1))
			table.insert(COURSE, {
				-- The curve may dip; water does not.
				At = Vector3.new(at.X, a.At.Y + (b.At.Y - a.At.Y) * share, at.Z),
				Width = a.Width + (b.Width - a.Width) * share,
				Depth = a.Depth + (b.Depth - a.Depth) * share,
				Speed = a.Speed + (b.Speed - a.Speed) * share,
			})
		end
	end
end
-- Uphill, level, across the cliff the river falls over.
local CLIFF = Vector3.new(27.8, 0, -13.6)
local UPHILL = Vector3.new(0.78, 0, -0.62).Unit

-- Middle, radius and bottom of the two hollows of the flood.
local UPPER = Vector3.new(56, 1.6, 14)
local LOWER = Vector3.new(38, -0.6, 32)
local UPPER_RADIUS, LOWER_RADIUS = 10, 11
local FLOOD_GROUND = 4

local function Smooth(low: number, high: number, value: number): number
	local t = math.clamp((value - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

local function Mix(a: number, b: number, share: number): number
	return a + (b - a) * share
end

-- Metres from a place to a segment, level, and how far along it is.
local function Beside(x: number, z: number, a: Vector3, b: Vector3): (number, number)
	local alongX, alongZ = b.X - a.X, b.Z - a.Z
	local share = math.clamp(((x - a.X) * alongX + (z - a.Z) * alongZ) / (alongX * alongX + alongZ * alongZ), 0, 1)
	local dx, dz = x - a.X - alongX * share, z - a.Z - alongZ * share
	return math.sqrt(dx * dx + dz * dz), share
end

local function GroundAt(x: number, z: number): number
	local rough = math.noise(x * 0.09, z * 0.09, 3.1) * 0.9 + math.noise(x * 0.31, z * 0.31, 8.7) * 0.25
	-- Meadow below the cliff, hill above it, and a rim of hills round it all.
	local uphill = (x - CLIFF.X) * UPHILL.X + (z - CLIFF.Z) * UPHILL.Z
	local cliff = Smooth(-1.1, 1.1, uphill + rough * 0.6)
	local meadow = 1.9 + rough + 0.02 * math.max(uphill + 30, 0)
	local hill = 9.4 + rough * 1.4 + 0.05 * math.max(uphill, 0)
	local ground = Mix(meadow, hill, cliff * Smooth(6, -8, z - 4))
	ground += 9 * Smooth(62, 84, math.max(math.abs(x), math.abs(z) * 1.25)) * (1 + rough * 0.3)

	-- The flood's meadow is a gentle bank with two hollows and a gap between.
	local flood = Smooth(22, 14, math.sqrt((x - 47) ^ 2 + ((z - 23) * 1.05) ^ 2))
	ground = Mix(ground, FLOOD_GROUND + rough * 0.3, flood)
	for _, hollow in { { UPPER, UPPER_RADIUS }, { LOWER, LOWER_RADIUS } } do
		local middle, radius = hollow[1] :: Vector3, hollow[2] :: number
		local away = math.sqrt((x - middle.X) ^ 2 + (z - middle.Z) ^ 2) / radius
		if away < 1 then
			ground = math.min(ground, Mix(middle.Y, ground, Smooth(0.35, 1, away)))
		end
	end
	local gap = Beside(x, z, UPPER, LOWER)
	ground = math.min(ground, 1.7 + Smooth(2.4, 4.4, gap) * 4 + rough * 0.05)

	-- The lake's bowl.
	local across = math.sqrt(((x - LAKE.X) / (LAKE_SIZE.X / 2)) ^ 2 + ((z - LAKE.Z) / (LAKE_SIZE.Z / 2)) ^ 2)
	local bowl = if across < 1 then -LAKE_SIZE.Y * 0.92 * (1 - across ^ 2.4) else (across - 1) * 9
	ground = Mix(math.min(ground, bowl + rough * 0.25), ground, Smooth(1.05, 1.35, across))

	-- The river's bed, and banks that stand a little over its water.
	local nearest = math.huge
	local before = ground
	for index = 1, #COURSE - 1 do
		local a, b = COURSE[index], COURSE[index + 1]
		local away, share = Beside(x, z, a.At, b.At)
		if away >= nearest then continue end
		nearest = away
		local half = Mix(a.Width, b.Width, share) / 2
		if away < half + 3 then
			local top = Mix(a.At.Y, b.At.Y, share)
			local depth = Mix(a.Depth, b.Depth, share)
			local bed = top - depth * math.max(1 - (away / half) ^ 2, 0)
			local bank = bed + Smooth(half * 0.95, half + 1.2, away) * 0.5
			local dug = Mix(bank, before, Smooth(half + 0.3, half + 3, away))
			-- No banks out in the lake: there the river only digs.
			ground = Mix(math.min(dug, before), dug, Smooth(1, 1.12, across))
		end
	end
	return ground
end

local GRASS = Color3.fromRGB(78, 104, 50)
local EARTH = Color3.fromRGB(104, 84, 60)
local STONE = Color3.fromRGB(112, 110, 106)
local SAND = Color3.fromRGB(150, 134, 100)

local CELL = 1
local ACROSS, DEEP = 176, 140
local middleX, middleZ = 6, -2

-- The ground's points, coloured by their slope and by the water near them.
local heights: { number } = {}
type Point = { Position: Vector3, Normal: Vector3, Color: Color3 }
local points: { Point } = {}
for gz = 0, DEEP do
	for gx = 0, ACROSS do
		table.insert(heights, GroundAt(middleX + (gx - ACROSS / 2) * CELL, middleZ + (gz - DEEP / 2) * CELL))
	end
end
local span = ACROSS + 1
for gz = 0, DEEP do
	for gx = 0, ACROSS do
		local index = gz * span + gx + 1
		local left = heights[if gx > 0 then index - 1 else index]
		local right = heights[if gx < ACROSS then index + 1 else index]
		local back = heights[if gz > 0 then index - span else index]
		local front = heights[if gz < DEEP then index + span else index]
		local normal = Vector3.new(left - right, 2 * CELL, back - front).Unit
		local x, z = middleX + (gx - ACROSS / 2) * CELL, middleZ + (gz - DEEP / 2) * CELL
		local speckle = math.noise(x * 0.7, z * 0.7, 1.3)
		local colour = GRASS:Lerp(EARTH, math.clamp(0.25 + speckle, 0, 0.7))
		colour = colour:Lerp(STONE, Smooth(0.82, 0.6, normal.Y + speckle * 0.05))
		-- Banks and beds are sand.
		local wet = Smooth(1.3, 0.5, heights[index] + speckle * 0.3)
		for bend = 1, #COURSE - 1 do
			local a, b = COURSE[bend], COURSE[bend + 1]
			local away, share = Beside(x, z, a.At, b.At)
			local top = Mix(a.At.Y, b.At.Y, share)
			if heights[index] < top + 0.35 then
				wet = math.max(wet, Smooth(5.5, 3, away))
			end
		end
		colour = colour:Lerp(if normal.Y < 0.75 then STONE else SAND, wet)
		table.insert(points, {
			Position = Vector3.new(x, heights[index], z),
			Normal = normal,
			Color = colour,
		})
	end
end
-- A mesh for each tile and not one for all: rain is kept out of a part's whole
-- box, and one box round the valley would hold the lake under its hills.
local TILE = 22
local tiles: { { Part: MeshPart, Mesh: EditableMesh } } = {}
for tileZ = 0, DEEP - TILE, TILE do
	for tileX = 0, ACROSS - TILE, TILE do
		-- The last row takes what does not divide.
		local wide = TILE
		local deep = if tileZ + 2 * TILE > DEEP then DEEP - tileZ else TILE
		local lowest, highest = math.huge, -math.huge
		for gz = tileZ, tileZ + deep do
			for gx = tileX, tileX + wide do
				local height = heights[gz * span + gx + 1]
				lowest, highest = math.min(lowest, height), math.max(highest, height)
			end
		end
		local centre = Vector3.new(
			middleX + (tileX + wide / 2 - ACROSS / 2) * CELL,
			(lowest + highest) / 2,
			middleZ + (tileZ + deep / 2 - DEEP / 2) * CELL
		)
		local vertices = {}
		for gz = tileZ, tileZ + deep do
			for gx = tileX, tileX + wide do
				local point = points[gz * span + gx + 1]
				table.insert(vertices, {
					Position = point.Position - centre,
					Normal = point.Normal,
					Color = point.Color,
				})
			end
		end
		-- Wound counter-clockwise seen from above, so the surface faces the sky.
		local indices: { number } = {}
		for z = 0, deep - 1 do
			for x = 0, wide - 1 do
				local a = z * (wide + 1) + x
				local b, c = a + 1, a + wide + 1
				local d = c + 1
				local at = (tileZ + z) * span + tileX + x + 1
				local corners = if math.abs(heights[at + 1] - heights[at + span]) <= math.abs(heights[at] - heights[at + span + 1])
					then { a, c, b, b, c, d }
					else { a, c, d, a, d, b }
				for _, corner in corners do
					table.insert(indices, corner)
				end
			end
		end
		local mesh = Instance.new("EditableMesh")
		assert(mesh:SetGeometry(vertices, indices), "a tile of the valley was refused")
		mesh.Parent = ReplicatedStorage
		local tile = Instance.new("MeshPart")
		tile.Name = "Valley"
		tile.Anchored = true
		tile.CanCollide = false
		tile.Size = Vector3.new(wide * CELL, math.max(highest - lowest, 0.05), deep * CELL)
		tile.Position = centre
		tile.MeshId = mesh.ContentId
		tile.Color = Color3.new(1, 1, 1)
		tile.Parent = workspace
		table.insert(tiles, { Part = tile, Mesh = mesh })
	end
end

-- --- the water ---------------------------------------------------------------

local lake = Instance.new("WaterBody")
lake.Name = "Lake"
lake.Shape = Enum.WaterShape.Ellipse
lake.Position = LAKE
-- A little past the bowl, so the shore is the ground's and not the ellipse's.
lake.Size = LAKE_SIZE + Vector3.new(6, 0, 6)
lake.WaveHeight = 0.28
lake.WaveLength = 9
lake.WaveDirection = 20
lake.ShoreFade = 7
lake.DynamicLevel = true
lake.Catchment = 4000
lake.Inflow = 0.4
lake.OverflowLevel = 0.25
lake.LowestLevel = -1
lake.Parent = workspace

local river = Instance.new("WaterBody")
river.Name = "River"
river.Shape = Enum.WaterShape.River
river.Position = RIVER[1].At
river.WaveModel = Enum.WaterWaveModel.Swell
river.WaveHeight = 0.05
river.WaveLength = 2.5
river.Turbidity = 0.16
for index, bend in RIVER do
	local point = Instance.new("WaterPoint")
	point.Name = `Point{index}`
	point.Position = bend.At
	point.Width = bend.Width
	point.Depth = bend.Depth
	point.Speed = bend.Speed
	point.Parent = river
end
river.Parent = workspace

local flood = Instance.new("WaterBody")
flood.Name = "Flood"
flood.Shape = Enum.WaterShape.Simulated
flood.Position = Vector3.new(47, FLOOD_GROUND, 23)
flood.Size = Vector3.new(44, 6, 40)
flood.CellSize = 0.4
flood.Headroom = 3
flood.Soak = 2
flood.Color = Color3.fromRGB(34, 56, 46)
flood.Turbidity = 0.3
flood.Parent = workspace

local spring = Instance.new("WaterSource")
spring.Name = "Spring"
spring.Position = UPPER + Vector3.new(4, 2, -3)
spring.Rate = 2.8
spring.Radius = 1
spring.Parent = workspace

-- --- what floats -------------------------------------------------------------

local function Make(name: string, size: Vector3, at: CFrame, colour: Color3, density: number): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.CFrame = at
	part.Color = colour
	part.Anchored = false
	part.CustomPhysicalProperties = true
	part.Density = density
	return part
end

local WOOD = Color3.fromRGB(132, 92, 54)
local TAR = Color3.fromRGB(44, 38, 34)

local function Weld(a: Part, b: Part)
	local weld = Instance.new("WeldConstraint")
	weld.Part0 = a
	weld.Part1 = b
	weld.Parent = a
end

-- A rowing boat with a mast: a wide light hull, and its weight low down.
local BOAT_AT = CFrame.new(LAKE + Vector3.new(4, 0.5, 2)) * CFrame.Angles(0, 0.7, 0)
local hull = Make("Boat", Vector3.new(1.9, 0.7, 4.6), BOAT_AT, WOOD, 260)
hull.Parent = workspace
local fittings: { { Name: string, Size: Vector3, At: Vector3, Color: Color3, Density: number } } = {
	{ Name = "Keel", Size = Vector3.new(0.25, 0.3, 4), At = Vector3.new(0, -0.5, 0), Color = TAR, Density = 2600 },
	{ Name = "Left", Size = Vector3.new(0.16, 0.45, 4.6), At = Vector3.new(-0.87, 0.55, 0), Color = TAR, Density = 300 },
	{ Name = "Right", Size = Vector3.new(0.16, 0.45, 4.6), At = Vector3.new(0.87, 0.55, 0), Color = TAR, Density = 300 },
	{ Name = "Bow", Size = Vector3.new(1.6, 0.6, 0.5), At = Vector3.new(0, 0.2, -2.5), Color = WOOD, Density = 260 },
	{ Name = "Stern", Size = Vector3.new(1.6, 0.45, 0.16), At = Vector3.new(0, 0.55, 2.2), Color = TAR, Density = 300 },
	{ Name = "Mast", Size = Vector3.new(0.12, 3.4, 0.12), At = Vector3.new(0, 2, -0.6), Color = WOOD, Density = 300 },
	{ Name = "Sail", Size = Vector3.new(0.04, 2, 1.7), At = Vector3.new(0, 2.5, 0.35), Color = Color3.fromRGB(226, 220, 204), Density = 60 },
	{ Name = "Seat", Size = Vector3.new(1.6, 0.08, 0.5), At = Vector3.new(0, 0.6, 1.2), Color = WOOD, Density = 300 },
}
for _, fitting in fittings do
	local part = Make(fitting.Name, fitting.Size, BOAT_AT * CFrame.new(fitting.At), fitting.Color, fitting.Density)
	part.Parent = workspace
	Weld(hull, part)
end

local random = Random.new(5)
for index = 1, 10 do
	local side = 0.5 + random:NextNumber() * 0.5
	local angle = index * 0.63
	local at = LAKE + Vector3.new(math.cos(angle) * 13, 1 + index * 0.1, math.sin(angle) * 9)
	Make(`Crate{index}`, Vector3.one * side, CFrame.new(at) * CFrame.Angles(0.3, angle, 0), WOOD, 380 + index * 30).Parent = workspace
end
for index = 1, 4 do
	local at = LAKE + Vector3.new(-6 + index * 3, 1, -9)
	local barrel = Make(`Barrel{index}`, Vector3.new(0.7, 1.1, 0.7), CFrame.new(at) * CFrame.Angles(0, 0, 1.4), Color3.fromRGB(150, 60, 44), 220)
	barrel.Shape = Enum.PartType.Cylinder
	barrel.Parent = workspace
end
-- Stone goes down.
Make("Boulder", Vector3.one * 0.9, CFrame.new(LAKE + Vector3.new(8, 2, -4)), STONE, 2500).Parent = workspace

for index = 1, 6 do
	local at = UPPER + Vector3.new(-3 + index, 2.5, (index % 3) - 1)
	Make(`Drift{index}`, Vector3.one * 0.5, CFrame.new(at), WOOD, 450).Parent = workspace
end

-- --- the dam -----------------------------------------------------------------

local TOWARD = (LOWER - UPPER) * Vector3.new(1, 0, 1)
local DAM = CFrame.lookAt(
	Vector3.new(UPPER.X, 2.6, UPPER.Z) + TOWARD * 0.48,
	Vector3.new(LOWER.X, 2.6, LOWER.Z)
)
local function BuildDam(): Part
	local dam = Make("Dam", Vector3.new(9.5, 2.4, 0.8), DAM, STONE, 2500)
	dam.Anchored = true
	dam.Parent = workspace
	return dam
end
local dam: Part? = BuildDam()

-- --- the clock ---------------------------------------------------------------

local DAM_SECONDS, OPEN_SECONDS, CRATE_SECONDS = 40, 25, 12
local clock, beats = 0, 0
local damAt, crateAt = DAM_SECONDS, 3
local crates: { Part } = {}

RunService.Heartbeat:Connect(function(step: number)
	clock += step
	beats += 1
	-- The valley's collision meshes are baked on the tick after they are made.
	if beats == 2 then
		for _, tile in tiles do
			local part = tile.Part :: any
			part.CollisionShape = Enum.ShapeKind.Mesh
			part.CollisionGeometry = tile.Mesh.ContentId
			part.CanCollide = true
		end
	end

	if clock >= damAt then
		local standing = dam
		if standing ~= nil then
			standing:Destroy()
			dam = nil
			damAt = clock + OPEN_SECONDS
		else
			dam = BuildDam()
			damAt = clock + DAM_SECONDS
		end
	end

	-- A crate goes in above the fall now and then, and is taken out of the lake.
	if clock >= crateAt then
		crateAt = clock + CRATE_SECONDS
		local oldest = if #crates >= 5 then table.remove(crates, 1) else nil
		if oldest ~= nil then oldest:Destroy() end
		local crate = Make("Carried", Vector3.one * 0.7, CFrame.new(RIVER[2].At + Vector3.new(0, 1, 0)), WOOD, 420)
		crate.Parent = workspace
		table.insert(crates, crate)
	end
end)
