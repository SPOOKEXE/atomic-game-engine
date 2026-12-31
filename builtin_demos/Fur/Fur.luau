--!strict
-- Fur, wool, spikes and leaves with no hair cards and no particles.
--
-- Every coat here is one shader, `engine.Fur` or `engine.Hedge`. It draws its part again in thin
-- layers, each a slice through a volume of tufts and strands, and stands the edges up as fins where
-- the skin turns away from the eye. A thin part in the distance needs few layers or none, so a coat
-- costs some thousand triangles near by and nothing far off.
--
--   * Pictures paint a coat. `ColorMap` colours it, and the texture `coat` says how long it grows
--     (red) and which way it lies (green and blue). Here image graphs draw both, so the leopard's
--     spots and the fox's stockings are a few nodes: open one in the Image Composer and the animal
--     changes
--   * The spikes are the same shader with few, thick strands
--   * The scarf is a tube of 768 triangles
--   * The hair, moustache and stubble of the head are strand styles, made with sliders in Studio's
--     Strand Editor
--   * The rabbit is a photograph made again: `source/rabbit.py` carves its mesh and paints its colour
--     and the way its hair lies. `libraries/FurRabbit` dresses it in one coat
--
-- Run it:
--
--     client --script builtin_demos/Fur/Fur.luau
--
-- The attribute `View` names what the camera stands before, such as `Fox` or `Scarf`.

local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local FurRabbit = (require :: any)((script :: any).FurRabbit)

-- The edges of strands are hard, so the picture is smoothed over a few frames, at its full size.
Lighting.Upscaler = Enum.Upscaler.FSR2
Lighting.UpscaleRenderScale = 1
Lighting.ClockTime = 9.5
Lighting.Brightness = 2
Lighting.Ambient = Color3.fromRGB(52, 54, 62)
Lighting.OutdoorAmbient = Color3.fromRGB(70, 74, 84)

-- What a viewer without a character sees. The client companion hands this camera to the character
-- once one exists. First of all, as meshes are made while the script sleeps and the camera does not
-- wait.
local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local eye = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
eye:SetAttribute("Name", "FurCamera")
eye:SetAttribute("FieldOfView", 40)
eye:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(-1.6, 3.6, 19.5), Vector3.new(-1.6, 1.3, 0)))
local RABBIT = CFrame.new(-12, 0, 1)
if script:GetAttribute("View") == "Rabbit" then
	local portrait, field = FurRabbit.Portrait(RABBIT)
	eye:SetAttribute("CFrame", portrait)
	eye:SetAttribute("FieldOfView", field)
else
	eye:SetAttribute("View", script:GetAttribute("View"))
end

local store = Instance.new("Folder")
store.Name = "Coats"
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

-- From black to white along the picture, or up it.
local function Slope(sheet: Sheet, up: boolean): string
	return Pattern(sheet, "gradient", if up then { start_x = 0, start_y = 0, end_x = 0, end_y = 1 } else {})
end

-- Colours for the red of `image`: "0:rrggbbff 1:rrggbbff".
local function Ramp(sheet: Sheet, image: string, stops: string): string
	return Node(sheet, "ramp", { image }, { stops = stops, interpolation = "linear", factor = "red" })
end

local function Mix(sheet: Sheet, back: string, front: string, mask: string): string
	return Node(sheet, "blend", { back, front, mask }, { mode = "normal", opacity = 1 })
end

-- Moves `image` by noise, so that no edge is a ruled line.
local function Ragged(sheet: Sheet, image: string, cells: number, pixels: number, seed: number): string
	local by = Node(
		sheet,
		"channels",
		{ Noise(sheet, cells, 3, seed), Noise(sheet, cells, 3, seed + 1) },
		{ picks = "0.r 1.r zero one" }
	)
	return Node(sheet, "warp", { image, by }, { strength = pixels, seamless = true })
end

