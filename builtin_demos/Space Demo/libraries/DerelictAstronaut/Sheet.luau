--!strict
-- Gathers one skinned mesh from many pieces: lofted cloth, lathes, boxes with round edges, hoses.
-- Every vertex carries what `Suit.luau` (the surface shader) reads:
--   Attribute0  surface number, fold height -1..1, ambient light kept 0..1, dirt 0..1
--   Attribute1  place on the uncut cloth in metres (xyz), distance off the seams along the limb (w)
--   UV          distance off the seams round the limb (x), and the mean radius of a cloth tube there, plus
--               1 when its long seams are on the Y axis (y). A screen or label has its picture place here.
-- A box of a hard surface has no seams or folds: it carries half its size there instead (x in the
-- seams along, y in the seams round, z in the fold), so that the shader can wear its edges.
-- Distances to a seam are below 0 on one side of it, so that a line between two vertices is exact.

local Surfaces = require(script.Parent.Suit).Surfaces

export type Skin = { number } -- joint, weight, joint, weight ... at most four pairs, joints from 1
-- A closed body on one joint. What lies wholly inside is never seen. A box has round edges, an oval
-- stands on the Y axis of its frame.
type Solid = { Joint: number, Frame: CFrame, Half: Vector3, Round: number, Oval: boolean }
export type Sheet = {
	Count: number,
	Position: { Vector3 },
	Normal: { Vector3 },
	Surface: { number },
	Fold: { number },
	Shade: { number },
	Dirt: { number },
	Cloth: { Vector3 },
	Seam: { number },
	Ring: { number },
	Round: { number },
	Skin: { Skin },
	Indices: { number },
	Solids: { Solid },
}
-- A lathe profile: distance from the axis, height along it. Give a point twice for a sharp edge.
export type Profile = { { number } }

local Sheet = {}

-- What is sewn. The shader looks for seams on these.
local SOFT = { [Surfaces.Cloth] = true, [Surfaces.Orange] = true, [Surfaces.Glove] = true, [Surfaces.Strap] = true }
local NO_SEAM = 1
-- Vertices that are worked on between two breaths.
local SLICE = 512
local TAU = 2 * math.pi

-- What all long work on a sheet calls between two pieces, with what the last was worth: a point is a
-- vertex of the film's kit. It goes on at once, unless who builds has put another in its place that
-- waits.
function Sheet.Rush(_points: number) end
Sheet.Breathe = Sheet.Rush :: (points: number) -> ()

function Sheet.new(): Sheet
	return {
		Count = 0,
		Position = {},
		Normal = {},
		Surface = {},
		Fold = {},
		Shade = {},
		Dirt = {},
		Cloth = {},
		Seam = {},
		Ring = {},
		Round = {},
		Skin = {},
		Indices = {},
		Solids = {},
	}
end

-- Adds a vertex and returns its index from zero.
function Sheet.Add(
	sheet: Sheet,
	position: Vector3,
	normal: Vector3,
	surface: number,
	skin: Skin,
	cloth: Vector3?,
	fold: number?,
	shade: number?,
	dirt: number?,
	seam: number?,
	ring: number?,
	round: number?
): number
	local at = sheet.Count + 1
	sheet.Count = at
	sheet.Position[at] = position
	sheet.Normal[at] = normal
	sheet.Surface[at] = surface
	sheet.Skin[at] = skin
	sheet.Cloth[at] = cloth or position
	sheet.Fold[at] = fold or 0
	sheet.Shade[at] = shade or 1
	sheet.Dirt[at] = dirt or 0
	sheet.Seam[at] = seam or NO_SEAM
	sheet.Ring[at] = ring or NO_SEAM
	sheet.Round[at] = round or 0
	return at - 1
end

-- Joins a grid of vertices that starts at `first`: `rows` rows of `columns`, seen from outside
-- with rows going up and columns going counter-clockwise from above. `flip` turns the faces over.
function Sheet.Join(sheet: Sheet, first: number, rows: number, columns: number, wrap: boolean, flip: boolean?)
	local indices = sheet.Indices
	for row = 0, rows - 2 do
		for column = 0, (if wrap then columns else columns - 1) - 1 do
			local after = (column + 1) % columns
			local a, b = first + row * columns + column, first + row * columns + after
			local c, d = a + columns, b + columns
			if flip then
				b, c = c, b
			end
			table.insert(indices, a)
			table.insert(indices, b)
			table.insert(indices, c)
			table.insert(indices, b)
			table.insert(indices, d)
			table.insert(indices, c)
		end
	end
