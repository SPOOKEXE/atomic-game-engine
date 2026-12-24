--!strict
-- The soft suit: sleeves, trouser legs and body, drawn as tubes whose radius carries modelled folds.
-- Folds are many short arcs of different tilt and depth, thick where cloth bunches (elbow, wrist,
-- knee, ankle). Bending a limb also brings in a set of its own deep folds, as a morph target.

local Rig = require(script.Parent.Rig)
local Sheet = require(script.Parent.Sheet)
local Surfaces = require(script.Parent.Suit).Surfaces

local Cloth = {}

local TAU = 2 * math.pi

-- A ridge across a tube with a valley on each side. Angles in radians, the rest in metres.
type Fold = { Along: number, Angle: number, Arc: number, Tilt: number, Width: number, Height: number }
type Knots = { { number } } -- place along the limb, then values
export type Morph = { Vertices: { number }, Moves: { Vector3 } }

-- The value of knots at `along`, smooth through every one.
local function Read(knots: Knots, along: number, column: number): number
	local count = #knots
	if along <= knots[1][1] then
		return knots[1][column]
	elseif along >= knots[count][1] then
		return knots[count][column]
	end
	local at = 1
	while knots[at + 1][1] < along do
		at += 1
	end
	local a, b = knots[at], knots[at + 1]
	local before, after = knots[math.max(at - 1, 1)], knots[math.min(at + 2, count)]
	local span = b[1] - a[1]
	local t = (along - a[1]) / span
	local slopeA = if at == 1 then (b[column] - a[column]) / span else (b[column] - before[column]) / (b[1] - before[1])
	local slopeB = if at + 1 == count then (b[column] - a[column]) / span else (after[column] - a[column]) / (after[1] - a[1])
	local t2, t3 = t * t, t * t * t
	return (2 * t3 - 3 * t2 + 1) * a[column]
		+ (t3 - 2 * t2 + t) * span * slopeA
		+ (3 * t2 - 2 * t3) * b[column]
		+ (t3 - t2) * span * slopeB
end

-- The joints of a place along a limb: a share of the two knots beside it.
type Carry = { { any } }
local function Carried(knots: Carry, along: number): Sheet.Skin
	local count = #knots
	if along <= knots[1][1] then
		return { Rig.Index[knots[1][2]], 1 }
	elseif along >= knots[count][1] then
		return { Rig.Index[knots[count][2]], 1 }
	end
	local at = 1
	while knots[at + 1][1] < along do
		at += 1
	end
	local t = (along - knots[at][1]) / (knots[at + 1][1] - knots[at][1])
	t = t * t * (3 - 2 * t)
	return { Rig.Index[knots[at][2]], 1 - t, Rig.Index[knots[at + 1][2]], t }
end
Cloth.Carried = Carried

-- How far folds lift the cloth at an angle and a place along.
local function Lift(folds: { Fold }, angle: number, along: number): number
	local total = 0
	for _, fold in folds do
		local near = along - fold.Along
		if near < 0.075 and near > -0.075 then
			local turn = (angle - fold.Angle + math.pi) % TAU - math.pi
			local share = turn / fold.Arc
			local kept = 1 - share * share
			if kept > 0 then
				local x = (near - fold.Tilt * turn) / fold.Width
				if x < 3.2 and x > -3.2 then
					local ridge = math.exp(-x * x)
					local beside = math.exp(-(x - 1.45) * (x - 1.45) * 1.7) + math.exp(-(x + 1.45) * (x + 1.45) * 1.7)
					total += fold.Height * kept * (ridge - 0.42 * beside)
				end
			end
		end
	end
	return total
end

