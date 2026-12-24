--!strict
--!native
-- Shapes with bevels that catch the light. All write into a Batch, in metres, at a
-- CFrame of the batch's space. "tris" in a comment is at Detail 1.

local Mesh = require(script.Parent.Mesh)
type Batch = Mesh.Batch
type Bag = Mesh.Bag

-- One point of an outline that is swept or turned: its place, the way out of the
-- surface there, and how much of an edge it is.
export type Corner = { X: number, Y: number, NX: number, NY: number, Edge: number }
export type Outline = { Corner }

-- A piece of flat or bent ground to put things on. At(u, v, h) is a place u along, v
-- across and h above it, in metres from its corner, with +Z out of the ground.
export type Patch = {
	Width: number,
	Height: number,
	At: (u: number, v: number, h: number) -> CFrame,
	-- The longest straight piece along u that still looks round.
	Step: number,
}

local Shapes = {}

local function SidesFor(batch: Batch, radius: number): number
	local sides = if radius < 0.012 then 6 elseif radius < 0.05 then 10 elseif radius < 0.3 then 16 elseif radius < 1.5 then 28 else 48
	return math.max(4, math.ceil(sides * batch.Detail))
end

-- Outlines -------------------------------------------------------------------

-- A rectangle with round corners, turning left seen from +Z.
function Shapes.RoundedOutline(width: number, height: number, radius: number, steps: number): Outline
	local outline: Outline = {}
	local x, y = width / 2 - radius, height / 2 - radius
	for quarter, centre in { Vector2.new(x, y), Vector2.new(-x, y), Vector2.new(-x, -y), Vector2.new(x, -y) } do
		for step = 0, steps do
			local angle = (quarter - 1 + step / steps) * math.pi / 2
			local nx, ny = math.cos(angle), math.sin(angle)
			table.insert(outline, { X = centre.X + nx * radius, Y = centre.Y + ny * radius, NX = nx, NY = ny, Edge = 0 })
		end
	end
	return outline
end

-- Straight sides through `points`, turning left seen from +Z, with each corner cut by
-- `bevel`. The cut runs from one side's normal to the next, so it shades as round.
function Shapes.BevelledOutline(points: { Vector2 }, bevel: number, closed: boolean): Outline
	local outline: Outline = {}
	local count = #points
	for index = 1, if closed then count else count - 1 do
		local a, b = points[index], points[index % count + 1]
		local side = b - a
		local long = side.Magnitude
		local way = side / long
		local nx, ny = way.Y, -way.X
		local function put(at: number, edge: number)
			local p = a + way * at
			table.insert(outline, { X = p.X, Y = p.Y, NX = nx, NY = ny, Edge = edge })
		end
		local cut = math.min(bevel, long * 0.45)
		local first = if closed or index > 1 then cut else 0
		local last = if closed or index < count - 1 then cut else 0
		-- The worn band beside a bevel is three times as wide as it. A side too narrow for two
		-- bands is all edge, and wears less, or it would lose its paint from end to end.
		local wide = long > cut * 9
		local worn = if wide then 1 else 0.8
		put(first, if first > 0 then worn else 0)
		if wide then
			if first > 0 then
				put(cut * 4, 0)
			end
			if last > 0 then
				put(long - cut * 4, 0)
			end
		end
		put(long - last, if last > 0 then worn else 0)
	end
	return outline
end

-- Turns an outline inside out: for walls seen from within.
function Shapes.Inward(outline: Outline): Outline
	local turned: Outline = {}
	for index = #outline, 1, -1 do
		local c = outline[index]
		table.insert(turned, { X = c.X, Y = c.Y, NX = -c.NX, NY = -c.NY, Edge = c.Edge })
	end
	return turned
end

-- Sweeping and turning -------------------------------------------------------

export type SweepOptions = {
	-- The outline meets its own start (true unless said).
	Closed: boolean?,
	-- Flat ends over a bulging outline.
	Caps: boolean?,
	-- How sheltered from light and wear the piece is, 0 to 1.
	Shelter: number?,
}

