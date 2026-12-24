--!strict
-- The workshop of shots 12 and 13: a bench under a porthole, everything within reach of one
-- caged lamp. The astronaut stands at the origin with the floor at y = 0 and looks to -Z.
local Forms = require(script.Parent.Forms)
local Kit = require(script.Parent.Parent.DerelictKit)
local Robot = require(script.Parent.Robot)
local Tools = require(script.Parent.Tools)

type Batch = Kit.Batch
local v = Vector3.new
local at, turned = CFrame.new, CFrame.Angles
local rad, QUARTER = math.rad, math.pi / 2
local Shape, Mark = Kit.Shape, Kit.Mark

local BACK, LEFT, RIGHT, TOP = -1.05, -1.3, 1.5, 2.55
local BENCH = 0.86
local BENCH_FRONT = -0.27
-- The end wall is what both cameras look at: its frame has +Z into the room and +X to the front.
local ENDWALL = at(RIGHT, 0, 0) * turned(0, -QUARTER, 0)
local PORT = v(-0.42, 1.5, 0)
local PORT_RADIUS = 0.27
local LAMP = at(0.93, 1.72, BACK + 0.03)
local SCREEN = at(0.36, 1.52, BACK + 0.02)
local RACK = ENDWALL * at(0.38, 1.42, 0.01)
-- A second one beside the screen, an arm's length from the camera of shot 12.
local NEAR_RACK = at(-0.115, 1.47, BACK + 0.012)
-- The wall at the astronaut's back, of which shot 12 sees a strip past the backpack.
local FRONT = at(0, 0, 1.75) * turned(0, math.pi, 0)
-- Lamps that burn behind what is filmed: on that wall, and under the lip of the bench for shot 13.
local WALL_LAMP = FRONT * at(-0.9, 1.72, 0.01)
-- The lamp the astronaut works by: its head on a jointed arm, an arm's length behind the hands,
-- and what it shines on.
local WORK_AT, WORK_ON = v(0.06, 1.62, -0.84), v(0.1, 1.03, -0.47)
local LOW_LAMP = at(0.43, 0.768, BENCH_FRONT - 0.01)

-- Linear light, as the engine takes it. The kit's sage is a mint green: this makes it the grey
-- olive of old machines. Grime is a dark brown wash.
local OLIVE, GRIME = Color3.new(0.72, 0.6, 0.5), Color3.new(0.035, 0.027, 0.02)

local Shop = {
	-- The robot's foot. It looks past the astronaut's left hand, to the camera of shot 12.
	RobotAt = at(0.05, BENCH + 0.012, -0.5) * turned(0, rad(-62), 0),
}

-- Riveted metal panels over a rectangle of a wall, whose frame has +Z into the room. No two
-- columns part at the same height. Soot lies in the joins and runs down from them.
local function panels(batch: Batch, wall: CFrame, from: number, to: number, low: number, high: number)
	local random = batch.Random
	local columns = math.max(1, math.round((to - from) / 0.5))
	local wide = (to - from) / columns
	for column = 0, columns - 1 do
		local rows = math.max(1, math.round((high - low) / 0.62))
		local bottom = low
		for row = 1, rows do
			local top = if row == rows then high else low + (high - low) * row / rows + random:NextNumber(-0.09, 0.09)
			local tall = top - bottom
			local ground = Shape.FlatPatch(wall * at(from + (column + 0.5) * wide, (top + bottom) / 2, -0.012), wide, tall)
			Kit.Piece(batch)
			Forms.Sooty(batch, "Sage", ground, 0.005, 0.005, wide - 0.005, tall - 0.005, 0.014, 0.07)
			local face = Kit.Greeble.Part(ground, 0, 0, wide, tall, 0.014)
			local across, up = math.max(2, math.round(wide / 0.11)), math.max(2, math.round(tall / 0.13))
			for step = 0, across do
				for _, w in { 0.024, tall - 0.024 } do
					Forms.Rivet(batch, "Metal", face.At(0.024 + (wide - 0.048) * step / across, w, 0), 0.0065)
				end
			end
			for step = 1, up - 1 do
				for _, u in { 0.024, wide - 0.024 } do
					Forms.Rivet(batch, "Metal", face.At(u, 0.024 + (tall - 0.048) * step / up, 0), 0.0065)
				end
			end
			-- Grime along the lower join, and what ran down from the upper one.
			local start = random:NextNumber(0.01, wide * 0.3)
			Mark.Band(batch, "InkOrange", face, start, 0.004, random:NextNumber(wide * 0.6, wide - 0.01), random:NextNumber(0.012, 0.024))
			for _ = 1, 3 do
				local u, long = random:NextNumber(0.03, wide - 0.03), random:NextNumber(0.05, math.min(0.26, tall * 0.6))
				Mark.Band(batch, "InkOrange", face, u, tall - 0.006 - long, u + random:NextNumber(0.003, 0.009), tall - 0.006)
			end
			bottom = top
		end
	end
end

-- A dark post with its row of bolts.
local function post(batch: Batch, wall: CFrame, x: number, low: number)
	Kit.Piece(batch)
	Shape.Box(batch, "Metal", wall * at(x, (low + TOP) / 2, 0.03), v(0.065, TOP - low, 0.07), 0.008)
	for y = low + 0.12, TOP, 0.21 do
		Shape.Screw(batch, "Metal", wall * at(x, y, 0.065), 0.009)
	end
end

local function rail(batch: Batch, wall: CFrame, from: number, to: number, y: number)
	Kit.Piece(batch)
	Shape.Box(batch, "Aluminium", wall * at((from + to) / 2, y, 0.022), v(to - from, 0.075, 0.03), 0.006)
	for _, x in { from + 0.03, to - 0.03 } do
		Shape.Screw(batch, "Metal", wall * at(x, y, 0.037), 0.01)
	end
