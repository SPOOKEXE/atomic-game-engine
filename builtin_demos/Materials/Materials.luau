--!strict
-- The Hall of Materials: an open-air stone temple at dusk where every surface
-- is authored at runtime. Warm and cool lamps light both sides of each exhibit
-- and everything moves, so the live material paths run every frame.
--
-- What it exercises:
--
-- * Procedural PBR: four stone orbs share six live EditableImage maps (colour,
--   normal, roughness, occlusion, metalness, emissive) through one shared
--   `Material` on the default deferred route, and each orb is an EditableMesh whose relief samples the same stone
--   field, so mortar stays recessed in the silhouette.
-- * Runtime shaders: a `ShaderScript` authored in Luau drives a sphere through
--   `Material.Shader`, and the same shader shows a `SurfaceCamera` view on the
--   monitor pane. A second `ShaderScript` grades the whole screen through
--   `Lighting.PostProcessShader`.
-- * A material graph: `Dissolve` compiles to one shader, and two materials of it
--   eat away two crates, each with its own colour and amount.
-- * Image Composer graphs: the galaxy triangle grows a nebula and star field
--   from noise and voronoi nodes into four PBR slots, moved by named inputs.
--   The rune tablet's graph uses every node kind, fed by a Luau-drawn
--   EditableImage and the tablet's own EditableMesh. The server's two graphs stay
--   in ServerStorage: each client gets their text once and moves graphs of its own.
-- * Point and spot lights, a computed dusk sky with atmosphere, and fog.
-- * Behind two doorways, a room of glass and metal in traced light, and a room that shows one ball
--   at four levels of detail. See `MaterialsWing`.
--
-- In Studio, the graph button on the ColorMap of the triangle's or tablet's
-- Material opens that graph in the Image Composer.
--
-- ## Run it
--
--     client --script Materials.luau

local Lighting = game:GetService("Lighting")
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local RunService = game:GetService("RunService")
local ServerStorage = game:GetService("ServerStorage")

local library = assert(script:FindFirstChild("MaterialsMotion"), "the hall's library is not mounted")
local Motion = (require :: any)(library)
library:SetAttribute("Start", workspace:GetServerTimeNow())
library.Parent = ReplicatedStorage

-- A graph the server keeps to itself, and its text for the clients to make theirs from.
local function ServerGraph(name: string, key: string, document: string): ImageGraph
	local graph = Instance.new("ImageGraph")
	graph.Name = name
	graph.InstanceKey = key
	graph.Parent = ServerStorage
	graph:SetGraphDocument(document)
	local text = Instance.new("StringValue")
	text.Name = name
	text.Value = document
	text.Parent = library
	return graph
end

-- Dusk: a low sun behind the hall, a dim sky and cool ambient so the lamps and
-- emissive graphs carry the scene.
Lighting.ClockTime = 18.9
Lighting.GeographicLatitude = 30
Lighting.Brightness = 0.9
Lighting.Ambient = Color3.fromRGB(24, 24, 34)
Lighting.OutdoorAmbient = Color3.fromRGB(36, 40, 58)

local sky = Instance.new("SkyboxCompute")
sky.Name = "Materials Sky"
sky.SunSize = 0.06
sky.Seed = 17
sky.Parent = Lighting

local atmosphere = Instance.new("AtmosphereProcedural")
atmosphere.Name = "Materials Atmosphere"
atmosphere.Density = 0.3
atmosphere.Haze = 1.0
atmosphere.Glare = 0.4
atmosphere.Samples = 12
atmosphere.Parent = Lighting

local fog = Instance.new("FogEffect")
fog.Name = "Materials Fog"
fog.Enabled = true
fog.Color = Color3.fromRGB(34, 30, 44)
fog.Start = 60
fog.End = 150
fog.Parent = Lighting

-- Camera --------------------------------------------------------------------

-- Configured before the heavy authoring below, so the demo camera companion
-- reads its pose as soon as the scene has run.
local EYE = Vector3.new(0, 8.5, 22)

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "the starter player scripts container is missing")
local camera = assert(starterPlayerScripts:FindFirstChild("DemoCamera"), "the demo camera companion is missing")
camera:SetAttribute("Name", "MaterialsCamera")
camera:SetAttribute("FieldOfView", 55)
camera:SetAttribute("CFrame", CFrame.lookAt(EYE, Vector3.new(0, 3.5, -2)))

-- The film goes there now too, as the camera script does not wait for the exhibits.
local STAGED = script:GetAttribute("Stage") ~= false and script:FindFirstChild("MaterialsWing") ~= nil
if STAGED then
	((require :: any)(script:FindFirstChild("DemoSet"))).HandTour(script, script:FindFirstChild("DemoTour"))
end

-- Runtime shaders --------------------------------------------------------

-- A `ShaderScript` is selected by its instance name. Meshes and surface panes
-- use the opaque fragment contract through `Material.Shader`. The camera uses
-- the separate tonemap contract through `Lighting.PostProcessShader`, because
-- it processes the completed view rather than one mesh draw.
local surfaceShader = Instance.new("ShaderScript")
surfaceShader.Name = "ExampleSurface"
surfaceShader.Source = [[
#version 450

layout(location = 1) in vec4 inColour;
layout(location = 3) in vec4 inSurfacePosition;
layout(location = 0) out vec4 outColour;

layout(set = 2, binding = 0) uniform sampler2D shadowMap;
layout(set = 2, binding = 1) uniform sampler2D surfaceMap;
layout(set = 2, binding = 2) uniform sampler2D colourMap;
layout(set = 2, binding = 3) uniform sampler2D beamMap;
layout(set = 2, binding = 4) uniform sampler2D normalMap;
layout(set = 2, binding = 5) uniform sampler2D roughnessMap;
layout(set = 2, binding = 6) uniform sampler2D occlusionMap;
layout(set = 2, binding = 7) uniform sampler2D emissiveMap;
layout(set = 2, binding = 8) uniform sampler2D heightMap;
layout(set = 2, binding = 9) uniform sampler2D metalnessMap;

layout(set = 3, binding = 0) uniform Lighting {
	vec4 Direction;
	vec4 Ambient;
	vec4 Direct;
	vec4 Flags;
} lighting;

layout(set = 3, binding = 1) uniform Lights {
	vec4 LightRows[49];
} lights;

layout(set = 3, binding = 2) uniform Beams {
	vec4 BeamRows[41];
} beams;

void main() {
	vec3 colour = inColour.rgb;
	if (lighting.Flags.z > 0.5) {
		vec3 projected = inSurfacePosition.xyz / max(inSurfacePosition.w, 0.000001);
		vec2 uv = vec2(projected.x * 0.5 + 0.5, 0.5 - projected.y * 0.5);
		vec3 image = texture(surfaceMap, uv).rgb;
		colour = mix(image, vec3(image.r * 1.15, image.g * 0.82, image.b * 1.25), 0.55);
	} else {
		float bands = step(0.5, fract(gl_FragCoord.y * 0.08));
		colour *= mix(vec3(0.55, 0.85, 1.25), vec3(1.2, 0.65, 0.95), bands);
	}
	outColour = vec4(colour, max(inColour.a, lighting.Flags.w));
}
]]
surfaceShader.Parent = workspace

