--!strict
-- Turns surfaces given as functions into meshes. A `Mesher` collects vertices for one part; the car is symmetric, so
-- most of it is built for x > 0 and mirrored once by `Mirror`.
--
-- Every vertex carries its place in the car's frame, a colour and a finish, which one shader reads. So a part needs no
-- texture coordinates and the livery, the mud and the water run over panels without seams.

export type Finish = {
	Colour: Color3,
	Kind: number?, -- what the shader does with it: 0 plain, 1 painted panel, others as `Paint.luau` says
	Roughness: number?,
	Metalness: number?,
	Mud: number?, -- how much of the road's dirt sticks, 1 for a door
	Occlusion: number?, -- share of the sky it sees
}
export type Edge = { Side: "Start" | "End" | "First" | "Last", Depth: number? }
export type Surface = (a: number, b: number) -> vector
export type Mesher = {
	Positions: { vector },
	Normals: { vector },
	Finishes: { Finish },
	Triangles: { number },
	Turned: { [number]: boolean }, -- vertices of edges that were turned in
	Free: { number }?, -- share of the sky the car leaves free at each vertex, cast beforehand
}

local Mesher = {}

local cross, dot, normalize, create = vector.cross, vector.dot, vector.normalize, vector.create

function Mesher.new(): Mesher
	return { Positions = {}, Normals = {}, Finishes = {}, Triangles = {}, Turned = {} }
end

function Mesher.Vertex(into: Mesher, position: vector, normal: vector, finish: Finish): number
	local index = #into.Positions + 1
	into.Positions[index] = position
	into.Normals[index] = normal
	into.Finishes[index] = finish
	return index - 1
end

-- One triangle, turned so that it faces the way its vertices' normals do. A triangle without area is left out.
function Mesher.Triangle(into: Mesher, a: number, b: number, c: number)
	local positions, normals = into.Positions, into.Normals
	local pa = positions[a + 1]
	local face = cross(positions[b + 1] - pa, positions[c + 1] - pa)
	if dot(face, face) < 1e-16 then
		return
	end
	if dot(face, normals[a + 1] + normals[b + 1] + normals[c + 1]) < 0 then
		b, c = c, b
	end
	local triangles = into.Triangles
	local at = #triangles
	triangles[at + 1], triangles[at + 2], triangles[at + 3] = a, b, c
end

-- Joins two rows of vertices of the same length.
function Mesher.Rows(into: Mesher, first: { number }, second: { number })
	for index = 1, #first - 1 do
		local a, b, c, d = first[index], first[index + 1], second[index], second[index + 1]
		-- The shorter diagonal keeps the triangles fat.
		local positions = into.Positions
		if vector.magnitude(positions[a + 1] - positions[d + 1]) <= vector.magnitude(positions[b + 1] - positions[c + 1]) then
			Mesher.Triangle(into, a, b, d)
			Mesher.Triangle(into, a, d, c)
		else
			Mesher.Triangle(into, a, b, c)
			Mesher.Triangle(into, b, d, c)
		end
	end
end

local ROUND = 0.0032

-- Turns a panel's edge in: a small round that catches the light, then a wall `depth` deep. `inner` is the row next to the edge.
local function TurnIn(into: Mesher, edge: { number }, inner: { number }, depth: number, finish: Finish)
	local shoulder, wall, foot = {}, {}, {}
	for index, vertex in edge do
		local at, normal = into.Positions[vertex + 1], into.Normals[vertex + 1]
		local out = at - into.Positions[inner[index] + 1]
		out -= normal * dot(out, normal)
		local size = vector.magnitude(out)
		if size < 1e-6 then
			-- A row that ran together to a point: take the way from its neighbour.
			out = if index > 1 then into.Normals[wall[index - 1] + 1] else create(0, -1, 0)
		else
			out /= size
		end
		shoulder[index] = Mesher.Vertex(into, at + out * ROUND * 0.7 - normal * ROUND * 0.3, normalize(normal + out), finish)
		local corner = at + out * ROUND - normal * ROUND
		wall[index] = Mesher.Vertex(into, corner, out, finish)
		foot[index] = Mesher.Vertex(into, corner - normal * depth, out, finish)
		into.Turned[wall[index]], into.Turned[foot[index]] = true, true
	end
	Mesher.Rows(into, edge, shoulder)
	Mesher.Rows(into, shoulder, wall)
	Mesher.Rows(into, wall, foot)
end

