--!native
--!strict
--!optimize 2
-- Skins drawn over sections: bodies that are round, fins that are thin, and how a fin grows out of a body.
-- Lengths are shares of the animal's own size, it looks along -Z and its right is +X.

local Mesh = require(script.Parent.Parent.ReefKit.Mesh)

local Loft = {}

-- 0 below `low`, 1 above `high`, and a soft step between.
function Loft.Smooth(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- Reads a table of rows by its first column: `keys(at, column)`. The line runs through every row without going
-- past the highest or the lowest of two neighbours.
export type Keys = (at: number, column: number) -> number
function Loft.Keys(rows: { { number } }): Keys
	local count, wide = #rows, #rows[1]
	local slopes: { { number } } = {}
	for index = 1, count do
		slopes[index] = {}
		for column = 2, wide do
			local function rise(from: number): number
				return (rows[from + 1][column] - rows[from][column]) / (rows[from + 1][1] - rows[from][1])
			end
			local slope
			if index == 1 then
				slope = rise(1)
			elseif index == count then
				slope = rise(count - 1)
			else
				local before, after = rise(index - 1), rise(index)
				slope = if before * after <= 0
					then 0
					else math.sign(before) * math.min((math.abs(before) + math.abs(after)) / 2, 3 * math.min(math.abs(before), math.abs(after)))
			end
			slopes[index][column] = slope
		end
	end
	return function(at: number, column: number): number
		local index = 1
		while index < count - 1 and at > rows[index + 1][1] do
			index += 1
		end
		local low, high = rows[index], rows[index + 1]
		local span = high[1] - low[1]
		local t = math.clamp((at - low[1]) / span, 0, 1)
		local t2 = t * t
		local t3 = t2 * t
		return low[column] * (2 * t3 - 3 * t2 + 1)
			+ slopes[index][column] * span * (t3 - 2 * t2 + t)
			+ high[column] * (3 * t2 - 2 * t3)
			+ slopes[index + 1][column] * span * (t3 - t2)
	end
end

export type Skin = {
	-- Sections, and points round each of them. A closed section has its first point twice.
	Rows: number,
	Row: number,
	Closed: boolean,
	Flip: boolean?,
	-- Where point `v` of section `u` is, both from 0 to 1.
	At: (u: number, v: number) -> Vector3,
	-- Changes the normal, for a skin that grows out of another one.
	Normal: ((u: number, v: number, place: Vector3, normal: Vector3) -> Vector3)?,
	-- Writes the free rows of the point made last.
	Data: (b: Mesh.Builder, u: number, v: number, place: Vector3, normal: Vector3) -> (),
}

-- Lays a skin. The outside is where `v` across and `u` on have their cross product.
function Loft.Lay(b: Mesh.Builder, skin: Skin)
	local rows, row = skin.Rows, skin.Row
	local places: { Vector3 } = table.create(rows * row, Vector3.zero)
	for down = 0, rows - 1 do
		for across = 0, row - 1 do
			local v = if skin.Closed and across == row - 1 then 0 else across / (row - 1)
			places[down * row + across + 1] = skin.At(down / (rows - 1), v)
		end
	end
	local first = b.Count
	local side = if skin.Flip then -1 else 1
	for down = 0, rows - 1 do
		local above, below = math.max(down - 1, 0) * row + 1, math.min(down + 1, rows - 1) * row + 1
		for across = 0, row - 1 do
			local left = if across > 0 then across - 1 elseif skin.Closed then row - 2 else 0
			local right = if across < row - 1 then across + 1 elseif skin.Closed then 1 else row - 1
			local here = down * row + 1
			local along = places[below + across] - places[above + across]
			local round = places[here + right] - places[here + left]
			local normal = round:Cross(along) * side
			if round.Magnitude < 1e-5 then
				-- A section drawn together to a point looks away from its neighbour.
				local other = if down == 0 then below else above
				normal = places[here + across] - (places[other] + places[other + (row - 1) // 2]) / 2
			end
			normal = if normal.Magnitude > 1e-12 then normal.Unit else Vector3.yAxis
			local u, v = down / (rows - 1), across / (row - 1)
			local place = places[here + across]
			if skin.Normal then
				normal = skin.Normal(u, v, place, normal)
			end
			Mesh.Point(b, place, normal, u, v)
			skin.Data(b, u, v, place, normal)
		end
	end
	Mesh.Grid(b, first, row, rows, skin.Flip)
end

-- A body: sections round a line along Z. `Keys` has columns: a place of its own from 0 to 1, z, the height of the
-- line, half the width, how far up and how far down from the line, and how square the upper and the lower half
-- are (2 is an ellipse).
export type Body = {
	Keys: Keys,
	-- Where the section is that lies at `z`.
	Find: (z: number) -> number,
	-- A place on the skin: section, and the angle round it, 0 to the right and a quarter turn up.
	At: (q: number, angle: number) -> Vector3,
	-- The way out of the skin there.
	Out: (q: number, angle: number) -> Vector3,
	-- The section and the angle that a place is nearest to.
	Near: (place: Vector3) -> (number, number),
}

-- `press` moves the skin in or out by as much as it returns, for eyes, lips and folds.
function Loft.Body(rows: { { number } }, press: ((z: number, x: number, y: number, angle: number) -> number)?): Body
	local keys = Loft.Keys(rows)
	local function find(z: number): number
		local low, high = 0, 1
		for _ = 1, 22 do
			local middle = (low + high) / 2
			if keys(middle, 2) < z then
				low = middle
			else
				high = middle
			end
		end
		return (low + high) / 2
	end
	local function at(q: number, angle: number): Vector3
		local x, y = math.cos(angle), math.sin(angle)
		local wide = math.max(keys(q, 4), 1e-6)
		local tall = math.max(keys(q, if y >= 0 then 5 else 6), 1e-6)
		local power = keys(q, if y >= 0 then 7 else 8)
		local far = ((math.abs(x) / wide) ^ power + (math.abs(y) / tall) ^ power) ^ (-1 / power)
		local z = keys(q, 2)
		if press then
			far += press(z, x * far, y * far, angle)
		end
		return Vector3.new(x * far, keys(q, 3) + y * far, z)
	end
	return {
		Keys = keys,
		Find = find,
		At = at,
		Out = function(q: number, angle: number): Vector3
			local along = at(math.min(q + 0.004, 1), angle) - at(math.max(q - 0.004, 0), angle)
			return (at(q, angle + 0.02) - at(q, angle - 0.02)):Cross(along).Unit
		end,
		Near = function(place: Vector3): (number, number)
			local q = find(place.Z)
			return q, math.atan2(place.Y - keys(q, 3), place.X)
		end,
	}
end

-- How thick a wing is at a share of its depth, as a share of its thickest place. The front is round and the
-- back sharp.
local function Foil(c: number): number
	return 5 * (0.2969 * math.sqrt(c) - 0.126 * c - 0.3516 * c * c + 0.2843 * c * c * c - 0.1036 * c * c * c * c) * 2
end
Loft.Foil = Foil

export type Fin = {
	Rows: number,
	Row: number,
	-- The front edge and the back edge from root to tip: how far along `Chord`, how far along `Span`.
	Front: { { number } },
	Back: { { number } },
	Chord: Vector3,
	Span: Vector3,
	Root: Vector3,
	-- Half the thickness at root and tip, as a share of the depth there.
	Thick: number,
	Thin: number,
	-- Moved by this times the square of how far out, for a fin that is not flat.
	Arch: Vector3?,
	-- The body it grows from, how much of the span the root's fillet takes, and how wide that is.
	From: Body?,
	Fillet: number?,
	Flare: number?,
	-- `out` is 0 at the root to 1 at the tip, `depth` 0 at the front to 1 at the back, and `side` is 1 on the face
	-- that looks along `Chord` cross `Span`.
	Data: (b: Mesh.Builder, out: number, depth: number, side: number, place: Vector3, normal: Vector3) -> (),
}

local function Points(list: { { number } }): Keys
	local rows = {}
	for index, point in list do
		rows[index] = { (index - 1) / (#list - 1), point[1], point[2] }
	end
	return Loft.Keys(rows)
end

function Loft.Fin(b: Mesh.Builder, fin: Fin)
	local front, back = Points(fin.Front), Points(fin.Back)
	local chord, span = fin.Chord.Unit, fin.Span
	local face = chord:Cross(span).Unit
	local arch = fin.Arch or Vector3.zero
	local reach, flare = fin.Fillet or 0.16, fin.Flare or 0
	local body = fin.From
	local function fillet(u: number): number
		return if body then math.max(1 - u / reach, 0) ^ 2 else 0
	end
	Loft.Lay(b, {
		Rows = fin.Rows,
		Row = fin.Row,
		Closed = true,
		At = function(u: number, v: number): Vector3
			-- More sections at the root and the tip, where it bends most.
			local s = u + 0.12 * math.sin(u * 2 * math.pi) * -0.5
			local turn = v * 2 * math.pi
			local depth = 0.5 - 0.5 * math.cos(turn)
			local side = if turn <= math.pi then 1 else -1
			local soft = fillet(s)
			local fx, fy, bx, by = front(s, 2), front(s, 3), back(s, 2), back(s, 3)
			fx -= soft * flare * 1.6
			bx += soft * flare * 1.6
			local x, y = fx + (bx - fx) * depth, fy + (by - fy) * depth
			local deep = math.sqrt((bx - fx) ^ 2 + (by - fy) ^ 2)
			local thick = Foil(depth) * deep * (fin.Thick + (fin.Thin - fin.Thick) * s)
			thick += soft * flare * math.sin(depth * math.pi) ^ 0.7
			local place = fin.Root + chord * x + span * y + arch * (y * y) + face * (thick * side)
			if body and soft > 0 then
				local q, angle = body.Near(place)
				local skin = body.At(q, angle)
				local under = skin - body.Out(q, angle) * 0.0015
				-- Down to the skin at the root, and nowhere inside it further out.
				place = place:Lerp(under, soft ^ 1.5)
			end
			return place
		end,
		Normal = if body
			then function(u: number, _v: number, place: Vector3, normal: Vector3): Vector3
				local s = u + 0.12 * math.sin(u * 2 * math.pi) * -0.5
				local soft = fillet(s)
				if soft <= 0 then
					return normal
				end
				local q, angle = body.Near(place)
				return normal:Lerp(body.Out(q, angle), math.min(soft * 1.15, 1)).Unit
			end
			else nil,
		Data = function(builder: Mesh.Builder, u: number, v: number, place: Vector3, normal: Vector3)
			local s = u + 0.12 * math.sin(u * 2 * math.pi) * -0.5
			local turn = v * 2 * math.pi
			fin.Data(builder, s, 0.5 - 0.5 * math.cos(turn), if turn <= math.pi then 1 else -1, place, normal)
		end,
	})
end

-- A ball that stands half out of the skin, for an eye. `out` is the way it looks and `flat` how deep it is
-- against its width. The data gets how far from its middle a point is, 0 to 1, and the angle round it.
function Loft.Ball(
	b: Mesh.Builder,
	middle: Vector3,
	out: Vector3,
	radius: number,
	flat: number,
	data: (b: Mesh.Builder, far: number, turn: number, place: Vector3, normal: Vector3) -> ()
)
	local frame = CFrame.lookAt(Vector3.zero, out)
	Loft.Lay(b, {
		Rows = 12,
		Row = 25,
		Closed = true,
		At = function(u: number, v: number): Vector3
			local far, turn = u * 1.75, v * 2 * math.pi
			local x, y = math.sin(far) * math.cos(turn), math.sin(far) * math.sin(turn)
			return middle + frame:VectorToWorldSpace(Vector3.new(x, y, -math.cos(far) * flat)) * radius
		end,
		Normal = function(_u: number, _v: number, place: Vector3, _normal: Vector3): Vector3
			local way = frame:VectorToObjectSpace(place - middle)
			return frame:VectorToWorldSpace(Vector3.new(way.X, way.Y, way.Z / (flat * flat))).Unit
		end,
		Data = function(builder: Mesh.Builder, u: number, v: number, place: Vector3, normal: Vector3)
			data(builder, u * 1.75 / (math.pi / 2), v * 2 * math.pi, place, normal)
		end,
	})
end

return Loft
