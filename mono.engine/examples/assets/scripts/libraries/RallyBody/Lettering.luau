--!strict
-- Numbers and names cut from vinyl: letters as ribbons of geometry laid a hair above the body, so they are sharp from
-- any distance and need no picture. Every name on the car is made up.

local Fittings = require(script.Parent.Fittings)
local Mesher = require(script.Parent.Mesher)
local Shape = require(script.Parent.Shape)
local Shell = require(script.Parent.Shell)

type Finish = Mesher.Finish
-- A line of a letter: corners { x, y, how far the round at it reaches }, 0 to 1 across and up, `Loop` when it closes.
type Stroke = { Points: { { number } }, Loop: boolean? }
type Place = (across: number, up: number) -> vector

local Lettering = {}

local create, normalize = vector.create, vector.normalize

local BOLD = 0.2 -- a stroke's width in heights of a letter
local ROUND = 0.3

local function Line(...: { number }): Stroke
	return { Points = { ... } }
end

local BOWL = { { 1, 1, ROUND }, { 1, 0.48, ROUND * 0.9 } }
local LETTERS: { [string]: { Stroke } } = {
	A = { Line({ 0, 0 }, { 0, 1, ROUND }, { 1, 1, ROUND }, { 1, 0 }), Line({ 0, 0.42 }, { 1, 0.42 }) },
	C = { Line({ 1, 0.72 }, { 1, 1, ROUND }, { 0, 1, ROUND }, { 0, 0, ROUND }, { 1, 0, ROUND }, { 1, 0.28 }) },
	D = { { Points = { { 0, 0 }, { 0, 1 }, { 1, 1, ROUND }, { 1, 0, ROUND } }, Loop = true } },
	E = { Line({ 1, 1 }, { 0, 1 }, { 0, 0 }, { 1, 0 }), Line({ 0, 0.52 }, { 0.85, 0.52 }) },
	H = { Line({ 0, 0 }, { 0, 1 }), Line({ 1, 0 }, { 1, 1 }), Line({ 0, 0.52 }, { 1, 0.52 }) },
	I = { Line({ 0, 0 }, { 0, 1 }) },
	K = { Line({ 0, 0 }, { 0, 1 }), Line({ 1, 1 }, { 0.18, 0.5 }, { 1, 0 }) },
	L = { Line({ 0, 1 }, { 0, 0 }, { 1, 0 }) },
	N = { Line({ 0, 0 }, { 0, 1 }), Line({ 0.04, 1 }, { 0.96, 0 }), Line({ 1, 0 }, { 1, 1 }) },
	O = { { Points = { { 0, 0, ROUND }, { 0, 1, ROUND }, { 1, 1, ROUND }, { 1, 0, ROUND } }, Loop = true } },
	P = { Line({ 0, 0 }, { 0, 1 }, BOWL[1], BOWL[2], { 0, 0.48 }) },
	R = { Line({ 0, 0 }, { 0, 1 }, BOWL[1], BOWL[2], { 0, 0.48 }), Line({ 0.5, 0.48 }, { 1, 0 }) },
	S = {
		Line(
			{ 1, 0.76 },
			{ 1, 1, ROUND },
			{ 0, 1, ROUND },
			{ 0, 0.52, ROUND * 0.8 },
			{ 1, 0.52, ROUND * 0.8 },
			{ 1, 0, ROUND },
			{ 0, 0, ROUND },
			{ 0, 0.24 }
		),
	},
	T = { Line({ -0.06, 1 }, { 1.06, 1 }), Line({ 0.5, 1 }, { 0.5, 0 }) },
	V = { Line({ 0, 1 }, { 0.5, 0 }, { 1, 1 }) },
	W = { Line({ 0, 1 }, { 0.25, 0 }, { 0.5, 0.8 }, { 0.75, 0 }, { 1, 1 }) },
	Y = { Line({ 0, 1 }, { 0.5, 0.45 }, { 1, 1 }), Line({ 0.5, 0.45 }, { 0.5, 0 }) },
	["2"] = { Line({ 0, 0.72 }, { 0, 1, ROUND }, { 1, 1, ROUND }, { 1, 0.56, 0.26 }, { 0, 0.12, 0.08 }, { 0, 0 }, { 1.03, 0 }) },
	["4"] = { Line({ 0.78, 0 }, { 0.78, 1 }, { 0, 0.3 }, { 1.12, 0.3 }) },
	["7"] = { Line({ -0.03, 1 }, { 1, 1 }, { 1, 0.86, 0.04 }, { 0.36, 0 }) },
}
local WIDTHS: { [string]: number } = { I = 0, W = 0.72, V = 0.56, T = 0.44, L = 0.38, E = 0.4 }
local WIDE = 0.46 -- a letter's width between the middles of its uprights