end

-- Smooth normals of a grid already added at `first`, from its own neighbours.
function Sheet.GridNormals(sheet: Sheet, first: number, rows: number, columns: number, wrap: boolean, flip: boolean?)
	local position, normal = sheet.Position, sheet.Normal
	for row = 0, rows - 1 do
		Sheet.Breathe(columns * 2)
		local below, above = math.max(row - 1, 0) * columns, math.min(row + 1, rows - 1) * columns
		for column = 0, columns - 1 do
			local left = if wrap then (column - 1) % columns else math.max(column - 1, 0)
			local right = if wrap then (column + 1) % columns else math.min(column + 1, columns - 1)
			local base = first + row * columns + 1
			local along = position[first + above + column + 1] - position[first + below + column + 1]
			local across = position[base + right] - position[base + left]
			local out = across:Cross(along)
			if out.Magnitude > 1e-12 then
				normal[base + column] = if flip then -out.Unit else out.Unit
			end
		end
	end
end

-- Turns a profile about the Y axis of `frame`. The outside is on the right of the profile's way.
-- `squash` narrows Z, and `skinAt` (or one skin) places it on the joints by height.
function Sheet.Lathe(
	sheet: Sheet,
	frame: CFrame,
	profile: Profile,
	sides: number,
	surface: number,
	skin: Skin | (number, number) -> Skin,
	options: { Squash: number?, Dirt: number?, Shade: number?, Fold: ((number, number) -> number)? }?
): number
	local squash = options and options.Squash or 1
	local dirt, shade = options and options.Dirt or 0, options and options.Shade or 1
	local first = sheet.Count
	local start = first
	-- A repeated point ends one smooth strip and begins the next.
	local strip = 0
	local function Close()
		if strip >= 2 then
			Sheet.Join(sheet, start, strip, sides, true)
			Sheet.GridNormals(sheet, start, strip, sides, true)
		end
		start = sheet.Count
		strip = 0
	end
	for index, point in profile do
		local previous = profile[index - 1]
		if previous and previous[1] == point[1] and previous[2] == point[2] then
			Close()
		end
		for side = 0, sides - 1 do
			local angle = side / sides * TAU
			local radius = point[1]
			local x, z = math.cos(angle) * radius, -math.sin(angle) * radius * squash
			local at = Vector3.new(x, point[2], z)
			local on: Skin = if type(skin) == "function" then skin(point[2], angle) else skin
			Sheet.Add(sheet, frame:PointToWorldSpace(at), frame:VectorToWorldSpace(Vector3.new(0, 1, 0)), surface, on, at, 0, shade, dirt)
		end
		strip += 1
	end
	Close()
	return first
end

-- A box with round edges, `round` metres in radius. Flat faces stay flat: normals are exact. A `Sunk`
-- box stands in something soft and has no underside.
function Sheet.Box(
	sheet: Sheet,
	frame: CFrame,
	size: Vector3,
	round: number,
	surface: number,
	skin: Skin,
	options: { Steps: number?, Dirt: number?, Shade: number?, Taper: number?, Sunk: boolean? }?
)
	-- A round too small to see is left out, and a small one gets one step.
	local steps = options and options.Steps or (if round < 0.0026 then 0 elseif round < 0.009 then 1 else 2)
	local dirt, shade = options and options.Dirt or 0, options and options.Shade or 1
	local taper = options and options.Taper or 1
	local half = size / 2
	local soft = SOFT[surface]
	local wide, tall, deep = if soft then NO_SEAM else half.X, if soft then NO_SEAM else half.Y, if soft then 0 else half.Z
	round = if steps == 0 then 0 else math.min(round, half.X * 0.999, half.Y * 0.999, half.Z * 0.999)
	local core = half - Vector3.one * round
	-- Stops along an edge: the round, the flat, the round. The value is core sign and turn.
	local stops: { { number } } = if steps == 0 then { { -1, 0 }, { 1, 0 } } else {}
	if steps > 0 then
		for step = 0, steps do
			table.insert(stops, { -1, -math.tan(math.pi / 4 * (1 - step / steps)) })
		end
		for step = 0, steps do
			table.insert(stops, { 1, math.tan(math.pi / 4 * step / steps) })
		end
	end
	-- Only a box that can hold something is worth the asking. It is told of a hair smaller, so that a
	-- face on its own skin stays.
	if #skin == 2 and not soft and half.X * half.Y * half.Z > 1.5e-7 then
		local narrow = math.min(taper, 1)
		local held = Vector3.new(half.X * narrow, half.Y, half.Z * narrow) - Vector3.one * 0.0003
		table.insert(sheet.Solids, { Joint = skin[1], Frame = frame, Half = held, Round = math.min(round, held.X, held.Y, held.Z), Oval = false })
	end
	local count = #stops
	for axis = 0, 2 do
		for _, sign in { -1, 1 } do
			if sign < 0 and axis == 1 and options and options.Sunk then
				continue
			end
			local first = sheet.Count
			for row = 1, count do
				for column = 1, count do
					local a, b = stops[column], stops[row]
					local inner, lean
					if axis == 0 then
						inner = Vector3.new(sign * core.X, a[1] * core.Y, b[1] * core.Z)
						lean = Vector3.new(sign, a[2], b[2]).Unit
					elseif axis == 1 then
						inner = Vector3.new(b[1] * core.X, sign * core.Y, a[1] * core.Z)
						lean = Vector3.new(b[2], sign, a[2]).Unit
					else
						inner = Vector3.new(a[1] * core.X, b[1] * core.Y, sign * core.Z)
						lean = Vector3.new(a[2], b[2], sign).Unit
					end
					local at = inner + lean * round
					local place = at
					if taper ~= 1 then
						local narrow = 1 + (taper - 1) * (at.Y / size.Y + 0.5)
						at = Vector3.new(at.X * narrow, at.Y, at.Z * narrow)
					end
					Sheet.Add(sheet, frame:PointToWorldSpace(at), frame:VectorToWorldSpace(lean), surface, skin, place, deep, shade, dirt, wide, tall)
				end
			end
			Sheet.Join(sheet, first, count, count, false, sign < 0)
		end
	end
