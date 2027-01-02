--!strict
-- Tuft without fur: the undercoat, the bare parts and what each point of them is skinned to.
--
-- A `Patch` is one grid of points. The body is a lathe through rings that a face is pressed into;
-- arms, legs, tail and ears are tubes that end inside it, where fur hides the seam. `Fur` grows
-- its hairs on the patches that name a coat.

local Rig = require(script.Parent.Rig)

local Shape = {}

-- What the shader paints. The numbers are read there.
Shape.Region = {
	Undercoat = 0,
	Skin = 1,
	Nose = 2,
	Horn = 3,
	Eye = 4,
	Liner = 5,
	Mouth = 7,
}

export type Weights = { [string]: number }
export type Patch = {
	Name: string,
	Positions: { Vector3 },
	Normals: { Vector3 },
	-- Three places in `Positions` for each triangle, counter-clockwise from outside.
	Triangles: { number },
	Skin: (at: Vector3, along: number) -> Weights,
	Region: number,
	-- How far along the patch each point is, 0 to 1, and a free vector for the shader.
	Along: { number },
	Extra: { Vector3 }?,
	-- How black the hide is under a coat that turns black there.
	Dark: ((along: number) -> number)?,
	-- How much of the sky the body hides from a point under a coat, as the hairs there have it.
	Shelter: ((at: Vector3, normal: Vector3, along: number) -> number)?,
	-- Of things worn: stitches or turns of a rope along the patch, and how loose the cloth is.
	Stitches: number?,
	-- How far a gear patch moves in the wind. On hide, 1 is an ear.
	Loose: ((at: Vector3) -> number)?,
	-- Points on each ring, for how far round a point is.
	Round: number,
}

