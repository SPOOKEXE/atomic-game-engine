--!strict
-- A square built from buffers, lifted by a stream write, then saved and reloaded as glTF.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local corners = { { -1, -1 }, { -1, 1 }, { 1, 1 }, { 1, -1 } }
local positions = buffer.create(4 * 12)
for index, corner in corners do
	local at = (index - 1) * 12
	buffer.writef32(positions, at, corner[1])
	buffer.writef32(positions, at + 4, 0)
	buffer.writef32(positions, at + 8, corner[2])
end
local indices = buffer.create(6 * 4)
for index, vertex in { 0, 1, 2, 0, 2, 3 } do -- counter-clockwise from above
	buffer.writeu32(indices, (index - 1) * 4, vertex)
end

local mesh = Instance.new("EditableMesh")
mesh.Parent = ReplicatedStorage
local built = mesh:SetGeometryFromBuffer({ VertexCount = 4, Position = 0 }, positions, indices)

local part = Instance.new("MeshPart")
part.Anchored = true
part.Size = Vector3.new(6, 2, 6)
part.MeshId = mesh.ContentId
part.Parent = workspace

buffer.writef32(positions, 4, 1) -- raise the first corner
local moved = mesh:SetVertexStreamFromBuffer("Position", positions)
mesh:RecalculateNormals()
print(`built {built}, moved {moved}: {mesh.VertexCount} vertices, {mesh.TriangleCount} triangles`)

local bytes = mesh:ToGltf()
assert(bytes, "no glTF bytes")
local copy = Instance.new("EditableMesh")
copy.Parent = ReplicatedStorage
print(`glb is {buffer.len(bytes)} bytes; reload {copy:FromGltf(bytes)}: {copy.VertexCount} vertices`)
local scene = Gltf.Decode(bytes)
print(`Gltf.Decode sees {#scene.Meshes} mesh`)
