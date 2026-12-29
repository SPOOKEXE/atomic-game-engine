--!strict
-- Collects shapes into one vertex buffer, so the whole cabin is one mesh and everything in it that moves another.
--
-- Every vertex carries what the cabin's shader asks for: channel 0 is its place at rest and its material, channel 1 is
-- how open it lies to light, how worn it is, and two free numbers, channel 2 is what it sees of the windows. Set `Material`, `Joint`, `Open` and `Wear` before a
-- shape; they hold until set again.

local Pace = require(script.Parent.Parent.RallyShared.Pace)

local Builder = {}
Builder.__index = Builder

local STRIDE = 88
-- Microseconds that a vertex costs, for `Pace`: to make, with its share of the triangles, and to hand over.
local VERTEX = 1.1
Builder.PACKED = 0.25
-- The mesh's box is this far each way from the car's origin, so a part of twice that size shows it at its own scale.
Builder.HALF = 2.2

export type Weights = { [number]: number } -- bone to share
export type Path = { Vector3 }
type Fields = {
	Bytes: buffer,
	Count: number,
	Corners: { number },
	Place: CFrame,
	Material: number,
	Joint: number,
	Open: number,
	Wear: number,
	Free: number,
	Skin: ((at: Vector3) -> Weights)?,
}
export type Builder = typeof(setmetatable({} :: Fields, Builder))

function Builder.new(): Builder
	local fields: Fields = {
		Bytes = buffer.create(STRIDE * 4096),
		Count = 0,
		Corners = {},
		Place = CFrame.identity,
		Material = 0,
		Joint = 0,
		Open = 1,
		Wear = 0,
		Free = 0,
		Skin = nil,
	}
	return setmetatable(fields, Builder)
end

-- Adds a vertex given in `Place` and returns its index, counted from zero.
function Builder.Vertex(self: Builder, at: Vector3, normal: Vector3, u: number, v: number, open: number?, wear: number?): number
	Pace.Spend(VERTEX)
	local index = self.Count
	local bytes = self.Bytes
	local offset = index * STRIDE
	if offset + STRIDE > buffer.len(bytes) then
		local grown = buffer.create(buffer.len(bytes) * 2)
		buffer.copy(grown, 0, bytes)
		bytes = grown
		self.Bytes = grown
	end
	local place = self.Place
	at = place:PointToWorldSpace(at)
	normal = place:VectorToWorldSpace(normal)
	buffer.writef32(bytes, offset, at.X)
	buffer.writef32(bytes, offset + 4, at.Y)
	buffer.writef32(bytes, offset + 8, at.Z)
	buffer.writef32(bytes, offset + 12, normal.X)
	buffer.writef32(bytes, offset + 16, normal.Y)
	buffer.writef32(bytes, offset + 20, normal.Z)
	buffer.writef32(bytes, offset + 24, u)
	buffer.writef32(bytes, offset + 28, v)
	if self.Skin ~= nil then
		self:Weigh(offset, self.Skin(at))
	else
		buffer.writeu16(bytes, offset + 32, self.Joint)
		buffer.writef32(bytes, offset + 40, 1)
	end
	buffer.writef32(bytes, offset + 56, at.X)
	buffer.writef32(bytes, offset + 60, at.Y)
	buffer.writef32(bytes, offset + 64, at.Z)
	buffer.writef32(bytes, offset + 68, self.Material)
	buffer.writef32(bytes, offset + 72, open or self.Open)
	buffer.writef32(bytes, offset + 76, wear or self.Wear)
	buffer.writef32(bytes, offset + 80, self.Free)
	self.Count = index + 1
	return index
end

-- Writes the four largest shares.
function Builder.Weigh(self: Builder, offset: number, weights: Weights)
	for slot = 0, 3 do
		local best, most = -1, 0.004
		for joint, share in weights do
			if share > most then
				best, most = joint, share
			end
		end
		if best < 0 then
			break
		end
		buffer.writeu16(self.Bytes, offset + 32 + slot * 2, best)
		buffer.writef32(self.Bytes, offset + 40 + slot * 4, most)
		weights[best] = 0
	end
end

function Builder.Triangle(self: Builder, a: number, b: number, c: number)
	local corners = self.Corners
	local size = #corners
	corners[size + 1], corners[size + 2], corners[size + 3] = a, b, c
end

function Builder.Quad(self: Builder, a: number, b: number, c: number, d: number)
	self:Triangle(a, b, c)
	self:Triangle(a, c, d)