-- A stroke's corners rounded and cut into short steps, in letter heights.
local function Path(stroke: Stroke, wide: number, step: number): { vector }
	local corners = stroke.Points
	local count = #corners
	local function At(index: number): vector
		local corner = corners[(index - 1) % count + 1]
		-- The stroke's middle runs half a stroke inside the letter's height.
		return create(corner[1] * wide, BOLD / 2 + corner[2] * (1 - BOLD), 0)
	end
	local rough: { vector } = {}
	for index = 1, count do
		local corner, at = corners[index], At(index)
		local round = corner[3] or 0
		if round > 0 then
			local back, on = At(index - 1) - at, At(index + 1) - at
			local reach = math.min(round * 0.75, vector.magnitude(back) * 0.5, vector.magnitude(on) * 0.5)
			local from, to = at + normalize(back) * reach, at + normalize(on) * reach
			for turn = 0, 6 do
				local t = turn / 6
				local weight = 1.4
				local a, b, c = (1 - t) * (1 - t), 2 * t * (1 - t) * weight, t * t
				table.insert(rough, (from * a + at * b + to * c) / (a + b + c))
			end
		else
			table.insert(rough, at)
		end
	end
	if stroke.Loop then
		table.insert(rough, rough[1])
	end
	local path = { rough[1] }
	for index = 2, #rough do
		local from, to = rough[index - 1], rough[index]
		local pieces = math.max(1, math.ceil(vector.magnitude(to - from) / step))
		for piece = 1, pieces do
			table.insert(path, from + (to - from) * (piece / pieces))
		end
	end
	return path
end

function Lettering.Width(text: string, high: number, space: number?): number
	local total = 0
	for index = 1, #text do
		local letter = string.sub(text, index, index)
		total += if letter == " " then 0.34 else (WIDTHS[letter] or WIDE) + BOLD + (space or 0.13)
	end
	return (total - (space or 0.13)) * high
end

-- A layer this far over another keeps its place. Drivers go 1300 m from the middle of the world, where the numbers that
-- place a vertex are so coarse that sheets closer than some 2 mm show through each other in turns.
local LIFT = 0.0026

-- Lays `text`, `high` metres tall, on what `place` says is `across` metres to the reader's right and `up` metres over its
-- lower left corner. `slant` leans it, `lift` is how far it lies over that place.
function Lettering.Put(
	into: Mesher.Mesher,
	text: string,
	high: number,
	place: Place,
	finish: Finish,
	slant: number?,
	space: number?,
	lift: number?
)
	local over = lift or LIFT
	local pen = BOLD / 2
	local lean = slant or 0
	local function Set(x: number, y: number): number
		local across, up = (x + y * lean) * high, y * high
		local at = place(across, up)
		local e = 0.004
		local normal = normalize(vector.cross(place(across + e, up) - at, place(across, up + e) - at))
		return Mesher.Vertex(into, at + normal * over, normal, finish)
	end
	for index = 1, #text do
		local letter = string.sub(text, index, index)
		if letter == " " then
			pen += 0.34
			continue
		end
		local wide = WIDTHS[letter] or WIDE
		for _, stroke in assert(LETTERS[letter], letter) do
			local path = Path(stroke, wide, math.max(0.12, 0.022 / high))
			local count = #path
			-- Three lines of vertices keep a broad stroke on a curved door.
			local lines: { { number } } = { {}, {}, {} }
			for step, at in path do
				local before = if step > 1 then path[step - 1] elseif stroke.Loop then path[count - 1] else at
				local after = if step < count then path[step + 1] elseif stroke.Loop then path[2] else at
				local into1 = if before ~= at then normalize(at - before) else normalize(after - at)
				local on = if after ~= at then normalize(after - at) else into1
				local side = normalize(create(-into1.y - on.y, into1.x + on.x, 0))
				local mitre = math.min(1.9, 1 / math.max(0.3, vector.dot(side, create(-on.y, on.x, 0))))
				for line, share in { -0.5, 0, 0.5 } do
					local corner = at + side * (BOLD * share * mitre)
					lines[line][step] = Set(pen + corner.x, math.clamp(corner.y, 0, 1))
				end
			end
			Mesher.Rows(into, lines[1], lines[2])
			Mesher.Rows(into, lines[2], lines[3])
		end
		pen += wide + BOLD + (space or 0.13)
	end