-- Makes the graph an instance and answers the names of its pictures.
local function Publish(sheet: Sheet, name: string, colour: string, coat: string?): (string, string?)
	sheet.Graph:SetOutput("colour", colour)
	if coat then
		sheet.Graph:SetOutput("coat", coat, { Space = "linear" })
	end
	local graph = Instance.new("ImageGraph")
	graph.Name = name
	graph.InstanceKey = `fur.{name}`
	graph.Parent = store
	sheet.Graph:CommitTo(graph)
	return graph:GetImage("colour"), if coat then graph:GetImage("coat") else nil
end

-- Rosettes: the rims of cells, broken by noise, over a coat that is pale below.
local function Leopard(): (string, string?)
	local sheet = NewSheet()
	local cells = Ragged(
		sheet,
		Pattern(sheet, "voronoi", { scale = 11, feature = "f1", seed = 5, randomness = 0.75, seamless = true }),
		24, 22, 40
	)
	local ground = Ramp(sheet, Slope(sheet, true), "0:e9dcc0ff 0.3:d9b06cff 0.6:c98f3fff 1:b87a30ff")
	local spots = Ramp(sheet, cells, "0:000000ff 0.16:000000ff 0.22:ffffffff 0.4:ffffffff 0.46:000000ff 1:000000ff")
	local broken = Ramp(sheet, Noise(sheet, 26, 2, 61), "0:000000ff 0.4:000000ff 0.47:ffffffff 1:ffffffff")
	local dark = Node(sheet, "math", { spots, broken }, { operation = "multiply", channels = "rgb" })
	local heart = Ramp(sheet, cells, "0:ffffffff 0.16:ffffffff 0.24:000000ff 1:000000ff")
	local tan = Pattern(sheet, "solid", { colour = { X = 0.62, Y = 0.36, Z = 0.13, W = 1 } })
	local black = Pattern(sheet, "solid", { colour = { X = 0.07, Y = 0.045, Z = 0.03, W = 1 } })
	return Publish(sheet, "Leopard", Mix(sheet, Mix(sheet, ground, tan, heart), black, dark))
end

-- The fox: u runs from the nose to the tip of the tail. The lower three quarters of the picture go
-- round the body from the belly over the back, the rest is the legs from the hip down.
local BODY_SHARE = 0.75
local function Fox(): (string, string?)
	local sheet = NewSheet()
	local along, round = Slope(sheet, false), Slope(sheet, true)
	local red = Ramp(sheet, along, "0:1a1512ff 0.018:1a1512ff 0.03:c8621fff 0.3:c25a1cff 0.7:a94c18ff 0.9:b5561cff 0.93:f2ece2ff 1:f7f3ecff")
	local pale = Pattern(sheet, "solid", { colour = { X = 0.93, Y = 0.89, Z = 0.82, W = 1 } })
	-- White under the jaw and the chest, and less of it further back.
	local under = Ramp(sheet, round, "0:ffffffff 0.14:ffffffff 0.21:000000ff 0.54:000000ff 0.61:ffffffff 0.75:ffffffff 0.752:000000ff 1:000000ff")
	local front = Ramp(sheet, along, "0:000000ff 0.03:ffffffff 0.36:ffffffff 0.5:777777ff 0.62:000000ff 1:000000ff")
	local bib = Ragged(sheet, Node(sheet, "math", { under, front }, { operation = "multiply", channels = "rgb" }), 20, 16, 8)
	local body = Mix(sheet, red, pale, bib)
	local legs = Ramp(sheet, Ragged(sheet, along, 18, 14, 12), "0:b5561cff 0.35:b5561cff 0.55:2a1c16ff 1:17110eff")
	local isLeg = Ramp(sheet, round, "0:000000ff 0.752:000000ff 0.754:ffffffff 1:ffffffff")
	local colour = Mix(sheet, body, legs, isLeg)

	-- Short on the face, a ruff behind the cheeks, and a brush of a tail. Green above a half lies
	-- back along the body.
	local grown = Ramp(
		sheet,
		along,
		"0:030000ff 0.02:120000ff 0.12:1c0000ff 0.18:400000ff 0.25:8c0000ff 0.4:6a0000ff 0.6:580000ff 0.68:700000ff 0.8:ff0000ff 0.93:ff0000ff 1:a00000ff"
	)
	local short = Pattern(sheet, "solid", { colour = { X = 0.11, Y = 0, Z = 0, W = 1 } })
	local lie = Pattern(sheet, "solid", { colour = { X = 0, Y = 0.85, Z = 0.5, W = 1 } })
	local length = Mix(sheet, grown, short, isLeg)
	local coat = Node(sheet, "channels", { length, lie }, { picks = "0.r 1.g 1.b one" })
	return Publish(sheet, "Fox", colour, coat)
