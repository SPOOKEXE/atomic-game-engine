--!native
--!strict
--!optimize 2
-- Builds the body of an animal from its outlines, and tells the shader in `Rig` how each point of it moves.
--
-- Metres, on an animal of size 1 that stands: it looks along -Z, its right is +X, up is +Y, its feet are at Y 0 and
-- the middle between them at 0. All rows are smoothed, so few of them make a round shape: put them where it changes.
-- Triangles come from the level: the same rows make 3,000 near by and 300 far off.
--
-- What a point tells the shader, in the four free rows of its mesh:
--
-- | Row | x, y, z, w |
-- |---|---|
-- | 0 | colour, and how much of the coat's pattern lies there |
-- | 1 | part, a number of the part, another one, and how far the point is from the mesh's zero |
-- | 2, 3 | pivots, as `PART` below has them |
--
-- The first coordinate is the kind of skin: 0 coat, 1 horn, 2 eye, 3 bare skin. The second is the height of the hips.

local Kinds = require(script.Parent.Kinds)

local Body = {}

Body.Skin = { Coat = 0, Horn = 1, Eye = 2, Bare = 3 }

-- Part: its two numbers; row 2; row 3.
-- Flesh 0: share of the neck's turn, share of the head's; neck y z, head y z; an ear's own pivot and how far it flicks, or
-- below 0 how far a large one fans.
-- Leg 1: place along it (1 knee, 2 ankle, 3 toe), which leg; hip y z, knee y z; ankle y z, toe z, how far it sprawls.
-- Tail 2: place along it, how far it is lifted; root y z, metres to the tip, how far it sways; how far round it goes to
-- lie on the ground, 0.
-- Wing 3: place along it (1 elbow, 2 wrist, 3 tip), folded y; shoulder x y z, folded x; elbow x, wrist x, folded z, and how
-- far the folded skin there looks up, as an angle.
-- Mote 4: its own number, another; home x y z, how far it flies; 0.
local PART = { Flesh = 0, Leg = 1, Tail = 2, Wing = 3, Mote = 4 }

local STRIDE = 96

type Row = { number }

export type Built = {
	Points: buffer,
	Order: buffer,
	Count: number,
	Corners: number,
	Low: Vector3,
	High: Vector3,
	-- The place of each toe, from which the check knows where the feet are.
	Toes: { Vector3 },
	Legs: number,
	Hip: number,
}

-- Rings between two rows, points round a body and round a leg, for each level.
local RINGS = { 2.4, 1.15, 0.55 }
local ROUND = { 14, 8, 5 }
local LIMB = { 9, 6, 3 }

-- A smooth line through rows at place `t`, counted in rows from 1, for one column. It never swings past two neighbours.
local function read(rows: { Row }, t: number, column: number): number
	local count = #rows
	local index = math.clamp(math.floor(t), 1, count - 1)
	local x = math.clamp(t - index, 0, 1)
	local a, b = rows[index][column] or 0, rows[index + 1][column] or 0
	local rise = b - a
	local function slope(before: number, after: number): number
		return if before * after <= 0 then 0 else math.sign(before) * math.min(math.abs(before + after) / 2, 3 * math.min(math.abs(before), math.abs(after)))
	end
	local s0 = if index > 1 then slope(a - (rows[index - 1][column] or 0), rise) else rise
	local s1 = if index + 1 < count then slope(rise, (rows[index + 2][column] or 0) - b) else rise
	local x2, x3 = x * x, x * x * x
	return a * (2 * x3 - 3 * x2 + 1) + s0 * (x3 - 2 * x2 + x) + b * (3 * x2 - 2 * x3) + s1 * (x3 - x2)
end

