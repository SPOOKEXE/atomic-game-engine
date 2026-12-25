--!strict
-- What lies on the bench and hangs over it. Each is built in decimetres about its own
-- origin, so that a screwdriver has the sides and bevels of one seen close.
local Forms = require(script.Parent.Forms)
local Kit = require(script.Parent.Parent.DerelictKit)

type Batch = Kit.Batch
local v = Vector3.new
local at, turned = CFrame.new, CFrame.Angles
local Shape, Mark = Kit.Shape, Kit.Mark
local QUARTER = math.pi / 2

local Tools = {}

-- Hangs along -Y from its strap at the origin: blade up, orange grip down.
function Tools.Screwdriver(batch: Batch, place: CFrame, long: number, thick: number)
	Kit.Piece(batch)
	local t = thick
	Forms.Turned(batch, "Orange", place, { 0, -1.15, t * 0.8, -1.15, t, -1.0, t, -0.42, t * 0.72, -0.3, t * 0.72, -0.18, t * 0.95, -0.08, t * 0.6, 0.02, 0, 0.02 }, 0.02, 20)
	for flute = 0, 5 do
		local spin = place * turned(0, flute / 6 * math.pi * 2, 0)
		Shape.Box(batch, "Black", spin * at(t * 0.98, -0.72, 0), v(0.025, 0.5, 0.05), 0.008)
	end
	Shape.Cylinder(batch, "Aluminium", place * at(0, long / 2, 0), 0.032, long, { Bevel = 0.004 })
	Forms.Prism(batch, "Aluminium", place * at(0, long, -0.012), { Vector2.new(-0.032, 0), Vector2.new(0.032, 0), Vector2.new(0.05, 0.16), Vector2.new(-0.05, 0.16) }, 0.024, 0.004, true)
end

-- Two jaws up, two bent orange grips down, the pivot at the origin.
function Tools.Pliers(batch: Batch, place: CFrame, long: number)
	for side = -1, 1, 2 do
		Kit.Piece(batch)
		local jaw = { Vector2.new(0, -0.18), Vector2.new(side * 0.2, 0), Vector2.new(side * 0.17, 0.25), Vector2.new(side * 0.05, long), Vector2.new(0, long) }
		if side < 0 then
			-- Outlines turn left.
			local turnedRound = {}
			for index = #jaw, 1, -1 do
				table.insert(turnedRound, jaw[index])
			end
			jaw = turnedRound
		end
		Forms.Prism(batch, "Metal", place * at(0, 0, -0.055), jaw, 0.11, 0.015, true)
		local grip = {}
		for _, p in { v(side * 0.06, -0.12, 0), v(side * 0.2, -0.42, 0), v(side * 0.27, -0.85, 0), v(side * 0.2, -1.32, 0) } do
			table.insert(grip, (place * at(p)).Position)
		end
		Shape.Cable(batch, "Orange", grip, 0.072)
		Shape.Pipe(batch, "Orange", { grip[1], grip[2] }, 0.05)
	end
	Forms.Turned(batch, "Aluminium", place * at(0, 0, 0.05) * turned(QUARTER, 0, 0), { 0.11, 0, 0.11, 0.03, 0.05, 0.03, 0.05, 0.015, 0, 0.015 }, 0.006, 18)
end

-- A spanner with open ends, its middle at the origin.
function Tools.Spanner(batch: Batch, place: CFrame, long: number)
	Kit.Piece(batch)
	Shape.Box(batch, "Metal", place, v(0.17, long, 0.06), 0.018)
	for side = -1, 1, 2 do
		local head = place * at(0, side * long / 2, 0) * turned(0, 0, if side < 0 then math.pi - 0.26 else -0.26)
		for jaw = -1, 1, 2 do
			Forms.Prism(batch, "Metal", head * at(jaw * 0.15, 0.16, -0.045) * turned(0, 0, -jaw * 0.12), Forms.Octagon(0.14, 0.38, 0.05), 0.09, 0.012, true)
		end
		Shape.Box(batch, "Metal", head * at(0, 0.02, 0), v(0.36, 0.16, 0.09), 0.02)
	end
end

