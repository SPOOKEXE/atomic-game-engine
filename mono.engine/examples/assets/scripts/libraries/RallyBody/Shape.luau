--!strict
-- The lines of the KESTREL R4 as functions, in the car's frame: origin on the ground midway between the axles, -Z
-- forwards, +X right, metres. Panels are cut from these surfaces, so they meet, and the lanes that make the windscreen
-- and the cabin can take the openings from here instead of measuring a mesh.

local Vehicle = require(script.Parent.Parent.RallyDrive.Vehicle)

local Shape = {}

local create = vector.create

-- What the wheels are and where they stand is the driving's to say.
Shape.WheelBase = Vehicle.WheelBase
Shape.Track = Vehicle.Track
Shape.TyreRadius = Vehicle.WheelRadius
Shape.TyreWidth = 0.215
Shape.Front = -Shape.WheelBase / 2 -- z of the front axle
Shape.Rear = Shape.WheelBase / 2
Shape.ArchRadius = 0.375
Shape.ArchHeight = 0.33 -- centre of the arch's round
Shape.ArchWidth = 0.9 -- how far out the blisters stand
Shape.Crease = 0.7 -- height of the fold that runs from lamp to lamp

-- A curve through points { x, y } whose slope and bend do not jump, so that light runs evenly over it. Straight outside.
local function Curve(points: { { number } }): (x: number) -> number
	local count = #points
	local bends = table.create(count, 0)
	-- The natural cubic spline's three-term equations, solved in one sweep down and one up.
	local upper, right = table.create(count, 0), table.create(count, 0)
	for index = 2, count - 1 do
		local before, after = points[index][1] - points[index - 1][1], points[index + 1][1] - points[index][1]
		local slope = (points[index + 1][2] - points[index][2]) / after - (points[index][2] - points[index - 1][2]) / before
		local pivot = 2 * (before + after) - before * upper[index - 1]
		upper[index] = after / pivot
		right[index] = (6 * slope - before * right[index - 1]) / pivot
	end
	for index = count - 1, 2, -1 do
		bends[index] = right[index] - upper[index] * bends[index + 1]
	end
	local function At(x: number): number
		local index = 1
		while index < count - 1 and x > points[index + 1][1] do
			index += 1
		end
		local x0, x1 = points[index][1], points[index + 1][1]
		local y0, y1 = points[index][2], points[index + 1][2]
		local width = x1 - x0
		local slope = (y1 - y0) / width
		if x <= x0 then
			return y0 + (x - x0) * (slope - width * (2 * bends[index] + bends[index + 1]) / 6)
		elseif x >= x1 then
			return y1 + (x - x1) * (slope + width * (bends[index] + 2 * bends[index + 1]) / 6)
		end
		local a, b = (x1 - x) / width, (x - x0) / width
		return a * y0 + b * y1 + ((a * a * a - a) * bends[index] + (b * b * b - b) * bends[index + 1]) * width * width / 6
	end
	-- Points of a panel come in columns, so the same station is asked for many times over.
	local last, answer = 0 / 0, 0
	return function(x: number): number
		if x ~= last then
			last, answer = x, At(x)
		end
		return answer
	end
end
Shape.Curve = Curve

