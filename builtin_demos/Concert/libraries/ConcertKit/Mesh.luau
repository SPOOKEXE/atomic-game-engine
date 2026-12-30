--!native
--!strict
--!optimize 2
-- Meshes put together point by point in one buffer, made once and shared by every copy.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Mesh = {}

-- Position, normal, coordinates and three free rows of four numbers, which a shader reads as
-- `Attributes[0]` to `[2]`. Colour goes there too: every colour of a mesh's own `Color` is a draw call.
local STRIDE = 80

-- Out, right and up of the six sides of a box.
local FACES = {
	{ Vector3.xAxis, -Vector3.zAxis, Vector3.yAxis },
	{ -Vector3.xAxis, Vector3.zAxis, Vector3.yAxis },
	{ Vector3.yAxis, Vector3.xAxis, -Vector3.zAxis },
	{ -Vector3.yAxis, Vector3.xAxis, Vector3.zAxis },
	{ Vector3.zAxis, Vector3.xAxis, Vector3.yAxis },
	{ -Vector3.zAxis, -Vector3.xAxis, Vector3.yAxis },
}
local CORNERS = { Vector2.new(-1, -1), Vector2.new(1, -1), Vector2.new(1, 1), Vector2.new(-1, 1) }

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

-- Adds a point and returns its number, from 0.
function Mesh.Point(b: Builder, at: Vector3, normal: Vector3, u: number?, v: number?): number
	local index = b.Count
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

-- A box between two corners of its own frame. UVs are in metres.
function Mesh.Box(b: Builder, at: CFrame, size: Vector3)
	local half = size / 2
	for _, face in FACES do
		local out, right, up = face[1], face[2], face[3]
		local middle = out * half
		local wide, tall = math.abs((right * size):Dot(Vector3.one)), math.abs((up * size):Dot(Vector3.one))
		local normal = at:VectorToWorldSpace(out)
		local first = 0
		for index, corner in CORNERS do
			local place = middle + right * half * corner.X + up * half * corner.Y
			local point = Mesh.Point(b, at:PointToWorldSpace(place), normal, corner.X * wide / 2, corner.Y * tall / 2)
			if index == 1 then
				first = point
			end
		end
		Mesh.Triangle(b, first, first + 1, first + 2)
		Mesh.Triangle(b, first, first + 2, first + 3)
	end
end

-- A round bar from one place to another, `sides` flat faces shaded round. `caps` closes its ends.
function Mesh.Bar(b: Builder, from: Vector3, to: Vector3, thick: number, sides: number?, caps: boolean?, thin: number?)
	local count = sides or 6
	local way = to - from
	local along = way.Unit
	local side = (if math.abs(along.Y) > 0.9 then Vector3.xAxis else Vector3.yAxis):Cross(along).Unit
	local up = along:Cross(side)
	local ends = { thick, thin or thick }
	local first = b.Count
	for index, radius in ends do
		local centre = if index == 1 then from else to
		for step = 0, count do
			local turn = step / count * 2 * math.pi
			local out = side * math.cos(turn) + up * math.sin(turn)
			Mesh.Point(b, centre + out * radius, out, step / count, if index == 1 then 0 else way.Magnitude)
		end
	end
	Mesh.Grid(b, first, count + 1, 2)
	if caps then
		for index, radius in ends do
			local centre = if index == 1 then from else to
			local out = if index == 1 then -along else along
			local middle = Mesh.Point(b, centre, out, 0, 0)
			for step = 0, count do
				local turn = step / count * 2 * math.pi
				Mesh.Point(b, centre + (side * math.cos(turn) + up * math.sin(turn)) * radius, out, 0, 0)
				if step > 0 then
					if index == 1 then
						Mesh.Triangle(b, middle, middle + step + 1, middle + step)
					else
						Mesh.Triangle(b, middle, middle + step, middle + step + 1)
					end
				end
			end
		end
	end
end

