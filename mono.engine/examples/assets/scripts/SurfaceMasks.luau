-- A hill painted red as "Vegetation" by a script, with a marker on every place
-- MaskService scatters over the paint.
--
-- The red is the paint read back and put in the hill's own vertex colours, so
-- the picture shows what the mask holds and not what the script meant to paint.
local masks = game:GetService("MaskService")

local MASK = "Vegetation"
local SIDE = 60
local CELLS = 60
local GROUND = Color3.fromRGB(86, 82, 74)
local UP = Vector3.new(0, 1, 0)

local function height(x: number, z: number): number
	return 9 * math.exp(-(x * x + z * z) / 320) + 0.6 * math.sin(x * 0.45) * math.cos(z * 0.4)
end

local function normalAt(x: number, z: number): Vector3
	local reach = 0.05
	local alongX = (height(x + reach, z) - height(x - reach, z)) / (2 * reach)
	local alongZ = (height(x, z + reach) - height(x, z - reach)) / (2 * reach)
	return Vector3.new(-alongX, 1, -alongZ).Unit
end

local mesh = Instance.new("EditableMesh")
mesh.Name = "HillMesh"
mesh.Parent = workspace

local ids, places = {}, {}
local low, high = math.huge, -math.huge
for row = 0, CELLS do
	for column = 0, CELLS do
		local x, z = (column / CELLS - 0.5) * SIDE, (row / CELLS - 0.5) * SIDE
		local place = Vector3.new(x, height(x, z), z)
		low = math.min(low, place.Y)
		high = math.max(high, place.Y)
		table.insert(places, place)
		table.insert(ids, mesh:AddVertex(place, normalAt(x, z)))
	end
end
for row = 0, CELLS - 1 do
	for column = 1, CELLS do
		local at = row * (CELLS + 1) + column
		local below = at + CELLS + 1
		mesh:AddTriangle(ids[at], ids[below], ids[at + 1])
		mesh:AddTriangle(ids[at + 1], ids[below], ids[below + 1])
	end
end

-- The mesh is fitted to the part's size about its middle, so a part of the
-- mesh's own size at that middle leaves every vertex where it was made.
local hill = Instance.new("MeshPart")
hill.Name = "Hill"
hill.Anchored = true
hill.Size = Vector3.new(SIDE, high - low, SIDE)
hill.Position = Vector3.new(0, (low + high) / 2, 0)
hill.MeshId = mesh.ContentId
hill.Parent = workspace

-- One stroke winding down the hill, then a clearing at the top.
masks:SetMaskColor(MASK, Color3.new(1, 0, 0))
local stroke = {}
for step = 0, 160 do
	local turn, reach = step * 0.14, 3 + step * 0.13
	local x, z = math.cos(turn) * reach, math.sin(turn) * reach
	table.insert(stroke, Vector3.new(x, height(x, z), z))
end
masks:PaintStroke(hill, stroke, 2.4, 1, MASK, { Hardness = 0.6 })
masks:Erase(hill, Vector3.new(0, height(0, 0), 0), 3, 1, MASK, { Hardness = 0.8 })

local red = masks:GetMaskColor(MASK)
local weights = masks:SamplePoints(hill, MASK, places)
for index, id in ids do
	mesh:SetVertexColor(id, GROUND:Lerp(red, buffer.readf32(weights, (index - 1) * 4)))
end

local points = masks:Scatter(MASK, { Spacing = 1.1, Seed = 7, MaxSlope = 50 })
local markers = Instance.new("Folder")
markers.Name = "Markers"
for _, point in points do
	local marker = Instance.new("Part")
	marker.Anchored = true
	marker.CanCollide = false
	marker.Size = Vector3.new(0.32, 0.8 + point.Weight * 1.2, 0.32)
	marker.Color = Color3.fromRGB(64, 170, 72)
	marker.Position = point.Position + UP * (marker.Size.Y / 2)
	marker.Parent = markers
end
markers.Parent = workspace
print(string.format("%.0f square metres painted, %d markers", masks:GetArea(hill, MASK), #points))

local starterPlayerScripts = game:GetService("StarterPlayer"):FindFirstChild("StarterPlayerScripts")
local camera = starterPlayerScripts and starterPlayerScripts:FindFirstChild("DemoCamera")
if camera ~= nil then
	camera:SetAttribute("Name", "Surface Masks Camera")
	camera:SetAttribute("CFrame", CFrame.lookAt(Vector3.new(0, 26, 36), Vector3.new(0, 1, 2)))
	camera:SetAttribute("FieldOfView", 58)
end
