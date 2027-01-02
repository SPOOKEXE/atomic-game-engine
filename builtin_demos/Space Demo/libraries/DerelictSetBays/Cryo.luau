--!strict
-- Shot 9: the cryo bay. Two rows of tilted pods, iced over, with a warm door at the end.
--
-- The room is 40 m along X from the avionics wall and runs along -Z. A pod's own space has its
-- foot in the middle of the floor line under its front, +Z out of its glass and Y up, before it
-- leans back.
local Frost = require(script.Parent.Frost)
local Kit = require(script.Parent.Parent.DerelictKit)
local Mesh = require(script.Parent.Parent.DerelictKit.Mesh)

type Batch = Kit.Batch
local v = Vector3.new
local rad = math.rad

local Cryo = {}

-- The middle of the aisle, in set space.
local X = 40
Cryo.X = X
local FIRST, LAST = 3.2, -8.8
Cryo.Door = Vector3.new(X, 1.2, LAST)
local HALF, CEILING = 2.75, 2.95
-- Where the front of a pod's foot stands from the middle of the aisle, and how it stands there.
local FOOT, LEAN, YAW = 1.28, 17, 20
local APART, PODS = 1.42, 6
local FIRST_POD = 0.9
-- The pod: its box, and the opening in its front.
local WIDE, TALL, DEEP = 1.06, 2.14, 0.62
local OPEN_WIDE, OPEN_TALL, OPEN_MIDDLE, CORNER = 0.76, 1.7, 1.17, 0.2
-- On the left, second from the camera, stands the open one. In some of the others nobody lies either:
-- side and number together.
local EMPTY = 2
local VACANT = { [-5] = true, [1] = true, [6] = true }

local DOOR_WIDE, DOOR_TALL = 1.42, 2.12

-- The frame of pod `index`, 1 the nearest, on a side: -1 left, 1 right.
function Cryo.Pod(side: number, index: number): CFrame
	local z = FIRST_POD - (index - 1) * APART + (if side > 0 then 0.35 else 0)
	return CFrame.new(X + side * FOOT, 0, z) * CFrame.Angles(0, -side * (math.pi / 2 - rad(YAW)), 0) * CFrame.Angles(-rad(LEAN), 0, 0)
end

-- The metres from seam to seam of the bedding. Its texture coordinates count cushions, and the surface
-- of `Frost.Bedding` draws a seam at every whole number.
local CUSHION = 0.14

-- How far a cushion stands out at a place counted in cushions, 0 in its seams and 1 in its middle.
local function puffed(across: number, along: number): number
	return math.abs(math.sin(across * math.pi) * math.sin(along * math.pi)) ^ 0.5
end

-- The quilted bed in a pod, as one bent sheet: a bolster round the rim, square cushions in the middle
-- and a pillow at the head. The normals leave the cushions out: the surface bends them for every pixel,
-- where a mesh this coarse would make lumps of them.
local function padding(batch: Batch)
	-- Six quads to a cushion, so every seam lies on a row of corners.
	local ACROSS, ALONG, EACH = 6, 12, 6
	local COLUMNS, ROWS = ACROSS * EACH, ALONG * EACH
	local bag = Mesh.Bag(batch, "Quilt")
	local w, h = OPEN_WIDE + 0.02, OPEN_TALL + 0.02
	-- The height without the cushions, how much of a cushion stands on it, and how dark it lies.
	local function high(x: number, y: number): (number, number, number)
		local rim = math.min(w / 2 - math.abs(x), h / 2 - math.abs(y))
		local roll = w / ACROSS
		if rim < roll then
			local across = (rim / roll) * 2 - 1
			return 0.02 + 0.05 * math.max(1 - across ^ 4, 0) ^ 0.6, 0.012, 0.6 * across ^ 6
		end
		local px, py = x / 0.23, (y - h / 2 + 0.3) / 0.13
		local pillow = 0.1 * math.max(1 - px ^ 4 - py ^ 4, 0) ^ 0.5
		return pillow, if pillow > 0 then 0 else 0.026, 0.35 * math.max(1 - (rim - roll) / 0.05, 0)
	end
	local first = bag.VertexCount
	local floor = -0.3
	for row = 0, ROWS do
		for column = 0, COLUMNS do
			local x, y = (column / COLUMNS - 0.5) * w, (row / ROWS - 0.5) * h
			local here, cushion, dark = high(x, y)
			local e = 0.006
			local normal = v((high(x - e, y)) - (high(x + e, y)), (high(x, y - e)) - (high(x, y + e)), 2 * e).Unit
			local at = batch.Frame:PointToWorldSpace(v(x, OPEN_MIDDLE + y, floor + here + cushion * puffed(column / EACH, row / EACH)))
			Mesh.Vertex(bag, at, batch.Frame:VectorToWorldSpace(normal), column / EACH, row / EACH, batch.Seed, 0, dark)
		end
	end
	for row = 0, ROWS - 1 do
		for column = 0, COLUMNS - 1 do
			local a = first + row * (COLUMNS + 1) + column
			local d = a + COLUMNS + 1
			Mesh.Quad(bag, a, a + 1, d + 1, d)
		end
	end
	-- The tub's sides are lined with it as well, round at the corners like the glass, so nothing of the
	-- shell shows. Here the seams make diamonds, for squares on a wall look like masonry.
	-- It lies just within the walls of the shell, seams and all.
	local r = CORNER
	local up, over, bend = OPEN_TALL / 2 - 0.005 - r, OPEN_WIDE / 2 - 0.005 - r, r * math.pi / 2
	local total = 4 * (up + over + bend)
	local DIAMONDS, STEPS, RINGS = 24, 3, 2
	local quarter = total / 4
	-- The place on the outline `s` metres along it, from the middle of the right side up, and the way out.
	local function outline(s: number): (Vector3, Vector3)
		s %= total
		local mirrorX, mirrorY = 1, 1
		if s > 2 * quarter then
			s, mirrorY = total - s, -1
		end
		if s > quarter then
			s, mirrorX = 2 * quarter - s, -1
		end
		local x, y, angle = over + r, s, 0
		if s > up + bend then
			x, y, angle = quarter - s, up + r, math.pi / 2
		elseif s > up then
			angle = (s - up) / r
			x, y = over + r * math.cos(angle), up + r * math.sin(angle)
		end
		return v(x * mirrorX, y * mirrorY, 0), v(math.cos(angle) * mirrorX, math.sin(angle) * mirrorY, 0)
	end
	local tube = bag.VertexCount
	for column = 0, DIAMONDS * STEPS do
		for ring = 0, RINGS do
			local part, along = ring / RINGS, column / STEPS
			local on, out = outline(along / DIAMONDS * total)
			-- Its seams run aslant, so a cushion is counted along both, and 1.55 makes it as
			-- wide as it is long. The mesh stays flat, for its edges do not follow the seams and would
			-- make them jagged.
			local rising, falling = along + part * 1.55, along - part * 1.55
			local at = on + v(0, OPEN_MIDDLE, -0.012 + (floor + 0.012) * part)
			-- It lies darker the deeper it goes.
			Mesh.Vertex(bag, batch.Frame:PointToWorldSpace(at), batch.Frame:VectorToWorldSpace(-out), rising, falling, batch.Seed, 0, 0.2 * part * part)
		end
	end
	for column = 0, DIAMONDS * STEPS - 1 do
		for ring = 0, RINGS - 1 do
			local a = tube + column * (RINGS + 1) + ring
			Mesh.Quad(bag, a + 1, a, a + RINGS + 1, a + RINGS + 2)
		end
	end
