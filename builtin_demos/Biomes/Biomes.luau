--!strict
-- A mushroom glade, a flower bed, a forest floor and a stony shore, with no leaf or stone that is a
-- mesh, a card or a particle.
--
-- Every leaf, blade, petal, scale and pebble here is cut out of thin layers of the part it grows on, by one
-- shader, `engine.Scatter`. What grows where is a stack of biomes, one line of text in the
-- Material's texture `scatter`:
--
--   * A biome is a noise that says where it lies. It can lie in another one, which makes it a
--     micro-biome: the mushrooms grow in rings inside the glade
--   * Each biome has its own pieces. A piece has one of six shapes and a dozen numbers, and the same
--     shapes make plants and the pebbles, scales, spikes and feathers of the shore
--   * A piece can also be cut out of a mask, which is a block of cells that are solid or empty. The
--     crystals of the geode are one of the engine's, and the cogs are one this script codes
--   * Stacks go into stacks. The bank behind the glade is the engine's meadow with that same glade
--     put into its hollows by `ScatterService`, half as large
--   * The petals of the bed are pictures of an image graph. Open `Petals` in the Image Composer
--     and the flowers change
--
-- Studio's Biome Editor has a slider for every number: Windows > Render > Biome Editor.
--
-- Run it:
--
--     client --script builtin_demos/Biomes/Biomes.luau
--
-- The attribute `View` names what the camera stands before: `Glade`, `Bed`, `Forest`, `Shore`,
-- `Bank`, `Rock2` or `Dome1`.

local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local ScatterService = game:GetService("ScatterService")

Lighting.ClockTime = 8.4
Lighting.Brightness = 2.6
Lighting.Ambient = Color3.fromRGB(46, 60, 50)
Lighting.OutdoorAmbient = Color3.fromRGB(62, 80, 64)

-- What a viewer without a character sees. The client companion hands this camera to the character
-- once one exists. First of all, as meshes are made while the script sleeps and the camera does not
-- wait.
local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "BiomesCamera")
eye:SetAttribute("FieldOfView", 34)
eye:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, 2.7, 5.4), Vector3.new(0.05, 0.3, 0)))
eye:SetAttribute("View", script:GetAttribute("View"))

local store = Instance.new("Folder")
store.Name = "Biomes"
store.Parent = ReplicatedStorage

-- --- pictures ------------------------------------------------------------------

local PICTURE = 512
local PORTS: { [string]: { string } } = {}
for _, kind in NodeGraph.ImageKinds() do
	local names = {}
	for _, input in kind.Inputs do
		table.insert(names, input.Name)
	end
	PORTS[kind.Id] = names
end

type Sheet = { Graph: any, Count: number }

local function NewSheet(): Sheet
	return { Graph = NodeGraph.Graph.newImage(), Count = 0 }
end

-- One node fed by `inputs`, in the order of its ports. Answers its id.
local function Node(sheet: Sheet, kind: string, inputs: { string }, settings: { [string]: any }): string
	sheet.Count += 1
	local id = `{kind}{sheet.Count}`
	sheet.Graph:AddNode(`image.{kind}`, settings, nil, id)
	for index, input in inputs do
		sheet.Graph:Link(input, "Image", id, PORTS[`image.{kind}`][index])
	end
	return id
end

-- A pattern the size of the picture.
local function Pattern(sheet: Sheet, kind: string, settings: { [string]: any }): string
	settings.width, settings.height = PICTURE, PICTURE
	return Node(sheet, kind, {}, settings)
end

local function Noise(sheet: Sheet, cells: number, octaves: number, seed: number): string
	return Pattern(sheet, "noise", { type = "gradient", scale = cells, octaves = octaves, seed = seed, seamless = true })
end

-- Colours for the red of `image`: "0:rrggbbff 1:rrggbbff".
local function Ramp(sheet: Sheet, image: string, stops: string): string
	return Node(sheet, "ramp", { image }, { stops = stops, interpolation = "linear", factor = "red" })
end

local function Mix(sheet: Sheet, back: string, front: string, mask: string): string
	return Node(sheet, "blend", { back, front, mask }, { mode = "normal", opacity = 1 })
end