local postShader = Instance.new("ShaderScript")
postShader.Name = "ExamplePost"
postShader.Source = [[
#version 450

layout(location = 0) in vec2 inUv;
layout(location = 0) out vec4 outColour;
layout(set = 2, binding = 0) uniform sampler2D colourImage;

void main() {
	vec4 source = texture(colourImage, inUv);
	float vignette = 1.0 - smoothstep(0.45, 0.95, distance(inUv, vec2(0.5)));
	vec3 graded = vec3(source.r * 1.08, source.g * 0.96, source.b * 1.1) * vignette;
	outColour = vec4(pow(max(graded, vec3(0.0)), vec3(1.0 / 2.2)), source.a);
}
]]
postShader.Parent = workspace
Lighting.PostProcessShader = postShader.Name

-- The hall --------------------------------------------------------------

-- Clear of a baseplate's top face at y = 0: coplanar surfaces resolve to
-- whichever one the draw order favours. `scripts/demos/zfight-scan.sh` holds
-- the control for that.
local GROUND_LIFT = 0.01
local STONE = Color3.fromRGB(74, 68, 62)
local DARK_STONE = Color3.fromRGB(40, 37, 36)

local function Block(name: string, size: Vector3, at: Vector3, colour: Color3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Anchored = true
	part.Size = size
	part.Position = at
	part.Color = colour
	part.Parent = workspace
	return part
end

Block("HallFloor", Vector3.new(120, 1, 100), Vector3.new(0, -0.5 + GROUND_LIFT, -20), DARK_STONE)
-- The dais rises from inside the floor, so only its top and sides show.
local DAIS_TOP = 1
Block("Dais", Vector3.new(36, DAIS_TOP, 9), Vector3.new(0, DAIS_TOP / 2, -8), STONE)
Block("BackWall", Vector3.new(40, 6, 1), Vector3.new(0, 3, -13), STONE)
Block("WallCap", Vector3.new(41, 0.6, 1.6), Vector3.new(0, 6.3, -13), DARK_STONE)

-- Columns line the back wall and both sides, open to the sky.
local function Column(name: string, x: number, z: number)
	local shaft = Instance.new("MeshPart")
	shaft.Name = name
	shaft.Anchored = true
	shaft.MeshId = "engine.Cylinder"
	shaft.Size = Vector3.new(1.3, 10, 1.3)
	shaft.Position = Vector3.new(x, 5 + GROUND_LIFT, z)
	shaft.Color = Color3.fromRGB(96, 88, 78)
	shaft.Parent = workspace
	Block(`{name}Base`, Vector3.new(1.9, 0.5, 1.9), Vector3.new(x, 0.25 + GROUND_LIFT, z), STONE)
	Block(`{name}Capital`, Vector3.new(1.9, 0.5, 1.9), Vector3.new(x, 10.25, z), STONE)
end
for index, x in { -18, -6, 6, 18 } do
	Column(`BackColumn{index}`, x, -12)
end
for index, z in { -4, 4 } do
	Column(`LeftColumn{index}`, -20, z)
	Column(`RightColumn{index}`, 20, z)
end

-- Procedural PBR stone orbs --------------------------------------------------

-- Six 256-square RGBA maps use 1.5 MiB. That keeps each chipped face legible
-- while the relief mesh changes the silhouette.
local IMAGE_SIZE = 256

type PbrMaps = {
	Colour: EditableImage,
	Normal: EditableImage,
	Roughness: EditableImage,
	Occlusion: EditableImage,
	Metalness: EditableImage,
	Emissive: EditableImage,
}

local function NewImage(name: string): EditableImage
	local image = Instance.new("EditableImage")
	image.Name = name
	image.Parent = ReplicatedStorage
	assert(image:Resize(IMAGE_SIZE, IMAGE_SIZE), `{name} size was refused`)
	return image
end

local COURSES = 14
local BLOCKS_PER_COURSE = 13

local function HashStone(column: number, course: number): number
	local value = math.sin(column * 127.1 + course * 311.7) * 43758.5453
	return value - math.floor(value)
end

local function GrainAt(x: number, y: number): number
	local value = math.sin(x * 12.9898 + y * 78.233) * 43758.5453
	return value - math.floor(value)
end

-- Height of the masonry at a UV: low mortar between chipped, uneven blocks.
local function StoneHeight(u: number, v: number): number
	local course = math.min(math.floor(v * COURSES), COURSES - 1)
	local shifted = u * BLOCKS_PER_COURSE + (course % 2) * 0.5
	local column = math.floor(shifted) % BLOCKS_PER_COURSE
	local faceU = shifted % 1
	local faceV = (v * COURSES) % 1
	local seed = HashStone(column, course)
	local sideChip = 0.040 + math.abs(math.sin(faceV * math.pi * (1.5 + seed * 3.0))) * 0.014
	local courseChip = 0.052 + math.abs(math.sin(faceU * math.pi * (1.0 + seed * 3.0))) * 0.016
	if faceU < sideChip or faceU > 1.0 - sideChip or faceV < courseChip or faceV > 1.0 - courseChip then
		return 0.06
	end
	local broad = math.sin(faceU * math.pi * (1.2 + seed * 1.5) + faceV * math.pi * (1.5 - seed))
	local chip = math.sin(faceU * math.pi * (5.0 + seed * 5.0) + faceV * math.pi * (4.0 + seed * 4.0))
	local fracture = math.sin(faceU * math.pi * 13.0 - faceV * math.pi * 11.0 + seed * 27.0)
	return math.clamp(0.50 + broad * 0.10 + chip * 0.060 + fracture * 0.025 + (seed - 0.5) * 0.12, 0, 1)
end

-- Paints all six maps from the stone field in one pass.
local function PaintMaps(): PbrMaps
	local maps: PbrMaps = {
		Colour = NewImage("PbrDemo_Colour"),
		Normal = NewImage("PbrDemo_Normal"),
		Roughness = NewImage("PbrDemo_Roughness"),
		Occlusion = NewImage("PbrDemo_Occlusion"),
		Metalness = NewImage("PbrDemo_Metalness"),
		Emissive = NewImage("PbrDemo_Emissive"),
	}
	local images: { [string]: EditableImage } = {
		Colour = maps.Colour,
		Normal = maps.Normal,
		Roughness = maps.Roughness,
		Occlusion = maps.Occlusion,
		Metalness = maps.Metalness,
		Emissive = maps.Emissive,
	}

	local pixels: { [string]: buffer } = {}
	for name in images do
		pixels[name] = buffer.create(IMAGE_SIZE * IMAGE_SIZE * 4)
	end
	local function put(target: buffer, offset: number, red: number, green: number, blue: number)
		buffer.writeu8(target, offset, math.floor(math.clamp(red, 0, 255)))
		buffer.writeu8(target, offset + 1, math.floor(math.clamp(green, 0, 255)))
		buffer.writeu8(target, offset + 2, math.floor(math.clamp(blue, 0, 255)))
		buffer.writeu8(target, offset + 3, 255)
	end
	for y = 0, IMAGE_SIZE - 1 do
		for x = 0, IMAGE_SIZE - 1 do
			local u = x / (IMAGE_SIZE - 1)
			local v = y / (IMAGE_SIZE - 1)
			local rock = StoneHeight(u, v)
			local grain = GrainAt(x, y) - 0.5
			local left = StoneHeight((u - 1 / IMAGE_SIZE + 1) % 1, v)
			local up = StoneHeight(u, math.max(v - 1 / IMAGE_SIZE, 0))
			local offset = (y * IMAGE_SIZE + x) * 4
			put(
				pixels.Colour,
				offset,
				16 + rock * 62 + grain * 24,
				15 + rock * 58 + grain * 20,
				13 + rock * 52 + grain * 16
			)
			put(
				pixels.Normal,
				offset,
				128 + (rock - left) * 300 + grain * 20,
				128 + (rock - up) * 300 + grain * 20,
				255
			)
			local roughness = 135 + (1 - rock) * 95 + grain * 32
			put(pixels.Roughness, offset, roughness, roughness, roughness)
			local occlusion = 125 + rock * 130
			put(pixels.Occlusion, offset, occlusion, occlusion, occlusion)
			put(pixels.Metalness, offset, 0, 0, 0)
			put(pixels.Emissive, offset, 0, 0, 0)
		end
	end
	for name, image in images do
		assert(image:FromBuffer(pixels[name]), `{name} buffer was refused`)
	end
	return maps
end

local maps = PaintMaps()

-- One Material for all four orbs. It names no shader, so they draw on the
-- default deferred route.
local stoneMaterial = Instance.new("Material")
stoneMaterial.Name = "StoneMaterial"
stoneMaterial.ColorMap = maps.Colour.ContentId
stoneMaterial.NormalMap = maps.Normal.ContentId
stoneMaterial.RoughnessMap = maps.Roughness.ContentId
stoneMaterial.OcclusionMap = maps.Occlusion.ContentId
stoneMaterial.MetalnessMap = maps.Metalness.ContentId
stoneMaterial.EmissiveMap = maps.Emissive.ContentId
stoneMaterial.Parent = ReplicatedStorage

local ORB_SIZE = 3.4
local PEDESTAL_HEIGHT = 0.8
local ORB_Y = GROUND_LIFT + PEDESTAL_HEIGHT + ORB_SIZE / 2
local FRONT_ROW = 3

-- One stone orb on a pedestal: a relief sphere mesh wearing the shared Material.
local function StoneOrb(name: string, x: number): MeshPart
	local mesh = Instance.new("EditableMesh")
	mesh.Name = `{name}_ReliefMesh`
	mesh.Parent = ReplicatedStorage
	local vertices = {}
	local indices = {}
	local rings = 84
	local segments = 112
	for ring = 0, rings do
		local v = ring / rings
		local theta = v * math.pi
		for segment = 0, segments do
			local u = segment / segments
			local phi = u * math.pi * 2
			local direction =
				Vector3.new(math.sin(theta) * math.cos(phi), math.cos(theta), math.sin(theta) * math.sin(phi))
			local radius = 2.75 + (StoneHeight(u, v) - 0.5) * 0.24
			table.insert(vertices, { Position = direction * radius, Normal = direction, UV = Vector2.new(u, v) })
		end
	end
	for ring = 0, rings - 1 do
		for segment = 0, segments - 1 do
			local a = ring * (segments + 1) + segment
			local b = a + 1
			local c = a + segments + 1
			table.insert(indices, a)
			table.insert(indices, b)
			table.insert(indices, c)
			table.insert(indices, b)
			table.insert(indices, c + 1)
			table.insert(indices, c)
		end
	end
	assert(mesh:SetGeometry(vertices, indices), `{name} relief mesh was refused`)

	Block(
		`{name}Pedestal`,
		Vector3.new(2.6, PEDESTAL_HEIGHT, 2.6),
		Vector3.new(x, GROUND_LIFT + PEDESTAL_HEIGHT / 2, FRONT_ROW),
		STONE
	)
	local part = Instance.new("MeshPart")
	part.Name = name
	part.Anchored = true
	part.MeshId = mesh.ContentId
	part.Size = Vector3.new(ORB_SIZE, ORB_SIZE, ORB_SIZE)
	part.Position = Vector3.new(x, ORB_Y, FRONT_ROW)
	part.Color = Color3.new(1, 1, 1)
	part.MaterialInstance = stoneMaterial
	part.EmissiveTint = Color3.new(1, 1, 1)
	part.EmissiveStrength = 2.2
	part.Parent = workspace
	return part
end

local orbs: { MeshPart } = {
	StoneOrb("CoolStonePbr", -12),
	StoneOrb("DefaultPbr", -6),
	StoneOrb("WarmStonePbr", 6),
	StoneOrb("FillStonePbr", 12),
}

-- Shader exhibits -----------------------------------------------------------

-- The shader sphere stands in the middle of the orb row.
local SHADER_MESH_SIZE = 2.8
Block(
	"ShaderMeshPedestal",
	Vector3.new(2.2, PEDESTAL_HEIGHT, 2.2),
	Vector3.new(0, GROUND_LIFT + PEDESTAL_HEIGHT / 2, FRONT_ROW),
	STONE
)
local shaderMeshY = GROUND_LIFT + PEDESTAL_HEIGHT + SHADER_MESH_SIZE / 2 + 0.2
local shaderMesh = Instance.new("MeshPart")
shaderMesh.Name = "ShaderMesh"
shaderMesh.Anchored = true
shaderMesh.MeshId = "engine.Sphere"
shaderMesh.Size = Vector3.new(SHADER_MESH_SIZE, SHADER_MESH_SIZE, SHADER_MESH_SIZE)
shaderMesh.CFrame = CFrame.new(0, shaderMeshY, FRONT_ROW)
shaderMesh.Color = Color3.new(0.85, 0.9, 1.0)
shaderMesh.Parent = workspace

local meshMaterial = Instance.new("Material")
meshMaterial.Name = "ShaderMaterial"
meshMaterial.Shader = surfaceShader.Name
meshMaterial.Parent = shaderMesh

-- One material graph and two materials of it. Studio's Material Graph panel opens
-- it as nodes; `#@ x y` is where each stands. Both materials draw with the graph's
-- own shader and keep their own values, and `GLOW` adds the lit rim to one of them.
local dissolve = Instance.new("MaterialGraph")
dissolve.Name = "Dissolve"
dissolve.Source = [[
parameter float amount = 0.4    #@ 0 220
parameter vec3 edge = 1, 0.45, 0.1    #@ 0 330
keyword GLOW
base default
function float Band float x float at float width    #@ 0 0
node inner = smoothstep at (add at width) x    #@ 200 0; 200 90
return sub 1 inner    #@ 400 0
node grain = noise position 6    #@ 200 0
node fine = noise position 22    #@ 200 110
node field = mix grain fine 0.3    #@ 400 0
node rim = call Band field amount 0.07    #@ 600 110
output Albedo = mix base.Albedo edge rim    #@ 820 0
output@GLOW Emissive = mul edge (mul rim 6)    #@ 820 110; 620 260
output Roughness = mix base.Roughness 1 rim    #@ 820 220
discard step amount field    #@ 820 330
]]
dissolve.Parent = workspace

local dissolving: { Material } = {}
for index, look in
	{
		{ Name = "Ember", Keywords = "GLOW", Edge = { 1, 0.35, 0.06 }, Colour = Color3.fromRGB(92, 66, 48) },
		{ Name = "Frost", Keywords = "", Edge = { 0.55, 0.85, 1 }, Colour = Color3.fromRGB(70, 96, 120) },
	}
do
	local x = if index == 1 then -3 else 3
	Block(`{look.Name}Pedestal`, Vector3.new(1.8, 0.6, 1.8), Vector3.new(x, 0.3 + GROUND_LIFT, 8), DARK_STONE)
	local crate = Instance.new("Part")
	crate.Name = `{look.Name}Crate`
	crate.Anchored = true
	crate.Size = Vector3.new(1.5, 1.5, 1.5)
	crate.CFrame = CFrame.new(x, 1.6, 8) * CFrame.Angles(0, 0.6, 0)
	crate.Color = look.Colour
	crate.Parent = workspace
	local material = Instance.new("Material")
	material.Name = look.Name
	material.Shader = dissolve.Name
	material.Keywords = look.Keywords
	material:SetMaterialParameter("edge", Vector3.new(look.Edge[1], look.Edge[2], look.Edge[3]))
	material.Parent = crate
	table.insert(dissolving, material)
end

-- The monitor pane on the right of the dais turns its front face to the
-- visitor, so its surface camera shows the hall as seen from the exhibit.
local panePosition = Vector3.new(10, DAIS_TOP + 3.2, -8)
local pane = Instance.new("Part")
pane.Name = "ShaderSurface"
pane.Anchored = true
pane.Size = Vector3.new(7, 4.4, 0.3)
pane.CFrame = CFrame.lookAt(panePosition, Vector3.new(EYE.X, panePosition.Y, EYE.Z))
pane.Parent = workspace
Block("ShaderSurfaceStand", Vector3.new(1, 1.2, 0.6), Vector3.new(10, DAIS_TOP + 0.6, -8), DARK_STONE)

local paneMaterial = Instance.new("Material")
paneMaterial.Name = "SurfaceMaterial"
paneMaterial.Shader = surfaceShader.Name
paneMaterial.Parent = pane

local surfaceCamera = Instance.new("SurfaceCamera")
surfaceCamera.Name = "ShaderSurfaceCamera"
surfaceCamera.SurfaceSize = Vector3.new(1024, 640, 0)
surfaceCamera.Face = Enum.NormalId.Front
surfaceCamera.Parent = pane

-- Galaxy triangle -----------------------------------------------------------

-- The graph below is the same document the Studio Image Composer edits. Warped
-- fractal noise ramped through navy, violet and cyan makes the nebula, a second
-- warped layer screens in magenta and green glow, a dust layer darkens it, and
-- two voronoi star fields (fine dust and large bloomed stars) are screened on
-- top. Four outputs feed the triangle's PBR slots: colour, emissive, a normal
-- map from the dust and stars, and a roughness map that makes the stars glossy.
--
-- Movement comes from named graph inputs, not from new pixels in Luau: the
-- renderer re-evaluates only the nodes `spin`, `glowspin`, `swirl` and
-- `twinkle` reach, on the GPU.
--
-- 512 square, 37 nodes. Inputs: swirl (warp strength in pixels), spin and
-- glowspin (degrees for the two cloud layers), twinkle (star mask floor).
local GALAXY = [==[{"version":2,"nodes":[{"id":"cloud","kind":"image.noise","inputs":[],"position":[0,0],"properties":{"width":512,"height":512,"type":"gradient","scale":2.5,"octaves":7,"lacunarity":2,"gain":0.55,"seed":1}},{"id":"flowx","kind":"image.noise","inputs":[],"position":[0,150],"properties":{"width":512,"height":512,"type":"value","scale":1.5,"octaves":3,"lacunarity":2,"gain":0.5,"seed":11}},{"id":"flowy","kind":"image.noise","inputs":[],"position":[0,300],"properties":{"width":512,"height":512,"type":"value","scale":1.5,"octaves":3,"lacunarity":2,"gain":0.5,"seed":12}},{"id":"flow","kind":"image.channels","inputs":["flowx","flowy"],"position":[240,0],"properties":{"picks":["0.r","1.r","zero","one"]}},{"id":"spun","kind":"image.transform","inputs":["cloud"],"position":[240,150],"properties":{"width":512,"height":512,"translate_x":0,"translate_y":0,"scale_x":1.5,"scale_y":1.5,"degrees":0,"pivot_x":256,"pivot_y":256,"filter":"bilinear"}},{"id":"swirl","kind":"image.warp","inputs":["spun","flow"],"position":[480,0],"properties":{"strength":160,"filter":"bilinear"}},{"id":"spread","kind":"image.levels","inputs":["swirl"],"position":[720,0],"properties":{"input_minimum":0.28,"input_maximum":0.72,"output_minimum":0,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"nebula","kind":"image.ramp","inputs":["spread"],"position":[960,0],"properties":{"factor":"luminance","interpolation":"smooth","stops":[{"position":0,"colour":[3,3,15,255]},{"position":0.32,"colour":[11,10,46,255]},{"position":0.48,"colour":[42,22,112,255]},{"position":0.6,"colour":[75,56,200,255]},{"position":0.72,"colour":[63,123,224,255]},{"position":0.86,"colour":[127,208,255,255]},{"position":1,"colour":[232,244,255,255]}]}},{"id":"glowsrc","kind":"image.noise","inputs":[],"position":[0,450],"properties":{"width":512,"height":512,"type":"gradient","scale":1.8,"octaves":5,"lacunarity":2,"gain":0.5,"seed":21}},{"id":"glowspun","kind":"image.transform","inputs":["glowsrc"],"position":[240,300],"properties":{"width":512,"height":512,"translate_x":0,"translate_y":0,"scale_x":1.5,"scale_y":1.5,"degrees":0,"pivot_x":256,"pivot_y":256,"filter":"bilinear"}},{"id":"glowwarp","kind":"image.warp","inputs":["glowspun","flow"],"position":[480,150],"properties":{"strength":120,"filter":"bilinear"}},{"id":"glowspread","kind":"image.levels","inputs":["glowwarp"],"position":[720,150],"properties":{"input_minimum":0.3,"input_maximum":0.7,"output_minimum":0,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"glow","kind":"image.ramp","inputs":["glowspread"],"position":[960,150],"properties":{"factor":"luminance","interpolation":"smooth","stops":[{"position":0,"colour":[0,0,0,255]},{"position":0.5,"colour":[0,0,0,255]},{"position":0.66,"colour":[106,26,138,255]},{"position":0.8,"colour":[192,64,192,255]},{"position":0.9,"colour":[48,192,112,255]},{"position":1,"colour":[160,255,176,255]}]}},{"id":"colour","kind":"image.blend","inputs":["nebula","glow"],"position":[1200,0],"properties":{"opacity":0.6,"mode":"screen"}},{"id":"dustn","kind":"image.noise","inputs":[],"position":[0,600],"properties":{"width":512,"height":512,"type":"gradient","scale":6,"octaves":6,"lacunarity":2,"gain":0.5,"seed":31}},{"id":"dust","kind":"image.levels","inputs":["dustn"],"position":[240,450],"properties":{"input_minimum":0.25,"input_maximum":0.75,"output_minimum":0.35,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"dusty","kind":"image.blend","inputs":["colour","dust"],"position":[1440,0],"properties":{"opacity":1,"mode":"multiply"}},{"id":"fine","kind":"image.voronoi","inputs":[],"position":[0,750],"properties":{"width":512,"height":512,"scale":70,"randomness":1,"feature":"f1","seed":3}},{"id":"finedot","kind":"image.levels","inputs":["fine"],"position":[240,600],"properties":{"input_minimum":0,"input_maximum":0.12,"output_minimum":1,"output_maximum":0,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"finecell","kind":"image.voronoi","inputs":[],"position":[0,900],"properties":{"width":512,"height":512,"scale":70,"randomness":1,"feature":"cell","seed":3}},{"id":"finemask","kind":"image.levels","inputs":["finecell"],"position":[240,750],"properties":{"input_minimum":0.55,"input_maximum":1,"output_minimum":0,"output_maximum":1,"gamma":0.6,"clamp":true,"channels":"rgb"}},{"id":"finestars","kind":"image.math","inputs":["finedot","finemask"],"position":[480,300],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"big","kind":"image.voronoi","inputs":[],"position":[0,1050],"properties":{"width":512,"height":512,"scale":12,"randomness":1,"feature":"f1","seed":9}},{"id":"bigdot","kind":"image.levels","inputs":["big"],"position":[240,900],"properties":{"input_minimum":0,"input_maximum":0.09,"output_minimum":1,"output_maximum":0,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"bigcell","kind":"image.voronoi","inputs":[],"position":[0,1200],"properties":{"width":512,"height":512,"scale":12,"randomness":1,"feature":"cell","seed":9}},{"id":"bigmask","kind":"image.levels","inputs":["bigcell"],"position":[240,1050],"properties":{"input_minimum":0.6,"input_maximum":1,"output_minimum":0,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"bigstars","kind":"image.math","inputs":["bigdot","bigmask"],"position":[480,450],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"halo","kind":"image.blur","inputs":["bigstars"],"position":[720,300],"properties":{"radius":10}},{"id":"bloom","kind":"image.levels","inputs":["halo"],"position":[960,300],"properties":{"input_minimum":0,"input_maximum":0.35,"output_minimum":0,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"stars1","kind":"image.math","inputs":["finestars","bigstars"],"position":[720,450],"properties":{"operation":"add","value":[1,1,1,1],"channels":"rgb"}},{"id":"stars","kind":"image.math","inputs":["stars1","bloom"],"position":[1200,150],"properties":{"operation":"add","value":[1,1,1,1],"channels":"rgb"}},{"id":"galaxy","kind":"image.blend","inputs":["dusty","stars"],"position":[1680,0],"properties":{"opacity":1,"mode":"screen"}},{"id":"emit","kind":"image.levels","inputs":["galaxy"],"position":[1920,0],"properties":{"input_minimum":0.1,"input_maximum":1,"output_minimum":0,"output_maximum":1,"gamma":0.8,"clamp":true,"channels":"rgb"}},{"id":"bumps","kind":"image.math","inputs":["dustn","stars"],"position":[1440,150],"properties":{"operation":"maximum","value":[1,1,1,1],"channels":"rgb"}},{"id":"normal","kind":"image.normal","inputs":["bumps"],"position":[1680,150],"properties":{"strength":2,"height":"red","flip_y":false}},{"id":"rough","kind":"image.levels","inputs":["stars"],"position":[1440,300],"properties":{"input_minimum":0,"input_maximum":1,"output_minimum":0.85,"output_maximum":0.25,"gamma":1,"clamp":true,"channels":"rgb"}}],"outputs":[{"name":"ColorMap","node":"galaxy","space":"srgb"},{"name":"EmissiveMap","node":"emit","space":"srgb"},{"name":"NormalMap","node":"normal","space":"linear"},{"name":"RoughnessMap","node":"rough","space":"linear"}],"parameters":[{"name":"swirl","type":"number","default":160},{"name":"spin","type":"number","default":45},{"name":"glowspin","type":"number","default":0},{"name":"twinkle","type":"number","default":0.55}],"bindings":[{"node":"swirl","property":"strength","input":"swirl"},{"node":"spun","property":"degrees","input":"spin"},{"node":"glowspun","property":"degrees","input":"glowspin"},{"node":"finemask","property":"input_minimum","input":"twinkle"}]}]==]

local galaxyGraph = ServerGraph("Galaxy", "galaxy", GALAXY)

-- An upright triangle with a front and a back face. UVs put the base along
-- the bottom of the image and the apex at its top centre.
local SIDE = 10
local HEIGHT = SIDE * math.sqrt(3) / 2
local triangleMesh = Instance.new("EditableMesh")
triangleMesh.Parent = ReplicatedStorage
local corners: { { Position: Vector3, UV: Vector2 } } = {
	{ Position = Vector3.new(-SIDE / 2, 0, 0), UV = Vector2.new(0, 1) },
	{ Position = Vector3.new(SIDE / 2, 0, 0), UV = Vector2.new(1, 1) },
	{ Position = Vector3.new(0, HEIGHT, 0), UV = Vector2.new(0.5, 0) },
}
-- Each face has its own corners so its normal faces the viewer on that side.
for _, facing in { 1, -1 } do
	local ids = {}
	for index, corner in corners do
		local id = triangleMesh:AddVertex(corner.Position)
		assert(id, "AddVertex refused a triangle corner")
		triangleMesh:SetVertexUV(id, corner.UV)
		triangleMesh:SetVertexNormal(id, Vector3.new(0, 0, facing))
		ids[index] = id :: number
	end
	if facing > 0 then
		triangleMesh:AddTriangle(ids[1], ids[2], ids[3])
	else
		triangleMesh:AddTriangle(ids[2], ids[1], ids[3])
	end
end

-- The part centres its mesh, so the centre sits half a height up plus a gap.
local TRIANGLE_AT = Vector3.new(0, DAIS_TOP + HEIGHT / 2 + 0.5, -9)
local triangle = Instance.new("MeshPart")
triangle.Name = "GalaxyTriangle"
triangle.Anchored = true
triangle.Size = Vector3.new(SIDE, HEIGHT, 0.05)
triangle.CFrame = CFrame.new(TRIANGLE_AT)
triangle.MeshId = triangleMesh.ContentId
-- Emission is off until it has a strength; the map then lights the nebula itself.
triangle.EmissiveStrength = 1.5
triangle.Parent = workspace

local galaxyMaterial = Instance.new("Material")
galaxyMaterial.Name = "GalaxyMaterial"
galaxyMaterial.ColorMap = galaxyGraph:GetImage("ColorMap")
galaxyMaterial.EmissiveMap = galaxyGraph:GetImage("EmissiveMap")
galaxyMaterial.NormalMap = galaxyGraph:GetImage("NormalMap")
galaxyMaterial.RoughnessMap = galaxyGraph:GetImage("RoughnessMap")
galaxyMaterial.Parent = triangle

-- Rune tablet ---------------------------------------------------------------

-- The rune tablet's graph uses every node kind the composer has: if a node
-- breaks, a part of this picture breaks with it.
--
-- * The rune is drawn in Luau into an EditableImage, read by `image.source`,
--   scaled by `image.resize`, mirrored by `image.flip` and merged with
--   `image.math` (maximum) into a symmetric glyph. `image.crop` cuts its
--   centre and `image.transform` turns that centre on the `spin` input.
-- * The glow is `image.blur` over the glyph, shaped by `image.levels` (its
--   ceiling is the `pulse` input) and coloured by `image.lookup` into a fire
--   palette made from `image.gradient` and `image.ramp`, read through an
--   `image.channels` vector.
-- * The stone is `image.noise` bent by `image.warp`, split by `image.voronoi`
--   cracks and rippled by `image.wave` rings (phase is the `ripple` input),
--   lit from the centre by a radial gradient through `image.invert`, tinted by
--   `image.solid` through `image.blend`.
-- * The mesh feeds three nodes: `image.mesh_attribute` reads a per-vertex wear
--   value that darkens the rim, `image.mesh_capsules` cuts scratches placed
--   on the tablet's surface, and `image.mesh_map` writes where each pixel lies
--   on it. `image.project` lays a damp stain over that surface, turned 20
--   degrees, and `image.curves` decides how dark the damp is.
-- * `image.reduce` shrinks the glow by three mip levels in linear light, which spreads
--   a soft halo round the glyph when it is stretched back over the emission.
-- * `image.normal` turns the combined height, minus the carved glyph, into
--   the normal map, and `image.normal_blend` lays the stone's own grain on it.

-- The rune: a ring, a cross of strokes and a small inner ring, white on black.
local rune = Instance.new("EditableImage")
rune.Name = "Rune"
rune.Parent = workspace
assert(rune:Resize(128, 128), "the rune image size was refused")
local WHITE = Color3.new(1, 1, 1)
local BLACK = Color3.new(0, 0, 0)
rune:DrawRectangle(Vector2.new(0, 0), Vector2.new(128, 128), BLACK)
rune:DrawCircle(Vector2.new(64, 64), 58, WHITE)
rune:DrawCircle(Vector2.new(64, 64), 53, BLACK)
rune:DrawCircle(Vector2.new(64, 64), 22, WHITE)
rune:DrawCircle(Vector2.new(64, 64), 18, BLACK)
for offset = -1, 1 do
	rune:DrawLine(Vector2.new(64 + offset, 12), Vector2.new(64 + offset, 116), WHITE)
	rune:DrawLine(Vector2.new(24, 40 + offset), Vector2.new(64, 64 + offset), WHITE)
	rune:DrawLine(Vector2.new(24, 88 + offset), Vector2.new(64, 64 + offset), WHITE)
	rune:DrawLine(Vector2.new(30 + offset, 30), Vector2.new(46 + offset, 98), WHITE)
end

-- The tablet: a flat grid in x and y, its UVs over the whole image. Each
-- vertex's attribute channel 0 holds wear, rising sharply towards the rim.
local HALF = 2.5
local STEPS = 16
local tabletMesh = Instance.new("EditableMesh")
tabletMesh.Parent = ReplicatedStorage
local grid = {}
for row = 0, STEPS do
	grid[row] = {}
	for column = 0, STEPS do
		local u, v = column / STEPS, row / STEPS
		local x, y = -HALF + u * HALF * 2, HALF - v * HALF * 2
		local id = tabletMesh:AddVertex(Vector3.new(x, y, 0)) :: number
		tabletMesh:SetVertexUV(id, Vector2.new(u, v))
		tabletMesh:SetVertexNormal(id, Vector3.new(0, 0, 1))
		local rim = math.max(math.abs(x), math.abs(y)) / HALF
		tabletMesh:SetVertexAttribute(id, 0, { rim ^ 4 })
		grid[row][column] = id
	end
end
for row = 0, STEPS - 1 do
	for column = 0, STEPS - 1 do
		local a, b = grid[row][column], grid[row][column + 1]
		local c, d = grid[row + 1][column + 1], grid[row + 1][column]
		tabletMesh:AddTriangle(a, d, c)
		tabletMesh:AddTriangle(a, c, b)
	end
end

-- 256 square, 54 nodes, all 27 kinds. `@RUNE@` and `@MESH@` name this
-- world's rune image and tablet mesh, filled in below.
local RUNE_TABLET = [==[{"version":2,"nodes":[{"id":"rune","kind":"image.source","inputs":[],"position":[0,0],"properties":{"path":"@RUNE@","interpretation":"colour"}},{"id":"runeBig","kind":"image.resize","inputs":["rune"],"position":[240,0],"properties":{"width":256,"height":256,"filter":"bilinear"}},{"id":"mirror","kind":"image.flip","inputs":["runeBig"],"position":[480,0],"properties":{"horizontal":true,"vertical":false}},{"id":"runeSym","kind":"image.math","inputs":["runeBig","mirror"],"position":[720,0],"properties":{"operation":"maximum","value":[1,1,1,1],"channels":"rgb"}},{"id":"core","kind":"image.crop","inputs":["runeSym"],"position":[960,0],"properties":{"x":64,"y":64,"width":128,"height":128}},{"id":"coreSpin","kind":"image.transform","inputs":["core"],"position":[1200,0],"properties":{"width":256,"height":256,"translate_x":64,"translate_y":64,"scale_x":1,"scale_y":1,"degrees":0,"pivot_x":64,"pivot_y":64,"filter":"bilinear"}},{"id":"glyph","kind":"image.math","inputs":["runeSym","coreSpin"],"position":[1440,0],"properties":{"operation":"maximum","value":[1,1,1,1],"channels":"rgb"}},{"id":"glowBlur","kind":"image.blur","inputs":["glyph"],"position":[1680,0],"properties":{"radius":6}},{"id":"glowSum","kind":"image.math","inputs":["glyph","glowBlur"],"position":[1920,0],"properties":{"operation":"add","value":[1,1,1,1],"channels":"rgb"}},{"id":"glowLevels","kind":"image.levels","inputs":["glowSum"],"position":[2160,0],"properties":{"input_minimum":0,"input_maximum":1.3,"output_minimum":0,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"paletteRamp","kind":"image.gradient","inputs":[],"position":[0,150],"properties":{"width":256,"height":4,"type":"linear","start_x":0,"start_y":0,"end_x":1,"end_y":0}},{"id":"palette","kind":"image.ramp","inputs":["paletteRamp"],"position":[240,150],"properties":{"factor":"red","interpolation":"smooth","stops":[{"position":0,"colour":[0,0,0,255]},{"position":0.3,"colour":[90,10,0,255]},{"position":0.6,"colour":[255,90,16,255]},{"position":0.85,"colour":[255,160,32,255]},{"position":1,"colour":[255,224,128,255]}]}},{"id":"glowVec","kind":"image.channels","inputs":["glowLevels"],"position":[2400,0],"properties":{"picks":["0.r","zero","zero","one"]}},{"id":"glowColour","kind":"image.lookup","inputs":["palette","glowVec"],"position":[2640,0],"properties":{"filter":"bilinear","wrap":"clamp","scale_x":1,"scale_y":1,"offset_x":0,"offset_y":0}},{"id":"glowFar","kind":"image.reduce","inputs":["glowColour"],"position":[2640,150],"properties":{"levels":3,"map":"colour","channels":"rgb","threshold":0.5}},{"id":"glowHalo","kind":"image.resize","inputs":["glowFar"],"position":[2640,300],"properties":{"width":256,"height":256,"filter":"bilinear"}},{"id":"glowWide","kind":"image.blend","inputs":["glowColour","glowHalo"],"position":[2760,450],"properties":{"opacity":0.5,"mode":"screen"}},{"id":"stoneNoise","kind":"image.noise","inputs":[],"position":[0,300],"properties":{"width":256,"height":256,"type":"gradient","scale":5,"octaves":5,"lacunarity":2,"gain":0.5,"seed":4}},{"id":"flowx","kind":"image.noise","inputs":[],"position":[0,450],"properties":{"width":256,"height":256,"type":"value","scale":2,"octaves":3,"lacunarity":2,"gain":0.5,"seed":11}},{"id":"flowy","kind":"image.noise","inputs":[],"position":[0,600],"properties":{"width":256,"height":256,"type":"value","scale":2,"octaves":3,"lacunarity":2,"gain":0.5,"seed":12}},{"id":"flow","kind":"image.channels","inputs":["flowx","flowy"],"position":[240,300],"properties":{"picks":["0.r","1.r","zero","one"]}},{"id":"stoneWarp","kind":"image.warp","inputs":["stoneNoise","flow"],"position":[480,150],"properties":{"strength":24,"filter":"bilinear"}},{"id":"cells","kind":"image.voronoi","inputs":[],"position":[0,750],"properties":{"width":256,"height":256,"scale":6,"randomness":0.9,"feature":"edge","seed":7}},{"id":"cracks","kind":"image.levels","inputs":["cells"],"position":[240,450],"properties":{"input_minimum":0,"input_maximum":0.05,"output_minimum":0.25,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"rings","kind":"image.wave","inputs":[],"position":[0,900],"properties":{"width":256,"height":256,"type":"rings","profile":"sine","scale":5,"degrees":0,"phase":0,"distortion":0.3,"detail_scale":3,"detail":3,"seed":5}},{"id":"ringSoft","kind":"image.levels","inputs":["rings"],"position":[240,600],"properties":{"input_minimum":0,"input_maximum":1,"output_minimum":0.8,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"vignette","kind":"image.gradient","inputs":[],"position":[0,1050],"properties":{"width":256,"height":256,"type":"radial","start_x":0.5,"start_y":0.5,"end_x":1.3,"end_y":1.3}},{"id":"centreLight","kind":"image.invert","inputs":["vignette"],"position":[240,750],"properties":{"channels":"rgb"}},{"id":"wear","kind":"image.mesh_attribute","inputs":[],"position":[0,1200],"properties":{"width":256,"height":256,"mesh":"@MESH@","attribute":0,"components":"x","tile_u":0,"tile_v":0,"minimum":0,"maximum":1,"padding":2}},{"id":"scratches","kind":"image.mesh_capsules","inputs":[],"position":[0,1350],"properties":{"width":256,"height":256,"mesh":"@MESH@","tile":0,"value_attribute":-1,"capsules":[[-1.2,1.6,0,0.4,0.9,0,0.05,1,0],[0.6,-1.8,0,1.4,-0.6,0,0.04,1,0],[-1.5,-1.0,0,-0.4,-2.2,0,0.035,1,0],[0.9,2.4,0,1.5,1.2,0,0.03,1,0]],"kinds":[],"cell":2,"channels":true}},{"id":"scratchPick","kind":"image.channels","inputs":["scratches"],"position":[240,900],"properties":{"picks":["0.r","0.r","0.r","one"]}},{"id":"scratchMask","kind":"image.invert","inputs":["scratchPick"],"position":[480,300],"properties":{"channels":"rgb"}},{"id":"heightA","kind":"image.math","inputs":["stoneWarp","cracks"],"position":[720,150],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"heightB","kind":"image.math","inputs":["heightA","ringSoft"],"position":[960,150],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"height","kind":"image.math","inputs":["heightB","scratchMask"],"position":[1200,150],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"stoneShade","kind":"image.ramp","inputs":["height"],"position":[1440,150],"properties":{"factor":"luminance","interpolation":"linear","stops":[{"position":0,"colour":[42,43,48,255]},{"position":0.3,"colour":[85,87,95,255]},{"position":0.65,"colour":[141,143,152,255]},{"position":1,"colour":[200,202,210,255]}]}},{"id":"tint","kind":"image.solid","inputs":[],"position":[0,1500],"properties":{"width":256,"height":256,"colour":[200,210,230,255]}},{"id":"tinted","kind":"image.blend","inputs":["stoneShade","tint"],"position":[1680,150],"properties":{"opacity":1,"mode":"multiply"}},{"id":"wearShade","kind":"image.levels","inputs":["wear"],"position":[240,1050],"properties":{"input_minimum":0,"input_maximum":1,"output_minimum":1,"output_maximum":0.45,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"worn","kind":"image.math","inputs":["tinted","wearShade"],"position":[1920,150],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"place","kind":"image.mesh_map","inputs":[],"position":[0,1650],"properties":{"width":256,"height":256,"mesh":"@MESH@","map":"position","tile_u":0,"tile_v":0,"minimum":-2.5,"maximum":2.5,"samples":32,"distance":0,"eye_x":0,"eye_y":0,"eye_z":0,"padding":2}},{"id":"damp","kind":"image.project","inputs":["flowx","place"],"position":[240,1200],"properties":{"shape":"planar","minimum":-2.5,"maximum":2.5,"centre_x":0,"centre_y":0,"centre_z":0,"rotate_x":0,"rotate_y":0,"rotate_z":20,"size_x":7.5,"size_y":7.5,"field_of_view":60,"sharpness":4,"facing":-1,"filter":"bilinear","wrap":"transparent"}},{"id":"dampShade","kind":"image.curves","inputs":["damp"],"position":[480,450],"properties":{"points":[[0,0.6],[0.42,0.66],[0.55,1],[1,1]],"channels":"rgb"}},{"id":"damped","kind":"image.math","inputs":["worn","dampShade"],"position":[2040,300],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"lit","kind":"image.math","inputs":["damped","centreLight"],"position":[2160,150],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"groove","kind":"image.invert","inputs":["glyph"],"position":[1680,300],"properties":{"channels":"rgb"}},{"id":"carved","kind":"image.math","inputs":["lit","groove"],"position":[2400,150],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"albedo","kind":"image.blend","inputs":["carved","glowColour"],"position":[2880,0],"properties":{"opacity":0.85,"mode":"screen"}},{"id":"emissive","kind":"image.levels","inputs":["glowWide"],"position":[2880,150],"properties":{"input_minimum":0,"input_maximum":1,"output_minimum":0,"output_maximum":0.8,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"relief","kind":"image.math","inputs":["height","glyph"],"position":[1680,450],"properties":{"operation":"subtract","value":[1,1,1,1],"channels":"rgb"}},{"id":"normal","kind":"image.normal","inputs":["relief"],"position":[1920,300],"properties":{"strength":3,"height":"red","flip_y":false}},{"id":"grain","kind":"image.normal","inputs":["stoneNoise"],"position":[1920,450],"properties":{"strength":2,"height":"red","flip_y":false}},{"id":"grained","kind":"image.normal_blend","inputs":["normal","grain"],"position":[2160,300],"properties":{"strength":0.6}},{"id":"rough","kind":"image.levels","inputs":["glyph"],"position":[1680,600],"properties":{"input_minimum":0,"input_maximum":1,"output_minimum":0.9,"output_maximum":0.35,"gamma":1,"clamp":true,"channels":"rgb"}}],"outputs":[{"name":"ColorMap","node":"albedo","space":"srgb"},{"name":"EmissiveMap","node":"emissive","space":"srgb"},{"name":"NormalMap","node":"grained","space":"linear"},{"name":"RoughnessMap","node":"rough","space":"linear"}],"parameters":[{"name":"spin","type":"number","default":0},{"name":"pulse","type":"number","default":1.3},{"name":"ripple","type":"number","default":0}],"bindings":[{"node":"coreSpin","property":"degrees","input":"spin"},{"node":"glowLevels","property":"input_maximum","input":"pulse"},{"node":"rings","property":"phase","input":"ripple"}]}]==]
local document = RUNE_TABLET:gsub("@RUNE@", rune.ContentId):gsub("@MESH@", tabletMesh.ContentId)

local runeGraph = ServerGraph("RuneTabletGraph", "rune-tablet", document)

-- The tablet stands on the left of the dais, turned towards the visitor.
local TABLET_AT = Vector3.new(-10, DAIS_TOP + HALF + 0.9, -8)
local TABLET_YAW = math.atan2(EYE.X - TABLET_AT.X, EYE.Z - TABLET_AT.Z)
local tablet = Instance.new("MeshPart")
tablet.Name = "RuneTablet"
tablet.Anchored = true
tablet.Size = Vector3.new(HALF * 2, HALF * 2, 0.05)
tablet.CFrame = CFrame.new(TABLET_AT) * CFrame.Angles(0, TABLET_YAW, 0)
tablet.MeshId = tabletMesh.ContentId
tablet.EmissiveStrength = 1.2
tablet.Parent = workspace

local runeMaterial = Instance.new("Material")
runeMaterial.Name = "RuneMaterial"
runeMaterial.ColorMap = runeGraph:GetImage("ColorMap")
runeMaterial.EmissiveMap = runeGraph:GetImage("EmissiveMap")
runeMaterial.NormalMap = runeGraph:GetImage("NormalMap")
runeMaterial.RoughnessMap = runeGraph:GetImage("RoughnessMap")
runeMaterial.Parent = tablet
Block("RuneTabletStand", Vector3.new(1.6, 0.9, 0.8), Vector3.new(TABLET_AT.X, DAIS_TOP + 0.45, TABLET_AT.Z), DARK_STONE)

-- Lamps ---------------------------------------------------------------------

-- A glowing lamp bulb on a thin post, with one light under it.
local function Lamp(name: string, at: Vector3, colour: Color3, size: number): Part
	Block(`{name}Post`, Vector3.new(0.12, at.Y - size / 2, 0.12), Vector3.new(at.X, (at.Y - size / 2) / 2, at.Z), DARK_STONE)
	local bulb = Instance.new("Part")
	bulb.Name = name
	bulb.Shape = Enum.PartType.Ball
	bulb.Anchored = true
	bulb.CanCollide = false
	bulb.Size = Vector3.new(size, size, size)
	bulb.Position = at
	bulb.Color = colour
	bulb.EmissiveTint = colour
	bulb.EmissiveStrength = 6
	bulb.Parent = workspace
	return bulb
end

-- Cool from the left, warm from the right: the stone reads differently on
-- each side of the row.
local coolLamp = Lamp("CoolPointLamp", Vector3.new(-15, 6, 8), Color3.fromRGB(220, 230, 255), 0.4)
local point = Instance.new("PointLight")
point.Color = coolLamp.Color
point.Brightness = 260
point.Range = 22
point.Parent = coolLamp

local warmAt = Vector3.new(15, 6, 9)
local warmLamp = Lamp("WarmSpotLamp", warmAt, Color3.fromRGB(255, 166, 82), 0.4)
warmLamp.CFrame = CFrame.lookAt(warmAt, Vector3.new(2, 1.5, 0))
local spot = Instance.new("SpotLight")
spot.Color = warmLamp.Color
spot.Brightness = 100
spot.Range = 26
spot.Angle = 70
spot.Face = Enum.NormalId.Front
spot.Parent = warmLamp

local fillLamp = Lamp("StoneFillLamp", Vector3.new(17, 5, 4), Color3.fromRGB(180, 195, 220), 0.3)
fillLamp.EmissiveStrength = 0
local fill = Instance.new("PointLight")
fill.Color = fillLamp.Color
fill.Brightness = 110
fill.Range = 14
fill.Parent = fillLamp

-- A warm light low and to the side rakes across the rune's carving.
local runeLamp = Lamp("RuneLamp", TABLET_AT + Vector3.new(-3, 2, 4), Color3.fromRGB(255, 214, 170), 0.2)
runeLamp.Transparency = 1
local runeLight = Instance.new("PointLight")
runeLight.Color = runeLamp.Color
runeLight.Range = 14
runeLight.Brightness = 2
runeLight.Parent = runeLamp

-- Motion --------------------------------------------------------------------

-- Graph inputs and dissolve amounts change 30 times a second at most: each
-- graph input is a GPU evaluation of only the nodes downstream of it. Exhibits
-- turn every frame so the normal and roughness maps catch the lamps.
local elapsed = 0
local pending = 0
RunService.Heartbeat:Connect(function(deltaTime: number)
	elapsed += deltaTime
	pending += deltaTime
	triangle.CFrame = CFrame.new(TRIANGLE_AT) * CFrame.Angles(0, math.sin(elapsed * 0.35) * 0.45, 0)
	tablet.CFrame = CFrame.new(TABLET_AT) * CFrame.Angles(0, TABLET_YAW + math.sin(elapsed * 0.4) * 0.35, 0)
	for index, orb in orbs do
		local position = orb.Position
		orb.CFrame = CFrame.new(position) * CFrame.Angles(0, elapsed * 0.2 + index, 0)
	end
	shaderMesh.CFrame = CFrame.new(0, shaderMeshY + math.sin(elapsed * 1.3) * 0.2, FRONT_ROW)
		* CFrame.Angles(0, elapsed * 0.6, 0)
	if pending < Motion.STEP then
		return
	end
	pending = 0
	for index, material in dissolving do
		material:SetMaterialParameter("amount", 0.42 + math.sin(elapsed * 0.7 + index * 2) * 0.24)
	end
	Motion.Pose(galaxyGraph, runeGraph, Motion.Now())
end)

-- Two rooms behind doorways, a polished floor and a camera film. The attribute `Stage` set to false
-- leaves the hall alone.
if STAGED then
	local build: (LuaSourceContainer, Material, (number, number) -> number) -> () = require((script :: any).MaterialsWing) :: any
	build(script, stoneMaterial, StoneHeight)
end

print("materials: stone orbs, runtime shaders, galaxy and rune graphs ready")
