--!strict
--!optimize 2
-- Writes the triangles of a plant into buffers. A foliage field draws a script's mesh without a texture, so
-- needles, leaves and bark are all geometry with a colour at each corner.
--
-- Each corner is 14 floats: position, normal, then the two channels a foliage species reads. The first is linear
-- colour and how open the corner is to the sky, the second is metres of lean, metres of shake, where the shake
-- starts, and 1 for a leaf or 0.5 for wood.

local Day = require(script.Parent.Parent.RallyWeather.Day)
local Pace = require(script.Parent.Parent.RallyShared.Pace)

local Weave = {}

local STRIDE = 56
-- Microseconds of work in a corner, with all that finds its place, and after how many corners that is told to `Pace`.
local CORNER_COST, TELL = 0.6, 2000
-- Boughs of a spruce, and the teeth of each, stand at uneven distances and angles. Without it they are combs.
Weave.Uneven = true
local writef32, writeu32 = buffer.writef32, buffer.writeu32

export type Weave = {
	Data: buffer,
	Order: buffer,
	Room: number, -- corners `Data` has room for
	OrderRoom: number, -- numbers `Order` has room for
	Count: number,
	Indices: number,
	Told: number, -- corners whose work `Pace` knows of
	Height: number, -- of the whole plant, which the lean is worked out from
	Sway: number, -- metres its top leans in a wind of 10 m/s
}

function Weave.New(height: number, sway: number, room: number?): Weave
	local corners = room or 4096
	return {
		Data = buffer.create(corners * STRIDE),
		Order = buffer.create(corners * 8),
		Room = corners,
		OrderRoom = corners * 2,
		Count = 0,
		Indices = 0,
		Told = 0,
		Height = height,
		Sway = sway,
	}
end

local function Larger(old: buffer): buffer
	local new = buffer.create(buffer.len(old) * 2)
	buffer.copy(new, 0, old)
	return new
end

local function Tell(w: Weave)
	local new = w.Count - w.Told
	w.Told = w.Count
	Pace.Spend(new * CORNER_COST)
end

-- Makes room before a run of corners and numbers, so the writers below need not look. May wait for a frame.
function Weave.Reserve(w: Weave, corners: number, numbers: number)
	if w.Count - w.Told >= TELL then
		Tell(w)
	end
	while w.Count + corners > w.Room do
		w.Data = Larger(w.Data)
		w.Room *= 2
	end
	while w.Indices + numbers > w.OrderRoom do
		w.Order = Larger(w.Order)
		w.OrderRoom *= 2
	end
end

-- What is left of the colour of a leaf that sees no sky. Traced light is found once for several pixels and takes no
-- notice of `open`, so the dark between the twigs has to be in the paint. Raster darkens by `open` itself, and painted
-- as well the near firs would be one black mass.
local BURIED = if Day.Traced then 0.4 else 1
-- A tree at the road has a light side and a dark one. +X is the light side of every mesh, and `Stands` turns it to the
-- road. This much is added there and taken away on the other side.
local SIDED = 0.45

-- One corner. `shake` and `phase` move leaves, and the lean follows from the height.
local function Corner(
	w: Weave,
	at: Vector3,
	normal: Vector3,
	colour: Vector3,
	light: number,
	open: number,
	shake: number,
	phase: number,
	tissue: number
)
	local data, o = w.Data, w.Count * STRIDE
	w.Count += 1
	local up = math.max(at.Y / w.Height, 0)
	if tissue == 1 then
		light *= (BURIED + (1 - BURIED) * open) * (1 + SIDED * at.X / (0.6 + math.abs(at.X)))
	else
		light *= 1 + SIDED * normal.X
	end
	writef32(data, o, at.X)
	writef32(data, o + 4, at.Y)
	writef32(data, o + 8, at.Z)
	writef32(data, o + 12, normal.X)
	writef32(data, o + 16, normal.Y)
	writef32(data, o + 20, normal.Z)
	writef32(data, o + 24, colour.X * light)
	writef32(data, o + 28, colour.Y * light)
	writef32(data, o + 32, colour.Z * light)
	writef32(data, o + 36, open)
	writef32(data, o + 40, w.Sway * up * up)
	writef32(data, o + 44, shake)
	writef32(data, o + 48, phase)
	writef32(data, o + 52, tissue)
end
Weave.Corner = Corner

