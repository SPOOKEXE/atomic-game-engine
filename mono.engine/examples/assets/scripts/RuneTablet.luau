--!strict
-- A carved stone tablet with a glowing, turning rune, made by one Image
-- Composer graph that uses every node kind the composer has. It is the
-- all-nodes demo: if a node breaks, a part of this picture breaks with it.
--
-- What each part of the graph does:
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
-- * The mesh feeds two nodes: `image.mesh_attribute` reads a per-vertex wear
--   value that darkens the rim, and `image.mesh_capsules` cuts scratches placed
--   on the tablet's surface.
-- * `image.normal` turns the combined height, minus the carved glyph, into
--   the normal map.
--
-- In Studio, the graph button on the tablet's TextureID opens this graph in
-- the Image Composer.
--
-- ## Run it
--
--     client --script RuneTablet.luau

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")
local ReplicatedStorage = game:GetService("ReplicatedStorage")

Lighting.Brightness = 1.4
Lighting.ClockTime = 16
Lighting.Ambient = Color3.fromRGB(90, 88, 100)
Lighting.OutdoorAmbient = Color3.fromRGB(90, 88, 100)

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
local mesh = Instance.new("EditableMesh")
local grid = {}
for row = 0, STEPS do
	grid[row] = {}
	for column = 0, STEPS do
		local u, v = column / STEPS, row / STEPS
		local x, y = -HALF + u * HALF * 2, HALF - v * HALF * 2
		local id = mesh:AddVertex(Vector3.new(x, y, 0)) :: number
		mesh:SetVertexUV(id, Vector2.new(u, v))
		mesh:SetVertexNormal(id, Vector3.new(0, 0, 1))
		local rim = math.max(math.abs(x), math.abs(y)) / HALF
		mesh:SetVertexAttribute(id, 0, { rim ^ 4 })
		grid[row][column] = id
	end
end
for row = 0, STEPS - 1 do
	for column = 0, STEPS - 1 do
		local a, b = grid[row][column], grid[row][column + 1]
		local c, d = grid[row + 1][column + 1], grid[row + 1][column]
		mesh:AddTriangle(a, d, c)
		mesh:AddTriangle(a, c, b)
	end
end