local function ramp(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- `level` is 1 near by to 3 far off. `rest` is called every few points and may yield.
function Body.New(species: Kinds.Species, level: number, variant: number, rest: (() -> ())?)
	local points, order = buffer.create(2048 * STRIDE), buffer.create(12288 * 4)
	local count, corners = 0, 0
	local low, high = Vector3.one * math.huge, Vector3.one * -math.huge
	local toes: { Vector3 } = {}
	local legs, hips = 0, 0
	local paint, marks = species.Coat.Paint, species.Coat.Marks
	-- The line from muzzle to rump, for what is fixed to it: place, share of the neck's turn and of the head's.
	local spine: { { Place: Vector3, Neck: number, Head: number } } = {}
	local neckPivot, headPivot = Vector3.zero, Vector3.zero
	-- The rows of the back, from the withers on, on which a wing lies when it is folded.
	local back: { Row } = {}
	-- All rows of the spine, in which the tops of legs end.
	local trunk: { Row } = {}
	-- Places on what moves by itself, each with the free numbers of the skin there, for what grows on it.
	local holds: { [string]: { { Place: Vector3, Own: { number } } } } = { Leg = {}, Tail = {}, Ear = {} }

	local self = {}
	self.Level = level
	self.Variant = variant

	-- The shares of the nearest place on the spine.
	local function shares(place: Vector3): (number, number)
		local best, neck, head = math.huge, 0, 0
		for _, one in spine do
			local far = (one.Place - place).Magnitude
			if far < best then
				best, neck, head = far, one.Neck, one.Head
			end
		end
		return neck, head
	end

	local function point(at: Vector3, normal: Vector3, skin: number, part: string, a: { number }): number
		if rest ~= nil and count % 16 == 0 then
			rest()
		end
		if (count + 1) * STRIDE > buffer.len(points) then
			local larger = buffer.create(buffer.len(points) * 2)
			buffer.copy(larger, 0, points)
			points = larger
		end
		local colour = paint(at, normal, part, variant)
		local offset = count * STRIDE
		local bytes = points
		buffer.writef32(bytes, offset, at.X)
		buffer.writef32(bytes, offset + 4, at.Y)
		buffer.writef32(bytes, offset + 8, at.Z)
		buffer.writef32(bytes, offset + 12, normal.X)
		buffer.writef32(bytes, offset + 16, normal.Y)
		buffer.writef32(bytes, offset + 20, normal.Z)
		buffer.writef32(bytes, offset + 24, skin)
		buffer.writef32(bytes, offset + 32, colour.R)
		buffer.writef32(bytes, offset + 36, colour.G)
		buffer.writef32(bytes, offset + 40, colour.B)
		buffer.writef32(bytes, offset + 44, if marks ~= nil then marks(at, normal, part, variant) else 1)
		buffer.writef32(bytes, offset + 48, a[1])
		buffer.writef32(bytes, offset + 52, a[2])
		buffer.writef32(bytes, offset + 56, a[3])
		buffer.writef32(bytes, offset + 60, at.Magnitude)
		for index = 4, 11 do
			buffer.writef32(bytes, offset + 48 + index * 4, a[index] or 0)
		end
		low, high = low:Min(at), high:Max(at)
		count += 1
		return count - 1
	end

	local function triangle(a: number, b: number, c: number)
		if (corners + 3) * 4 > buffer.len(order) then
			local larger = buffer.create(buffer.len(order) * 2)
			buffer.copy(larger, 0, order)
			order = larger
		end
		buffer.writeu32(order, corners * 4, a)
		buffer.writeu32(order, corners * 4 + 4, b)
		buffer.writeu32(order, corners * 4 + 8, c)
		corners += 3
	end

	-- A skin over sections. `place(ring, side)` counts both from 0; a round one has its first point twice. `rows` are
	-- the free numbers of a ring's points.
	local function lay(
		rings: number,
		sides: number,
		round: boolean,
		skin: number,
		part: string,
		place: (ring: number, side: number) -> Vector3,
		rows: (ring: number, at: Vector3) -> { number }
	)
		local wide = sides + 1
		local all: { Vector3 } = table.create(rings * wide, Vector3.zero)
		for ring = 0, rings - 1 do
			for side = 0, sides do
				all[ring * wide + side + 1] = place(ring, if round then side % sides else side)
			end
		end
		-- Which way the outside is: away from the middle of the section, asked where the skin is widest.
		local flip, most = false, 0
		for ring = 1, rings - 2 do
			local middle = Vector3.zero
			for side = 1, sides do
				middle += all[ring * wide + side] / sides
			end
			local here = all[ring * wide + 1]
			local along = all[(ring + 1) * wide + 1] - all[(ring - 1) * wide + 1]
			local turn = all[ring * wide + 2] - (if round then all[ring * wide + sides] else here)
			local size = turn:Cross(along):Dot(here - middle)
			if math.abs(size) > most then
				most, flip = math.abs(size), size < 0
			end
		end
		local first = count
		for ring = 0, rings - 1 do
			local above, below = math.max(ring - 1, 0) * wide, math.min(ring + 1, rings - 1) * wide
			for side = 0, sides do
				local left = if side > 0 then side - 1 elseif round then sides - 1 else 0
				local right = if side < sides then side + 1 elseif round then 1 else sides
				local here = all[ring * wide + side + 1]
				local turn = all[ring * wide + right + 1] - all[ring * wide + left + 1]
				local along = all[below + side + 1] - all[above + side + 1]
				local normal = turn:Cross(along) * (if flip then -1 else 1)
				if turn.Magnitude < 1e-6 or normal.Magnitude < 1e-14 then
					-- A section drawn together to a point looks away from its neighbour.
					local other = if ring == 0 then below else above
					local middle = Vector3.zero
					for s = 1, sides do
						middle += all[other + s] / sides
					end
					normal = here - middle
				end
				normal = if normal.Magnitude > 1e-12 then normal.Unit else Vector3.yAxis
				point(here, normal, skin, part, rows(ring, here))
			end
		end
		for ring = 0, rings - 2 do
			for side = 0, sides - 1 do
				local a = first + ring * wide + side
				local b, c, d = a + 1, a + wide, a + wide + 1
				local shutAbove = (all[a - first + 1] - all[b - first + 1]).Magnitude < 1e-6
				local shutBelow = (all[c - first + 1] - all[d - first + 1]).Magnitude < 1e-6
				if flip then
					if not shutAbove then
						triangle(a, c, b)
					end
					if not shutBelow then
						triangle(b, c, d)
					end
				else
					if not shutAbove then
						triangle(a, b, c)
					end
					if not shutBelow then
						triangle(b, d, c)
					end
				end
			end
		end
	end

	-- A round skin along a line of sections: {x, y, z, half the width, up, down}. "Up" is away from the ground
	-- for what lies, and backwards for what stands. It is shut at both ends.
	local function tube(rows: { Row }, sides: number, skin: number, part: string, density: number, free: (t: number, at: Vector3) -> { number })
		local steps = math.max(math.floor((#rows - 1) * density + 0.5), if #rows > 2 then 3 else 2)
		local function middle(t: number): Vector3
			return Vector3.new(read(rows, t, 1), read(rows, t, 2), read(rows, t, 3))
		end
		-- Which way "up" is, for the whole line.
		local lean = 0
		for index = 1, #rows - 1 do
			local way = middle(index + 1) - middle(index)
			local up = way:Cross(Vector3.xAxis)
			lean += up.Y + up.Z * 0.5
		end
		local sign = if lean < 0 then -1 else 1
		lay(steps + 3, sides, true, skin, part, function(ring: number, side: number): Vector3
			local shut = ring == 0 or ring == steps + 2
			local t = 1 + (#rows - 1) * math.clamp(ring - 1, 0, steps) / steps
			local at = middle(t)
			if shut then
				return at
			end
			local way = middle(math.min(t + 0.15, #rows)) - middle(math.max(t - 0.15, 1))
			way = if way.Magnitude > 1e-6 then way.Unit else Vector3.zAxis
			local across = Vector3.xAxis - way * way.X
			across = if across.Magnitude > 1e-3 then across.Unit else Vector3.zAxis
			local up = way:Cross(across) * sign
			local angle = side / sides * 2 * math.pi
			local x, y = math.cos(angle), math.sin(angle)
			return at + across * (x * read(rows, t, 4)) + up * (y * read(rows, t, if y > 0 then 5 else 6))
		end, function(ring: number, at: Vector3): { number }
			return free(1 + (#rows - 1) * math.clamp(ring - 1, 0, steps) / steps, at)
		end)
	end

	local function flesh(at: Vector3): { number }
		local neck, head = shares(at)
		return { PART.Flesh, neck, head, neckPivot.Y, neckPivot.Z, headPivot.Y, headPivot.Z, 0, 0, 0, 0 }
	end

	-- Remembers places along the line of a limb. `free` is what `tube` gets.
	local function hold(name: string, rows: { Row }, free: (t: number) -> { number })
		for step = 0, 24 do
			local t = 1 + (#rows - 1) * step / 24
			table.insert(holds[name], { Place = Vector3.new(read(rows, t, 1), read(rows, t, 2), read(rows, t, 3)), Own = free(t) })
		end
	end

	-- The free numbers of a point that grows on a part: "Trunk", which no turn of the neck takes along, "Leg", "Tail" or
	-- "Ear", built before it. With none it goes with the nearest place of the spine.
	local function held(at: Vector3, on: string?): { number }
		if on == nil then
			return flesh(at)
		elseif on == "Trunk" then
			return { PART.Flesh, 0, 0, neckPivot.Y, neckPivot.Z, headPivot.Y, headPivot.Z, 0, 0, 0, 0 }
		end
		local best, own = math.huge, nil :: { number }?
		for _, one in holds[on] or {} do
			local far = (one.Place - at).Magnitude
			if far < best then
				best, own = far, one.Own
			end
		end
		return assert(own, `nothing to grow on: {on}`)
	end

	-- The skin from the muzzle over head, neck and back to the rump, in one piece. Each row is
	-- {z, y, half the width, up, down}, from the muzzle on. `Head` is the number of the row at the back of the head, where
	-- it turns on the neck, and `Neck` that of the row at the withers. The neck turns about that row, or about `Pivot`, {y, z}:
	-- for hoofed animals that is deep in the chest. Build this first: all else is fixed to it.
	function self.Spine(of: { Rows: { Row }, Head: number, Neck: number, Pivot: Row?, Sides: number? })
		local rows: { Row } = {}
		for index, row in of.Rows do
			rows[index] = { 0, row[2], row[1], row[3], row[4], row[5] }
		end
		trunk = of.Rows
		back = table.move(of.Rows, of.Neck, #of.Rows, 1, {} :: { Row })
		headPivot = Vector3.new(0, of.Rows[of.Head][2], of.Rows[of.Head][1])
		neckPivot = if of.Pivot ~= nil then Vector3.new(0, of.Pivot[1], of.Pivot[2]) else Vector3.new(0, of.Rows[of.Neck][2], of.Rows[of.Neck][1])
		local function share(t: number): (number, number)
			local neck = 1 - ramp(of.Head, of.Neck + 0.35, t)
			local head = 1 - ramp(of.Head - 0.3, of.Head + math.min(0.9, of.Neck - of.Head), t)
			return neck, head
		end
		for step = 0, 60 do
			local t = 1 + (#rows - 1) * step / 60
			local neck, head = share(t)
			table.insert(spine, { Place = Vector3.new(0, read(rows, t, 2), read(rows, t, 3)), Neck = neck, Head = head })
		end
		local density = RINGS[level]
		if species.Rig == "Snake" then
			-- Enough rings for each of its bends to be round.
			local bends = (of.Rows[#of.Rows][1] - of.Rows[1][1]) / species.Stride[1]
			density = math.max(density, bends * ({ 14, 9, 5 })[level] / (#rows - 1))
		end
		tube(rows, of.Sides or (if species.Rig == "Snake" then ({ 10, 7, 4 })[level] else ROUND[level]), Body.Skin.Coat, "Body", density, function(t: number): { number }
			local neck, head = share(t)
			return { PART.Flesh, neck, head, neckPivot.Y, neckPivot.Z, headPivot.Y, headPivot.Z, 0, 0, 0, 0 }
		end)
	end

	-- Turns the skin of a leg, from the point `first` on, the way the trunk's looks where it comes out of that. So a
	-- shoulder or a haunch is lit as one with the trunk and shows no edge.
	local function join(first: number)
		if #trunk < 2 then
			return
		end
		local wide = species.Length * 0.075
		for index = first, count - 1 do
			local offset = index * STRIDE
			local x, y, z = buffer.readf32(points, offset), buffer.readf32(points, offset + 4), buffer.readf32(points, offset + 8)
			local t = 1
			while t < #trunk and trunk[t + 1][1] < z do
				t += 1
			end
			if t >= #trunk or z < trunk[1][1] then
				continue
			end
			t += (z - trunk[t][1]) / (trunk[t + 1][1] - trunk[t][1])
			local up = y - read(trunk, t, 2)
			local half, tall = math.max(read(trunk, t, 3), 1e-3), math.max(read(trunk, t, if up > 0 then 4 else 5), 1e-3)
			local round = math.sqrt((x / half) ^ 2 + (up / tall) ^ 2)
			if round < 1e-3 then
				continue
			end
			-- Metres outside the trunk.
			local out = math.sqrt(x * x + up * up) * (1 - 1 / round)
			local share = 1 - ramp(0, wide, out)
			local own = Vector3.new(buffer.readf32(points, offset + 12), buffer.readf32(points, offset + 16), buffer.readf32(points, offset + 20))
			local its = Vector3.new(x / (half * half), up / (tall * tall), 0).Unit
			-- The inner side of a leg stays as it is.
			share *= math.clamp(own.X * math.sign(x) * 2 + 0.6, 0, 1)
			local normal = own:Lerp(its, share * 0.9)
			if share > 0 and normal.Magnitude > 1e-3 then
				normal = normal.Unit
				buffer.writef32(points, offset + 12, normal.X)
				buffer.writef32(points, offset + 16, normal.Y)
				buffer.writef32(points, offset + 20, normal.Z)
			end
		end
	end

	-- A pair of legs. Each row is {y, z, half the width, front, back, x}, from the hip down to the toe at y 0; `x` is how
	-- far the leg is from the middle there. `Knee` and `Ankle` are the rows of the two joints: the knee and the fetlock of
	-- a front leg, the hock and the fetlock of a hind leg, the backward joint of a bird. The joint bends to the side it
	-- already leans to in the rows, so let it lean a little. `Sprawl` 0 to 1 is for lizards and frogs, whose legs
	-- stand out: they swing round and not under.
	function self.Legs(of: { Front: boolean, Rows: { Row }, Knee: number, Ankle: number, Sprawl: number?, Skin: number?, Part: string? })
		local rows = of.Rows
		local last = rows[#rows]
		hips = math.max(hips, rows[1][1])
		legs += 2
		for side = -1, 1, 2 do
			local line: { Row } = {}
			for index, row in rows do
				line[index] = { side * (row[6] or 0), row[1], row[2], row[3], row[5], row[4] }
			end
			table.insert(toes, Vector3.new(side * (last[6] or 0), last[1], last[2]))
			local which = (if of.Front then 0 else 2) + (if side < 0 then 0 else 1)
			local hip, knee, ankle = rows[1], rows[of.Knee], rows[of.Ankle]
			local first = count
			local function free(t: number): { number }
				local along = if t < of.Knee
					then (t - 1) / (of.Knee - 1)
					elseif t < of.Ankle then 1 + (t - of.Knee) / (of.Ankle - of.Knee)
					else 2 + (t - of.Ankle) / math.max(#rows - of.Ankle, 1)
				return { PART.Leg, along, which, hip[1], hip[2], knee[1], knee[2], ankle[1], ankle[2], last[2], of.Sprawl or 0 }
			end
			hold("Leg", line, free)
			tube(line, LIMB[level], of.Skin or Body.Skin.Coat, of.Part or "Leg", RINGS[level] * 0.8, free)
			join(first)
		end
	end

	-- A tail: rows as those of the spine, from its root to its tip. `Sway` is how far it swings and
	-- `Lift` how high it streams at a run, both 1 as a rule. A lizard has 0 for the second.
	function self.Tail(of: { Rows: { Row }, Sway: number?, Lift: number?, Part: string? })
		local rows: { Row } = {}
		local long = 0
		for index, row in of.Rows do
			rows[index] = { 0, row[2], row[1], row[3], row[4], row[5] }
			if index > 1 then
				long += math.sqrt((row[1] - of.Rows[index - 1][1]) ^ 2 + (row[2] - of.Rows[index - 1][2]) ^ 2)
			end
		end
		local root = of.Rows[1]
		-- The turn that keeps every row of it off the ground when the trunk has sunk to lie.
		local round = 0
		for index = 2, #of.Rows do
			local row = of.Rows[index]
			local drop, behind = root[2] - row[2], row[1] - root[1]
			local far = math.sqrt(drop * drop + behind * behind)
			local room = root[2] - (species.Lie or 0) - math.max(row[3], row[4], row[5]) * 1.2
			if far > 1e-3 and drop > room then
				round = math.max(round, math.atan2(drop, behind) - math.asin(math.clamp(room / far, -0.5, 1)))
			end
		end
		round = if (species.Lie or 0) > 0 then round else 0
		local function free(t: number): { number }
			return { PART.Tail, (t - 1) / (#rows - 1), of.Lift or 1, root[2], root[1], long, of.Sway or 1, round, 0, 0, 0 }
		end
		hold("Tail", rows, free)
		tube(rows, LIMB[level], Body.Skin.Coat, of.Part or "Tail", RINGS[level] * 0.7, free)
	end

	-- A pair of ears, each a leaf from `Foot` to `Tip`, that flick now and then. `Wide` and `Thick` are half of each.
	-- Large ones that hang or stand out, as an elephant's, are laid out by `Rows` instead: {x, y, z, half the thickness,
	-- half the height}, from the foot to the far edge. They fan by turns, `Fan` 1 as a rule, and are seen from afar.
	function self.Ears(of: {
		Foot: Vector3?, Tip: Vector3?, Wide: number?, Thick: number?, Flick: number?,
		Rows: { Row }?, Fan: number?, Sides: number?,
	})
		if of.Rows ~= nil then
			for side = -1, 1, 2 do
				local rows: { Row } = {}
				for index, row in of.Rows do
					rows[index] = { row[1] * side, row[2], row[3], row[4], row[5], row[5] }
				end
				local own = flesh(Vector3.new(rows[1][1], rows[1][2], rows[1][3]))
				own[8], own[9], own[10], own[11] = rows[1][1], rows[1][2], rows[1][3], -(of.Fan or 1)
				hold("Ear", rows, function(): { number }
					return own
				end)
				tube(rows, of.Sides or ({ 8, 8, 4 })[level], Body.Skin.Coat, "Ear", RINGS[level] * 0.8, function(): { number }
					return own
				end)
			end
			return
		end
		local at, to, half = of.Foot, of.Tip, of.Wide
		assert(at and to and half, "Ears need Foot, Tip and Wide, or Rows")
		for side = -1, 1, 2 do
			local turn = Vector3.new(side, 1, 1)
			local foot, tip = at * turn, to * turn
			local way = (tip - foot).Unit
			-- The hollow of the ear looks forward and out.
			local face = Vector3.new(side * 0.6, 0, -0.8)
			face = (face - way * face:Dot(way)).Unit
			local across = way:Cross(face)
			local thick = of.Thick or half * 0.35
			local rings, sides = ({ 7, 4, 3 })[level], ({ 8, 4, 3 })[level]
			local own = flesh(foot)
			own[8], own[9], own[10], own[11] = foot.X, foot.Y, foot.Z, of.Flick or 1
			hold("Ear", { { foot.X, foot.Y, foot.Z }, { tip.X, tip.Y, tip.Z } }, function(): { number }
				return own
			end)
			lay(rings, sides, true, Body.Skin.Coat, "Ear", function(ring: number, s: number): Vector3
				local t = ring / (rings - 1)
				local wide = math.sin(math.clamp(0.12 + 0.88 * t ^ 0.8, 0, 1) * math.pi) ^ 0.8 * half
				wide = if ring == rings - 1 then 0 else math.max(wide, half * 0.3)
				local angle = s / sides * 2 * math.pi
				local x, y = math.cos(angle), math.sin(angle)
				-- Pressed in on the side that looks forward.
				local deep = if y > 0 then -0.55 * (1 - x * x) else 1
				return foot:Lerp(tip, t) + across * (x * wide) - face * (math.abs(y) * thick * deep * wide / half)
			end, function(): { number }
				return own
			end)
		end
	end

	-- A horn, tusk, beak, claw or crest along {x, y, z, radius} rows, from its foot on. `Pair` makes another one on the
	-- other side. Flat ones take a fifth number, half their height. With `On` = "Ear" it goes with an ear, as a tuft on its tip
	-- does; see `Point`.
	function self.Horn(of: { Rows: { Row }, Pair: boolean?, Skin: number?, Part: string?, Sides: number?, On: string? })
		for side = 1, if of.Pair then -1 else 1, -2 do
			local rows: { Row } = {}
			for index, row in of.Rows do
				local tall = row[5] or row[4]
				rows[index] = { row[1] * side, row[2], row[3], row[4], tall, tall }
			end
			local foot = Vector3.new(rows[1][1], rows[1][2], rows[1][3])
			local own = held(foot, of.On)
			tube(rows, of.Sides or LIMB[level], of.Skin or Body.Skin.Horn, of.Part or "Horn", RINGS[level] * 0.8, function(): { number }
				return own
			end)
		end
	end

	-- A pair of eyes. Nothing far off.
	function self.Eyes(of: { At: Vector3, Radius: number })
		if level > 2 then
			return
		end
		local rings, sides = if level == 1 then 6 else 4, if level == 1 then 8 else 5
		for side = -1, 1, 2 do
			local at = of.At * Vector3.new(side, 1, 1)
			local own = flesh(at)
			lay(rings, sides, true, Body.Skin.Eye, "Eye", function(ring: number, s: number): Vector3
				local far = ring / (rings - 1) * math.pi
				local angle = s / sides * 2 * math.pi
				return at + Vector3.new(math.cos(far), math.sin(far) * math.cos(angle), math.sin(far) * math.sin(angle)) * of.Radius
			end, function(): { number }
				return own
			end)
		end
	end

	-- A ball: a hump, an udder, a tuft, the pouch of a toad. `Pair` makes another one on the other side.
	function self.Ball(of: { At: Vector3, Radius: Vector3, Pair: boolean?, Skin: number?, Part: string? })
		local rings, sides = ({ 9, 6, 4 })[level], ({ 12, 7, 4 })[level]
		for side = 1, if of.Pair then -1 else 1, -2 do
			local at = of.At * Vector3.new(side, 1, 1)
			local own = flesh(at)
			lay(rings, sides, true, of.Skin or Body.Skin.Coat, of.Part or "Body", function(ring: number, s: number): Vector3
				local far = ring / (rings - 1) * math.pi
				local angle = s / sides * 2 * math.pi
				return at + Vector3.new(math.sin(far) * math.cos(angle), math.sin(far) * math.sin(angle), -math.cos(far)) * of.Radius
			end, function(): { number }
				return own
			end)
		end
	end

	-- A thin sheet that stands up along the middle: a mane, a crest, the fin on a back. Each row is
	-- {z, y of its foot, y of its edge, z of its edge}. It bends with what it stands on.
	function self.Blade(of: { Rows: { Row }, Thick: number, Part: string?, Skin: number? })
		if #of.Rows < 2 then
			return
		end
		local steps = math.max(math.floor((#of.Rows - 1) * RINGS[level] * 0.8 + 0.5), 1)
		lay(steps + 1, 4, true, of.Skin or Body.Skin.Coat, of.Part or "Body", function(ring: number, s: number): Vector3
			local t = 1 + (#of.Rows - 1) * ring / steps
			local foot = Vector3.new(0, read(of.Rows, t, 2), read(of.Rows, t, 1))
			local edge = Vector3.new(0, read(of.Rows, t, 3), read(of.Rows, t, 4))
			return if s == 0 then foot + Vector3.xAxis * of.Thick elseif s == 1 then edge elseif s == 2 then foot - Vector3.xAxis * of.Thick else foot:Lerp(edge, 0.02)
		end, function(ring: number, at: Vector3): { number }
			local t = 1 + (#of.Rows - 1) * ring / steps
			return flesh(Vector3.new(0, read(of.Rows, t, 2), read(of.Rows, t, 1)))
		end)
	end

	-- A pair of wings, laid out spread and level. The joints are {x, z} at the height of the shoulder. Each row is
	-- {place, z of the front edge, z of the back edge, half the thickness}, where the place is 0 at the shoulder, 1 at the
	-- elbow, 2 at the wrist and 3 at the tip. On the ground they lie folded on the back of the `Spine`, from the
	-- shoulder to z `Folded`, by itself as far as a hand is long.
	function self.Wings(of: { Shoulder: Vector3, Elbow: { number }, Wrist: { number }, Tip: number, Rows: { Row }, Folded: number?, Part: string? })
		local rows = of.Rows
		local joints: { Row } = { { of.Shoulder.X }, { of.Elbow[1] }, { of.Wrist[1] }, { of.Tip } }
		local chord = ({ 6, 4, 2 })[level]
		local sides = chord * 2
		local steps = math.max(math.floor((#rows - 1) * RINGS[level] * 0.9 + 0.5), 3)
		local from = of.Shoulder.Z + (rows[1][2] - of.Shoulder.Z) * 0.35
		local to = of.Folded or of.Shoulder.Z + (of.Tip - of.Wrist[1]) * 1.05
		local widest = 0
		for _, row in back do
			widest = math.max(widest, row[3])
		end
		-- The back at a place: its height, and half its width and its height up from there.
		local function section(z: number): (number, number, number)
			local t = 1
			while t < #back and back[t + 1][1] < z do
				t += 1
			end
			if t < #back then
				t += math.clamp((z - back[t][1]) / (back[t + 1][1] - back[t][1]), 0, 1)
			end
			return read(back, t, 2), read(back, t, 3), read(back, t, 4)
		end
		-- Where a point lies when the wing is folded, on the right side, and how far it looks up there.
		local function folded(place: number, deep: number, over: number): (Vector3, number)
			-- The arm takes the front, and the long feathers of the hand the rest.
			local along = if place < 2 then 0.42 * place / 2 else 0.42 + 0.58 * (place - 2)
			-- Both edges run together to a tip.
			local open = math.sin(math.clamp(0.2 + along * 0.55, 0, 1) * math.pi) ^ 0.7 * (1 - along ^ 3) + 0.04
			local z = from + (to - from) * (along + 0.05 * math.sin(deep * math.pi) * (1 - along))
			local y, wide, up = section(z)
			local angle = 0.62 + (deep - 0.5) * 1.9 * open - 0.25 * along
			-- It begins in the shoulder, so that its front edge does not stand off.
			local gap = widest * (-0.10 + (0.17 + 0.05 * over) * ramp(-0.02, 0.14, along))
			local least = widest * 0.32
			return Vector3.new(math.cos(angle) * (math.max(wide, least) + gap), y + math.sin(angle) * (math.max(up, least * 0.6) + gap), z), angle
		end
		for side = -1, 1, 2 do
			-- Of each point, in the order in which `lay` asks for them.
			local asked = 0
			local function round(s: number): (number, number)
				local angle = s % sides / sides * 2 * math.pi
				return 0.5 - 0.5 * math.cos(angle), math.sin(angle)
			end
			lay(steps + 1, sides, true, Body.Skin.Coat, of.Part or "Wing", function(ring: number, s: number): Vector3
				local t = 1 + (#rows - 1) * ring / steps
				local place = read(rows, t, 1)
				local cell = math.clamp(math.floor(place), 0, 2)
				local x = joints[cell + 1][1] + (joints[cell + 2][1] - joints[cell + 1][1]) * (place - cell)
				local front, behind, thick = read(rows, t, 2), read(rows, t, 3), read(rows, t, 4)
				-- Round the front, thin and a little drawn down at the back.
				local deep, over = round(s)
				local arch = math.sin(math.min(deep * 1.6, 1) * math.pi) * 0.06 * (behind - front)
				return Vector3.new(side * x, of.Shoulder.Y + over * thick * (1 - deep * 0.8) + arch, front + (behind - front) * deep)
			end, function(ring: number): { number }
				local place = read(rows, 1 + (#rows - 1) * ring / steps, 1)
				local at, angle = folded(place, round(asked % (sides + 1)))
				asked += 1
				return {
					PART.Wing, place, at.Y,
					of.Shoulder.X * side, of.Shoulder.Y, of.Shoulder.Z, at.X * side,
					of.Elbow[1] * side, of.Wrist[1] * side, at.Z, angle,
				}
			end)
		end
	end

	-- A pair of wings by their outline, both sides of each. Off the near level they have no hem and a third of the corners.
	local function leaves(home: Vector3, size: number, own: number, outline: { Row }, hem: number?, fly: number, part: string)
		local middle = Vector3.zero
		for _, one in outline do
			middle += Vector3.new(one[1], 0, 0) / #outline
		end
		local hemmed = hem ~= nil and level == 1
		for side = -1, 1, 2 do
			local turn = Vector3.new(side, 1, 1)
			for up = 1, -1, -2 do
				local function corner(at: Vector3, name: string): number
					at *= turn * size
					return point(home + at, Vector3.yAxis * up, Body.Skin.Coat, name, { PART.Mote, own, at.X, home.X, home.Y, home.Z, fly, 0, 0, 0, 0 })
				end
				local function face(a: number, b: number, c: number)
					if side * up > 0 then
						triangle(a, c, b)
					else
						triangle(a, b, c)
					end
				end
				local first = corner(middle, part)
				local inner: { number }, outer: { number } = {}, {}
				for index = 1, #outline, if level == 3 then 3 else 1 do
					local edge = Vector3.new(outline[index][1], 0, outline[index][2])
					table.insert(inner, corner(if hemmed then middle:Lerp(edge, hem :: number) else edge, part))
					if hemmed then
						table.insert(outer, corner(edge, "Hem"))
					end
				end
				for index = 1, #inner do
					local next = index % #inner + 1
					face(first, inner[index], inner[next])
					if hemmed then
						face(inner[index], outer[index], outer[next])
						face(inner[index], outer[next], inner[next])
					end
				end
			end
		end
	end

	-- A swarm of small flyers, each two wings and a body of `Size` metres that flies on its own up to `Fly` metres from a
	-- home within `Room`, half the size of the cloud, whose middle is the animal's place. `Count` can be three numbers,
	-- one for each level. A wing is a slanted square, or has the `Outline` of {out, back} pairs, for a half span of 1, from the
	-- body round the fore wing and the hind wing back to the body. `Paint` sees its two sides by the way they look, up or
	-- down, and with `Hem`, 0 to 1, how much of the way from the wing's middle to its edge is "Wing" and not yet "Hem".
	function self.Motes(of: {
		Count: number | { number }, Size: number, Room: Vector3, Fly: number, Part: string?, Vary: number?,
		Outline: { Row }?, Hem: number?,
	})
		local random = Random.new(Kinds.Hash(species.Name) % 2147483647 + variant)
		local given = of.Count
		local many = if type(given) == "table" then given[level] else math.floor(given * ({ 1, 0.5, 0.25 })[level])
		local vary = of.Vary or 0.25
		for _ = 1, many do
			local home = Vector3.new(random:NextNumber(-1, 1), random:NextNumber(-1, 1), random:NextNumber(-1, 1)) * of.Room
			local own = random:NextNumber()
			local size = of.Size * random:NextNumber(1 - vary, 1 + vary)
			if of.Outline ~= nil then
				leaves(home, size, own, of.Outline, of.Hem, of.Fly, of.Part or "Wing")
				continue
			end
			for side = -1, 1, 2 do
				local first = count
				for corner, at in { Vector3.new(0, 0, -0.5), Vector3.new(0, 0, 0.4), Vector3.new(side * 0.9, 0, 0.5), Vector3.new(side, 0, -0.45) } do
					point(home + at * size, Vector3.yAxis, Body.Skin.Coat, of.Part or "Wing", {
						PART.Mote, own, if corner > 2 then side * size else 0, home.X, home.Y, home.Z, of.Fly, 0, 0, 0, 0,
					})
				end
				triangle(first, first + 1, first + 2)
				triangle(first, first + 2, first + 3)
				triangle(first, first + 2, first + 1)
				triangle(first, first + 3, first + 2)
			end
		end
	end

	-- For what none of these can make: a point of your own that moves with the skin nearest to it, and triangles,
	-- counter-clockwise from outside: one the other way round is not drawn. `on` is "Trunk", "Leg", "Tail" or "Ear" for what
	-- grows there: a hump that the neck shall not take along, or hair on a tail.
	function self.Point(at: Vector3, normal: Vector3, part: string, skin: number?, on: string?): number
		return point(at, normal, skin or Body.Skin.Coat, part, held(at, on))
	end
	self.Triangle = triangle

	function self.Finish(): Built
		-- The engine moves the middle of a mesh's bounds to the place of a point, and leaves out what its bounds hide. So
		-- the bounds are even about zero and wide enough for a leap.
		local half = high:Max(-low) + Vector3.one * species.Length * 0.25
		point(-half, Vector3.yAxis, 0, "Body", { 0, 0, 0 })
		point(half, Vector3.yAxis, 0, "Body", { 0, 0, 0 })
		for index = 0, count - 1 do
			buffer.writef32(points, index * STRIDE + 28, hips)
		end
		return { Points = points, Order = order, Count = count, Corners = corners, Low = -half, High = half, Toes = toes, Legs = legs, Hip = hips }
	end

	return self
end

-- Builds one level of a kind. For `rest` see `Body.New`.
function Body.Make(species: Kinds.Species, level: number, variant: number, rest: (() -> ())?): Built
	local body = Body.New(species, level, variant, rest)
	species.Build(body, level, variant)
	return body.Finish()
end

Body.Stride = STRIDE

return Body