end

-- Two leads with plugs lie on the empty bed as they were left.
local function leads(batch: Batch)
	local Shape = Kit.Shape
	for hand = -1, 1, 2 do
		Kit.Piece(batch)
		local x = hand * 0.13
		Shape.Pipe(batch, "Rubber", {
			v(x, OPEN_MIDDLE + 0.5, -0.25), v(x + hand * 0.05, OPEN_MIDDLE + 0.3, -0.235), v(x - hand * 0.05, OPEN_MIDDLE + 0.05, -0.235),
			v(x + hand * 0.07, OPEN_MIDDLE - 0.18, -0.235), v(x + hand * 0.02, OPEN_MIDDLE - 0.36, -0.23),
		}, 0.0085, { Bend = 0.06, Sides = 8 })
		Shape.Cylinder(batch, "Metal", CFrame.new(x + hand * 0.012, OPEN_MIDDLE - 0.4, -0.23) * CFrame.Angles(0, 0, -hand * 0.16), 0.016, 0.07)
		Shape.Cylinder(batch, "Metal", CFrame.new(x, OPEN_MIDDLE + 0.52, -0.25), 0.02, 0.05)
	end
end

-- Body, frame, foot and console of a pod, round its own origin.
local function body(batch: Batch)
	local Shape = Kit.Shape
	Kit.Piece(batch)
	-- Behind the opening the shell is a tub, so the bed lies in the pod and not on it.
	local side = (WIDE - OPEN_WIDE) / 2
	for hand = -1, 1, 2 do
		Shape.Box(batch, "White", CFrame.new(hand * (WIDE - side) / 2, TALL / 2 + 0.1, -DEEP / 2), v(side, TALL, DEEP), 0.03)
	end
	local top = TALL + 0.1 - (OPEN_MIDDLE + OPEN_TALL / 2)
	Shape.Box(batch, "White", CFrame.new(0, TALL + 0.1 - top / 2, -DEEP / 2), v(OPEN_WIDE + 0.02, top, DEEP - 0.01), 0.025)
	local low = OPEN_MIDDLE - OPEN_TALL / 2 - 0.1
	Shape.Box(batch, "White", CFrame.new(0, 0.1 + low / 2, -DEEP / 2), v(OPEN_WIDE + 0.02, low, DEEP - 0.01), 0.025)
	Shape.Box(batch, "Black", CFrame.new(0, OPEN_MIDDLE, -0.45), v(OPEN_WIDE + 0.1, OPEN_TALL + 0.1, 0.24), 0.02)
	Shape.Doorway(batch, CFrame.new(0, OPEN_MIDDLE, 0.005), OPEN_WIDE, OPEN_TALL, { Corner = CORNER, Frame = 0.075, Depth = 0.07, Surface = "Aluminium", Bolts = 0.21 })

	-- Seams and small plates on the shell's face.
	local face = Shape.FlatPatch(CFrame.new(0, TALL / 2 + 0.1, 0), WIDE, TALL)
	local strip = Kit.Greeble.Part(face, WIDE - 0.13, 0.12, WIDE - 0.012, TALL - 0.06)
	for index, tall in { 0.34, 0.2, 0.5, 0.16, 0.42 } do
		local from = ({ 0, 0.36, 0.58, 1.1, 1.28 })[index]
		Kit.Piece(batch)
		Shape.Plate(batch, if index == 2 then "Metal" else "White", strip, 0.006, from, strip.Width - 0.004, from + tall, 0.008)
		Shape.Screw(batch, "Metal", strip.At(0.022, from + 0.02, 0.008), 0.006)
		Shape.Screw(batch, "Metal", strip.At(strip.Width - 0.022, from + tall - 0.02, 0.008), 0.006)
	end
	-- The pod's own small readout, at eye height on its frame.
	Shape.Plate(batch, "Black", strip, 0.012, 1.34, strip.Width - 0.012, 1.56, 0.02, 0.006)
	local readout = Kit.Greeble.Part(strip, 0.012, 1.34, strip.Width - 0.012, 1.56, 0.0205)
	local across = readout.Width / 2
	Kit.Mark.Text(batch, readout, across, 0.18, "CRYO", { Height = 0.014, Ink = "LampGreen" })
	Kit.Mark.Text(batch, readout, across, 0.142, "02.8", { Height = 0.024, Ink = "LampGreen", Weight = 0.17 })
	for bar = 0, 5 do
		Kit.Mark.Band(batch, "LampGreen", readout, 0.013 + bar * 0.012, 0.075, 0.02 + bar * 0.012, 0.09 + 0.018 * math.abs(math.sin(bar * 2.1)))
	end
	Kit.Mark.Band(batch, "LampGreen", readout, 0.013, 0.045, 0.06, 0.049)
	Kit.Greeble.Vent(batch, "Black", Kit.Greeble.Part(strip, 0.02, 1.13, strip.Width - 0.02, 1.23), 0.012)

	-- Foot: a wider block with a cold light under its lip.
	Shape.Box(batch, "White", CFrame.new(0, 0.12, -0.16) * CFrame.Angles(rad(LEAN), 0, 0), v(WIDE + 0.06, 0.3, 0.72), 0.05)
	local toe = Shape.FlatPatch(CFrame.new(0, 0.13, 0.2) * CFrame.Angles(rad(LEAN), 0, 0), WIDE, 0.24)
	Shape.Plate(batch, "Black", toe, 0.1, 0.05, WIDE - 0.1, 0.19, 0.012)
	Kit.Greeble.Lamp(batch, "LampCold", toe, 0.3, 0.075, WIDE - 0.3, 0.125, 0.02)
	for dot = 0, 2 do
		Kit.Greeble.Lamp(batch, "LampAmber", toe, 0.13 + dot * 0.045, 0.085, 0.16 + dot * 0.045, 0.108, 0.018)
	end
	-- A head piece with its strip of light.
	Shape.Box(batch, "Metal", CFrame.new(0, TALL + 0.13, -0.18), v(WIDE * 0.7, 0.09, 0.34), 0.02)
	local brow = Shape.FlatPatch(CFrame.new(0, TALL + 0.125, 0), WIDE * 0.7, 0.08)
	Kit.Greeble.Lamp(batch, "LampCold", brow, 0.16, 0.022, WIDE * 0.7 - 0.16, 0.056, 0.016)
	-- Hoses out of the head into the ceiling.
	for hose = -1, 1 do
		Kit.Piece(batch)
		local x = hose * 0.17
		Shape.Pipe(batch, if hose == 0 then "Aluminium" else "Rubber", { v(x, TALL + 0.05, -0.36), v(x, TALL + 0.42, -0.4), v(x * 1.6, TALL + 0.6, -0.05), v(x * 1.6, TALL + 1.1, 0.12) }, if hose == 0 then 0.045 else 0.028, { Bend = 0.14, Flanges = 0.16 })
	end
