--!strict
-- A triangle wearing a live galaxy, built from nothing but an Image Composer graph.
--
-- The graph below is the same document the Studio Image Composer edits. It
-- grows the whole picture procedurally: warped fractal noise ramped through
-- navy, violet and cyan makes the nebula, a second warped layer screens in
-- magenta and green glow, a dust layer darkens it, and two voronoi star fields
-- (fine dust and large bloomed stars) are screened on top. Four outputs feed
-- the triangle's PBR slots: colour, emissive, a normal map from the dust and
-- stars, and a roughness map that makes the stars glossy.
--
-- Movement comes from named graph inputs, not from new pixels in Luau. Each
-- tick sets `spin`, `glowspin`, `swirl` and `twinkle`; the renderer then
-- re-evaluates only the graph nodes those inputs reach, on the GPU.
--
-- In Studio, the graph button on the triangle's TextureID opens this graph in
-- the Image Composer, laid out left to right by depth.
--
-- ## Run it
--
--     client --script PBRGalaxyTriangle.luau

local Lighting = game:GetService("Lighting")
local RunService = game:GetService("RunService")

-- Space is dark; the triangle lights itself through its emissive map.
Lighting.Brightness = 0.4
Lighting.ClockTime = 0
Lighting.Ambient = Color3.fromRGB(30, 30, 46)
Lighting.OutdoorAmbient = Color3.fromRGB(30, 30, 46)