local function Triangle(w: Weave, a: number, b: number, c: number)
	local order, o = w.Order, w.Indices * 4
	w.Indices += 3
	writeu32(order, o, a)
	writeu32(order, o + 4, b)
	writeu32(order, o + 8, c)
end
Weave.Triangle = Triangle

-- Two directions square to `way` and to each other.
function Weave.Across(way: Vector3): (Vector3, Vector3)
	local side = way:Cross(if math.abs(way.Y) < 0.9 then Vector3.yAxis else Vector3.xAxis).Unit
	return side, side:Cross(way)
end

-- What a stem looks like at one place: `turn` in turns round it, `along` from 0 at the foot to 1.
export type Bark = (turn: number, along: number, at: Vector3) -> (Vector3, number)
-- How much thicker a stem is at a place: 1 is as `radii` says.
export type Relief = (turn: number, up: number) -> number

-- A stem through `spine`, `radii` metres thick to each side. The end is left open: it is a point or in the ground.
function Weave.Stem(w: Weave, spine: { Vector3 }, radii: { number }, sides: number, bark: Bark, shake: number?, relief: Relief?)
	local rings = #spine
	Weave.Reserve(w, rings * (sides + 1), (rings - 1) * sides * 6)
	local first = w.Count
	local side, over = Weave.Across((spine[2] - spine[1]).Unit)
	for ring = 1, rings do
		local ahead = (spine[math.min(ring + 1, rings)] - spine[math.max(ring - 1, 1)]).Unit
		side = (side - ahead * side:Dot(ahead)).Unit
		over = side:Cross(ahead)
		local along = (ring - 1) / (rings - 1)
		for step = 0, sides do
			local turn = step / sides
			local normal = side * math.cos(turn * 2 * math.pi) + over * math.sin(turn * 2 * math.pi)
			local at = spine[ring] + normal * radii[ring]
			if relief ~= nil then
				-- The surface leans away from where the stem gets thicker round its girth.
				local up, near = spine[ring].Y, 0.02
				local here = relief(turn % 1, up)
				local slope = (relief((turn + near) % 1, up) - relief((turn - near) % 1, up)) / (4 * math.pi * near)
				at = spine[ring] + normal * (radii[ring] * here)
				local round = over * math.cos(turn * 2 * math.pi) - side * math.sin(turn * 2 * math.pi)
				normal = (normal - round * (slope / here)).Unit
			end
			local colour, open = bark(turn % 1, along, at)
			Corner(w, at, normal, colour, 1, open, (shake or 0) * along, 0, 0.5)
		end
	end
	for ring = 0, rings - 2 do
		for step = 0, sides - 1 do
			local a = first + ring * (sides + 1) + step
			local b = a + sides + 1
			Triangle(w, a, a + 1, b)
			Triangle(w, a + 1, b + 1, b)
		end
	end
end

-- A thin dry twig: one long triangle that is seen from most sides.
function Weave.Splinter(w: Weave, from: Vector3, reach: Vector3, wide: number, colour: Vector3, open: number)
	Weave.Reserve(w, 3, 3)
	local side, over = Weave.Across(reach.Unit)
	local first = w.Count
	local lie = (side + over * 0.8).Unit * wide
	Corner(w, from + lie, over, colour, 0.8, open, 0, 0, 0.5)
	Corner(w, from - lie, over, colour, 0.8, open, 0, 0, 0.5)
	Corner(w, from + reach, Vector3.yAxis, colour, 1.15, open, 0.004, 0, 0.5)
	Triangle(w, first, first + 1, first + 2)
end

