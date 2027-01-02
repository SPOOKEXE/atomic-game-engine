--!strict
-- The small salvage robot on the bench: a worn white box with yellow corners, two lamp eyes
-- in black rings and a lid that stands open over its board. 0.45 m wide.
--
-- Built in decimetres. The front is +Z, up is +Y, and the origin is the middle of the foot.
local Forms = require(script.Parent.Forms)
local Kit = require(script.Parent.Parent.DerelictKit)

type Batch = Kit.Batch
local v = Vector3.new
local Shape = Kit.Shape
local at, turned = CFrame.new, CFrame.Angles
local rad = math.rad

local SCALE, GRAIN = 0.1, 2.2
local EYE_X, EYE_Y, EYE_Z = 1.08, 1.42, 1.62
local BOARD_Y = 2.42
-- Where the chip lies when it is in, in metres from the robot's origin. It lies across the board,
-- so that a hand from the robot's left side has its long edges between finger and thumb.
local SLOT = at(-0.02, 0.268, -0.01) * turned(0, rad(90), 0)

export type Robot = {
	-- The two eyes, which turn about their own middle.
	Eyes: { { Parts: { [BasePart]: CFrame }, Rest: CFrame, Lens: BasePart, Beam: SpotLight } },
	Glow: PointLight,
	Bars: BasePart,
	Board: BasePart,
	Origin: CFrame,
	Chip: MeshPart,
}

local Robot = { SLOT = SLOT }

local function screws(batch: Batch, places: { CFrame }, size: number)
	for _, place in places do
		Shape.Screw(batch, "Metal", place, size)
	end
end