-- 512 square, 37 nodes. Inputs: swirl (warp strength in pixels), spin and
-- glowspin (degrees for the two cloud layers), twinkle (star mask floor).
local GALAXY = [==[{"version":2,"nodes":[{"id":"cloud","kind":"image.noise","inputs":[],"position":[0,0],"properties":{"width":512,"height":512,"type":"gradient","scale":2.5,"octaves":7,"lacunarity":2,"gain":0.55,"seed":1}},{"id":"flowx","kind":"image.noise","inputs":[],"position":[0,150],"properties":{"width":512,"height":512,"type":"value","scale":1.5,"octaves":3,"lacunarity":2,"gain":0.5,"seed":11}},{"id":"flowy","kind":"image.noise","inputs":[],"position":[0,300],"properties":{"width":512,"height":512,"type":"value","scale":1.5,"octaves":3,"lacunarity":2,"gain":0.5,"seed":12}},{"id":"flow","kind":"image.channels","inputs":["flowx","flowy"],"position":[240,0],"properties":{"picks":["0.r","1.r","zero","one"]}},{"id":"spun","kind":"image.transform","inputs":["cloud"],"position":[240,150],"properties":{"width":512,"height":512,"translate_x":0,"translate_y":0,"scale_x":1.5,"scale_y":1.5,"degrees":0,"pivot_x":256,"pivot_y":256,"filter":"bilinear"}},{"id":"swirl","kind":"image.warp","inputs":["spun","flow"],"position":[480,0],"properties":{"strength":160,"filter":"bilinear"}},{"id":"spread","kind":"image.levels","inputs":["swirl"],"position":[720,0],"properties":{"input_minimum":0.28,"input_maximum":0.72,"output_minimum":0,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"nebula","kind":"image.ramp","inputs":["spread"],"position":[960,0],"properties":{"factor":"luminance","interpolation":"smooth","stops":[{"position":0,"colour":[3,3,15,255]},{"position":0.32,"colour":[11,10,46,255]},{"position":0.48,"colour":[42,22,112,255]},{"position":0.6,"colour":[75,56,200,255]},{"position":0.72,"colour":[63,123,224,255]},{"position":0.86,"colour":[127,208,255,255]},{"position":1,"colour":[232,244,255,255]}]}},{"id":"glowsrc","kind":"image.noise","inputs":[],"position":[0,450],"properties":{"width":512,"height":512,"type":"gradient","scale":1.8,"octaves":5,"lacunarity":2,"gain":0.5,"seed":21}},{"id":"glowspun","kind":"image.transform","inputs":["glowsrc"],"position":[240,300],"properties":{"width":512,"height":512,"translate_x":0,"translate_y":0,"scale_x":1.5,"scale_y":1.5,"degrees":0,"pivot_x":256,"pivot_y":256,"filter":"bilinear"}},{"id":"glowwarp","kind":"image.warp","inputs":["glowspun","flow"],"position":[480,150],"properties":{"strength":120,"filter":"bilinear"}},{"id":"glowspread","kind":"image.levels","inputs":["glowwarp"],"position":[720,150],"properties":{"input_minimum":0.3,"input_maximum":0.7,"output_minimum":0,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"glow","kind":"image.ramp","inputs":["glowspread"],"position":[960,150],"properties":{"factor":"luminance","interpolation":"smooth","stops":[{"position":0,"colour":[0,0,0,255]},{"position":0.5,"colour":[0,0,0,255]},{"position":0.66,"colour":[106,26,138,255]},{"position":0.8,"colour":[192,64,192,255]},{"position":0.9,"colour":[48,192,112,255]},{"position":1,"colour":[160,255,176,255]}]}},{"id":"colour","kind":"image.blend","inputs":["nebula","glow"],"position":[1200,0],"properties":{"opacity":0.6,"mode":"screen"}},{"id":"dustn","kind":"image.noise","inputs":[],"position":[0,600],"properties":{"width":512,"height":512,"type":"gradient","scale":6,"octaves":6,"lacunarity":2,"gain":0.5,"seed":31}},{"id":"dust","kind":"image.levels","inputs":["dustn"],"position":[240,450],"properties":{"input_minimum":0.25,"input_maximum":0.75,"output_minimum":0.35,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"dusty","kind":"image.blend","inputs":["colour","dust"],"position":[1440,0],"properties":{"opacity":1,"mode":"multiply"}},{"id":"fine","kind":"image.voronoi","inputs":[],"position":[0,750],"properties":{"width":512,"height":512,"scale":70,"randomness":1,"feature":"f1","seed":3}},{"id":"finedot","kind":"image.levels","inputs":["fine"],"position":[240,600],"properties":{"input_minimum":0,"input_maximum":0.12,"output_minimum":1,"output_maximum":0,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"finecell","kind":"image.voronoi","inputs":[],"position":[0,900],"properties":{"width":512,"height":512,"scale":70,"randomness":1,"feature":"cell","seed":3}},{"id":"finemask","kind":"image.levels","inputs":["finecell"],"position":[240,750],"properties":{"input_minimum":0.55,"input_maximum":1,"output_minimum":0,"output_maximum":1,"gamma":0.6,"clamp":true,"channels":"rgb"}},{"id":"finestars","kind":"image.math","inputs":["finedot","finemask"],"position":[480,300],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"big","kind":"image.voronoi","inputs":[],"position":[0,1050],"properties":{"width":512,"height":512,"scale":12,"randomness":1,"feature":"f1","seed":9}},{"id":"bigdot","kind":"image.levels","inputs":["big"],"position":[240,900],"properties":{"input_minimum":0,"input_maximum":0.09,"output_minimum":1,"output_maximum":0,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"bigcell","kind":"image.voronoi","inputs":[],"position":[0,1200],"properties":{"width":512,"height":512,"scale":12,"randomness":1,"feature":"cell","seed":9}},{"id":"bigmask","kind":"image.levels","inputs":["bigcell"],"position":[240,1050],"properties":{"input_minimum":0.6,"input_maximum":1,"output_minimum":0,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"bigstars","kind":"image.math","inputs":["bigdot","bigmask"],"position":[480,450],"properties":{"operation":"multiply","value":[1,1,1,1],"channels":"rgb"}},{"id":"halo","kind":"image.blur","inputs":["bigstars"],"position":[720,300],"properties":{"radius":10}},{"id":"bloom","kind":"image.levels","inputs":["halo"],"position":[960,300],"properties":{"input_minimum":0,"input_maximum":0.35,"output_minimum":0,"output_maximum":1,"gamma":1,"clamp":true,"channels":"rgb"}},{"id":"stars1","kind":"image.math","inputs":["finestars","bigstars"],"position":[720,450],"properties":{"operation":"add","value":[1,1,1,1],"channels":"rgb"}},{"id":"stars","kind":"image.math","inputs":["stars1","bloom"],"position":[1200,150],"properties":{"operation":"add","value":[1,1,1,1],"channels":"rgb"}},{"id":"galaxy","kind":"image.blend","inputs":["dusty","stars"],"position":[1680,0],"properties":{"opacity":1,"mode":"screen"}},{"id":"emit","kind":"image.levels","inputs":["galaxy"],"position":[1920,0],"properties":{"input_minimum":0.1,"input_maximum":1,"output_minimum":0,"output_maximum":1,"gamma":0.8,"clamp":true,"channels":"rgb"}},{"id":"bumps","kind":"image.math","inputs":["dustn","stars"],"position":[1440,150],"properties":{"operation":"maximum","value":[1,1,1,1],"channels":"rgb"}},{"id":"normal","kind":"image.normal","inputs":["bumps"],"position":[1680,150],"properties":{"strength":2,"height":"red","flip_y":false}},{"id":"rough","kind":"image.levels","inputs":["stars"],"position":[1440,300],"properties":{"input_minimum":0,"input_maximum":1,"output_minimum":0.85,"output_maximum":0.25,"gamma":1,"clamp":true,"channels":"rgb"}}],"outputs":[{"name":"TextureID","node":"galaxy","space":"srgb"},{"name":"EmissiveMap","node":"emit","space":"srgb"},{"name":"NormalMap","node":"normal","space":"linear"},{"name":"RoughnessMap","node":"rough","space":"linear"}],"parameters":[{"name":"swirl","type":"number","default":160},{"name":"spin","type":"number","default":45},{"name":"glowspin","type":"number","default":0},{"name":"twinkle","type":"number","default":0.55}],"bindings":[{"node":"swirl","property":"strength","input":"swirl"},{"node":"spun","property":"degrees","input":"spin"},{"node":"glowspun","property":"degrees","input":"glowspin"},{"node":"finemask","property":"input_minimum","input":"twinkle"}]}]==]

local graph = Instance.new("ImageGraph")
graph.Name = "Galaxy"
graph.InstanceKey = "galaxy"
graph.Parent = workspace
graph:SetGraphDocument(GALAXY)

-- An upright triangle with a front and a back face. UVs put
-- the base along the bottom of the image and the apex at its top centre.
local SIDE = 12
local HEIGHT = SIDE * math.sqrt(3) / 2
local mesh = Instance.new("EditableMesh")
local corners: { { Position: Vector3, UV: Vector2 } } = {
	{ Position = Vector3.new(-SIDE / 2, 0, 0), UV = Vector2.new(0, 1) },
	{ Position = Vector3.new(SIDE / 2, 0, 0), UV = Vector2.new(1, 1) },
	{ Position = Vector3.new(0, HEIGHT, 0), UV = Vector2.new(0.5, 0) },
}
-- Each face has its own corners so its normal faces the viewer on that side.
for _, facing in { 1, -1 } do
	local ids = {}
	for index, corner in corners do
		local id = mesh:AddVertex(corner.Position)
		assert(id, "AddVertex refused a triangle corner")
		mesh:SetVertexUV(id, corner.UV)
		mesh:SetVertexNormal(id, Vector3.new(0, 0, facing))
		ids[index] = id :: number
	end
	if facing > 0 then
		mesh:AddTriangle(ids[1], ids[2], ids[3])
	else
		mesh:AddTriangle(ids[2], ids[1], ids[3])
	end
end

-- The part centres its mesh, so the centre sits half a height up plus a gap.
local LIFT = HEIGHT / 2 + 0.5
local triangle = Instance.new("MeshPart")
triangle.Name = "GalaxyTriangle"
triangle.Anchored = true
triangle.Size = Vector3.new(SIDE, HEIGHT, 0.05)
triangle.CFrame = CFrame.new(0, LIFT, 0)
triangle.MeshId = mesh.ContentId
triangle.TextureID = graph:GetImage("TextureID")
triangle.EmissiveMap = graph:GetImage("EmissiveMap")
-- Emission is off until it has a strength; the map then lights the nebula itself.
triangle.EmissiveStrength = 1.5
triangle.NormalMap = graph:GetImage("NormalMap")
triangle.RoughnessMap = graph:GetImage("RoughnessMap")
triangle.Parent = workspace

local floor = Instance.new("Part")
floor.Name = "Floor"
floor.Anchored = true
floor.Size = Vector3.new(60, 1, 60)
floor.Position = Vector3.new(0, -0.5, 0)
floor.Color = Color3.fromRGB(14, 14, 20)
floor.Parent = workspace

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
assert(starterPlayerScripts ~= nil, "StarterPlayerScripts is missing")
local demoCamera = starterPlayerScripts:FindFirstChild("DemoCamera")
assert(demoCamera ~= nil, "DemoCamera is missing")
demoCamera:SetAttribute("Name", "Galaxy Camera")
demoCamera:SetAttribute("FieldOfView", 50)
demoCamera:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, LIFT + 1, 19), Vector3.new(0, LIFT, 0)))

-- Inputs change 30 times a second at most: each change is a GPU evaluation,
-- and the drift is slow enough that more would not show.
local STEP = 1 / 30
local elapsed = 0
local pending = 0
RunService.Heartbeat:Connect(function(deltaTime: number)
	elapsed += deltaTime
	pending += deltaTime
	-- A gentle sway shows the normal and roughness maps catching the light.
	triangle.CFrame = CFrame.new(0, LIFT, 0) * CFrame.Angles(0, math.sin(elapsed * 0.35) * 0.45, 0)
	if pending < STEP then
		return
	end
	pending = 0
	graph:SetInput("spin", (elapsed * 4) % 360)
	graph:SetInput("glowspin", (-elapsed * 2.5) % 360)
	graph:SetInput("swirl", 160 + math.sin(elapsed * 0.4) * 50)
	graph:SetInput("twinkle", 0.55 + math.sin(elapsed * 2.3) * 0.08)
end)
