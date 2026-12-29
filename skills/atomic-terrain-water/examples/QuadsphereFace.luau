--!strict
-- The Planet demo's way to a planet: cube faces pushed onto a sphere, built as an EditableMesh.
local RADIUS, CELLS = 40, 16
local CENTRE = Vector3.new(0, 0, 0)

local vertices: { any } = {}
local indices: { number } = {}
for row = 0, CELLS do
	for column = 0, CELLS do
		local u, v = column / CELLS * 2 - 1, row / CELLS * 2 - 1
		local direction = Vector3.new(u, 1, v).Unit -- the top face of the cube
		local relief = math.noise(direction.X * 3, direction.Y * 3, direction.Z * 3) * 6
		table.insert(vertices, { Position = direction * (RADIUS + relief) })
	end
end
local function at(column: number, row: number): number
	return row * (CELLS + 1) + column -- SetGeometry indices count from 0
end
for row = 0, CELLS - 1 do
	for column = 0, CELLS - 1 do
		local a, b = at(column, row), at(column + 1, row)
		local c, d = at(column, row + 1), at(column + 1, row + 1)
		for _, index in { a, c, b, b, c, d } do
			table.insert(indices, index)
		end
	end
end

-- SetGeometry yields, so it runs from an event, as the demo does.
game:GetService("RunService").Heartbeat:Once(function()
	local mesh = Instance.new("EditableMesh")
	assert(mesh:SetGeometry(vertices, indices), "refused")
	local face = Instance.new("MeshPart")
	face.Name = "Top face"
	face.Anchored = true
	face.Position = CENTRE
	face.MeshId = mesh.ContentId
	face.Parent = workspace
	print(`face: {#vertices} vertices, {#indices / 3} triangles, mesh {mesh.ContentId}`)
end)
