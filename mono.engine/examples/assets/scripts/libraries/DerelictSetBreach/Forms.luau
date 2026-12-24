--!strict
--!native
-- Shapes only this set needs: plates cut to any outline, webs with oval holes, torn and
-- crumpled sheet, loose wires. They write into a batch of the kit like the kit's own.
local Kit = require(script.Parent.Parent.DerelictKit)
local Mesh = require(script.Parent.Parent.DerelictKit.Mesh)

type Batch = Kit.Batch
type Patch = Kit.Patch
local v = Vector3.new

local Forms = {}

-- A direction, any as likely as another.
function Forms.Anywhere(random: Random): Vector3
	local y, angle = random:NextNumber(-1, 1), random:NextNumber(0, math.pi * 2)
	local flat = math.sqrt(1 - y * y)
	return v(math.cos(angle) * flat, y, math.sin(angle) * flat)
end

export type PutOptions = {
	-- Metres one unit of the batch stands for, 1 unless said. Small things are built in
	-- decimetres, so that bevels and round parts get the sides they need close up.
	Scale: number?,
	-- How many times finer than the kit's own the picture on them is.
	Grain: number?,
	Shadow: boolean?,
	Hide: number?,
	-- Colour of a surface in this batch, by its name.
	Tints: { [string]: Color3 }?,
	Glows: { [string]: number }?,
	Name: string?,
}

-- Triangles put so far, by the name they were put under, for the set's one line in the log.
Forms.Tally = {} :: { [string]: number }

-- Turns a batch into parts at `origin`.
function Forms.Put(batch: Batch, parent: Instance, origin: CFrame, options: PutOptions?): { [string]: MeshPart }
	local choice: PutOptions = options or {}
	local label = choice.Name or "Parts"
	Forms.Tally[label] = (Forms.Tally[label] or 0) + Kit.Triangles(batch)
	local grain = (choice.Grain or 1) * (choice.Scale or 1)
	if grain ~= 1 then
		for name, bag in batch.Bags do
			-- Ink reads its flakes by the metre as well, and looks right with them small.
			for index = 0, bag.VertexCount - 1 do
				local at = index * 48 + 24
				buffer.writef32(bag.Vertices, at, buffer.readf32(bag.Vertices, at) * grain)
				buffer.writef32(bag.Vertices, at + 4, buffer.readf32(bag.Vertices, at + 4) * grain)
			end
		end
	end
	local parts = Kit.Place(batch, parent, origin, { Shadow = choice.Shadow, Hide = choice.Hide, Name = choice.Name })
	local scale = choice.Scale or 1
	for name, part in parts do
		if scale ~= 1 then
			local place = origin:ToObjectSpace(part.CFrame)
			part.Size *= scale
			part.CFrame = origin * (place.Rotation + place.Position * scale)
		end
		local tint = if choice.Tints ~= nil then choice.Tints[name] else nil
		local glow = if choice.Glows ~= nil then choice.Glows[name] else nil
		if tint ~= nil or glow ~= nil then
			Kit.Apply(part, name, { Tint = tint, Glow = glow })
		end
	end
	return parts
end

-- Corners of a rectangle with its corners cut off, turning left.
function Forms.Octagon(width: number, height: number, cut: number, low: number?): { Vector2 }
	local x, y, c, d = width / 2, height / 2, cut, low or cut
	return {
		Vector2.new(-x + d, -y),
		Vector2.new(x - d, -y),
		Vector2.new(x, -y + d),
		Vector2.new(x, y - c),
		Vector2.new(x - c, y),
		Vector2.new(-x + c, y),
		Vector2.new(-x, y - c),
		Vector2.new(-x, -y + d),
	}
end

-- A convex outline moved inwards by `inset` on every side.
local function Inset(points: { Vector2 }, inset: number): { Vector2 }
	local moved: { Vector2 } = {}
	local count = #points
	for index, point in points do
		local before, after = points[(index - 2) % count + 1], points[index % count + 1]
		local a, b = (point - before).Unit, (after - point).Unit
		local na, nb = Vector2.new(-a.Y, a.X), Vector2.new(-b.Y, b.X)
		local middle = na + nb
		moved[index] = point + middle * (inset / math.max(middle:Dot(na), 0.2))
	end
	return moved
end