local function body(batch: Batch)
	Kit.Piece(batch)
	-- The box, open at its top, as four walls and a floor.
	Forms.Prism(batch, "White", at(0, 1.5, 1.05), Forms.Octagon(3.7, 2.1, 0.42, 0.5), 0.42, 0.06, false, 0.55)
	Kit.Piece(batch)
	Forms.Prism(batch, "White", at(0, 1.5, -1.05) * turned(0, math.pi, 0), Forms.Octagon(3.7, 2.1, 0.42, 0.5), 0.42, 0.06, false, 0.55)
	Shape.Box(batch, "White", at(0, 0.6, 0), v(3.6, 0.3, 2.1), 0.04)
	for side = -1, 1, 2 do
		Kit.Piece(batch)
		Shape.Box(batch, "White", at(side * 1.68, 1.5, 0), v(0.24, 1.9, 2.1), 0.03)
		-- The shoulder: a chamfered block that stands out, with a yellow cap and a vent.
		Kit.Piece(batch)
		local cheek = at(side * 1.78, 1.32, 0) * turned(0, side * math.pi / 2, 0)
		Forms.Prism(batch, "White", cheek, Forms.Octagon(2.7, 1.5, 0.35, 0.3), 0.44, 0.07, false, 0.55)
		Forms.Prism(batch, "Black", cheek * at(0, -0.02, 0.4), Forms.Octagon(1.5, 0.75, 0.16), 0.09, 0.03)
		for slat = -3, 3 do
			Shape.Box(batch, "Metal", cheek * at(slat * 0.18, -0.02, 0.5) * turned(0, 0.5, 0), v(0.13, 0.58, 0.03), 0.01)
		end
		screws(batch, { cheek * at(-1.08, 0.5, 0.44), cheek * at(1.08, 0.5, 0.44), cheek * at(-1.08, -0.5, 0.44), cheek * at(1.08, -0.5, 0.44) }, 0.075)
		Kit.Mark.Text(batch, Shape.FlatPatch(cheek * at(0, 0, 0.44), 2.6, 1.4), 0.75, 1.16, "D-7", { Height = 0.26, Weight = 0.2, Ink = "InkBlack", Lift = 0.01 })
		-- Yellow corners of the deck.
		for _, z in { -0.86, 0.84 } do
			Kit.Piece(batch)
			Forms.Prism(batch, "Yellow", at(side * 1.62, 2.46, z) * turned(-math.pi / 2, 0, 0), Forms.Octagon(0.82, 0.8, 0.14), 0.2, 0.04)
			if (side < 0) == (z > 0) then
				for slat = -2, 2 do
					Shape.Box(batch, "Black", at(side * 1.62 + slat * 0.13, 2.66, z), v(0.07, 0.03, 0.5), 0.01)
				end
			else
				Forms.Turned(batch, "Rubber", at(side * 1.62, 2.65, z), { 0, 0, 0.27, 0, 0.27, 0.06, 0.2, 0.06, 0.2, 0.13, 0.11, 0.13, 0.11, 0.2, 0, 0.2 }, 0.012, 20)
			end
		end
	end
	-- The deck round the opening.
	Kit.Piece(batch)
	Shape.Box(batch, "White", at(0, 2.5, 1.12), v(2.5, 0.16, 0.6), 0.03)
	Shape.Box(batch, "White", at(0, 2.5, -1.14), v(2.5, 0.16, 0.5), 0.03)
	for side = -1, 1, 2 do
		Shape.Box(batch, "Black", at(side * 1.26, 2.56, -0.02), v(0.12, 0.1, 1.76), 0.03)
	end
	Shape.Box(batch, "Rubber", at(0, 2.57, 0.84), v(2.4, 0.08, 0.1), 0.03)
	Shape.Box(batch, "Rubber", at(0, 2.57, -0.88), v(2.4, 0.08, 0.1), 0.03)
	for x = -1, 1 do
		screws(batch, { at(x * 1.08, 2.58, 1.3) * turned(-math.pi / 2, 0, 0) }, 0.06)
	end

	-- The face.
	local face = at(0, 1.42, 1.47)
	Kit.Piece(batch)
	Forms.Prism(batch, "Black", face, Forms.Octagon(3.3, 1.36, 0.3), 0.1, 0.035)
	Forms.Prism(batch, "Black", face * at(0, 0, 0.1), Forms.Octagon(0.62, 1.12, 0.1), 0.09, 0.03)
	Forms.Prism(batch, "Metal", face * at(0, 0.02, 0.19), Forms.Octagon(0.44, 0.62, 0.08), 0.05, 0.02)
	Forms.Turned(batch, "Black", face * at(0, 0.08, 0.24) * turned(math.pi / 2, 0, 0), { 0.17, 0, 0.17, 0.08, 0.115, 0.08, 0.115, 0.02, 0, 0.02 }, 0.01, 20)
	screws(batch, { face * at(-1.48, 0.42, 0.1), face * at(1.48, 0.42, 0.1), face * at(-1.48, -0.42, 0.1), face * at(1.48, -0.42, 0.1) }, 0.06)
	screws(batch, { face * at(-0.22, -0.46, 0.19), face * at(0.22, -0.46, 0.19) }, 0.035)
	screws(batch, { at(-1.62, 2.18, 1.47), at(1.62, 2.18, 1.47), at(-1.62, 0.72, 1.47), at(1.62, 0.72, 1.47) }, 0.075)
	-- Sockets of the eyes.
	for side = -1, 1, 2 do
		Forms.Turned(batch, "Black", at(side * EYE_X, EYE_Y, 1.56) * turned(math.pi / 2, 0, 0), { 0.64, 0, 0.64, 0.08, 0.57, 0.1, 0.57, 0.02, 0.5, 0.02 }, 0.015, 36)
	end
	-- The mouth: a slot with a lamp bar over it.
	Shape.Box(batch, "Black", at(0, 2.32, 1.56), v(1.5, 0.24, 0.2), 0.03)
	Shape.Box(batch, "Black", at(0, 0.56, 1.5), v(0.7, 0.4, 0.2), 0.05)
	Forms.Turned(batch, "Aluminium", at(0, 0.56, 1.6) * turned(math.pi / 2, 0, 0), { 0.1, 0, 0.1, 0.05, 0.05, 0.05, 0.05, 0.01, 0, 0.01 }, 0.008, 14)

	-- Legs: a rail with rubber feet.
	for side = -1, 1, 2 do
		Kit.Piece(batch)
		Shape.Box(batch, "Black", at(side * 1.15, 0.36, 0), v(0.4, 0.22, 2.7), 0.04)
		for _, z in { -1.08, 1.08 } do
			Forms.Turned(batch, "Rubber", at(side * 1.15, 0, z), { 0, 0, 0.27, 0, 0.23, 0.13, 0.23, 0.26, 0, 0.26 }, 0.02, 20)
		end
	end