end

-- A plate of vinyl `wide` by `high` with rounded corners, `lift` above the body so that letters lie over it.
function Lettering.Plate(into: Mesher.Mesher, wide: number, high: number, place: Place, finish: Finish, lift: number)
	local line = Shape.Outline({
		{ X = 0, Y = 0, Radius = 0.018 },
		{ X = 0, Y = high, Radius = 0.018 },
		{ X = wide, Y = high, Radius = 0.018 },
		{ X = wide, Y = 0, Radius = 0.018 },
	}, 10, 4)
	local rings = { 1, 0.86, 0.7, 0.54, 0.38, 0.22, 0.08, 0 }
	local rows = {}
	for ring, size in rings do
		local row = {}
		for index, point in line do
			local x, y = wide / 2 + (point.x - wide / 2) * size, high / 2 + (point.y - high / 2) * size
			local at = place(x, y)
			local normal = normalize(vector.cross(place(x + 0.004, y) - at, place(x, y + 0.004) - at))
			row[index] = Mesher.Vertex(into, at + normal * lift, normal, finish)
		end
		rows[ring] = row
		if ring > 1 then
			Mesher.Rows(into, rows[ring - 1], row)
		end
	end
end

local WHITE: Finish = { Colour = Color3.new(0.74, 0.735, 0.71), Kind = 13, Roughness = 0.14, Mud = 1 }
-- Metres that the type on the tail and the name on the rear pillar are high, 0 for none. A letter lower than six drawn
-- pixels, which is 0.055 on the tail from the chase camera in a window of 720 lines, is only a smear, and the pillar is
-- always seen at a slant.
local TYPE, PILLAR = 0.058, 0
-- Metres that the number on the roof is high before it is drawn out by half along the car, 0 for none.
local ROOF = 0.44

local INK: Finish = { Colour = Color3.new(0.012, 0.012, 0.014), Kind = 13, Roughness = 0.14, Mud = 0.9 }
local RUST: Finish = { Colour = Color3.new(0.52, 0.062, 0.012), Kind = 13, Roughness = 0.14, Mud = 1 }
local CUT: Finish = { Colour = Color3.new(0.03, 0.03, 0.031), Kind = 13, Roughness = 0.4, Mud = 1 }
local LIT: Finish = { Colour = Color3.new(0.95, 0.95, 0.93), Kind = 13, Roughness = 0.3, Mud = 0.3 }
local METAL: Finish = { Colour = Color3.new(0.74, 0.73, 0.71), Kind = 13, Roughness = 0.35, Mud = 0.6 }
local SHADE: Finish = { Colour = Color3.new(0.02, 0.01, 0.008), Kind = 13, Roughness = 0.6, Mud = 0.4 }
local PALE: Finish = { Colour = Color3.new(0.6, 0.59, 0.56), Kind = 13, Roughness = 0.3, Mud = 0.6 }

