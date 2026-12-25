--!strict
-- The joints of the suit, where they stand when the mesh is built, and the solver that turns a
-- body pose (hips, spine, head, hand and foot places, finger bends) into a frame for every joint.
--
-- Joints hang straight off the part, not off one another: the solver works in the part's space, so
-- a joint's `Transform` is only its built frame undone. Besides the joints of a body there are
-- half-way ones (`ElbowMid`, `WristMid`, ...) that keep a bent sleeve round, and joints that share
-- the turn of the wrist along the forearm, so cloth never wrings like a sweet wrapper.
--
-- Frames of arms and hands: -Z runs to the fingertips, +Y out of the back of the hand, and the
-- thumb is on -X of a right hand and +X of a left one. Legs, spine and head stand along the axes.

export type Side = "Left" | "Right"
-- Thumb, index, middle, ring, little: the bend of each joint in radians. The thumb has a fourth
-- number, how far its root swings across the palm.
export type Fingers = { { number } }
export type Arm = {
	Hand: CFrame, -- the wrist, part space
	Pole: Vector3, -- the way the elbow points
	Fingers: Fingers,
	Spread: number?, -- how far the fingers fan out, 1 as built, 0 side by side
}
export type Leg = {
	Foot: CFrame, -- the ankle, part space
	Pole: Vector3, -- the way the knee points
	Toe: number?, -- bend of the toes up, radians
}
export type Body = {
	Hips: CFrame,
	Spine: Vector3, -- lean back, turn left and lean left from hips to shoulders, radians
	Head: Vector3, -- the same for the helmet on the neck ring
	Shrug: number?, -- metres the shoulders are lifted
	Left: Arm,
	Right: Arm,
	LeftLeg: Leg,
	RightLeg: Leg,
}

local Rig = {}

local SIDES: { Side } = { "Left", "Right" }
Rig.UPPER_ARM = 0.29
Rig.FOREARM = 0.275
Rig.THIGH = 0.44
Rig.SHIN = 0.41
-- How far below and out an arm points when the mesh is built.
local ARM_DOWN = math.rad(45)

-- Fingers in the hand's frame, for a right hand: where the first joint is, how far the finger fans
-- out as built, and the lengths of its three bones.
export type Finger = { Name: string, Base: CFrame, Lengths: { number }, Radii: { number } }
Rig.FINGERS = {
	{
		Name = "Thumb",
		Base = CFrame.new(-0.024, -0.014, -0.03) * CFrame.Angles(math.rad(-20), math.rad(46), 0) * CFrame.Angles(0, 0, math.rad(62)),
		Lengths = { 0.046, 0.037, 0.03 },
		Radii = { 0.0185, 0.0165, 0.0155, 0.013 },
	},
	{
		Name = "Index",
		Base = CFrame.new(-0.034, 0, -0.098) * CFrame.Angles(0, math.rad(9), 0),
		Lengths = { 0.046, 0.029, 0.025 },
		Radii = { 0.0145, 0.0138, 0.0132, 0.0115 },
	},
	{
		Name = "Middle",
		Base = CFrame.new(-0.0115, 0.002, -0.103) * CFrame.Angles(0, math.rad(3), 0),
		Lengths = { 0.05, 0.032, 0.026 },
		Radii = { 0.0148, 0.014, 0.0134, 0.0118 },
	},
	{
		Name = "Ring",
		Base = CFrame.new(0.0115, 0.001, -0.099) * CFrame.Angles(0, math.rad(-3), 0),
		Lengths = { 0.047, 0.03, 0.025 },
		Radii = { 0.0144, 0.0136, 0.013, 0.0115 },
	},
	{
		Name = "Little",
		Base = CFrame.new(0.033, -0.003, -0.09) * CFrame.Angles(0, math.rad(-10), 0),
		Lengths = { 0.037, 0.024, 0.022 },
		Radii = { 0.0134, 0.0126, 0.012, 0.0106 },
	},
} :: { Finger }