-- A twig with teeth to both sides: needles of a spruce, or the leaflets of a rowan.
--
-- `reach` is where it ends, `droop` how far its end hangs below that, `up` the side the light comes from.
-- Each of the `teeth` pairs is `long` metres and points `lean` of the way along the twig.
function Weave.Feather(
	w: Weave,
	from: Vector3,
	reach: Vector3,
	droop: number,
	up: Vector3,
	teeth: number,
	long: number,
	lean: number,
	inner: Vector3,
	outer: Vector3,
	light: number,
	open: number,
	opener: number,
	shake: number,
	phase: number,
	roughness: number
)
	Weave.Reserve(w, teeth * 3 + 1, teeth * 6)
	local length = reach.Magnitude
	local way = reach / length
	local side = way:Cross(up).Unit
	local first = w.Count
	local step = 1 / teeth
	local forward = way * (long * lean)
	local aside = side * (long * math.sqrt(math.max(1 - lean * lean, 0.05)))
	for index = 0, teeth do
		local t = index * step
		local at = from + reach * t - Vector3.yAxis * (droop * t * t)
		local bright = open + (opener - open) * t
		Corner(w, at, up, inner, light, bright * 0.8, shake * t, phase, 1)
	end
	for index = 0, teeth - 1 do
		local t = (index + 0.5) * step
		local at = from + reach * t - Vector3.yAxis * (droop * t * t)
		local bright = open + (opener - open) * t
		-- Teeth get shorter to the tip, and stray by a pattern that no two twigs share.
		local stray = math.sin((index + phase * 7) * 2.4 + phase * 40) * roughness
		local size = (1.12 - 0.5 * t) * (1 + 0.35 * stray)
		local lift = up * (long * 0.55 * stray)
		Corner(w, at + forward * size + aside * size + lift, (up + side * 0.55 + way * 0.2).Unit, outer, light * (1 + 0.25 * stray), bright, shake, phase, 1)
		Corner(w, at + forward * size - aside * size - lift, (up - side * 0.55 + way * 0.2).Unit, outer, light * (1 - 0.25 * stray), bright, shake, phase, 1)
		local tip = first + teeth + 1 + index * 2
		Triangle(w, first + index, first + index + 1, tip)
		Triangle(w, first + index + 1, first + index, tip + 1)
	end
end

-- A bough or twig of a spruce: slender teeth that hang from it, and that end with it in a point. How much it covers does
-- not depend on the number of steps, so a level with few of them is as dense as the finer one before it. Each step has a
-- tooth on both sides, or with `turns` on one side and then on the other: half the cover, but thin teeth where few must do.
--
-- It goes from `from` to `from + reach`; between them it lies `bend` * (s^2 - s) + `lift` * (s^3 - s) metres higher. The
-- teeth are `long` metres at most, short at both ends, and `hang` is how steeply they point down.
function Weave.Spray(
	w: Weave,
	from: Vector3,
	reach: Vector3,
	bend: number,
	lift: number,
	up: Vector3,
	steps: number,
	turns: boolean,
	long: number,
	hang: number,
	inner: Vector3,
	outer: Vector3,
	light: number,
	open: number,
	opener: number,
	shake: number,
	phase: number
)
	Weave.Reserve(w, steps * 3 + 1, steps * 6)
	local way = reach.Unit
	local side = way:Cross(up).Unit
	local first = w.Count
	local function At(s: number): Vector3
		return from + reach * s + Vector3.yAxis * (bend * (s * s - s) + lift * (s * s * s - s))
	end
	-- The steps get shorter towards the tip, where the bough stands against the sky.
	local function Step(index: number): number
		local off = if Weave.Uneven and index > 0 and index < steps then (if steps > 6 then 0.36 else 0.14) * math.sin(index * 2.4 + phase * 40) else 0
		return 1 - (1 - (index + off) / steps) ^ 1.45
	end
	for index = 0, steps do
		local s = Step(index)
		Corner(w, At(s), up, inner, light, (open + (opener - open) * s) * 0.85, shake * s, phase, 1)
	end
	for index = 0, steps - 1 do
		local s = Step(index + 0.5)
		local at = At(s)
		local bright = open + (opener - open) * s
		local most = long * (0.22 + 0.78 * math.min(s * 4, 1) * (1 - s) ^ 0.6)
		for hand = if turns and index % 2 == 1 then 1 else -1, if turns and index % 2 == 0 then -1 else 1, 2 do
			-- No two teeth are as long or hang as steeply, by a pattern of the place along the bough and the hand alone.
			local stray = math.sin(s * 31 + phase * 40 + hand * 1.3)
			local other = math.sin(s * 53 + phase * 17 + hand * 2.1)
			-- The last ones lie along the bough, so that it ends in a thin tip.
			local wide = hand * (0.85 - 0.6 * s * s) + 0.2 * other
			local point = (way * (0.5 + 0.5 * s) + side * wide - Vector3.yAxis * (hang * (1 + (if Weave.Uneven then 0.8 else 0.5) * other))).Unit
			local normal = (up + side * (hand * 0.5) + way * 0.2).Unit
			local tip = w.Count
			Corner(w, at + point * (most * (1 + (if Weave.Uneven then 0.55 else 0.38) * stray)), normal, outer, light * (1 + 0.22 * other), bright, shake, phase, 1)
			if hand > 0 then
				Triangle(w, first + index, first + index + 1, tip)
			else
				Triangle(w, first + index + 1, first + index, tip)
			end
		end
	end