end

-- --- coats ---------------------------------------------------------------------

-- Strands as the Strand Editor writes them; docs/engine/SHELLS.md has every key.
local STYLES = {
	Long = "strand:lying=1;strands=170;density=0.8;tufts=26;clump=0.8;loose=0.35;uneven=0.55;stray=0.45;scatter=1;"
		.. "rootWidth=1.05;middleWidth=1;tipWidth=0.12;middleAt=0.6;fill=0.05;biomeSize=0.25;biomeClump=0.25;biomeLean=0.35;"
		.. "root=0.5,0.4,0.28;middle=1,1,1;tip=1.15,1.14,1.08;colourAt=0.3;shade=0.95;strandTint=0.7;tuftTint=0.6;shine=0.55;layers=28;layerCurve=0.3;fins=0",
	Moustache = "strand:strands=90;tufts=14;clump=0.45;loose=1;comb=2;stray=1;uneven=0.55;scatter=1;rootWidth=0.8;middleWidth=0.62;"
		.. "tipWidth=0.1;fill=0.12;tip=1.5,1.45,1.3;shade=0.88;strandTint=0.9;layers=40;accent=0.6;accentShare=0.3;shine=0.45",
	Stubble = "strand:strands=80;density=0.42;scatter=1;clump=0;tufts=6;patches=0.6;patchSize=0.14;comb=0.8;stray=1;uneven=0.5;fill=0;"
		.. "rootWidth=0.42;middleWidth=0.42;tipWidth=0.2;root=1,1,1;middle=0.34,0.46,0.3;tip=0.75,1.05,0.75;colourAt=0.2;shade=0.25;strandTint=0.9;layers=16;shine=0.4",
	Spikes = "strand:strands=5.5;rootWidth=1.15;middleWidth=0.8;tipWidth=0;middleAt=0.55;clump=0;tufts=1;fill=0.04;uneven=0.15;scatter=0.7;"
		.. "comb=0.55;root=0.55,0.5,0.6;middle=1,1,1;tip=2.1,1.9,1.5;colourAt=0.5;shade=0.6;strandTint=0.2;tuftTint=0;shine=0.6;layers=64",
	MoustacheLeft = "",
}
STYLES.MoustacheLeft = STYLES.Moustache .. ";combTurn=180"

local function Coat(name: string, shader: string, values: { [string]: any }, colour: string?, coat: string?, strand: string?): Material
	local material = Instance.new("Material")
	material.Name = name
	material.Shader = shader
	if colour then
		material.ColorMap = colour
	end
	material.Parent = store
	for key, value in values do
		material:SetMaterialParameter(key, value)
	end
	if coat then
		material:SetMaterialTexture("coat", coat)
	end
	if strand then
		material:SetMaterialTexture("strand", strand)
	end
	return material
end

local function Place(part: BasePart, name: string, size: Vector3, frame: CFrame, material: Material, colour: Color3?)
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.CFrame = frame
	part.Color = colour or Color3.new(1, 1, 1)
	part.MaterialInstance = material
	part.Parent = workspace
end

local function Ball(name: string, at: Vector3, radius: number, material: Material, colour: Color3?)
	local part = Instance.new("Part")
	part.Shape = Enum.PartType.Ball
	Place(part, name, Vector3.one * radius * 2, CFrame.new(at), material, colour)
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
type Ring = { At: Vector3, Wide: number, High: number, U: number }