end

-- How wide and how high the sleeper is under the blanket, from the shoulders to the feet: metres
-- over the middle of the opening, half the width, the height.
local FORM = {
	{ 0.4, 0.17, 0.05 }, { 0.34, 0.225, 0.11 }, { 0.22, 0.235, 0.165 }, { 0.04, 0.185, 0.135 }, { -0.12, 0.2, 0.145 },
	{ -0.36, 0.175, 0.125 }, { -0.6, 0.125, 0.09 }, { -0.7, 0.12, 0.135 }, { -0.78, 0.11, 0.06 },
}
local STRAPS = { 0.17, -0.27, -0.56 }
local BED = -0.285

-- The blanket's height over the bed at a place of it.
local function drape(x: number, y: number): number
	local wide, high = 0.1, 0.0
	for index = 1, #FORM - 1 do
		local a, b = FORM[index], FORM[index + 1]
		if y <= a[1] and y >= b[1] then
			local part = (a[1] - y) / (a[1] - b[1])
			part = part * part * (3 - 2 * part)
			wide, high = a[2] + (b[2] - a[2]) * part, a[3] + (b[3] - a[3]) * part
		end
	end
	local off = math.abs(x) / wide
	local body = high * math.max(1 - off ^ 2.8, 0) ^ 0.55
	-- The cloth sinks between the legs, hangs off the sides and is pulled in under the straps.
	local legs = math.clamp((-0.14 - y) / 0.16, 0, 1)
	body *= 1 - 0.42 * legs * math.exp(-(x / 0.04) ^ 2)
	local skirt = high * 0.42 * math.exp(-math.max(math.abs(x) - wide * 0.92, 0) / 0.055)
	local folds = 0.024 * math.abs(math.noise(x * 5 + y * 2.2, y * 6 - x * 3, 4.7)) + 0.008 * math.noise(x * 17, y * 13, 1.9)
	local pulled = 0
	for _, strap in STRAPS do
		pulled = math.max(pulled, math.exp(-((y - strap) / 0.035) ^ 2))
	end
	return math.max(body, skirt) + folds * (1 - 0.8 * pulled) - 0.012 * pulled
end