-- A grid of vertices as rows, with the edges asked for turned in.
local function Finished(into: Mesher, rows: { { number } }, edges: { Edge }?, finish: Finish)
	for index = 1, #rows - 1 do
		Mesher.Rows(into, rows[index], rows[index + 1])
	end
	for _, edge in edges or {} do
		local depth = edge.Depth or 0.014
		if edge.Side == "First" then
			TurnIn(into, rows[1], rows[2], depth, finish)
		elseif edge.Side == "Last" then
			TurnIn(into, rows[#rows], rows[#rows - 1], depth, finish)
		else
			local line, beside = {}, {}
			for index, row in rows do
				line[index] = if edge.Side == "Start" then row[1] else row[#row]
				beside[index] = if edge.Side == "Start" then row[2] else row[#row - 1]
			end
			TurnIn(into, line, beside, depth, finish)
		end
	end
end

local STEP = 0.0015

-- A panel cut out of `surface`. `place` gives the surface's own two numbers for a column from 0 to 1 and a row, which is one
-- of `rows`. The normals are the surface's, so panels of one surface meet without a seam. `middle` is a point the panel
-- faces away from.
function Mesher.Panel(
	into: Mesher,
	surface: Surface,
	place: (column: number, row: number) -> (number, number),
	columns: number,
	rows: { number },
	finish: Finish,
	edges: { Edge }?,
	middle: vector?
): { { number } }
	local lines = {}
	local core = middle or create(0, 0.6, 0)
	for index, row in rows do
		local line = table.create(columns + 1, 0)
		for column = 0, columns do
			local a, b = place(column / columns, row)
			local at = surface(a, b)
			local normal = normalize(cross(surface(a + STEP, b) - at, surface(a, b + STEP) - at))
			if dot(normal, create(at.x - core.x, at.y - core.y, (at.z - core.z) * 0.25)) < 0 then
				normal = -normal
			end
			line[column + 1] = Mesher.Vertex(into, at, normal, finish)
		end
		lines[index] = line
	end
	Finished(into, lines, edges, finish)
	return lines
end

-- A grid of points with normals from its own neighbours, for pieces that belong to no surface. `facing` is any way the first
-- vertex looks out to. `closed` joins the last column to the first.
function Mesher.Grid(
	into: Mesher,
	rowCount: number,
	columnCount: number,
	point: (row: number, column: number) -> vector,
	finish: Finish | ((row: number, column: number) -> Finish),
	facing: vector | (at: vector) -> vector,
	closed: boolean?,
	edges: { Edge }?
): { { number } }
	local points: { { vector } } = {}
	for row = 1, rowCount do
		local line = table.create(columnCount, vector.zero)
		for column = 1, columnCount do
			line[column] = point((row - 1) / (rowCount - 1), (column - 1) / (columnCount - 1))
		end
		points[row] = line
	end
	local rows = {}
	local flat: Finish? = if type(finish) == "table" then finish else nil
	local normals: { { vector } } = {}
	-- All of a grid faces one way round, and which way is settled by most of it. A profile that curls under would be
	-- turned inside out there if each vertex chose for itself.
	local votes = 0
	for row = 1, rowCount do
		local facings = table.create(columnCount, vector.zero)
		for column = 1, columnCount do
			local up = points[math.min(row + 1, rowCount)][column] - points[math.max(row - 1, 1)][column]
			local left, right = column - 1, column + 1
			if closed then
				left = if left < 1 then columnCount - 1 else left
				right = if right > columnCount then 2 else right
			else
				left, right = math.max(left, 1), math.min(right, columnCount)
			end
			local side = points[row][right] - points[row][left]
			if dot(side, side) < 1e-14 then
				-- A pole: the row beside it knows which way round goes.
				local beside = points[if row == 1 then 2 else row - 1]
				side = beside[right] - beside[left]
			end
			local normal = cross(up, side)
			local size = vector.magnitude(normal)
			normal = if size > 1e-12 then normal / size else create(0, 1, 0)
			local at = points[row][column]
			local want = if type(facing) == "function" then facing(at) else facing
			votes += if dot(normal, want) < 0 then -1 else 1
			facings[column] = normal
		end
		normals[row] = facings
	end
	local sign = if votes < 0 then -1 else 1
	for row = 1, rowCount do
		local line = table.create(columnCount, 0)
		for column = 1, columnCount do
			local worn = flat or (finish :: any)((row - 1) / (rowCount - 1), (column - 1) / (columnCount - 1))
			line[column] = Mesher.Vertex(into, points[row][column], normals[row][column] * sign, worn)
		end
		rows[row] = line
	end
	if flat then
		Finished(into, rows, edges, flat)
	else
		for index = 1, #rows - 1 do
			Mesher.Rows(into, rows[index], rows[index + 1])
		end
	end
	return rows
end

-- A closed outline of corners with rounded edges, flat between them, pushed along `depth`. `corners` go round in `right` and
-- `up` from `at`. Used for blocks, plates, slats and lamp bodies.
function Mesher.Slab(
	into: Mesher,
	at: vector,
	right: vector,
	up: vector,
	corners: { { number } },
	depth: number,
	bevel: number,
	finish: Finish
)
	local out = normalize(cross(right, up))
	local count = #corners
	local middle = vector.zero
	for _, corner in corners do
		middle += right * corner[1] + up * corner[2]
	end
	middle /= count
	local function Ring(inset: number, height: number, blend: number, face: vector): ({ number }, { number })
		-- Two copies of each corner, one for each side that meets there, so sides stay flat.
		local before, after = {}, {}
		for index, corner in corners do
			local last, following = corners[(index - 2) % count + 1], corners[index % count + 1]
			local here = right * corner[1] + up * corner[2]
			local toHere = normalize(here - (right * last[1] + up * last[2]))
			local fromHere = normalize((right * following[1] + up * following[2]) - here)
			local sideA, sideB = cross(toHere, out), cross(fromHere, out)
			if dot(sideA, here - middle) < 0 then
				sideA, sideB = -sideA, -sideB
			end
			local push = normalize(sideA + sideB)
			local place = at + here - push * (inset / math.max(0.4, dot(push, sideA))) + out * height
			before[index] = Mesher.Vertex(into, place, normalize(sideA * (1 - blend) + face * blend), finish)
			after[index] = Mesher.Vertex(into, place, normalize(sideB * (1 - blend) + face * blend), finish)
		end
		return before, after
	end
	local function Band(aAfter: { number }, aBefore: { number }, bAfter: { number }, bBefore: { number })
		for index = 1, count do
			local following = index % count + 1
			Mesher.Rows(into, { aAfter[index], aBefore[following] }, { bAfter[index], bBefore[following] })
			Mesher.Rows(into, { aBefore[index], aAfter[index] }, { bBefore[index], bAfter[index] })
		end
	end
	local function Cap(ring: { number }, height: number, face: vector)
		local centre = Mesher.Vertex(into, at + middle + out * height, face, finish)
		for index = 1, count do
			Mesher.Triangle(into, centre, ring[index], ring[index % count + 1])
		end
	end
	local b0, a0 = Ring(bevel, depth / 2, 1, out)
	local b1, a1 = Ring(0, depth / 2 - bevel, 0, out)
	local b2, a2 = Ring(0, -depth / 2 + bevel, 0, out)
	local b3, a3 = Ring(bevel, -depth / 2, 1, -out)
	Band(a0, b0, a1, b1)
	Band(a1, b1, a2, b2)
	Band(a2, b2, a3, b3)
	Cap(a0, depth / 2, out)
	Cap(a3, -depth / 2, -out)
end

-- A box with bevelled edges. `size` is along the frame's right, up and out.
function Mesher.Box(into: Mesher, at: vector, right: vector, up: vector, size: vector, bevel: number, finish: Finish)
	local x, y = size.x / 2, size.y / 2
	Mesher.Slab(into, at, right, up, { { -x, -y }, { x, -y }, { x, y }, { -x, y } }, size.z, bevel, finish)
end

-- A profile of { radius, height } turned round `axis` from `at`. Going up `axis` it faces away from it, going down it
-- faces inwards, so a cup is one line up its outside and down its inside. A corner sharper than some 35 degrees stays sharp.
function Mesher.Lathe(into: Mesher, at: vector, axis: vector, profile: { { number } }, sides: number, finish: Finish | { Finish })
	local along = normalize(axis)
	local across = normalize(cross(along, if math.abs(along.y) < 0.9 then create(0, 1, 0) else create(1, 0, 0)))
	local third = cross(along, across)
	local slopes: { { number } } = {}
	for index = 1, #profile - 1 do
		local dr, dh = profile[index + 1][1] - profile[index][1], profile[index + 1][2] - profile[index][2]
		local size = math.max(1e-9, math.sqrt(dr * dr + dh * dh))
		slopes[index] = { dh / size, -dr / size }
	end
	for index = 1, #profile - 1 do
		local function Normal(other: { number }?): { number }
			local own = slopes[index]
			if other == nil or own[1] * other[1] + own[2] * other[2] < 0.8 then
				return own
			end
			local r, h = own[1] + other[1], own[2] + other[2]
			local size = math.sqrt(r * r + h * h)
			return { r / size, h / size }
		end
		local rows = {}
		local piece = if type((finish :: any)[1]) == "table" then (finish :: any)[index] else finish
		for step, corner in { profile[index], profile[index + 1] } do
			local normal = Normal(slopes[if step == 1 then index - 1 else index + 1])
			local row = table.create(sides + 1, 0)
			for side = 0, sides do
				local angle = side / sides * 2 * math.pi
				local out = across * math.cos(angle) + third * math.sin(angle)
				row[side + 1] =
					Mesher.Vertex(into, at + out * corner[1] + along * corner[2], normalize(out * normal[1] + along * normal[2]), piece)
			end
			rows[step] = row
		end
		Mesher.Rows(into, rows[1], rows[2])
	end
end

-- A round bar along a line of points. `closed` joins its ends, else they are capped flat.
function Mesher.Tube(
	into: Mesher,
	points: { vector },
	radius: number | (t: number) -> number,
	sides: number,
	finish: Finish,
	closed: boolean?
)
	local count = #points
	local rows = {}
	local side = create(0, 0, 0)
	for index, at in points do
		local before = points[if index > 1 then index - 1 elseif closed then count - 1 else 1]
		local after = points[if index < count then index + 1 elseif closed then 2 else count]
		local along = normalize(after - before)
		if index == 1 then
			side = cross(along, if math.abs(along.y) < 0.9 then create(0, 1, 0) else create(1, 0, 0))
		else
			side -= along * dot(side, along)
		end
		side = normalize(side)
		local third = cross(along, side)
		local size = if type(radius) == "function" then radius((index - 1) / (count - 1)) else radius
		local row = table.create(sides + 1, 0)
		for step = 0, sides do
			local angle = step / sides * 2 * math.pi
			local out = side * math.cos(angle) + third * math.sin(angle)
			row[step + 1] = Mesher.Vertex(into, at + out * size, out, finish)
		end
		rows[index] = row
		if index > 1 then
			Mesher.Rows(into, rows[index - 1], row)
		end
	end
	if not closed then
		for _, stop in { { 1, 2 }, { count, count - 1 } } do
			local face = normalize(points[stop[1]] - points[stop[2]])
			local centre = Mesher.Vertex(into, points[stop[1]], face, finish)
			local ring = {}
			for step, vertex in rows[stop[1]] do
				ring[step] = Mesher.Vertex(into, into.Positions[vertex + 1], face, finish)
			end
			for step = 1, sides do
				Mesher.Triangle(into, centre, ring[step], ring[step + 1])
			end
		end
	end
end

-- The inside of panels: every triangle since `fromTriangle` of `source` again, `depth` further in and facing inwards.
function Mesher.Lining(into: Mesher, source: Mesher, fromTriangle: number, depth: number, finish: Finish)
	local twin: { [number]: number } = {}
	local function Inner(vertex: number): number
		local made = twin[vertex]
		if made == nil then
			local normal = source.Normals[vertex + 1]
			made = Mesher.Vertex(into, source.Positions[vertex + 1] - normal * depth, -normal, finish)
			twin[vertex] = made
		end
		return made
	end
	for index = fromTriangle + 1, #source.Triangles, 3 do
		local a, b, c = source.Triangles[index], source.Triangles[index + 1], source.Triangles[index + 2]
		if not (source.Turned[a] or source.Turned[b] or source.Turned[c]) then
			local list = into.Triangles
			local at = #list
			list[at + 1], list[at + 2], list[at + 3] = Inner(a), Inner(c), Inner(b)
		end
	end
end

-- Adds the other half of the car: everything built since `from` vertices and `fromTriangle` indices, with x turned round.
function Mesher.Mirror(into: Mesher, from: number?, fromTriangle: number?)
	local start, startTriangle = from or 0, fromTriangle or 0
	local count, triangles = #into.Positions, #into.Triangles
	for index = start + 1, count do
		local at, normal = into.Positions[index], into.Normals[index]
		Mesher.Vertex(into, create(-at.x, at.y, at.z), create(-normal.x, normal.y, normal.z), into.Finishes[index])
	end
	local list = into.Triangles
	local shift = count - start
	for index = startTriangle + 1, triangles, 3 do
		local at = #list
		list[at + 1], list[at + 2], list[at + 3] = list[index] + shift, list[index + 2] + shift, list[index + 1] + shift
	end
end

return Mesher