-- A convex plate: `points` turn left seen from +Z of `at`, which is the middle of its back.
-- Its front edge is bevelled, its back only if `both`. 10 tris a corner.
--
-- @param soil How much dirt lies along its rim, 0 to 1, more of it in the lower half; none unless said.
function Forms.Prism(batch: Batch, surface: string, at: CFrame, points: { Vector2 }, depth: number, bevel: number?, both: boolean?, soil: number?)
	local cut = math.min(bevel or depth * 0.12, depth * 0.45)
	local frame = batch.Frame * at
	local bag = Mesh.Bag(batch, surface)
	local seed = batch.Seed
	local small = Inset(points, cut)
	local count = #points
	local dirt = soil or 0
	local function put(p: Vector2, z: number, normal: Vector3, u: number, w: number, edge: number, clean: boolean?): number
		local lies = if clean then 0 else dirt * (if p.Y < 0 then 1 else 0.45)
		return Mesh.Vertex(bag, frame:PointToWorldSpace(v(p.X, p.Y, z)), frame:VectorToWorldSpace(normal), u, w, seed, edge, lies)
	end
	-- The front, with a worn band along its rim.
	local function face(z: number, way: number, worn: boolean)
		local band = Inset(points, cut * 4)
		local normal = v(0, 0, way)
		local centre = Vector2.zero
		for _, p in points do
			centre += p / count
		end
		local rims: { number } = {}
		for index = 1, count do
			table.insert(rims, put(small[index], z, normal, small[index].X, small[index].Y, if worn then 0.75 else 0.2))
		end
		local inner: { number } = {}
		for index = 1, count do
			-- A plate thinner than its worn band has none.
			local p = band[index]
			local fits = (p - centre):Dot(small[index] - centre) > 0
			local at2 = if fits then p else centre
			table.insert(inner, put(at2, z, normal, at2.X, at2.Y, 0, true))
		end
		local middle = put(centre, z, normal, centre.X, centre.Y, 0, true)
		for index = 1, count do
			local after = index % count + 1
			if way > 0 then
				Mesh.Quad(bag, rims[index], rims[after], inner[after], inner[index])
				Mesh.Triangle(bag, inner[index], inner[after], middle)
			else
				Mesh.Quad(bag, rims[index], inner[index], inner[after], rims[after])
				Mesh.Triangle(bag, inner[index], middle, inner[after])
			end
		end
	end
	face(depth, 1, true)
	if both then
		face(0, -1, true)
	end
	local low = if both then cut else 0
	local round = 0
	for index = 1, count do
		local after = index % count + 1
		local a, b = points[index], points[after]
		local way = (b - a).Unit
		local side = v(way.Y, -way.X, 0)
		local long = (b - a).Magnitude
		local one, two = put(a, low, side, round, 0, 0.3), put(b, low, side, round + long, 0, 0.3)
		local three, four = put(b, depth - cut, side, round + long, depth, 0.8), put(a, depth - cut, side, round, depth, 0.8)
		Mesh.Quad(bag, one, two, three, four)
		local up = v(0, 0, 1)
		local five, six = put(b, depth - cut, side, round + long, depth, 1), put(a, depth - cut, side, round, depth, 1)
		local seven, eight = put(small[after], depth, up, round + long, depth + cut, 1), put(small[index], depth, up, round, depth + cut, 1)
		Mesh.Quad(bag, six, five, seven, eight)
		if both then
			local nine, ten = put(a, cut, side, round, 0, 1), put(b, cut, side, round + long, 0, 1)
			local down = v(0, 0, -1)
			local far, near = put(small[after], 0, down, round + long, -cut, 1), put(small[index], 0, down, round, -cut, 1)
			Mesh.Quad(bag, ten, nine, near, far)
		end
		round += long
	end
end

-- A plate on a patch whose rim is dirty: soot sits in the joins and thins out over `rim`
-- metres. 50 tris, and 10 more for each step that a round patch needs along u.
function Forms.Sooty(batch: Batch, surface: string, patch: Patch, u0: number, v0: number, u1: number, v1: number, height: number, rim: number)
	local bag = Mesh.Bag(batch, surface)
	local cut = math.min(0.005, height * 0.6)
	local first = bag.VertexCount
	local function ladder(from: number, to: number): { number }
		return { from, from + cut, from + rim, to - rim, to - cut, to }
	end
	local us, vs = ladder(u0, u1), ladder(v0, v1)
	-- How near the rim each step is: at the foot of the plate, on its bevel, inside.
	local SHELTER, WORN = { 1, 0.95, 0.05, 0.05, 0.95, 1 }, { 0, 0.62, 0, 0, 0.62, 0 }
	local more = math.clamp(math.ceil((u1 - u0 - rim * 2) / patch.Step), 1, 12) - 1
	local last = 6 + more
	for index = 1, more do
		table.insert(us, 3 + index, u0 + rim + (u1 - u0 - rim * 2) * index / (more + 1))
	end
	for a, u in us do
		-- Which of the six steps of a flat plate this one is like.
		local like = if a <= 3 then a elseif a > 3 + more then a - more else 3
		for b, w in vs do
			local low = a == 1 or a == last or b == 1 or b == 6
			local place = batch.Frame * patch.At(u, w, if low then 0 else height)
			local lean = v(if a == 1 then -1 elseif a == last then 1 else 0, if b == 1 then -1 elseif b == 6 then 1 else 0, if low then 0.3 else 1)
			Mesh.Vertex(bag, place.Position, place:VectorToWorldSpace(lean.Unit), u, w, batch.Seed, math.max(WORN[like], WORN[b]), math.max(SHELTER[like], SHELTER[b]))
		end
	end
	for a = 0, last - 2 do
		for b = 0, 4 do
			local at = first + a * 6 + b
			Mesh.Quad(bag, at, at + 6, at + 7, at + 1)
		end
	end
end

