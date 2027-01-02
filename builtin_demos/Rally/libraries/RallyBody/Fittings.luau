--!strict
-- What is bolted to the shell of the KESTREL R4: nose and tail, bumpers, lamps, wing, scoop, mirrors, flaps and what
-- hangs below.

local Mesher = require(script.Parent.Mesher)
local Shape = require(script.Parent.Shape)
local Shell = require(script.Parent.Shell)

type Mesher = Mesher.Mesher
type Finish = Mesher.Finish

local Fittings = {}

local create, normalize, cross = vector.create, vector.normalize, vector.cross
local PI = math.pi
local PAINT, BLACK, RUBBER, DARK, STEEL, UNDER = Shell.Paint, Shell.Black, Shell.Rubber, Shell.Dark, Shell.Steel, Shell.Under

-- The kinds of `Paint.luau` that light up have their lamp in `Kind`.
-- The shader draws what this mirrors, so to the light it is a dull dark thing.
local CHROME: Finish = { Colour = Color3.new(0.02, 0.02, 0.02), Kind = 3, Roughness = 0.6, Mud = 0.1 }
local MIRROR: Finish = { Colour = Color3.new(0.02, 0.02, 0.02), Kind = 16, Roughness = 0.8, Mud = 0 }
local LENS: Finish = { Colour = Color3.new(0.03, 0.035, 0.04), Kind = 4, Roughness = 0.05, Mud = 0.4 }
local BULB: Finish = { Colour = Color3.new(0.8, 0.78, 0.7), Kind = 5, Roughness = 0.3, Mud = 0 }
local TAIL: Finish = { Colour = Color3.new(0.23, 0.008, 0.006), Kind = 6, Roughness = 0.12, Mud = 0.7 }
local STOP: Finish = { Colour = Color3.new(0.26, 0.008, 0.006), Kind = 7, Roughness = 0.12, Mud = 0.7 }
local REVERSE: Finish = { Colour = Color3.new(0.45, 0.45, 0.43), Kind = 8, Roughness = 0.12, Mud = 0.7 }
local AMBER: Finish = { Colour = Color3.new(0.42, 0.13, 0.01), Kind = 17, Roughness = 0.12, Mud = 0.7 }
local BLINK: Finish = { Colour = AMBER.Colour, Roughness = 0.12, Mud = 0.7 }
local ALUMINIUM: Finish = { Colour = Color3.new(0.42, 0.42, 0.42), Roughness = 0.45, Metalness = 1, Mud = 0.8 }
local CAP: Finish = { Colour = Color3.new(0.11, 0.11, 0.108), Roughness = 0.6, Mud = 1 } -- bright metal would stand on the door like a lamp
local STRAP: Finish = { Colour = Color3.new(0.42, 0.02, 0.015), Roughness = 0.8, Mud = 0.6 }
local SLATS: Finish = { Colour = Color3.new(0.012, 0.012, 0.013), Kind = 15, Roughness = 0.8, Mud = 0 }
-- The door mirrors' housings are dull black: in the car's own bone colour they stand before a dark wood as if cut out.
local DULL_MIRRORS = true
-- The mirrors stand at the front corner of the doors' windows. On the wing the front pillar hides them from the driver's eyes.
local DOOR_MIRRORS = true
local SOOT: Finish = { Colour = Color3.new(0.016, 0.015, 0.014), Roughness = 0.9, Mud = 0 } -- burnt pipe
local BURNT: Finish = { Colour = Color3.new(0.075, 0.066, 0.058), Roughness = 0.8, Mud = 0.2 } -- the pipe where it comes out of the heat
local PIPE: Finish = { Colour = Color3.new(0.2, 0.18, 0.155), Roughness = 0.65, Mud = 0.35 } -- steel gone dull with heat
local LIP: Finish = { Colour = Color3.new(0.075, 0.07, 0.064), Roughness = 0.75, Mud = 0 } -- edging, paler than the shade behind it
local FLAP: Finish = { Colour = Color3.new(0.3, 0.075, 0.015), Roughness = 0.6, Mud = 1.6 }

local X, Y = create(1, 0, 0), create(0, 1, 0)
local TailFace = Shell.TailFace

-- A closed line of the points a rounded box has round it, for lamp rims and frames.
local function RoundBox(wide: number, high: number, radius: number, count: number): { vector }
	local line = Shape.Outline({
		{ X = -wide / 2, Y = -high / 2, Radius = radius },
		{ X = -wide / 2, Y = high / 2, Radius = radius },
		{ X = wide / 2, Y = high / 2, Radius = radius },
		{ X = wide / 2, Y = -high / 2, Radius = radius },
	}, count, 4)
	return line
end