end

local function porthole(batch: Batch)
	-- A square plate, a bolted ring, and a deep dark throat with the pane in it.
	local side = 0.4
	Kit.Piece(batch)
	Forms.Web(batch, "Black", function(u: number, w: number, h: number): Vector3
		return ENDWALL:PointToWorldSpace(v(PORT.X - side + u, PORT.Y - side + w, h))
	end, side * 2, side * 2, 0.03, 1, Vector2.new(0.76, 0.76))
	local middle = ENDWALL * at(PORT)
	local ring = middle * turned(QUARTER, 0, 0)
	Kit.Piece(batch)
	Forms.Turned(batch, "Aluminium", ring, { 0.38, 0, 0.38, 0.045, 0.3, 0.055, 0.3, 0.03 }, 0.006, 64)
	Forms.Turned(batch, "Rubber", ring, { 0.305, 0.02, 0.3, 0.05, 0.282, 0.05, 0.276, 0.0 }, 0.006, 48)
	Forms.Turned(batch, "Metal", ring, { 0.282, 0.03, 0.272, -0.02, PORT_RADIUS, -0.04, PORT_RADIUS, -0.2 }, 0.004, 48)
	for bolt = 0, 11 do
		local spin = middle * turned(0, 0, (bolt + 0.5) / 12 * math.pi * 2)
		Shape.Screw(batch, "Metal", spin * at(0.341, 0, 0.05), 0.016)
		-- Cuts between the pieces of the ring.
		if bolt % 2 == 0 then
			Shape.Box(batch, "Black", spin * turned(0, 0, math.pi / 12) * at(0.341, 0, 0.047), v(0.082, 0.005, 0.012), 0.001)
		end
	end
	return side
end