local names: { string } = {}
local built: { CFrame } = {}
local index: { [string]: number } = {}
local mirrorName: { string } = {}
local function Joint(name: string, frame: CFrame, across: string)
	table.insert(names, name)
	table.insert(built, frame)
	index[name] = #names
	mirrorName[#names] = across
end

for _, spot in {
	{ Name = "Hips", At = Vector3.new(0, 1, 0) },
	{ Name = "Spine", At = Vector3.new(0, 1.13, 0) },
	{ Name = "Chest", At = Vector3.new(0, 1.28, 0) },
	{ Name = "Head", At = Vector3.new(0, 1.655, -0.012) },
} do
	Joint(spot.Name, CFrame.new(spot.At), spot.Name)
end
local SHOULDER = Vector3.new(0.2, 1.425, 0.005)
local HIP = Vector3.new(0.1, 0.965, 0)
local ANKLE_HEIGHT = 0.115

-- The frame of the other side: a mirror across x = 0 that stays a turn, by turning X about.
function Rig.Mirrored(frame: CFrame): CFrame
	local p = frame.Position
	local right, up = frame.RightVector, frame.UpVector
	local back = -frame.LookVector
	return CFrame.fromMatrix(
		Vector3.new(-p.X, p.Y, p.Z),
		Vector3.new(right.X, -right.Y, -right.Z),
		Vector3.new(-up.X, up.Y, up.Z),
		Vector3.new(-back.X, back.Y, back.Z)
	)
end

local fingerBases: { [Side]: { CFrame } } = { Left = {}, Right = {} }
for _, side in SIDES do
	local sign = if side == "Right" then 1 else -1
	local across = if side == "Right" then "Left" else "Right"
	local shoulder = SHOULDER * Vector3.new(sign, 1, 1)
	local way = Vector3.new(sign * math.cos(ARM_DOWN), -math.sin(ARM_DOWN), 0)
	local back = Vector3.new(sign * math.sin(ARM_DOWN), math.cos(ARM_DOWN), 0)
	local arm = CFrame.fromMatrix(shoulder, back:Cross(-way), back, -way)
	Joint(side .. "Collar", CFrame.new(shoulder * Vector3.new(0.4, 1, 1)), across .. "Collar")
	Joint(side .. "ShoulderMid", arm, across .. "ShoulderMid")
	Joint(side .. "ArmTop", arm, across .. "ArmTop")
	Joint(side .. "Arm", arm, across .. "Arm")
	local elbow = arm * CFrame.new(0, 0, -Rig.UPPER_ARM)
	Joint(side .. "ElbowMid", elbow, across .. "ElbowMid")
	for _, share in { "Forearm", "ForearmA", "ForearmB", "ForearmEnd" } do
		Joint(side .. share, elbow, across .. share)
	end
	local wrist = elbow * CFrame.new(0, 0, -Rig.FOREARM)
	Joint(side .. "WristMid", wrist, across .. "WristMid")
	Joint(side .. "Hand", wrist, across .. "Hand")
	for number, finger in Rig.FINGERS do
		local base = if side == "Right" then finger.Base else Rig.Mirrored(finger.Base)
		fingerBases[side][number] = base
		local frame = wrist * base
		for bone, length in finger.Lengths do
			Joint(side .. finger.Name .. bone, frame, across .. finger.Name .. bone)
			frame *= CFrame.new(0, 0, -length)
		end
	end
	local hip = HIP * Vector3.new(sign, 1, 1)
	local knee = hip - Vector3.new(0, Rig.THIGH, 0)
	local ankle = knee - Vector3.new(0, Rig.SHIN, 0)
	Joint(side .. "HipMid", CFrame.new(hip), across .. "HipMid")
	Joint(side .. "Thigh", CFrame.new(hip), across .. "Thigh")
	Joint(side .. "KneeMid", CFrame.new(knee), across .. "KneeMid")
	Joint(side .. "Shin", CFrame.new(knee), across .. "Shin")
	Joint(side .. "AnkleMid", CFrame.new(ankle), across .. "AnkleMid")
	Joint(side .. "Foot", CFrame.new(ankle), across .. "Foot")
	Joint(side .. "Toe", CFrame.new(ankle.X, 0.035, -0.135), across .. "Toe")
end

Rig.Names = names
Rig.Built = built
Rig.Index = index
-- The number of the joint on the other side, for `Sheet.Mirror`.
Rig.Across = table.create(#names, 0)
for number, across in mirrorName do
	Rig.Across[number] = index[across]
end

-- The part's origin is at the hips, so the figure stands about its middle.
Rig.ORIGIN = built[index.Hips].Position
local rests: { CFrame }, undoneRests: { CFrame } = {}, {}
for number, frame in built do
	rests[number] = frame - Rig.ORIGIN
	undoneRests[number] = rests[number]:Inverse()
end

-- Makes the joints under `part` in palette order.
function Rig.Bones(part: SkinnedMeshPart): { Bone }
	local bones: { Bone } = {}
	for number, name in names do
		local bone = Instance.new("Bone")
		bone.Name = name
		bone.RestCFrame = rests[number]
		bone.InverseBindCFrame = undoneRests[number]
		bone.Parent = part
		bones[number] = bone
	end
	part.JointCount = #bones;
	(part :: any):SetBones(bones)
	return bones
end

-- The part of `vector` square to the unit `axis`, as a unit vector; `other` when nothing is left.
local function Square(vector: Vector3, axis: Vector3, other: Vector3): Vector3
	local left = vector - axis * vector:Dot(axis)
	if left.Magnitude < 1e-4 then
		left = other - axis * other:Dot(axis)
	end
	return left.Unit
end

-- The smallest turn that takes `frame`'s -Z to the unit `way`, applied to `frame`.
local function Swing(frame: CFrame, way: Vector3): CFrame
	local from = frame.LookVector
	local axis = from:Cross(way)
	local sine = axis.Magnitude
	if sine < 1e-5 then
		return frame
	end
	local turn = CFrame.fromAxisAngle(axis / sine, math.atan2(sine, from:Dot(way)))
	return CFrame.new(frame.Position) * turn * frame.Rotation
end

-- Where the middle joint of a two bone limb goes, and the end it can really reach.
local function Bend(from: Vector3, to: Vector3, pole: Vector3, upper: number, lower: number): (Vector3, Vector3)
	local span = to - from
	local distance = math.clamp(span.Magnitude, math.abs(upper - lower) + 0.02, (upper + lower) * 0.998)
	local way = if span.Magnitude > 1e-5 then span.Unit else -Vector3.yAxis
	local along = (upper * upper - lower * lower + distance * distance) / (2 * distance)
	local out = math.sqrt(math.max(upper * upper - along * along, 0))
	return from + way * along + Square(pole, way, Vector3.zAxis) * out, from + way * distance
end

export type Solved = {
	Frames: { CFrame }, -- each joint, part space
	Flex: { [string]: number }, -- bend of elbows and knees in radians
	Missed: number, -- metres the worst hand or foot fell short of its place
}

local function Half(a: CFrame, b: CFrame, at: Vector3): CFrame
	return CFrame.new(at) * a.Rotation:Lerp(b.Rotation, 0.5)
end

-- The frames of the spine's two joints for a pose of hips and back.
function Rig.Back(hips: CFrame, bend: Vector3): (CFrame, CFrame)
	-- The waist gives a little less than the ribs.
	local spine = hips * CFrame.new(0, 0.13, 0) * CFrame.Angles(bend.X * 0.45, bend.Y * 0.4, bend.Z * 0.45)
	return spine, spine * CFrame.new(0, 0.15, 0) * CFrame.Angles(bend.X * 0.55, bend.Y * 0.6, bend.Z * 0.55)
end

-- Works out every joint from a body pose, in the space the pose is given in. Pure: one pose gives
-- one answer.
function Rig.Solve(body: Body, into: Solved): Solved
	local frames, flex = into.Frames, into.Flex
	into.Missed = 0
	local hips = body.Hips
	frames[index.Hips] = hips
	local spine, chest = Rig.Back(hips, body.Spine)
	frames[index.Spine], frames[index.Chest] = spine, chest
	frames[index.Head] = chest
		* CFrame.new(0, 0.375, -0.012)
		* CFrame.Angles(0, body.Head.Y, 0)
		* CFrame.Angles(body.Head.X, 0, body.Head.Z)

	for _, side in SIDES do
		local arm: Arm = if side == "Right" then body.Right else body.Left
		local sign = if side == "Right" then 1 else -1
		local rest = chest * CFrame.new(-built[index.Chest].Position) * built[index[side .. "ShoulderMid"]]
		-- The collar follows a reach, so a far hand brings the shoulder along.
		local reach = arm.Hand.Position - rest.Position
		local far = math.clamp(reach.Magnitude / (Rig.UPPER_ARM + Rig.FOREARM) - 0.55, 0, 0.6)
		local pull = if reach.Magnitude > 1e-4 then reach.Unit * far * 0.085 else Vector3.zero
		local lift = chest.UpVector * ((body.Shrug or 0) + math.max(reach.Unit:Dot(chest.UpVector), 0) * 0.03)
		local shoulder = rest.Position + pull + lift
		local moved = shoulder - rest.Position
		frames[index[side .. "Collar"]] = chest * CFrame.new(-built[index.Chest].Position) * built[index[side .. "Collar"]] + moved
		local elbow, wrist = Bend(shoulder, arm.Hand.Position, arm.Pole, Rig.UPPER_ARM, Rig.FOREARM)
		into.Missed = math.max(into.Missed, (wrist - arm.Hand.Position).Magnitude)
		local upperWay, lowerWay = (elbow - shoulder).Unit, (wrist - elbow).Unit
		flex[side .. "Elbow"] = math.acos(math.clamp(upperWay:Dot(lowerWay), -1, 1))
		-- The inside of an elbow is on the thumb's side. The outside is told by the plane the arm bends
		-- in and not by the pole itself: a folded bone can swing past the pole, and there the sleeve
		-- would turn over in one frame.
		local axis = (wrist - shoulder).Unit
		local plane = axis:Cross(Square(arm.Pole, axis, Vector3.zAxis))
		local function Along(at: Vector3, way: Vector3): CFrame
			local outer = plane:Cross(way).Unit * sign
			return CFrame.fromMatrix(at, outer, (-way):Cross(outer), -way)
		end
		local upper, fore = Along(shoulder, upperWay), Along(elbow, lowerWay)
		local swung = Swing(rest.Rotation + shoulder, upperWay)
		frames[index[side .. "ShoulderMid"]] = Half(rest, swung, shoulder)
		frames[index[side .. "ArmTop"]] = CFrame.new(shoulder) * swung.Rotation:Lerp(upper.Rotation, 0.4)
		frames[index[side .. "Arm"]] = upper
		frames[index[side .. "ElbowMid"]] = Half(upper, fore, elbow)
		frames[index[side .. "Forearm"]] = fore
		-- The wrist's turn about the forearm, shared out along it.
		local hand = arm.Hand.Rotation + wrist
		local across = Square(hand.RightVector, lowerWay, fore.RightVector)
		local turn = math.atan2(across:Dot(fore.UpVector), across:Dot(fore.RightVector))
		frames[index[side .. "ForearmA"]] = fore * CFrame.Angles(0, 0, turn * 0.33)
		frames[index[side .. "ForearmB"]] = fore * CFrame.Angles(0, 0, turn * 0.67)
		local ending = fore * CFrame.Angles(0, 0, turn)
		frames[index[side .. "ForearmEnd"]] = ending
		frames[index[side .. "WristMid"]] = Half(ending, hand, wrist)
		frames[index[side .. "Hand"]] = hand
		local fan = arm.Spread or 1
		for number, finger in Rig.FINGERS do
			local base = fingerBases[side][number]
			if number > 1 and fan ~= 1 then
				local _, yaw = base:ToOrientation()
				base *= CFrame.Angles(0, yaw * (fan - 1), 0)
			end
			local frame = hand * base
			for bone, length in finger.Lengths do
				local swing = if number == 1 and bone == 1 then (arm.Fingers[1][4] or 0) * sign else 0
				frame *= CFrame.Angles(0, swing, 0) * CFrame.Angles(-arm.Fingers[number][bone], 0, 0)
				frames[index[side .. finger.Name .. bone]] = frame
				frame *= CFrame.new(0, 0, -length)
			end
		end

		local leg: Leg = if side == "Right" then body.RightLeg else body.LeftLeg
		local hip = hips:PointToWorldSpace(Vector3.new(sign * HIP.X, HIP.Y - 1, HIP.Z))
		local knee, ankle = Bend(hip, leg.Foot.Position, leg.Pole, Rig.THIGH, Rig.SHIN)
		into.Missed = math.max(into.Missed, (ankle - leg.Foot.Position).Magnitude)
		local thighWay, shinWay = (knee - hip).Unit, (ankle - knee).Unit
		flex[side .. "Knee"] = math.acos(math.clamp(thighWay:Dot(shinWay), -1, 1))
		local function Down(at: Vector3, way: Vector3): CFrame
			local front = Square(leg.Pole, way, hips.LookVector)
			return CFrame.fromMatrix(at, (-way):Cross(-front), -way, -front)
		end
		local thigh, shin = Down(hip, thighWay), Down(knee, shinWay)
		local foot = leg.Foot.Rotation + ankle
		frames[index[side .. "HipMid"]] = Half(hips, thigh, hip)
		frames[index[side .. "Thigh"]] = thigh
		frames[index[side .. "KneeMid"]] = Half(thigh, shin, knee)
		frames[index[side .. "Shin"]] = shin
		frames[index[side .. "AnkleMid"]] = Half(shin, foot, ankle)
		frames[index[side .. "Foot"]] = foot
		frames[index[side .. "Toe"]] = foot * CFrame.new(0, 0.035 - ANKLE_HEIGHT, -0.135) * CFrame.Angles(leg.Toe or 0, 0, 0)
	end
	return into
end

-- Writes solved frames onto the joints.
function Rig.Write(bones: { Bone }, solved: Solved)
	for number, frame in solved.Frames do
		bones[number].Transform = undoneRests[number] * frame
	end
end

-- The middle of a held bar in the hand's frame. The bar runs along X.
Rig.GRIP = Vector3.new(0, -0.05, -0.095)

-- Points along a finger of the right hand for some bends, three on each bone and the fingertip.
local function Trace(number: number, bends: { number }): { Vector3 }
	local finger = Rig.FINGERS[number]
	local points = {}
	local frame = finger.Base * CFrame.Angles(0, bends[4] or 0, 0)
	for bone, length in finger.Lengths do
		frame *= CFrame.Angles(-bends[bone], 0, 0)
		for piece = 1, 3 do
			table.insert(points, (frame * CFrame.new(0, 0, -length * piece / 3)).Position)
		end
		frame *= CFrame.new(0, 0, -length)
	end
	return points
end

-- The middle of a right fingertip's round end for some bends, in the hand's frame, and its radius.
function Rig.Tip(number: number, bends: { number }): (Vector3, number)
	local finger = Rig.FINGERS[number]
	local points = Trace(number, bends)
	local round_ = finger.Radii[4]
	return points[9] + (points[8] - points[9]).Unit * round_ * 0.55, round_
end

-- Lowers `cost` by stepping one bend at a time, with a smaller step each round.
local function Settle(bends: { number }, low: { number }, high: { number }, cost: ({ number }) -> number): { number }
	local best = cost(bends)
	local step = 0.4
	while step > 0.01 do
		local moved = false
		for at = 1, #bends do
			for _, way in { step, -step } do
				local was = bends[at]
				bends[at] = math.clamp(was + way, low[at], high[at])
				local now = cost(bends)
				if now < best - 1e-9 then
					best = now
					moved = true
					break
				end
				bends[at] = was
			end
		end
		if not moved then
			step *= 0.5
		end
	end
	return bends
end

-- A thumb laid round the far side of a bar, over the fingers that come the other way.
local function ThumbRound(radius: number, lean: number): { number }
	local finger = Rig.FINGERS[1]
	local clear = radius + finger.Radii[3] * 0.95
	local turned = CFrame.Angles(0, lean, 0)
	local goal = Rig.GRIP + turned:VectorToWorldSpace(Vector3.new(-0.012, -clear * 0.8, -clear * 0.62))
	return Settle({ 0.3, 0.4, 0.4, 0 }, { -0.5, 0, 0, -1.1 }, { 1.2, 1.1, 1.2, 1.1 }, function(bends)
		local points = Trace(1, bends)
		local total = (points[9] - goal).Magnitude ^ 2 * 4
		for number, point in points do
			local off = turned:VectorToObjectSpace(point - Rig.GRIP) * Vector3.new(0, 1, 1)
			local bone = (number - 1) // 3 + 1
			total += math.max(radius + finger.Radii[bone + 1] - off.Magnitude, 0) ^ 2 * 60
		end
		return total + (bends[2] - bends[3]) ^ 2 * 2e-5
	end)
end

-- Thumb, index and middle finger meeting on a thing `gap` metres thick, the other two tucked away.
-- `Rig.PINCH` is where they meet, in the hand's frame.
Rig.PINCH = Vector3.new(-0.026, -0.058, -0.122)
-- A thing between the fingers: Z looks at the thumb and Y away from the hand.
Rig.PINCHED = CFrame.fromMatrix(
	Rig.PINCH,
	Vector3.new(0, -0.89, -0.456):Cross(Vector3.new(0, -0.456, 0.89)),
	Vector3.new(0, -0.89, -0.456),
	Vector3.new(0, -0.456, 0.89)
)
-- The palm laid flat on a thing: Y is out of the back of the hand. The heel of the thumb gives 4 mm.
Rig.PALM = CFrame.new(0, -0.04, -0.075)
-- The same for a hand that leans on its heel with the palm `arch` radians off the thing.
local HEEL = 0.012
function Rig.Braced(arch: number): CFrame
	return CFrame.new(0, Rig.PALM.Y, -HEEL) * CFrame.Angles(-arch, 0, 0) * CFrame.new(0, 0, Rig.PALM.Z + HEEL)
end
-- The bends that set the pads of a hand held at `Rig.Braced(arch)` on that thing: heel and fingertips
-- bear on it and the knuckles stand off, as in a hand that pushes.
function Rig.Arched(arch: number): Fingers
	local bends: Fingers = {}
	local thing = Rig.Braced(arch):Inverse()
	for number = 1, 5 do
		local radii = Rig.FINGERS[number].Radii
		local thumb = number == 1
		-- No two fingers of a hand are bent the same.
		local knuckle = 0.26 + 0.05 * number
		bends[number] = Settle(
			if thumb then { 0, 0.1, 0.1, 0.3 } else { knuckle, 0.5, 0.3 },
			{ -0.5, -0.1, -0.35, -0.6 },
			{ 1.2, 1.2, 0.9, 0.6 },
			function(try)
				local tip = thing:PointToWorldSpace((Rig.Tip(number, try))).Y - radii[4] * 0.96
				if thumb then
					local joint = thing:PointToWorldSpace(Trace(number, try)[6]).Y - radii[3] * 0.95
					return tip * tip + joint * joint * 0.2 + (try[1] ^ 2 + try[2] ^ 2 + try[3] ^ 2) * 1e-7 + (try[4] - 0.35) ^ 2 * 1e-6
				end
				return tip * tip + (try[1] - knuckle) ^ 2 * 1e-6 + (try[3] - try[2] * 0.55) ^ 2 * 2e-6
			end
		)
	end
	return bends
end
-- The bends that lay the pads of all fingers on the thing under the palm.
function Rig.Pressed(): Fingers
	local bends: Fingers = {}
	local ground = Rig.PALM.Y
	for number = 1, 5 do
		local radii = Rig.FINGERS[number].Radii
		local thumb = number == 1
		bends[number] = Settle(
			if thumb then { 0, 0.1, 0.1, 0.3 } else { 0.15, 0.15, 0 },
			{ -0.5, -0.1, -0.35, -0.6 },
			{ 0.8, 0.8, 0.6, 0.6 },
			function(try)
				local points = Trace(number, try)
				local tip = points[9].Y - radii[4] * 0.9 - ground
				local joint = points[6].Y - radii[3] * 0.95 - ground
				-- The joint before the last stands a little off, as the fingers are arched.
				local total = tip * tip + (joint - (if thumb then 0 else 0.003)) ^ 2
				return total + (try[1] * try[1] + try[2] * try[2] + try[3] * try[3]) * 1e-7 + (if thumb then (try[4] - 0.35) ^ 2 * 1e-6 else 0)
			end
		)
	end
	return bends
end
function Rig.Pinched(gap: number): Fingers
	local bends: Fingers = {}
	for number = 1, 3 do
		local finger = Rig.FINGERS[number]
		local pad = finger.Radii[4] * 0.96 + gap / 2
		-- The thumb comes from the palm's side, the fingers from the far side.
		local side = if number == 1 then Vector3.new(0, -0.45, 0.89) else Vector3.new(0, 0.5, -0.86)
		local across = Vector3.new(0.018, 0.002, 0) * math.max(number - 2, 0)
		local goal = Rig.PINCH + side * pad + across
		bends[number] = Settle(
			if number == 1 then { 0.3, 0.3, 0.3, 0 } else { 0.6, 0.6, 0.4 },
			{ -0.5, 0, 0, -1.1 },
			{ 1.4, 1.5, 1.1, 1.1 },
			function(try)
				return ((Rig.Tip(number, try)) - goal).Magnitude ^ 2 + (try[2] - try[3] - 0.15) ^ 2 * 1e-6
			end
		)
	end
	bends[4] = { 1.15, 1.35, 0.7 }
	bends[5] = { 1.25, 1.35, 0.7 }
	return bends
end

-- A sheet of paper held up out of the hand, so that the forearm comes from under it: the thumb on
-- its face and bent fingers behind it. Z looks at the thumb and Y up the sheet, away from the hand.
-- It leans off the back of the hand by `LEAN`, which is the room the knuckles need behind it.
local LEAN = math.rad(20)
Rig.SHEET = CFrame.fromMatrix(
	Vector3.new(-0.038, -0.054, -0.12),
	Vector3.new(0, -math.sin(LEAN), -math.cos(LEAN)):Cross(Vector3.new(0, -math.cos(LEAN), math.sin(LEAN))),
	Vector3.new(0, -math.sin(LEAN), -math.cos(LEAN)),
	Vector3.new(0, -math.cos(LEAN), math.sin(LEAN))
)
-- The bends that press the thumb on the face of the sheet, near its side edge, and the index and middle
-- finger on its back. The other two reach past that edge and hook round it, so that a lens before the
-- sheet sees them.
function Rig.Sheet(): Fingers
	local bends: Fingers = {}
	for number = 1, 5 do
		local pad = Rig.FINGERS[number].Radii[4] * 0.96
		local thumb, past = number == 1, number > 3
		bends[number] = Settle(
			if thumb then { 0.3, 0.3, 0.3, 0 } elseif past then { 0.1, 0.6, 0.4 } else { 0.1, 0.5, 0.3 },
			{ -0.5, 0, 0, -1.1 },
			{ 1.4, 1.5, 1.1, 1.1 },
			function(try)
				local tip = Rig.SHEET:PointToObjectSpace((Rig.Tip(number, try)))
				if thumb then
					-- Its last joint is lifted well off the face, so that the thumb arches over the sheet's lower
					-- edge and comes down on its pad, a thumb's breadth up the drawing.
					local joint = Rig.SHEET:PointToObjectSpace(Trace(number, try)[6])
					return (tip - Vector3.new(0, 0, pad)).Magnitude ^ 2 + (joint.Z - Rig.FINGERS[1].Radii[3] - 0.031) ^ 2 + (try[2] - try[3] - 0.15) ^ 2 * 1e-6
				end
				-- Behind the sheet the knuckle stays nearly straight, so that the bend is in the joints there.
				-- The sheet is bowed, and at the fingers it is 1.6 mm farther back than at the thumb.
				local deep = tip.Z + (if number == 5 then pad * 0.4 elseif past then -pad * 0.2 else pad + 0.0016)
				return deep ^ 2 + (try[1] - (if past then 0.12 else 0.2)) ^ 2 * 2e-6 + (try[3] - try[2] * 0.55) ^ 2 * 2e-6
			end
		)
	end
	return bends
end

-- The bends that close a hand round a bar of `radius` at `Rig.GRIP`. Each bone is turned until its
-- pad touches, starting at the knuckle. `lean` is for a bar that lies aslant in the palm, in radians
-- about the back of a right hand: a rail beside the body is held so, or the wrist would break.
function Rig.Closed(radius: number, lean: number?): Fingers
	local slant = lean or 0
	local bends: Fingers = { ThumbRound(radius, slant) }
	for number = 2, 5 do
		local finger = Rig.FINGERS[number]
		-- In the plane square to the bar: along is -Z, up is Y.
		local along, up = -finger.Base.Position.Z, finger.Base.Position.Y
		local middleAlong, middleUp = -Rig.GRIP.Z + math.tan(slant) * finger.Base.Position.X, Rig.GRIP.Y
		local total = 0
		local bend = {}
		for bone, length in finger.Lengths do
			local clear = radius + finger.Radii[bone + 1] * 0.92
			local best = 0
			for step = 0, 60 do
				local turn = total + step * 0.03
				local far = math.huge
				for piece = 1, 4 do
					local reach = length * piece / 4
					local a = (along + math.cos(turn) * reach - middleAlong) * math.cos(slant)
					local u = up - math.sin(turn) * reach - middleUp
					far = math.min(far, math.sqrt(a * a + u * u))
				end
				if far < clear then
					break
				end
				best = step * 0.03
			end
			best = math.min(best, if bone == 1 then 1.5 else 1.65)
			total += best
			bend[bone] = best
			along += math.cos(total) * length
			up -= math.sin(total) * length
		end
		bends[number] = bend
	end
	return bends
end

-- Bends part of the way from `a` to `b`, the thumb's swing with them.
function Rig.Between(a: Fingers, b: Fingers, share: number): Fingers
	local mixed: Fingers = {}
	for number = 1, 5 do
		local from, to = a[number], b[number]
		local swing = from[4] or 0
		mixed[number] = {
			from[1] + (to[1] - from[1]) * share,
			from[2] + (to[2] - from[2]) * share,
			from[3] + (to[3] - from[3]) * share,
			swing + ((to[4] or 0) - swing) * share,
		}
	end
	return mixed
end

return Rig
