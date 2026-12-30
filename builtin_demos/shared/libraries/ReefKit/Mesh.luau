--!native
--!strict
--!optimize 2
-- Meshes put together point by point in one buffer, made once and shared by every copy.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Mesh = {}

-- Position, normal, coordinates and three free rows of four numbers, which a shader reads as
-- `Attributes[0]` to `[2]`. Colour goes there too: every colour of a mesh's own `Color` is a draw call.
local STRIDE = 80

export type Shape = { Id: string, Low: Vector3, High: Vector3, Triangles: number }

export type Builder = {
	Points: buffer,
	Order: buffer,
	Welds: buffer,
	Count: number,
	Corners: number,
	Low: Vector3,
	High: Vector3,
}

function Mesh.New(points: number?): Builder
	local room = points or 1024
	return {
		Points = buffer.create(room * STRIDE),
		Order = buffer.create(room * 6 * 4),
		Welds = buffer.create(room * 4),
		Count = 0,
		Corners = 0,
		Low = Vector3.one * math.huge,
		High = Vector3.one * -math.huge,
	}
end

local function Grown(old: buffer, need: number): buffer
	if buffer.len(old) >= need then
		return old
	end
	local larger = buffer.create(math.max(need, buffer.len(old) * 2))
	buffer.copy(larger, 0, old)
	return larger
end

-- Called after each 256 points or 8 copies, for whoever builds while a game runs and waits a frame in it now and then.
Mesh.Breathe = nil :: (() -> ())?

-- Adds a point and returns its number, from 0.
function Mesh.Point(b: Builder, at: Vector3, normal: Vector3, u: number?, v: number?): number
	local index = b.Count
	if index % 256 == 255 then
		local breathe = Mesh.Breathe
		if breathe then
			breathe()
		end
	end
	local offset = index * STRIDE
	if offset + STRIDE > buffer.len(b.Points) then
		b.Points = Grown(b.Points, offset + STRIDE)
	end
	if index * 4 + 4 > buffer.len(b.Welds) then
		b.Welds = Grown(b.Welds, index * 4 + 4)
	end
	local bytes = b.Points
	buffer.writef32(bytes, offset, at.X)
	buffer.writef32(bytes, offset + 4, at.Y)
	buffer.writef32(bytes, offset + 8, at.Z)
	buffer.writef32(bytes, offset + 12, normal.X)
	buffer.writef32(bytes, offset + 16, normal.Y)
	buffer.writef32(bytes, offset + 20, normal.Z)
	buffer.writef32(bytes, offset + 24, u or 0)
	buffer.writef32(bytes, offset + 28, v or 0)
	buffer.writeu32(b.Welds, index * 4, index)
	b.Low, b.High = b.Low:Min(at), b.High:Max(at)
	b.Count = index + 1
	return index
end

-- Free row 0 to 2 of the point made last, or of `index`.
function Mesh.Row(b: Builder, row: number, x: number, y: number, z: number, w: number, index: number?)
	local offset = (index or b.Count - 1) * STRIDE + 32 + row * 16
	local bytes = b.Points
	buffer.writef32(bytes, offset, x)
	buffer.writef32(bytes, offset + 4, y)
	buffer.writef32(bytes, offset + 8, z)
	buffer.writef32(bytes, offset + 12, w)
end

function Mesh.Place(b: Builder, index: number): Vector3
	local offset = index * STRIDE
	return Vector3.new(
		buffer.readf32(b.Points, offset),
		buffer.readf32(b.Points, offset + 4),
		buffer.readf32(b.Points, offset + 8)
	)
end

-- Counter-clockwise from outside.
function Mesh.Triangle(b: Builder, first: number, second: number, third: number)
	local offset = b.Corners * 4
	if offset + 12 > buffer.len(b.Order) then
		b.Order = Grown(b.Order, offset + 12)
	end
	local order = b.Order
	buffer.writeu32(order, offset, first)
	buffer.writeu32(order, offset + 4, second)
	buffer.writeu32(order, offset + 8, third)
	b.Corners += 3
end

-- One point is the same place as another, so the light runs on over the seam between them.
function Mesh.Weld(b: Builder, index: number, same: number)
	buffer.writeu32(b.Welds, index * 4, same)
end

-- Triangles between rows of points that lie one after another: `rows` of them, `row` points in each.
-- Seen from outside, points run counter-clockwise when the next row is up.
function Mesh.Grid(b: Builder, first: number, row: number, rows: number, flip: boolean?)
	for down = 0, rows - 2 do
		for across = 0, row - 2 do
			local a = first + down * row + across
			local c = a + row
			if flip then
				Mesh.Triangle(b, a, c, a + 1)
				Mesh.Triangle(b, a + 1, c, c + 1)
			else
				Mesh.Triangle(b, a, a + 1, c)
				Mesh.Triangle(b, a + 1, c + 1, c)
			end
		end
	end
end