-- 256 square, 45 nodes, all 22 kinds. `@RUNE@` and `@MESH@` name this
-- world's rune image and tablet mesh, filled in below.
local RUNE_TABLET = [==[{"version":2,"nodes":[{"id":"rune","kind":"image.source","inputs":[],"position":[0,0],"properties":{"path":"@RUNE@","interpretation":"colour"}},{"id":"runeBig","kind":"image.resize","inputs":["rune"],"position":[240,0],"properties":{"width":256,"height":256,"filter":"bilinear"}},{"id":"mirror","kind":"image.flip","inputs":["runeBig"],"position":[480,0],"properties":{"horizontal":true,"vertical":false}},{"id":"runeSym","kind":"image.math","inputs":["runeBig","mirror"],"position":[720,0],"properties":{"operation":"maximum","value":[1,1,1,1],"channels":"rgb"}},{"id":"core","kind":"image.crop","inputs":["runeSym"],"position":[960,0],"properties":{"x":64,"y":64,"width":128,"height":128}},{"id":"coreSpin","kind":"image.transform","inputs":["core"],"position":[1200,0],"properties":{"width":256,"height":256,"translate_x":64,"translate_y":64,"scale_x":1,"scale_y":1,"degrees":0,"pivot_x":64,"pivot_y":64,"filter":"bilinear"}},{"id":"glyph","kind":"image.math","inputs":["runeSym","coreSpin"],"position":[1440,0],"properties":{"operation":"maximum","value":[1,1,1,1],"channels":"rgb"}},{"id":"glowBlur","kind":"image.blur","inputs":["glyph"],"position":[1680,0],"properties":{"radius":6}},{"id":"glowSum","kind":"image.math","inputs":["glyph","glowBlur"],"position":[1920,0],"properties":{"operation":"add","value":[1,1,1,1],"channels":"rgb"}},{"id":"glowLevels","kind":"image.levels","inputs":["glowSum"],"position":[2160,0],"properties":{"input_minimum":0,"input_maximum":1.3,"output_minimum":0,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"paletteRamp","kind":"image.gradient","inputs":[],"position":[0,150],"properties":{"width":256,"height":4,"type":"linear","start_x":0,"start_y":0,"end_x":1,"end_y":0}},{"id":"palette","kind":"image.ramp","inputs":["paletteRamp"],"position":[240,150],"properties":{"factor":"red","interpolation":"smooth","stops":[{"position":0,"colour":[0,0,0,255]},{"position":0.3,"colour":[90,10,0,255]},{"position":0.6,"colour":[255,90,16,255]},{"position":0.85,"colour":[255,160,32,255]},{"position":1,"colour":[255,224,128,255]}]}},{"id":"glowVec","kind":"image.channels","inputs":["glowLevels"],"position":[2400,0],"properties":{"picks":["0.r","zero","zero","one"]}},{"id":"glowColour","kind":"image.lookup","inputs":["palette","glowVec"],"position":[2640,0],"properties":{"filter":"bilinear","wrap":"clamp","scale_x":1,"scale_y":1,"offset_x":0,"offset_y":0}},{"id":"stoneNoise","kind":"image.noise","inputs":[],"position":[0,300],"properties":{"width":256,"height":256,"type":"gradient","scale":5,"octaves":5,"lacunarity":2,"gain":0.5,"seed":4}},{"id":"flowx","kind":"image.noise","inputs":[],"position":[0,450],"properties":{"width":256,"height":256,"type":"value","scale":2,"octaves":3,"lacunarity":2,"gain":0.5,"seed":11}},{"id":"flowy","kind":"image.noise","inputs":[],"position":[0,600],"properties":{"width":256,"height":256,"type":"value","scale":2,"octaves":3,"lacunarity":2,"gain":0.5,"seed":12}},{"id":"flow","kind":"image.channels","inputs":["flowx","flowy"],"position":[240,300],"properties":{"picks":["0.r","1.r","zero","one"]}},{"id":"stoneWarp","kind":"image.warp","inputs":["stoneNoise","flow"],"position":[480,150],"properties":{"strength":24,"filter":"bilinear"}},{"id":"cells","kind":"image.voronoi","inputs":[],"position":[0,750],"properties":{"width":256,"height":256,"scale":6,"randomness":0.9,"feature":"edge","seed":7}},{"id":"cracks","kind":"image.levels","inputs":["cells"],"position":[240,450],"properties":{"input_minimum":0,"input_maximum":0.05,"output_minimum":0.25,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"rings","kind":"image.wave","inputs":[],"position":[0,900],"properties":{"width":256,"height":256,"type":"rings","profile":"sine","scale":5,"degrees":0,"phase":0,"distortion":0.3,"detail_scale":3,"detail":3,"seed":5}},{"id":"ringSoft","kind":"image.levels","inputs":["rings"],"position":[240,600],"properties":{"input_minimum":0,"input_maximum":1,"output_minimum":0.8,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"vignette","kind":"image.gradient","inputs":[],"position":[0,1050],"properties":{"width":256,"height":256,"type":"radial","start_x":0.5,"start_y":0.5,"end_x":1.3,"end_y":1.3}},{"id":"centreLight","kind":"image.invert","inputs":["vignette"],"position":[240,750],"properties":{"channels":"rgb"}},{"id":"wear","kind":"image.mesh_attribute","inputs":[],"position":[0,1200],"properties":{"width":256,"height":256,"mesh":"@MESH@","attribute":0,"components":"x","tile_u":0,"tile_v":0,"minimum":0,"maximum":1,"padding":2}},{"id":"scratches","kind":"image.mesh_capsules","inputs":[],"position":[0,1350],"properties":{"width":256,"height":256,"mesh":"@MESH@","tile":0,"value_attribute":-1,"capsules":[[-1.2,1.6,0,0.4,0.9,0,0.05,1,0],[0.6,-1.8,0,1.4,-0.6,0,0.04,1,0],[-1.5,-1.0,0,-0.4,-2.2,0,0.035,1,0],[0.9,2.4,0,1.5,1.2,0,0.03,1,0]],"kinds":[],"cell":2,"channels":true}},{"id":"scratchPick","kind":"image.channels","inputs":["scratches"],"position":[240,900],"properties":{"picks":["0.r","0.r","0.r","one"]}},{"id":"scratchMask","kind":"image.invert","inputs":["scratchPick"],"position":[480,300],"properties":{"channels":"rgb"}},{"id":"heightA","kind":"image.math","inputs":["stoneWarp","cracks"],"position":[720,150],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"heightB","kind":"image.math","inputs":["heightA","ringSoft"],"position":[960,150],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"height","kind":"image.math","inputs":["heightB","scratchMask"],"position":[1200,150],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"stoneShade","kind":"image.ramp","inputs":["height"],"position":[1440,150],"properties":{"factor":"luminance","interpolation":"linear","stops":[{"position":0,"colour":[42,43,48,255]},{"position":0.3,"colour":[85,87,95,255]},{"position":0.65,"colour":[141,143,152,255]},{"position":1,"colour":[200,202,210,255]}]}},{"id":"tint","kind":"image.solid","inputs":[],"position":[0,1500],"properties":{"width":256,"height":256,"colour":[200,210,230,255]}},{"id":"tinted","kind":"image.blend","inputs":["stoneShade","tint"],"position":[1680,150],"properties":{"opacity":1,"mode":"multiply"}},{"id":"wearShade","kind":"image.levels","inputs":["wear"],"position":[240,1050],"properties":{"input_minimum":0,"input_maximum":1,"output_minimum":1,"output_maximum":0.45,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"worn","kind":"image.math","inputs":["tinted","wearShade"],"position":[1920,150],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"lit","kind":"image.math","inputs":["worn","centreLight"],"position":[2160,150],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"groove","kind":"image.invert","inputs":["glyph"],"position":[1680,300],"properties":{"channels":"rgb"}},{"id":"carved","kind":"image.math","inputs":["lit","groove"],"position":[2400,150],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"albedo","kind":"image.blend","inputs":["carved","glowColour"],"position":[2880,0],"properties":{"opacity":0.85,"mode":"screen"}},{"id":"emissive","kind":"image.levels","inputs":["glowColour"],"position":[2880,150],"properties":{"input_minimum":0,"input_maximum":1,"output_minimum":0,"output_maximum":0.8,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"relief","kind":"image.math","inputs":["height","glyph"],"position":[1680,450],"properties":{"operation":"subtract","value":[1,1,1,1],"channels":"rgb"}},{"id":"normal","kind":"image.normal","inputs":["relief"],"position":[1920,300],"properties":{"strength":3,"height":"red","flip_y":false}},{"id":"rough","kind":"image.levels","inputs":["glyph"],"position":[1680,600],"properties":{"input_minimum":0,"input_maximum":1,"output_minimum":0.9,"output_maximum":0.35,"gamma":1,"clamp":true,"channels":"rgb"}}],"outputs":[{"name":"TextureID","node":"albedo","space":"srgb"},{"name":"EmissiveMap","node":"emissive","space":"srgb"},{"name":"NormalMap","node":"normal","space":"linear"},{"name":"RoughnessMap","node":"rough","space":"linear"}],"parameters":[{"name":"spin","type":"number","default":0},{"name":"pulse","type":"number","default":1.3},{"name":"ripple","type":"number","default":0}],"bindings":[{"node":"coreSpin","property":"degrees","input":"spin"},{"node":"glowLevels","property":"input_maximum","input":"pulse"},{"node":"rings","property":"phase","input":"ripple"}]}]==]
local document = RUNE_TABLET:gsub("@RUNE@", rune.ContentId):gsub("@MESH@", mesh.ContentId)

local graph = Instance.new("ImageGraph")
graph.Name = "RuneTablet"
graph.InstanceKey = "rune-tablet"
graph.Parent = workspace
graph:SetGraphDocument(document)

local LIFT = HALF + 0.6
local tablet = Instance.new("MeshPart")
tablet.Name = "Tablet"
tablet.Anchored = true
tablet.Size = Vector3.new(HALF * 2, HALF * 2, 0.05)
tablet.CFrame = CFrame.new(0, LIFT, 0)
tablet.MeshId = mesh.ContentId
tablet.TextureID = graph:GetImage("TextureID")
tablet.EmissiveMap = graph:GetImage("EmissiveMap")
tablet.EmissiveStrength = 1.2
tablet.NormalMap = graph:GetImage("NormalMap")
tablet.RoughnessMap = graph:GetImage("RoughnessMap")
tablet.Parent = workspace

local floor = Instance.new("Part")
floor.Name = "Floor"
floor.Anchored = true
floor.Size = Vector3.new(40, 1, 40)
floor.Position = Vector3.new(0, -0.5, 0)
floor.Color = Color3.fromRGB(26, 24, 30)
floor.Parent = workspace

-- A warm light low and to the side rakes across the carving.
local lamp = Instance.new("Part")
lamp.Name = "Lamp"
lamp.Anchored = true
lamp.Transparency = 1
lamp.CanCollide = false
lamp.Size = Vector3.new(0.2, 0.2, 0.2)
lamp.Position = Vector3.new(-4, LIFT + 2, 4)
lamp.Parent = workspace
local light = Instance.new("PointLight")
light.Color = Color3.fromRGB(255, 214, 170)
light.Range = 14
light.Brightness = 2
light.Parent = lamp

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "StarterPlayerScripts is missing")
local demoCamera = starterPlayerScripts:FindFirstChild("DemoCamera")
assert(demoCamera ~= nil, "DemoCamera is missing")
demoCamera:SetAttribute("Name", "Rune Camera")
demoCamera:SetAttribute("FieldOfView", 50)
demoCamera:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, LIFT + 0.5, 9), Vector3.new(0, LIFT, 0)))

-- Inputs change 30 times a second at most; each change re-evaluates only the
-- nodes downstream of that input.
local STEP = 1 / 30
local elapsed = 0
local pending = 0
RunService.Heartbeat:Connect(function(deltaTime: number)
	elapsed += deltaTime
	pending += deltaTime
	tablet.CFrame = CFrame.new(0, LIFT, 0) * CFrame.Angles(0, math.sin(elapsed * 0.4) * 0.35, 0)
	if pending < STEP then
		return
	end
	pending = 0
	graph:SetInput("spin", (elapsed * 30) % 360)
	graph:SetInput("pulse", 1.3 + math.sin(elapsed * 2.2) * 0.35)
	graph:SetInput("ripple", elapsed * 0.3)
end)