local function room(batch: Batch)
	local backWall = at(0, 0, BACK)
	-- The back wall, of which the cameras see what lies right of the robot.
	Shape.Box(batch, "Black", backWall * at((LEFT + RIGHT) / 2, TOP / 2, -0.07), v(RIGHT - LEFT, TOP, 0.05), 0.004)
	panels(batch, backWall, -0.32, RIGHT, BENCH, TOP)
	panels(batch, backWall, LEFT, -0.32, BENCH, TOP)
	for _, x in { -0.3, 0.7, 1.16 } do
		post(batch, backWall, x, BENCH)
	end
	rail(batch, backWall, -0.26, 0.66, 1.2)
	rail(batch, backWall, 0.74, 1.12, 1.98)

	local side = porthole(batch)
	Shape.Box(batch, "Black", ENDWALL * at((BACK + PORT.X + side) / 2, BENCH / 2, -0.03), v(PORT.X + side - BACK, BENCH, 0.05), 0.004)
	Shape.Box(batch, "Black", ENDWALL * at((PORT.X + side + 1.75) / 2, TOP / 2, -0.07), v(1.75 - PORT.X - side, TOP, 0.05), 0.004)
	-- Black behind the joins, or the stars would show through them.
	for _, one in {
		{ BACK, PORT.X - side, BENCH, TOP },
		{ PORT.X - side, PORT.X + side, PORT.Y + side, TOP },
		{ PORT.X - side, PORT.X + side, BENCH, PORT.Y - side },
	} do
		Shape.Box(batch, "Black", ENDWALL * at((one[1] + one[2]) / 2, (one[3] + one[4]) / 2, -0.05), v(one[2] - one[1] + 0.02, one[4] - one[3] + 0.02, 0.03), 0.002)
	end
	panels(batch, ENDWALL, BACK, PORT.X - side, BENCH, TOP)
	panels(batch, ENDWALL, PORT.X - side, PORT.X + side, PORT.Y + side, TOP)
	panels(batch, ENDWALL, PORT.X - side, PORT.X + side, BENCH, PORT.Y - side)
	panels(batch, ENDWALL, PORT.X + side, 1.75, 0, TOP)
	for _, x in { PORT.X + side + 0.02, 0.76, 1.3 } do
		post(batch, ENDWALL, x, 0)
	end
	rail(batch, ENDWALL, 0.04, 0.72, 1.02)
	-- Louvred air units low on the end wall, with their labels.
	for index = 0, 1 do
		Kit.Piece(batch)
		local unit = Shape.FlatPatch(ENDWALL * at(0.4 + index * 0.66, 0.5, 0.01), 0.56, 0.86)
		Shape.Plate(batch, "Sage", unit, 0, 0, unit.Width, unit.Height, 0.05, 0.012)
		Kit.Greeble.Vent(batch, "Metal", Kit.Greeble.Part(unit, 0.06, 0.08, 0.5, 0.64, 0.05), 0.045)
		Mark.Label(batch, Kit.Greeble.Part(unit, 0, 0, unit.Width, unit.Height, 0.05), 0.28, 0.75, `AIR B{index + 2}`, { Height = 0.05, Plate = "Black" })
	end
	-- Pipes stand in the corner, and two run along the back of the bench.
	Kit.Piece(batch)
	for index, pipe in { { "Copper", 0.05, 0.02 }, { "Black", 0.12, 0.028 } } do
		local out, radius = pipe[2] :: number, pipe[3] :: number
		Shape.Pipe(batch, pipe[1] :: string, { v(RIGHT - 0.07, BENCH, BACK + out), v(RIGHT - 0.07, TOP, BACK + out) }, radius, { Sides = 18 })
		for step = 0, 2 do
			Shape.Collar(batch, "Aluminium", v(RIGHT - 0.07, 1.2 + step * 0.5 + index * 0.02, BACK + out), Vector3.yAxis, radius * 1.05, 0.035)
		end
	end
	for index, pipe in { { "Copper", 1.035, 0.016 }, { "Metal", 0.985, 0.022 } } do
		local y, radius = pipe[2] :: number, pipe[3] :: number
		Shape.Pipe(batch, pipe[1] :: string, { v(LEFT, y, BACK + 0.12), v(RIGHT, y, BACK + 0.12) }, radius, { Sides = 20 })
		for step = 0, 3 do
			Shape.Collar(batch, "Aluminium", v(-0.5 + step * 0.6 + index * 0.03, y, BACK + 0.12), Vector3.xAxis, radius * 1.05, 0.035)
		end
	end
	-- High up a black and a copper pipe run along the back wall, turn the corner and cross the
	-- end wall over the porthole. Bolted posts and a rail carry them.
	for index, pipe in { { "Black", 1.96, 0.026 }, { "Copper", 2.035, 0.02 } } do
		local y, radius = pipe[2] :: number, pipe[3] :: number
		local out = 0.1
		Kit.Piece(batch)
		Shape.Pipe(batch, pipe[1] :: string, { v(LEFT, y, BACK + out), v(RIGHT - out, y, BACK + out), v(RIGHT - out, y, 1.76) }, radius, { Sides = 18, Bend = 0.09 })
		for step = 0, 3 do
			Shape.Collar(batch, "Aluminium", v(-0.75 + step * 0.62 + index * 0.05, y, BACK + out), Vector3.xAxis, radius * 1.25, 0.045)
			Shape.Collar(batch, "Aluminium", v(RIGHT - out, y, -0.78 + step * 0.52 + index * 0.05), Vector3.zAxis, radius * 1.25, 0.045)
		end
	end
	rail(batch, ENDWALL, -0.95, 1.6, 1.915)
	post(batch, backWall, -0.93, BENCH)
	-- The strip between porthole and rack: a conduit with its boxes.
	Kit.Piece(batch)
	Shape.Pipe(batch, "Aluminium", { ENDWALL:PointToWorldSpace(v(0.055, 1.02, 0.035)), ENDWALL:PointToWorldSpace(v(0.055, 1.9, 0.035)) }, 0.011, { Sides = 12, Caps = false })
	for _, y in { 1.16, 1.78 } do
		Shape.Box(batch, "Black", ENDWALL * at(0.055, y, 0.035), v(0.055, 0.08, 0.05), 0.006)
	end
	-- Under the rack: a fuse box, a small vent, and the cables between them.
	Kit.Piece(batch)
	local low = Shape.FlatPatch(ENDWALL * at(0.38, 1.0, 0.01), 0.66, 0.2)
	Shape.Plate(batch, "Black", low, 0.02, 0.02, 0.25, 0.19, 0.05, 0.006)
	for index = 0, 3 do
		Shape.Box(batch, if index == 1 then "Red" else "Aluminium", low.At(0.06 + index * 0.05, 0.12, 0.056), v(0.022, 0.05, 0.02), 0.003)
	end
	Kit.Greeble.Vent(batch, "Aluminium", Kit.Greeble.Part(low, 0.4, 0.02, 0.64, 0.19), 0.03)
	for index = 0, 2 do
		Shape.Cable(batch, if index == 1 then "Red" else "Rubber", { low.At(0.25, 0.05 + index * 0.04, 0.02).Position, low.At(0.32, 0.03 + index * 0.05, 0.035).Position, low.At(0.4, 0.06 + index * 0.04, 0.02).Position }, 0.006)
	end
	panels(batch, FRONT, -RIGHT, -0.3, 0, TOP)
	post(batch, FRONT, -1.28, 0)
	rail(batch, FRONT, -1.24, -0.32, 1.3)
	Kit.Piece(batch)
	local locker = Shape.FlatPatch(FRONT * at(-0.86, 0.8, 0.01), 0.56, 0.8)
	Shape.Plate(batch, "Orange", locker, 0, 0, locker.Width, locker.Height, 0.16, 0.015)
	Kit.Greeble.Vent(batch, "Metal", Kit.Greeble.Part(locker, 0.08, 0.1, 0.48, 0.34, 0.16), 0.03)
	Mark.Label(batch, Kit.Greeble.Part(locker, 0, 0, locker.Width, locker.Height, 0.16), 0.28, 0.6, "SPARES", { Height = 0.06, Plate = "Black" })
	-- What the cameras have at their back is only there to give back light.
	Kit.Piece(batch)
	Shape.Box(batch, "Sage", at(LEFT - 0.03, TOP / 2, 0.35), v(0.06, TOP, 2.8), 0.01)
	Shape.Box(batch, "Metal", at((LEFT + RIGHT) / 2, TOP + 0.03, 0.35), v(RIGHT - LEFT, 0.06, 2.8), 0.01)
	Shape.Box(batch, "DiamondPlate", at((LEFT + RIGHT) / 2, -0.03, 0.35), v(RIGHT - LEFT, 0.06, 2.8), 0.004)
	Shape.Box(batch, "Metal", at((LEFT + RIGHT) / 2, TOP / 2, 1.78), v(RIGHT - LEFT, TOP, 0.06), 0.01)
	-- The cables of the screen hang in a bow beside it.
	for index = 0, 3 do
		local x, z = SCREEN.X - 0.29 + index * 0.014, BACK + 0.09 + index * 0.008
		Shape.Cable(batch, if index % 2 == 0 then "Copper" else "Rubber", {
			v(SCREEN.X - 0.2, 1.58 - index * 0.022, BACK + 0.08),
			v(x, 1.52, z),
			v(x, 1.36, z),
			v(SCREEN.X - 0.2 + index * 0.02, 1.28 - index * 0.012, z),
			v(SCREEN.X, 1.265 - index * 0.012, BACK + 0.04),
		}, 0.0075)
	end