-- Makes the graph an instance and answers the names of its pictures.
local function Publish(sheet: Sheet, name: string, colour: string): string
	sheet.Graph:SetOutput("colour", colour)
	local graph = Instance.new("ImageGraph")
	graph.Name = name
	graph.InstanceKey = `biomes.{name}`
	graph.Parent = store
	sheet.Graph:CommitTo(graph)
	return graph:GetImage("colour")
end

type Vertex = {
	Position: Vector3,
	Normal: Vector3?,
	UV: Vector2?,
	Color: Color3?,
	Alpha: number?,
	Joints: { number }?,
	Weights: { number }?,
}
type Shape = { Vertices: { Vertex }, Indices: { number } }
local function Place(part: BasePart, name: string, size: Vector3, frame: CFrame, material: Material?, colour: Color3?)
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.CFrame = frame
	part.Color = colour or Color3.new(1, 1, 1)
	if material then
		part.MaterialInstance = material
	end
	part.Parent = workspace
end

local function Worn(shape: Shape, name: string, frame: CFrame, material: Material, colour: Color3?)
	local low: Vector3, high: Vector3 = Vector3.one * math.huge, Vector3.one * -math.huge
	for _, vertex in shape.Vertices do
		low = low:Min(vertex.Position) :: Vector3
		high = high:Max(vertex.Position) :: Vector3
	end
	local middle = (low + high) / 2
	for _, vertex in shape.Vertices do
		vertex.Position -= middle
	end
	local mesh = Instance.new("EditableMesh")
	mesh.Name = `{name}Mesh`
	mesh.Parent = store
	assert(mesh:SetGeometry(shape.Vertices, shape.Indices), `the mesh of {name} was refused`)
	local part = Instance.new("MeshPart")
	part.MeshId = mesh.ContentId
	Place(part, name, high - low, frame * CFrame.new(middle), material, colour)
end


-- --- materials -----------------------------------------------------------------

type Stack = ScatterStack | ScatterStackInput | string

-- A Material that `stack` grows on. `size` is how many metres its noises and pieces count as one,
-- `height` how high its tallest piece is. `colour` is a picture for the bare ground.
local function Grown(name: string, size: number, height: number, stack: Stack, colour: string?): Material
	local material = Instance.new("Material")
	material.Name = name
	material.Shader = "engine.Scatter"
	if colour then
		material.ColorMap = colour
	end
	material.Parent = store
	material:SetMaterialParameter("size", size)
	material:SetMaterialParameter("height", height)
	material:SetMaterialTexture("scatter", ScatterService:Write(stack))
	return material
end

-- Speckled grey stone.
local function Stone(): string
	local sheet = NewSheet()
	local grey = Ramp(sheet, Noise(sheet, 9, 8, 3), "0:45423cff 0.4:6b675dff 0.6:8d887bff 1:bab4a4ff")
	local warm = Pattern(sheet, "solid", { colour = { X = 0.36, Y = 0.29, Z = 0.2, W = 1 } })
	local stains = Ramp(sheet, Noise(sheet, 4, 4, 17), "0:000000ff 0.5:000000ff 0.75:888888ff 1:aaaaaaff")
	return (Publish(sheet, "Stone", Mix(sheet, grey, warm, stains)))
end

-- --- meshes --------------------------------------------------------------------

-- A closed ball of `columns` by `rows` quads whose places `at` answers for a direction. Normals are
-- what lies across the places beside each.
local function Round(columns: number, rows: number, at: (Vector3) -> Vector3): Shape
	local shape: Shape = { Vertices = {}, Indices = {} }
	local function Way(u: number, v: number): Vector3
		local turn, up = u * math.pi * 2, (v - 0.5) * math.pi
		return Vector3.new(math.cos(turn) * math.cos(up), math.sin(up), math.sin(turn) * math.cos(up))
	end
	for row = 0, rows do
		for column = 0, columns do
			local u, v = column / columns, math.clamp(row / rows, 0.002, 0.998)
			local step = 0.01
			local place = at(Way(u, v))
			local x = at(Way(u + step, v)) - at(Way(u - step, v))
			local y = at(Way(u, math.min(v + step, 0.999))) - at(Way(u, math.max(v - step, 0.001)))
			table.insert(shape.Vertices, { Position = place, Normal = y:Cross(x).Unit, UV = Vector2.new(u * 3, v * 1.5) })
		end
	end
	for row = 0, rows - 1 do
		for column = 0, columns - 1 do
			local a = row * (columns + 1) + column
			local b, c = a + 1, a + columns + 1
			for _, corner in { a, c, b, b, c, c + 1 } do
				table.insert(shape.Indices, corner)
			end
		end
	end
	return shape