-- `count` folds along a limb. `knots` rows are place along, how many folds bunch there (a weight),
-- and how high they stand. `finest` is the narrowest fold the rows of the tube can carry.
local function Scatter(random: Random, knots: Knots, count: number, finest: number): { Fold }
	local first, last = knots[1][1], knots[#knots][1]
	local most = 0
	for _, knot in knots do
		most = math.max(most, knot[2])
	end
	local folds: { Fold } = {}
	while #folds < count do
		local along = random:NextNumber(first, last)
		if random:NextNumber() * most <= Read(knots, along, 2) then
			local big = random:NextNumber()
			table.insert(folds, {
				Along = along,
				Angle = random:NextNumber(0, TAU),
				Arc = 0.55 + 1.5 * random:NextNumber() * (0.5 + 0.5 * big),
				Tilt = random:NextNumber(-0.021, 0.021),
				Width = finest + 0.0075 * big,
				Height = Read(knots, along, 3) * (0.4 + 0.95 * big),
			})
		end
	end
	return folds
end

export type Tube = {
	Frame: CFrame, -- the limb runs down -Z of it
	Radii: Knots, -- along, radius across X, radius across Y, middle's X, middle's Y
	Folds: { Fold },
	Carry: Carry,
	Dirt: (number, number) -> number, -- angle, along
	Lump: number, -- height of the broad unevenness
	Seed: number,
	SeamAngle: number, -- where one long seam is; the other is across from it
	Rings: { number }, -- where the seams round the limb are, places along
}

-- A point of a tube and how much its folds lift it. Angle zero is +X, a quarter turn is +Y.
local function Point(tube: Tube, angle: number, along: number, out: number): (Vector3, number)
	local c, s = math.cos(angle), math.sin(angle)
	local lift = Lift(tube.Folds, angle, along)
	local lump = math.noise(c * 1.7 + tube.Seed, s * 1.7, along * 14 + tube.Seed) * tube.Lump
	local raised = lift + lump + out
	local rx, ry = Read(tube.Radii, along, 2) + raised, Read(tube.Radii, along, 3) + raised
	return Vector3.new(c * rx + Read(tube.Radii, along, 4), s * ry + Read(tube.Radii, along, 5), -along), lift
end

-- How far a place along is off the nearest ring. The sign turns over at each ring and never between
-- two, so the value is zero on a ring and nowhere else.
local function RingOff(rings: { number }, along: number): number
	local best, off = math.huge, 0
	for number, ring in rings do
		local far = along - ring
		if math.abs(far) < best then
			best = math.abs(far)
			off = if number % 2 == 1 then far else -far
		end
	end
	return off
end

-- Draws a tube between two places. `out` lifts the whole sheet, for a band sewn over the cloth.
local function Draw(
	sheet: Sheet.Sheet,
	tube: Tube,
	from: number,
	to: number,
	rows: number,
	columns: number,
	surface: number,
	out: number?
): number
	local first = sheet.Count
	-- Long seams are on the X axis of a tube or on its Y axis. The shader starts its count of threads there.
	local upright = if math.abs(math.sin(tube.SeamAngle)) > 0.5 then 1 else 0
	for row = 0, rows - 1 do
		local along = from + (to - from) * row / (rows - 1)
		local skin = Carried(tube.Carry, along)
		-- A sewn band's rims turn under.
		local rim = if out and (row == 0 or row == rows - 1) then -0.0055 else 0
		local mean = (Read(tube.Radii, along, 2) + Read(tube.Radii, along, 3)) / 2
		local ring = if out then math.min(along - from, to - along) + 0.001 else RingOff(tube.Rings, along)
		for column = 0, columns - 1 do
			local angle = column / columns * TAU
			local place, lift = Point(tube, angle, along, (out or 0) + rim)
			-- A sewn band has a row of stitches inside each rim instead.
			local seam = if out then 1 else math.sin(angle - tube.SeamAngle) * mean
			Sheet.Add(
				sheet,
				tube.Frame:PointToWorldSpace(place),
				Vector3.yAxis,
				surface,
				skin,
				Vector3.new(place.X, place.Y, along),
				math.clamp(lift / 0.0055, -1, 1),
				1,
				tube.Dirt(angle, along),
				seam,
				ring,
				mean + upright
			)
		end
	end
	-- Rows run away from the shoulder, so the limb's own frame decides the faces' side.
	Sheet.Join(sheet, first, rows, columns, true, true)
	Sheet.GridNormals(sheet, first, rows, columns, true, true)
	return first
end

local function Bump(x: number): number
	return math.exp(-x * x)
end

-- The folds that come when a limb bends: rolls across the inside, and the outside pulled smooth.
-- `inside` is the angle of the inner side, `middle` the joint's place along.
local function BendMorph(sheet: Sheet.Sheet, first: number, rows: number, columns: number, tube: Tube, from: number, to: number, inside: number, middle: number, size: number): Morph
	local vertices, moves = {}, {}
	for row = 0, rows - 1 do
		local along = from + (to - from) * row / (rows - 1)
		local near = (along - middle) / size
		if math.abs(near) < 2.2 then
			for column = 0, columns - 1 do
				local angle = column / columns * TAU
				local turn = (angle - inside + math.pi) % TAU - math.pi
				local inner = math.max(0, math.cos(turn * 0.62)) ^ 1.5
				local outer = math.max(0, -math.cos(turn)) * Bump(near)
				local wave = turn * 0.35
				-- Two rolls on each side of a deep crease.
				local rolls = Bump((near - 0.42 - 0.1 * wave) / 0.23) + 0.8 * Bump((near + 0.44 - 0.12 * wave) / 0.24)
					+ 0.6 * Bump((near - 1.02 + 0.2 * wave) / 0.2) + 0.5 * Bump((near + 1.08 + 0.2 * wave) / 0.2)
				local crease = Bump((near + 0.04 * wave) / 0.17) + 0.45 * Bump((near - 0.75) / 0.13) + 0.4 * Bump((near + 0.8) / 0.13)
				local lift = size * (0.17 * rolls - 0.17 * crease) * math.clamp((1.9 - math.abs(near)) * 2.5, 0, 1) * inner - 0.4 * Lift(tube.Folds, angle, along) * outer
				if math.abs(lift) > 1e-5 then
					local vertex = first + row * columns + column
					table.insert(vertices, vertex)
					table.insert(moves, sheet.Normal[vertex + 1] * lift)
				end
			end
		end
	end
	return { Vertices = vertices, Moves = moves }
end

-- The place of the ring on the sleeve, metres from the shoulder.
Cloth.SLEEVE_END = 0.512

-- One sleeve from inside the shoulder to the wrist ring, its orange band, and its bent folds.
function Cloth.Sleeve(sheet: Sheet.Sheet, side: Rig.Side, morphs: { [string]: Morph })
	local right = side == "Right"
	local random = Random.new(if right then 7 else 19)
	local elbow = Rig.UPPER_ARM
	local tube: Tube = {
		Frame = Rig.Built[Rig.Index[side .. "ShoulderMid"]],
		Radii = {
			-- The top closes to a round shoulder that goes down into the body, so no open end shows.
			{ -0.135, 0.018, 0.012, 0, -0.045 },
			{ -0.118, 0.045, 0.038, 0, -0.034 },
			{ -0.085, 0.068, 0.066, 0, -0.02 },
			{ -0.025, 0.079, 0.081, 0, -0.008 },
			{ 0.05, 0.075, 0.077, 0, 0 },
			{ 0.14, 0.070, 0.071, 0, 0 },
			{ 0.23, 0.069, 0.07, 0, 0 },
			{ elbow, 0.071, 0.069, 0, 0 },
			{ 0.36, 0.068, 0.067, 0, 0 },
			{ 0.42, 0.061, 0.061, 0, 0 },
			{ 0.47, 0.055, 0.055, 0, 0 },
			{ 0.497, 0.051, 0.051, 0, 0 },
			{ Cloth.SLEEVE_END, 0.0445, 0.0445, 0, 0 },
		},
		Folds = Scatter(random, {
			{ 0.0, 0.5, 0.003 },
			{ 0.08, 0.7, 0.005 },
			{ 0.18, 1.0, 0.0062 },
			{ elbow, 1.6, 0.0075 },
			{ 0.37, 1.3, 0.007 },
			{ 0.43, 0.8, 0.0045 },
			{ 0.475, 1.3, 0.005 },
			{ 0.505, 0.5, 0.002 },
		}, 74, 0.0068),
		Carry = {
			{ -0.06, "Chest" },
			{ -0.015, side .. "Collar" },
			{ 0.02, side .. "ShoulderMid" },
			{ 0.08, side .. "ArmTop" },
			{ 0.17, side .. "Arm" },
			{ elbow - 0.075, side .. "Arm" },
			{ elbow, side .. "ElbowMid" },
			{ elbow + 0.075, side .. "Forearm" },
			{ 0.42, side .. "ForearmA" },
			{ 0.462, side .. "ForearmB" },
			{ 0.498, side .. "ForearmEnd" },
		},
		Dirt = function(angle, along)
			-- The outer elbow and the last of the sleeve rub on everything.
			local outer = math.max(0, math.cos(angle) * (if right then 1 else -1))
			return 0.16 + 0.55 * outer * Bump((along - elbow) / 0.05) + 0.4 * Bump((along - 0.5) / 0.03)
		end,
		Lump = 0.0085,
		Seed = if right then 3.7 else 11.2,
		SeamAngle = -math.pi / 2,
		Rings = { 0.02, 0.135, 0.236, 0.35, 0.468 },
	}
	local rows, columns = 75, 42
	local from = -0.135
	local first = Draw(sheet, tube, from, Cloth.SLEEVE_END, rows, columns, Surfaces.Cloth)
	morphs[side .. "Elbow"] =
		BendMorph(sheet, first, rows, columns, tube, from, Cloth.SLEEVE_END, if right then math.pi else 0, elbow, 0.062)
	Draw(sheet, tube, 0.408, 0.452, 9, columns, Surfaces.Orange, 0.0036)
end

-- The place of the boot's top on a trouser leg, metres down from the hip.
Cloth.LEG_END = 0.71

-- One trouser leg from inside the hips to inside the boot, and its bent folds.
function Cloth.Leg(sheet: Sheet.Sheet, side: Rig.Side, morphs: { [string]: Morph })
	local right = side == "Right"
	local random = Random.new(if right then 31 else 43)
	local knee = Rig.THIGH
	-- Down the leg is -Z of this frame, the front is +Y.
	local frame = Rig.Built[Rig.Index[side .. "Thigh"]] * CFrame.Angles(-math.pi / 2, 0, 0)
	local lean = if right then 1 else -1
	local tube: Tube = {
		Frame = frame,
		Radii = {
			{ -0.075, 0.078, 0.098, -0.004 * lean, 0 },
			{ 0, 0.094, 0.112, 0, -0.004 },
			{ 0.09, 0.098, 0.11, 0.004 * lean, -0.004 },
			{ 0.22, 0.09, 0.098, 0.005 * lean, 0 },
			{ 0.35, 0.08, 0.087, 0.004 * lean, 0.002 },
			{ knee, 0.079, 0.084, 0.003 * lean, 0.003 },
			{ 0.54, 0.077, 0.083, 0.003 * lean, -0.006 },
			{ 0.62, 0.075, 0.08, 0.002 * lean, -0.008 },
			{ 0.67, 0.077, 0.081, 0.001 * lean, -0.006 },
			{ Cloth.LEG_END + 0.03, 0.058, 0.062, 0, 0 },
		},
		Folds = Scatter(random, {
			{ 0.0, 0.8, 0.006 },
			{ 0.08, 0.9, 0.0075 },
			{ 0.2, 0.6, 0.0065 },
			{ 0.34, 1.0, 0.0075 },
			{ knee, 1.6, 0.0085 },
			{ 0.53, 1.2, 0.008 },
			{ 0.62, 1.6, 0.0095 },
			{ 0.7, 1.7, 0.009 },
		}, 74, 0.0088),
		Carry = {
			{ -0.07, "Hips" },
			{ 0.0, side .. "HipMid" },
			{ 0.1, side .. "Thigh" },
			{ knee - 0.09, side .. "Thigh" },
			{ knee, side .. "KneeMid" },
			{ knee + 0.09, side .. "Shin" },
		},
		Dirt = function(angle, along)
			local front = math.max(0, math.sin(angle))
			return 0.2 + 0.6 * front * Bump((along - knee) / 0.07) + 0.35 * math.clamp((along - 0.5) / 0.2, 0, 1)
		end,
		Lump = 0.012,
		Seed = if right then 21.3 else 33.9,
		SeamAngle = 0,
		Rings = { 0.13, 0.355, 0.52, 0.64 },
	}
	local rows, columns = 70, 36
	local from, to = -0.075, Cloth.LEG_END + 0.03
	local first = Draw(sheet, tube, from, to, rows, columns, Surfaces.Cloth)
	morphs[side .. "Knee"] = BendMorph(sheet, first, rows, columns, tube, from, to, -math.pi / 2, knee, 0.072)
	-- A narrow band above the knee, as on the sleeves.
	Draw(sheet, tube, 0.232, 0.262, 6, columns, Surfaces.Orange, 0.0036)
end

-- Hips to neck in one piece, with the sewn waist belt.
function Cloth.Body(sheet: Sheet.Sheet)
	local BASE = 0.845
	local tube: Tube = {
		-- Up the body is -Z of this frame, the back is +Y.
		Frame = CFrame.new(0, BASE, 0) * CFrame.Angles(math.pi / 2, 0, 0),
		Radii = {
			{ 0, 0.03, 0.05, 0, 0 },
			{ 0.022, 0.11, 0.105, 0, 0 },
			{ 0.06, 0.165, 0.132, 0, 0.002 },
			{ 0.12, 0.183, 0.143, 0, 0.003 },
			{ 0.18, 0.179, 0.14, 0, 0.002 },
			{ 0.25, 0.166, 0.13, 0, 0 },
			{ 0.32, 0.173, 0.134, 0, 0 },
			{ 0.42, 0.195, 0.146, 0, 0 },
			{ 0.52, 0.203, 0.148, 0, 0.002 },
			{ 0.585, 0.196, 0.142, 0, 0.004 },
			{ 0.63, 0.172, 0.132, 0, 0.002 },
			{ 0.665, 0.142, 0.122, 0, 0 },
			{ 0.7, 0.118, 0.114, 0, 0 },
		},
		Folds = Scatter(Random.new(5), {
			{ 0.03, 0.9, 0.006 },
			{ 0.12, 1.0, 0.0075 },
			{ 0.23, 1.8, 0.0095 },
			{ 0.32, 1.4, 0.009 },
			{ 0.45, 0.7, 0.007 },
			{ 0.6, 0.6, 0.0055 },
			{ 0.68, 0.3, 0.002 },
		}, 90, 0.0105),
		Carry = {
			{ 0.16, "Hips" },
			{ 0.29, "Spine" },
			{ 0.42, "Chest" },
		},
		Dirt = function(_, along)
			return 0.2 + 0.25 * Bump((along - 0.1) / 0.09)
		end,
		Lump = 0.014,
		Seed = 51.7,
		SeamAngle = 0,
		Rings = { 0.12, 0.3, 0.47, 0.6 },
	}
	Draw(sheet, tube, 0, 0.7, 48, 48, Surfaces.Cloth)
	Draw(sheet, tube, 0.196, 0.24, 5, 48, Surfaces.Strap, 0.006)
end

return Cloth