function Lettering.Build(parts: Shell.Parts)
	local paint = parts.Paint
	for _, side in { 1, -1 } do
		-- Read from outside, the way right is forwards on the right flank and backwards on the left one.
		local function Flank(from: number, low: number): Place
			return function(across, up)
				local z = from - side * across
				return create(Shape.TubSide(z, low + up) * side, low + up, z)
			end
		end
		local function Pillar(from: number, low: number): Place
			return function(across, up)
				local z = from - side * across
				local at = Shape.CabinSide(z, low + up)
				return create(at.x * side, at.y, z)
			end
		end
		-- The door's plate with its number, and the rally's own strip over it.
		local wide, high = 0.46, 0.43
		local middle = -0.12
		local plate = Flank(middle + side * wide / 2, 0.335)
		Lettering.Plate(paint, wide, high, plate, WHITE, LIFT)
		local digits = 0.285
		local long = Lettering.Width("27", digits)
		Lettering.Put(paint, "27", digits, function(across, up)
			return plate(across + (wide - long) / 2, up + 0.03)
		end, INK, nil, nil, 2 * LIFT)
		local strip = Lettering.Width("NORDVIK", 0.062)
		Lettering.Put(paint, "NORDVIK", 0.062, function(across, up)
			return plate(across + (wide - strip) / 2, up + 0.347)
		end, RUST, nil, nil, 2 * LIFT)

		-- Low on the door where the rust is, under the window, and on the rear pillar.
		local function Between(text: string, size: number, centre: number, low: number, ink: Finish, slant: number?)
			Lettering.Put(paint, text, size, Flank(centre + side * Lettering.Width(text, size) / 2, low), ink, slant)
		end
		Between("HARROW", 0.062, 0.325, 0.425, WHITE, 0.12)
		Between("OIL", 0.062, 0.325, 0.345, WHITE, 0.12)
		-- The lamps' maker, on the bumper outside its mouth.
		local pell = Lettering.Width("PELL", 0.045)
		Lettering.Put(paint, "PELL", 0.045, function(across, up)
			-- From in front, right is towards -X. Shares of the bumper's line, which is straight enough here.
			local x = 0.61 * side + pell / 2 - across
			local at, out = Fittings.BumperLine(-2.02, 1, 0.235, math.abs(x) / 0.785 * 0.66)
			local face = at - out * 0.0195 -- its section leans in below the strip
			return create(x, 0.37 + up, face.z + (0.0225 - up) * 0.09)
		end, WHITE, 0.12)
		Between("KESTREL R4", 0.022, 0.27, 0.86, INK)
		if PILLAR > 0 then
			local badge = Lettering.Width("TARN", PILLAR)
			Lettering.Put(paint, "TARN", PILLAR, Pillar(1.5 + side * badge / 2, 1.0), RUST, 0.12)
		end
	end

	-- Across the bonnet, read from in front of the car, where right is towards -X. It stands so far back that the camera on
	-- the bonnet does not see it upside down.
	local name = Lettering.Width("KESTREL", 0.085)
	Lettering.Put(paint, "KESTREL", 0.085, function(across, up)
		local x = name / 2 - across
		local z = -1.3 + up
		local at = Shape.Tub(z, Shape.TubAcross(z, math.abs(x)))
		return create(x, at.y, at.z)
	end, PALE, 0.12)

	-- The car's number on the roof, for those who look down on it from a hillside: read from behind the car, between the
	-- stripes, and as large as the room behind the scoop allows.
	if ROOF > 0 then
		local number = Lettering.Width("27", ROOF)
		Lettering.Put(paint, "27", ROOF, function(across, up)
			return Shape.Roof(across - number / 2, 1.34 - up * 1.5)
		end, INK)
	end

	-- The tail: name and type either side of the plate, and the plate's own letters.
	local face = Shell.TailFace
	local function Tail(from: number, low: number, out: number): Place
		return function(across, up)
			local x = from + across
			return create(x, low + up, face(x) + (if low > 0.72 then Shell.PanelBow(low + up) else 0) + out)
		end
	end
	-- What is pressed into the panel shows its edges: the light one catches the sky, the dark one is turned from it. Each is
	-- the same word once more under the letters, moved by the depth of the step.
	local function Pressed(
		text: string,
		high: number,
		from: number,
		low: number,
		out: number,
		letters: Finish,
		edge: Finish,
		step: number,
		space: number,
		slant: number
	)
		Lettering.Put(paint, text, high, Tail(from + 0.3 * step, low + step, out), edge, slant, space, 0.0005)
		Lettering.Put(paint, text, high, Tail(from, low, out), letters, slant, space)
	end
	-- The maker's name is cut into the pale panel: its lower edge is lit.
	local title = Lettering.Width("KESTREL", 0.066, 0.42)
	Pressed("KESTREL", 0.066, -title / 2, 0.766, -0.0075, CUT, LIT, -0.0035, 0.42, 0.12)
	-- The badges are thin dull metal that stands out of the paint: the shade lies below them. Upright and wide apart, or from
	-- the chase camera they break up into other letters.
	Pressed("R4", TYPE, 0.632 - Lettering.Width("R4", TYPE, 0.4), 0.655 - TYPE / 2, 0.004, METAL, SHADE, -0.0025, 0.4, 0)
	local plate = Lettering.Width("K 27 KEL", 0.07)
	Lettering.Put(paint, "K 27 KEL", 0.07, function(across, up)
		return create(across - plate / 2, 0.595 + up, face(0) + 0.007) -- the plate is flat, the tail is not
	end, INK)
end

return Lettering