end

-- A low mound that ends in a ragged round edge.
local function Mound(radius: number, high: number, seed: number): Shape
	local shape: Shape = { Vertices = {}, Indices = {} }
	local SIDES, RINGS = 56, 12
	local function At(turn: number, share: number): Vector3
		local x, z = math.cos(turn), math.sin(turn)
		local edge = radius * (0.86 + 0.26 * math.noise(x * 1.3 + seed, z * 1.3, 0.5))
		local bump = 0.05 * math.noise(x * share * 2 + 9, z * share * 2, seed)
		return Vector3.new(x * edge * share, high * (1 - share * share) + bump * (1 - share), z * edge * share)
	end
	for ring = 0, RINGS do
		for side = 0, SIDES do
			local turn, share = side / SIDES * math.pi * 2, ring / RINGS
			local out = At(turn, math.min(share + 0.02, 1)) - At(turn, math.max(share - 0.02, 0))
			local round = At(turn + 0.02, math.max(share, 0.02)) - At(turn - 0.02, math.max(share, 0.02))
			table.insert(shape.Vertices, {
				Position = At(turn, share),
				Normal = round:Cross(out).Unit,
				UV = Vector2.new(math.cos(turn) * share, math.sin(turn) * share),
			})
		end
	end
	for ring = 0, RINGS - 1 do
		for side = 0, SIDES - 1 do
			local a = ring * (SIDES + 1) + side
			local b, c = a + 1, a + SIDES + 1
			for _, corner in { a, b, c, b, c + 1, c } do
				table.insert(shape.Indices, corner)
			end
		end
	end
	return shape
end

local function Boulder(size: Vector3, seed: number): Shape
	return Round(36, 22, function(way: Vector3): Vector3
		-- Flattened sides, and lumps on them.
		local blunt = (math.abs(way.X) ^ 2.6 + math.abs(way.Y) ^ 2.6 + math.abs(way.Z) ^ 2.6) ^ (-1 / 2.6)
		local lumps = 1 + 0.16 * math.noise(way.X * 1.1 + seed, way.Y * 1.1, way.Z * 1.1)
			+ 0.03 * math.noise(way.X * 3, way.Y * 3 + seed, way.Z * 3)
		return way * blunt * lumps * size
	end)
end

local function Dome(size: Vector3): Shape
	return Round(28, 16, function(way: Vector3): Vector3
		return Vector3.new(way.X * size.X, math.max(way.Y, -0.25) * size.Y, way.Z * size.Z)
	end)
end