local function Smooth(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end
Shape.Smooth = Smooth

local function CatmullRom(a: number, b: number, c: number, d: number, t: number): number
	return 0.5 * (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t * t + (3 * b - a - 3 * c + d) * t * t * t)
end

-- Rows of numbers read at `t` from 0 to 1 through a smooth curve.
local function Curve(rows: { { number } }, t: number, column: number): number
	local span = math.clamp(t, 0, 1) * (#rows - 1)
	local index = math.min(math.floor(span), #rows - 2)
	local function Row(at: number): number
		return rows[math.clamp(at, 0, #rows - 1) + 1][column]
	end
	return CatmullRom(Row(index - 1), Row(index), Row(index + 1), Row(index + 2), span - index)
end

-- The body from under to crown: half width, height, half depth, how far back the ring sits.
local RINGS = {
	{ 0.0, 0.112, 0.0, 0.0 },
	{ 0.105, 0.12, 0.1, 0.0 },
	{ 0.188, 0.165, 0.175, 0.0 },
	{ 0.226, 0.25, 0.208, -0.006 },
	{ 0.222, 0.335, 0.206, -0.008 },
	{ 0.196, 0.415, 0.182, 0.0 },
	{ 0.184, 0.475, 0.17, 0.0 },
	{ 0.202, 0.535, 0.182, -0.006 },
	{ 0.226, 0.605, 0.198, -0.01 },
	{ 0.224, 0.675, 0.196, -0.008 },
	{ 0.19, 0.745, 0.172, 0.0 },
	{ 0.125, 0.8, 0.118, 0.0 },
	{ 0.052, 0.826, 0.05, 0.0 },
	{ 0.0, 0.83, 0.0, 0.0 },
}

Shape.Eye = { X = 0.086, Y = 0.645, Z = -0.153, Radius = 0.05 }
-- The rim of an eye is drawn on a plane before the head, which turns away faster than the eye does: how far that
-- plane tips and turns, on Tuft's right.
local SOCKET = CFrame.new(Shape.Eye.X, Shape.Eye.Y, Shape.Eye.Z) * CFrame.Angles(0.06, -0.42, 0)
Shape.Nose = Vector3.new(0, 0.592, -0.252)
Shape.FaceCentre = Vector3.new(0, 0.6, -0.2)

-- Half the thickness of the dark rim, by the sine of the way round it from Tuft's side. It is heavy above, as lashes
-- are, and gone below, so it is a line of the face and no ring.
local RIM = Shape.Eye.Radius * 0.83 + 0.001
local function RimHeavy(up: number): number
	return 0.0008 + 0.0056 * Smooth(-0.55, 0.75, up)
end

-- The edge of an eye, rim and all, on the plane of the rim: how far it is from the middle. It is an ellipse that
-- stands a little higher than the ball. `TuftHide` draws the same one on the ball and on the skin (`Rimmed` there),
-- so it stays whole where one cuts through the other: far from the middle of the world places are only good to some
-- millimetres of depth.
local function EyeEdge(up: number): number
	local wide, high, above = 0.044, 0.0381, 0.0043
	local a = (1 - up * up) / (wide * wide) + up * up / (high * high)
	local b = up * above / (high * high)
	return (b + math.sqrt(b * b + a * (1 - above * above / (high * high)))) / a
end

-- How far a point of the head lies outside that edge.
function Shape.BesideEye(at: Vector3): number
	local spot = SOCKET:PointToObjectSpace(Vector3.new(math.abs(at.X), at.Y, at.Z))
	local far = math.sqrt(spot.X * spot.X + spot.Y * spot.Y)
	return far - EyeEdge(spot.Y / math.max(far, 1e-6))
end

local function Bump(x: number, y: number, cx: number, cy: number, wide: number, high: number): number
	local dx, dy = (x - cx) / wide, (y - cy) / high
	return math.exp(-(dx * dx + dy * dy))
end

-- How far the muzzle, the cheeks and the sockets press the front of the head out or in.
local function FacePush(x: number, y: number): number
	return 0.05 * Bump(x, y, 0, 0.568, 0.062, 0.042)
		+ 0.014 * (Bump(x, y, 0.105, 0.565, 0.05, 0.04) + Bump(x, y, -0.105, 0.565, 0.05, 0.04))
		- 0.007 * (Bump(x, y, 0.086, 0.645, 0.05, 0.045) + Bump(x, y, -0.086, 0.645, 0.05, 0.045))
		+ 0.013 * (Bump(x, y, 0.085, 0.712, 0.05, 0.022) + Bump(x, y, -0.085, 0.712, 0.05, 0.022))
end

-- A point of the body at `turn` round (0 is Tuft's right, a quarter is the back) and `rise` 0 to 1.
function Shape.BodyAt(turn: number, rise: number): Vector3
	local wide, high = math.max(Curve(RINGS, rise, 1), 0), Curve(RINGS, rise, 2)
	local deep, back = math.max(Curve(RINGS, rise, 3), 0), Curve(RINGS, rise, 4)
	local angle = turn * 2 * math.pi
	local x, z = math.cos(angle) * wide, math.sin(angle) * deep
	if z < 0 then
		z -= FacePush(x, high) * math.min(-z / 0.1, 1)
	end
	return Vector3.new(x, high, z + back)
end

-- How far up the body's rings a height is.
function Shape.RiseAt(y: number): number
	local low, high = 0, 1
	for _ = 1, 24 do
		local middle = (low + high) / 2
		if Curve(RINGS, middle, 2) < y then
			low = middle
		else
			high = middle
		end
	end
	return low
end

-- Half the width of the mouth.
Shape.MouthWide = 0.066

-- How much a point across the mouth follows its corner.
local function CornerAt(x: number): number
	return Smooth(0.2, 1, math.abs(x) / Shape.MouthWide)
end

-- The line of the mouth at rest, with the dip of a muzzle under the nose.
function Shape.MouthHeight(x: number): number
	return 0.547 + 0.007 * (x / 0.05) ^ 2 + 0.004 * math.exp(-((x / 0.012) ^ 2))
end

-- The front of the bare face at a spot, for what sits on it.
function Shape.FaceFront(x: number, y: number): number
	local rise = Shape.RiseAt(y)
	local wide, deep = Curve(RINGS, rise, 1), Curve(RINGS, rise, 3)
	local across = math.clamp(x / wide, -1, 1)
	return Curve(RINGS, rise, 4) - deep * math.sqrt(1 - across * across) - FacePush(x, y)
end

function Shape.BodySkin(at: Vector3): Weights
	local chest = Smooth(0.22, 0.37, at.Y)
	local head = Smooth(0.45, 0.545, at.Y)
	local belly = 0.55 * Bump(at.X, at.Y, 0, 0.28, 0.17, 0.09) * Smooth(0.0, -0.14, at.Z)
	local front = Smooth(-0.1, -0.16, at.Z)
	local browR = 0.75 * Bump(at.X, at.Y, 0.088, 0.715, 0.05, 0.028) * front
	local browL = 0.75 * Bump(at.X, at.Y, -0.088, 0.715, 0.05, 0.028) * front
	local jaw = 0.7 * Bump(at.X, at.Y, 0, 0.525, 0.055, 0.025) * front
	-- Skin at the lips goes with them, and the cheek over a corner is pushed up by a smile.
	local lips = CornerAt(at.X) * math.exp(-((at.Y - Shape.MouthHeight(at.X)) / 0.016) ^ 2) * Smooth(0.1, 0.07, math.abs(at.X))
	local cheek = 0.7 * Bump(math.abs(at.X), at.Y, 0.082, 0.577, 0.036, 0.024)
	local smile = math.max(lips, cheek) * front * (1 - browL) * (1 - browR)
	jaw *= 1 - smile
	local rest = 1 - belly
	return {
		[if at.X < 0 then "MouthL" else "MouthR"] = head * smile,
		Belly = belly,
		Hips = rest * (1 - chest),
		Chest = rest * chest * (1 - head),
		Head = head * (1 - browL - browR - jaw - smile),
		BrowL = head * browL,
		BrowR = head * browR,
		Jaw = head * jaw,
	}
end

-- Where a strap of the backpack runs on Tuft's right side: degrees round from there, a quarter being
-- the back, and height. In under the head behind the shoulder, out under the chin, down the chest and
-- back under the arm.
local STRAP = {
	{ 66, 0.47 }, { 30, 0.502 }, { 0, 0.505 }, { -40, 0.505 }, { -63, 0.516 }, { -62, 0.462 }, { -57, 0.4 }, { -47, 0.342 }, { -24, 0.302 }, { 14, 0.292 }, { 66, 0.31 },
}

-- A point of that strap, `along` from 0 to 1, on the hide, and the way out from the hide there.
function Shape.StrapAt(along: number, side: number): (Vector3, Vector3)
	local turn, rise = Curve(STRAP, along, 1) / 360, Shape.RiseAt(Curve(STRAP, along, 2))
	local at = Shape.BodyAt(turn, rise)
	local out = (Shape.BodyAt(turn - 0.01, rise) - Shape.BodyAt(turn + 0.01, rise)):Cross(
		Shape.BodyAt(turn, rise + 0.01) - Shape.BodyAt(turn, rise - 0.01)
	).Unit
	local mirror = Vector3.new(side, 1, 1)
	return at * mirror, out * mirror
end

-- A closed grid: `round` points on each of `rows + 1` rings, joined across the seam. A ring point
-- may ask for its normal; the rest are taken from the faces.
function Shape.Lathe(
	name: string,
	round: number,
	rows: number,
	region: number,
	skin: (at: Vector3, along: number) -> Weights,
	at: (turn: number, rise: number) -> Vector3
): Patch
	local patch: Patch = {
		Name = name,
		Positions = {},
		Normals = {},
		Triangles = {},
		Skin = skin,
		Region = region,
		Along = {},
		Round = round,
	}
	for row = 0, rows do
		for column = 0, round - 1 do
			table.insert(patch.Positions, at(column / round, row / rows))
			table.insert(patch.Along, row / rows)
		end
	end
	local sums: { Vector3 } = table.create(#patch.Positions, Vector3.zero)
	local function Face(a: number, b: number, c: number)
		local pa, pb, pc = patch.Positions[a], patch.Positions[b], patch.Positions[c]
		local cross = (pb - pa):Cross(pc - pa)
		if cross.Magnitude < 1e-10 then
			return
		end
		for _, corner in { a, b, c } do
			sums[corner] += cross
			table.insert(patch.Triangles, corner)
		end
	end
	for row = 0, rows - 1 do
		for column = 0, round - 1 do
			local a = row * round + column + 1
			local b = row * round + (column + 1) % round + 1
			local c, d = a + round, b + round
			Face(a, c, b)
			Face(b, c, d)
		end
	end
	-- The points of a pole are one place, so they share one normal.
	for _, row in { 0, rows } do
		local first = row * round + 1
		local together = Vector3.zero
		for index = first, first + round - 1 do
			together += sums[index]
		end
		if (patch.Positions[first] - patch.Positions[first + 1]).Magnitude < 1e-6 then
			for index = first, first + round - 1 do
				sums[index] = together
			end
		end
	end
	for index, sum in sums do
		patch.Normals[index] = if sum.Magnitude > 1e-12 then sum.Unit else Vector3.yAxis
	end
	return patch
end

type Station = { At: Vector3, Wide: number, Thick: number }

-- A tube through stations. `flat` is the way its `Thick` radius points.
local function Tube(
	name: string,
	round: number,
	rows: number,
	region: number,
	stations: { Station },
	flat: Vector3,
	skin: (at: Vector3, along: number) -> Weights
): Patch
	local table_: { { number } } = {}
	for _, station in stations do
		table.insert(table_, { station.At.X, station.At.Y, station.At.Z, station.Wide, station.Thick })
	end
	local function Centre(t: number): Vector3
		return Vector3.new(Curve(table_, t, 1), Curve(table_, t, 2), Curve(table_, t, 3))
	end
	return Shape.Lathe(name, round, rows, region, skin, function(turn, rise)
		local ahead = (Centre(math.min(rise + 0.02, 1)) - Centre(math.max(rise - 0.02, 0))).Unit
		local side = ahead:Cross(flat).Unit
		local up = side:Cross(ahead).Unit
		local angle = turn * 2 * math.pi
		return Centre(rise)
			+ side * math.cos(angle) * math.max(Curve(table_, rise, 4), 0)
			+ up * math.sin(angle) * math.max(Curve(table_, rise, 5), 0)
	end)
end
Shape.Tube = Tube

local function Ball(name: string, region: number, centre: Vector3, radii: Vector3, joint: string, round: number, rows: number): Patch
	return Shape.Lathe(name, round, rows, region, function()
		return { [joint] = 1 }
	end, function(turn, rise)
		local tilt = (rise - 0.5) * math.pi
		local angle = turn * 2 * math.pi
		return centre
			+ Vector3.new(
				radii.X * math.cos(tilt) * math.cos(angle),
				radii.Y * math.sin(tilt),
				radii.Z * math.cos(tilt) * math.sin(angle)
			)
	end)
end
Shape.Ball = Ball

-- Weights along a chain: joint `n` takes over from `n - 1` around the place it stands at.
local function Chain(joints: { string }, turns: { number }, soft: number): (at: Vector3, along: number) -> Weights
	return function(_, along)
		local weights: Weights = {}
		local left = 1
		for index = #joints, 2, -1 do
			local share = Smooth(turns[index] - soft, turns[index] + soft, along)
			weights[joints[index]] = left * share
			left *= 1 - share
		end
		weights[joints[1]] = left
		return weights
	end
end

local function At(name: string): Vector3
	return Rig.Joints[Rig.Slots[name] + 1].At
end

export type Tuft = {
	-- Patches hairs grow on, by coat.
	Coats: { [string]: Patch },
	-- Patches drawn bare, the undercoat of the coats among them.
	Bare: { Patch },
}

-- How much of the open sky the body itself hides from a point of the hide, 0 to 1: under the chin, under the arms
-- and below the belly. The engine's own occlusion is too small and too near to shape a round body.
function Shape.ShelterAt(name: string, at: Vector3, normal: Vector3, along: number): number
	local under = 0.55 * math.max(-normal.Y, 0)
	local side = math.abs(at.X)
	if name == "Body" then
		local chin = math.exp(-((at.Y - 0.485) / 0.043) ^ 2) * (0.66 - 0.3 * Smooth(-0.02, 0.12, at.Z))
		local arm = 0.6 * math.exp(-((at.Y - 0.34) / 0.1) ^ 2) * Smooth(0.13, 0.205, side) * Smooth(0.16, 0.06, math.abs(at.Z))
		local low = 0.75 * Smooth(0.25, 0.13, at.Y)
		return math.min(math.max(chin, arm, low) + under * 0.6, 1)
	elseif string.sub(name, 1, 3) == "Arm" then
		local inner = if at.X < 0 then normal.X else -normal.X
		return math.min(0.65 * math.max(inner, 0) + under, 1)
	elseif string.sub(name, 1, 3) == "Leg" then
		return 0.45 + 0.35 * Smooth(0.5, 0.1, along)
	end
	return under
end

function Shape.Build(): Tuft
	local coats: { [string]: Patch } = {}
	local bare: { Patch } = {}
	local region = Shape.Region
	local function Bare(patch: Patch): Patch
		table.insert(bare, patch)
		return patch
	end
	local function Coat(patch: Patch, from: number?, to: number?)
		if from ~= nil and to ~= nil then
			patch.Dark = function(along)
				return Smooth(from, to, along)
			end
		end
		patch.Shelter = function(at, normal, along)
			return Shape.ShelterAt(patch.Name, at, normal, along)
		end
		coats[patch.Name] = patch
		Bare(patch)
	end

	Coat(Shape.Lathe("Body", 72, 60, region.Undercoat, function(at)
		return Shape.BodySkin(at)
	end, Shape.BodyAt))

	for _, side in { "L", "R" } do
		local x = if side == "L" then -1 else 1
		local function Joint(name: string): Vector3
			return At(name .. side)
		end
		Coat(Tube("Arm" .. side, 16, 14, region.Undercoat, {
			{ At = Joint("Arm") - Vector3.new(0.05 * x, -0.02, 0), Wide = 0.05, Thick = 0.05 },
			{ At = Joint("Arm"), Wide = 0.066, Thick = 0.066 },
			{ At = Joint("Arm"):Lerp(Joint("Elbow"), 0.5), Wide = 0.062, Thick = 0.062 },
			{ At = Joint("Elbow"), Wide = 0.055, Thick = 0.055 },
			{ At = Joint("Hand"), Wide = 0.04, Thick = 0.04 },
			{ At = Joint("Hand") + Vector3.new(0.012 * x, -0.018, 0), Wide = 0, Thick = 0 },
		}, Vector3.zAxis, Chain({ "Chest", "Arm" .. side, "Elbow" .. side, "Hand" .. side }, { 0, 0.2, 0.6, 0.86 }, 0.14)), 0.72, 0.9)
		Coat(Tube("Leg" .. side, 16, 12, region.Undercoat, {
			{ At = Joint("Leg") + Vector3.new(0, 0.06, 0), Wide = 0.05, Thick = 0.06 },
			{ At = Joint("Leg"), Wide = 0.088, Thick = 0.092 },
			{ At = Joint("Knee"), Wide = 0.074, Thick = 0.076 },
			{ At = Joint("Foot"), Wide = 0.052, Thick = 0.055 },
			{ At = Joint("Foot") - Vector3.new(0, 0.022, 0), Wide = 0, Thick = 0 },
		}, Vector3.zAxis, Chain({ "Hips", "Leg" .. side, "Knee" .. side, "Foot" .. side }, { 0, 0.2, 0.5, 0.78 }, 0.14)), 0.62, 0.84)
		Coat(Tube("Ear" .. side, 18, 14, region.Undercoat, {
			{ At = Joint("Ear") - Vector3.new(0.04 * x, 0, 0), Wide = 0.03, Thick = 0.016 },
			{ At = Joint("Ear") + Vector3.new(0.02 * x, 0.012, 0), Wide = 0.036, Thick = 0.017 },
			{ At = Joint("EarTip") + Vector3.new(-0.015 * x, 0.008, 0), Wide = 0.046, Thick = 0.016 },
			{ At = Joint("EarTip") + Vector3.new(0.03 * x, -0.03, 0), Wide = 0.04, Thick = 0.013 },
			{ At = Joint("EarTip") + Vector3.new(0.05 * x, -0.08, 0), Wide = 0.018, Thick = 0.008 },
			{ At = Joint("EarTip") + Vector3.new(0.053 * x, -0.095, 0), Wide = 0, Thick = 0 },
		}, Vector3.new(0.35 * x, 1, -0.25).Unit, Chain({ "Head", "Ear" .. side, "EarTip" .. side }, { 0, 0.14, 0.5 }, 0.12)))

		-- Tells the hide that this is the skin of an ear.
		coats["Ear" .. side].Loose = function()
			return 1
		end

		-- Mitts: a palm, a thumb and three stubs.
		local hand = "Hand" .. side
		local palm = Joint("Hand") + Vector3.new(0.02 * x, -0.034, -0.002)
		Bare(Ball("Palm" .. side, region.Skin, palm, Vector3.new(0.03, 0.036, 0.034), hand, 14, 10))
		Bare(Ball("Thumb" .. side, region.Skin, palm + Vector3.new(-0.018 * x, -0.004, -0.028), Vector3.new(0.014, 0.022, 0.014), hand, 10, 7))
		for finger = -1, 1 do
			Bare(Ball(
				"Finger" .. side,
				region.Skin,
				palm + Vector3.new(0.01 * x, -0.034 + 0.004 * math.abs(finger), 0.02 * finger),
				Vector3.new(0.014, 0.024, 0.0125),
				hand,
				10,
				7
			))
		end

		-- Pads, on the inner side of the hand and under the foot.
		local function Pad(at: Vector3, half: Vector3, joint: string)
			Bare(Ball("Pad" .. side, region.Skin, at, half, joint, 10, 6)).Dark = function()
				return 1
			end
		end
		Pad(palm + Vector3.new(-0.021 * x, -0.006, 0.002), Vector3.new(0.012, 0.018, 0.017), hand)

		local foot = "Foot" .. side
		local sole = Joint("Foot") + Vector3.new(0.002 * x, -0.022, -0.028)
		Bare(Ball("Sole" .. side, region.Skin, sole, Vector3.new(0.05, 0.034, 0.078), foot, 16, 10))
		Pad(sole + Vector3.new(0, -0.026, 0.02), Vector3.new(0.024, 0.0105, 0.026), foot)
		for toe = -1, 1 do
			Bare(Ball(
				"Toe" .. side,
				region.Skin,
				sole + Vector3.new(0.027 * toe, -0.008, -0.062 + 0.01 * math.abs(toe)),
				Vector3.new(0.018, 0.021, 0.026),
				foot,
				10,
				7
			))
		end

		Bare(Tube("Horn" .. side, 14, 22, region.Horn, {
			{ At = Vector3.new(0.098 * x, 0.76, -0.02), Wide = 0.026, Thick = 0.026 },
			{ At = Vector3.new(0.112 * x, 0.815, -0.022), Wide = 0.026, Thick = 0.026 },
			{ At = Vector3.new(0.134 * x, 0.868, -0.016), Wide = 0.0215, Thick = 0.0215 },
			{ At = Vector3.new(0.146 * x, 0.918, 0.0), Wide = 0.015, Thick = 0.015 },
			{ At = Vector3.new(0.138 * x, 0.962, 0.016), Wide = 0.0075, Thick = 0.0075 },
			{ At = Vector3.new(0.122 * x, 0.99, 0.022), Wide = 0, Thick = 0 },
		}, Vector3.zAxis, function()
			return { Head = 1 }
		end))

		-- The eye looks a little outward. `Extra` is the point on the ball in the eye's own space.
		local spec = Shape.Eye
		local middle = Vector3.new(spec.X * x, spec.Y, spec.Z)
		local gaze = CFrame.new(middle) * CFrame.Angles(0, -0.24 * x, 0)
		local eye = Ball("Eye" .. side, region.Eye, middle, Vector3.one * spec.Radius, "Head", 28, 18)
		-- Which side it is on, for the tilt of the lids that the shader paints on it.
		eye.Dark = function()
			return x
		end
		eye.Extra = {}
		for index, point in eye.Positions do
			(eye.Extra :: { Vector3 })[index] = gaze:PointToObjectSpace(point).Unit
			-- Outside its edge the ball is painted as skin, and lit as the skin beside it.
			local flat = Smooth(-0.001, 0.003, Shape.BesideEye(point))
			eye.Normals[index] = eye.Normals[index]:Lerp(SOCKET.LookVector * Vector3.new(x, 1, 1), flat).Unit
		end
		Bare(eye)
		-- The dark rim the ball sits in stands out of the skin above. Below it goes in, where nothing can bring it
		-- back out: there the edge is only drawn.
		local outside = Vector3.new(x, 1, 1)
		Bare(Shape.Lathe("Rim" .. side, 26, 8, region.Liner, function()
			return { Head = 1 }
		end, function(turn, rise)
			local round, across = turn * 2 * math.pi, rise * 2 * math.pi
			local up = math.sin(round)
			local heavy = RimHeavy(up)
			-- Its outer side stays within the edge that is drawn.
			local aside = math.cos(across)
			local out = RIM + aside * (if aside > 0 then math.clamp(EyeEdge(up) - RIM, 0, heavy) else heavy)
			return SOCKET:PointToWorldSpace(Vector3.new(
				math.cos(round) * x * out,
				up * out,
				-0.032 - math.sin(across) * heavy * 0.72 + 0.02 * Smooth(0, -0.35, up)
			)) * outside
		end))
	end

	Coat(Tube("Tail", 16, 16, region.Undercoat, {
		{ At = At("Tail1") - Vector3.new(0, 0, 0.05), Wide = 0.03, Thick = 0.03 },
		{ At = At("Tail1") + Vector3.new(0, 0, 0.03), Wide = 0.034, Thick = 0.034 },
		{ At = At("Tail2"), Wide = 0.045, Thick = 0.045 },
		{ At = At("Tail3"), Wide = 0.044, Thick = 0.044 },
		{ At = At("Tail3") + Vector3.new(0, 0.062, 0.045), Wide = 0.026, Thick = 0.026 },
		{ At = At("Tail3") + Vector3.new(0, 0.09, 0.056), Wide = 0, Thick = 0 },
	}, Vector3.xAxis, Chain({ "Hips", "Tail1", "Tail2", "Tail3" }, { 0, 0.12, 0.4, 0.62 }, 0.12)), 0.46, 0.62)

	Bare(Ball("Nose", region.Nose, Shape.Nose, Vector3.new(0.023, 0.016, 0.015), "Head", 18, 12))

	return { Coats = coats, Bare = bare }
end

-- The mouth: a lip line, and an opening that is shut until the jaw drops. The corners follow
-- `MouthL` and `MouthR`, so a smile is a pose of joints like any other.
function Shape.Mouth(): { Patch }
	local region = Shape.Region
	local wide = Shape.MouthWide
	local columns = 18
	-- The face where the short coat ends, so hairs do not cover the line.
	local function Line(x: number): Vector3
		local y = Shape.MouthHeight(x)
		return Vector3.new(x, y, Shape.FaceFront(x, y) - 0.0045 - 0.0022 * CornerAt(x))
	end
	local function Skin(lower: number): (at: Vector3, along: number) -> Weights
		return function(at)
			-- Both lips follow a corner alike, so a shut mouth stays shut in a smile.
			local corner = CornerAt(at.X)
			return {
				[if at.X < 0 then "MouthL" else "MouthR"] = corner,
				Jaw = lower * (1 - corner),
				Head = (1 - lower) * (1 - corner),
			}
		end
	end
	local patches: { Patch } = {}
	for _, lower in { 0, 1 } do
		table.insert(
			patches,
			Shape.Lathe(
				if lower == 0 then "LipUpper" else "LipLower",
				6,
				columns,
				region.Liner,
				Skin(lower),
				function(turn, rise)
					local x = (rise * 2 - 1) * wide
					local thick = 0.0038 * math.sqrt(math.max(1 - (rise * 2 - 1) ^ 4, 0)) + 1e-5
					local angle = turn * 2 * math.pi
					return Line(x) + Vector3.new(0, math.cos(angle) * thick, math.sin(angle) * thick)
				end
			)
		)
	end
	-- The opening: a strip whose upper edge stays with the head and whose lower edge drops.
	local inside: Patch = {
		Name = "MouthInside",
		Positions = {},
		Normals = {},
		Triangles = {},
		Skin = function()
			return {}
		end,
		Region = region.Mouth,
		Along = {},
		Round = 2,
	}
	for column = 0, columns do
		for edge = 0, 1 do
			local x = (column / columns * 2 - 1) * wide * 0.98
			table.insert(inside.Positions, Line(x) + Vector3.new(0, 0, 0.0012))
			table.insert(inside.Normals, -Vector3.zAxis)
			table.insert(inside.Along, edge)
		end
		if column > 0 then
			local a = column * 2 - 1
			for _, corner in { a, a + 2, a + 1, a + 2, a + 3, a + 1 } do
				table.insert(inside.Triangles, corner)
			end
		end
	end
	inside.Skin = function(at, along)
		return Skin(along)(at, along)
	end
	table.insert(patches, inside)
	return patches
end

return Shape