end

-- Repeats what was added since `vertex` and `corner` on the other side of the car, with `moved` naming the other side's
-- joints.
function Builder.Mirror(self: Builder, vertex: number, corner: number, moved: (joint: number) -> number)
	local shift = self.Count - vertex
	local last = self.Count - 1
	for index = vertex, last do
		self:Vertex(Vector3.zero, Vector3.yAxis, 0, 0)
		local bytes = self.Bytes
		local from, to = index * STRIDE, (index + shift) * STRIDE
		buffer.copy(bytes, to, bytes, from, STRIDE)
		for _, field in { 0, 12, 56 } do
			buffer.writef32(bytes, to + field, -buffer.readf32(bytes, from + field))
		end
		for slot = 0, 3 do
			if buffer.readf32(bytes, from + 40 + slot * 4) > 0 then
				buffer.writeu16(bytes, to + 32 + slot * 2, moved(buffer.readu16(bytes, from + 32 + slot * 2)))
			end
		end
	end
	local corners = self.Corners
	for index = corner + 1, #corners, 3 do
		self:Triangle(corners[index] + shift, corners[index + 2] + shift, corners[index + 1] + shift)
	end
end

export type GridOptions = {
	Wrap: boolean?, -- the last column meets the first
	Flip: boolean?, -- which side is out
	Open: ((u: number, v: number) -> number)?,
	Wear: ((u: number, v: number) -> number)?,
	Normal: ((u: number, v: number) -> Vector3)?, -- where the sheet goes on in another one, whose points it can not see
	Scale: Vector2?, -- what the texture coordinates reach at the far edges
}

-- A smooth sheet of `rows` by `columns` steps through `shape(u, v)`, both 0 to 1. Its normals come from its own points.
function Builder.Grid(self: Builder, rows: number, columns: number, shape: (u: number, v: number) -> Vector3, options: GridOptions?)
	local how: GridOptions = options or {}
	local points = table.create((rows + 1) * (columns + 1), Vector3.zero)
	for row = 0, rows do
		for column = 0, columns do
			points[row * (columns + 1) + column + 1] = shape(column / columns, row / rows)
		end
	end
	local function At(row: number, column: number): Vector3
		if how.Wrap then
			column %= columns
		else
			column = math.clamp(column, 0, columns)
		end
		return points[math.clamp(row, 0, rows) * (columns + 1) + column + 1]
	end
	local scale = how.Scale or Vector2.new(1, 1)
	local first = self.Count
	for row = 0, rows do
		for column = 0, columns do
			local across = At(row, column + 1) - At(row, column - 1)
			local down = At(row + 1, column) - At(row - 1, column)
			local normal = across:Cross(down)
			if normal.Magnitude < 1e-12 then
				-- A row drawn into one point: its neighbour's direction will do.
				local inner = if row == 0 then 1 else row - 1
				normal = (At(inner, column + 1) - At(inner, column - 1)):Cross(At(inner + 1, column) - At(inner - 1, column))
			end
			normal = if normal.Magnitude > 1e-12 then normal.Unit else Vector3.yAxis
			if how.Flip then
				normal = -normal
			end
			local u, v = column / columns, row / rows
			if how.Normal ~= nil then
				normal = how.Normal(u, v)
			end
			self:Vertex(
				points[row * (columns + 1) + column + 1],
				normal,
				u * scale.X,
				v * scale.Y,
				if how.Open ~= nil then self.Open * how.Open(u, v) else nil,
				if how.Wear ~= nil then how.Wear(u, v) else nil
			)
		end
	end
	for row = 0, rows - 1 do
		for column = 0, columns - 1 do
			local a = first + row * (columns + 1) + column
			local b, c, d = a + 1, a + columns + 2, a + columns + 1
			if how.Flip then
				self:Quad(a, d, c, b)
			else
				self:Quad(a, b, c, d)
			end
		end
	end
end