-- Four rows of petals, one for each kind of the bed. A petal lies from its heart at the left of a
-- cell to its end at the right, and is as wide as the cell where nothing is cut from it.
local function Petals(): string
	local sheet = NewSheet()
	local function Bands(degrees: number, profile: string): string
		return Pattern(sheet, "wave", { type = "bands", profile = profile, scale = 4, degrees = degrees })
	end
	local along, middle = Bands(0, "saw"), Bands(90, "triangle")
	local veins = Pattern(sheet, "wave", { type = "bands", profile = "sine", scale = 36, degrees = 90, distortion = 0.6 })
	local rows = Pattern(sheet, "gradient", { start_x = 0, start_y = 0, end_x = 0, end_y = 1 })
	local function Row(row: number): string
		local from, to = (row - 1) / 4, row / 4
		local stops = { "0:000000ff", `{from}:ffffffff`, `{to}:000000ff` }
		if row == 1 then
			table.remove(stops, 1)
		elseif row == 4 then
			table.remove(stops)
		end
		return Node(sheet, "ramp", { rows }, { stops = table.concat(stops, " "), interpolation = "constant", factor = "red" })
	end
	local function Lined(colour: string, by: string, strength: string): string
		local dark = Pattern(sheet, "solid", { colour = { X = 0.16, Y = 0.02, Z = 0.1, W = 1 } })
		return Mix(sheet, colour, dark, Node(sheet, "math", { Ramp(sheet, veins, "0:000000ff 0.6:000000ff 1:ffffffff"),
			Ramp(sheet, along, strength) }, { operation = by, channels = "rgb" }))
	end
	-- Flames, a face with whiskers, a dark ring, and a leaf with a pale rim.
	local tulip = Lined(Ramp(sheet, along, "0:f7d23cff 0.35:f3a02cff 0.6:d8331fff 1:a80f1aff"), "multiply", "0:000000ff 1:555555ff")
	local pansy = Lined(Ramp(sheet, along, "0:f6c61eff 0.16:f6c61eff 0.24:2b0a4aff 0.5:4a1a86ff 0.62:b79be8ff 1:e6dcfaff"),
		"multiply", "0:ffffffff 0.7:777777ff 1:000000ff")
	local gazania = Ramp(sheet, along, "0:3a1206ff 0.22:3a1206ff 0.27:f8e08aff 0.34:f08a18ff 1:f7b62cff")
	local green = Ramp(sheet, middle, "0:efe9c4ff 0.3:e4e2aeff 0.42:3f7f34ff 0.94:2a6128ff 1:a9c58aff")
	local colour = Mix(sheet, tulip, pansy, Row(2))
	colour = Mix(sheet, colour, gazania, Row(3))
	colour = Mix(sheet, colour, green, Row(4))
	-- Cut to the shape of a petal with a frayed end: there where the middle is nearer than it is wide.
	local wide = Ramp(sheet, along, "0:000000ff 0.03:707070ff 0.3:c8c8c8ff 0.6:f4f4f4ff 0.82:c0c0c0ff 1:000000ff")
	local frayed = Node(sheet, "math", { wide, Ramp(sheet, Noise(sheet, 24, 3, 5), "0:000000ff 1:404040ff") },
		{ operation = "add", channels = "rgb" })
	local inside = Ramp(sheet, Node(sheet, "math", { frayed, middle }, { operation = "add", channels = "rgb" }),
		"0:000000ff 0.98:000000ff 1:ffffffff")
	return (Publish(sheet, "Petals", Node(sheet, "channels", { colour, inside }, { picks = "0.r 0.g 0.b 1.r" })))
end

-- --- the glade -----------------------------------------------------------------

local FLOOR = Color3.fromRGB(74, 112, 66)
local floor = Instance.new("Part")
Place(floor, "Floor", Vector3.new(400, 1, 400), CFrame.new(0, -0.5, 0), nil, FLOOR)
local spawn = Instance.new("SpawnLocation")
spawn.Anchored = true
spawn.Size = Vector3.new(3, 0.2, 3)
spawn.Position = Vector3.new(0, 0.1, 10)
spawn.Color = FLOOR
spawn.Parent = workspace

local glade = Grown("GladeStack", 1, 0.3, "Mushroom glade")
Worn(Mound(2.3, 0.2, 2), "Glade", CFrame.new(0, 0.01, 0), glade)
local stone = Stone()
local moss = Grown("MossStack", 1, 0.035, "Mossy stone", stone)
Worn(Boulder(Vector3.new(0.42, 0.62, 0.36), 1), "Rock1", CFrame.new(-0.55, 0.5, -0.45) * CFrame.Angles(0.1, 0.4, 0.2), moss)
Worn(Boulder(Vector3.new(0.36, 0.72, 0.36), 5), "Rock2", CFrame.new(0.2, 0.62, -0.5) * CFrame.Angles(-0.1, 0.2, 0.55), moss)
Worn(Boulder(Vector3.new(0.46, 0.3, 0.38), 9), "Rock3", CFrame.new(-1.15, 0.3, -0.05) * CFrame.Angles(0.05, 1, 0.1), moss)
local dome = Grown("DomeStack", 1, 0.13, "Leaf dome")
for index, row in { { -0.32, 0.32, 0.36 }, { 1, 0.05, 0.38 }, { 1.62, -0.45, 0.36 } } do
	local wide = row[3]
	Worn(Dome(Vector3.new(wide, wide * 0.92, wide)), `Dome{index}`, CFrame.new(row[1], 0.22, row[2]) * CFrame.Angles(0, index * 2, 0), dome)
end

-- --- the bed --------------------------------------------------------------------