-- A thin pick with a knurled steel grip.
function Tools.Pick(batch: Batch, place: CFrame, long: number)
	Kit.Piece(batch)
	Forms.Turned(batch, "Aluminium", place, { 0, -1.0, 0.05, -1.0, 0.065, -0.9, 0.065, -0.05, 0.04, 0.05, 0.02, 0.2, 0.012, long, 0, long }, 0.006, 14)
	for ring = 0, 9 do
		Shape.Cylinder(batch, "Metal", place * at(0, -0.85 + ring * 0.055, 0), 0.071, 0.025, { Bevel = 0.006, Sides = 14 })
	end
end

-- The caged lamp, hanging on its bracket: the origin is where the bracket meets the wall, +Z
-- into the room. Answers the middle of the glass, in decimetres.
function Tools.CagedLamp(batch: Batch, place: CFrame): Vector3
	Kit.Piece(batch)
	Forms.Prism(batch, "Black", place, Forms.Octagon(0.9, 1.2, 0.12), 0.1, 0.03)
	for _, p in { v(-0.32, 0.45, 0.1), v(0.32, 0.45, 0.1), v(-0.32, -0.45, 0.1), v(0.32, -0.45, 0.1) } do
		Shape.Screw(batch, "Metal", place * at(p), 0.055)
	end
	local function to(x: number, y: number, z: number): Vector3
		return (place * at(x, y, z)).Position
	end
	Shape.Pipe(batch, "Metal", { to(0, 0.2, 0.08), to(0, 0.2, 0.3), to(0, 0.62, 0.55), to(0, 0.62, 0.85), to(0, 0.1, 0.85) }, 0.065, { Bend = 0.22 })
	local head = place * at(0, 0, 0.85)
	Forms.Turned(batch, "Metal", head, { 0, -0.22, 0.38, -0.22, 0.38, -0.3, 0.46, -0.3, 0.42, -0.12, 0.28, -0.02, 0.28, 0.1, 0.12, 0.14, 0.12, 0.22, 0, 0.22 }, 0.015, 32)
	for fin = 0, 11 do
		local spin = head * turned(0, fin / 12 * math.pi * 2, 0)
		Shape.Box(batch, "Metal", spin * at(0.3, 0.02, 0), v(0.1, 0.14, 0.03), 0.008)
	end
	-- The cage: eight bars that meet under the glass and three hoops.
	local bottom = head * at(0, -1.45, 0)
	for bar = 0, 7 do
		local spin = head * turned(0, (bar + 0.5) / 8 * math.pi * 2, 0)
		local line = {}
		for _, p in { v(0.41, -0.28, 0), v(0.44, -0.6, 0), v(0.44, -1.0, 0), v(0.33, -1.34, 0), v(0.06, -1.46, 0) } do
			table.insert(line, (spin * at(p)).Position)
		end
		Shape.Cable(batch, "Aluminium", line, 0.024)
	end
	for _, y in { -0.55, -0.82, -1.09 } do
		local hoop = {}
		for step = 0, 24 do
			local angle = step / 24 * math.pi * 2
			table.insert(hoop, (head * at(math.cos(angle) * 0.445, y, math.sin(angle) * 0.445)).Position)
		end
		local frames, along = Shape.Frames(hoop, true)
		Shape.Sweep(batch, "Aluminium", frames, along, Shape.RoundedOutline(0.05, 0.05, 0.024, 2))
	end
	Shape.Cylinder(batch, "Metal", bottom, 0.08, 0.05)
	return (head * at(0, -0.8, 0)).Position
end

-- The glass of that lamp and the bright coil in it.
function Tools.LampGlass(batch: Batch, middle: Vector3)
	Forms.Turned(batch, "LampWhite", at(middle), { 0, -0.5, 0.2, -0.46, 0.3, -0.3, 0.3, 0.4, 0, 0.5 }, 0.05, 28)
end