end

-- A louvred air unit on the wall beside the visor of shot 13. The frame of shot 12 would cut
-- through its slats, so it is a batch of its own that only shot 13 shows.
local function airUnit(batch: Batch)
	Kit.Piece(batch)
	local unit = Shape.FlatPatch(at(-0.63, 1.5, BACK), 0.5, 0.62)
	Shape.Plate(batch, "Sage", unit, 0, 0, unit.Width, unit.Height, 0.035, 0.008)
	Kit.Greeble.Vent(batch, "Sage", Kit.Greeble.Part(unit, 0.04, 0.05, 0.46, 0.42, 0.035), 0.022)
	Mark.Label(batch, Kit.Greeble.Part(unit, 0, 0, unit.Width, unit.Height, 0.035), 0.3, 0.52, "AIR B1", { Height = 0.04, Plate = "Black" })
	for _, u in { 0.03, 0.47 } do
		for _, w in { 0.03, 0.59 } do
			Shape.Screw(batch, "Metal", unit.At(u, w, 0.035), 0.009)
		end
	end
end

local function bench(batch: Batch)
	local middle, deep = (BENCH_FRONT + BACK) / 2, BENCH_FRONT - BACK
	Kit.Piece(batch)
	Shape.Box(batch, "Metal", at((LEFT + RIGHT) / 2, BENCH - 0.03, middle), v(RIGHT - LEFT, 0.06, deep), 0.008)
	Shape.Box(batch, "Aluminium", at((LEFT + RIGHT) / 2, BENCH - 0.025, BENCH_FRONT + 0.012), v(RIGHT - LEFT, 0.07, 0.024), 0.006)
	Shape.Box(batch, "White", at((LEFT + RIGHT) / 2, BENCH + 0.03, BACK + 0.09), v(RIGHT - LEFT, 0.06, 0.18), 0.008)
	for index = 0, 3 do
		Kit.Piece(batch)
		Shape.Box(batch, "Sage", at(-0.95 + index * 0.7, BENCH - 0.26, BENCH_FRONT - 0.05), v(0.67, 0.36, 0.05), 0.01)
		Shape.Pipe(batch, "Metal", { v(-1.1 + index * 0.7, BENCH - 0.18, BENCH_FRONT - 0.03), v(-1.1 + index * 0.7, BENCH - 0.18, BENCH_FRONT + 0.03), v(-0.8 + index * 0.7, BENCH - 0.18, BENCH_FRONT + 0.03), v(-0.8 + index * 0.7, BENCH - 0.18, BENCH_FRONT - 0.03) }, 0.008)
	end
end

-- The cutting mat: dark green rubber with a pale printed grid, two and a half and ten centimetres
-- apart, and marks for each centimetre along its front. A finer grid would blur into a lawn.
local function mat(parent: Instance, origin: CFrame)
	local sheet = Kit.Batch(1, 72)
	local wide, deep = 1.5, 0.56
	local place = at(0.12, BENCH, BENCH_FRONT - 0.03 - deep / 2)
	Forms.Prism(sheet, "Rubber", place * turned(-QUARTER, 0, 0), Forms.Octagon(wide, deep, 0.015), 0.004, 0.001)
	Forms.Put(sheet, parent, origin, { Name = "Mat", Tints = { Rubber = Color3.new(0.3, 0.75, 0.5) } })
	local lines = Kit.Batch(1, 73)
	local ground = Shape.FlatPatch(place * at(0, 0.0043, 0) * turned(-QUARTER, 0, 0), wide, deep)
	local function line(u0: number, w0: number, u1: number, w1: number)
		Mark.Band(lines, "InkYellow", ground, u0, w0, u1, w1)
	end
	local step = 0.025
	for u = 1, math.floor((wide - 0.02) / step) do
		local half = if u % 4 == 0 then 0.0007 else 0.0003
		line(u * step - half, 0.025, u * step + half, deep - 0.025)
	end
	for w = 1, math.floor((deep - 0.02) / step) do
		local half = if w % 4 == 0 then 0.0007 else 0.0003
		line(0.025, w * step - half, wide - 0.025, w * step + half)
	end
	for u = 3, 147 do
		line(u / 100 - 0.0003, 0.012, u / 100 + 0.0003, if u % 5 == 0 then 0.024 else 0.018)
	end
	Forms.Put(lines, parent, origin, { Name = "Mat", Shadow = false, Tints = { InkYellow = Color3.new(0.095, 0.12, 0.055) } })
end

