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

local BACK, LEFT, RIGHT, TOP = -1.05, -1.75, 2.0, 2.55
local BENCH = 0.86
local BENCH_FRONT = -0.27
local PORT = v(-0.72, 1.62, BACK)
local PORT_RADIUS = 0.3
local LAMP = at(0.44, 1.96, BACK + 0.03)

local Shop = {
	-- The robot's foot. It looks past the astronaut's right hand.
	RobotAt = at(0.06, BENCH + 0.012, -0.5) * turned(0, rad(30), 0),
}

local function room(batch: Batch)
	-- The wall in upright boards of sage between dark posts, with the porthole's square left out.
	local side = 0.46
	local function boards(from: number, to: number, low: number, high: number)
		local count = math.max(1, math.round((to - from) / 0.17))
		local wide = (to - from) / count
		for index = 0, count - 1 do
			Kit.Piece(batch)
			Shape.Box(batch, "Sage", at(from + (index + 0.5) * wide, (low + high) / 2, BACK - 0.02), v(wide - 0.007, high - low - 0.006, 0.04), 0.006)
		end
	end
	Shape.Box(batch, "Black", at((PORT.X + side + RIGHT) / 2, TOP / 2, BACK - 0.07), v(RIGHT - PORT.X - side, TOP, 0.05), 0.004)
	Shape.Box(batch, "Black", at((LEFT + PORT.X - side) / 2, TOP / 2, BACK - 0.07), v(PORT.X - side - LEFT, TOP, 0.05), 0.004)
	boards(LEFT, PORT.X - side, BENCH, TOP)
	boards(PORT.X + side, RIGHT, BENCH, TOP)
	boards(PORT.X - side, PORT.X + side, PORT.Y + side, TOP)
	boards(PORT.X - side, PORT.X + side, BENCH, PORT.Y - side)
	for _, x in { PORT.X - side - 0.03, PORT.X + side + 0.03, 0.72, 1.5 } do
		Kit.Piece(batch)
		Shape.Box(batch, "Metal", at(x, (BENCH + TOP) / 2, BACK + 0.03), v(0.065, TOP - BENCH, 0.07), 0.008)
		for step = 0, 7 do
			Shape.Screw(batch, "Metal", at(x, BENCH + 0.12 + step * 0.21, BACK + 0.065), 0.009)
		end
	end
	for _, bar in { { PORT.X + side + 0.06, 0.69, 1.3 }, { PORT.X + side + 0.06, 0.69, 2.2 }, { 0.75, 1.47, 2.0 } } do
		Kit.Piece(batch)
		Shape.Box(batch, "Aluminium", at((bar[1] + bar[2]) / 2, bar[3], BACK + 0.022), v(bar[2] - bar[1], 0.075, 0.03), 0.006)
		for _, x in { bar[1] + 0.03, bar[2] - 0.03 } do
			Shape.Screw(batch, "Metal", at(x, bar[3], BACK + 0.037), 0.01)
		end
	end
	-- The porthole: a square plate, a bolted ring, and a deep dark throat with the pane in it.
	Kit.Piece(batch)
	Forms.Web(batch, "Black", function(u: number, w: number, h: number): Vector3
		return v(PORT.X - side + u, PORT.Y - side + w, BACK + h)
	end, side * 2, side * 2, 0.03, 1, Vector2.new(0.74, 0.74))
	local ring = at(PORT) * turned(QUARTER, 0, 0)
	Kit.Piece(batch)
	Forms.Turned(batch, "Aluminium", ring, { 0.42, 0, 0.42, 0.045, 0.335, 0.055, 0.335, 0.03 }, 0.006, 64)
	Forms.Turned(batch, "Rubber", ring, { 0.34, 0.02, 0.335, 0.05, 0.312, 0.05, 0.306, 0.0 }, 0.006, 64)
	Forms.Turned(batch, "Metal", ring, { 0.312, 0.03, 0.302, -0.02, PORT_RADIUS, -0.04, PORT_RADIUS, -0.26 }, 0.004, 64)
	for bolt = 0, 11 do
		local spin = at(PORT) * turned(0, 0, (bolt + 0.5) / 12 * math.pi * 2)
		Shape.Screw(batch, "Metal", spin * at(0.378, 0, 0.05), 0.017)
		-- Cuts between the pieces of the ring.
		if bolt % 2 == 0 then
			Shape.Box(batch, "Black", spin * turned(0, 0, math.pi / 12) * at(0.38, 0, 0.047), v(0.086, 0.005, 0.012), 0.001)
		end
	end
	-- Left wall: two louvred air units with their labels.
	local unit = Shape.FlatPatch(at(LEFT, (BENCH + TOP) / 2 + 0.1, 0.1) * turned(0, QUARTER, 0), 2.6, TOP - BENCH - 0.2)
	Shape.Box(batch, "Black", at(LEFT - 0.04, TOP / 2, 0.2), v(0.06, TOP, 2.7), 0.004)
	for index = 0, 2 do
		local u = 0.1 + index * 0.82
		Kit.Piece(batch)
		Shape.Plate(batch, "Sage", unit, u, 0.02, u + 0.74, unit.Height, 0.05, 0.012)
		Kit.Greeble.Vent(batch, "Metal", Kit.Greeble.Part(unit, u + 0.07, 0.12, u + 0.67, unit.Height - 0.32, 0.05), 0.035)
		Mark.Label(batch, Kit.Greeble.Part(unit, u, 0, u + 0.74, unit.Height, 0.05), 0.37, unit.Height - 0.17, `AIR B{index + 2}`, { Height = 0.05, Plate = "Black" })
	end
	-- Right wall, floor and roof, which are dark and out of focus.
	Kit.Piece(batch)
	Shape.Box(batch, "Sage", at(RIGHT + 0.03, TOP / 2, 0.3), v(0.06, TOP, 2.8), 0.01)
	Shape.Box(batch, "Metal", at((LEFT + RIGHT) / 2, TOP + 0.03, 0.3), v(RIGHT - LEFT, 0.06, 2.9), 0.01)
	Shape.Box(batch, "DiamondPlate", at((LEFT + RIGHT) / 2, -0.03, 0.3), v(RIGHT - LEFT, 0.06, 2.9), 0.004)
	Shape.Box(batch, "Metal", at((LEFT + RIGHT) / 2, TOP / 2, 1.75), v(RIGHT - LEFT, TOP, 0.06), 0.01)
	-- Two pipes high up and one along the back of the bench, with clamps.
	Kit.Piece(batch)
	for index, pipe in { { "Copper", 2.12, 0.021 }, { "Black", 2.2, 0.03 }, { "Copper", 1.035, 0.016 }, { "Metal", 0.985, 0.022 } } do
		local y, radius = pipe[2] :: number, pipe[3] :: number
		Shape.Pipe(batch, pipe[1] :: string, { v(LEFT, y, BACK + 0.12), v(RIGHT, y, BACK + 0.12) }, radius, { Sides = 20 })
		for step = 0, 4 do
			Shape.Collar(batch, "Aluminium", v(-1.5 + step * 0.82 + index * 0.03, y, BACK + 0.12), Vector3.xAxis, radius * 1.05, 0.035)
		end
	end
	for index = 0, 3 do
		local x, z = -0.22 + index * 0.014, BACK + 0.1 + index * 0.008
		Shape.Cable(batch, if index % 2 == 0 then "Copper" else "Rubber", {
			v(-0.16, 1.78 - index * 0.022, BACK + 0.1),
			v(x - 0.03, 1.72, z),
			v(x - 0.03, 1.5, z),
			v(-0.12 + index * 0.02, 1.4 - index * 0.012, z),
			v(0.1, 1.385 - index * 0.012, BACK + 0.04),
		}, 0.0075)
	end