-- The helmet of the astronaut's suit, its visor along +Z of `at`: a shell in rings round the way it looks,
-- so the rim of the visor is one clean line.
local function helmet(batch: Batch, at: CFrame)
	local AROUND, TAU = 36, math.pi * 2
	-- A row is a share of the way from the rim of the visor to straight back (or ahead, below zero), a
	-- radius, a turn beyond that place and how deep it lies.
	local function rings(surface: string, rows: { { number } })
		local bag = Mesh.Bag(batch, surface)
		local first = bag.VertexCount
		local function place(row: { number }, turn: number): Vector3
			local across, up = math.abs(math.cos(turn)), math.sin(turn)
			local tall = if up > 0 then rad(47) else rad(41)
			local rim = ((across / rad(76)) ^ 2.7 + (math.abs(up) / tall) ^ 2.7) ^ (-1 / 2.7)
			local off = (if row[1] >= 0 then rim + (math.pi - rim) * row[1] else rim * (1 + row[1])) + row[3]
			return v(math.sin(off) * math.cos(turn), math.sin(off) * math.sin(turn), math.cos(off)) * row[2] * v(0.91, 0.965, 0.98)
		end
		for index, row in rows do
			for column = 0, AROUND do
				local turn = column / AROUND * TAU
				local on = place(row, turn)
				local before, after = place(rows[math.max(index - 1, 1)], turn), place(rows[math.min(index + 1, #rows)], turn)
				local round = place(row, turn + 0.05) - place(row, turn - 0.05)
				local normal = (after - before):Cross(round)
				-- At the poles a row is a point, and there the ball itself says which way is out.
				normal = if normal.Magnitude > 1e-7 then normal.Unit else on.Unit
				Mesh.Vertex(bag, at:PointToWorldSpace(on), at:VectorToWorldSpace(normal), turn * 0.16, row[1], batch.Seed, 0, row[4])
			end
		end
		for row = 0, #rows - 2 do
			for column = 0, AROUND - 1 do
				local a = first + row * (AROUND + 1) + column
				local d = a + AROUND + 1
				Mesh.Quad(bag, a, d, d + 1, a + 1)
			end
		end
	end
	local glass = {}
	for step = 0, 7 do
		glass[step + 1] = { -0.999 + step / 7 * 0.999, 0.1535, 0.012 * step / 7, if step == 7 then 0.8 else 0 }
	end
	rings("Rubber", glass)
	rings("White", { { 0, 0.151, -0.01, 1 }, { 0, 0.1655, 0.014, 0.6 }, { 0, 0.1675, 0.026, 0 }, { 0, 0.1675, 0.07, 0 }, { 0, 0.1655, 0.084, 0.5 }, { 0, 0.161, 0.09, 1 } })
	local shell = {}
	for step = 0, 8 do
		shell[step + 1] = { step / 8 * 0.999, 0.162, 0.088 * (1 - step / 8), if step == 0 then 0.9 else 0 }
	end
	rings("White", shell)
	for hand = -1, 1, 2 do
		local hinge = at * CFrame.new(hand * 0.146, 0.008, -0.012) * CFrame.Angles(0, 0, -hand * math.pi / 2)
		Kit.Shape.Cylinder(batch, "White", hinge, 0.03, 0.016, { Sides = 18 })
		Kit.Shape.Cylinder(batch, "Metal", hinge * CFrame.new(0, 0.011, 0), 0.016, 0.008, { Sides = 12 })
	end
	-- The ridge over the crown.
	local crown = {}
	for step = 0, 7 do
		local angle = rad(62 + step / 7 * 60)
		crown[step + 1] = at:PointToWorldSpace(v(0, math.sin(angle) * 0.965, math.cos(angle) * 0.98) * 0.1565)
	end
	Kit.Shape.Pipe(batch, "Yellow", crown, 0.012, { Bend = 0.01, Sides = 8 })
end

-- Someone who still sleeps, in the astronaut's helmet, under a quilted blanket that shows shoulders, legs
-- and feet, with three belts across and the hands on top.
local function sleeper(batch: Batch)
	local Shape = Kit.Shape
	local function on(x: number, y: number, over: number): Vector3
		return v(x, OPEN_MIDDLE + y, BED + drape(x, y) + over)
	end
	local COLUMNS, ROWS = 26, 48
	local wide, top, foot = OPEN_WIDE - 0.1, 0.4, -0.8
	Kit.Piece(batch)
	-- The blanket is the suit's cloth, but a surface of its own, for it is darker.
	local bag = Mesh.Bag(batch, "Quilt")
	local first = bag.VertexCount
	for row = 0, ROWS do
		for column = 0, COLUMNS do
			local x, y = (column / COLUMNS - 0.5) * wide, top + (foot - top) * row / ROWS
			local e = 0.007
			local normal = v(drape(x - e, y) - drape(x + e, y), drape(x, y - e) - drape(x, y + e), 2 * e).Unit
			local hem = if row == 0 or row == ROWS or column == 0 or column == COLUMNS then 0.04 else 0
			local low = math.clamp(1 - drape(x, y) / 0.045, 0, 1)
			Mesh.Vertex(bag, on(x, y, -hem), normal, x, y, batch.Seed, 0, low)
		end
	end
	for row = 0, ROWS - 1 do
		for column = 0, COLUMNS - 1 do
			local a = first + row * (COLUMNS + 1) + column
			local d = a + COLUMNS + 1
			Mesh.Quad(bag, a, d, d + 1, a + 1)
		end
	end
	-- Belts lie on it from side to side, each with its buckle.
	for index, y in STRAPS do
		Kit.Piece(batch)
		local belt = Mesh.Bag(batch, "Black")
		local half, SPANS = 0.022, 22
		local from = belt.VertexCount
		for span = 0, SPANS do
			local x = (span / SPANS - 0.5) * wide
			local slope = (drape(x + 0.01, y) - drape(x - 0.01, y)) / 0.02
			local out = v(-slope, 0, 1).Unit
			for edge, across in { -half, -half, half, half } do
				local high = if edge == 1 or edge == 4 then -0.004 else 0.007
				local normal = if edge == 1 then -Vector3.yAxis elseif edge == 4 then Vector3.yAxis else out
				Mesh.Vertex(belt, on(x, y, 0) + v(0, across, 0) + out * high, normal, x, across, batch.Seed, 0, 0)
			end
			if span > 0 then
				for edge = 0, 2 do
					local a = from + (span - 1) * 4 + edge
					Mesh.Quad(belt, a, a + 4, a + 5, a + 1)
				end
			end
		end
		local x = ({ 0.09, -0.06, 0.05 })[index]
		local slope = (drape(x + 0.03, y) - drape(x - 0.03, y)) / 0.06
		local buckle = CFrame.new(on(x, y, 0.012)) * CFrame.Angles(0, -math.atan(slope), 0)
		Shape.Box(batch, "Metal", buckle, v(0.075, 0.06, 0.012), 0.004)
		Shape.Box(batch, "Yellow", buckle * CFrame.new(0, 0, 0.008), v(0.036, 0.034, 0.01), 0.003)
	end
	-- Arms come out from under it and lie folded, a glove over the other wrist.
	for hand = -1, 1, 2 do
		Kit.Piece(batch)
		local elbow, wrist = on(hand * 0.2, 0.06, 0.02), on(hand * 0.035, -0.015 + hand * 0.045, 0.035)
		Shape.Pipe(batch, "Cloth", { on(hand * 0.225, 0.2, -0.02), elbow, wrist }, 0.045, { Bend = 0.05, Sides = 10 })
		local way = (wrist - elbow).Unit
		Shape.Collar(batch, "Metal", wrist, way, 0.04, 0.02)
		Shape.Tank(batch, "Cloth", CFrame.lookAt(wrist + way * 0.055, wrist + way) * CFrame.Angles(math.pi / 2, 0, 0), 0.036, 0.11)
	end
	-- The head on the pillow, turned a little aside, the ring it stands on, and an air hose from it.
	local head = CFrame.new(0, OPEN_MIDDLE + 0.55, -0.143) * CFrame.Angles(0.1, 0.16, 0.05)
	Kit.Piece(batch)
	helmet(batch, head)
	local ring = head * CFrame.new(0, -0.147, 0)
	Shape.Cylinder(batch, "Metal", ring, 0.122, 0.02, { Sides = 28 })
	Shape.Cylinder(batch, "Red", ring * CFrame.new(0, -0.02, 0), 0.128, 0.024, { Sides = 28 })
	Shape.Cylinder(batch, "Metal", ring * CFrame.new(0, -0.04, 0), 0.12, 0.02, { Sides = 28 })
	local mouth = ring:PointToWorldSpace(v(0.06, -0.02, 0.115))
	Shape.Pipe(batch, "Black", { mouth, mouth + v(0.02, -0.04, 0.03), on(0.15, 0.3, 0.02), on(0.25, 0.27, 0.02), v(0.33, OPEN_MIDDLE + 0.3, -0.24) }, 0.013, { Bend = 0.03, Sides = 7 })
	Shape.Cylinder(batch, "Metal", CFrame.new(mouth) * CFrame.Angles(math.pi / 2, 0, 0), 0.02, 0.02)
end

-- The console between two pods: a leaning cabinet with a small green display and a tag.
local function console(batch: Batch, number: string)
	local Shape = Kit.Shape
	Kit.Piece(batch)
	Shape.Box(batch, "White", CFrame.new(0, 0.98, -0.25), v(0.3, 1.9, 0.34), 0.03)
	local face = Shape.FlatPatch(CFrame.new(0, 0.98, -0.08), 0.3, 1.9)
	Shape.Plate(batch, "Black", face, 0.055, 0.98, 0.245, 1.38, 0.025, 0.012)
	local glass = Kit.Greeble.Part(face, 0.055, 0.98, 0.245, 1.38, 0.0255)
	Kit.Mark.Text(batch, glass, 0.095, 0.33, number, { Height = 0.02, Ink = "LampGreen" })
	Kit.Mark.Text(batch, glass, 0.095, 0.27, "82.1 K", { Height = 0.034, Ink = "LampGreen", Weight = 0.17 })
	for bar = 0, 11 do
		local h = 0.012 + 0.03 * math.abs(math.sin(bar * 1.9 + #number))
		Kit.Mark.Band(batch, "LampGreen", glass, 0.03 + bar * 0.011, 0.14, 0.036 + bar * 0.011, 0.14 + h)
	end
	Kit.Mark.Band(batch, "LampGreen", glass, 0.03, 0.075, 0.16, 0.079)
	Kit.Mark.Text(batch, glass, 0.075, 0.045, "HOLD", { Height = 0.014, Ink = "LampGreen" })
	Kit.Mark.Band(batch, "LampAmber", glass, 0.13, 0.036, 0.155, 0.052)
	for _, low in { 0.1, 0.62 } do
		Kit.Piece(batch)
		Shape.Plate(batch, "White", face, 0.03, low, 0.27, low + 0.24, 0.012)
		Kit.Greeble.Vent(batch, "Metal", Kit.Greeble.Part(face, 0.07, low + 0.07, 0.23, low + 0.17, 0.012), 0.012)
		for _, corner in { Vector2.new(0.045, 0.015), Vector2.new(0.255, 0.015), Vector2.new(0.045, 0.225), Vector2.new(0.255, 0.225) } do
			Shape.Screw(batch, "Metal", face.At(corner.X, low + corner.Y, 0.012), 0.006)
		end
	end
	Kit.Piece(batch)
	Shape.Plate(batch, "Yellow", face, 0.05, 1.5, 0.25, 1.72, 0.006)
	Kit.Mark.Text(batch, face, 0.15, 1.665, number, { Height = 0.03, Lift = 0.006 })
	Kit.Mark.Warning(batch, "InkBlack", Kit.Greeble.Part(face, 0, 0, 0.3, 1.9, 0.006), 0.15, 1.565, 0.075)
end

local COLD, ICY, AMBER = Color3.fromRGB(150, 205, 255), Color3.fromRGB(72, 178, 255), Color3.fromRGB(255, 94, 3)

local function mist(parent: Instance, at: CFrame, half: Vector3, density: number, noise: number, scale: number, falloff: number, steps: number): FogVolume
	local cloud = Instance.new("FogVolume")
	cloud.Name = "Mist"
	cloud.CFrame = at
	cloud.Bounds = half
	cloud.Shape = Enum.VolumeShape.Box
	cloud.Color = Color3.fromRGB(196, 216, 230)
	cloud.Density = density
	cloud.Extinction = 0.6
	cloud.Falloff = falloff
	cloud.NoiseScale = scale
	cloud.NoiseStrength = noise
	cloud.Steps = steps
	cloud.ShadowSteps = 1
	cloud.Seed = 5
	cloud.Parent = parent
	return cloud
end

-- What the figure's torch shines at: from the floor to the sleeper on the right and then to the door,
-- in set space. The clip has its own times for it; here they are only as good as a box of haze needs.
function Cryo.TorchAim(seconds: number): Vector3
	local function ease(from: number, over: number): number
		local part = math.clamp((seconds - from) / over, 0, 1)
		return part * part * (3 - 2 * part)
	end
	local pod = (Cryo.Pod(1, 4) * CFrame.new(0, 1.5, -0.1)).Position
	local aim = (Cryo.Walker(seconds) + v(0.35, -0.75, -3)):Lerp(pod + v(0, 0.5, 0.7), ease(0.7, 1.3))
	return aim:Lerp(pod + v(0, -0.15, -0.15), ease(1.9, 1.6)):Lerp(Cryo.Door, ease(3.8, 1.7))
end

local beam: FogVolume? = nil
local floorMist: FogVolume? = nil
local floorMistAt = CFrame.identity
local base = CFrame.identity
local rimLight: (PointLight | SpotLight)? = nil
local bounce: (PointLight | SpotLight)? = nil

function Cryo.Build(parent: Instance, origin: CFrame)
	local Shape = Kit.Shape
	-- Pods.
	local pod = Kit.Batch(1, 11)
	body(pod)
	local nearest = origin * Cryo.Pod(-1, 1)
	local someone = Kit.Batch(0.5, 12)
	sleeper(someone)
	local bed = Kit.Batch(1, 13)
	padding(bed)
	local left = Kit.Batch(1, 14)
	leads(left)
	task.wait()
	local rim = Frost.Rim(OPEN_WIDE + 0.06, OPEN_TALL + 0.06, CORNER + 0.03, 0.012)
	local ice = Frost.Grow("RimIce", rim, { Seed = 3, Many = 2300, Long = 0.017, Crust = 0.0065 })
	task.wait()
	local ices = { ice, Frost.Grow("RimIceB", rim, { Seed = 8, Many = 2100, Long = 0.02, Crust = 0.0055 }) }
	task.wait()
	local panes = {
		Frost.Pane("Pane", OPEN_WIDE + 0.03, OPEN_TALL + 0.03, CORNER, 0.07, 0.31),
		Frost.Pane("PaneB", OPEN_WIDE + 0.03, OPEN_TALL + 0.03, CORNER, 0.07, 0.77),
	}
	-- The lid of the empty pod stands open, up and out over the aisle.
	local lid = origin * Cryo.Pod(-1, EMPTY) * CFrame.new(0, OPEN_MIDDLE + OPEN_TALL / 2 + 0.06, 0.05) * CFrame.Angles(-rad(72), 0, 0) * CFrame.new(0, -OPEN_TALL / 2 - 0.06, 0.03)
	local frame = Kit.Batch(1, 21)
	Shape.Doorway(frame, CFrame.identity, OPEN_WIDE, OPEN_TALL, { Corner = CORNER, Frame = 0.08, Depth = 0.07, Bolts = 0.2 })
	task.wait()

	-- Room: floor, walls, ceiling with its pipes, and the wall with the door.
	local room = Kit.Batch(1, 31)
	-- The walls stand in the dark behind the pods.
	local shell = Kit.Batch(0.5, 32)
	local ground = Kit.Batch(1, 41)
	local long, middle = FIRST - LAST, (FIRST + LAST) / 2
	for tile = 0, math.ceil(long / 1.2) - 1 do
		for lane = -1, 1 do
			Kit.Piece(ground)
			Shape.Box(ground, "Metal", CFrame.new(X + lane * 1.2, -0.05, FIRST - 0.6 - tile * 1.2), v(1.192, 0.1, 1.192), 0.004)
		end
	end
	for side = -1, 1, 2 do
		local wall = Shape.FlatPatch(CFrame.new(X + side * HALF, CEILING / 2, middle) * CFrame.Angles(0, -side * math.pi / 2, 0), long, CEILING)
		Kit.Greeble.Cover(shell, wall, { Scale = 1.3, Density = 0.27, Height = 0.16, Panels = { "Black", "Metal", "Black" }, Blocks = { "Black", "Metal" }, Pipes = { "Metal", "Rubber" }, LampChance = 0.05 })
		for index = 1, PODS - 1 do
			local a, b = Cryo.Pod(side, index), Cryo.Pod(side, index + 1)
			local at = a:Lerp(b, 0.5) * CFrame.new(0, 0, -0.1)
			room.Frame = at
			console(room, string.format("KR-%d", 200 + index * 7 + (if side > 0 then 50 else 0)))
			room.Frame = CFrame.identity
		end
		-- Yellow lines that part the aisle from the machines.
		local lineX = X + side * 0.98
		Kit.Mark.Band(room, "InkYellow", Shape.FlatPatch(CFrame.new(lineX, 0, middle) * CFrame.Angles(-math.pi / 2, 0, 0), 0.05, long), 0, 0, 0.05, long)
		Shape.Pipe(room, "Metal", { v(X + side * 1.5, 0.05, FIRST), v(X + side * 1.5, 0.05, LAST) }, 0.05, { Flanges = 0.9 })
	end
	Shape.Box(room, "Black", CFrame.new(X, CEILING + 0.05, middle), v(HALF * 2, 0.1, long), 0.01)
	for pipe = 0, 8 do
		Kit.Piece(room)
		local x = X - 1.0 + pipe * 0.25
		local radius = 0.035 + 0.02 * (pipe * 7 % 3)
		Shape.Pipe(room, ({ "Metal", "Copper", "Rubber", "Metal", "Red" })[pipe * 3 % 5 + 1], { v(x, CEILING - 0.12 - 0.05 * (pipe % 2), FIRST), v(x, CEILING - 0.12 - 0.05 * (pipe % 2), LAST) }, radius, { Flanges = 1.7 + pipe % 3 * 0.4 })
	end
	for beam = 0, 4 do
		Kit.Piece(room)
		Shape.Box(room, "Metal", CFrame.new(X, CEILING - 0.12, FIRST - 1.4 - beam * 2.2), v(HALF * 2, 0.24, 0.12), 0.01)
		for side = -1, 1, 2 do
			local under = Shape.FlatPatch(CFrame.new(X + side * 1.15, CEILING - 0.26, FIRST - 2.4 - beam * 2.2) * CFrame.Angles(math.pi / 2, 0, 0), 0.12, 0.9)
			-- Most of them died long ago. The panes and the floor mirror the same pattern.
			Kit.Greeble.Lamp(room, if beam % 3 == (if side < 0 then 0 else 1) then "LampCold" else "LampOff", under, 0, 0, 0.12, 0.9, 0.03)
		end
	end
	-- The end wall leaves room for the door.
	local beside = HALF - DOOR_WIDE / 2 - 0.1
	for side = -1, 1, 2 do
		local wall = Shape.FlatPatch(CFrame.new(X + side * (DOOR_WIDE / 2 + 0.1 + beside / 2), CEILING / 2, LAST), beside, CEILING)
		Kit.Greeble.Cover(room, wall, { Scale = 0.7, Density = 0.35, Height = 0.12, Panels = { "Black", "Metal" }, Blocks = { "Black", "Metal" }, LampChance = 0 })
		Kit.Piece(room)
		Shape.Pipe(room, "Red", { v(X + side * (DOOR_WIDE / 2 + 0.33), 0.55, LAST + 0.02), v(X + side * (DOOR_WIDE / 2 + 0.33), 0.55, LAST + 0.13), v(X + side * (DOOR_WIDE / 2 + 0.33), 1.15, LAST + 0.13), v(X + side * (DOOR_WIDE / 2 + 0.33), 1.15, LAST + 0.02) }, 0.016, { Bend = 0.05 })
		local plate = Shape.FlatPatch(CFrame.new(X + side * (DOOR_WIDE / 2 + 0.33), 1.42, LAST + 0.05), 0.12, 0.16)
		Shape.Plate(room, "Black", plate, 0, 0, 0.12, 0.16, 0.05)
		for row = 0, 1 do
			Kit.Greeble.Lamp(room, "LampGreen", Kit.Greeble.Part(plate, 0, 0, 0.12, 0.16, 0.05), 0.025, 0.03 + row * 0.055, 0.095, 0.07 + row * 0.055, 0.004)
		end
	end
	Shape.Box(room, "Black", CFrame.new(X, (CEILING + DOOR_TALL + 0.1) / 2, LAST - 0.1), v(DOOR_WIDE + 0.2, CEILING - DOOR_TALL - 0.1, 0.2), 0.01)
	Shape.Doorway(room, CFrame.new(X, DOOR_TALL / 2 + 0.03, LAST), DOOR_WIDE, DOOR_TALL, { Corner = 0.24, Frame = 0.17, Depth = 0.24, Surface = "Metal" })
	local over = Shape.FlatPatch(CFrame.new(X, DOOR_TALL + 0.17, LAST + 0.12), 0.36, 0.11)
	Kit.Greeble.Lamp(room, "LampWhite", over, 0, 0, 0.17, 0.11, 0.05)
	Kit.Greeble.Lamp(room, "LampWhite", over, 0.19, 0, 0.36, 0.11, 0.05)

	-- Behind it a lit lock with a second door: two narrow leaves in a black wall, and a lamp over
	-- them. Everything here is a batch of its own, because its paint is darker.
	local lock = Kit.Batch(1, 51)
	local back = CFrame.new(X, 1.2, LAST - 1.7)
	Shape.Corridor(lock, back, 1.6, 2.0, 2.36, { Corner = 0.3, Bay = 0.8, WallSurface = "Metal", CeilingSurface = "Black" })
	Shape.Box(lock, "Black", back * CFrame.new(0, 0, -0.08), v(2.3, 2.6, 0.1), 0.01)
	for hand = -1, 1, 2 do
		local wide, tall = 0.56, 1.74
		local leaf = Shape.FlatPatch(back * CFrame.new(-0.2 + hand * 0.3, tall / 2 - 1.07, -0.03), wide, tall)
		Kit.Piece(lock)
		Shape.Plate(lock, "White", leaf, 0, 0, wide, tall, 0.05, 0.02)
		local on = Kit.Greeble.Part(leaf, 0, 0, wide, tall, 0.05)
		-- A window with a rim, a vent at the foot and a handle at the gap.
		Shape.Plate(lock, "Metal", on, 0.05, 1.24, wide - 0.05, 1.52, 0.012, 0.006)
		Shape.Plate(lock, "Black", on, 0.075, 1.265, wide - 0.075, 1.495, 0.016)
		Kit.Greeble.Vent(lock, "Black", Kit.Greeble.Part(on, 0.05, 0.16, wide - 0.05, 0.46), 0.014)
		Kit.Mark.Text(lock, on, wide / 2, 1.16, "KR-209", { Height = 0.04 })
		local grip = if hand < 0 then wide - 0.08 else 0.08
		Shape.Plate(lock, "Black", on, grip - 0.035, 0.68, grip + 0.035, 1.04, 0.012)
		Shape.Pipe(lock, "Metal", { on.At(grip, 0.73, 0.05).Position, on.At(grip, 0.99, 0.05).Position }, 0.014)
	end
	local header = Shape.FlatPatch(back * CFrame.new(-0.2, 0.86, -0.03), 0.8, 0.1)
	Kit.Greeble.Lamp(lock, "LampAmber", header, 0.05, 0.02, 0.5, 0.06, 0.03)
	-- The sliding leaf stands half open.
	local leaf = Shape.FlatPatch(CFrame.new(X + DOOR_WIDE / 2 - 0.2, DOOR_TALL / 2 + 0.03, LAST - 0.14), 0.62, DOOR_TALL)
	Kit.Piece(lock)
	Shape.Plate(lock, "White", leaf, 0, 0, 0.62, DOOR_TALL, 0.05, 0.025)
	Kit.Mark.Band(lock, "InkYellow", Kit.Greeble.Part(leaf, 0, 0, 0.62, DOOR_TALL, 0.05), 0.08, 0.84, 0.58, 1.02)
	Kit.Mark.Stripes(lock, "InkBlack", Kit.Greeble.Part(leaf, 0, 0, 0.62, DOOR_TALL, 0.051), 0.08, 0.84, 0.58, 1.02)
	local placed = Kit.PlaceAll({
		{ Batch = pod, Parent = parent, Origin = nearest, Options = { Name = "Pod" } },
		{ Batch = someone, Parent = parent, Origin = nearest, Options = { Name = "Sleeper", Shadow = false } },
		{ Batch = bed, Parent = parent, Origin = nearest, Options = { Name = "Bed", Shadow = false } },
		{ Batch = left, Parent = parent, Origin = origin * Cryo.Pod(-1, EMPTY), Options = { Name = "Leads", Shadow = false } },
		{ Batch = frame, Parent = parent, Origin = lid, Options = { Name = "Lid" } },
		{ Batch = shell, Parent = parent, Origin = origin, Options = { Name = "CryoShell" } },
		{ Batch = room, Parent = parent, Origin = origin, Options = { Name = "Cryo" } },
		{ Batch = ground, Parent = parent, Origin = origin, Options = { Name = "Floor" } },
		{ Batch = lock, Parent = parent, Origin = origin, Options = { Name = "Lock", Shadow = false } },
	})
	Frost.Settle()
	placed[8].Metal.MaterialInstance = Frost.WetFloor()
	-- White paint would take as much of the room's blue as of the lamp, and turn grey low down.
	placed[9].White.Color = Color3.new(0.52, 0.42, 0.29)
	-- The kit's lamps are made for bright rooms. In this one the strips would burn holes.
	for _, parts in placed do
		for surface, part in parts do
			if part.EmissiveStrength > 1 then
				part.EmissiveStrength *= if surface == "LampCold" or surface == "LampWhite" then 0.3 else 0.55
			end
		end
	end
	-- What lies behind a pane has a surface that knows it, and its name is only a place in this list: the
	-- blue ring at the neck is "Red", the visor "Rubber". Colours are light, not a picker's.
	local dressed = {
		Quilt = Color3.new(0.3, 0.325, 0.35), Cloth = Color3.new(0.42, 0.42, 0.4), Rubber = Color3.new(0.07, 0.05, 0.02),
		Black = Color3.new(0.035, 0.035, 0.038), Metal = Color3.new(0.2, 0.21, 0.22), Yellow = Color3.new(0.5, 0.2, 0.03),
		White = Color3.new(0.5, 0.5, 0.48), Red = Color3.new(0.02, 0.035, 0.12),
	}
	local worn = {
		Quilt = Frost.Bed(0, 2, 0.1, 0.15, 0.085), Cloth = Frost.Bed(0, 2, 0.6, 0.25), Rubber = Frost.Bed(1, 2, 0, 0.1),
		White = Frost.Bed(0.3, 2, 0, 0.2), Metal = Frost.Bed(0.5, 2), Red = Frost.Bed(0.5, 2),
	}
	for surface, part in placed[2] do
		part.Color = dressed[surface]
		part.MaterialInstance = worn[surface] or Frost.Bed(0, 2)
	end
	local quilt = placed[3].Quilt
	quilt.MaterialInstance = Frost.Bedding(CUSHION, false)
	quilt.Color = Color3.new(0.58, 0.61, 0.64)
	-- The other pods wear the meshes of the first.
	for side = -1, 1, 2 do
		for index = 1, PODS do
			local at = origin * Cryo.Pod(side, index)
			local empty = side < 0 and index == EMPTY
			if at ~= nearest then
				Kit.Copy(placed[1], parent, nearest, at)
				local bedding = Kit.Copy(placed[3], parent, nearest, at)
				if empty then
					bedding.Quilt.MaterialInstance = Frost.Bedding(CUSHION, true)
				elseif VACANT[side * index] then
					Kit.Copy(placed[4], parent, origin * Cryo.Pod(-1, EMPTY), at)
				else
					Kit.Copy(placed[2], parent, nearest, at)
				end
			end
			local pane = panes[(index + (if side > 0 then 1 else 0)) % 2 + 1]
			local middle = at * CFrame.new(0, OPEN_MIDDLE, 0.045)
			Frost.Place(ices[(index + (if side > 0 then 0 else 1)) % 2 + 1], parent, middle)
			Frost.Place(pane, parent, if empty then lid else middle)
		end
	end
	Frost.Place(ices[1], parent, lid * CFrame.new(0, 0, -0.03) * CFrame.Angles(0, math.pi, 0))

	-- Light: cold strips from above, the glow at the pods' feet, and the warm lock.
	local down = CFrame.Angles(-math.pi / 2, 0, 0)
	-- The room is dark: one strip shines into the empty pod, two farther on draw the white shells out
	-- of the wall, and the rest is what glows at the pods' feet and in the mist.
	Kit.Lamp(parent, origin * CFrame.lookAt(v(X + 0.1, CEILING - 0.3, -0.1), v(X - 1.55, 0.95, -0.75)), COLD, 6, 5, { Angle = 62, Shadows = true })
	Kit.Lamp(parent, origin * CFrame.new(X - 0.1, CEILING - 0.35, -2.7) * down, COLD, 2.3, 4.6, { Angle = 130 })
	Kit.Lamp(parent, origin * CFrame.new(X - 0.4, CEILING - 0.35, -5.8) * down, COLD, 2.3, 5, { Angle = 130 })
	for step = 0, 2 do
		Kit.Lamp(parent, origin * CFrame.new(X - 0.9, 0.2, 0.7 - step * 2.7), ICY, 1.1, 2.4)
		Kit.Lamp(parent, origin * CFrame.new(X + 0.9, 0.2, -0.6 - step * 2.7), ICY, 1.1, 2.4)
	end
	-- A hand's breadth from the inner door and high: hot at the lamp and brown at the foot.
	Kit.Lamp(parent, origin * CFrame.new(X - 0.35, 1.76, LAST - 1.43), AMBER, 3.3, 3.2)
	-- What the lit lock throws on the floor. The edge of a cone shows as an arc in the shine of the wet
	-- steel, so this one is wide: below it ends behind the sill, and above level with the lamp.
	Kit.Lamp(parent, origin * CFrame.new(X, 1.8, LAST - 0.6) * CFrame.Angles(0, math.pi, 0) * CFrame.Angles(-rad(44), 0, 0), AMBER, 7, 11, { Angle = 88 })

	-- Two that go with the walker, or the suit is a black hole in the picture: a narrow cold one from
	-- the ceiling at the left, too short to draw a moving disc on the pods behind, and what the frost
	-- throws back of the torch.
	base = origin
	rimLight = Kit.Lamp(parent, origin, COLD, 4.2, 2.3, { Angle = 56 })
	bounce = Kit.Lamp(parent, origin, Color3.fromRGB(226, 236, 255), 0.5, 1.7)
	Cryo.Step(0)

	-- All haze on a pixel shares one march from the first to the last of it. So the room has none of its
	-- own, which would spread the steps over twelve metres: cold mist lies on the floor, and a box of
	-- haze goes with the torch and shows its beam.
	floorMistAt = origin * CFrame.new(X, 0.05, middle)
	floorMist = mist(parent, floorMistAt, v(HALF + 0.6, 0.4, long / 2 + 0.6), 0.1, 1, 1.5, 0.9, 24)
	beam = mist(parent, origin, v(0.66, 0.66, 1.75), 0.08, 0.35, 3, 0.6, 24)
	Cryo.Step(0)
	local door = origin:PointToWorldSpace(v(X, DOOR_TALL / 2, LAST))
	Frost.Mirrors(door, DOOR_WIDE / 2, 1.15, origin.Y + CEILING - 0.3, origin.Z + FIRST - 1.9, FIRST - LAST)
end

-- Where the walker's hips are: TorchWalk's own pace, down the aisle.
function Cryo.Walker(seconds: number): Vector3
	return v(X + 0.2, 0.97, -0.6 - 0.54 * seconds)
end

function Cryo.Step(seconds: number)
	local cloud = floorMist
	if cloud ~= nil then
		cloud.CFrame = floorMistAt * CFrame.new(0.1 * math.sin(seconds * 0.3), 0, 0.09 * seconds - 0.3)
	end
	local at = Cryo.Walker(seconds)
	local haze = beam
	if haze ~= nil then
		haze.CFrame = base * CFrame.lookAt(at + v(0.22, 0.45, -0.2), Cryo.TorchAim(seconds)) * CFrame.new(0, 0, -1.4)
	end
	if rimLight ~= nil then
		(rimLight.Parent :: BasePart).CFrame = base * CFrame.lookAt(at + v(-1.0, 1.4, -0.3), at + v(0, 0.35, 0))
	end
	if bounce ~= nil then
		(bounce.Parent :: BasePart).CFrame = base * CFrame.new(at + v(0.5, 0.3, -0.75))
		-- The torch leaves the pods for the door at the end.
		bounce.Brightness = 0.5 - 0.35 * math.clamp((seconds - 3.6) / 1.2, 0, 1)
	end
end

return Cryo