-- Layers of one outline, each { share of its size, depth along `out`, finish of the band that ends there }.
local function Stack(
	into: Mesher,
	at: vector,
	right: vector,
	up: vector,
	line: { vector },
	layers: { { any } },
	onto: { [Finish]: Mesher }?
)
	local out = normalize(cross(right, up))
	for index = 2, #layers do
		local a, b = layers[index - 1], layers[index]
		local finish: Finish = b[3]
		local mesh = onto and onto[finish] or into
		-- Four rows, so that a band keeps its own flat light and still has a middle.
		Mesher.Grid(
			mesh,
			3,
			#line,
			function(row, column)
				local point = line[math.round(column * (#line - 1)) + 1]
				local size = a[1] + (b[1] - a[1]) * row
				local depth = a[2] + (b[2] - a[2]) * row
				if b[4] then
					-- A dome or a dish: the depth follows a circle.
					local t = 1 - row
					depth = a[2] + (b[2] - a[2]) * math.sqrt(math.max(0, 1 - t * t))
				end
				return at + (right * point.x + up * point.y) * size + out * depth
			end,
			finish,
			function(vertex)
				local off = vertex - at
				off -= out * vector.dot(off, out)
				local widening = a[1] - b[1]
				if math.abs(a[2] - b[2]) < 1e-6 then
					return out
				end
				return out * math.abs(widening)
					+ off * (if b[2] < a[2] then -1 else 1) * math.abs(a[2] - b[2]) * 4 * (if b[5] then -1 else 1)
			end,
			true
		)
	end
end

-- Seen from above, the line the outer face of a bumper follows: 0 in the middle, 1 at the blister.
-- `soft` is the same line with a wider corner, for edges that lie so far inside that a tight one would fold them.
local function BumperLine(centre: number, side: number, wrap: number, share: number, soft: boolean?): (vector, vector)
	-- A flat arc over the face, then a corner, then a short side.
	local wide, flat = 0.852, if soft then 0.7 else 0.785
	local bow = if side < 0 then 0.13 else 0.056
	local turn = bow + (if soft then 0.144 else 0.069)
	local function At(t: number): vector
		if t < 0.66 then
			local x = t / 0.66 * flat
			return create(x, 0, centre + side * bow * (x / flat) ^ 2)
		elseif t < 0.88 then
			local u = (t - 0.66) / 0.22
			local a, b, c =
				create(flat, 0, centre + side * bow),
				create(wide - 0.005, 0, centre + side * (bow + 0.009)),
				create(wide, 0, centre + side * turn)
			return a * ((1 - u) * (1 - u)) + b * (2 * u * (1 - u)) + c * (u * u)
		end
		local u = (t - 0.88) / 0.12
		return create(wide, 0, centre + side * (turn + (wrap - turn) * u))
	end
	local at = At(share)
	local along = At(math.min(share + 0.004, 1)) - At(math.max(share - 0.004, 0))
	return at, normalize(create(-side * along.z, 0, side * along.x)) * -1
end

Fittings.BumperLine = BumperLine

-- A moulded bumper as a section { off the line, height } swept along it. `mouth` sinks part of it: { half width, low, high, depth }.
-- `lift` raises its lower edge by that much before the wheels.
local function Bumper(
	paint: Mesher,
	dark: Mesher,
	centre: number,
	side: number,
	wrap: number,
	section: { { number } },
	mouth: { number },
	finish: Finish,
	lift: number
)
	local MOUTH = 0.785 / 0.66 -- metres of the flat part for each share of `BumperLine`
	local stops = {}
	for index = 0, 10 do
		stops[index + 1] = mouth[1] / MOUTH * index / 10
	end
	for _, extra in { 0.004, 0.02, 0.05 } do
		table.insert(stops, mouth[1] / MOUTH + extra)
	end
	local from = stops[#stops]
	for index = 1, 26 do
		table.insert(stops, from + (1 - from) * index / 26)
	end
	local function Point(row: number, column: number): vector
		local point = section[row]
		local at, out = BumperLine(centre, side, wrap, stops[column], point[1] < -0.05)
		local raised = lift * Shape.Smooth(0.44, 0.62, at.x) * math.max(0.46 - point[2], 0) / (0.46 - section[#section][2])
		return at + out * point[1] + create(0, point[2] + raised, 0)
	end
	local columns = #stops
	local low, high = 0, 0
	for index, point in section do
		if math.abs(point[2] - mouth[3]) < 1e-4 then
			high = index
		elseif math.abs(point[2] - mouth[2]) < 1e-4 then
			low = index
		end
	end
	local function Piece(firstRow: number, lastRow: number, firstColumn: number, lastColumn: number, edges: { Mesher.Edge }?)
		Mesher.Grid(
			paint,
			lastRow - firstRow + 1,
			lastColumn - firstColumn + 1,
			function(row, column)
				return Point(
					firstRow + math.round(row * (lastRow - firstRow)),
					firstColumn + math.round(column * (lastColumn - firstColumn))
				)
			end,
			finish,
			function(at)
				return create(at.x * 0.7, (at.y - 0.4) * 1.5, at.z * 0.35 + side * -0.4)
			end,
			false,
			edges
		)
	end
	local edge = 11
	Piece(1, high, 1, columns)
	Piece(low, #section, 1, columns)
	Piece(high, low, edge, columns)
	if lift > 0 then
		-- Edging along the lower edge, thick enough to be two pixels from the chase camera.
		local line = {}
		for column = 1, columns do
			line[column] = Point(#section - 1, column)
		end
		Mesher.Tube(paint, line, 0.016, 8, LIP)
	end
	-- The end is closed by a wall that runs in towards the wheel, or one would look into a shell.
	Mesher.Grid(paint, #section, 2, function(row, column)
		return Point(math.round(row * (#section - 1)) + 1, columns) - create(0.14 * column, 0, 0)
	end, finish, create(0, 0, side))
	-- The mouth's walls and its back, dark so that depth reads in flat light.
	local depth = mouth[4]
	local function Inner(row: number, column: number): vector
		return Point(row, column) + create(0, 0, side * depth)
	end
	for _, row in { high, low } do
		Mesher.Grid(paint, 2, edge, function(step, column)
			local at = math.round(column * (edge - 1)) + 1
			return if step == 0 then Point(row, at) else Inner(row, at)
		end, finish, create(0, if row == high then -1 else 1, 0))
	end
	Mesher.Grid(paint, 2, low - high + 1, function(step, column)
		local row = high + math.round(column * (low - high))
		return if step == 0 then Point(row, edge) else Inner(row, edge)
	end, finish, create(-1, 0, 0))
	Mesher.Grid(dark, 2, edge, function(step, column)
		return Inner(if step == 0 then high else low, math.round(column * (edge - 1)) + 1)
	end, DARK, create(0, 0, -side * -1) * -1)
end

-- Where the face of the nose stands at `x`, under the bonnet's lip.
local function NoseFace(x: number): number
	return -1.885 - 0.05 * (1 - (x / 0.68) ^ 2) + 0.028
end

local function SquareLamp(trim: Mesher, bright: Mesher, glass: Mesher, at: vector, right: vector, wide: number, high: number)
	local line = RoundBox(wide, high, 0.018, 4)
	local on = { [CHROME] = bright, [BULB] = bright, [LENS] = glass }
	Stack(
		trim,
		at,
		right,
		Y,
		line,
		{ { 1.1, -0.02 }, { 1.1, 0.004, RUBBER }, { 1.02, 0.008, RUBBER }, { 0.97, 0.002, BLACK }, { 0.95, -0.012, BLACK, false, true } }
	)
	Stack(trim, at, right, Y, line, {
		{ 0.95, -0.012 },
		{ 0.78, -0.05, CHROME, false, true },
		{ 0.36, -0.075, CHROME, false, true },
		{ 0, -0.08, CHROME, false, true },
	}, on)
	local out = normalize(cross(right, Y))
	Mesher.Lathe(bright, at - out * 0.075, out, { { 0.017, 0 }, { 0.017, 0.022 }, { 0.012, 0.03 }, { 0.0005, 0.032 } }, 10, BULB)
	Stack(glass, at, right, Y, line, { { 0.965, 0 }, { 0.5, 0.005, LENS }, { 0, 0.006, LENS } })
end

-- A round spot lamp: a shell, a rim, a dish, a bulb and a glass with a little dome.
local function SpotLamp(trim: Mesher, bright: Mesher, glass: Mesher, at: vector, out: vector, radius: number)
	Mesher.Lathe(trim, at, out, {
		{ 0.0005, -0.1 },
		{ radius * 0.4, -0.097 },
		{ radius * 0.72, -0.08 },
		{ radius * 0.94, -0.045 },
		{ radius, -0.012 },
		{ radius * 1.035, -0.01 },
		{ radius * 1.04, 0.006 },
		{ radius * 1.01, 0.012 },
		{ radius * 0.95, 0.011 },
		{ radius * 0.93, 0.002 },
	}, 28, { BLACK, BLACK, BLACK, BLACK, ALUMINIUM, ALUMINIUM, ALUMINIUM, ALUMINIUM, BLACK })
	Mesher.Lathe(
		bright,
		at,
		out * -1,
		{ { 0.001, 0.064 }, { radius * 0.4, 0.058 }, { radius * 0.68, 0.042 }, { radius * 0.86, 0.02 }, { radius * 0.93, 0 } },
		28,
		CHROME
	)
	-- The dish is seen from its hollow side.
	Mesher.Lathe(bright, at - out * 0.062, out, { { 0.012, 0 }, { 0.012, 0.03 }, { 0.008, 0.036 }, { 0.0005, 0.037 } }, 10, BULB)
	Mesher.Lathe(
		glass,
		at,
		out,
		{ { radius * 0.945, 0.004 }, { radius * 0.7, 0.01 }, { radius * 0.35, 0.013 }, { 0.0005, 0.014 } },
		28,
		LENS
	)
end

local function Nose(parts: Shell.Parts)
	local paint, trim, bright, glass = parts.Paint, parts.Trim, parts.Bright, parts.Glass
	-- The dark face the lamps sit in, from the bumper up under the bonnet.
	Mesher.Grid(trim, 3, 12, function(row, column)
		local x = 0.69 * column
		return create(x, 0.5 + 0.208 * row, NoseFace(x) + 0.105)
	end, BLACK, create(0, 0, -1))
	-- A thin painted lower lip closes the nose over the bumper.
	Mesher.Grid(paint, 5, 14, function(row, column)
		local x = 0.7 * column
		local profile = { { 0.03, 0.572 }, { 0.002, 0.572 }, { -0.002, 0.566 }, { 0, 0.55 }, { 0.002, 0.52 } }
		local point = profile[math.round(row * 4) + 1]
		return create(x, point[2], NoseFace(x) + point[1])
	end, PAINT, create(0, 0.5, -1))
	-- Slot grille between the lamps.
	for index = 0, 5 do
		local y = 0.588 + index * 0.021
		Mesher.Grid(trim, 5, 8, function(row, column)
			local x = 0.355 * column
			local profile = { { 0.03, 0.004 }, { 0.004, 0.0055 }, { 0, 0.0025 }, { 0.004, -0.002 }, { 0.03, -0.003 } }
			local point = profile[math.round(row * 4) + 1]
			return create(x, y + point[2], NoseFace(x) + point[1])
		end, BLACK, create(0, 0.5, -1))
	end
	for _, x in { 0.443, 0.588 } do
		local slope = 0.1 * x / 0.68 ^ 2
		SquareLamp(trim, bright, glass, create(x, 0.642, NoseFace(x) + 0.006), normalize(create(-1, 0, -slope)), 0.13, 0.112)
	end
	local section = {
		{ -0.1, 0.553 },
		{ -0.012, 0.55 },
		{ -0.003, 0.545 },
		{ 0, 0.535 },
		{ 0, 0.5 },
		{ -0.001, 0.452 },
		{ -0.005, 0.446 },
		{ -0.014, 0.44 },
		{ -0.016, 0.42 },
		{ -0.022, 0.36 },
		{ -0.03, 0.3 },
		{ -0.03, 0.285 },
		{ -0.012, 0.272 },
		{ -0.006, 0.264 },
		{ -0.008, 0.256 },
		{ -0.08, 0.25 },
	}
	Bumper(paint, trim, -2.02, 1, 0.235, section, { 0.46, 0.3, 0.42, 0.075 }, PAINT, 0)
	-- Mesh in the mouth.
	for index = 0, 4 do
		Mesher.Box(trim, create(0.22, 0.315 + index * 0.022, -1.952), X, Y, create(0.46, 0.005, 0.012), 0.001, BLACK)
	end
	for index = 0, 6 do
		Mesher.Box(trim, create(0.035 + index * 0.066, 0.36, -1.947), X, Y, create(0.005, 0.12, 0.01), 0.001, BLACK)
	end
	-- Rub strip in the bumper's face.
	Mesher.Grid(
		trim,
		5,
		24,
		function(row, column)
			local at, out = BumperLine(-2.02, 1, 0.235, column * 0.985)
			local profile = { { -0.002, 0.516 }, { 0.007, 0.512 }, { 0.009, 0.493 }, { 0.007, 0.474 }, { -0.002, 0.47 } }
			local point = profile[math.round(row * 4) + 1]
			return at + out * point[1] + create(0, point[2], 0)
		end,
		BLACK,
		function(at)
			return create(at.x, 0, -1)
		end
	)
	-- Spot lamps on their bar.
	Mesher.Tube(trim, {
		create(0, 0.578, -1.985),
		create(0.2, 0.578, -1.982),
		create(0.42, 0.578, -1.965),
		create(0.44, 0.56, -1.95),
		create(0.44, 0.52, -1.94),
	}, 0.011, 8, BLACK)
	for _, x in { 0.107, 0.305 } do
		SpotLamp(trim, bright, glass, create(x, 0.672, -2.012 + x * x * 0.12), normalize(create(x * 0.12, 0, -1)), 0.086)
		Mesher.Box(trim, create(x, 0.58, -1.985), X, Y, create(0.034, 0.014, 0.03), 0.003, BLACK)
	end
	-- Bonnet pins and their plates.
	for _, z in { -1.72 } do
		local at = Shape.Tub(z, 3 - 0.9 * 0.5 / 0.7)
		Mesher.Lathe(
			trim,
			create(at.x, at.y - 0.001, at.z),
			normalize(create(0.05, 1, -0.12)),
			{ { 0.021, 0 }, { 0.02, 0.0045 }, { 0.006, 0.005 }, { 0.005, 0.014 }, { 0.0005, 0.016 } },
			16,
			ALUMINIUM
		)
		Mesher.Tube(
			bright,
			{ create(at.x - 0.016, at.y + 0.009, at.z), create(at.x + 0.022, at.y + 0.009, at.z + 0.004) },
			0.0018,
			6,
			STEEL
		)
	end
	-- Outlets in the bonnet: a frame round slats that the shader draws, as real ones are finer than a pixel from the
	-- bonnet camera, which looks along them.
	local function OnBonnet(x: number, z: number): vector
		return Shape.Tub(z, Shape.TubAcross(z, x))
	end
	local centre = OnBonnet(0.42, -1.36)
	local rise = normalize(OnBonnet(0.42, -1.26) - OnBonnet(0.42, -1.46))
	local across = normalize(OnBonnet(0.5, -1.36) - OnBonnet(0.34, -1.36))
	local frame = RoundBox(0.176, 0.3, 0.02, 5)
	Stack(trim, centre, across, -rise, frame, {
		{ 1.06, -0.012 },
		{ 1.05, 0.011, Shell.Dull },
		{ 1.02, 0.014, Shell.Dull },
		{ 0.92, 0.014, Shell.Dull },
		{ 0.9, 0.009, Shell.Dull, false, true },
		{ 0, 0.009, SLATS },
	})
	-- Tow strap.
	Mesher.Grid(trim, 2, 14, function(row, column)
		local t = column * PI
		return create(0.52 + (row - 0.5) * 0.028, 0.3 - 0.052 * math.sin(t) - 0.012 * column, -2.005 - 0.028 * math.sin(t) + 0.014 * column)
	end, STRAP, create(0, 0, -1))
	Mesher.Grid(trim, 2, 14, function(row, column)
		local t = column * PI
		return create(
			0.52 + (row - 0.5) * 0.028,
			0.303 - 0.049 * math.sin(t) - 0.012 * column,
			-2.002 - 0.025 * math.sin(t) + 0.014 * column
		)
	end, STRAP, create(0, 0, 1))
end

local function Tail(parts: Shell.Parts)
	local paint, trim = parts.Paint, parts.Trim
	-- Tailgate below the glass: the deck's lip rolls over into the panel that runs down to the bumper.
	local side, deck = Shell.DeckSide + 0.006, Shell.DeckEnd
	local roll = { { 0, 0 }, { -0.034, 0 }, { -0.016, -0.004 }, { -0.005, -0.012 }, { 0.001, -0.026 }, { 0.003, -0.05 } }
	local function Lip(step: number, across: number): vector
		local top = Shape.Tub(deck, 3 - (3 - side) * across)
		if step == 1 then
			return top
		elseif step <= #roll then
			local wider = top.x * (1 + 0.05 * (step - 1) / #roll)
			-- Round wide in the middle, where the lid is highest, and tighter to the corners.
			return create(wider, top.y + roll[step][2] * (top.y - 0.889) / 0.05, TailFace(wider) + roll[step][1])
		end
		local last = ({ { 0.002, 0.887 }, { -0.004, 0.881 }, { -0.016, 0.879 } })[step - #roll]
		return create(top.x * 1.055, last[2], TailFace(top.x) + last[1])
	end
	local lipSteps = #roll + 3
	Mesher.Grid(paint, lipSteps, 18, function(row, column)
		return Lip(math.round(row * (lipSteps - 1)) + 1, column)
	end, PAINT, create(0, 0.5, 1), false, { { Side = "End" } })
	-- What joins the lip's end to the wing's corner, just behind both, so that the joint is a fold and not a hole.
	local deckEdge = Shape.Tub(deck, Shell.DeckSide).x
	Mesher.Grid(paint, 3, lipSteps, function(row, column)
		local step = math.round(column * (lipSteps - 1)) + 1
		local lip = Lip(step, 1) - create(0.004, 0, 0.004)
		local wing: vector
		local stop = Shape.TubAcross(Shape.TailEnd, deckEdge)
		if step <= 3 then
			local z = deck + (Shape.TailEnd - deck) * (step - 1) / 2
			wing = Shape.Tub(z, Shape.TubAcross(z, deckEdge))
		elseif step <= 6 then
			wing = Shape.Tub(Shape.TailEnd, stop + (1 - stop) * (step - 3) / 3)
		else
			local top = Shape.Tub(Shape.TailEnd, 1).y
			wing = Shape.Tub(Shape.TailEnd, Shape.TubUp(Shape.TailEnd, top + (0.875 - top) * (step - 6) / (lipSteps - 6)))
		end
		return lip + (wing + create(0.004, -0.002, -0.003) - lip) * row
	end, PAINT, create(0, 0.3, 1))
	-- The pale panel from lamp to lamp, sunk a little behind the lip, with a dark joint round it. It is what a driver
	-- behind reads the car by, so it carries the name.
	Mesher.Grid(trim, 2, 14, function(row, column)
		local x = 0.402 * column
		return create(x, 0.882 - 0.17 * row, TailFace(x) - 0.028)
	end, BLACK, create(0, 0, 1))
	Mesher.Grid(paint, 10, 16, function(row, column)
		local x = 0.391 * column
		local line = {
			{ 0.875, -0.024 },
			{ 0.873, -0.012 },
			{ 0.866, -0.008 },
			{ 0.84, -0.008 },
			{ 0.815, -0.008 },
			{ 0.78, -0.008 },
			{ 0.755, -0.008 },
			{ 0.729, -0.008 },
			{ 0.722, -0.012 },
			{ 0.72, -0.024 },
		}
		local point = line[math.round(row * 9) + 1]
		return create(x, point[1], TailFace(x) + Shell.PanelBow(point[1]) + point[2])
	end, { Colour = Color3.new(0.74, 0.735, 0.71), Kind = 13, Roughness = 0.14, Mud = 0.8 }, create(0, 0, 1))
	local lower = {
		{ -0.016, 0.716 },
		{ -0.004, 0.714 },
		{ 0.002, 0.708 },
		{ 0.004, 0.68 },
		{ 0.001, 0.62 },
		{ -0.002, 0.58 },
		{ -0.008, 0.54 },
		{ -0.018, 0.5 },
	}
	Mesher.Grid(paint, #lower, 18, function(row, column)
		local x = 0.684 * column
		local point = lower[math.round(row * (#lower - 1)) + 1]
		return create(x, point[2], TailFace(x) + point[1])
	end, PAINT, create(0, 0.1, 1), false, { { Side = "End" } })
	-- Lamps: red over the outer two thirds, amber and white inside, with ribs between.
	local cells = { { 0.683, 0.575, STOP }, { 0.571, 0.5, TAIL }, { 0.496, 0.452, AMBER }, { 0.448, 0.402, REVERSE } }
	for _, cell in cells do
		local wide = cell[1] :: number - cell[2] :: number
		local x = (cell[1] :: number + cell[2] :: number) / 2
		local slope = -2 * Shell.TailBow * x / 0.68 ^ 2
		Mesher.Box(
			parts.Bright,
			create(x, 0.797, TailFace(x) - 0.011),
			normalize(create(1, 0, slope)),
			Y,
			create(wide, 0.148, 0.03),
			0.006,
			cell[3] :: Finish
		)
	end
	Mesher.Box(
		trim,
		create(0.542, 0.797, TailFace(0.542) - 0.022),
		normalize(create(1, 0, -2 * Shell.TailBow * 0.542 / 0.68 ^ 2)),
		Y,
		create(0.3, 0.166, 0.03),
		0.004,
		RUBBER
	)

	local section = {
		{ -0.09, 0.545 },
		{ -0.012, 0.543 },
		{ -0.003, 0.537 },
		{ 0, 0.525 },
		{ 0, 0.47 },
		{ -0.002, 0.43 },
		{ -0.012, 0.42 },
		{ -0.02, 0.4 },
		{ -0.026, 0.36 },
		{ -0.03, 0.345 },
		{ -0.04, 0.332 },
		{ -0.1, 0.328 },
	}
	Bumper(paint, trim, 2.085, -1, 0.28, section, { 0.2, 0.36, 0.4, 0.02 }, PAINT, 0.125)
	Mesher.Grid(
		trim,
		5,
		24,
		function(row, column)
			local at, out = BumperLine(2.085, -1, 0.28, column * 0.985)
			local strip = { { -0.002, 0.508 }, { 0.007, 0.504 }, { 0.009, 0.485 }, { 0.007, 0.466 }, { -0.002, 0.462 } }
			local point = strip[math.round(row * 4) + 1]
			return at + out * point[1] + create(0, point[2], 0)
		end,
		BLACK,
		function(at)
			return create(at.x, 0, 1)
		end
	)
end

-- The wing over the rear window, carried on two fins, and the scoop on the roof.
local function Roof(parts: Shell.Parts)
	local paint, trim = parts.Paint, parts.Trim
	-- An aerofoil from its nose over the top to its tail and back below.
	local foil: { { number } } = {}
	for index = 0, 9 do
		local t = (1 - math.cos(index / 9 * PI)) / 2
		table.insert(foil, { t, 0.105 * math.sqrt(t) - 0.02 * t - 0.082 * t * t })
	end
	for index = 1, 9 do
		local t = 1 - (1 - math.cos(index / 9 * PI)) / 2
		table.insert(foil, { t, -0.05 * math.sqrt(t) + 0.05 * t * t })
	end
	local half = 0.56
	Mesher.Grid(
		paint,
		#foil,
		14,
		function(row: number, column: number): vector
			local point = foil[math.round(row * (#foil - 1)) + 1]
			local x = half * column
			local drop = 0.045 * column ^ 2.5
			local chord = 0.215 - 0.03 * column ^ 4
			return create(x, 1.418 - drop + (point[2] + 0.09 * point[1]) * chord, 1.41 + 0.05 * column ^ 2 + point[1] * chord)
		end,
		PAINT,
		function(at)
			return create(0, at.y - 1.42 + 0.045 * (at.x / half) ^ 2.5 - 0.002, 0.002)
		end
	)
	-- End plate and a fin down to the roof.
	Mesher.Slab(paint, create(half + 0.004, 1.377, 1.56), create(0, 0, 1), Y, {
		{ -0.12, 0.022 },
		{ -0.125, -0.02 },
		{ -0.06, -0.075 },
		{ 0.09, -0.07 },
		{ 0.118, 0.03 },
	}, 0.01, 0.003, PAINT)
	Mesher.Slab(
		trim,
		create(0.3, 1.385, 1.46),
		create(0, 0, 1),
		Y,
		{ { -0.05, -0.04 }, { 0.05, -0.05 }, { 0.09, 0.034 }, { 0.0, 0.034 } },
		0.012,
		0.003,
		BLACK
	)

	-- Scoop: a low box that opens forwards and dies into the roof behind.
	local function Over(z: number, x: number): number
		return Shape.Roof(x, z).y
	end
	local wide = 0.155
	Mesher.Grid(paint, 12, 13, function(row, column)
		local z = 0.16 + 0.42 * row
		local high = 0.118 * (1 - Shape.Smooth(0.25, 1, row)) * (0.93 + 0.07 * math.sin(row * 3))
		local angle = column * PI / 2
		local n = 2 / 4.5
		local x = (wide + 0.03 * row) * math.sin(angle) ^ n
		local y = math.cos(angle) ^ n
		return create(x, Over(z, x) - 0.003 + (high + 0.003) * y, z)
	end, PAINT, create(0.4, 1, 0.2), false, { { Side = "First", Depth = 0.03 } })
	Mesher.Grid(trim, 3, 7, function(row, column)
		local x = (wide - 0.01) * column
		return create(x, Over(0.2, x) + 0.106 * row * (1 - column ^ 4.5) ^ (1 / 4.5), 0.205)
	end, DARK, create(0, 0, -1))
	Mesher.Box(trim, create(0, 1.43, 0.18), X, Y, create(0.24, 0.006, 0.03), 0.002, BLACK)
end

local function Sides(parts: Shell.Parts)
	local paint, trim, bright = parts.Paint, parts.Trim, parts.Bright
	-- Mirror on the door, or on the wing just before the pillar.
	local at = if DOOR_MIRRORS then create(0.858, 1.005, -0.47) else create(0.845, 0.985, -0.8)
	Mesher.Grid(
		paint,
		11,
		25,
		function(row, column)
			local angle = column * 2 * PI
			local n = 2 / 3.2
			local c, s = math.cos(angle), math.sin(angle)
			local size = math.sqrt(math.max(0, 1 - (1 - row * row) ^ 2.6))
			local x = math.sign(c) * math.abs(c) ^ n * 0.088 * size
			local y = math.sign(s) * math.abs(s) ^ n * 0.058 * size
			return at + create(x, y, -0.085 + 0.1 * row * row)
		end,
		if DULL_MIRRORS then BLACK else PAINT,
		function(vertex)
			local off = vertex - at
			return create(off.x, off.y * 1.6, off.z - 0.015)
		end,
		true
	)
	-- Its frame reaches back over the housing, or light shows between the two from the seats.
	Stack(
		bright,
		at + create(0, 0, 0.012),
		create(1, 0, 0),
		Y,
		RoundBox(0.168, 0.108, 0.03, 4),
		{ { 1.07, -0.012 }, { 1.07, 0.002, BLACK }, { 0.96, 0.004, BLACK }, { 0.94, -0.004, BLACK, false, true }, { 0, -0.004, MIRROR } },
		{ [BLACK] = trim }
	)
	-- Its foot leans out from the shoulder below and narrows on the way up.
	local low = Shape.TubSide(-0.51, 0.88) - 0.012
	local root: vector = if DOOR_MIRRORS then create(low, 0.88, -0.51) else create(0.75, 0.858, -0.815)
	local tip: vector = if DOOR_MIRRORS then create(0.815, 0.972, -0.51) else create(0.808, 0.957, -0.84)
	local function Axis(row: number): vector
		return root + (tip - root) * row
	end
	Mesher.Grid(
		trim,
		5,
		20,
		function(row, column)
			local angle = column * 2 * PI
			local c, s = math.cos(angle), math.sin(angle)
			local long = 0.032 + 0.03 * (1 - row) ^ 2
			return Axis(row) + create(0.016 * math.sign(s) * math.abs(s) ^ 0.7, 0, long * math.sign(c) * math.abs(c) ^ 0.7)
		end,
		BLACK,
		function(vertex)
			local off = vertex - Axis(math.clamp((vertex.y - root.y) / (tip.y - root.y), 0, 1))
			return create(off.x * 2, 0, off.z)
		end,
		true
	)

	-- Door handle in a hollow on the fold.
	local handle = create(Shape.TubSide(0.41, 0.755), 0.755, 0.41)
	local lean = normalize(create(-0.17, 1, 0))
	Stack(
		trim,
		handle,
		create(0, 0, -1),
		lean,
		RoundBox(0.13, 0.044, 0.012, 4),
		{ { 1.03, -0.002 }, { 1, 0.006, BLACK }, { 0.94, 0.006, BLACK }, { 0.86, 0.003, BLACK, false, true }, { 0, 0.003, DARK } }
	)
	Mesher.Box(trim, handle + create(0.006, 0.006, 0), create(0, 0, -1), lean, create(0.112, 0.02, 0.012), 0.004, BLACK)
	Mesher.Lathe(
		bright,
		create(Shape.TubSide(0.41, 0.715), 0.715, 0.41),
		X,
		{ { 0.01, 0 }, { 0.01, 0.004 }, { 0.0005, 0.0045 } },
		14,
		STEEL
	)
	-- Turn lamp behind the front wheel.
	local blink = create(Shape.TubSide(-0.735, 0.752), 0.752, -0.74)
	Mesher.Box(bright, blink, create(0, 0, -1), lean, create(0.045, 0.02, 0.012), 0.004, BLINK)

	-- Flaps behind the wheels, hung from the blisters. The rear ones are short, or they would hide the tyres from behind.
	for z, hung in { [Shape.Front + 0.42] = { 0.34, 0.255 }, [Shape.Rear + 0.42] = { 0.42, 0.11 } } do
		local high, long = hung[1], hung[2]
		Mesher.Grid(trim, 2, 7, function(row, column)
			return create(0.66 + 0.225 * row, high - long * column, z + 0.085 * long * column + 0.012 * math.sin(column * 3) * (row - 0.3))
		end, FLAP, create(0, 0, 1))
		Mesher.Grid(trim, 2, 7, function(row, column)
			return create(
				0.66 + 0.225 * row,
				high - long * column,
				z - 0.004 + 0.085 * long * column + 0.012 * math.sin(column * 3) * (row - 0.3)
			)
		end, FLAP, create(0, 0, -1))
	end
end

local function Below(parts: Shell.Parts)
	local trim = parts.Trim
	-- Floor, with the guard under the engine rising to the nose.
	local floor =
		{ { -1.96, 0.27 }, { -1.72, 0.2 }, { -1.05, 0.172 }, { -0.75, 0.185 }, { 0.75, 0.19 }, { 1.0, 0.2 }, { 1.7, 0.26 }, { 1.95, 0.3 } }
	Mesher.Grid(trim, 5, #floor, function(row, column)
		local point = floor[math.round(column * (#floor - 1)) + 1]
		local wheel = point[1] < -0.8 or point[1] > 0.8
		local wide = if wheel then 0.47 else 0.76
		local round = row ^ 6 * 0.05
		return create(wide * row, point[2] + round, point[1])
	end, UNDER, create(0, -1, 0))
	-- Seen from the cabin: the floor's other face, and the wall to the engine.
	Mesher.Grid(trim, 2, 2, function(row, column)
		return create(0.76 * row, 0.196, -0.86 + 1.74 * column)
	end, DARK, create(0, 1, 0))
	Mesher.Grid(trim, 9, 3, function(row, column)
		local x = 0.74 * row
		local base = Shape.Windscreen(x / 0.7, 0)
		return create(x, 0.19 + (base.y - 0.198) * column, base.z + 0.03)
	end, DARK, create(0, 0, 1))
	for _, z in { Shape.Front, Shape.Rear } do
		-- Arms and a shaft out to the hub, a spring leg above.
		Mesher.Tube(trim, { create(0.3, 0.24, z - 0.17), create(0.64, 0.235, z - 0.01) }, 0.018, 8, UNDER)
		Mesher.Tube(trim, { create(0.3, 0.24, z + 0.17), create(0.64, 0.235, z + 0.01) }, 0.018, 8, UNDER)
		Mesher.Tube(trim, { create(0.2, 0.32, z), create(0.66, 0.315, z) }, 0.015, 8, STEEL)
		Mesher.Tube(trim, { create(0.6, 0.3, z), create(0.535, 0.69, z) }, 0.026, 10, UNDER)
		local coil = {}
		for index = 0, 60 do
			local t = index / 60
			local angle = t * 5.5 * 2 * PI
			coil[index + 1] = create(0.575 - 0.045 * t + 0.052 * math.cos(angle), 0.44 + 0.22 * t, z + 0.052 * math.sin(angle))
		end
		Mesher.Tube(trim, coil, 0.007, 6, ALUMINIUM)
	end
end

-- What only one side has.
-- The aerial's rod stands along Y from its foot on the roof. It is a part of its own, for it is drawn thicker the further off
-- the eye is, and must not stand higher over the road than the box which the camera's smear leaves alone.
Fittings.AerialRadius = 0.0036
function Fittings.Aerial(): (Mesher.Mesher, vector, vector)
	local mesh = Mesher.new()
	local radius, long = Fittings.AerialRadius, 0.36
	Mesher.Lathe(mesh, vector.zero, Y, { { radius, 0 }, { radius * 0.8, long }, { 0.0002, long + 0.001 } }, 8, {
		Colour = Shell.Rubber.Colour,
		Kind = 18,
		Roughness = 0.7,
		Mud = 0,
	})
	return mesh, Shape.Roof(-0.3, 0.85), normalize(create(0, 0.29, 0.2))
end

local function Single(parts: Shell.Parts)
	local trim, bright = parts.Trim, parts.Bright
	-- Exhaust: a pipe along the tunnel to a box and a wide tip at the rear left. The tip comes out from right under the bumper's
	-- edge, so that from the chase view it is seen to be joined. Its end is burnt black. A pale ring there would draw the eye
	-- before the whole car.
	Mesher.Tube(trim, {
		create(-0.08, 0.17, -0.9),
		create(-0.1, 0.165, 0.2),
		create(-0.14, 0.19, 1.0),
		create(-0.3, 0.25, 1.45),
		create(-0.43, 0.27, 1.75),
	}, 0.032, 10, UNDER)
	Mesher.Tube(trim, { create(-0.43, 0.285, 1.62), create(-0.45, 0.292, 1.84) }, 0.055, 14, PIPE)
	local tip = create(-0.455, 0.292, 1.83)
	local out = normalize(create(0, 0.02, 1))
	Mesher.Lathe(
		bright,
		tip,
		out,
		-- A sleeve, the pipe in it, a rolled lip and the bore.
		{
			{ 0.047, 0 },
			{ 0.047, 0.05 },
			{ 0.041, 0.055 },
			{ 0.041, 0.235 },
			{ 0.046, 0.242 },
			{ 0.046, 0.25 },
			{ 0.041, 0.254 },
			{ 0.035, 0.249 },
			{ 0.034, 0.12 },
			{ 0.0005, 0.12 },
		},
		20,
		{ BURNT, BURNT, BURNT, SOOT, SOOT, SOOT, SOOT, DARK, DARK }
	)
	-- Only the top of its lip catches the sky.
	local rim = {}
	for index = 0, 8 do
		local angle = (index / 8 - 0.5) * 1.5
		rim[index + 1] = tip + out * 0.247 + create(math.sin(angle) * 0.0445, math.cos(angle) * 0.0445, 0)
	end
	Mesher.Tube(bright, rim, function(t: number): number
		return 0.004 * math.sin(math.clamp(t, 0.02, 0.98) * PI)
	end, 6, BURNT)
	-- Aerial.
	local root = Shape.Roof(-0.3, 0.85)
	Mesher.Lathe(trim, root, Y, { { 0.016, -0.004 }, { 0.013, 0.01 }, { 0.004, 0.016 }, { 0.0005, 0.017 } }, 10, RUBBER)
	-- Number plate at the back, and the fuel cap on the right.
	Mesher.Box(
		parts.Paint,
		create(0, 0.634, TailFace(0) + 0.004),
		create(1, 0, 0),
		Y,
		create(0.38, 0.126, 0.006),
		0.002,
		{ Colour = Color3.new(0.72, 0.71, 0.66), Kind = 9, Roughness = 0.35, Mud = 0.75 }
	)
	local cap = create(Shape.TubSide(0.63, 0.8), 0.8, 0.63)
	Mesher.Lathe(
		bright,
		cap,
		normalize(create(1, 0.17, 0)),
		{ { 0.048, -0.002 }, { 0.048, 0.006 }, { 0.044, 0.009 }, { 0.036, 0.0095 }, { 0.034, 0.006 }, { 0.0005, 0.006 } },
		24,
		CAP
	)
	-- Wiper on the rear window.
	local pivot = Shape.RearScreen(0, -0.02)
	local lift = normalize(create(0, 0.7, 0.7)) * 0.018
	Mesher.Tube(trim, { pivot + lift, Shape.RearScreen(-0.3, 0.2) + lift, Shape.RearScreen(-0.62, 0.28) + lift }, 0.008, 6, Shell.Dull)
end

function Fittings.Build(parts: Shell.Parts)
	local marks: { [string]: { number } } = {}
	for name, part in parts do
		marks[name] = { #part.Positions, #part.Triangles }
	end
	Nose(parts)
	Tail(parts)
	Roof(parts)
	Sides(parts)
	Below(parts)
	for name, part in parts do
		Mesher.Mirror(part, marks[name][1], marks[name][2])
	end
	Single(parts)
end

return Fittings