-- A stack told as a table. Its pieces wear the rows of `Petals`.
local BED: ScatterStackInput = {
	Layers = 56,
	Biomes = {
		{ Name = "Bed", Noise = Enum.ShellNoise.Everywhere, Facing = 1, Ground = Color3.fromRGB(38, 26, 18), GroundAmount = 1 },
		{ Name = "Tulips", In = "Bed", Noise = Enum.ShellNoise.Cells, Size = 0.8, Cover = 0.4 },
		{ Name = "Gazanias", In = "Bed", Noise = Enum.ShellNoise.Cells, Size = 0.8, Cover = 0.4, Seed = 3 },
	},
	Pieces = {
		{ Name = "Hosta", In = "Bed", Shape = Enum.ShellShape.Ring, Spacing = 0.26, Density = 0.75, Width = 1, Height = 0.5, Count = 7,
			Rows = 2, Leaf = 0.55, Cup = 0.1, Picture = 13 },
		{ Name = "Under leaves", In = "Bed", Shape = Enum.ShellShape.Ring, Spacing = 0.12, Width = 1, Height = 0.32, Count = 5, Leaf = 0.8,
			Point = 0.4, Cup = 0, Root = Color3.fromRGB(8, 24, 6), Tip = Color3.fromRGB(34, 74, 20) },
		{ Name = "Low leaves", In = "Bed", Shape = Enum.ShellShape.Ring, Spacing = 0.1, Width = 1, Height = 0.2, Count = 4, Leaf = 0.95,
			Point = 0.2, Cup = 0, Root = Color3.fromRGB(6, 18, 6), Tip = Color3.fromRGB(22, 54, 16) },
		{ Name = "Pansy", In = "Bed", Shape = Enum.ShellShape.Bloom, Spacing = 0.2, Density = 0.55, Width = 0.95, Height = 0.75, Count = 5,
			Rows = 1, Leaf = 1.15, Cup = 0.2, Stem = 0.08, Head = 0.18, Heart = Color3.fromRGB(240, 200, 40), Picture = 5 },
		{ Name = "Tulip", In = "Tulips", Shape = Enum.ShellShape.Bloom, Spacing = 0.19, Density = 0.95, Width = 0.8, Height = 1, Count = 6,
			Rows = 2, Leaf = 0.95, Cup = 1, Stem = 0.1, Head = 0.4, Heart = Color3.fromRGB(230, 200, 60), Picture = 1 },
		{ Name = "Gazania", In = "Gazanias", Shape = Enum.ShellShape.Bloom, Spacing = 0.19, Density = 0.95, Width = 1, Height = 0.9,
			Count = 11, Rows = 1, Leaf = 0.42, Cup = 0.25, Stem = 0.08, Head = 0.2, Heart = Color3.fromRGB(190, 120, 10),
			Picture = 9 },
	},
}
local bed = Grown("BedStack", 1, 0.3, BED)
bed:SetMaterialTexture("pictures", Petals())
local BED_AT = CFrame.new(8, 0, 0)
Place(Instance.new("Part"), "Bed", Vector3.new(3.6, 0.4, 2), BED_AT * CFrame.new(0, 0.2, 0), bed)
local PLANK = Color3.fromRGB(70, 48, 32)
for side = -1, 1, 2 do
	Place(Instance.new("Part"), "Plank", Vector3.new(3.84, 0.46, 0.12), BED_AT * CFrame.new(0, 0.23, side * 1.06), nil, PLANK)
	Place(Instance.new("Part"), "Plank", Vector3.new(0.12, 0.46, 2), BED_AT * CFrame.new(side * 1.86, 0.23, 0), nil, PLANK)
end

-- --- the forest floor -----------------------------------------------------------

Worn(Mound(3, 0.35, 6), "Forest", CFrame.new(-8.5, 0.01, 0), Grown("ForestStack", 1, 0.28, "Forest floor"))
-- Moss lies on whatever faces up, so a trunk needs no moss of its own.
local bark = Grown("BarkStack", 1, 0.03, "Mossy stone")
for index, row in { { -8.9, 0.5, -0.5, 0.42, 2.6, 0.5 }, { -7.7, 0.42, 0.6, 0.26, 1.7, -0.7 } } do
	local trunk = Instance.new("Part")
	trunk.Shape = Enum.PartType.Cylinder
	Place(trunk, `Trunk{index}`, Vector3.new(row[4], row[5], row[4]),
		CFrame.new(row[1], row[2], row[3]) * CFrame.Angles(0, row[6], math.rad(87)), bark, Color3.fromRGB(62, 44, 31))