end

local function bench(batch: Batch)
	local middle, deep = (BENCH_FRONT + BACK) / 2, BENCH_FRONT - BACK
	Kit.Piece(batch)
	Shape.Box(batch, "Metal", at(0.1, BENCH - 0.03, middle), v(3.6, 0.06, deep), 0.008)
	Shape.Box(batch, "Aluminium", at(0.1, BENCH - 0.025, BENCH_FRONT + 0.012), v(3.6, 0.07, 0.024), 0.006)
	Shape.Box(batch, "White", at(0.1, BENCH + 0.03, BACK + 0.09), v(3.6, 0.06, 0.18), 0.008)
	for index = 0, 4 do
		Kit.Piece(batch)
		Shape.Box(batch, "Sage", at(-1.35 + index * 0.72, BENCH - 0.26, BENCH_FRONT - 0.05), v(0.69, 0.36, 0.05), 0.01)
		Shape.Pipe(batch, "Metal", { v(-1.5 + index * 0.72, BENCH - 0.18, BENCH_FRONT - 0.03), v(-1.5 + index * 0.72, BENCH - 0.18, BENCH_FRONT + 0.03), v(-1.2 + index * 0.72, BENCH - 0.18, BENCH_FRONT + 0.03), v(-1.2 + index * 0.72, BENCH - 0.18, BENCH_FRONT - 0.03) }, 0.008)
	end
end