end

-- The dirt and the shade in the corner where something stands on a flat face: a thin band on the
-- face round that thing. `inner` and `outer` are loops of as many points, counter-clockwise as seen
-- from outside, inner ones under the thing. Points and `normal` are in `frame`, whose places the
-- paint of the face follows.
function Sheet.Grime(sheet: Sheet, frame: CFrame, inner: { Vector3 }, outer: { Vector3 }, normal: Vector3, surface: number, skin: Skin, dirt: number)
	local first = sheet.Count
	for row, loop in { outer, inner } do
		for _, at in loop do
			Sheet.Add(
				sheet,
				frame:PointToWorldSpace(at + normal * 0.0012),
				frame:VectorToWorldSpace(normal),
				surface,
				skin,
				at,
				0,
				if row == 1 then 1 else 0.35,
				if row == 1 then dirt else 1
			)
		end
	end
	Sheet.Join(sheet, first, 2, #inner, true)
end

-- A hose along points, with `sides` around it. `radiusAt` takes metres from the start, for ribs.
function Sheet.Hose(
	sheet: Sheet,
	points: { Vector3 },
	radiusAt: (number) -> number,
	sides: number,
	surface: number,
	skin: Skin | (number) -> Skin,
	dirt: number?
)
	local first = sheet.Count
	local forward = (points[2] - points[1]).Unit
	local side = forward:Cross(if math.abs(forward.Y) < 0.9 then Vector3.yAxis else Vector3.xAxis).Unit
	local walked = 0
	for index, point in points do
		if index > 1 then
			walked += (point - points[index - 1]).Magnitude
		end
		local way = (points[math.min(index + 1, #points)] - points[math.max(index - 1, 1)]).Unit
		-- The frame is carried along, so a hose never twists.
		side = (side - way * side:Dot(way)).Unit
		local up = side:Cross(way)
		local radius = radiusAt(walked)
		local on: Skin = if type(skin) == "function" then skin(walked) else skin
		for column = 0, sides - 1 do
			local angle = column / sides * TAU
			local out = side * math.cos(angle) + up * math.sin(angle)
			local cloth = Vector3.new(math.cos(angle) * radius, walked, math.sin(angle) * radius)
			Sheet.Add(sheet, point + out * radius, out, surface, on, cloth, 0, 1, dirt or 0)
		end
	end
	Sheet.Join(sheet, first, #points, sides, true, true)
	Sheet.GridNormals(sheet, first, #points, sides, true, true)
end

-- A flat strap along points, `wide` across and `thick` through. `out` says which way its face looks.
function Sheet.Ribbon(
	sheet: Sheet,
	points: { Vector3 },
	out: (Vector3, number) -> Vector3,
	wide: number,
	thick: number,
	surface: number,
	skin: Skin | (Vector3) -> Skin,
	dirt: number?
)
	local first = sheet.Count
	local corners = { { -1, 0 }, { -0.94, 1 }, { 0.94, 1 }, { 1, 0 }, { 0.94, -1 }, { -0.94, -1 } }
	local walked = 0
	for index, point in points do
		if index > 1 then
			walked += (point - points[index - 1]).Magnitude
		end
		local way = (points[math.min(index + 1, #points)] - points[math.max(index - 1, 1)]).Unit
		local face = out(point, index)
		local aside = way:Cross(face).Unit
		face = aside:Cross(way)
		local on: Skin = if type(skin) == "function" then skin(point) else skin
		for _, corner in corners do
			local at = point + aside * corner[1] * wide / 2 + face * corner[2] * thick / 2
			local lean = (aside * corner[1] * 0.35 + face * corner[2]).Unit
			Sheet.Add(sheet, at, lean, surface, on, Vector3.new(corner[1] * wide / 2, corner[2] * 0.0001, walked), 0, 1, dirt or 0)
		end
	end
	Sheet.Join(sheet, first, #points, #corners, true)
end

-- Points on a smooth curve through `knots`, about `step` metres apart.
function Sheet.Curve(knots: { Vector3 }, step: number): { Vector3 }
	local points = { knots[1] }
	for index = 1, #knots - 1 do
		local a, b = knots[math.max(index - 1, 1)], knots[index]
		local c, d = knots[index + 1], knots[math.min(index + 2, #knots)]
		local pieces = math.max(1, math.ceil((c - b).Magnitude / step))
		for piece = 1, pieces do
			local t = piece / pieces
			local t2, t3 = t * t, t * t * t
			table.insert(
				points,
				(b * 2 + (c - a) * t + (a * 2 - b * 5 + c * 4 - d) * t2 + (b * 3 - a - c * 3 + d) * t3) * 0.5
			)
		end
	end
	return points
end

-- Adds a copy of `source` in a mirror across x = 0. `other` names the joint across for each joint.
function Sheet.Mirror(sheet: Sheet, source: Sheet, other: { number })
	local first = sheet.Count
	local over = Vector3.new(-1, 1, 1)
	for index = 1, source.Count do
		local skin: Skin = {}
		for at, value in source.Skin[index] do
			skin[at] = if at % 2 == 1 then other[value] else value
		end
		Sheet.Add(
			sheet,
			source.Position[index] * over,
			source.Normal[index] * over,
			source.Surface[index],
			skin,
			source.Cloth[index],
			source.Fold[index],
			source.Shade[index],
			source.Dirt[index],
			source.Seam[index],
			source.Ring[index],
			source.Round[index]
		)
	end
	for index = 1, #source.Indices, 3 do
		table.insert(sheet.Indices, first + source.Indices[index])
		table.insert(sheet.Indices, first + source.Indices[index + 2])
		table.insert(sheet.Indices, first + source.Indices[index + 1])
	end
end

-- Adds a copy of `source` as it is, or of only so many of its first vertices and indices.
function Sheet.Copy(sheet: Sheet, source: Sheet, vertices: number?, indices: number?)
	local first = sheet.Count
	for index = 1, vertices or source.Count do
		if index % SLICE == 0 then
			Sheet.Breathe(SLICE * 2)
		end
		Sheet.Add(
			sheet,
			source.Position[index],
			source.Normal[index],
			source.Surface[index],
			source.Skin[index],
			source.Cloth[index],
			source.Fold[index],
			source.Shade[index],
			source.Dirt[index],
			source.Seam[index],
			source.Ring[index],
			source.Round[index]
		)
	end
	local from = source.Indices
	for index = 1, indices or #from do
		table.insert(sheet.Indices, first + from[index])
	end
end

-- Tells `Bury` of a round body that a box does not describe, such as the chest under the cloth.
function Sheet.Oval(sheet: Sheet, joint: number, frame: CFrame, half: Vector3)
	table.insert(sheet.Solids, { Joint = joint, Frame = frame, Half = half, Round = 0, Oval = true })
end

local function Inside(solid: Solid, at: Vector3): boolean
	local place = solid.Frame:PointToObjectSpace(at)
	local half = solid.Half
	if math.abs(place.X) >= half.X or math.abs(place.Y) >= half.Y or math.abs(place.Z) >= half.Z then
		return false
	end
	if solid.Oval then
		return (place.X / half.X) ^ 2 + (place.Z / half.Z) ^ 2 < 1
	end
	local round = solid.Round
	local off = Vector3.new(
		math.max(math.abs(place.X) - half.X + round, 0),
		math.max(math.abs(place.Y) - half.Y + round, 0),
		math.max(math.abs(place.Z) - half.Z + round, 0)
	)
	return off.Magnitude < round or round == 0
end

-- Takes out the faces that lie wholly inside a box or an oval on their own joint: backs of things that
-- are sunk in others. Both are convex, so three corners inside mean the whole face is. The vertices
-- stay, because morph targets count them.
function Sheet.Bury(sheet: Sheet)
	-- For each vertex the solids round it, by number.
	local round: { [number]: { [number]: boolean } } = {}
	for number, solid in sheet.Solids do
		Sheet.Breathe(sheet.Count // 8)
		for vertex, skin in sheet.Skin do
			if skin[1] == solid.Joint and #skin == 2 and Inside(solid, sheet.Position[vertex]) then
				local list = round[vertex] or {}
				list[number] = true
				round[vertex] = list
			end
		end
	end
	local kept: { number } = {}
	local indices = sheet.Indices
	for index = 1, #indices, 3 do
		local a, b, c = indices[index], indices[index + 1], indices[index + 2]
		local first, second, third = round[a + 1], round[b + 1], round[c + 1]
		local buried = false
		if first and second and third then
			for number in first do
				buried = buried or (second[number] and third[number]) == true
			end
		end
		if not buried then
			table.insert(kept, a)
			table.insert(kept, b)
			table.insert(kept, c)
		end
	end
	sheet.Indices = kept
end

-- Hands the sheet to a new EditableMesh. Two loose corner vertices make its box a cube of `half`
-- about `middle`, so a part of twice that size draws it at the size it was built.
function Sheet.Commit(sheet: Sheet, half: number, middle: Vector3, name: string): EditableMesh
	Sheet.Add(sheet, middle + Vector3.one * half, Vector3.yAxis, 0, { 1, 1 })
	Sheet.Add(sheet, middle - Vector3.one * half, Vector3.yAxis, 0, { 1, 1 })
	local STRIDE = 88
	local vertices = buffer.create(sheet.Count * STRIDE)
	local writef32, writeu16 = buffer.writef32, buffer.writeu16
	for index = 1, sheet.Count do
		if index % SLICE == 0 then
			Sheet.Breathe(SLICE * 4)
		end
		local base = (index - 1) * STRIDE
		local p, n, c = sheet.Position[index] - middle, sheet.Normal[index], sheet.Cloth[index]
		writef32(vertices, base, p.X)
		writef32(vertices, base + 4, p.Y)
		writef32(vertices, base + 8, p.Z)
		writef32(vertices, base + 12, n.X)
		writef32(vertices, base + 16, n.Y)
		writef32(vertices, base + 20, n.Z)
		writef32(vertices, base + 24, sheet.Surface[index])
		writef32(vertices, base + 28, sheet.Fold[index])
		writef32(vertices, base + 32, sheet.Shade[index])
		writef32(vertices, base + 36, sheet.Dirt[index])
		writef32(vertices, base + 40, c.X)
		writef32(vertices, base + 44, c.Y)
		writef32(vertices, base + 48, c.Z)
		writef32(vertices, base + 52, sheet.Seam[index])
		local skin = sheet.Skin[index]
		for slot = 0, 3 do
			local joint = skin[slot * 2 + 1]
			if joint then
				writeu16(vertices, base + 56 + slot * 2, joint - 1)
				writef32(vertices, base + 64 + slot * 4, skin[slot * 2 + 2])
			end
		end
		-- What shows the picture is given its place there (0..1) as its cloth place.
		local surface = sheet.Surface[index]
		local pictured = surface == Surfaces.Screen or surface == Surfaces.Label
		writef32(vertices, base + 80, if pictured then c.X else sheet.Ring[index])
		writef32(vertices, base + 84, if pictured then c.Y else sheet.Round[index])
	end
	local indices = buffer.create(#sheet.Indices * 4)
	for index, vertex in sheet.Indices do
		buffer.writeu32(indices, (index - 1) * 4, vertex)
	end
	-- The engine checks and sends every vertex too.
	Sheet.Breathe(sheet.Count)
	local mesh = Instance.new("EditableMesh")
	mesh.Name = name
	local taken = mesh:SetGeometryFromBuffer({
		VertexCount = sheet.Count,
		Stride = STRIDE,
		Position = 0,
		Normal = 12,
		Attribute0 = 24,
		Attribute1 = 40,
		Joints = 56,
		Weights = 64,
		UV = 80,
	}, vertices, indices)
	assert(taken, `the {name} mesh was refused`)
	return mesh
end

return Sheet