end

-- --- the shore ------------------------------------------------------------------

-- Cut out of a mask of our own: asked for every cell of a block, `x` and `y` -1 to 1 and `z` 0 at the
-- foot to 1 at the top. Ten teeth, six holes, and a hub that stands over the rest.
local cog = ScatterService:CreateMask("Cog", function(x: number, y: number, z: number): boolean
	local out, turn = math.sqrt(x * x + y * y), math.atan2(y, x)
	if out < 0.3 then
		return out > 0.12
	end
	local hole = math.abs(out - 0.5) < 0.12 and math.cos(turn * 6) > -0.1
	return z < 0.6 and not hole and out < (if math.cos(turn * 10) > 0 then 0.92 else 0.74)
end, 40, 10)
local CLOCKWORK: ScatterStackInput = {
	Layers = 40,
	Shade = 0.9,
	Biomes = { { Name = "Case", Noise = Enum.ShellNoise.Everywhere, Ground = Color3.fromRGB(26, 20, 14), GroundAmount = 1 } },
	Pieces = {
		{ Name = "Cogs", In = "Case", Mask = "Cog", Spacing = 0.26, Width = 1, Height = 1, Uneven = 0.35, Lean = 0,
			Root = Color3.fromRGB(70, 42, 16), Tip = Color3.fromRGB(214, 158, 70), Vary = 0.5, Shine = 0.9 },
		{ Name = "Small cogs", In = "Case", Mask = "Cog", Spacing = 0.13, Width = 1, Height = 0.5, Uneven = 0.4, Lean = 0,
			Root = Color3.fromRGB(44, 40, 38), Tip = Color3.fromRGB(150, 146, 140), Vary = 0.5, Shine = 0.9 },
	},
	Masks = { cog },
}

-- Nothing here grows, and it is the same shader.
Worn(Mound(1.9, 0.12, 9), "Shore", CFrame.new(16, 0.01, 0), Grown("ShoreStack", 1, 0.12, "Pebbles"))
for _, row in {
	{ Name = "Egg", X = 14.9, Z = 0.25, Wide = 0.42, High = 0.58, Size = 0.8, Height = 0.09, Stack = "Dragon scales" :: Stack },
	{ Name = "Urchin", X = 16, Z = 0, Wide = 0.4, High = 0.34, Size = 0.8, Height = 0.3, Stack = "Spikes" },
	{ Name = "Nestling", X = 17.1, Z = 0.25, Wide = 0.44, High = 0.42, Size = 0.8, Height = 0.07, Stack = "Feathers" },
	{ Name = "Geode", X = 15.42, Z = -0.95, Wide = 0.44, High = 0.4, Size = 0.9, Height = 0.22, Stack = "Geode" },
	{ Name = "Clockwork", X = 16.62, Z = -0.95, Wide = 0.5, High = 0.52, Size = 1, Height = 0.05, Stack = CLOCKWORK },
} do
	local egg = Round(36, 24, function(way: Vector3): Vector3
		-- The narrow end is up.
		local wide = row.Wide * (1 - 0.14 * way.Y)
		return Vector3.new(way.X * wide, way.Y * row.High, way.Z * wide)
	end)
	Worn(egg, row.Name, CFrame.new(row.X, row.High + 0.05, row.Z),
		Grown(`{row.Name}Stack`, row.Size, row.Height, row.Stack))
end

-- --- the bank -------------------------------------------------------------------

-- A larger world made of the smaller ones: hollows in a meadow, with the glade in each of them.
local field = ScatterService:Read("Meadow")
local hollows: ScatterStackInput = {
	Biomes = { { Name = "Meadow" }, { Name = "Hollows", In = "Meadow", Size = 2.4, Cover = 0.4, Edge = 0.2, Claim = 1 } },
}
table.insert(field.Biomes, ScatterService:Read(hollows).Biomes[2])
local mixed = ScatterService:Add(field, "Mushroom glade", { Name = "Small glade", In = "Hollows", Scale = 0.5 })
Worn(Mound(9, 1.6, 4), "Bank", CFrame.new(0, 0.01, -27), Grown("BankStack", 1.4, 0.34, mixed))