-- A skin round a row of rings, which lie across the way from one to the next. `v` of the picture
-- goes from `low` at the bottom of a ring round to `high` there again.
local function Skin(shape: Shape, rings: { Ring }, sides: number, low: number, high: number, closed: boolean?)
	local first = #shape.Vertices
	for index, ring in rings do
		local before = rings[index - 1] or if closed then rings[#rings - 1] else ring
		local after = rings[index + 1] or if closed then rings[2] else ring
		local ahead = (after.At - before.At).Unit
		local right = ahead:Cross(if math.abs(ahead.Y) > 0.9 then Vector3.zAxis else Vector3.yAxis).Unit
		local up = right:Cross(ahead)
		for side = 0, sides do
			local turn = side / sides * math.pi * 2
			local x, y = -math.sin(turn), -math.cos(turn)
			table.insert(shape.Vertices, {
				Position = ring.At + right * x * ring.Wide + up * y * ring.High,
				Normal = (right * x * ring.High + up * y * ring.Wide).Unit,
				UV = Vector2.new(ring.U, low + (high - low) * side / sides),
			})
		end
	end
	for index = 0, #rings - 2 do
		for side = 0, sides - 1 do
			local a = first + index * (sides + 1) + side
			local b, c = a + 1, a + sides + 1
			for _, corner in { a, b, c, b, c + 1, c } do
				table.insert(shape.Indices, corner)
			end
		end
	end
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

-- --- the room ------------------------------------------------------------------

local function Block(name: string, size: Vector3, at: Vector3, colour: Color3)
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.Position = at
	part.Color = colour
	part.Parent = workspace
end

local STONE, PLINTH = Color3.fromRGB(92, 92, 96), Color3.fromRGB(58, 58, 62)
Block("Floor", Vector3.new(60, 1, 40), Vector3.new(0, -0.5, 0), STONE)
local spawn = Instance.new("SpawnLocation")
spawn.Anchored = true
spawn.Size = Vector3.new(4, 0.2, 4)
spawn.Position = Vector3.new(0, 0.1, 13)
spawn.Color = PLINTH
spawn.Parent = workspace

local RADIUS = 1.1
local function Plinth(name: string, x: number): Vector3
	Block(`{name}Plinth`, Vector3.new(2.2, 0.8, 2.2), Vector3.new(x, 0.4, 0), PLINTH)
	return Vector3.new(x, 0.8 + RADIUS + 0.15, 0)
end

local leopard = Leopard()
Ball("Leopard", Plinth("Leopard", -8), RADIUS, Coat("LeopardCoat", "engine.Fur", {
	size = RADIUS, height = 0.09, strands = 90, tufts = 12, clump = 0.45, comb = 0.6,
}, leopard))

-- Few strands, each a cone, that lean one way round.
Ball("Spikes", Plinth("Spikes", -4), RADIUS * 0.85, Coat("SpikeCoat", "engine.Fur", {
	size = RADIUS * 0.85, height = 0.5, droop = 0, wind = 0,
}, nil, nil, STYLES.Spikes), Color3.fromRGB(62, 16, 126))

Ball("Wool", Plinth("Wool", 0), RADIUS, Coat("WoolCoat", "engine.Fur", {
	size = RADIUS, height = 0.2, strands = 60, thickness = 0.95, taper = 0.35, tufts = 7, clump = 0.85,
	fill = 0.3, uneven = 0.6, tip = Vector3.new(1.6, 1.4, 1.2), root = 0.16, droop = 0.5, wind = 0.1,
}), Color3.fromRGB(74, 43, 25))

-- A scarf of grey fur round a post, two turns in one tube.
do
	Block("ScarfPlinth", Vector3.new(2.2, 0.8, 2.2), Vector3.new(4, 0.4, 0), PLINTH)
	local post = Instance.new("Part")
	post.Shape = Enum.PartType.Cylinder
	post.Name = "Post"
	post.Anchored = true
	post.Size = Vector3.new(2, 1.1, 1.1)
	post.CFrame = CFrame.new(4, 1.8, 0) * CFrame.Angles(0, 0, math.pi / 2)
	post.Color = Color3.fromRGB(44, 52, 40)
	post.Parent = workspace
	local shape: Shape = { Vertices = {}, Indices = {} }
	local rings: { Ring } = {}
	local TURNS, RINGS = 2, 48
	for index = 0, RINGS do
		local turn = index / RINGS * math.pi * 2 * TURNS
		local thin = math.min(1, math.min(index, RINGS - index) / 3 + 0.15)
		table.insert(rings, {
			At = Vector3.new(math.cos(turn) * 0.72, index / RINGS * 0.62, math.sin(turn) * 0.72),
			Wide = 0.17 * thin, High = 0.2 * thin, U = index / RINGS,
		})
	end
	Skin(shape, rings, 8, 0, 1)
	Worn(shape, "Scarf", CFrame.new(4, 1.55, 0), Coat("ScarfCoat", "engine.Fur", {
		size = 0.5, height = 0.42, strands = 42, tufts = 6, clump = 0.6, droop = 0.6, uneven = 0.6,
		tip = Vector3.new(1.6, 1.6, 1.65), root = 0.25,
	}), Color3.fromRGB(128, 130, 136))
end

-- The rabbit sits before a paper that rolls up behind it, at the left end of the row.
FurRabbit.Place(RABBIT, store)

-- The fox stands on the floor in front.
do
	local colour, coat = Fox()
	local shape: Shape = { Vertices = {}, Indices = {} }
	-- Along the spine: where, how wide, how high and which column of the picture.
	local SPINE = {
		{ -1.02, 0.98, 0.012, 0.012, 0 },
		{ -1.00, 0.98, 0.032, 0.03, 0.02 },
		{ -0.92, 0.99, 0.048, 0.045, 0.06 },
		{ -0.83, 1.01, 0.075, 0.07, 0.1 },
		{ -0.75, 1.04, 0.125, 0.115, 0.14 },
		{ -0.64, 1.05, 0.135, 0.13, 0.18 },
		{ -0.53, 0.98, 0.11, 0.13, 0.22 },
		{ -0.42, 0.86, 0.12, 0.16, 0.27 },
		{ -0.28, 0.76, 0.14, 0.2, 0.33 },
		{ -0.08, 0.72, 0.145, 0.195, 0.4 },
		{ 0.14, 0.72, 0.13, 0.165, 0.47 },
		{ 0.34, 0.73, 0.14, 0.17, 0.54 },
		{ 0.48, 0.72, 0.11, 0.13, 0.6 },
		{ 0.58, 0.68, 0.055, 0.055, 0.65 },
		{ 0.72, 0.6, 0.05, 0.05, 0.7 },
		{ 0.9, 0.5, 0.065, 0.065, 0.77 },
		{ 1.1, 0.4, 0.075, 0.075, 0.84 },
		{ 1.3, 0.34, 0.06, 0.06, 0.91 },
		{ 1.44, 0.33, 0.035, 0.035, 0.96 },
		{ 1.52, 0.34, 0.008, 0.008, 1 },
	}
	local rings: { Ring } = {}
	for _, row in SPINE do
		table.insert(rings, { At = Vector3.new(row[1], row[2], 0), Wide = row[3], High = row[4], U = row[5] })
	end
	Skin(shape, rings, 16, 0, BODY_SHARE)
	for _, leg in { { -0.36, 0.08 }, { -0.3, -0.08 }, { 0.4, 0.085 }, { 0.33, -0.085 } } do
		local x, z = leg[1], leg[2]
		local hind = x > 0
		Skin(shape, {
			{ At = Vector3.new(x, 0.72, z), Wide = 0.07, High = 0.1, U = 0.02 },
			{ At = Vector3.new(x + (if hind then -0.05 else 0), 0.5, z), Wide = 0.052, High = if hind then 0.085 else 0.062, U = 0.3 },
			{ At = Vector3.new(x + (if hind then 0.07 else 0.01), 0.3, z), Wide = 0.034, High = 0.04, U = 0.55 },
			{ At = Vector3.new(x + (if hind then 0.04 else 0), 0.09, z), Wide = 0.028, High = 0.03, U = 0.85 },
			{ At = Vector3.new(x - 0.03, 0.03, z), Wide = 0.036, High = 0.05, U = 0.93 },
			{ At = Vector3.new(x - 0.03, 0.005, z), Wide = 0.01, High = 0.02, U = 0.98 },
		}, 8, 0.78, 0.98)
	end
	for _, side in { -1, 1 } do
		Skin(shape, {
			{ At = Vector3.new(-0.66, 1.13, side * 0.075), Wide = 0.05, High = 0.03, U = 0.2 },
			{ At = Vector3.new(-0.65, 1.22, side * 0.095), Wide = 0.036, High = 0.02, U = 0.45 },
			{ At = Vector3.new(-0.64, 1.31, side * 0.105), Wide = 0.004, High = 0.004, U = 0.7 },
		}, 8, 0.8, 0.96)
	end
	local frame = CFrame.new(-1.2, 0, 4.6) * CFrame.Angles(0, math.rad(-24), 0) * CFrame.new(0, 0, 0)
	Worn(shape, "Fox", frame, Coat("FoxCoat", "engine.Fur", {
		size = 1, height = 0.17, strands = 150, tufts = 22, clump = 0.6, comb = 0.75, droop = 0.25, fill = 0.1,
	}, colour, coat))
	local dark = Coat("Eye", "", {})
	for _, side in { -1, 1 } do
		local at = frame:PointToWorldSpace(Vector3.new(-0.785, 1.075, side * 0.105))
		Ball(`Eye{side}`, at, 0.021, dark, Color3.fromRGB(14, 9, 5))
	end
end

-- A head of hair: long strands that lie along two sheets, a moustache and stubble. Each is a strand
-- style, one line that the Strand Editor of Studio shows as sliders. Select a Material and open it.
do
	local WIDE, HIGH, DEEP = 0.86, 1.1, 0.8
	-- The skin of a rounded block, `turn` radians from the face and `up` from -1 to 1.
	local function OnHead(turn: number, up: number): (Vector3, Vector3)
		local x, z = math.sin(turn), math.cos(turn)
		local ring = (1 - math.abs(up) ^ 4) ^ 0.25 / (math.abs(x) ^ 3 + math.abs(z) ^ 3) ^ (1 / 3)
		x *= ring
		z *= ring
		local out = Vector3.new(
			math.sign(x) * x * x / WIDE,
			math.sign(up) * math.abs(up) ^ 3 / HIGH * 1.33,
			math.sign(z) * z * z / DEEP
		)
		return Vector3.new(x * WIDE, up * HIGH, z * DEEP), out.Unit
	end
	-- A sheet of `columns` by `rows` quads whose places `at` answers for u and v from 0 to 1.
	local function Sheet(shape: Shape, columns: number, rows: number, flip: boolean, at: (number, number) -> (Vector3, Vector3))
		local first = #shape.Vertices
		for row = 0, rows do
			for column = 0, columns do
				local u, v = column / columns, row / rows
				local place, out = at(u, v)
				table.insert(shape.Vertices, { Position = place, Normal = out, UV = Vector2.new(u, v) })
			end
		end
		for row = 0, rows - 1 do
			for column = 0, columns - 1 do
				local a = first + row * (columns + 1) + column
				local b, c = a + 1, a + columns + 1
				local corners = if flip then { a, b, c, b, c + 1, c } else { a, c, b, b, c, c + 1 }
				for _, corner in corners do
					table.insert(shape.Indices, corner)
				end
			end
		end
	end

	local frame = CFrame.new(3.2, 1.75, 3.6) * CFrame.Angles(0, math.rad(8), 0)
	Block("HeadPlinth", Vector3.new(1.5, 0.6, 1.5), Vector3.new(3.2, 0.3, 3.6), PLINTH)

	-- Where the stubble grows, from the chin up to a ragged edge below the cheeks.
	local sheet = NewSheet()
	-- Lower below the mouth.
	local mouth = Ramp(sheet, Slope(sheet, false), "0:000000ff 0.38:000000ff 0.46:282828ff 0.54:282828ff 0.62:000000ff 1:000000ff")
	local level = Node(sheet, "math", { Slope(sheet, true), mouth }, { operation = "add", channels = "rgb" })
	local jaw = Ramp(sheet, level, "0:ffffffff 0.24:ffffffff 0.36:606060ff 0.42:000000ff 1:000000ff")
	local grown = Node(sheet, "math", { Ragged(sheet, jaw, 24, 26, 3), Ramp(sheet, Noise(sheet, 40, 2, 9), "0:606060ff 1:ffffffff") }, {
		operation = "multiply", channels = "rgb",
	})
	local lie = Pattern(sheet, "solid", { colour = { X = 0, Y = 0.5, Z = 0.2, W = 1 } })
	local pink = Mix(
		sheet,
		Pattern(sheet, "solid", { colour = { X = 0.78, Y = 0.57, Z = 0.5, W = 1 } }),
		Pattern(sheet, "solid", { colour = { X = 0.72, Y = 0.49, Z = 0.42, W = 1 } }),
		Noise(sheet, 34, 4, 21)
	)
	local colour, coat = Publish(sheet, "Stubble", pink, Node(sheet, "channels", { grown, lie }, { picks = "0.r 1.g 1.b one" }))
	local skin: Shape = { Vertices = {}, Indices = {} }
	Sheet(skin, 40, 24, true, function(u, v)
		-- Rows lie closer where the block rounds off.
		return OnHead((u - 0.5) * math.pi * 2, math.sin((v - 0.5) * math.pi))
	end)
	Worn(skin, "Head", frame, Coat("StubbleCoat", "engine.Fur", { size = 1, height = 0.055, droop = 0.3, wind = 0 }, colour, coat, STYLES.Stubble))

	-- Two sheets from the parting over the crown and down beside the face to the back.
	local hair: Shape = { Vertices = {}, Indices = {} }
	-- The curtain shows its inside beside the face, so each sheet has a second one that looks in.
	for _, face in { { -1, 1 }, { 1, 1 }, { -1, -1 }, { 1, -1 } } do
		local side, outward = face[1], face[2]
		Sheet(hair, 22, 18, side * outward < 0, function(across, v)
			-- The roll in front is as wide as the rest, so it gets its share of the strands.
			local u = across ^ 1.7
			-- The front edge sweeps from the brow back to the cheek, so the hair frames the face.
			local sweep = (1 - u) ^ 2 * math.max(0, 1 - v / 0.7) ^ 1.5
			local turn = math.rad(46 + 134 * u - 30 * sweep)
			local beside, _ = OnHead(turn, 0.1)
			local out = Vector3.new(beside.X, 0, beside.Z)
			-- In front it starts low on the brow and rolls up over the crown behind.
			local rise = math.sin(math.min(u / 0.35, 1) * math.pi / 2)
			local root = Vector3.new(0.015, HIGH * (0.84 + 0.15 * rise), DEEP * (0.9 - 1.27 * u))
			local crown = Vector3.new(out.X * 0.7, HIGH * (0.98 + 0.27 * rise), root.Z * 0.8 + out.Z * 0.2)
			local temple = out * 1.12 + Vector3.new(0, HIGH * (0.72 + 0.23 * rise), 0)
			local cheek = out * 1.13 + Vector3.new(0, HIGH * 0.1, 0)
			local ends = out * 1.02 + Vector3.new(0, HIGH * -1.12, 0)
			local function Path(t: number): Vector3
				if t < 0.55 then
					local s = t / 0.55
					local a, b, c = root:Lerp(crown, s), crown:Lerp(temple, s), temple:Lerp(cheek, s)
					return a:Lerp(b, s):Lerp(b:Lerp(c, s), s)
				end
				return cheek:Lerp(ends, (t - 0.55) / 0.45)
			end
			local place = Path(v)
			local down = Path(math.min(v + 0.02, 1)) - Path(math.max(v - 0.02, 0))
			local beside_ = Vector3.new(math.cos(turn), 0, -math.sin(turn))
			local normal = beside_:Cross(down).Unit
			if normal:Dot(out + Vector3.new(0, HIGH * (1 - v), 0)) < 0 then
				normal = -normal
			end
			local mirror = Vector3.new(side, 1, 1)
			return (place + normal * 0.01 * outward) * mirror, normal * mirror * outward
		end)
	end
	local long = Coat("HairCoat", "engine.Fur", { size = 1, height = 0.13, droop = 0, wind = 0 }, nil, nil, STYLES.Long)
	Worn(hair, "Hair", frame, long, Color3.fromRGB(146, 116, 70))

	for _, side in { -1, 1 } do
		local shape: Shape = { Vertices = {}, Indices = {} }
		local rings: { Ring } = {}
		for index = 0, 10 do
			local t = index / 10
			local place, out = OnHead(side * (0.02 + t * 0.62), -0.2 - 0.12 * math.sin(t * 2.4) + 0.1 * t * t)
			local thick = math.sin(math.min(t * 1.25 + 0.18, 1) * math.pi) ^ 0.7
			table.insert(rings, { At = place + out * 0.02, Wide = 0.03 * thick + 0.006, High = 0.055 * thick + 0.006, U = t })
		end
		Skin(shape, rings, 10, 0, 1)
		Worn(shape, if side < 0 then "MoustacheLeft" else "MoustacheRight", frame, Coat("MoustacheCoat", "engine.Fur", {
			size = 1, height = 0.09, droop = 0.35, wind = 0,
		}, nil, nil, if side < 0 then STYLES.MoustacheLeft else STYLES.Moustache), Color3.fromRGB(90, 65, 32))
	end
end

-- Leaves from noise: a hedge that closes the room, and balls clipped out of it. A stack of biomes
-- grows on the leaves: white flowers all over, and pink and lilac ones each in patches of their
-- own. Studio's Biome Editor has a slider for each of its numbers.
do
	local FLOWERS = table.concat({
		"scatter:layers=32",
		"biome=Leaves;noise=Everywhere",
		"biome=Pink;in=Leaves;size=0.9;cover=0.5;edge=0.5",
		"biome=Lilac;in=Leaves;size=0.9;cover=0.45;edge=0.4;seed=6;claim=0.7",
		"piece=White;in=Leaves;shape=Bloom;spacing=0.15;density=0.3;width=0.85;height=0.8;count=8;rows=1;leaf=0.6;"
			.. "point=0.2;cup=0.25;stem=0;head=0.8;uneven=0.4;lean=0.7;root=0.8,0.76,0.6;tip=0.9,0.88,0.82;"
			.. "heart=0.85,0.5,0.04;spots=0.2",
		"piece=Rose;in=Pink;shape=Bloom;spacing=0.19;density=0.9;width=1;height=1;count=5;rows=3;leaf=1;point=0.1;"
			.. "cup=0.5;stem=0;head=0.9;uneven=0.4;lean=0.7;root=0.45,0.04,0.14;tip=0.85,0.3,0.45;heart=0.85,0.55,0.1",
		"piece=Star;in=Lilac;shape=Bloom;spacing=0.16;density=0.9;width=1;height=0.9;count=6;rows=2;leaf=0.5;"
			.. "point=0.7;cup=0.2;stem=0;head=0.9;uneven=0.4;lean=0.7;root=0.16,0.06,0.38;tip=0.48,0.28,0.8;"
			.. "heart=0.9,0.7,0.1",
	}, "|")
	local leaves = Coat("HedgeCoat", "engine.Hedge", { size = 1.2, height = 0.24, leaves = 15 })
	local flowering = Coat("FlowerCoat", "engine.Hedge", { size = 1.2, height = 0.24, leaves = 15 })
	flowering:SetMaterialTexture("scatter", FLOWERS)
	local hedge = Instance.new("Part")
	Place(hedge, "Hedge", Vector3.new(24, 2.2, 1.2), CFrame.new(0, 1.1, -6), flowering)
	for _, x in { -13.6, 13.6 } do
		Ball(`Bush{x}`, Vector3.new(x, 1.35, -5.6), 1.35, leaves)
	end
	Ball("Clipped", Plinth("Clipped", 8), RADIUS, flowering)
end