-- A small green screen with an exploded drawing of the robot's lid.
local function screen(parent: Instance, origin: CFrame)
	local place = CFrame.identity
	local case, glow, lines = Kit.Batch(1, 74), Kit.Batch(1, 75), Kit.Batch(1, 76)
	Kit.Piece(case)
	Forms.Prism(case, "Metal", place, Forms.Octagon(4.4, 3.5, 0.2), 0.8, 0.1, true)
	Forms.Prism(case, "Black", place * at(0, 0.28, 0.78), Forms.Octagon(3.8, 2.5, 0.2), 0.08, 0.03)
	for side = -1, 1, 2 do
		for row = 0, 3 do
			Shape.Box(case, "Aluminium", place * at(side * 2.04, 1.1 - row * 0.5, 0.82), v(0.17, 0.26, 0.1), 0.03)
		end
		for _, y in { -1.55, 1.55 } do
			Shape.Screw(case, "Metal", place * at(side * 2.02, y, 0.8), 0.08)
		end
	end
	for knob = 0, 1 do
		Forms.Turned(case, "Black", place * at(1.0 + knob * 0.55, -1.36, 0.8) * turned(QUARTER, 0, 0), { 0.2, 0, 0.2, 0.05, 0.16, 0.07, 0.15, 0.22, 0, 0.22 }, 0.015, 24)
		Shape.Box(case, "White", place * at(1.0 + knob * 0.55, -1.36, 1.03) * turned(0, 0, 0.6 - knob * 1.4) * at(0, 0.08, 0), v(0.03, 0.14, 0.02), 0.006)
	end
	for lamp = 0, 4 do
		Shape.Box(if lamp % 3 == 0 then glow else case, if lamp % 3 == 0 then "LampAmber" else "Black", place * at(-1.6 + lamp * 0.42, -1.36, 0.82), v(0.2, 0.16, 0.08), 0.03)
	end
	Forms.Prism(glow, "LampGreen", place * at(0, 0.28, 0.85), Forms.Octagon(3.5, 2.2, 0.16), 0.02, 0.005)
	-- Three plates over each other in a slanted view, and rows of text.
	local ground = place * at(0, 0.28, 0.885)
	local function line(x0: number, y0: number, x1: number, y1: number)
		local a, b = Vector2.new(x0, y0), Vector2.new(x1, y1)
		local middle, way = (a + b) / 2, b - a
		Shape.Box(lines, "LampCold", ground * at(middle.X, middle.Y, 0) * turned(0, 0, math.atan2(way.Y, way.X)), v(way.Magnitude + 0.02, 0.022, 0.008), 0.002)
	end
	local function slab(y: number, w: number, d: number, high: number)
		local p = { v(-w, y - d * 0.2, 0), v(w * 0.25, y - d * 0.62, 0), v(w, y - d * 0.05, 0), v(-w * 0.2, y + d * 0.4, 0) }
		for index = 1, 4 do
			local a, b = p[index], p[index % 4 + 1]
			line(a.X - 0.72, a.Y, b.X - 0.72, b.Y)
			if index < 4 then
				line(a.X - 0.72, a.Y, a.X - 0.72, a.Y - high)
			end
			if index < 3 then
				line(a.X - 0.72, a.Y - high, b.X - 0.72, b.Y - high)
			end
		end
	end
	slab(0.78, 0.62, 0.42, 0.06)
	slab(0.42, 0.5, 0.34, 0.03)
	slab(0.02, 0.78, 0.56, 0.42)
	local text = Shape.FlatPatch(ground, 3.5, 2.2)
	for row = 0, 6 do
		line(0.5, -0.1 - row * 0.12, 0.5 + ({ 0.9, 0.7, 0.82, 0.5, 0.95, 0.6, 0.76 })[row + 1], -0.1 - row * 0.12)
	end
	Mark.Text(lines, text, 2.75, 1.88, "SLOT B4", { Height = 0.17, Ink = "LampCold", Lift = 0.004 })
	Mark.Text(lines, text, 2.75, 1.56, "UNIT D-7", { Height = 0.13, Ink = "LampCold", Lift = 0.004 })
	local function lift(batch: Batch, options: Forms.PutOptions)
		options.Scale = 0.1
		Forms.Put(batch, parent, origin * SCREEN, options)
	end
	lift(case, { Grain = 2, Name = "Screen" })
	lift(glow, { Shadow = false, Name = "Screen", Glows = { LampGreen = 0.5, LampAmber = 3 }, Tints = { LampGreen = Color3.fromRGB(26, 92, 78), LampAmber = Color3.fromRGB(255, 178, 70) } })
	lift(lines, { Shadow = false, Name = "Screen", Glows = { LampCold = 2.4 }, Tints = { LampCold = Color3.fromRGB(190, 255, 235) } })
end

-- A rack: a dark cloth with a strap, and tools of unequal length in it.
--
-- @param casts Whether it is near enough for its shadow to be seen.
-- @param order Which tools hang there, by their number below, from left to right.
local function rack(parent: Instance, origin: CFrame, seed: number, detail: number, casts: boolean, order: { number })
	local batch = Kit.Batch(detail, seed)
	local base = CFrame.identity
	Kit.Piece(batch)
	local gaps = { 0.8, 0.75, 0.85, 1.05, 0.95, 1.1, 0.9 }
	local wide = 0.2
	for _, index in order do
		wide += gaps[index]
	end
	Shape.Box(batch, "Cloth", base * at(0, 0.4, 0.1), v(wide, 5.4, 0.12), 0.05)
	for _, x in { 0.25 - wide / 2, 0, wide / 2 - 0.25 } do
		Shape.Screw(batch, "Metal", base * at(x, 2.85, 0.16), 0.09)
	end
	local tools = {
		function(place: CFrame)
			Tools.Screwdriver(batch, place, 1.35, 0.17)
		end,
		function(place: CFrame)
			Tools.Pick(batch, place, 1.5)
		end,
		function(place: CFrame)
			Tools.Screwdriver(batch, place, 0.85, 0.2)
		end,
		function(place: CFrame)
			Tools.Pliers(batch, place * at(0, 0.45, 0), 0.75)
		end,
		function(place: CFrame)
			Tools.Pick(batch, place, 1.1)
		end,
		function(place: CFrame)
			Tools.Pliers(batch, place * at(0, 0.45, 0), 1.05)
		end,
		function(place: CFrame)
			Tools.Spanner(batch, place, 2.3)
		end,
	}
	local x = 0.5 - wide / 2
	for _, index in order do
		local tool = tools[index]
		local place = base * at(x, 0.3 + 0.12 * (index % 3), 0.42) * turned(0, 0, ({ 0.03, -0.04, 0.02, 0, -0.03, 0.02, 0.06 })[index])
		tool(place)
		Kit.Piece(batch)
		Shape.Box(batch, "Rubber", base * at(x, -0.12, 0.62), v(0.5, 0.42, 0.07), 0.025)
		for side = -1, 1, 2 do
			Shape.Box(batch, "Rubber", base * at(x + side * 0.38, -0.12, 0.3) * turned(0, side * 0.9, 0), v(0.52, 0.42, 0.06), 0.02)
			Shape.Screw(batch, "Copper", base * at(x + side * 0.46, -0.12, 0.2), 0.05)
		end
		x += gaps[index]
	end
	Forms.Put(batch, parent, origin, { Scale = 0.1, Grain = 2, Name = "Rack", Shadow = casts, Tints = { Cloth = Color3.fromRGB(96, 98, 84) } })