end

-- Fourteen years of work on its shell: paint knocked off at the corners, a few long scratches and a
-- little dirt under the screws. Each side is a patch whose rim is an edge.
local function age(batch: Batch)
	local random = batch.Random
	local LOW, HIGH = 0.006, 0.009
	local function side(patch: Kit.Patch, corners: { Vector2 }, bolts: { Vector2 }, scratches: { Vector2 })
		for _, bolt in bolts do
			Forms.Stain(batch, "InkOrange", patch, bolt.X + 0.01, bolt.Y - 0.12, 0.035, 0.2, LOW)
		end
		-- Along each edge between two corners, thickest at the corners themselves.
		for index, corner in corners do
			local after = corners[index % #corners + 1]
			for step = 0, 2 do
				local t = random:NextNumber(0, 0.09 + 0.12 * step)
				local size = random:NextNumber(0.3, 1) ^ 1.6 * 0.26
				local place = if step % 2 == 0 then corner:Lerp(after, t) else after:Lerp(corner, t)
				local way = after - corner
				Forms.Flake(batch, "InkRed", "Metal", patch, place.X, place.Y, size, size * random:NextNumber(0.3, 0.55), math.atan2(way.Y, way.X) + random:NextNumber(-0.25, 0.25), HIGH)
			end
		end
		for _, place in scratches do
			local turn = random:NextNumber(-0.35, 0.35)
			Forms.Scratch(batch, "InkRed", patch, place.X, place.Y, random:NextNumber(0.35, 0.7), 0.014, turn, HIGH)
			Forms.Scratch(batch, "Metal", patch, place.X + 0.07, place.Y - 0.05, random:NextNumber(0.15, 0.3), 0.011, turn, HIGH)
		end
	end
	local p = Vector2.new
	-- The front, whose middle the black face covers.
	side(Shape.FlatPatch(at(0, 1.5, 1.47), 3.7, 2.1), { p(0.5, 0.03), p(3.2, 0.03), p(3.67, 0.5), p(3.67, 1.68), p(3.28, 2.07), p(0.42, 2.07), p(0.03, 1.68), p(0.03, 0.5) }, { p(0.23, 1.73), p(3.47, 1.73), p(0.23, 0.27), p(3.47, 0.27) }, { p(0.75, 1.86), p(2.75, 0.13), p(3.3, 1.8) })
	-- The deck before the opening.
	side(Shape.FlatPatch(at(0, 2.58, 1.12) * turned(-math.pi / 2, 0, 0), 2.5, 0.6), { p(0.02, 0.02), p(2.48, 0.02), p(2.48, 0.58), p(0.02, 0.58) }, { p(0.17, 0.12), p(1.25, 0.12), p(2.33, 0.12) }, { p(0.7, 0.35), p(1.8, 0.28) })
	for way = -1, 1, 2 do
		local cheek = at(way * 1.78, 1.32, 0) * turned(0, way * math.pi / 2, 0) * at(0, 0, 0.44)
		side(Shape.FlatPatch(cheek, 2.7, 1.5), { p(0.36, 0.1), p(2.34, 0.1), p(2.6, 0.38), p(2.6, 1.12), p(2.3, 1.4), p(0.4, 1.4), p(0.1, 1.12), p(0.1, 0.38) }, { p(0.27, 1.25), p(2.43, 1.25), p(0.27, 0.25), p(2.43, 0.25) }, { p(1.7, 1.25), p(1.2, 0.2) })
	end
end

-- An arm that rests on the mat, from its shoulder forward.
local function arm(batch: Batch, side: number)
	local shoulder: Vector3 = v(side * 2.05, 0.72, 0.62)
	local elbow: Vector3 = v(side * 2.45, 0.62, 1.95)
	local wrist: Vector3 = v(side * 2.0, 0.34, 2.95)
	Kit.Piece(batch)
	Forms.Turned(batch, "Black", at(shoulder) * turned(0, 0, math.pi / 2), { 0, -0.24, 0.3, -0.24, 0.3, 0.24, 0, 0.24 }, 0.04, 24)
	Forms.Turned(batch, "Black", at(elbow) * turned(0, 0, 0), { 0, -0.24, 0.27, -0.24, 0.27, 0.24, 0, 0.24 }, 0.04, 24)
	Forms.Turned(batch, "Metal", at(elbow + v(0, 0.24, 0)), { 0.17, 0, 0.17, 0.04, 0, 0.04 }, 0.01, 14)
	for _, bone in { { shoulder, elbow }, { elbow, wrist } } do
		local a, b = bone[1], bone[2]
		local long = (b - a).Magnitude
		local frame = CFrame.lookAt(a, b) * turned(0, math.pi, 0)
		Kit.Piece(batch)
		Shape.Pipe(batch, "Metal", { a, b }, 0.1)
		Forms.Prism(batch, "White", frame * at(0, 0, long * 0.26), Forms.Octagon(0.4, 0.4, 0.09), long * 0.42, 0.04, true)
		Forms.Prism(batch, "Yellow", frame * at(0, 0, long * 0.69), Forms.Octagon(0.42, 0.42, 0.09), 0.1, 0.02, true)
		-- What the joints throw out lies on the sleeve next to them, and its ends have lost their paint.
		local random = batch.Random
		for quarter = -1, 1 do
			local patch = Shape.FlatPatch(frame * at(0, 0, long * 0.47) * turned(0, 0, quarter * math.pi / 2) * turned(-math.pi / 2, 0, 0) * at(0, 0, 0.2), 0.22, long * 0.42 - 0.08)
			for _, w in { 0, patch.Height } do
				Forms.Stain(batch, "InkOrange", patch, random:NextNumber(0.05, 0.17), w, random:NextNumber(0.12, 0.26), random:NextNumber(0.05, 0.13), 0.005, 0.3)
				Forms.Flake(batch, "InkRed", "Metal", patch, random:NextNumber(0, 0.22), w, random:NextNumber(0.05, 0.12), random:NextNumber(0.03, 0.05), random:NextNumber(-0.4, 0.4), 0.008)
			end
			Forms.Scratch(batch, "InkRed", patch, 0.11, patch.Height * random:NextNumber(0.3, 0.7), random:NextNumber(0.12, 0.25), 0.012, random:NextNumber(0.6, 1.4), 0.008)
		end
	end
	-- The claw: a knuckle and three jointed fingers.
	local hand = CFrame.lookAt(wrist, wrist + v(-side * 0.35, -0.05, 1)) * turned(0, math.pi, 0)
	Kit.Piece(batch)
	Forms.Prism(batch, "White", hand * at(0, 0, -0.06), Forms.Octagon(0.5, 0.3, 0.08), 0.32, 0.04, true)
	for finger = -1, 1 do
		local root = hand * at(finger * 0.19, 0, 0.28) * turned(0, finger * 0.42, 0)
		Forms.Turned(batch, "Black", root * turned(0, 0, 0), { 0, -0.12, 0.085, -0.12, 0.085, 0.12, 0, 0.12 }, 0.015, 12)
		Shape.Box(batch, "White", root * at(0, 0, 0.2), v(0.12, 0.17, 0.3), 0.025)
		local tip = root * at(0, 0, 0.38)
		Forms.Turned(batch, "Black", tip, { 0, -0.11, 0.07, -0.11, 0.07, 0.11, 0, 0.11 }, 0.012, 12)
		Shape.Box(batch, "White", tip * turned(0.25, -finger * 0.55, 0) * at(0, 0, 0.15), v(0.1, 0.14, 0.24), 0.025)
	end
end

-- What lies in the open top: a board with parts of many sizes, and wires.
local function inside(batch: Batch)
	local random = batch.Random
	Shape.Box(batch, "Rubber", at(0, BOARD_Y - 0.14, 0), v(2.44, 0.05, 1.72), 0.01)
	for _, x in { -1.05, 1.05 } do
		for _, z in { -0.7, 0.7 } do
			Shape.Cylinder(batch, "Yellow", at(x, BOARD_Y - 0.05, z), 0.06, 0.14)
			Shape.Screw(batch, "Metal", at(x, BOARD_Y + 0.02, z) * turned(-math.pi / 2, 0, 0), 0.06)
		end
	end
	-- The socket of the chip in the middle: a frame with gold fingers on two sides.
	local socket = at(SLOT.Position * 10) * SLOT.Rotation * at(0, -0.12, 0)
	Shape.Box(batch, "Black", socket, v(0.66, 0.1, 0.5), 0.015)
	for _, z in { -0.26, 0.26 } do
		Shape.Box(batch, "White", socket * at(0, 0.05, z), v(0.72, 0.12, 0.06), 0.015)
		for pin = -5, 5 do
			Shape.Box(batch, "Copper", socket * at(pin * 0.055, -0.04, z * 1.3), v(0.025, 0.02, 0.1), 0.004)
		end
	end
	Shape.Box(batch, "Aluminium", socket * at(0.42, 0.06, 0), v(0.05, 0.08, 0.5), 0.012)
	-- Packages, coils and cans on a loose grid that leaves the socket free.
	for column = -4, 4 do
		for row = -2, 2 do
			local x, z = column * 0.25 + random:NextNumber(-0.04, 0.04), row * 0.31 + random:NextNumber(-0.03, 0.03)
			if math.abs(x) < 0.46 and math.abs(z) < 0.52 then
				continue
			end
			Kit.Piece(batch)
			local throw = random:NextNumber()
			local ground = at(x, BOARD_Y - 0.11, z)
			if throw < 0.3 then
				local w, d = random:NextNumber(0.14, 0.2), random:NextNumber(0.16, 0.26)
				Shape.Box(batch, "Black", ground * at(0, 0.04, 0), v(w, 0.06, d), 0.008)
				for pin = -2, 2 do
					Shape.Box(batch, "Aluminium", ground * at(0, 0.015, pin * d / 5.5), v(w + 0.08, 0.015, 0.018), 0.003)
				end
			elseif throw < 0.55 then
				local r, h = random:NextNumber(0.05, 0.09), random:NextNumber(0.12, 0.26)
				Shape.Cylinder(batch, if random:NextNumber() < 0.5 then "Aluminium" else "Black", ground * at(0, h / 2, 0), r, h, { Bevel = 0.012 })
			elseif throw < 0.7 then
				Forms.Turned(batch, "Copper", ground, { 0.05, 0.01, 0.12, 0.01, 0.13, 0.05, 0.12, 0.1, 0.05, 0.1 }, 0.01, 16)
			else
				for part = -1, 1 do
					Shape.Box(batch, if part == 0 then "Orange" else "White", ground * at(part * 0.07, 0.025, random:NextNumber(-0.05, 0.05)), v(0.045, 0.03, 0.09), 0.006)
				end
			end
		end
	end
	for index = 0, 6 do
		local x = -1.1 + index * 0.13
		Kit.Piece(batch)
		Shape.Cable(batch, if index % 3 == 0 then "Red" elseif index % 3 == 1 then "Rubber" else "Yellow", {
			v(x, BOARD_Y - 0.05, -0.6),
			v(x + 0.05, BOARD_Y + 0.14 + 0.03 * (index % 2), -0.82),
			v(x * 0.7 - 0.1, BOARD_Y + 0.28, -1.0),
			v(x * 0.4, BOARD_Y + 0.42, -1.2),
		}, 0.022)
	end
end

-- The lid, its hinge along X at the origin and its outside +Z when it stands up.
local function lid(batch: Batch)
	Kit.Piece(batch)
	local plate = at(0, 0.98, 0)
	Forms.Prism(batch, "White", plate, Forms.Octagon(2.9, 1.9, 0.3), 0.16, 0.05, true)
	Forms.Prism(batch, "Black", plate * turned(0, math.pi, 0), Forms.Octagon(2.5, 1.5, 0.2), 0.05, 0.02)
	-- Its inside is what the camera sees: ribs, a wiring plan and a warning.
	local back = Shape.FlatPatch(plate * turned(0, math.pi, 0) * at(0, 0, 0.05), 2.4, 1.4)
	for _, u in { 0.1, 2.22 } do
		Shape.Plate(batch, "White", back, u, 0.08, u + 0.09, 1.32, 0.07, 0.015)
	end
	Shape.Plate(batch, "Aluminium", back, 0.36, 0.3, 1.5, 1.12, 0.02, 0.006)
	Kit.Mark.Text(batch, back, 0.46, 0.96, "UNIT D-7", { Height = 0.12, From = "Left", Lift = 0.03 })
	Kit.Mark.Text(batch, back, 0.46, 0.78, "BOARD B4  28 V", { Height = 0.075, From = "Left", Lift = 0.03 })
	Kit.Mark.Text(batch, back, 0.46, 0.64, "FIT CHIP FACE UP", { Height = 0.075, From = "Left", Lift = 0.03 })
	Kit.Mark.Barcode(batch, "InkBlack", { Width = 2.4, Height = 1.4, Step = math.huge, At = function(u, w, h) return back.At(u, w, h + 0.03) end }, 0.46, 0.36, 0.8, 0.16)
	Kit.Mark.Warning(batch, "InkYellow", back, 1.86, 0.74, 0.44)
	local front = Shape.FlatPatch(plate * at(0, 0, 0.16), 2.9, 1.9)
	-- A printed label: a dark plate with corner marks, white letters and the number of the board.
	Shape.Plate(batch, "Black", front, 0.24, 0.24, 2.66, 1.66, 0.03, 0.01)
	local label = Kit.Greeble.Part(front, 0, 0, 2.9, 1.9, 0.031)
	for _, u in { 0.36, 2.54 } do
		for _, w in { 0.36, 1.54 } do
			local x, y = if u < 1 then 1 else -1, if w < 1 then 1 else -1
			Kit.Mark.Band(batch, "InkWhite", label, math.min(u, u + 0.2 * x), w - 0.01, math.max(u, u + 0.2 * x), w + 0.01)
			Kit.Mark.Band(batch, "InkWhite", label, u - 0.01, math.min(w, w + 0.2 * y), u + 0.01, math.max(w, w + 0.2 * y))
		end
	end
	Kit.Mark.Text(batch, label, 1.45, 1.12, "D-7", { Height = 0.46, Weight = 0.2, Ink = "InkWhite", Lift = 0.002 })
	Kit.Mark.Band(batch, "InkOrange", label, 0.62, 0.755, 2.28, 0.785)
	Kit.Mark.Text(batch, label, 1.45, 0.58, "HALCYON DECK CREW", { Height = 0.115, Weight = 0.16, Ink = "InkWhite", Lift = 0.002 })
	for side = -1, 1, 2 do
		Shape.Cylinder(batch, "Metal", at(side * 0.95, 0, 0.02) * turned(0, 0, math.pi / 2), 0.09, 0.5, { Bevel = 0.015 })
	end
	-- The stay that holds it.
	Shape.Pipe(batch, "Aluminium", { v(1.34, 0.7, -0.05), v(1.34, -0.02, -0.62) }, 0.035)
end

-- One eye about its own middle, looking along +Z.
local function eye(ring: Batch, lens: Batch)
	Kit.Piece(ring)
	local round = turned(math.pi / 2, 0, 0)
	Forms.Turned(ring, "Black", round, { 0.3, -0.1, 0.52, -0.1, 0.52, 0.16, 0.48, 0.16, 0.48, 0.24, 0.41, 0.24, 0.36, 0.1, 0.36, 0.0 }, 0.012, 48)
	-- A bright rim round the glass and a smooth dish behind it. Teeth and spokes made it a wheel.
	Forms.Turned(ring, "Aluminium", round, { 0.52, 0.1, 0.525, 0.2, 0.46, 0.27, 0.4, 0.25, 0.4, 0.18 }, 0.012, 48)
	Forms.Turned(ring, "Aluminium", round * at(0, 0.03, 0), { 0.385, 0.1, 0.35, 0.03, 0.27, -0.02, 0.25, -0.05 }, 0.008, 48)
	-- The lamp is a small bright square in a dimmer dish, as a diode behind glass is.
	Forms.Turned(lens, "LampWhite", round * at(0, -0.06, 0), { 0.25, 0.05, 0.12, 0.0, 0, 0 }, 0.004, 32)
	Forms.Prism(lens, "LampCold", at(0, 0, -0.04), Forms.Octagon(0.17, 0.17, 0.02), 0.05, 0.01)
	Forms.Turned(lens, "Glass", round, { 0.4, 0.19, 0.3, 0.225, 0.15, 0.245, 0, 0.25 }, 0.002, 32)
	-- The one highlight on the glass, up where the work lamp hangs. No lamp here is small and strong
	-- enough to draw it by itself.
	Forms.Prism(lens, "LampAmber", CFrame.lookAt(v(-0.21, 0.24, 0.222), v(-0.46, 0.52, 1.2)) * turned(0, math.pi, 0) * turned(0, 0, 0.75), Forms.Octagon(0.12, 0.04, 0.015), 0.004, 0.001)
end

-- @param origin Where its foot stands, in the world.
function Robot.Build(parent: Instance, origin: CFrame): Robot
	local model = Instance.new("Model")
	model.Name = "Robot"
	model.Parent = parent
	local put: Forms.PutOptions = { Scale = SCALE, Grain = GRAIN, Name = "Robot" }

	local shell = Kit.Batch(1, 47)
	body(shell)
	arm(shell, -1)
	arm(shell, 1)
	inside(shell)
	age(shell)
	local worn = Forms.Put(shell, model, origin, { Scale = SCALE, Grain = GRAIN, Name = "Robot", Tints = { InkOrange = Color3.new(0.17, 0.135, 0.095), InkRed = Color3.new(0.075, 0.066, 0.056) } })

	local cover = Kit.Batch(1, 12)
	lid(cover)
	local over = Forms.Put(cover, model, origin * at(0, 0.262, -0.142) * turned(rad(-32), 0, 0), put)
	-- Handled every day: as many bare edges as a wall has, and dull and greasy places, but fewer stains.
	for _, part in { worn.White, worn.Yellow, over.White } do
		part:SetMaterialParameter("chip", 0.5)
		part:SetMaterialParameter("dirt", 0.42)
	end

	local bar = Kit.Batch(1, 3)
	for step = -4, 4 do
		Shape.Box(bar, "LampGreen", at(step * 0.145, 2.32, 1.67), v(0.1, 0.11, 0.05), 0.015)
	end
	local bars = Forms.Put(bar, model, origin, { Scale = SCALE, Shadow = false }).LampGreen

	local dots = Kit.Batch(1, 4)
	for _, place in { v(-0.9, 0, 0.35), v(-0.72, 0, 0.35), v(0.8, 0, -0.5), v(0.95, 0, 0.1) } do
		Shape.Box(dots, "LampAmber", at(place + v(0, BOARD_Y - 0.07, 0)), v(0.05, 0.05, 0.05), 0.01)
	end
	local board = Forms.Put(dots, model, origin, { Scale = SCALE, Shadow = false }).LampAmber

	local eyes = {}
	for side = -1, 1, 2 do
		local rest = origin * at(side * EYE_X * SCALE, EYE_Y * SCALE, EYE_Z * SCALE)
		local ring, lens = Kit.Batch(1, 21 + side), Kit.Batch(1, 5)
		eye(ring, lens)
		local parts: { [BasePart]: CFrame } = {}
		local lamp: BasePart? = nil
		for _, set in { Forms.Put(ring, model, rest, put), Forms.Put(lens, model, rest, { Scale = SCALE, Shadow = false, Tints = { LampAmber = Color3.new(1, 0.9, 0.78) }, Glows = { LampAmber = 1.1 } }) } do
			for name, part in set do
				parts[part] = rest:ToObjectSpace(part.CFrame)
				if name == "LampWhite" then
					lamp = part
				elseif name == "Glass" then
					Forms.Clean(part)
				end
			end
		end
		local dish = assert(lamp, "the eye has no lamp")
		local beam = Instance.new("SpotLight")
		beam.Face = Enum.NormalId.Back
		beam.Angle = 110
		beam.Range = 1.6
		beam.Color = Color3.fromRGB(214, 232, 255)
		beam.Shadows = false
		beam.Parent = dish
		table.insert(eyes, { Parts = parts, Rest = rest, Lens = dish, Beam = beam })
	end

	-- What the board gives back to the hands over it.
	local glow = Instance.new("PointLight")
	glow.Color = Color3.fromRGB(190, 220, 255)
	glow.Range = 0.7
	glow.Shadows = false
	glow.Parent = board

	-- One surface, so that it is one part, which is what a hand can hold.
	local small = Kit.Batch(1, 8)
	Shape.Box(small, "Aluminium", CFrame.identity, v(0.5, 0.05, 0.36), 0.012)
	Shape.Box(small, "Aluminium", at(0, 0.045, 0), v(0.28, 0.05, 0.22), 0.012)
	for pin = -5, 5 do
		for side = -1, 1, 2 do
			Shape.Box(small, "Aluminium", at(pin * 0.042, -0.03, side * 0.19), v(0.02, 0.05, 0.05), 0.004)
		end
	end
	local chip = Forms.Put(small, model, origin * SLOT, put).Aluminium
	return {
		Eyes = eyes,
		Glow = glow,
		Bars = bars,
		Board = board,
		Origin = origin,
		Chip = chip,
	} :: Robot
end

-- Points the eyes at a place of the world and lights them, `power` 0 to 1.
function Robot.Look(robot: Robot, target: Vector3?, turn: number, power: number, board: number)
	for _, one in robot.Eyes do
		local frame = one.Rest
		if target ~= nil and turn > 0 then
			-- The eye's front is +Z, and it turns 24 degrees at most.
			local way = one.Rest:VectorToObjectSpace((target - one.Rest.Position).Unit)
			local limit = rad(24)
			local yaw = math.clamp(math.atan2(way.X, way.Z), -limit, limit)
			local pitch = math.clamp(math.asin(math.clamp(way.Y, -1, 1)), -limit, limit)
			frame = one.Rest * turned(0, yaw * turn, 0) * turned(-pitch * turn, 0, 0)
		end
		for part, offset in one.Parts do
			part.CFrame = frame * offset
			if part.Name == "LampWhite" then
				part.EmissiveStrength = 0.5 * power
			elseif part.Name == "LampCold" then
				part.EmissiveStrength = 6 * power
			end
		end
		one.Beam.Brightness = 1.6 * power
	end
	robot.Glow.Brightness = 0.8 * board
	robot.Bars.EmissiveStrength = 3.5 * board
	robot.Board.EmissiveStrength = 6 * board
end

return Robot