-- A blot of ink with a soft uneven outline, for soot, scorch and spilt oil. 14 tris.
--
-- @param lift How far it lies off the patch, 0.0012 unless said.
-- @param rough How ragged its outline is, 0.12 unless said; 0.4 is flaked paint.
function Forms.Stain(batch: Batch, ink: string, patch: Patch, u: number, w: number, wide: number, high: number, lift: number?, rough: number?)
	local random = batch.Random
	Kit.Piece(batch)
	local bag = Mesh.Bag(batch, ink)
	local function put(x: number, y: number): number
		local place = batch.Frame * patch.At(math.clamp(x, 0, patch.Width), math.clamp(y, 0, patch.Height), lift or 0.0012)
		return Mesh.Vertex(bag, place.Position, place.ZVector, x, y, batch.Seed, 0, 0)
	end
	local middle = put(u, w)
	local shake = rough or 0.12
	local lean, waist = random:NextNumber(0, 6), random:NextNumber(0.1, 0.3)
	for step = 0, 13 do
		local angle = step / 14 * math.pi * 2
		local reach = (0.75 + waist * math.sin(angle * 2 + lean) + random:NextNumber(-shake, shake)) / 2
		put(u + math.cos(angle) * reach * wide, w + math.sin(angle) * reach * high)
	end
	for step = 0, 13 do
		Mesh.Triangle(bag, middle, middle + 1 + step, middle + 1 + (step + 1) % 14)
	end
end

-- A flake of paint gone from a flat sheet: the old primer, and off its middle what of it went down to
-- the steel. Small ones show primer only. 8 or 14 tris.
--
-- @param turn How far its length is turned from u, in radians.
function Forms.Flake(batch: Batch, primer: string, steel: string, patch: Patch, u: number, w: number, long: number, wide: number, turn: number, lift: number)
	local random = batch.Random
	Kit.Piece(batch)
	local along, across = Vector2.new(math.cos(turn), math.sin(turn)), Vector2.new(-math.sin(turn), math.cos(turn))
	local function skin(surface: string, corners: number, middle: Vector2, size: number, high: number)
		local bag = Mesh.Bag(batch, surface)
		local function put(p: Vector2): number
			local place = batch.Frame * patch.At(math.clamp(p.X, 0, patch.Width), math.clamp(p.Y, 0, patch.Height), high)
			return Mesh.Vertex(bag, place.Position, place.ZVector, p.X, p.Y, batch.Seed, 0, 0)
		end
		local hub = put(middle)
		for corner = 0, corners - 1 do
			local angle = (corner + random:NextNumber(-0.3, 0.3)) / corners * math.pi * 2
			local reach = random:NextNumber(0.4, 1.25) * size / 2
			put(middle + along * (math.cos(angle) * reach * long) + across * (math.sin(angle) * reach * wide))
		end
		for corner = 0, corners - 1 do
			Mesh.Triangle(bag, hub, hub + 1 + corner, hub + 1 + (corner + 1) % corners)
		end
	end
	local middle = Vector2.new(u, w)
	skin(primer, 8, middle, 1, lift)
	if long > patch.Width * 0.012 then
		skin(steel, 6, middle + along * (random:NextNumber(-0.14, 0.14) * long) + across * (random:NextNumber(-0.1, 0.1) * wide), 0.62, lift * 1.4)
	end
end

-- A scratch on a flat sheet: thin, a little bent, thickest before its middle. 4 tris.
function Forms.Scratch(batch: Batch, surface: string, patch: Patch, u: number, w: number, long: number, wide: number, turn: number, lift: number)
	Kit.Piece(batch)
	local bag = Mesh.Bag(batch, surface)
	local along, across = Vector2.new(math.cos(turn), math.sin(turn)), Vector2.new(-math.sin(turn), math.cos(turn))
	local bend = batch.Random:NextNumber(-0.05, 0.05) * long
	local function put(t: number, side: number): number
		local p = Vector2.new(u, w) + along * ((t - 0.5) * long) + across * (bend * 4 * t * (1 - t) + side * wide / 2)
		local place = batch.Frame * patch.At(math.clamp(p.X, 0, patch.Width), math.clamp(p.Y, 0, patch.Height), lift)
		return Mesh.Vertex(bag, place.Position, place.ZVector, p.X, p.Y, batch.Seed, 0, 0)
	end
	local start = put(0, 0)
	local lowA, highA = put(0.3, -1), put(0.3, 1)
	local lowB, highB = put(0.7, -0.7), put(0.7, 0.7)
	local stop = put(1, 0)
	Mesh.Triangle(bag, start, lowA, highA)
	Mesh.Quad(bag, lowA, lowB, highB, highA)
	Mesh.Triangle(bag, lowB, stop, highB)
end

-- `Rest` is where it lies on the ground they were made for.
export type Veil = { Part: MeshPart, Clear: number, Rest: CFrame }