-- A yellow meter that leans back, its foot at the origin, its face +Z.
function Tools.Meter(batch: Batch, place: CFrame)
	local body = place * turned(-0.2, 0, 0)
	Kit.Piece(batch)
	Forms.Prism(batch, "Yellow", body * at(0, 0.95, -0.25), Forms.Octagon(1.35, 1.9, 0.16), 0.5, 0.06, true)
	Forms.Prism(batch, "Black", body * at(0, 0.95, 0.24), Forms.Octagon(1.12, 1.66, 0.1), 0.05, 0.015)
	local face = Shape.FlatPatch(body * at(0, 1.4, 0.29), 0.96, 0.62)
	Shape.Plate(batch, "Aluminium", face, -0.03, -0.03, 0.99, 0.65, 0.02, 0.008)
	Mark.Band(batch, "InkWhite", Shape.FlatPatch(body * at(0, 1.4, 0.312), 0.96, 0.62), 0.03, 0.03, 0.93, 0.59)
	local dial = Shape.FlatPatch(body * at(0, 1.4, 0.317), 0.96, 0.62)
	for tick = -10, 10 do
		local angle = QUARTER - tick * 0.085
		local inner = if tick % 5 == 0 then 0.36 else 0.4
		local a, b = Vector2.new(0.48 + math.cos(angle) * inner, 0.07 + math.sin(angle) * inner), Vector2.new(0.48 + math.cos(angle) * 0.45, 0.07 + math.sin(angle) * 0.45)
		local middle = (a + b) / 2
		Shape.Box(batch, "InkBlack", dial.At(middle.X, middle.Y, 0) * turned(0, 0, angle), v((b - a).Magnitude, if tick % 5 == 0 then 0.012 else 0.006, 0.002), 0.0005)
	end
	Mark.Text(batch, dial, 0.48, 0.24, "V", { Height = 0.08, Lift = 0.003 })
	Shape.Box(batch, "InkRed", dial.At(0.38, 0.27, 0.012) * turned(0, 0, 0.45), v(0.009, 0.46, 0.003), 0.0008)
	Forms.Turned(batch, "Metal", body * at(0, 1.13, 0.31) * turned(QUARTER, 0, 0), { 0.05, 0, 0.05, 0.03, 0, 0.03 }, 0.006, 14)
	-- The knob, its scale and the two sockets.
	local knob = body * at(0, 0.62, 0.29)
	Forms.Turned(batch, "Black", knob * turned(QUARTER, 0, 0), { 0.24, 0, 0.24, 0.05, 0.19, 0.06, 0.18, 0.16, 0, 0.16 }, 0.012, 30)
	Shape.Box(batch, "White", knob * at(0, 0.02, 0.17) * turned(0, 0, 0.5), v(0.035, 0.32, 0.03), 0.008)
	for tick = 0, 15 do
		local spin = knob * turned(0, 0, tick / 16 * math.pi * 2)
		Shape.Box(batch, "InkWhite", spin * at(0, 0.31, 0.004), v(0.01, 0.05, 0.003), 0.0008)
	end
	for side = -1, 1, 2 do
		Forms.Turned(batch, if side > 0 then "Red" else "Black", body * at(side * 0.2, 0.22, 0.28) * turned(QUARTER, 0, 0), { 0.075, 0, 0.075, 0.1, 0.03, 0.1, 0.03, 0.03, 0, 0.03 }, 0.01, 16)
	end
	-- The wire stand it leans on.
	Shape.Pipe(batch, "Aluminium", {
		(body * at(-0.7, 0.95, 0)).Position,
		(place * at(-0.74, 0.05, -0.95)).Position,
		(place * at(0.74, 0.05, -0.95)).Position,
		(body * at(0.7, 0.95, 0)).Position,
	}, 0.035, { Bend = 0.12, Sides = 8 })
	Mark.Text(batch, Shape.FlatPatch(body * at(-0.36, 0.98, 0.29), 0.4, 0.1), 0.2, 0.05, "M-9", { Height = 0.06, Ink = "InkWhite", Lift = 0.004 })
end