end

-- Towards the sun for the station outside, in the world: that of space by day, but further to one
-- side of the porthole, so that both the lit and the black half of a ring are seen from it.
local SUN = v(-0.12, 0.72, 0.68).Unit

-- The station far outside, seen through the pane: three rings on a spine.
local function outside(parent: Instance, origin: CFrame)
	local batch = Kit.Batch(0.07, 78)
	local place = at(0, 0, 0)
	for _, x in { -15, -1, 13 } do
		-- A plain hoop: the kit's ring has four thousand triangles, and this one is a finger wide.
		Forms.Turned(batch, "Hull", place * at(x, 0, 0) * turned(0, 0, QUARTER), { 5.5, -0.75, 6, -0.75, 6, 0.75, 5.5, 0.75, 5.5, -0.75 }, 0.05, 72)
		for spoke = 0, 3 do
			local angle = spoke / 4 * math.pi * 2 + 0.4
			Shape.Pipe(batch, "Metal", { v(x, 0, 0), v(x, math.cos(angle) * 5.6, math.sin(angle) * 5.6) }, 0.1, { Sides = 6 })
		end
	end
	-- The spine must read from here, a finger's width long: pale modules from end to end, dark
	-- collars between them.
	for index, from in { -24, -18.5, -12.6, -7, 1.4, 6.6 } do
		local long = ({ 5, 5.4, 5.1, 5.6, 4.7, 5.9 })[index]
		Kit.Piece(batch)
		Shape.Cylinder(batch, if index % 3 == 0 then "White" else "Hull", place * at(from + long / 2, 0, 0) * turned(0, 0, QUARTER), if index % 2 == 0 then 0.95 else 0.7, long)
		Shape.Cylinder(batch, "Metal", place * at(from + long + 0.2, 0, 0) * turned(0, 0, QUARTER), 0.5, 0.9)
	end
	Shape.Cylinder(batch, "Hull", place * at(17, 0, 0) * turned(0, 0, QUARTER), 1.25, 7)
	for _, x in { -20, 16 } do
		Shape.Box(batch, "White", place * at(x, 2.6, 0), v(1.6, 3, 1.6), 0.1)
	end
	for index = 0, 3 do
		Shape.Tank(batch, "Yellow", place * at(2.5 + index * 2.4, 1.3, 0.4) * turned(0, 0, QUARTER), 0.7, 2.1)
	end
	for _, x in { -8, -20 } do
		Shape.Box(batch, "Solar", place * at(x, -1.8, 4), v(3.4, 0.08, 6), 0.01)
	end
	local lit = Forms.Sunlit(batch, origin:VectorToObjectSpace(SUN))
	-- Its few lit windows, on both long sides.
	for index = 0, 8 do
		local x = -22 + index * 4.7
		Forms.Prism(lit, "LampAmber", at(x, if index % 3 == 0 then -0.5 else 0.25, 1.15), Forms.Octagon(if index % 4 == 0 then 0.9 else 0.45, 0.32, 0.05), 0.12, 0.01)
		Forms.Prism(lit, "LampAmber", at(x, if index % 3 == 0 then -0.5 else 0.25, -1.15) * turned(0, math.pi, 0), Forms.Octagon(if index % 4 == 0 then 0.9 else 0.45, 0.32, 0.05), 0.12, 0.01)
	end
	Forms.Put(lit, parent, origin, {
		Shadow = false,
		Name = "Outside",
		Tints = { LampWhite = Color3.new(1, 0.95, 0.87), LampCold = Color3.new(0.62, 0.72, 0.9), LampGreen = Color3.new(0.5, 0.66, 0.95), LampAmber = Color3.new(1, 0.62, 0.25) },
		-- Far under what the bloom takes, so that the rings stay thin and whole.
		Glows = { LampWhite = 0.17, LampCold = 0.085, LampGreen = 0.04, LampAmber = 0.8 },
	})
end

export type Shop = { Robot: Robot.Robot, Lamp: PointLight, Glass: BasePart, Lights: { Light }, AirUnit: { [string]: MeshPart } }