-- `count` copies of what was built, in one mesh. `row` writes the three free rows of a copy, twelve numbers of
-- 32 bits, and every point of that copy carries them.
function Mesh.Repeat(one: Builder, count: number, row: (copy: number, rows: buffer) -> ()): Builder
	local b = Mesh.New(one.Count * count + 2)
	b.Order = buffer.create(one.Corners * count * 4)
	local rows = buffer.create(48)
	local bytes = one.Count * STRIDE
	for copy = 0, count - 1 do
		local start, first = copy * bytes, copy * one.Count
		local breathe = Mesh.Breathe
		if breathe and copy % 8 == 7 then
			breathe()
		end
		buffer.copy(b.Points, start, one.Points, 0, bytes)
		row(copy, rows)
		for index = 0, one.Count - 1 do
			buffer.copy(b.Points, start + index * STRIDE + 32, rows, 0, 48)
			buffer.writeu32(b.Welds, (first + index) * 4, first + buffer.readu32(one.Welds, index * 4))
		end
		local order = copy * one.Corners * 4
		for corner = 0, one.Corners - 1 do
			buffer.writeu32(b.Order, order + corner * 4, first + buffer.readu32(one.Order, corner * 4))
		end
	end
	b.Count, b.Corners = one.Count * count, one.Corners * count
	b.Low, b.High = one.Low, one.High
	return b
end

-- Whoever hands the engine a mesh waits for the end of a frame. So most go off by themselves, and only every
-- one of so many waits. A part may name a mesh that is still on its way.
local TOGETHER = 24
local sent, waiting = 0, 0
local refused: { string } = {}

-- Waits until every mesh handed over is in, `seconds` at most. Returns the names of those the engine refused.
function Mesh.Settle(seconds: number): { string }
	local last = DateTime.now().UnixTimestampMillis + seconds * 1000
	while waiting > 0 and DateTime.now().UnixTimestampMillis < last do
		task.wait()
	end
	if waiting > 0 then
		table.insert(refused, `{waiting} meshes that are late`)
	end
	return refused
end

-- Uploads what was built. `smooth` works the normals out from the triangles; without it the given ones stay.
-- `reach` widens the bounds by as many metres, for a mesh that its shader moves past them.
function Mesh.Finish(b: Builder, name: string, smooth: boolean?, reach: number?): Shape
	assert(b.Corners > 0, `{name}: nothing was built`)
	if reach then
		-- The engine takes a mesh's bounds from its points. Two that no triangle uses move them.
		Mesh.Point(b, b.Low - Vector3.one * reach, Vector3.yAxis)
		Mesh.Point(b, b.High + Vector3.one * reach, Vector3.yAxis)
	end
	local mesh = Instance.new("EditableMesh")
	mesh.Name = name
	mesh.Parent = ReplicatedStorage
	local points, order = buffer.create(b.Count * STRIDE), buffer.create(b.Corners * 4)
	buffer.copy(points, 0, b.Points, 0, b.Count * STRIDE)
	buffer.copy(order, 0, b.Order, 0, b.Corners * 4)
	local welds = if smooth then buffer.create(b.Count * 4) else nil
	if welds then
		buffer.copy(welds, 0, b.Welds, 0, b.Count * 4)
	end
	local layout: EditableMeshBufferLayout = {
		VertexCount = b.Count,
		IndexFormat = "u32",
		Stride = STRIDE,
		Position = 0,
		Normal = 12,
		UV = 24,
		Attribute0 = 32,
		Attribute1 = 48,
		Attribute2 = 64,
	}
	local function upload()
		local taken, why = pcall(function()
			assert(mesh:SetGeometryFromBuffer(layout, points, order), "the geometry was refused")
			if welds then
				assert(mesh:SetVertexStreamFromBuffer("Weld", welds), "the seams were refused")
				assert(mesh:RecalculateNormals(), "the normals were refused")
			end
		end)
		waiting -= 1
		if not taken then
			table.insert(refused, name)
			warn(`{name}: {why}`)
		end
	end
	waiting += 1
	sent += 1
	if sent % TOGETHER == 0 then
		upload()
	else
		task.spawn(upload)
	end
	return { Id = mesh.ContentId, Low = b.Low, High = b.High, Triangles = b.Corners // 3 }
end

-- A part that shows a shape. `at` is where the shape's own zero goes, `scale` is for each of its axes.
function Mesh.Part(name: string, shape: Shape, material: Material, at: CFrame, parent: Instance?, scale: Vector3?): MeshPart
	local grow = scale or Vector3.one
	local part = Instance.new("MeshPart")
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	part.CanTouch = false
	part.CanQuery = false
	part.Size = ((shape.High - shape.Low) * grow):Max(Vector3.one * 0.001)
	part.CFrame = at * CFrame.new((shape.High + shape.Low) * 0.5 * grow)
	part.MeshId = shape.Id
	part.Color = Color3.new(1, 1, 1)
	part.MaterialInstance = material
	if parent then
		part.Parent = parent
	end
	return part
end

-- A number from 0 to 1 that depends on whole numbers alone.
function Mesh.Chance(seed: number, index: number, salt: number?): number
	local h = bit32.bxor(
		(seed * 73856093) % 4294967296,
		(index * 19349663 + 0x9e37) % 4294967296,
		((salt or 0) * 83492791) % 4294967296
	)
	h = (bit32.bxor(h, bit32.rshift(h, 13)) % 65536 * 40503 + bit32.rshift(h, 16) * 30011) % 4294967296
	h = bit32.bxor(h, bit32.rshift(h, 11))
	return (h * 0.6180339887 + index * 0.7548776662) % 1
end

return Mesh