-- The cutting mat, with its lines a centimetre and five centimetres apart.
local function mat(parent: Instance, origin: CFrame)
	local sheet = Kit.Batch(1, 72)
	local wide, deep = 1.5, 0.56
	local place = at(0.12, BENCH, BENCH_FRONT - 0.03 - deep / 2)
	Forms.Prism(sheet, "Rubber", place * turned(-QUARTER, 0, 0), Forms.Octagon(wide, deep, 0.015), 0.004, 0.001)
	Forms.Put(sheet, parent, origin, { Name = "Mat", Tints = { Rubber = Color3.fromRGB(96, 255, 150) } })
	local lines = Kit.Batch(1, 73)
	local ground = Shape.FlatPatch(place * at(0, 0.0043, 0) * turned(-QUARTER, 0, 0), wide, deep)
	local function line(u0: number, w0: number, u1: number, w1: number)
		Mark.Band(lines, "InkYellow", ground, u0, w0, u1, w1)
	end
	for u = 2, 148 do
		local half = if u % 5 == 0 then 0.0006 else 0.00025
		line(u / 100 - half, 0.02, u / 100 + half, deep - 0.02)
	end
	for w = 2, 54 do
		local half = if w % 5 == 0 then 0.0006 else 0.00025
		line(0.02, w / 100 - half, wide - 0.02, w / 100 + half)
	end
	Forms.Put(lines, parent, origin, { Name = "Mat", Shadow = false, Tints = { InkYellow = Color3.fromRGB(96, 118, 62) } })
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
		Forms.Put(batch, parent, origin * at(0.12, 1.72, BACK + 0.02), options)
	end
	lift(case, { Grain = 2, Name = "Screen" })
	lift(glow, { Shadow = false, Name = "Screen", Glows = { LampGreen = 0.5, LampAmber = 3 }, Tints = { LampGreen = Color3.fromRGB(26, 92, 78), LampAmber = Color3.fromRGB(255, 178, 70) } })
	lift(lines, { Shadow = false, Name = "Screen", Glows = { LampCold = 2.4 }, Tints = { LampCold = Color3.fromRGB(190, 255, 235) } })
end

-- The rack: a dark cloth with a strap, and tools of unequal length in it.
local function rack(parent: Instance, origin: CFrame)
	local batch = Kit.Batch(1, 77)
	local base = CFrame.identity
	Kit.Piece(batch)
	Shape.Box(batch, "Cloth", base * at(0, 0.4, 0.1), v(6.6, 5.4, 0.12), 0.05)
	for x = -3.1, 3.1, 1.55 do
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
	local x = -2.75
	for index, tool in tools do
		local place = base * at(x, 0.3 + 0.12 * (index % 3), 0.42) * turned(0, 0, ({ 0.03, -0.04, 0.02, 0, -0.03, 0.02, 0.06 })[index])
		tool(place)
		Kit.Piece(batch)
		Shape.Box(batch, "Rubber", base * at(x, -0.12, 0.62), v(0.5, 0.42, 0.07), 0.025)
		for side = -1, 1, 2 do
			Shape.Box(batch, "Rubber", base * at(x + side * 0.38, -0.12, 0.3) * turned(0, side * 0.9, 0), v(0.52, 0.42, 0.06), 0.02)
			Shape.Screw(batch, "Copper", base * at(x + side * 0.46, -0.12, 0.2), 0.05)
		end
		x += ({ 0.8, 0.75, 0.85, 1.05, 0.95, 1.1, 0 })[index]
	end
	Forms.Put(batch, parent, origin * at(1.1, 1.58, BACK + 0.01), { Scale = 0.1, Grain = 2, Name = "Rack", Tints = { Cloth = Color3.fromRGB(96, 98, 84) } })
end

-- The station far outside, seen through the pane: three rings on a spine, one of them torn.
local function outside(parent: Instance, origin: CFrame)
	local batch = Kit.Batch(0.5, 78)
	local place = at(0, 0, 0)
	for index, x in { -15, -1, 13 } do
		Shape.Ring(batch, "Hull", place * at(x, 0, 0) * turned(0, QUARTER, 0), 6, 2.2, 0.8, { From = if index == 3 then 250 else 0, Degrees = if index == 3 then 320 else 360 })
		for spoke = 0, 3 do
			local angle = spoke / 4 * math.pi * 2 + 0.4
			Shape.Pipe(batch, "Metal", { v(x, 0, 0), v(x, math.cos(angle) * 5.6, math.sin(angle) * 5.6) }, 0.18, { Sides = 6 })
		end
	end
	Shape.Truss(batch, "Metal", v(-24, 0, 0), v(20, 0, 0), 1.3, { Joints = false })
	Shape.Cylinder(batch, "Hull", place * at(20, 0, 0) * turned(0, 0, QUARTER), 1.8, 9)
	for index = 0, 3 do
		Shape.Tank(batch, "Yellow", place * at(2.5 + index * 2.4, 1.3, 0.4) * turned(0, 0, QUARTER), 0.7, 2.1)
	end
	for _, x in { -8, -20 } do
		Shape.Box(batch, "Solar", place * at(x, -1.8, 4), v(3.4, 0.08, 6), 0.01)
	end
	Forms.Put(batch, parent, origin, { Shadow = false, Name = "Outside" })