end

-- One leaf of two halves folded along its rib, `broad` being the share of its length where it is widest. A birch leaf
-- is widest near the stalk and runs out into a long tip.
function Weave.Leaf(
	w: Weave,
	from: Vector3,
	way: Vector3,
	normal: Vector3,
	long: number,
	wide: number,
	broad: number,
	colour: Vector3,
	light: number,
	open: number,
	shake: number,
	phase: number
)
	local first = w.Count
	local side = way:Cross(normal).Unit
	local widest = from + way * (long * broad) + normal * (wide * 0.16)
	Corner(w, from, normal, colour, light * 0.9, open, shake, phase, 1)
	Corner(w, widest + side * (wide * 0.5), (normal - side * 0.4).Unit, colour, light * 1.12, open, shake, phase, 1)
	Corner(w, widest - side * (wide * 0.5), (normal + side * 0.4).Unit, colour, light * 0.88, open, shake, phase, 1)
	Corner(w, from + way * long - normal * (long * 0.1), normal, colour, light * 1.05, open, shake, phase, 1)
	Triangle(w, first, first + 1, first + 3)
	Triangle(w, first, first + 3, first + 2)
end

-- One leaf as a single triangle, broad at the stalk as a birch leaf is: twice as many for the same triangles.
function Weave.Blade(
	w: Weave,
	from: Vector3,
	way: Vector3,
	normal: Vector3,
	long: number,
	wide: number,
	colour: Vector3,
	light: number,
	open: number,
	shake: number,
	phase: number
)
	local first = w.Count
	local side = way:Cross(normal).Unit * (wide * 0.5)
	Corner(w, from + side, normal, colour, light, open, shake, phase, 1)
	Corner(w, from - side, normal, colour, light * 0.9, open, shake, phase, 1)
	Corner(w, from + way * long, normal, colour, light * 1.08, open, shake, phase, 1)
	Triangle(w, first, first + 1, first + 2)
end

-- Three or more needles that part from one place.
function Weave.Tuft(
	w: Weave,
	at: Vector3,
	way: Vector3,
	needles: number,
	long: number,
	wide: number,
	colour: Vector3,
	light: number,
	open: number,
	shake: number,
	phase: number
)
	Weave.Reserve(w, needles * 3, needles * 3)
	local side, over = Weave.Across(way)
	for index = 1, needles do
		local turn = (index + phase) * 2.39996
		local out = 0.35 + 0.85 * (index / needles)
		local flat = side * math.cos(turn) + over * math.sin(turn)
		local reach = (way + flat * out).Unit
		local lie = reach:Cross(way + flat * 0.3 + Vector3.yAxis * 0.4).Unit * wide
		local normal = (Vector3.yAxis * 0.7 + reach).Unit
		local first = w.Count
		Corner(w, at + lie, normal, colour, light * 0.55, open * 0.6, 0, phase, 1)
		Corner(w, at - lie, normal, colour, light * 0.55, open * 0.6, 0, phase, 1)
		Corner(w, at + reach * long * (0.8 + 0.4 * (turn % 1)), normal, colour, light * 1.2, open, shake, phase, 1)
		Triangle(w, first, first + 1, first + 2)
	end
end

-- Hands the triangles to an `EditableMesh` and answers its content id at once. The geometry follows on a worker
-- some frames later, and the field draws the levels that are there.
function Weave.Finish(w: Weave, name: string, parent: Instance): string
	Tell(w)
	local mesh = Instance.new("EditableMesh")
	mesh.Name = name
	mesh.Parent = parent
	local vertices = buffer.create(w.Count * STRIDE)
	buffer.copy(vertices, 0, w.Data, 0, w.Count * STRIDE)
	local indices = buffer.create(w.Indices * 4)
	buffer.copy(indices, 0, w.Order, 0, w.Indices * 4)
	local corners = w.Count
	task.spawn(function()
		local made = mesh:SetGeometryFromBuffer({
			VertexCount = corners,
			IndexFormat = "u32",
			Stride = STRIDE,
			Position = 0,
			Normal = 12,
			Attribute0 = 24,
			Attribute1 = 40,
		}, vertices, indices)
		if not made then
			warn(`RallyTrees: the mesh {name} was refused`)
		end
	end)
	return mesh.ContentId
end

return Weave