-- Catmull-Rom through the points, `steps` to each piece.
function Builder.Smooth(points: Path, steps: number): Path
	local out: Path = {}
	for index = 1, #points - 1 do
		local a = points[math.max(index - 1, 1)]
		local b, c = points[index], points[index + 1]
		local d = points[math.min(index + 2, #points)]
		for step = 0, steps - 1 do
			local t = step / steps
			table.insert(
				out,
				0.5 * (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t ^ 2 + (3 * b - a - 3 * c + d) * t ^ 3)
			)
		end
	end
	table.insert(out, points[#points])
	return out
end

-- Rounds the inner corners of a path, as a bender does with a tube.
function Builder.Bend(points: Path, radius: number, steps: number): Path
	local out: Path = { points[1] }
	for index = 2, #points - 1 do
		local corner = points[index]
		local before, after = points[index - 1] - corner, points[index + 1] - corner
		local reach = math.min(radius, before.Magnitude * 0.45, after.Magnitude * 0.45)
		local from, to = corner + before.Unit * reach, corner + after.Unit * reach
		for step = 0, steps do
			local t = step / steps
			table.insert(out, from:Lerp(corner, t):Lerp(corner:Lerp(to, t), t) :: Vector3)
		end
	end
	table.insert(out, points[#points])
	return out
end

export type TubeOptions = {
	Radius: ((share: number) -> number)?, -- times the radius
	Flat: number?, -- the width across `Side` times the height
	Side: Vector3?, -- what the section's first axis leans to
	Caps: boolean?,
	Bumps: ((share: number, angle: number) -> number)?, -- metres added to the radius
	Open: ((share: number, angle: number) -> number)?,
	Around: number?, -- how often the texture goes round, 1 by default
}

-- A tube along the path. Its texture runs in metres: V along it, U round it.
function Builder.Tube(self: Builder, path: Path, radius: number, sides: number, options: TubeOptions?)
	local how: TubeOptions = options or {}
	local count = #path
	local lengths = { 0 }
	for index = 2, count do
		lengths[index] = lengths[index - 1] + (path[index] - path[index - 1]).Magnitude
	end
	local total = lengths[count]
	local frames: { CFrame } = table.create(count, CFrame.identity)
	local side = how.Side or (if math.abs((path[2] - path[1]).Unit.Y) > 0.9 then Vector3.xAxis else Vector3.yAxis)
	for index = 1, count do
		local ahead = (path[math.min(index + 1, count)] - path[math.max(index - 1, 1)]).Unit
		side = (side - ahead * side:Dot(ahead)).Unit
		frames[index] = CFrame.fromMatrix(path[index], side, ahead:Cross(side), ahead)
	end
	local flat = how.Flat or 1
	self:Grid(count - 1, sides, function(u, v)
		local index = math.round(v * (count - 1)) + 1
		local angle = u * 2 * math.pi
		local share = lengths[index] / total
		local reach = radius * (if how.Radius ~= nil then how.Radius(share) else 1)
		if how.Bumps ~= nil then
			reach += how.Bumps(share, angle)
		end
		return frames[index]:PointToWorldSpace(Vector3.new(math.cos(angle) * reach * flat, math.sin(angle) * reach, 0))
	end, {
		Wrap = true,
		Open = if how.Open ~= nil
			then function(u: number, v: number): number
				return (how.Open :: any)(lengths[math.round(v * (count - 1)) + 1] / total, u * 2 * math.pi)
			end
			else nil,
		Scale = Vector2.new(how.Around or 1, total),
	})
	if how.Caps then
		for _, last in { false, true } do
			local index = if last then count else 1
			local reach = radius * (if how.Radius ~= nil then how.Radius(if last then 1 else 0) else 1)
			local frame = frames[index]
			local out = if last then frame.ZVector else -frame.ZVector
			local middle = self:Vertex(frame.Position + out * reach * 0.12, out, 0.5, 0)
			local start = self.Count
			for step = 0, sides do
				local angle = step / sides * 2 * math.pi
				self:Vertex(frame:PointToWorldSpace(Vector3.new(math.cos(angle) * reach * flat, math.sin(angle) * reach, 0)), out, step / sides, 0)
			end
			for step = 0, sides - 1 do
				if last then
					self:Triangle(middle, start + step, start + step + 1)
				else
					self:Triangle(middle, start + step + 1, start + step)
				end
			end
		end
	end
end

-- A box with rounded edges, `size` over all.
function Builder.Box(self: Builder, place: CFrame, size: Vector3, bevel: number, steps: number?)
	local kept = self.Place
	self.Place = kept * place
	local half = size / 2
	bevel = math.min(bevel, half.X, half.Y, half.Z)
	local cuts = steps or 2
	local axes = { Vector3.xAxis, Vector3.yAxis, Vector3.zAxis }
	for axis = 1, 3 do
		local across, up, out = axes[axis % 3 + 1], axes[(axis + 1) % 3 + 1], axes[axis]
		local width, height, depth = half:Dot(across), half:Dot(up), half:Dot(out)
		local function Lines(reach: number): { number }
			local lines: { number } = {}
			for step = 0, cuts do
				table.insert(lines, -reach + bevel * step / cuts)
			end
			for step = 0, cuts do
				table.insert(lines, reach - bevel * (1 - step / cuts))
			end
			return lines
		end
		local columns, rows = Lines(width), Lines(height)
		for _, sign in { 1, -1 } do
			local first = self.Count
			for _, y in rows do
				for _, x in columns do
					local outer = across * x + up * y + out * (depth * sign)
					local inner = across * math.clamp(x, bevel - width, width - bevel)
						+ up * math.clamp(y, bevel - height, height - bevel)
						+ out * ((depth - bevel) * sign)
					local normal = (outer - inner).Unit
					local edge = if normal:Dot(out * sign) < 0.98 then 1 else 0
					self:Vertex(inner + normal * bevel, normal, x + width, y + height, nil, math.max(self.Wear * edge, 0))
				end
			end
			for row = 0, #rows - 2 do
				for column = 0, #columns - 2 do
					local a = first + row * #columns + column
					local b, c, d = a + 1, a + #columns + 1, a + #columns
					if sign > 0 then
						self:Quad(a, b, c, d)
					else
						self:Quad(a, d, c, b)
					end
				end
			end
		end
	end
	self.Place = kept
end

-- A turned shape: `profile` is pairs of radius and height up `place`'s Y. A point given twice makes a sharp edge.
function Builder.Turn(self: Builder, place: CFrame, profile: { Vector2 }, sides: number)
	local kept = self.Place
	self.Place = kept * place
	for index = 1, #profile - 1 do
		local from, to = profile[index], profile[index + 1]
		if (to - from).Magnitude < 1e-7 then
			continue
		end
		local function Out(before: Vector2, after: Vector2): Vector2
			local along = after - before
			return Vector2.new(along.Y, -along.X).Unit
		end
		local own = Out(from, to)
		local function Shared(other: Vector2, otherNext: Vector2): Vector2
			return if (otherNext - other).Magnitude < 1e-7 then own else (own + Out(other, otherNext)).Unit
		end
		local start = if index > 1 then Shared(profile[index - 1], from) else own
		local finish = if index < #profile - 1 then Shared(to, profile[index + 2]) else own
		local first = self.Count
		for step = 0, sides do
			local angle = step / sides * 2 * math.pi
			local cos, sin = math.cos(angle), math.sin(angle)
			self:Vertex(Vector3.new(from.X * cos, from.Y, from.X * sin), Vector3.new(start.X * cos, start.Y, start.X * sin), step / sides, from.Y)
			self:Vertex(Vector3.new(to.X * cos, to.Y, to.X * sin), Vector3.new(finish.X * cos, finish.Y, finish.X * sin), step / sides, to.Y)
		end
		for step = 0, sides - 1 do
			local a = first + step * 2
			self:Quad(a, a + 1, a + 3, a + 2)
		end
	end
	self.Place = kept
end

-- A flat card on `place`'s XY plane, facing its +Z, with its texture between the two corners given.
function Builder.Card(self: Builder, place: CFrame, width: number, height: number, from: Vector2, to: Vector2)
	local kept = self.Place
	self.Place = kept * place
	local a = self:Vertex(Vector3.new(-width / 2, -height / 2, 0), Vector3.zAxis, from.X, to.Y)
	local b = self:Vertex(Vector3.new(width / 2, -height / 2, 0), Vector3.zAxis, to.X, to.Y)
	local c = self:Vertex(Vector3.new(width / 2, height / 2, 0), Vector3.zAxis, to.X, from.Y)
	local d = self:Vertex(Vector3.new(-width / 2, height / 2, 0), Vector3.zAxis, from.X, from.Y)
	self:Quad(a, b, c, d)
	self.Place = kept
end

-- Shares everything out among the bones, each one's into a builder of its own in that bone's frame, so nothing bends: a
-- mesh that bends is posed again each frame for the traced light, and a stiff one never is.
--
-- A triangle goes to every bone that has a fair share in it. Where another bone has more, the skin sinks by up to
-- `depth(bone)` metres. So each piece goes on under its neighbour, and no gap opens when the joint turns.
function Builder.Split(self: Builder, rest: { [number]: CFrame }, depth: (bone: number) -> number): { [number]: Builder }
	local bytes, corners = self.Bytes, self.Corners
	local out: { [number]: Builder } = {}
	local placed: { [number]: { [number]: number } } = {}
	local shares: { [number]: number } = {}
	for corner = 1, #corners, 3 do
		table.clear(shares)
		for step = 0, 2 do
			local offset = corners[corner + step] * STRIDE
			for slot = 0, 3 do
				local share = buffer.readf32(bytes, offset + 40 + slot * 4)
				if share > 0 then
					local bone = buffer.readu16(bytes, offset + 32 + slot * 2)
					shares[bone] = (shares[bone] or 0) + share
				end
			end
		end
		for bone, share in shares do
			if share < 0.45 then
				continue
			end
			local to, known = out[bone], placed[bone]
			if to == nil then
				to, known = Builder.new(), {}
				to.Place = (rest[bone] or CFrame.identity):Inverse()
				out[bone], placed[bone] = to, known
			end
			local list = to.Corners
			local size = #list
			for step = 0, 2 do
				local from = corners[corner + step]
				local index = known[from]
				if index == nil then
					local own, most = 0, 0
					for slot = 0, 3 do
						local held = buffer.readf32(bytes, from * STRIDE + 40 + slot * 4)
						most = math.max(most, held)
						if held > 0 and buffer.readu16(bytes, from * STRIDE + 32 + slot * 2) == bone then
							own = held
						end
					end
					index = to:Copy(self, from, depth(bone) * math.max(1 - own / most - 0.3, 0) / 0.7)
					known[from] = index
				end
				list[size + step + 1] = index
			end
		end
	end
	return out
end

-- Adds a vertex of another builder, sunk so many metres and moved by `Place`. What the shader reads of it stays as it
-- was.
function Builder.Copy(self: Builder, from: Builder, index: number, sunk: number): number
	local source = index * STRIDE
	local function Read(offset: number): Vector3
		return Vector3.new(
			buffer.readf32(from.Bytes, source + offset),
			buffer.readf32(from.Bytes, source + offset + 4),
			buffer.readf32(from.Bytes, source + offset + 8)
		)
	end
	local normal = Read(12)
	local made = self:Vertex(Read(0) - normal * sunk, normal, 0, 0)
	buffer.copy(self.Bytes, made * STRIDE + 24, from.Bytes, source + 24, STRIDE - 24)
	return made
end

-- Makes the engine's mesh. Two more points that no triangle uses give the mesh its known box. `light` holds what the
-- vertices see of the windows, four floats each, in channel 2; without it they see all, less what `Open` says. `hung` ties
-- every vertex to the one bone of a skinned part.
function Builder.Finish(self: Builder, name: string, parent: Instance, light: buffer?, hung: boolean?): EditableMesh
	self.Place = CFrame.identity
	self.Skin = nil
	self:Vertex(-Vector3.one * Builder.HALF, Vector3.yAxis, 0, 0)
	self:Vertex(Vector3.one * Builder.HALF, Vector3.yAxis, 0, 0)
	local order = buffer.create(#self.Corners * 4)
	for index, corner in self.Corners do
		buffer.writeu32(order, (index - 1) * 4, corner)
	end
	local layout: any = {
		VertexCount = self.Count,
		IndexFormat = "u32",
		Stride = STRIDE,
		Position = 0,
		Normal = 12,
		UV = 24,
		Attribute0 = 56,
		Attribute1 = 72,
	}
	local bytes = buffer.create(self.Count * STRIDE)
	buffer.copy(bytes, 0, self.Bytes, 0, self.Count * STRIDE)
	if hung then
		layout.Joints, layout.Weights = 32, 40
		for index = 0, self.Count - 1 do
			buffer.fill(bytes, index * STRIDE + 32, 0, 24)
			buffer.writef32(bytes, index * STRIDE + 40, 1)
		end
	end
	local mesh = Instance.new("EditableMesh")
	mesh.Name = name
	mesh.Parent = parent
	assert(mesh:SetGeometryFromBuffer(layout, bytes, order), `{name}: the geometry was refused`)
	local seen = light or buffer.create(self.Count * 16)
	if light == nil then
		for index = 0, self.Count - 1 do
			for place = 0, 2 do
				buffer.writef32(seen, index * 16 + place * 4, 1)
			end
			buffer.copy(seen, index * 16 + 12, bytes, index * STRIDE + 72, 4)
		end
	end
	assert(mesh:SetVertexStreamFromBuffer("Attribute2", seen), `{name}: the light was refused`)
	return mesh
end

return Builder