function Shop.Build(parent: Instance, origin: CFrame): Shop
	local model = Instance.new("Model")
	model.Name = "Workshop"
	model.Parent = parent
	local jobs: { () -> () } = {}
	table.insert(jobs, function()
		local shell = Kit.Batch(1, 71)
		room(shell)
		bench(shell)
		Forms.Put(shell, model, origin, { Grain = 1.6, Name = "Shop", Tints = { Sage = OLIVE, InkOrange = GRIME, Aluminium = Color3.new(0.55, 0.54, 0.52), White = Color3.new(0.45, 0.43, 0.38), Copper = Color3.new(0.6, 0.55, 0.52) } })
	end)
	local unit: { [string]: MeshPart } = {}
	table.insert(jobs, function()
		local batch = Kit.Batch(1, 80)
		airUnit(batch)
		unit = Forms.Put(batch, model, origin, { Grain = 1.6, Name = "AirUnit", Shadow = false, Tints = { Sage = OLIVE } })
	end)
	table.insert(jobs, function()
		local pane = Kit.Batch(1, 70)
		Forms.Turned(pane, "Glass", ENDWALL * at(PORT + v(0, 0, -0.12)) * turned(QUARTER, 0, 0), { PORT_RADIUS, 0, 0, 0 }, 0.001, 48)
		Forms.Clean(Forms.Put(pane, model, origin, { Shadow = false, Name = "Pane" }).Glass)
	end)
	for _, make in { mat, screen } do
		table.insert(jobs, function()
			make(model, origin)
		end)
	end
	table.insert(jobs, function()
		rack(model, origin * RACK, 77, 0.5, false, { 1, 2, 3, 4, 5, 6, 7 })
	end)
	table.insert(jobs, function()
		rack(model, origin * NEAR_RACK, 79, 0.6, true, { 6, 1, 4 })
	end)

	local function set(name: string, seed: number, place: CFrame, build: (batch: Batch) -> (), tints: { [string]: Color3 }?)
		table.insert(jobs, function()
			local batch = Kit.Batch(if name == "Tray" then 0.5 else 0.7, seed)
			build(batch)
			-- The shadow of these would not be seen: too small, or too far behind the robot.
			local casts = name ~= "Case" and name ~= "Flask" and name ~= "Loose"
			Forms.Put(batch, model, origin * place, { Scale = 0.1, Grain = 2, Name = name, Shadow = casts, Tints = tints })
		end)
	end
	local top = BENCH + 0.0045
	set("Meter", 81, at(-0.15, BENCH, -0.78) * turned(0, -0.7, 0), function(batch)
		Tools.Meter(batch, CFrame.identity)
		-- Its leads lie over the mat and end by the robot.
		for side = -1, 1, 2 do
			Shape.Cable(batch, if side > 0 then "Red" else "Rubber", {
				v(side * 0.2, 0.22, 0.42),
				v(side * 0.24, 0.12, 0.95),
				v(side * 0.5 + 0.2, 0.05, 1.7),
				v(1.2 + side * 0.25, 0.05, 2.5 + side * 0.2),
				v(2.3, 0.05, 2.2 + side * 0.35),
				v(3.0, 0.08, 2.6 + side * 0.22),
			}, 0.04)
			Shape.Pipe(batch, if side > 0 then "Red" else "Black", { v(3.0, 0.08, 2.6 + side * 0.22), v(3.7, 0.08, 2.95 + side * 0.22) }, 0.06)
			Shape.Pipe(batch, "Aluminium", { v(3.7, 0.08, 2.95 + side * 0.22), v(4.0, 0.07, 3.1 + side * 0.22) }, 0.015)
		end
	end)
	set("Tray", 82, at(0.42, top, -0.31) * turned(0, -0.12, 0), function(batch)
		Tools.Tray(batch, CFrame.identity)
	end)
	set("Case", 83, at(0.98, BENCH, -0.66) * turned(0, -1.05, 0), function(batch)
		Tools.Case(batch, CFrame.identity)
	end)
	set("Flask", 84, at(0.62, BENCH + 0.06, -0.95), function(batch)
		Tools.Flask(batch, CFrame.identity)
		Tools.Mug(batch, at(3.9, 0, -0.9) * turned(0, 0.6, 0))
	end)
	set("Clamp", 85, at(-0.34, top, -0.46) * turned(0, 0.3, 0), function(batch)
		Tools.Clamp(batch, CFrame.identity)
	end, { White = Color3.fromRGB(40, 82, 190) })
	set("Loose", 86, at(0.5, top, -0.6), function(batch)
		Tools.Screwdriver(batch, at(-0.9, 0.17, 0.2) * turned(0, 0.5, 0) * turned(QUARTER, 0, 0), 0.9, 0.16)
		Tools.Spanner(batch, at(2.2, 0.06, 1.2) * turned(0, 0.9, 0) * turned(QUARTER, 0, 0), 1.5)
		for index = 0, 5 do
			Shape.Cylinder(batch, "Metal", at(-0.3 + index * 0.23, 0.03, 0.9 + 0.2 * math.sin(index * 2.3)), 0.06, 0.05, { Sides = 6 })
		end
	end)

	-- The lamps: housings and glasses. The first is the one the bench lives by.
	local housing, glass = Kit.Batch(1, 87), Kit.Batch(1, 88)
	-- All are built in decimetres in the frame of the first.
	local function inFirst(place: CFrame): CFrame
		local from = LAMP:ToObjectSpace(place)
		return from.Rotation + from.Position * 10
	end
	local middle = Tools.CagedLamp(housing, CFrame.identity)
	housing.Detail = 0.4
	local far = Tools.CagedLamp(housing, inFirst(WALL_LAMP))
	Tools.LampGlass(glass, middle)
	Tools.LampGlass(glass, far)
	Shape.Box(housing, "Black", inFirst(LOW_LAMP) * at(0, 0.1, -0.05), v(2.2, 0.16, 0.3), 0.03)
	Shape.Box(glass, "LampWhite", inFirst(LOW_LAMP) * at(0, -0.04, 0), v(1.9, 0.2, 0.22), 0.05)
	-- The work lamp: a clamp on the ledge, two arms with a joint, a shade and a bulb that shows
	-- under its rim. +Y of its head points away from what it lights.
	housing.Detail = 1
	local head = CFrame.lookAt(WORK_AT, WORK_ON) * turned(QUARTER, 0, 0)
	local base, elbow = v(0.5, BENCH + 0.06, -0.96), v(0.44, 1.5, -0.93)
	local back = head * at(0, 0.115, 0)
	local function dm(place: Vector3): Vector3
		return LAMP:PointToObjectSpace(place) * 10
	end
	Kit.Piece(housing)
	Shape.Cylinder(housing, "Black", inFirst(at(base + v(0, 0.02, 0))), 0.38, 0.5, { Bevel = 0.08 })
	Shape.Pipe(housing, "Aluminium", { dm(base), dm(elbow) }, 0.075, { Sides = 14 })
	Shape.Pipe(housing, "Aluminium", { dm(elbow), dm(back.Position) }, 0.065, { Sides = 14 })
	Shape.Cylinder(housing, "Black", inFirst(at(elbow) * turned(QUARTER, 0, 0)), 0.17, 0.32, { Bevel = 0.04 })
	Kit.Piece(housing)
	Forms.Turned(housing, "Orange", inFirst(head), { 0.66, 0, 0.7, 0.03, 0.34, 0.72, 0.24, 0.8, 0.24, 1.12, 0, 1.14 }, 0.03, 32)
	Forms.Turned(housing, "White", inFirst(head), { 0, 0.62, 0.3, 0.6, 0.64, 0.02, 0.66, 0 }, 0.01, 32)
	Forms.Turned(glass, "LampWhite", inFirst(head), { 0, -0.5, 0.22, -0.42, 0.34, -0.12, 0.2, 0.3, 0, 0.34 }, 0.05, 24)
	Shape.Cable(housing, "Rubber", { dm(back.Position), dm(back.Position + v(0.06, 0.05, -0.02)), dm(elbow + v(-0.05, 0.02, 0.01)), dm(elbow + v(0.02, -0.12, 0.01)), dm(base + v(0.05, 0.03, 0)) }, 0.03)
	local bulb: BasePart? = nil
	table.insert(jobs, function()
		Forms.Put(housing, model, origin * LAMP, { Scale = 0.1, Grain = 2, Name = "Lamp", Shadow = false })
	end)
	table.insert(jobs, function()
		bulb = Forms.Put(glass, model, origin * LAMP, { Scale = 0.1, Shadow = false, Name = "Lamp", Tints = { LampWhite = Color3.fromRGB(255, 206, 140) }, Glows = { LampWhite = 2.6 } }).LampWhite
	end)

	local function light(class: "PointLight" | "SpotLight", place: Vector3, colour: Color3, bright: number, range: number, shadows: boolean, aim: Vector3?): Light
		local holder = Instance.new("Part")
		holder.Name = "LightHolder"
		holder.Size = Vector3.one * 0.01
		holder.Transparency = 1
		holder.Anchored = true
		holder.CanCollide = false
		holder.CastShadow = false
		holder.CFrame = origin * (if aim ~= nil then CFrame.lookAt(place, aim, Vector3.xAxis) else at(place))
		holder.Parent = model
		local made = Instance.new(class :: any) :: Light
		made.Color, made.Brightness, made.Range, made.Shadows = colour, bright, range, shadows
		if class == "SpotLight" then
			local cone = made :: SpotLight
			cone.Face, cone.Angle = Enum.NormalId.Front, 124
		end
		made.Parent = holder
		return made
	end
	local WARM = Color3.fromRGB(255, 208, 156)
	local lights = {
		-- None but the work light has shadows: a point light draws the whole set six times for them.
		-- The first hangs a hand before its lamp: closer to the wall, the screen beside it mirrors it
		-- into the lens of shot 13 as a white ball.
		light("PointLight", LAMP:PointToWorldSpace(middle * 0.1) + v(0, -0.02, 0.3), WARM, 2.2, 3, false),
		light("PointLight", LAMP:PointToWorldSpace(far * 0.1) - v(0, 0.02, 0.07), WARM, 1.3, 2.4, false),
		light("PointLight", LOW_LAMP.Position + v(0, -0.04, 0.08), WARM, 0.9, 1.2, false),
		-- What the planet sends in by the porthole.
		light("PointLight", (ENDWALL * at(PORT + v(0, 0, 0.14))).Position, Color3.fromRGB(120, 170, 230), 0.4, 1.6, false),
		-- A weak lamp behind, so the back of the suit is not black.
		light("PointLight", v(-1.1, 1.9, -0.3), Color3.fromRGB(190, 205, 215), 0.12, 2.6, false),
		-- The work lamp: the one clear light on hands and robot, and the only shadow here.
		light("SpotLight", WORK_AT + (WORK_ON - WORK_AT).Unit * 0.05, Color3.fromRGB(255, 214, 168), 2.7, 2.4, true, WORK_ON),
	}
	table.insert(jobs, function()
		-- Five degrees up from the bench: over the planet's edge, and under the rim of the porthole.
		-- To the side and no nearer, so that it fits whole into the strip of sky that both shots see.
		outside(model, origin * at(440, 40, 38) * turned(0, rad(112), 0) * turned(rad(-7), 0, 0))
	end)

	local robot: Robot.Robot? = nil
	table.insert(jobs, function()
		robot = Robot.Build(model, origin * Shop.RobotAt)
	end)
	Kit.Together(jobs)
	return { Robot = assert(robot), Lamp = lights[1] :: PointLight, Glass = assert(bulb), Lights = lights, AirUnit = unit }
end

return Shop