-- The dark that a thing makes round itself where it touches a sheet, closer than any shadow map
-- draws it: veils of black ink over each other, each wider than the last. They lie on the ground of
-- `origin`, whose +Z looks away from the sheet.
--
-- @param outline Round the thing, turning left; its corners are cut round.
-- @param steps How far each veil goes beyond it, and how clear it is while the thing touches.
function Forms.Veils(parent: Instance, origin: CFrame, name: string, outline: { Vector2 }, steps: { { number } }): { Veil }
	local middle = Vector2.zero
	for _, corner in outline do
		middle += corner / #outline
	end
	local line = outline
	for _ = 1, 2 do
		local round = {}
		for index, corner in line do
			local after = line[index % #line + 1]
			table.insert(round, corner:Lerp(after, 0.25))
			table.insert(round, corner:Lerp(after, 0.75))
		end
		line = round
	end
	local veils: { Veil } = {}
	for index, step in steps do
		local batch = Kit.Batch(1, 62)
		local bag = Mesh.Bag(batch, "InkBlack")
		local function put(place: Vector2): number
			return Mesh.Vertex(bag, v(place.X, place.Y, 0.0009 * index), Vector3.zAxis, place.X, place.Y, 0.5, 0, 0)
		end
		local hub = put(middle)
		for _, corner in line do
			put(corner + (corner - middle).Unit * step[1])
		end
		for corner = 0, #line - 1 do
			Mesh.Triangle(bag, hub, hub + 1 + corner, hub + 1 + (corner + 1) % #line)
		end
		local part = Forms.Put(batch, parent, origin, { Shadow = false, Name = name }).InkBlack
		table.insert(veils, { Part = part, Clear = step[2], Rest = origin:ToObjectSpace(part.CFrame) })
	end
	return veils
end

-- Shows veils by how near the thing is, 0 to 1.
function Forms.Darken(veils: { Veil }, near: number)
	for _, veil in veils do
		veil.Part.Transparency = 1 - (1 - veil.Clear) * near
	end
end

-- The round head of a rivet, facing +Z of `at`. 6 tris.
function Forms.Rivet(batch: Batch, surface: string, at: CFrame, radius: number)
	local bag = Mesh.Bag(batch, surface)
	local frame = batch.Frame * at
	local top = Mesh.Vertex(bag, frame:PointToWorldSpace(v(0, 0, radius * 0.5)), frame.ZVector, 0, 0, batch.Seed, 0.5, 0)
	for step = 0, 5 do
		local angle = step / 6 * math.pi * 2
		local out = v(math.cos(angle), math.sin(angle), 0)
		Mesh.Vertex(bag, frame:PointToWorldSpace(out * radius), frame:VectorToWorldSpace((out + v(0, 0, 0.6)).Unit), out.X * radius, out.Y * radius, batch.Seed, 0, 0.7)
	end
	for step = 0, 5 do
		Mesh.Triangle(bag, top, top + 1 + step, top + 1 + (step + 1) % 6)
	end
end

-- A flake of paint gone from a pipe: a ragged patch a hair over it. `way` runs along the
-- pipe, `out` is the side it is on. 60 tris.
function Forms.Chip(batch: Batch, surface: string, middle: Vector3, way: Vector3, out: Vector3, radius: number, long: number, share: number)
	local random = batch.Random
	Kit.Piece(batch)
	local side = way:Cross(out).Unit
	local bag = Mesh.Bag(batch, surface)
	local first = bag.VertexCount
	local r = radius * 1.03
	for column = 0, 5 do
		local ends = if column == 0 or column == 5 then 0.35 else 1
		local low, high = -share * ends * random:NextNumber(0.4, 1), share * ends * random:NextNumber(0.4, 1)
		for row = 0, 3 do
			local angle = low + (high - low) * row / 3
			local normal = out * math.cos(angle) + side * math.sin(angle)
			local along = (column / 5 - 0.5) * long + random:NextNumber(-0.06, 0.06) * long
			Mesh.Vertex(bag, batch.Frame:PointToWorldSpace(middle + way * along + normal * r), batch.Frame:VectorToWorldSpace(normal), along, angle * r, batch.Seed, 0.4, 0)
		end
	end
	for column = 0, 4 do
		for row = 0, 2 do
			local at = first + column * 4 + row
			Mesh.Quad(bag, at, at + 4, at + 5, at + 1)
		end
	end
end

-- Where a point of a bent strip is: `u` along, `w` across, `h` off its face.
export type Bent = (u: number, w: number, h: number) -> Vector3

-- A strip of sheet with a row of oval holes, seen from both sides: the web of a frame or a
-- beam. `share` is how much of a cell the hole takes. 200 tris a cell with a hole, 30 without.
--
-- @param how Whether a cell, from 0, has a hole, and its surface if that is not `surface`. All
--   have one unless said.
function Forms.Web(batch: Batch, surface: string, place: Bent, long: number, wide: number, thick: number, cells: number, share: Vector2, how: ((cell: number) -> (boolean, string?))?)
	local bag = Mesh.Bag(batch, surface)
	local around = if batch.Detail >= 1 then 20 elseif batch.Detail > 0.5 then 16 elseif batch.Detail >= 0.5 then 12 else 8
	local cell = long / cells
	local seed = batch.Seed
	local function put(u: number, w: number, side: number, edge: number): number
		local at = place(u, w, side * thick / 2)
		local normal = (place(u, w, side) - place(u, w, 0)).Unit
		return Mesh.Vertex(bag, batch.Frame:PointToWorldSpace(at), batch.Frame:VectorToWorldSpace(normal), u, w, seed, edge, 0)
	end
	-- The spokes next to the corners of a cell end in them, or the plates would not meet there.
	local corners: { [number]: Vector2 } = {}
	for x = -1, 1, 2 do
		for y = -1, 1, 2 do
			local angle = math.atan2(y * wide, x * cell) % (math.pi * 2)
			corners[math.round(angle / (math.pi * 2) * around - 0.5) % around] = Vector2.new(x * cell / 2, y * wide / 2)
		end
	end
	local function edges(index: number)
		for _, w in { 0, wide } do
			local last: { number }? = nil
			for step = 0, 3 do
				local u = (index + step / 3) * cell
				local out = (place(u, w, 0) - place(u, wide / 2, 0)).Unit
				local pair = {}
				for side = 1, -1, -2 do
					table.insert(pair, Mesh.Vertex(bag, batch.Frame:PointToWorldSpace(place(u, w, side * thick / 2)), batch.Frame:VectorToWorldSpace(out), u, side * thick, seed, 1, 0))
				end
				if last ~= nil then
					if w > 0 then
						Mesh.Quad(bag, last[1], last[2], pair[2], pair[1])
					else
						Mesh.Quad(bag, last[1], pair[1], pair[2], last[2])
					end
				end
				last = pair
			end
		end
	end
	for index = 0, cells - 1 do
		local open, own = true, nil :: string?
		if how ~= nil then
			open, own = how(index)
		end
		bag = Mesh.Bag(batch, own or surface)
		edges(index)
		if not open then
			for side = 1, -1, -2 do
				local low, high = 0, 0
				for step = 0, 3 do
					local u = (index + step / 3) * cell
					local a, b = put(u, 0, side, 0.15), put(u, wide, side, 0.15)
					if step > 0 then
						if side > 0 then
							Mesh.Quad(bag, low, a, b, high)
						else
							Mesh.Quad(bag, low, high, b, a)
						end
					end
					low, high = a, b
				end
			end
			continue
		end
		local middle = (index + 0.5) * cell
		local a, b = cell * share.X / 2, wide * share.Y / 2
		local radius = math.min(a, b)
		local rows: { { number } } = {}
		for side = 1, -1, -2 do
			local outer, rim, wall = {}, {}, {}
			for step = 0, around do
				local angle = (step + 0.5) / around * math.pi * 2
				local c, s = math.cos(angle), math.sin(angle)
				-- A slot with round ends inside, a rectangle outside.
				local x = math.sign(c) * (a - radius) + c * radius
				local y = math.sign(s) * (b - radius) + s * radius
				local reach = math.min(cell / 2 / math.max(math.abs(c), 1e-6), wide / 2 / math.max(math.abs(s), 1e-6))
				local out = corners[step % around] or Vector2.new(c * reach, s * reach)
				-- The paint has gone in a narrow band round the hole and nowhere else.
				table.insert(outer, put(middle + out.X, wide / 2 + out.Y, side, 0))
				table.insert(rim, put(middle + x, wide / 2 + y, side, 0.74))
				local at = place(middle + x, wide / 2 + y, side * thick / 2)
				local inwards = (place(middle, wide / 2, 0) - place(middle + x, wide / 2 + y, 0)).Unit
				table.insert(wall, Mesh.Vertex(bag, batch.Frame:PointToWorldSpace(at), batch.Frame:VectorToWorldSpace(inwards), middle + x, y, seed, 1, 0.3))
			end
			table.insert(rows, wall)
			for step = 1, around do
				if side > 0 then
					Mesh.Quad(bag, outer[step], outer[step + 1], rim[step + 1], rim[step])
				else
					Mesh.Quad(bag, outer[step], rim[step], rim[step + 1], outer[step + 1])
				end
			end
		end
		for step = 1, around do
			Mesh.Quad(bag, rows[1][step], rows[1][step + 1], rows[2][step + 1], rows[2][step])
		end
	end
end

-- A bent sheet from a grid of places, both sides, `front` on the side its rows and columns
-- turn left about. `keep` leaves cells out; what is left has no edge of its own.
--
-- @param rim A sheet torn off along x = 0, x = 1 and y = 1: the surface of its last row and of
--   the broken edge, which is as thick as the sheet. Dirt gathers towards y = 1.
local function Sheet(batch: Batch, front: string, back: string, columns: number, rows: number, place: (x: number, y: number) -> Vector3, thick: number, keep: ((x: number, y: number) -> boolean)?, wear: number?, rim: string?)
	local seed = batch.Seed
	-- The two sides of the plate at each place, for the broken edge between them.
	local faces: { [number]: { [number]: Vector3 } } = { [1] = {}, [-1] = {} }
	local places: { { Vector3 } } = {}
	for x = 0, columns do
		places[x] = {}
		for y = 0, rows do
			places[x][y] = place(x / columns, y / rows)
		end
	end
	for side = 1, -1, -2 do
		local bag = Mesh.Bag(batch, if side > 0 then front else back)
		local first = bag.VertexCount
		local burnt = if rim ~= nil then Mesh.Bag(batch, rim) else bag
		-- Where the burnt row begins: two vertices for each column.
		local row = 0
		local tips: { { At: Vector3, Out: Vector3, U: number, W: number, Worn: number } } = {}
		local u = 0
		for x = 0, columns do
			if x > 0 then
				u += (places[x][0] - places[x - 1][0]).Magnitude
			end
			local w = 0
			for y = 0, rows do
				if y > 0 then
					w += (places[x][y] - places[x][y - 1]).Magnitude
				end
				local across = places[math.min(x + 1, columns)][y] - places[math.max(x - 1, 0)][y]
				local on = places[x][math.min(y + 1, rows)] - places[x][math.max(y - 1, 0)]
				local normal = across:Cross(on)
				normal = if normal.Magnitude > 1e-12 then normal.Unit else Vector3.zAxis
				local worn = if x == 0 or y == 0 or x == columns or y == rows then 1 else 0
				local at = batch.Frame:PointToWorldSpace(places[x][y] + normal * (side * thick / 2))
				local out = batch.Frame:VectorToWorldSpace(normal * side)
				local dirt = if rim ~= nil then 0.2 + 0.8 * (y / rows) ^ 1.5 elseif side > 0 then 0 else 0.35
				faces[side][x * (rows + 1) + y] = at
				Mesh.Vertex(bag, at, out, u, w, seed, math.max(worn, wear or 0), dirt)
				if rim ~= nil and y >= rows - 1 then
					table.insert(tips, { At = at, Out = out, U = u, W = w, Worn = if y == rows then 1 else 0.3 })
				end
			end
		end
		if rim ~= nil then
			row = burnt.VertexCount
			for _, one in tips do
				Mesh.Vertex(burnt, one.At, one.Out, one.U, one.W, seed, one.Worn, 0.4)
			end
		end
		for x = 0, columns - 1 do
			for y = 0, rows - 1 do
				if keep ~= nil and not keep(x, y) then
					continue
				end
				local a = first + x * (rows + 1) + y
				local b = a + rows + 1
				local bag = bag
				if rim ~= nil and y == rows - 1 then
					bag, a = burnt, row + x * 2
					b = a + 2
				end
				if side > 0 then
					Mesh.Quad(bag, a, b, b + 1, a + 1)
				else
					Mesh.Quad(bag, a, a + 1, b + 1, b)
				end
			end
		end
	end
	if rim == nil then
		return
	end
	-- The broken edge: a strip between the two sides along x = 0, y = 1 and x = 1.
	local bag = Mesh.Bag(batch, rim)
	local way: { Vector2 } = {}
	for y = 0, rows do
		table.insert(way, Vector2.new(0, y))
	end
	for x = 1, columns do
		table.insert(way, Vector2.new(x, rows))
	end
	for y = rows - 1, 0, -1 do
		table.insert(way, Vector2.new(columns, y))
	end
	local first = bag.VertexCount
	for index, here in way do
		local before, after = way[math.max(index - 1, 1)], way[math.min(index + 1, #way)]
		local a, b = here.X * (rows + 1) + here.Y, before.X * (rows + 1) + before.Y
		local c = after.X * (rows + 1) + after.Y
		local up = faces[1][a] - faces[-1][a]
		local out = up:Cross(faces[1][c] - faces[1][b])
		out = if out.Magnitude > 1e-12 then out.Unit else Vector3.yAxis
		Mesh.Vertex(bag, faces[1][a], out, index * 0.05, 0, seed, 0.8, 0.1)
		Mesh.Vertex(bag, faces[-1][a], out, index * 0.05, thick, seed, 0.8, 0.1)
		if index > 1 then
			local at = first + (index - 2) * 2
			Mesh.Quad(bag, at, at + 2, at + 3, at + 1)
		end
	end
end
Forms.Sheet = Sheet

-- A length of plate torn off and bent: crushed by what struck it, dirty towards its loose end
-- at y = 1, which is ragged, burnt and as thick as the plate.
--
-- @param place The plate before it was torn, as for `Sheet`.
-- @param bite How much of its length the deepest notch takes, 0 to 1.
-- @param crush How far its dents go in and out, in metres.
function Forms.Rag(batch: Batch, front: string, back: string, columns: number, rows: number, place: (x: number, y: number) -> Vector3, thick: number, bite: number, crush: number)
	local random = batch.Random
	Kit.Piece(batch)
	local offset = random:NextNumber(0, 90)
	local reach: { number } = {}
	for column = 0, columns do
		-- One broad bite, and small teeth all along it.
		local broad = math.clamp(math.noise(column / columns * 2.3 + offset, 0.5, 2) + 0.5, 0, 1)
		reach[column] = 1 - bite * (0.75 * broad + random:NextNumber(0, 0.25))
	end
	Sheet(batch, front, back, columns, rows, function(x: number, y: number): Vector3
		local on = y * reach[math.floor(x * columns + 0.5)]
		-- The sides wander, so that no strip has two straight ones.
		local across = 0.5 + (x - 0.5) * (1 + 0.45 * math.noise(on * 2.7 + offset, if x < 0.5 then 3 else 8, 5))
		local at = place(across, on)
		local normal = (place(across + 0.02, on) - place(across - 0.02, on)):Cross(place(across, on + 0.02) - place(across, on - 0.02))
		if normal.Magnitude < 1e-12 then
			return at
		end
		-- Ridged noise folds the plate along lines, where smooth noise would make it cloth.
		local fold = 1 - math.abs(math.noise(x * 1.9 + offset, on * 2.2, 11)) * 4
		local fine = math.noise(x * 6 + offset, on * 6, 17)
		return at + normal.Unit * ((fold * 0.8 + fine * 0.7) * crush * math.min(1, on * 2.5))
	end, thick, nil, 0.12, "Burnt")
end

-- A piece torn off a plate: bent once or twice, with a ragged outline. 2 to 4 sides long.
function Forms.Shard(batch: Batch, front: string, back: string, at: CFrame, long: number, wide: number, thick: number)
	local random = batch.Random
	Kit.Piece(batch)
	local sides = math.max(8, math.ceil(16 * batch.Detail))
	local reach: { number } = {}
	local turn = random:NextNumber() * 6
	for step = 0, sides - 1 do
		-- Straight cuts with teeth: the outline of a polygon of few sides, shaken.
		local angle = step / sides * math.pi * 2
		local sector = (angle + turn) % 1.7 - 0.85
		reach[step] = math.min(1 / math.max(math.cos(sector), 0.3), 1.5) * 0.62 * random:NextNumber(0.7, 1.05)
	end
	local fold, twist = random:NextNumber(-0.7, 0.7), random:NextNumber(-0.5, 0.5)
	local function place(angleAt: number, out: number): Vector3
		local step = math.floor(angleAt * sides + 0.5) % sides
		local angle = step / sides * math.pi * 2
		local x, y = math.cos(angle) * reach[step] * out, math.sin(angle) * reach[step] * out
		local z = fold * x * x + twist * x * y + 0.06 * math.sin(x * 9 + turn) * out
		return at:PointToWorldSpace(v(x * long, y * wide, z * math.min(long, wide)))
	end
	-- Rings from the middle out; columns run round, so the inside is the side they turn about.
	Sheet(batch, back, front, sides, 3, place, thick, nil, 0.35)
end

-- A crumpled sheet, for foil: pinned along v = 0 and loose at the other end.
function Forms.Crumple(batch: Batch, surface: string, at: CFrame, wide: number, tall: number, deep: number)
	local random = batch.Random
	Kit.Piece(batch)
	local offset = random:NextNumber() * 90
	local curl = random:NextNumber(-0.8, 0.8)
	local cells = math.max(6, math.ceil(16 * batch.Detail))
	local ragged: { number } = {}
	for index = 0, cells do
		ragged[index] = random:NextNumber(0.72, 1.05)
	end
	Sheet(batch, surface, surface, cells, cells, function(x: number, y: number): Vector3
		local column = math.floor(x * cells + 0.5)
		-- Ridged noise has the sharp folds of foil.
		local ridge = 1 - math.abs(math.noise(x * 4.3 + offset, y * 4.3, 1)) * 3
		local fine = 1 - math.abs(math.noise(x * 11 + offset, y * 11, 7)) * 3
		local h = (ridge + fine * 0.4) * deep * (0.3 + y)
		return at:PointToWorldSpace(v((x - 0.5) * wide * (1 - 0.3 * y) + fine * deep * 0.3, y * tall * ragged[column], h + curl * y * y * tall * 0.6))
	end, 0.002, nil)
end

-- A torn sheet of the hull's insulation that hangs from the top edge of `at`: gold foil on one
-- side, which looks along +Z, grey felt on the other, in deep folds that open towards its loose
-- end.
--
-- @param crush How deep its creases are for its width, 0.075 unless said.
function Forms.Blanket(batch: Batch, at: CFrame, wide: number, tall: number, crush: number?)
	local random = batch.Random
	local offset, curl = random:NextNumber(0, 40), random:NextNumber(0.25, 0.6) * (if random:NextNumber() < 0.5 then -1 else 1)
	Forms.Rag(batch, "Cloth", "Foil", 15, 9, function(x: number, y: number): Vector3
		-- Folds gather the sheet as they deepen, so its outline is never the plate it was cut from.
		local deep = 0.3 + 0.7 * y
		local turn = x * 13 + offset + math.sin(y * 3 + offset) * 0.9
		local gather = (x - 0.5) * (1 - 0.35 * y) + math.cos(turn) * 0.035 * deep
		return at:PointToWorldSpace(v((gather + 0.16 * y * y * curl) * wide, -y * tall * (1 - 0.12 * y), (math.sin(turn) * 0.14 * deep + curl * y * y * 0.7) * wide))
	end, 0.008, 0.8, (crush or 0.075) * wide)
end

-- A frame at `place` whose +Z looks towards `eye`, turned `aside` radians past it.
function Forms.Facing(place: Vector3, eye: Vector3, aside: number, roll: number): CFrame
	return CFrame.lookAt(place, eye) * CFrame.Angles(0, math.pi + aside, 0) * CFrame.Angles(0, 0, roll)
end

-- Glass that is all but clean: the kit's own carries dust, which a lamp beside it turns into a
-- brown veil over whatever is dark behind.
function Forms.Clean(pane: MeshPart)
	pane.Color = Color3.new(0.004, 0.005, 0.006)
	pane:SetMaterialParameter("dirt", 0.012)
	pane:SetMaterialParameter("body", 0.015)
end

-- What the sun makes of a batch far off in space: every face is lit, half lit or in the planet's
-- faint light by where it looks: LampWhite, LampCold and LampGreen, for the caller to tint. For things seen from a room, whose own weak sun and ambient light would paint them grey.
--
-- @param sun Towards the sun, in the batch's own frame.
function Forms.Sunlit(batch: Batch, sun: Vector3): Batch
	local lit = Kit.Batch(1, 1)
	for name, bag in batch.Bags do
		-- Dark metal and cells of the sun's wing stay a step darker than paint.
		local dull = name == "Metal" or name == "Solar"
		for corner = 0, bag.IndexCount - 3, 3 do
			local places: { Vector3 } = {}
			local normal = Vector3.zero
			for step = 0, 2 do
				local from = buffer.readu32(bag.Indices, (corner + step) * 4) * 48
				table.insert(places, v(buffer.readf32(bag.Vertices, from), buffer.readf32(bag.Vertices, from + 4), buffer.readf32(bag.Vertices, from + 8)))
				normal += v(buffer.readf32(bag.Vertices, from + 12), buffer.readf32(bag.Vertices, from + 16), buffer.readf32(bag.Vertices, from + 20))
			end
			normal = if normal.Magnitude > 1e-9 then normal.Unit else Vector3.yAxis
			local share = normal:Dot(sun)
			local bright = share > 0.5 and not dull
			local into = Mesh.Bag(lit, if bright then "LampWhite" elseif share > 0.12 then "LampCold" else "LampGreen")
			local first = into.VertexCount
			for _, place in places do
				Mesh.Vertex(into, place, normal, place.X, place.Y, 0, 0, 0)
			end
			Mesh.Triangle(into, first, first + 1, first + 2)
		end
	end
	return lit
end

-- Takes the faces of one surface that a light would reach out of a batch, into a batch of their own,
-- so that they can glow a little as a part apart. `gets` says how much light a face has from its
-- normal and its middle; those from `least` up to `most` are taken.
function Forms.Lit(batch: Batch, surface: string, gets: (normal: Vector3, place: Vector3) -> number, least: number, most: number): Batch
	local taken = Kit.Batch(1, 1)
	local bag, into = Mesh.Bag(batch, surface), Mesh.Bag(taken, surface)
	local kept = 0
	for corner = 0, bag.IndexCount - 3, 3 do
		local normal, place = Vector3.zero, Vector3.zero
		local from = { 0, 0, 0 }
		for step = 1, 3 do
			from[step] = buffer.readu32(bag.Indices, (corner + step - 1) * 4)
			local offset = from[step] * 48
			place += v(buffer.readf32(bag.Vertices, offset), buffer.readf32(bag.Vertices, offset + 4), buffer.readf32(bag.Vertices, offset + 8)) / 3
			normal += v(buffer.readf32(bag.Vertices, offset + 12), buffer.readf32(bag.Vertices, offset + 16), buffer.readf32(bag.Vertices, offset + 20))
		end
		local share = if normal.Magnitude > 1e-9 then gets(normal.Unit, place) else 0
		if share < least or share >= most then
			for step = 1, 3 do
				buffer.writeu32(bag.Indices, (kept + step - 1) * 4, from[step])
			end
			kept += 3
			continue
		end
		local first = into.VertexCount
		for step = 1, 3 do
			local row = from[step] * 48
			local function read(at: number): number
				return buffer.readf32(bag.Vertices, row + at)
			end
			Mesh.Vertex(into, v(read(0), read(4), read(8)), v(read(12), read(16), read(20)), read(24), read(28), read(32), read(36), read(40))
		end
		Mesh.Triangle(into, first, first + 1, first + 2)
	end
	bag.IndexCount = kept
	return taken
end

-- Loose wires that leave `from` about `way` and curl. About 120 tris each.
function Forms.Wires(batch: Batch, surface: string, from: Vector3, way: Vector3, long: number, spread: number, count: number, radius: number, tip: string?)
	local random = batch.Random
	for _ = 1, count do
		local heading = (way.Unit + Forms.Anywhere(random) * spread).Unit
		local bend = Forms.Anywhere(random)
		local reach = long * random:NextNumber(0.35, 1)
		local at = from + Forms.Anywhere(random) * radius * 4
		local line = { at }
		for _ = 1, 4 do
			at += heading * reach / 4
			heading = (heading + bend * 0.45 + Forms.Anywhere(random) * 0.3).Unit
			table.insert(line, at)
		end
		Kit.Piece(batch)
		Kit.Shape.Cable(batch, surface, line, radius)
		if tip ~= nil then
			Kit.Shape.Pipe(batch, tip, { at, at + heading * radius * 7 }, radius * 0.55)
		end
	end
end

-- A lathe outline from pairs of radius and height, each corner cut by `bevel`.
function Forms.Turned(batch: Batch, surface: string, at: CFrame, profile: { number }, bevel: number, sides: number?)
	local points: { Vector2 } = {}
	for index = 1, #profile, 2 do
		table.insert(points, Vector2.new(profile[index], profile[index + 1]))
	end
	Kit.Shape.Lathe(batch, surface, at, Kit.Shape.BevelledOutline(points, bevel, false), sides)
end

return Forms