-- An open steel tray of small parts, its near left corner of the floor at the origin.
function Tools.Tray(batch: Batch, place: CFrame)
	local random = batch.Random
	local wide, deep = 1.9, 1.3
	Kit.Piece(batch)
	Shape.Box(batch, "Metal", place * at(wide / 2, 0.03, -deep / 2), v(wide, 0.06, deep), 0.01)
	for column = 0, 3 do
		Shape.Box(batch, "Metal", place * at(column * wide / 3, 0.17, -deep / 2), v(0.045, 0.3, deep + 0.045), 0.012)
	end
	for row = 0, 2 do
		Shape.Box(batch, "Metal", place * at(wide / 2, 0.17, -row * deep / 2), v(wide, 0.3, 0.045), 0.012)
	end
	local function cell(column: number, row: number): CFrame
		return place * at((column + 0.5) * wide / 3, 0.06, -(row + 0.5) * deep / 2)
	end
	-- Bearing balls.
	for _ = 1, 9 do
		local x, z = random:NextNumber(-0.22, 0.22), random:NextNumber(-0.22, 0.22)
		Shape.Tank(batch, "Aluminium", cell(0, 0) * at(x, 0.06 + random:NextNumber(0, 0.06), z), 0.06, 0.084, 10)
	end
	-- Coils of copper.
	for index = 0, 3 do
		Kit.Piece(batch)
		local coil = cell(1, 0) * at((index % 2 - 0.5) * 0.28, 0.08, (index // 2 - 0.5) * 0.28)
		for wind = 0, 8 do
			Shape.Box(batch, "Copper", coil * turned(0, wind / 9 * math.pi * 2, 0) * at(0.085, 0, 0), v(0.085, 0.11, 0.03), 0.01)
		end
	end
	-- Fuses, screws, washers and rods.
	for index = 0, 4 do
		local fuse = cell(2, 0) * at(0, 0.05 + 0.05 * (index % 2), -0.2 + index * 0.1) * turned(0, random:NextNumber(-0.2, 0.2), QUARTER)
		Shape.Cylinder(batch, "White", fuse, 0.045, 0.3, { Sides = 12 })
		Shape.Cylinder(batch, "Aluminium", fuse * at(0, 0.17, 0), 0.05, 0.07, { Sides = 12 })
		Shape.Cylinder(batch, "Aluminium", fuse * at(0, -0.17, 0), 0.05, 0.07, { Sides = 12 })
	end
	for _ = 1, 12 do
		local lying = cell(0, 1) * at(random:NextNumber(-0.18, 0.18), random:NextNumber(0.04, 0.12), random:NextNumber(-0.18, 0.18)) * turned(0, random:NextNumber(0, 6), QUARTER + random:NextNumber(-0.2, 0.2))
		Shape.Cylinder(batch, "Metal", lying, 0.022, 0.24, { Sides = 8 })
		Shape.Cylinder(batch, "Metal", lying * at(0, 0.13, 0), 0.05, 0.045, { Sides = 6 })
	end
	for index = 1, 9 do
		Forms.Turned(batch, if index % 4 == 0 then "Red" else "Rubber", cell(1, 1) * at(random:NextNumber(-0.18, 0.18), 0.02 + index * 0.012, random:NextNumber(-0.18, 0.18)) * turned(random:NextNumber(-0.3, 0.3), 0, random:NextNumber(-0.3, 0.3)), { 0.05, 0, 0.1, 0, 0.1, 0.045, 0.05, 0.045, 0.05, 0 }, 0.012, 12)
	end
	for index = 0, 5 do
		Shape.Box(batch, "Aluminium", cell(2, 1) * at(-0.2 + index * 0.08, 0.05, 0) * turned(0, random:NextNumber(-0.1, 0.1), 0), v(0.05, 0.05, 0.5), 0.01)
	end
end

-- The orange tool case, its middle of the foot at the origin, its front +Z.
function Tools.Case(batch: Batch, place: CFrame)
	Kit.Piece(batch)
	Shape.Box(batch, "Black", place * at(0, 0.12, 0), v(3.5, 0.24, 1.75), 0.05)
	Shape.Box(batch, "Orange", place * at(0, 0.75, 0), v(3.42, 1.1, 1.68), 0.1)
	Kit.Piece(batch)
	Shape.Box(batch, "Yellow", place * at(0, 1.48, 0), v(3.5, 0.4, 1.76), 0.13)
	Shape.Box(batch, "Black", place * at(0, 1.28, 0), v(3.46, 0.05, 1.72), 0.012)
	for side = -1, 1, 2 do
		local latch = place * at(side * 1.0, 1.2, 0.87)
		Shape.Box(batch, "Metal", latch, v(0.36, 0.5, 0.12), 0.03)
		Shape.Box(batch, "Aluminium", latch * at(0, 0.02, 0.07), v(0.22, 0.26, 0.05), 0.015)
		Shape.Box(batch, "Black", place * at(side * 1.0, 1.74, 0) * turned(0, 0, 0), v(0.24, 0.12, 0.3), 0.04)
		Shape.Box(batch, "Black", place * at(side * 1.35, 1.7, 0), v(0.12, 0.05, 1.6), 0.015)
	end
	Shape.Pipe(batch, "Black", { (place * at(-1.0, 1.76, 0)).Position, (place * at(-1.0, 1.98, 0)).Position, (place * at(1.0, 1.98, 0)).Position, (place * at(1.0, 1.76, 0)).Position }, 0.085, { Bend = 0.14 })
	local face = Shape.FlatPatch(place * at(0, 0.7, 0.84), 3.2, 0.9)
	Kit.Mark.Label(batch, face, 1.6, 0.42, "MOTH 6", { Height = 0.3, Plate = "Black" })
	Mark.Text(batch, Shape.FlatPatch(place * at(0, 1.5, 0.88), 3.2, 0.3), 1.6, 0.15, "HAND TOOLS", { Height = 0.13, Lift = 0.008 })
end

-- A steel flask and a mug, for the edge of the picture.
function Tools.Flask(batch: Batch, place: CFrame)
	Kit.Piece(batch)
	Forms.Turned(batch, "Sage", place, { 0, 0, 0.42, 0, 0.42, 1.35, 0.4, 1.4, 0, 1.4 }, 0.03, 36)
	Forms.Turned(batch, "Aluminium", place * at(0, 1.38, 0), { 0.4, 0, 0.42, 0.04, 0.42, 0.24, 0.2, 0.36, 0.2, 0.44, 0, 0.44 }, 0.02, 36)
	Forms.Turned(batch, "Copper", place * at(0, 1.8, 0), { 0, 0, 0.24, 0, 0.24, 0.16, 0, 0.18 }, 0.03, 28)
end

function Tools.Mug(batch: Batch, place: CFrame)
	Kit.Piece(batch)
	Forms.Turned(batch, "Sage", place, { 0, 0, 0.38, 0, 0.4, 0.85, 0.36, 0.85, 0.35, 0.5, 0, 0.5 }, 0.018, 36)
	Shape.Pipe(batch, "Metal", { (place * at(-0.38, 0.7, 0)).Position, (place * at(-0.62, 0.7, 0)).Position, (place * at(-0.62, 0.2, 0)).Position, (place * at(-0.38, 0.2, 0)).Position }, 0.04, { Bend = 0.1 })
end

-- A little blue clamp with a steel screw, that holds a coil for later.
function Tools.Clamp(batch: Batch, place: CFrame)
	Kit.Piece(batch)
	Shape.Box(batch, "Metal", place * at(0, 0.05, 0), v(0.9, 0.1, 1.5), 0.025)
	Shape.Box(batch, "White", place * at(0, 0.45, -0.3), v(0.5, 0.72, 0.42), 0.04)
	Shape.Box(batch, "White", place * at(0, 0.3, 0.42), v(0.5, 0.42, 0.36), 0.04)
	Shape.Cylinder(batch, "Aluminium", place * at(0, 1.1, -0.3), 0.13, 0.7, { Bevel = 0.01 })
	for wind = 0, 8 do
		Shape.Cylinder(batch, "Aluminium", place * at(0, 0.84 + wind * 0.062, -0.3), 0.165, 0.032, { Bevel = 0.012 })
	end
	Shape.Box(batch, "Metal", place * at(0, 1.55, -0.3), v(0.44, 0.36, 0.44), 0.05)
	for wind = -5, 5 do
		Shape.Cylinder(batch, "Copper", place * at(wind * 0.066, 0.68, 0.42) * turned(0, 0, QUARTER), 0.2, 0.056, { Bevel = 0.02 })
	end
	for _, z in { -0.62, 0.66 } do
		Shape.Screw(batch, "Metal", place * at(0.3, 0.1, z) * turned(-QUARTER, 0, 0), 0.075)
	end
end

return Tools
