--!strict
-- Geometry with no physics world: a mesh built from a path, rays against it,
-- and the same work on buffers.

local ring: { Vector3 } = {}
for i = 0, 31 do
	local angle = i / 32 * math.pi * 2
	table.insert(ring, Vector3.new(math.cos(angle) * 5, 0, math.sin(angle) * 5))
end

local torus: MathMesh = math.mesh.tube(ring, 1, 12, true)
print(`torus: {#torus.Positions} vertices, {#torus.Indices // 3} triangles`)

local tree = assert(math.mesh.buildTree(torus))
local hit = math.raycast.nearest(tree, Vector3.new(5, 10, 0), Vector3.new(0, -1, 0))
if hit then
	print(`ray hits triangle {hit.Triangle} at {hit.Position}`)
end
local near = math.mesh.closestTo(tree, Vector3.zero)
if near then
	print(`surface nearest the centre is {near.Distance} away`)
end

-- Buffers in, buffer out: move every vertex up 2 without a Luau loop.
local count = #torus.Positions
local positions = buffer.create(count * 12)
local lift = buffer.create(count * 12)
for i, p in torus.Positions do
	local at = (i - 1) * 12
	buffer.writef32(positions, at, p.X)
	buffer.writef32(positions, at + 4, p.Y)
	buffer.writef32(positions, at + 8, p.Z)
	buffer.writef32(lift, at + 4, 1)
end
print(`axpy ok: {math.streams.axpy(positions, 2, lift, count * 3)}, first y {buffer.readf32(positions, 4)}`)
print(`short buffer refused: {not math.streams.axpy(positions, 2, lift, count * 3 + 1)}`)

local distance = math.raycast.sphere(Vector3.zero, Vector3.zAxis, Vector3.new(0, 0, 10), 2)
print(`sphere at {distance}, triangle area {math.triangles.area(Vector3.zero, Vector3.xAxis, Vector3.yAxis)}`)