local function Smooth(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end
Shape.Smooth = Smooth

-- The smaller of two numbers with the corner between them rounded over `k`.
local function SoftLeast(a: number, b: number, k: number): number
	local h = math.max(k - math.abs(a - b), 0) / k
	return math.min(a, b) - h * h * k * 0.25
end
Shape.SoftLeast = SoftLeast

-- The tub ---------------------------------------------------------------------

-- Half the width at the crease, and the height where the side turns over into the top.
local Width = Curve({ { -1.8, 0.768 }, { -1.3, 0.79 }, { -0.7, 0.806 }, { 0, 0.814 }, { 0.8, 0.81 }, { 1.3, 0.796 }, { 1.84, 0.77 } })
local Shoulder = Curve({
	{ -1.9, 0.722 },
	{ -1.6, 0.782 },
	{ -1.27, 0.829 },
	{ -0.86, 0.874 },
	{ -0.3, 0.9 },
	{ 0.4, 0.915 },
	{ 1.2, 0.928 },
	{ 1.9, 0.908 },
})
Shape.Width = Width
Shape.Shoulder = Shoulder

-- The ends wrap round a corner of this radius. Past these stations the first number of `Tub` counts metres along the
-- corner instead of z.
Shape.NoseStation, Shape.TailStation = -1.8, 1.84
local NOSE_CORNER, TAIL_CORNER = 0.085, 0.09
Shape.NoseEnd = Shape.NoseStation - NOSE_CORNER * 1.45
Shape.TailEnd = Shape.TailStation + TAIL_CORNER * 1.45
Shape.TubBottom = 0.215

local function Side(z: number, y: number): number
	local wide = Width(z)
	local off = y - Shape.Crease
	-- Both halves are bowed: light runs over a pressed panel and does not lie on it in one tone.
	local low = wide + 0.05 * off - 0.17 * math.min(off, 0) ^ 2
	local high = wide - 0.09 * off - 0.5 * math.max(off, 0) ^ 2
	return SoftLeast(low, high, 0.012)
end
Shape.TubSide = Side

-- Where the flat of the side ends and the shoulder's round begins. The wing tops round over wide, the doors tight
-- under the glass.
local function ShoulderRound(z: number): number
	return 0.034 + 0.03 * Smooth(-0.7, -1.2, z)
end
function Shape.TubTop(z: number): number
	return Shoulder(z) - ShoulderRound(z)
end

-- The tub's skin: `along` is z, `up` goes 0 to 1 up the side, 1 to 2 over the shoulder, 2 to 3 to the car's middle.
function Shape.Tub(along: number, up: number): vector
	local z, inset, wrap = along, 0, 0
	if along < Shape.NoseStation then
		local angle = (Shape.NoseStation - along) / NOSE_CORNER
		z, inset, wrap = Shape.NoseStation - NOSE_CORNER * math.sin(angle), NOSE_CORNER * (1 - math.cos(angle)), angle
	elseif along > Shape.TailStation then
		local angle = (along - Shape.TailStation) / TAIL_CORNER
		z, inset, wrap = Shape.TailStation + TAIL_CORNER * math.sin(angle), TAIL_CORNER * (1 - math.cos(angle)), angle
	end
	local shoulder = Shoulder(z)
	local round = ShoulderRound(z)
	local top = shoulder - round
	if up <= 1 then
		local y = Shape.TubBottom + (top - Shape.TubBottom) * up
		return create(Side(z, y) - inset, y, z)
	end
	local edge = Side(z, top) - inset
	-- The round starts the way the side goes there, which is inwards above the fold and outwards below it.
	local corner = edge + (Side(z, top) - Side(z, top - 0.004)) / 0.004 * round
	local crown = 0.026 + 0.022 * Smooth(-0.6, -1.1, z) + 0.034 * Smooth(1.3, 1.8, z)
	-- The bonnet's lip curls down at the front.
	local curl = if z < -1.7 then 0.016 * ((-1.7 - z) / 0.19) ^ 2 else 0
	local function Top(x: number): number
		local bulge = 0.016 * (1 - Smooth(0.17, 0.29, x)) * Smooth(-0.95, -1.15, z) * Smooth(-1.86, -1.55, z)
		return shoulder + crown * (1 - (x / corner) ^ 2) + bulge - curl
	end
	local at: vector
	if up < 2 then
		local t = up - 1
		local reach = round * 1.25
		local a, b, c = (1 - t) * (1 - t), 2 * t * (1 - t), t * t
		at = create(a * edge + b * corner + c * (corner - reach), a * top + b * Top(corner) + c * Top(corner - reach), z)
	else
		local x = (corner - round * 1.25) * (3 - up)
		at = create(x, Top(x), z)
	end
	-- Seen from above the nose is an arc.
	local bow = 0.05 * Smooth(-1.25, -1.86, z) * (1 - (at.x / corner) ^ 2)
	return create(at.x, at.y, at.z - bow)
end

-- The `up` of a height on the side at `along`.
function Shape.TubUp(along: number, y: number): number
	local z = math.clamp(along, -1.88, 1.93)
	return (y - Shape.TubBottom) / (Shape.TubTop(z) - Shape.TubBottom)
end

-- The `up` on the tub's top that lies `x` metres from the middle.
function Shape.TubAcross(along: number, x: number): number
	local low, high = 1, 3
	for _ = 1, 14 do
		local middle = (low + high) / 2
		if Shape.Tub(along, middle).x > x then
			low = middle
		else
			high = middle
		end
	end
	return low
end

-- The glasshouse --------------------------------------------------------------

-- The windscreen's sheet: the middle of its foot and of its head, and half its width there. The cabin and the water on
-- the glass work from these numbers too, so the glass is moved here and nowhere else.
local FOOT, HEAD = create(0, 0.93, -0.86), create(0, 1.34, 0.03)
local HALF_FOOT, HALF_HEAD = 0.7, 0.62
-- Off the sheet, in metres: the sides stand back by `BACK_FOOT` at the foot and `BACK_HEAD` at the head, and hang down by
-- `DROP` at the head. The middle is blown out by `BULGE` / 4.
local BACK_FOOT, BACK_HEAD, DROP, BULGE = 0.085, 0.05, 0.024, 0.05
Shape.ScreenFoot, Shape.ScreenHead = FOOT, HEAD
Shape.ScreenHalfFoot, Shape.ScreenHalfHead = HALF_FOOT, HALF_HEAD
Shape.ScreenBackFoot, Shape.ScreenBackHead = BACK_FOOT, BACK_HEAD
Shape.ScreenDrop, Shape.ScreenBulge = DROP, BULGE
local LEAN = vector.normalize(HEAD - FOOT)

-- The windscreen, on its inner face: `across` -1 left to 1 right, `up` 0 at the scuttle to 1 at the roof.
function Shape.Windscreen(across: number, up: number): vector
	local square = across * across
	local bulge = BULGE * up * (1 - up)
	return create(
		across * (HALF_FOOT + (HALF_HEAD - HALF_FOOT) * up),
		FOOT.y + (HEAD.y - FOOT.y) * up - DROP * square * up + bulge * LEAN.z,
		FOOT.z + (HEAD.z - FOOT.z) * up + (BACK_FOOT + (BACK_HEAD - BACK_FOOT) * up) * square - bulge * LEAN.y
	)
end

-- The `z` of the front pillar's rear edge at a height, where the door begins.
local PILLAR_FOOT, PILLAR_SLOPE = -0.756, 2.21
function Shape.Pillar(y: number): number
	return PILLAR_FOOT + (y - 0.915) * PILLAR_SLOPE
end

-- The outer face of the side of the glasshouse as x at a z and a height.
function Shape.CabinSide(z: number, y: number): vector
	local up = y - 0.93
	local x = 0.757 - 0.15 * up - 0.31 * up * up
	if z < 0.1 then
		x -= 0.036 * ((0.1 - z) / 0.85) ^ 2
	elseif z > 0.4 then
		x -= 0.06 * ((z - 0.4) / 1.3) ^ 2
	end
	return create(x, y, z)
end

-- Where the roof's skin begins behind the glass.
Shape.RoofFront = 0.075

-- Height of the gutter over the doors, and of the roof along the car's middle.
local Rail = Curve({ { -0.12, 1.292 }, { 0.15, 1.316 }, { 0.6, 1.33 }, { 1.1, 1.323 }, { 1.45, 1.302 } })
local Ridge = Curve({ { -0.12, 1.314 }, { 0.1, 1.357 }, { 0.5, 1.394 }, { 0.9, 1.396 }, { 1.25, 1.374 }, { 1.45, 1.348 } })
Shape.Rail = Rail
Shape.Ridge = Ridge

function Shape.Roof(x: number, z: number): vector
	local rail, ridge = Rail(z) + 0.012, Ridge(z)
	return create(x, ridge - (ridge - rail) * (math.abs(x) / 0.63) ^ 2.1, z)
end

-- The rear window, as `Windscreen`: `up` 0 at the tail to 1 at the roof.
function Shape.RearScreen(across: number, up: number): vector
	local square = across * across
	local bulge = 0.05 * up * (1 - up)
	return create(
		across * (0.62 - 0.06 * up),
		0.955 + 0.375 * up - (0.012 * up + 0.022) * square + bulge * 0.7,
		1.81 - 0.35 * up - (0.06 - 0.02 * up) * square + bulge * 0.7
	)
end

export type Corner = { X: number, Y: number, Radius: number }

-- A closed outline with rounded corners as `sides` points along each side and `turns` round each corner. Two outlines
-- of the same counts match point for point, so what lies between them is a frame. The first point is repeated last.
function Shape.Outline(corners: { Corner }, sides: number, turns: number): { vector }
	local points: { vector } = {}
	local count = #corners
	local function Ends(index: number): (vector, vector, vector)
		local corner = corners[index]
		local last, following = corners[(index - 2) % count + 1], corners[index % count + 1]
		local at = create(corner.X, corner.Y, 0)
		local back = vector.normalize(create(last.X, last.Y, 0) - at)
		local on = vector.normalize(create(following.X, following.Y, 0) - at)
		local half = math.acos(math.clamp(vector.dot(back, on), -1, 1)) / 2
		local cut = corner.Radius / math.tan(half)
		return at + back * cut, at, at + on * cut
	end
	for index = 1, count do
		local from, at, to = Ends(index)
		for turn = 0, turns do
			local t = turn / turns
			-- Close to an arc for corners near a right angle.
			local weight = 1.2 - 0.4 * math.abs(t - 0.5)
			local a, b, c = (1 - t) * (1 - t), 2 * t * (1 - t) * weight, t * t
			table.insert(points, (from * a + at * b + to * c) / (a + b + c))
		end
		local following = Ends(index % count + 1)
		for step = 1, sides - 1 do
			table.insert(points, to + (following - to) * (step / sides))
		end
	end
	table.insert(points, points[1])
	return points
end

-- The side windows' openings as { z, y } corners on `CabinSide`, clockwise seen from the right from the lower front.
Shape.DoorWindow = {
	{ X = -0.6, Y = 0.945, Radius = 0.022 },
	{ X = 0.15, Y = 1.28, Radius = 0.05 },
	{ X = 0.468, Y = 1.292, Radius = 0.03 },
	{ X = 0.468, Y = 0.95, Radius = 0.03 },
} :: { Corner }
Shape.QuarterWindow = {
	{ X = 0.6, Y = 0.965, Radius = 0.035 },
	{ X = 0.6, Y = 1.29, Radius = 0.03 },
	{ X = 1.12, Y = 1.284, Radius = 0.045 },
	{ X = 1.36, Y = 0.975, Radius = 0.045 },
} :: { Corner }
-- The windscreen's and the rear window's clear glass, in the two numbers of their surfaces.
Shape.WindscreenOpening = {
	{ X = -0.965, Y = 0.035, Radius = 0.05 },
	{ X = -0.95, Y = 0.97, Radius = 0.06 },
	{ X = 0.95, Y = 0.97, Radius = 0.06 },
	{ X = 0.965, Y = 0.035, Radius = 0.05 },
} :: { Corner }
Shape.RearOpening = {
	{ X = -0.93, Y = 0.07, Radius = 0.07 },
	{ X = -0.91, Y = 0.91, Radius = 0.07 },
	{ X = 0.91, Y = 0.91, Radius = 0.07 },
	{ X = 0.93, Y = 0.07, Radius = 0.07 },
} :: { Corner }

return Shape