-- Sweeps an outline along `frames`, whose +Z is the way forward. `along` holds the
-- metres at each frame. 2 tris for each side of the outline and step of the path.
function Shapes.Sweep(batch: Batch, surface: string, frames: { CFrame }, along: { number }, outline: Outline, options: SweepOptions?)
	local choice: SweepOptions = options or {}
	local closed = choice.Closed ~= false
	local shelter = choice.Shelter or 0
	local bag = Mesh.Bag(batch, surface)
	local seed = batch.Seed
	local sides = #outline
	local columns = if closed then sides + 1 else sides
	local round: { number } = table.create(columns, 0)
	for side = 2, columns do
		local a, b = outline[side - 1], outline[(side - 1) % sides + 1]
		round[side] = round[side - 1] + math.sqrt((a.X - b.X) ^ 2 + (a.Y - b.Y) ^ 2)
	end
	local first = bag.VertexCount
	for step, place in frames do
		local frame = batch.Frame * place
		local x, y, at = frame.XVector, frame.YVector, frame.Position
		for column = 1, columns do
			local corner = outline[(column - 1) % sides + 1]
			Mesh.Vertex(
				bag,
				at + x * corner.X + y * corner.Y,
				x * corner.NX + y * corner.NY,
				along[step],
				round[column],
				seed,
				corner.Edge,
				shelter
			)
		end
	end
	for step = 0, #frames - 2 do
		for side = 0, columns - 2 do
			local a = first + step * columns + side
			Mesh.Quad(bag, a, a + 1, a + columns + 1, a + columns)
		end
	end
	if choice.Caps then
		for _, last in { false, true } do
			local frame = batch.Frame * frames[if last then #frames else 1]
			local normal = if last then frame.ZVector else -frame.ZVector
			local centre = Mesh.Vertex(bag, frame.Position, normal, 0, 0, seed, 0, shelter)
			local rim = bag.VertexCount
			for _, corner in outline do
				Mesh.Vertex(bag, frame:PointToWorldSpace(Vector3.new(corner.X, corner.Y, 0)), normal, corner.X, corner.Y, seed, 0.6, shelter)
			end
			for side = 0, sides - 1 do
				local a, b = rim + side, rim + (side + 1) % sides
				if last then
					Mesh.Triangle(bag, centre, a, b)
				else
					Mesh.Triangle(bag, centre, b, a)
				end
			end
		end
	end
end

-- Turns an outline round the Y axis of `at`: X is the radius. 2 tris for each side and
-- each piece of the outline. `turn` is the share of the circle, 1 unless said.
function Shapes.Lathe(batch: Batch, surface: string, at: CFrame, outline: Outline, sides: number?, turn: number?)
	local bag = Mesh.Bag(batch, surface)
	local frame = batch.Frame * at
	local seed = batch.Seed
	local widest = 0
	for _, corner in outline do
		widest = math.max(widest, corner.X)
	end
	local share = turn or 1
	local round = sides or SidesFor(batch, widest)
	local rows = #outline
	local first = bag.VertexCount
	local xAxis, yAxis, zAxis, origin = frame.XVector, frame.YVector, frame.ZVector, frame.Position
	for side = 0, round do
		local angle = side / round * math.pi * 2 * share
		local out = xAxis * math.cos(angle) + zAxis * math.sin(angle)
		local v = 0
		for row, corner in outline do
			if row > 1 then
				local before = outline[row - 1]
				v += math.sqrt((corner.X - before.X) ^ 2 + (corner.Y - before.Y) ^ 2)
			end
			Mesh.Vertex(
				bag,
				origin + out * corner.X + yAxis * corner.Y,
				out * corner.NX + yAxis * corner.NY,
				angle * widest,
				v,
				seed,
				corner.Edge,
				0
			)
		end
	end
	for side = 0, round - 1 do
		for row = 0, rows - 2 do
			local a = first + side * rows + row
			local low, high = outline[row + 1], outline[row + 2]
			-- At the axis one of the two triangles has no area.
			if low.X > 1e-6 then
				Mesh.Triangle(bag, a, a + 1, a + rows)
			end
			if high.X > 1e-6 then
				Mesh.Triangle(bag, a + 1, a + rows + 1, a + rows)
			end
		end
	end
end

export type CylinderOptions = { Bevel: number?, Sides: number?, Open: boolean?, Top: number? }

-- A cylinder along the Y axis of `at`, its middle there. Open leaves the ends away; Top
-- is another radius for the upper end. About 14 tris for each side.
function Shapes.Cylinder(batch: Batch, surface: string, at: CFrame, radius: number, height: number, options: CylinderOptions?)
	local choice: CylinderOptions = options or {}
	local top = choice.Top or radius
	local points = if choice.Open
		then { Vector2.new(radius, -height / 2), Vector2.new(top, height / 2) }
		else {
			Vector2.new(0, -height / 2),
			Vector2.new(radius, -height / 2),
			Vector2.new(top, height / 2),
			Vector2.new(0, height / 2),
		}
	local bevel = choice.Bevel or math.min(radius, height) * 0.08
	Shapes.Lathe(batch, surface, at, Shapes.BevelledOutline(points, bevel, false), choice.Sides)
end

-- A tank along the Y axis of `at`, `length` over all, with domed ends. 900 tris, 84 at Detail 0.25.
function Shapes.Tank(batch: Batch, surface: string, at: CFrame, radius: number, length: number, sides: number?)
	local outline: Outline = {}
	local steps = math.max(3, math.ceil(8 * batch.Detail))
	local straight = length / 2 - radius * 0.7
	for step = 0, steps do
		local angle = -math.pi / 2 + step / steps * math.pi / 2
		local way = Vector2.new(math.cos(angle) * 0.7, math.sin(angle)).Unit
		table.insert(outline, {
			X = math.cos(angle) * radius,
			Y = -straight + math.sin(angle) * radius * 0.7,
			NX = way.X,
			NY = way.Y,
			Edge = 0,
		})
	end
	for index = #outline, 1, -1 do
		local c = outline[index]
		table.insert(outline, { X = c.X, Y = -c.Y, NX = c.NX, NY = -c.NY, Edge = 0 })
	end
	Shapes.Lathe(batch, surface, at, outline, sides)
end

-- Boxes and plates -----------------------------------------------------------

-- The six ways out of a box: X, Y, Z and, three further on, the way against each.
type Edge = { Side: number, Other: number, Turned: boolean }
type Face = { Across: number, Up: number, Out: number, Edges: { Edge } }

-- What is the same for every box: each face with two ways across it whose cross product
-- points out, and the edges it makes. An edge lies between two faces and is made by one.
local function BoxFaces(): { Face }
	local ways = { Vector3.xAxis, Vector3.yAxis, Vector3.zAxis, -Vector3.xAxis, -Vector3.yAxis, -Vector3.zAxis }
	local order = Vector3.new(1, 2, 4)
	local faces: { Face } = {}
	for _, face in { { 1, 2, 3 }, { 4, 2, 6 }, { 3, 2, 4 }, { 6, 2, 1 }, { 1, 3, 5 }, { 1, 6, 2 } } do
		local across, up, out = face[1], face[2], face[3]
		local edges: { Edge } = {}
		for _, turn in { { across, up }, { up, across }, { (across + 2) % 6 + 1, up }, { (up + 2) % 6 + 1, across } } do
			local side, other = turn[1], turn[2]
			if ways[out]:Dot(order) < ways[side]:Dot(order) then
				table.insert(edges, { Side = side, Other = other, Turned = ways[other]:Cross(ways[side]):Dot(ways[out]) < 0 })
			end
		end
		table.insert(faces, { Across = across, Up = up, Out = out, Edges = edges })
	end
	return faces
end
local BOX = BoxFaces()

-- A box with every edge bevelled, its middle at `at`. 44 tris, or 140 when it is big
-- enough to wear at its edges; 12 without bevels below Detail 0.5.
function Shapes.Box(batch: Batch, surface: string, at: CFrame, size: Vector3, bevel: number?)
	local bag = Mesh.Bag(batch, surface)
	local frame = batch.Frame * at
	local seed = batch.Seed
	local least = math.min(size.X, size.Y, size.Z)
	local cut = math.min(bevel or math.clamp(least * 0.08, 0.002, 0.04), least * 0.45)
	local worn = batch.Detail >= 1 and least > cut * 11
	local x, y, z, middle = frame.XVector, frame.YVector, frame.ZVector, frame.Position
	local ways = { x, y, z, -x, -y, -z }
	local halfX, halfY, halfZ = size.X / 2, size.Y / 2, size.Z / 2
	local reach = { halfX, halfY, halfZ, halfX, halfY, halfZ }
	for index, face in BOX do
		local a, b, normal = ways[face.Across], ways[face.Up], ways[face.Out]
		local wide, tall, deep = reach[face.Across], reach[face.Up], reach[face.Out]
		local ground = middle + normal * deep
		-- Each face reads another part of the picture.
		local shift = index * 1.37
		-- Far off a bevel is thinner than a pixel.
		if batch.Detail < 0.5 then
			local one = Mesh.Vertex(bag, ground - a * wide - b * tall, normal, shift - wide, -tall, seed, 0.15, 0)
			Mesh.Vertex(bag, ground + a * wide - b * tall, normal, shift + wide, -tall, seed, 0.15, 0)
			Mesh.Vertex(bag, ground + a * wide + b * tall, normal, shift + wide, tall, seed, 0.15, 0)
			Mesh.Vertex(bag, ground - a * wide + b * tall, normal, shift - wide, tall, seed, 0.15, 0)
			Mesh.Quad(bag, one, one + 1, one + 2, one + 3)
			continue
		end
		local us, vs, edges: { number }
		if worn then
			us = { -wide + cut, -wide + cut * 5, wide - cut * 5, wide - cut }
			vs = { -tall + cut, -tall + cut * 5, tall - cut * 5, tall - cut }
			edges = { 0.75, 0, 0, 0.75 }
		else
			us, vs, edges = { -wide + cut, wide - cut }, { -tall + cut, tall - cut }, { 0.15, 0.15 }
		end
		local columns = #us
		local first = bag.VertexCount
		for row, v in vs do
			local line = ground + b * v
			for column, u in us do
				Mesh.Vertex(bag, line + a * u, normal, u + shift, v, seed, math.max(edges[row], edges[column]), 0)
			end
		end
		for row = 0, columns - 2 do
			for column = 0, columns - 2 do
				local corner = first + row * columns + column
				Mesh.Quad(bag, corner, corner + 1, corner + columns + 1, corner + columns)
			end
		end
		for _, edge in face.Edges do
			local side = ways[edge.Side]
			local far, long = reach[edge.Side], reach[edge.Other]
			local along = ways[edge.Other] * (long - cut)
			local near = ground + side * (far - cut)
			local low = ground + side * far - normal * cut
			local one = Mesh.Vertex(bag, near - along, normal, -long, 0, seed, 1, 0)
			local two = Mesh.Vertex(bag, near + along, normal, long, 0, seed, 1, 0)
			local three = Mesh.Vertex(bag, low - along, side, -long, cut * 1.4, seed, 1, 0)
			local four = Mesh.Vertex(bag, low + along, side, long, cut * 1.4, seed, 1, 0)
			if edge.Turned then
				Mesh.Quad(bag, one, three, four, two)
			else
				Mesh.Quad(bag, one, two, four, three)
			end
		end
	end
	if batch.Detail < 0.5 then
		return
	end
	for signX = -1, 1, 2 do
		for signY = -1, 1, 2 do
			for signZ = -1, 1, 2 do
				local inner = middle + x * (signX * (halfX - cut)) + y * (signY * (halfY - cut)) + z * (signZ * (halfZ - cut))
				local outX, outY, outZ = x * signX, y * signY, z * signZ
				local one = Mesh.Vertex(bag, inner + outX * cut, outX, 0, 0, seed, 1, 0)
				local two = Mesh.Vertex(bag, inner + outY * cut, outY, cut, 0, seed, 1, 0)
				local three = Mesh.Vertex(bag, inner + outZ * cut, outZ, 0, cut, seed, 1, 0)
				if signX * signY * signZ > 0 then
					Mesh.Triangle(bag, one, two, three)
				else
					Mesh.Triangle(bag, one, three, two)
				end
			end
		end
	end
end

-- Flat ground `width` by `height`, its middle at `at` and its outside +Z.
function Shapes.FlatPatch(at: CFrame, width: number, height: number): Patch
	return {
		Width = width,
		Height = height,
		Step = math.huge,
		At = function(u: number, v: number, h: number): CFrame
			return at * CFrame.new(u - width / 2, v - height / 2, h)
		end,
	}
end

-- Ground bent round the Z axis of `at`: u runs round from `from` degrees over `degrees`,
-- v along the axis. `inside` makes it the inner wall of a tunnel.
function Shapes.ArcPatch(at: CFrame, radius: number, from: number, degrees: number, height: number, inside: boolean?): Patch
	local start, turn = math.rad(from), math.rad(degrees)
	local way = if inside then -1 else 1
	return {
		Width = turn * radius,
		Height = height,
		Step = math.max(0.12, math.sqrt(8 * radius * radius * 0.0006)),
		At = function(u: number, v: number, h: number): CFrame
			local angle = if inside then start + turn - u / radius else start + u / radius
			local out = Vector3.new(math.cos(angle), math.sin(angle), 0)
			local forward = Vector3.new(-math.sin(angle), math.cos(angle), 0)
			return at
				* CFrame.fromMatrix(
					out * (radius + h * way) + Vector3.new(0, 0, v - height / 2),
					forward * way,
					Vector3.zAxis,
					out * way
				)
		end,
	}
end

-- Plates on patches: reused lists, as a hull has thousands of them.
local rowAt: { number }, rowHigh: { number }, rowSide: { number }, rowEdge: { number } = {}, {}, {}, {}
local columnAt: { number }, columnHigh: { number }, columnSide: { number }, columnEdge: { number } = {}, {}, {}, {}

local function Ladder(at: { number }, high: { number }, side: { number }, edge: { number }, from: number, to: number, height: number, cut: number, step: number, worn: boolean): number
	local count = 0
	local function put(place: number, h: number, facing: number, wear: number)
		count += 1
		at[count], high[count], side[count], edge[count] = place, h, facing, wear
	end
	put(from, 0, -1, 0)
	put(from, height - cut, -1, 1)
	put(from + cut, height, 0, if worn then 0.7 else 0)
	if worn then
		put(from + cut * 5, height, 0, 0)
	end
	local inner = (to - from) - cut * 2
	local pieces = math.ceil(inner / step)
	for piece = 1, pieces - 1 do
		local place = from + cut + inner * piece / pieces
		if not worn or (place > from + cut * 6 and place < to - cut * 6) then
			put(place, height, 0, 0)
		end
	end
	if worn then
		put(to - cut * 5, height, 0, 0)
	end
	put(to - cut, height, 0, if worn then 0.7 else 0)
	put(to, height - cut, 1, 1)
	put(to, 0, 1, 0)
	return count
end

-- The far version: a lid and four sides with sharp edges.
local function PlainPlate(batch: Batch, surface: string, patch: Patch, u0: number, v0: number, u1: number, v1: number, height: number)
	local bag = Mesh.Bag(batch, surface)
	local seed = batch.Seed
	local pieces = math.max(1, math.ceil((u1 - u0) / (patch.Step / math.max(batch.Detail, 0.25))))
	local first = bag.VertexCount
	for piece = 0, pieces do
		local u = u0 + (u1 - u0) * piece / pieces
		local ground = batch.Frame * patch.At(u, v0, 0)
		local y, z = ground.YVector, ground.ZVector
		local low, far = ground.Position, ground.Position + y * (v1 - v0)
		-- Two for the lower side, two for the lid, two for the upper side.
		Mesh.Vertex(bag, low, -y, u, v0 - height, seed, 0, 0.8)
		Mesh.Vertex(bag, low + z * height, -y, u, v0, seed, 0.15, 0)
		Mesh.Vertex(bag, low + z * height, z, u, v0, seed, 0.15, 0)
		Mesh.Vertex(bag, far + z * height, z, u, v1, seed, 0.15, 0)
		Mesh.Vertex(bag, far + z * height, y, u, v1, seed, 0.15, 0)
		Mesh.Vertex(bag, far, y, u, v1 + height, seed, 0, 0.8)
	end
	for piece = 0, pieces - 1 do
		local a = first + piece * 6
		for strip = 0, 4, 2 do
			Mesh.Quad(bag, a + strip, a + strip + 6, a + strip + 7, a + strip + 1)
		end
	end
	for side = -1, 1, 2 do
		local u = if side < 0 then u0 else u1
		local ground = batch.Frame * patch.At(u, v0, 0)
		local y, z, normal = ground.YVector, ground.ZVector, ground.XVector * side
		local low, far = ground.Position, ground.Position + y * (v1 - v0)
		local a = Mesh.Vertex(bag, low, normal, u + side * height, v0, seed, 0, 0.8)
		local b = Mesh.Vertex(bag, far, normal, u + side * height, v1, seed, 0, 0.8)
		local c = Mesh.Vertex(bag, far + z * height, normal, u, v1, seed, 0.15, 0)
		local d = Mesh.Vertex(bag, low + z * height, normal, u, v0, seed, 0.15, 0)
		if side > 0 then
			Mesh.Quad(bag, a, b, c, d)
		else
			Mesh.Quad(bag, b, a, d, c)
		end
	end
end

-- A plate or block standing on a patch from (u0, v0) to (u1, v1), `height` high, with
-- no underside; it bends with the patch. 42 tris flat, 90 when big enough to wear, 10
-- without bevels below Detail 0.5.
function Shapes.Plate(batch: Batch, surface: string, patch: Patch, u0: number, v0: number, u1: number, v1: number, height: number, bevel: number?)
	local wide, tall = u1 - u0, v1 - v0
	if wide <= 0 or tall <= 0 or height <= 0 then
		return
	end
	if batch.Detail < 0.5 then
		PlainPlate(batch, surface, patch, u0, v0, u1, v1, height)
		return
	end
	local least = math.min(wide, tall)
	local cut = math.min(bevel or math.clamp(math.min(least, height) * 0.2, 0.002, 0.05), height * 0.9, least * 0.4)
	local worn = batch.Detail >= 1 and least > cut * 14
	local step = patch.Step / math.max(batch.Detail, 0.25)
	local columns = Ladder(columnAt, columnHigh, columnSide, columnEdge, u0, u1, height, cut, step, worn)
	local rows = Ladder(rowAt, rowHigh, rowSide, rowEdge, v0, v1, height, cut, math.huge, worn)
	local bag = Mesh.Bag(batch, surface)
	local seed = batch.Seed
	local outer = batch.Frame
	local first = bag.VertexCount
	for column = 1, columns do
		local u, high, sideways = columnAt[column], columnHigh[column], columnSide[column]
		local ground = outer * patch.At(u, v0, 0)
		local x, y, z, origin = ground.XVector, ground.YVector, ground.ZVector, ground.Position
		for row = 1, rows do
			local h = math.min(high, rowHigh[row])
			local across = rowSide[row]
			local normal = if sideways == 0 and across == 0
				then z
				elseif across == 0 then x * sideways
				elseif sideways == 0 then y * across
				else (x * sideways + y * across) * 0.7071
			local v = rowAt[row]
			Mesh.Vertex(
				bag,
				origin + y * (v - v0) + z * h,
				normal,
				u + sideways * (height - h),
				v + across * (height - h),
				seed,
				math.max(columnEdge[column], rowEdge[row]),
				if h == 0 then 0.8 else 0
			)
		end
	end
	for column = 0, columns - 2 do
		for row = 0, rows - 2 do
			if (column == 0 or column == columns - 2) and (row == 0 or row == rows - 2) then
				continue
			end
			local a = first + column * rows + row
			-- The fold of a bevelled corner has to run through the corner itself.
			local left, right = column == 1, column == columns - 3
			local low, high = row == 1, row == rows - 3
			if (left and high) or (right and low) then
				Mesh.Quad(bag, a + rows, a + rows + 1, a + 1, a)
			else
				Mesh.Quad(bag, a, a + rows, a + rows + 1, a + 1)
			end
		end
	end
end

-- The bare ground of a patch, for what lies under plates. 2 tris flat.
function Shapes.Ground(batch: Batch, surface: string, patch: Patch, shelter: number?)
	local bag = Mesh.Bag(batch, surface)
	local pieces = math.max(1, math.ceil(patch.Width / (patch.Step / math.max(batch.Detail, 0.25))))
	local first = bag.VertexCount
	for piece = 0, pieces do
		local u = patch.Width * piece / pieces
		for side = 0, 1 do
			local place = batch.Frame * patch.At(u, side * patch.Height, 0)
			Mesh.Vertex(bag, place.Position, place.ZVector, u, side * patch.Height, batch.Seed, 0, shelter or 0)
		end
	end
	for piece = 0, pieces - 1 do
		local a = first + piece * 2
		Mesh.Quad(bag, a, a + 2, a + 3, a + 1)
	end
end

-- A screw head with a hex hole on +Z of `at`. 60 tris; nothing below Detail 1.
function Shapes.Screw(batch: Batch, surface: string, at: CFrame, radius: number)
	if batch.Detail < 1 then
		return
	end
	local lying = at * CFrame.Angles(math.pi / 2, 0, 0)
	local r = radius
	Shapes.Lathe(batch, surface, lying, {
		{ X = r, Y = 0, NX = 1, NY = 0, Edge = 0 },
		{ X = r, Y = r * 0.3, NX = 0.8, NY = 0.6, Edge = 1 },
		{ X = r * 0.85, Y = r * 0.42, NX = 0, NY = 1, Edge = 1 },
		{ X = r * 0.45, Y = r * 0.42, NX = 0, NY = 1, Edge = 0 },
		{ X = r * 0.4, Y = r * 0.1, NX = -0.9138, NY = 0.4061, Edge = 0 },
		{ X = 0, Y = r * 0.1, NX = 0, NY = 1, Edge = 0 },
	}, 8)
end

export type PanelOptions = {
	-- How far it stands out, 2 cm unless said.
	Depth: number?,
	Bevel: number?,
	-- Metres between screws along the rim; 0 for none.
	Screws: number?,
	ScrewSize: number?,
	-- A raised frame this wide round the edge.
	Rim: number?,
	RimSurface: string?,
}

-- A panel with screws and, if asked, a raised rim. `at` is the middle of its back, +Z
-- the way it faces. 90 tris, 60 for each screw and 360 for the rim.
function Shapes.Panel(batch: Batch, surface: string, at: CFrame, width: number, height: number, options: PanelOptions?)
	local choice: PanelOptions = options or {}
	local depth = choice.Depth or 0.02
	local patch = Shapes.FlatPatch(at, width, height)
	Mesh.Piece(batch)
	Shapes.Plate(batch, surface, patch, 0, 0, width, height, depth, choice.Bevel or math.min(depth * 0.35, 0.008))
	local rim = choice.Rim or 0
	if rim > 0 then
		local up = depth * 1.6
		local edge = choice.RimSurface or surface
		Shapes.Plate(batch, edge, patch, 0, 0, width, rim, up)
		Shapes.Plate(batch, edge, patch, 0, height - rim, width, height, up)
		Shapes.Plate(batch, edge, patch, 0, rim, rim, height - rim, up)
		Shapes.Plate(batch, edge, patch, width - rim, rim, width, height - rim, up)
	end
	local apart = choice.Screws or 0.6
	if apart > 0 and batch.Detail >= 1 then
		local size = choice.ScrewSize or math.clamp(math.min(width, height) * 0.02, 0.005, 0.03)
		local inset = if rim > 0 then rim / 2 else size * 2.6
		local top = if rim > 0 then depth * 1.6 else depth
		local across = math.max(1, math.round((width - inset * 2) / apart))
		local down = math.max(1, math.round((height - inset * 2) / apart))
		for step = 0, across do
			local u = inset + (width - inset * 2) * step / across
			Shapes.Screw(batch, "Metal", patch.At(u, inset, top), size)
			Shapes.Screw(batch, "Metal", patch.At(u, height - inset, top), size)
		end
		for step = 1, down - 1 do
			local v = inset + (height - inset * 2) * step / down
			Shapes.Screw(batch, "Metal", patch.At(inset, v, top), size)
			Shapes.Screw(batch, "Metal", patch.At(width - inset, v, top), size)
		end
	end
end

-- Pipes and cables -----------------------------------------------------------

local function CircleOutline(radius: number, sides: number): Outline
	local outline: Outline = {}
	for side = 0, sides - 1 do
		local angle = side / sides * math.pi * 2
		local x, y = math.cos(angle), math.sin(angle)
		table.insert(outline, { X = x * radius, Y = y * radius, NX = x, NY = y, Edge = 0 })
	end
	return outline
end

-- Frames along a line with the least twist, and the metres at each. `ways` says which way
-- the line runs at each point; without it that is read from the points beside it.
function Shapes.Frames(points: { Vector3 }, closed: boolean?, ways: { Vector3 }?): ({ CFrame }, { number })
	local frames: { CFrame }, along: { number } = {}, {}
	local count = #points
	local function way(index: number): Vector3
		if ways ~= nil then
			return ways[index]
		end
		local before = points[if index > 1 then index - 1 elseif closed then count - 1 else 1]
		local after = points[if index < count then index + 1 elseif closed then 2 else count]
		local step = after - before
		return if step.Magnitude > 1e-9 then step.Unit else Vector3.zAxis
	end
	local forward = way(1)
	local up = if math.abs(forward.Y) < 0.95 then Vector3.yAxis else Vector3.xAxis
	local total = 0
	for index, point in points do
		forward = way(index)
		up = (up - forward * up:Dot(forward)).Unit
		if index > 1 then
			total += (point - points[index - 1]).Magnitude
		end
		frames[index] = CFrame.fromMatrix(point, up:Cross(forward), up, forward)
		along[index] = total
	end
	return frames, along
end

-- The points without those that lie on the one before: two equal points have no way between
-- them, and a normal made from that is not a number.
local function Apart(points: { Vector3 }): { Vector3 }
	local kept: { Vector3 } = { points[1] }
	for index = 2, #points do
		if (points[index] - kept[#kept]).Magnitude > 1e-4 then
			table.insert(kept, points[index])
		end
	end
	return kept
end

export type PipeOptions = {
	-- Radius of the bends; twice the pipe's own unless said.
	Bend: number?,
	Sides: number?,
	-- Closed ends (true unless said).
	Caps: boolean?,
	-- Metres between flanges, which are wider rings; none unless said.
	Flanges: number?,
	FlangeSurface: string?,
}

-- A pipe through `points` with round elbows. Two points make a straight tube. 2 tris for
-- each side and step; an elbow has six steps.
function Shapes.Pipe(batch: Batch, surface: string, points: { Vector3 }, radius: number, options: PipeOptions?)
	points = Apart(points)
	if #points < 2 then
		return
	end
	local choice: PipeOptions = options or {}
	local bend = choice.Bend or radius * 2.2
	local steps = math.max(1, math.ceil(6 * batch.Detail))
	local line: { Vector3 } = { points[1] }
	local ways: { Vector3 } = { (points[2] - points[1]).Unit }
	for index = 2, #points - 1 do
		local corner = points[index]
		local back, on = points[index - 1] - corner, points[index + 1] - corner
		local turn = math.pi - math.acos(math.clamp(back.Unit:Dot(on.Unit), -1, 1))
		-- Straight on, or straight back, which no elbow can do.
		if turn < 0.02 or turn > 3.1 then
			continue
		end
		local cut = math.min(bend * math.tan(turn / 2), back.Magnitude * 0.49, on.Magnitude * 0.49)
		local from, to = corner + back.Unit * cut, corner + on.Unit * cut
		for step = 0, steps do
			local t = step / steps
			table.insert(line, from:Lerp(corner, t):Lerp(corner:Lerp(to, t), t))
			table.insert(ways, (corner - from):Lerp(to - corner, t).Unit)
		end
	end
	table.insert(line, points[#points])
	table.insert(ways, (points[#points] - points[#points - 1]).Unit)
	local frames, along = Shapes.Frames(line, false, ways)
	local sides = choice.Sides or SidesFor(batch, radius)
	Shapes.Sweep(batch, surface, frames, along, CircleOutline(radius, sides), { Caps = choice.Caps ~= false })
	if choice.Flanges ~= nil and batch.Detail >= 0.5 then
		for index = 1, #points - 1 do
			local a, b = points[index], points[index + 1]
			local long = (b - a).Magnitude - bend * 2
			local count = math.floor(long / choice.Flanges)
			for step = 1, count do
				local middle = a:Lerp(b, (bend + long * (step - 0.5) / count) / (long + bend * 2))
				Shapes.Collar(batch, choice.FlangeSurface or surface, middle, (b - a).Unit, radius, radius * 0.5)
			end
		end
	end
end

-- A collar or clamp round a pipe that runs along `way`. About 12 tris for each side.
function Shapes.Collar(batch: Batch, surface: string, middle: Vector3, way: Vector3, radius: number, long: number)
	local side = if math.abs(way.Y) < 0.9 then Vector3.yAxis:Cross(way).Unit else Vector3.xAxis:Cross(way).Unit
	local frame = CFrame.fromMatrix(middle, side, way, side:Cross(way))
	local r = radius * 1.28
	local outline = Shapes.BevelledOutline({
		Vector2.new(radius * 0.9, -long / 2),
		Vector2.new(r, -long / 2),
		Vector2.new(r, long / 2),
		Vector2.new(radius * 0.9, long / 2),
	}, radius * 0.07, false)
	Shapes.Lathe(batch, surface, frame, outline, SidesFor(batch, radius))
end

-- A bent piece of pipe: it starts along +Z of `at` and turns `degrees` towards +X.
function Shapes.Elbow(batch: Batch, surface: string, at: CFrame, radius: number, bend: number, degrees: number)
	local steps = math.max(2, math.ceil(degrees / 9 * batch.Detail))
	local frames: { CFrame }, along: { number } = {}, {}
	for step = 0, steps do
		local angle = math.rad(degrees) * step / steps
		frames[step + 1] = at * CFrame.new(bend, 0, 0) * CFrame.Angles(0, angle, 0) * CFrame.new(-bend, 0, 0)
		along[step + 1] = angle * bend
	end
	Shapes.Sweep(batch, surface, frames, along, CircleOutline(radius, SidesFor(batch, radius)))
end

-- A cable through `points`, soft between them, each span hanging `sag` metres down the
-- batch's -Y (or `down`). 8 steps a span; about 160 tris a span for a thin cable.
function Shapes.Cable(batch: Batch, surface: string, points: { Vector3 }, radius: number, sag: number?, down: Vector3?)
	points = Apart(points)
	if #points < 2 then
		return
	end
	local line: { Vector3 } = {}
	local fall = (down or -Vector3.yAxis) * (sag or 0)
	local steps = math.max(3, math.ceil(8 * batch.Detail))
	for index = 1, #points - 1 do
		local b, c = points[index], points[index + 1]
		local a = points[index - 1] or b * 2 - c
		local d = points[index + 2] or c * 2 - b
		for step = if index == 1 then 0 else 1, steps do
			local t = step / steps
			local at = 0.5 * (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t * t + (3 * b - a - 3 * c + d) * t * t * t)
			table.insert(line, at + fall * (4 * t * (1 - t)))
		end
	end
	local frames, along = Shapes.Frames(line)
	Shapes.Sweep(batch, surface, frames, along, CircleOutline(radius, SidesFor(batch, radius)), { Caps = true })
end

-- Station pieces -------------------------------------------------------------

export type RingOptions = {
	-- The piece from `From` over `Degrees`; the whole ring unless said.
	From: number?,
	Degrees: number?,
	-- Radius of the long corners of its section.
	Corner: number?,
	-- 0 for a plain ring, 1 for a full set of plates standing 3 to 8 cm proud.
	Relief: number?,
	ReliefSurface: string?,
	-- Flat ends (true unless said) for a piece.
	Caps: boolean?,
}

-- A station ring round the Z axis of `at`: `radius` to its outside, `width` along the
-- axis, `depth` towards the middle. 8,640 tris for a plain whole ring, 42 to 90 more for
-- each plate of the relief.
function Shapes.Ring(batch: Batch, surface: string, at: CFrame, radius: number, width: number, depth: number, options: RingOptions?)
	local choice: RingOptions = options or {}
	local degrees = choice.Degrees or 360
	local from = choice.From or 0
	local steps = math.max(3, math.ceil(degrees / 2 * math.max(batch.Detail, 0.5)))
	local corner = choice.Corner or math.min(depth, width) * 0.28
	local outline = Shapes.RoundedOutline(depth, width, corner, 5)
	local frames: { CFrame }, along: { number } = {}, {}
	for step = 0, steps do
		local angle = math.rad(from + degrees * step / steps)
		local out = Vector3.new(math.cos(angle), math.sin(angle), 0)
		local forward = Vector3.new(-math.sin(angle), math.cos(angle), 0)
		-- X points out, so Y runs down the axis.
		frames[step + 1] = at * CFrame.fromMatrix(out * (radius - depth / 2), out, forward:Cross(out), forward)
		along[step + 1] = angle * radius
	end
	Mesh.Piece(batch)
	Shapes.Sweep(batch, surface, frames, along, outline, { Caps = degrees < 360 and choice.Caps ~= false })

	local relief = choice.Relief or 0
	if relief <= 0 then
		return
	end
	local random = batch.Random
	local ground = choice.ReliefSurface or surface
	local tread = Shapes.ArcPatch(at, radius, from, degrees, width - corner * 2)
	-- Plates sit on whole metres, where the tiles of the hull have their seams.
	local plates = math.floor(tread.Width / 9 * relief * math.max(batch.Detail, 0.3))
	for _ = 1, plates do
		local long, wide = random:NextInteger(1, 5), random:NextInteger(1, 3)
		local u = math.floor(random:NextNumber() * math.max(tread.Width - long, 0))
		local v = math.floor(random:NextNumber() * math.max(tread.Height - wide, 0))
		Mesh.Piece(batch)
		Shapes.Plate(batch, ground, tread, u + 0.02, v + 0.02, u + long - 0.02, v + wide - 0.02, random:NextNumber(0.03, 0.08), 0.02)
	end
	-- Rows of small dark ports, as windows and vents are set in a row.
	local rows = math.floor(tread.Width / 24 * relief)
	for _ = 1, rows do
		local u = random:NextNumber() * math.max(tread.Width - 9, 0)
		local v = math.floor(random:NextNumber(1, math.max(tread.Height - 1, 1))) + 0.4
		for port = 0, random:NextInteger(6, 16) do
			local place = u + port * 0.55
			if place + 0.3 < tread.Width then
				Shapes.Plate(batch, "Black", tread, place, v, place + 0.28, v + 0.16, 0.02, 0.006)
			end
		end
	end
end

-- The line of a rounded opening round the middle of `at`, facing Z, closed.
local function OpeningFrames(at: CFrame, width: number, height: number, corner: number, steps: number): ({ CFrame }, { number })
	local frames: { CFrame }, along: { number } = {}, {}
	local total = 0
	local last: Vector3? = nil
	local outline = Shapes.RoundedOutline(width, height, corner, steps)
	table.insert(outline, outline[1])
	for _, c in outline do
		local out = Vector3.new(c.NX, c.NY, 0)
		local place = Vector3.new(c.X, c.Y, 0)
		if last ~= nil then
			total += (place - last).Magnitude
		end
		last = place
		-- X out of the opening, Y towards the viewer side, +Z along the line.
		local forward = Vector3.zAxis:Cross(out)
		table.insert(frames, at * CFrame.fromMatrix(place, out, forward:Cross(out), forward))
		table.insert(along, total)
	end
	return frames, along
end

export type DoorwayOptions = {
	Corner: number?,
	-- Width of the frame seen from the front, and how deep the wall is.
	Frame: number?,
	Depth: number?,
	Surface: string?,
	SealSurface: string?,
	Bolts: number?,
}

-- A rounded doorway: a bevelled frame, a rubber seal inside it, a thin bright lip and
-- bolts. `at` is the middle of the opening, facing Z. 6,700 tris with bolts, 1,500 at 0.5.
function Shapes.Doorway(batch: Batch, at: CFrame, width: number, height: number, options: DoorwayOptions?)
	local choice: DoorwayOptions = options or {}
	local corner = choice.Corner or math.min(width, height) * 0.22
	local frame, depth = choice.Frame or 0.16, choice.Depth or 0.24
	local surface = choice.Surface or "White"
	local steps = math.max(3, math.ceil(9 * batch.Detail))
	local frames, along = OpeningFrames(at, width, height, corner, steps)
	local function rect(x0: number, x1: number, half: number, bevel: number): Outline
		return Shapes.BevelledOutline({
			Vector2.new(x0, -half),
			Vector2.new(x1, -half),
			Vector2.new(x1, half),
			Vector2.new(x0, half),
		}, bevel, true)
	end
	Mesh.Piece(batch)
	Shapes.Sweep(batch, surface, frames, along, rect(0.03, frame, depth / 2, 0.012))
	Shapes.Sweep(batch, choice.SealSurface or "Rubber", frames, along, rect(-0.004, 0.05, depth * 0.32, 0.014))
	Shapes.Sweep(batch, "Aluminium", frames, along, rect(0.045, 0.07, depth / 2 + 0.012, 0.004))
	local apart = choice.Bolts or 0.22
	if apart > 0 and batch.Detail >= 1 then
		local total = along[#along]
		local count = math.floor(total / apart)
		local index = 1
		for bolt = 0, count - 1 do
			local want = (bolt + 0.5) * total / count
			while along[index + 1] < want do
				index += 1
			end
			local t = (want - along[index]) / math.max(along[index + 1] - along[index], 1e-6)
			local place = frames[index]:Lerp(frames[index + 1], t) * CFrame.new(frame * 0.68, 0, 0)
			for _, face in { 1, -1 } do
				local out = CFrame.lookAlong((place * CFrame.new(0, face * depth / 2, 0)).Position, place.YVector * -face, place.ZVector)
				Shapes.Screw(batch, "Metal", out, 0.011)
			end
		end
	end
end

export type CorridorOptions = {
	Corner: number?,
	WallSurface: string?,
	FloorSurface: string?,
	CeilingSurface: string?,
	-- Metres of one row of panels along the way.
	Bay: number?,
	-- Leave a wall open for a set's own things: "Left", "Right", "Floor" or "Ceiling".
	Without: { [string]: boolean }?,
}

-- A corridor seen from inside, `length` along +Z from `at`, whose origin is the middle of
-- the opening. A dark shell, then panels with gaps on floor, walls and ceiling. About
-- 3,100 tris for each metre, 220 at Detail 0.5.
function Shapes.Corridor(batch: Batch, at: CFrame, length: number, width: number, height: number, options: CorridorOptions?)
	local choice: CorridorOptions = options or {}
	local corner = choice.Corner or math.min(width, height) * 0.2
	local bay = choice.Bay or 1.2
	local without = choice.Without or {}
	local shell = Shapes.Inward(Shapes.RoundedOutline(width + 0.16, height + 0.16, corner + 0.08, 5))
	Mesh.Piece(batch)
	Shapes.Sweep(batch, "Metal", { at, at * CFrame.new(0, 0, length) }, { 0, length }, shell, { Shelter = 0.6 })

	local bays = math.max(1, math.round(length / bay))
	local long = length / bays
	local wall, floor = height - corner * 2, width - corner * 2
	-- Each side as flat ground: its middle, the way it faces and its height.
	local sides: { { any } } = {
		{ "Left", CFrame.fromMatrix(Vector3.new(-width / 2 - 0.02, 0, 0), -Vector3.zAxis, Vector3.yAxis, Vector3.xAxis), wall, choice.WallSurface or "White" },
		{ "Right", CFrame.fromMatrix(Vector3.new(width / 2 + 0.02, 0, 0), Vector3.zAxis, Vector3.yAxis, -Vector3.xAxis), wall, choice.WallSurface or "White" },
		{ "Floor", CFrame.fromMatrix(Vector3.new(0, -height / 2 - 0.02, 0), Vector3.zAxis, Vector3.xAxis, Vector3.yAxis), floor, choice.FloorSurface or "DiamondPlate" },
		{ "Ceiling", CFrame.fromMatrix(Vector3.new(0, height / 2 + 0.02, 0), Vector3.zAxis, -Vector3.xAxis, -Vector3.yAxis), floor, choice.CeilingSurface or "White" },
	}
	for _, side in sides do
		if without[side[1]] then
			continue
		end
		for index = 0, bays - 1 do
			local middle = at * CFrame.new(0, 0, (index + 0.5) * long) * side[2]
			-- One tall panel, or two of unequal height.
			local cut = if side[1] ~= "Floor" and batch.Random:NextNumber() < 0.5 then batch.Random:NextNumber(0.35, 0.65) else 1
			local low = side[3] * cut
			Shapes.Panel(batch, side[4], middle * CFrame.new(0, (low - side[3]) / 2, 0), long - 0.024, low - 0.012, { Screws = 0.5 })
			if cut < 1 then
				Shapes.Panel(batch, side[4], middle * CFrame.new(0, low / 2, 0), long - 0.024, side[3] - low - 0.012, { Screws = 0.5 })
			end
		end
	end
	-- Pipes fill the four round corners.
	for x = -1, 1, 2 do
		for y = -1, 1, 2 do
			for pipe = 0, 2 do
				local angle = math.rad(22 + pipe * 23)
				local r = corner + 0.02
				local place = Vector3.new(
					x * (width / 2 - corner + math.cos(angle) * r),
					y * (height / 2 - corner + math.sin(angle) * r),
					0
				)
				local radius = 0.018 + 0.012 * ((pipe * 2 + x + y) % 3)
				Mesh.Piece(batch)
				Shapes.Pipe(
					batch,
					if (pipe + x) % 3 == 0 then "Rubber" elseif (pipe + y) % 3 == 1 then "Copper" else "Metal",
					{ (at * CFrame.new(place)).Position, (at * CFrame.new(place + Vector3.new(0, 0, length))).Position },
					radius
				)
			end
		end
	end
end

export type TrussOptions = { Radius: number?, Bays: number?, Sides: number?, Joints: boolean? }

-- A lattice beam from `from` to `to`: `width` wide, 4 long tubes (or 3) with crossed
-- braces between them. About 1,000 tris a bay, 77 at Detail 0.5.
function Shapes.Truss(batch: Batch, surface: string, from: Vector3, to: Vector3, width: number, options: TrussOptions?)
	local choice: TrussOptions = options or {}
	local radius = choice.Radius or width * 0.05
	local chords = choice.Sides or 4
	local way = to - from
	local long = way.Magnitude
	local bays = choice.Bays or math.max(1, math.round(long / width))
	local forward = way.Unit
	local up = if math.abs(forward.Y) < 0.95 then Vector3.yAxis else Vector3.xAxis
	up = (up - forward * up:Dot(forward)).Unit
	local frame = CFrame.fromMatrix(from, up:Cross(forward), up, forward)
	local function node(chord: number, bay: number): Vector3
		local angle = (chord + 0.5) / chords * math.pi * 2
		local r = width / 2 / math.cos(math.pi / chords)
		return frame:PointToWorldSpace(Vector3.new(math.cos(angle) * r, math.sin(angle) * r, long * bay / bays))
	end
	Mesh.Piece(batch)
	local thin = math.max(4, math.ceil(6 * batch.Detail))
	for chord = 0, chords - 1 do
		Shapes.Pipe(batch, surface, { node(chord, 0), node(chord, bays) }, radius)
		for bay = 0, bays - 1 do
			local other = (chord + 1) % chords
			local low, high = if bay % 2 == 0 then chord else other, if bay % 2 == 0 then other else chord
			Shapes.Pipe(batch, surface, { node(low, bay), node(high, bay + 1) }, radius * 0.6, { Sides = thin, Caps = false })
			Shapes.Pipe(batch, surface, { node(chord, bay), node(other, bay) }, radius * 0.6, { Sides = thin, Caps = false })
			if choice.Joints ~= false and batch.Detail >= 1 then
				Shapes.Collar(batch, surface, node(chord, bay), forward, radius, radius * 3)
			end
		end
	end
end

export type RailOptions = {
	Radius: number?,
	-- Metres between posts.
	Apart: number?,
	-- Lower rails.
	Middle: number?,
	PostSurface: string?,
	Up: Vector3?,
}

-- A handrail `height` above the line through `points`, with posts, feet and lower rails.
-- About 220 tris for each metre.
function Shapes.Rail(batch: Batch, surface: string, points: { Vector3 }, height: number, options: RailOptions?)
	local choice: RailOptions = options or {}
	local radius = choice.Radius or 0.022
	local up = choice.Up or Vector3.yAxis
	local post = choice.PostSurface or surface
	Mesh.Piece(batch)
	local function raised(h: number): { Vector3 }
		local line: { Vector3 } = {}
		for _, point in points do
			table.insert(line, point + up * h)
		end
		return line
	end
	Shapes.Pipe(batch, surface, raised(height), radius, { Bend = radius * 4 })
	local lower = choice.Middle or 1
	for rail = 1, lower do
		Shapes.Pipe(batch, surface, raised(height * rail / (lower + 1)), radius * 0.7, { Bend = radius * 4 })
	end
	local apart = choice.Apart or 1.2
	for index = 1, #points - 1 do
		local a, b = points[index], points[index + 1]
		local forward = (b - a).Unit
		local count = math.max(1, math.round((b - a).Magnitude / apart))
		for step = if index == 1 then 0 else 1, count do
			local foot = a:Lerp(b, step / count)
			Shapes.Pipe(batch, post, { foot, foot + up * height }, radius * 0.9, { Caps = false })
			Shapes.Collar(batch, "Metal", foot + up * height, forward, radius, radius * 2.6)
			local stand = CFrame.fromMatrix(foot + up * 0.006, forward, up, forward:Cross(up))
			Shapes.Box(batch, "Metal", stand, Vector3.new(radius * 5, 0.012, radius * 5), 0.003)
		end
	end
end

export type TornOptions = {
	-- How far the metal curls out of its plane, and the length of the longest tongue.
	Curl: number?,
	Reach: number?,
	Thickness: number?,
	-- The side that was inside.
	BackSurface: string?,
}

-- The torn edge of a hull along the u axis of `patch`: tongues of plate that run on past
-- v = Height, thin to nothing and curl. About 280 tris for each metre.
function Shapes.Torn(batch: Batch, surface: string, patch: Patch, options: TornOptions?)
	local choice: TornOptions = options or {}
	local curl, reach = choice.Curl or 0.6, choice.Reach or 1.2
	local thick = choice.Thickness or 0.03
	local random = batch.Random
	local front, back = Mesh.Bag(batch, surface), Mesh.Bag(batch, choice.BackSurface or "Burnt")
	local rows = math.max(3, math.ceil(6 * batch.Detail))
	-- How far the metal reaches at a place along the edge: broad bites, then teeth of
	-- several sizes, so that neighbours start where the last one ended.
	local phase = random:NextNumber(0, 50)
	local function tooth(x: number, seed: number): number
		local cell = math.floor(x)
		local a = math.noise(cell * 7.13 + seed, 3.7, phase) + 0.5
		local b = math.noise((cell + 1) * 7.13 + seed, 3.7, phase) + 0.5
		return a + (b - a) * (x - cell)
	end
	local function ragged(x: number): number
		local broad = math.noise(x / reach * 0.9, 1.3, phase) + 0.5
		return math.max(0.02, reach * (0.15 + 0.75 * broad * tooth(x / reach * 5, 11) + 0.22 * tooth(x / reach * 14, 23) * broad))
	end
	local u = 0
	while u < patch.Width - 0.02 do
		-- A tongue between two cracks; it bends on its own.
		local wide = math.min(random:NextNumber(0.2, 0.9) * reach, patch.Width - u)
		local columns = math.max(2, math.ceil(wide / (reach * 0.07) * batch.Detail))
		local start = u
		local long = reach * 0.6
		local lift = random:NextNumber(-0.3, 1) * curl * long
		local lean = random:NextNumber(-0.3, 0.3) * wide
		Mesh.Piece(batch)
		local seed = batch.Seed
		-- Every place is worked out once: each is read a dozen times for the slopes of its
		-- neighbours and for both sides.
		local lengths: { number } = {}
		local places: { Vector3 } = {}
		local function reckon(column: number, row: number): Vector3
			local t, s = column / columns, row / rows
			local away = lengths[column + 1] * s
			local bent = math.min((away / long) ^ 1.6, 2)
			local crease = math.noise(t * 3 + seed * 20, s * 2, phase) * 0.16 * bent * long
			-- Cracks open towards the tip.
			local tight = 1 - 0.12 * bent
			return (batch.Frame * patch.At(start + wide * (0.5 + (t - 0.5) * tight) + lean * bent, patch.Height + away * (1 - 0.2 * bent), lift * bent + crease)).Position
		end
		for column = 0, columns do
			lengths[column + 1] = ragged(start + column / columns * wide)
			for row = 0, rows do
				places[column * (rows + 1) + row + 1] = reckon(column, row)
			end
		end
		local function place(column: number, row: number): Vector3
			return places[column * (rows + 1) + row + 1]
		end
		for _, side in { 1, -1 } do
			local bag = if side == 1 then front else back
			local first = bag.VertexCount
			for column = 0, columns do
				for row = 0, rows do
					local at = place(column, row)
					local across = place(math.min(column + 1, columns), row) - place(math.max(column - 1, 0), row)
					local on = place(column, math.min(row + 1, rows)) - place(column, math.max(row - 1, 0))
					local normal = across:Cross(on)
					normal = if normal.Magnitude > 1e-9 then normal.Unit else Vector3.zAxis
					local thin = thick * (1 - 0.7 * row / rows) / 2
					Mesh.Vertex(
						bag,
						at + normal * (side * thin),
						normal * side,
						u + column / columns * wide,
						patch.Height + lengths[column + 1] * row / rows,
						seed,
						(row / rows) ^ 2 * 1.2,
						if side == 1 then 0 else 0.4
					)
				end
			end
			for column = 0, columns - 1 do
				for row = 0, rows - 1 do
					local a = first + column * (rows + 1) + row
					local b = a + rows + 1
					if side == 1 then
						Mesh.Quad(bag, a, b, b + 1, a + 1)
					else
						Mesh.Quad(bag, a, a + 1, b + 1, b)
					end
				end
			end
		end
		-- The bright broken edge closes the two sides.
		local edge = back.VertexCount
		for column = 0, columns do
			local at = place(column, rows)
			local out = at - place(column, rows - 1)
			local normal = if out.Magnitude > 1e-9 then out.Unit else Vector3.yAxis
			local across = place(math.min(column + 1, columns), rows) - place(math.max(column - 1, 0), rows)
			local face = across:Cross(normal)
			face = if face.Magnitude > 1e-9 then face.Unit else Vector3.zAxis
			Mesh.Vertex(back, at + face * (thick * 0.15), normal, u + column / columns * wide, 0, seed, 1.2, 0)
			Mesh.Vertex(back, at - face * (thick * 0.15), normal, u + column / columns * wide, thick, seed, 1.2, 0)
		end
		for column = 0, columns - 1 do
			local a = edge + column * 2
			Mesh.Quad(back, a, a + 2, a + 3, a + 1)
		end
		u += wide
	end
end

return Shapes