end

export type Shop = { Robot: Robot.Robot, Lamp: PointLight, Glass: BasePart, Lights: { Light } }

function Shop.Build(parent: Instance, origin: CFrame): Shop
	local model = Instance.new("Model")
	model.Name = "Workshop"
	model.Parent = parent
	local shell = Kit.Batch(1, 71)
	room(shell)
	bench(shell)
	Forms.Put(shell, model, origin, { Grain = 1.6, Name = "Shop" })
	local pane = Kit.Batch(1, 70)
	Forms.Turned(pane, "Glass", at(PORT + v(0, 0, -0.12)) * turned(QUARTER, 0, 0), { PORT_RADIUS, 0, 0, 0 }, 0.001, 48)
	Forms.Put(pane, model, origin, { Shadow = false, Name = "Pane" })
	task.wait()
	mat(model, origin)
	screen(model, origin)
	rack(model, origin)
	task.wait()

	local function set(name: string, seed: number, place: CFrame, build: (batch: Batch) -> (), tints: { [string]: Color3 }?)
		local batch = Kit.Batch(1, seed)
		build(batch)
		Forms.Put(batch, model, origin * place, { Scale = 0.1, Grain = 2, Name = name, Tints = tints })
	end
	local top = BENCH + 0.0045
	set("Meter", 81, at(-0.42, BENCH, -0.8) * turned(0, 0.35, 0), function(batch)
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
	set("Case", 83, at(1.02, BENCH + 0.06, -0.86) * turned(0, -0.22, 0), function(batch)
		Tools.Case(batch, CFrame.identity)
	end)
	set("Flask", 84, at(-1.02, BENCH, -0.72), function(batch)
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
	task.wait()

	-- The lamp: housing, glass, and the one light that everything here lives by.
	local housing, glass = Kit.Batch(1, 87), Kit.Batch(1, 88)
	local middle = Tools.CagedLamp(housing, CFrame.identity)
	Tools.LampGlass(glass, middle)
	Forms.Put(housing, model, origin * LAMP, { Scale = 0.1, Grain = 2, Name = "Lamp" })
	local bulb = Forms.Put(glass, model, origin * LAMP, { Scale = 0.1, Shadow = false, Name = "Lamp", Tints = { LampWhite = Color3.fromRGB(255, 206, 140) }, Glows = { LampWhite = 7 } }).LampWhite

	local function light(class: "PointLight" | "SpotLight", place: Vector3, colour: Color3, bright: number, range: number, shadows: boolean): Light
		local holder = Instance.new("Part")
		holder.Name = "LightHolder"
		holder.Size = Vector3.one * 0.01
		holder.Transparency = 1
		holder.Anchored = true
		holder.CanCollide = false
		holder.CastShadow = false
		holder.CFrame = origin * at(place)
		holder.Parent = model
		local made = Instance.new(class :: any) :: Light
		made.Color, made.Brightness, made.Range, made.Shadows = colour, bright, range, shadows
		made.Parent = holder
		return made
	end
	local source = (LAMP * at(middle * 0.1)).Position
	local lights = {
		-- In front of the cage, whose bars would else throw a shadow map's worth of stripes.
		light("PointLight", source + v(0, -0.02, 0.07), Color3.fromRGB(255, 186, 110), 2.4, 3.2, true),
		-- What the planet sends in by the porthole.
		light("PointLight", PORT + v(0, 0, 0.12), Color3.fromRGB(120, 170, 230), 0.35, 1.6, false),
		-- A weak lamp behind, so the back of the suit is not black.
		light("PointLight", v(-0.9, 2.3, 0.9), Color3.fromRGB(190, 205, 200), 0.35, 3.4, false),
	}
	outside(model, origin * at(-46, -1.5, -52) * turned(0, rad(24), 0))

	local robot = Robot.Build(model, origin * Shop.RobotAt)
	return { Robot = robot, Lamp = lights[1] :: PointLight, Glass = bulb, Lights = lights }
end

return Shop