-- Turns a line of radius and height about the Y axis of `at`. Points run from the bottom up.
function Mesh.Turn(b: Builder, at: CFrame, line: { Vector2 }, sides: number)
	local first = b.Count
	for index, point in line do
		local before, after = line[math.max(index - 1, 1)], line[math.min(index + 1, #line)]
		local way = after - before
		local slope = if way.Magnitude > 1e-6 then Vector2.new(way.Y, -way.X).Unit else Vector2.new(1, 0)
		for step = 0, sides do
			local turn = -step / sides * 2 * math.pi
			local x, z = math.cos(turn), math.sin(turn)
			Mesh.Point(
				b,
				at:PointToWorldSpace(Vector3.new(x * point.X, point.Y, z * point.X)),
				at:VectorToWorldSpace(Vector3.new(x * slope.X, slope.Y, z * slope.X)),
				step / sides,
				index / #line
			)
		end
	end
	Mesh.Grid(b, first, sides + 1, #line)
end

-- A flat outline of the XY plane, drawn counter-clockwise, given a thickness along Z with its edge rounded by `soft`.
-- `middle` is a place inside from which all of the outline can be seen.
function Mesh.Plate(b: Builder, at: CFrame, outline: { Vector2 }, middle: Vector2, thick: number, soft: number)
	local count = #outline
	local outs: { Vector2 } = {}
	for index, point in outline do
		local before, after = outline[(index - 2) % count + 1], outline[index % count + 1]
		local way = (after - before).Unit
		outs[index] = Vector2.new(way.Y, -way.X)
	end
	-- Rows of points from the front face over the edge to the back face.
	local rows: { { number } } = {
		{ -soft, thick / 2, 1, 0 },
		{ -soft * 0.3, thick / 2 - soft * 0.3, 0.7, 0.7 },
		{ 0, thick / 2 - soft, 0, 1 },
		{ 0, -thick / 2 + soft, 0, 1 },
		{ -soft * 0.3, -thick / 2 + soft * 0.3, -0.7, 0.7 },
		{ -soft, -thick / 2, -1, 0 },
	}
	local first = b.Count
	for _, row in rows do
		for index = 1, count + 1 do
			local k = (index - 1) % count + 1
			local place = outline[k] + outs[k] * row[1]
			local normal = Vector3.new(outs[k].X * row[4], outs[k].Y * row[4], row[3])
			Mesh.Point(b, at:PointToWorldSpace(Vector3.new(place.X, place.Y, row[2])), at:VectorToWorldSpace(normal), place.X, place.Y)
		end
	end
	Mesh.Grid(b, first, count + 1, #rows, true)
	for side = 0, 1 do
		local row = first + side * (#rows - 1) * (count + 1)
		local out = if side == 0 then Vector3.zAxis else -Vector3.zAxis
		local centre = Mesh.Point(b, at:PointToWorldSpace(Vector3.new(middle.X, middle.Y, thick / 2 * out.Z)), at:VectorToWorldSpace(out), middle.X, middle.Y)
		for index = 0, count - 1 do
			if side == 0 then
				Mesh.Triangle(b, centre, row + index, row + index + 1)
			else
				Mesh.Triangle(b, centre, row + index + 1, row + index)
			end
		end
	end
end

-- Four chords with braces between them, the way stage trusses are made. `wide` is from chord to chord.
function Mesh.Truss(b: Builder, from: Vector3, to: Vector3, wide: number, thick: number, step: number?)
	local way = to - from
	local along = way.Unit
	local side = (if math.abs(along.Y) > 0.9 then Vector3.xAxis else Vector3.yAxis):Cross(along).Unit * wide / 2
	local up = along:Cross(side)
	local corners = { side + up, side - up, -side - up, -side + up }
	for _, corner in corners do
		Mesh.Bar(b, from + corner, to + corner, thick, 6)
	end
	local count = math.max(1, math.round(way.Magnitude / (step or wide)))
	for index = 0, count - 1 do
		local a, c = from + way * (index / count), from + way * ((index + 1) / count)
		for face = 1, 4 do
			local one, two = corners[face], corners[face % 4 + 1]
			if (index + face) % 2 == 0 then
				one, two = two, one
			end
			Mesh.Bar(b, a + one, c + two, thick * 0.55, 4)
		end
	end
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

-- An unseen anchored part for a lamp or a sound to sit in.
function Mesh.Holder(at: Vector3, parent: Instance): Part
	local part = Instance.new("Part")
	part.Name = "Holder"
	part.Anchored = true
	part.CanCollide = false
	part.CanTouch = false
	part.CanQuery = false
	part.CastShadow = false
	part.Transparency = 1
	part.Size = Vector3.one * 0.1
	part.Position = at
	part.Parent = parent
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
