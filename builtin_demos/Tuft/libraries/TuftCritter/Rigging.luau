--!strict
-- Turns a clip's sheet of numbers into joints: arms by their angles, legs by where the feet stand,
-- and ears, tail, belly and brow tuft by how the body moved a moment ago.

local Clips = require(script.Parent.Clips)
local Rig = require(script.Parent.Rig)
local Shape = require(script.Parent.Shape)

local Rigging = {}

-- What the face adds to a clip. Every number is 0 at rest, and most are 1 at their most.
export type Face = {
	Smile: number,
	Open: number,
	-- How far the lids close, from below 0 for wide eyes to 1 for shut.
	Lids: number,
	-- The lower lid's share alone, as a happy cheek pushes it up.
	Cheeks: number,
	Brows: number,
	BrowTilt: number,
}

-- Where the edges of the lids stand on the ball of the eye, for its shader: the upper and the lower one as angles
-- above the way the eye looks, and how far the upper one tilts, all in radians. Shut, the two meet a little below.
function Rigging.LidsOf(face: Face): Vector3
	local shut = math.clamp(face.Lids, -0.2, 1)
	local lower = math.max(shut, 0)
	return Vector3.new(
		math.rad(56 - 70 * shut),
		math.rad(-60 + 46 * lower + 24 * face.Cheeks * (1 - lower)),
		math.rad(7 * face.BrowTilt)
	)
end

-- Which way the head should look, in the chest's space, in degrees, with how much of it counts.
export type Gaze = { Turn: number, Nod: number, Weight: number }

local function Turned(x: number, y: number, z: number): CFrame
	return CFrame.Angles(math.rad(x), math.rad(y), math.rad(z))
end

local function Slot(name: string): number
	return Rig.Slots[name] + 1
end

-- The shortest turn from one direction to another.
local function Between(from: Vector3, to: Vector3): CFrame
	local axis = from:Cross(to)
	local size = axis.Magnitude
	if size < 1e-5 then
		return CFrame.identity
	end
	return CFrame.fromAxisAngle(axis / size, math.atan2(size, from:Dot(to)))
end

local LEGS = {}
for _, side in { "L", "R" } do
	local hip, knee, foot = Slot("Leg" .. side), Slot("Knee" .. side), Slot("Foot" .. side)
	local a, b, c = Rig.Joints[hip].At, Rig.Joints[knee].At, Rig.Joints[foot].At
	table.insert(LEGS, {
		Side = side,
		Hip = hip,
		Knee = knee,
		Foot = foot,
		Rest = c,
		Upper = (b - a).Magnitude,
		Lower = (c - b).Magnitude,
		Down = (b - a).Unit,
		Shin = (c - b).Unit,
	})
end
local ARMS = {}
for _, side in { "L", "R" } do
	local shoulder, elbow, hand = Slot("Arm" .. side), Slot("Elbow" .. side), Slot("Hand" .. side)
	ARMS[side] = {
		Upper = Rig.Joints[elbow].At - Rig.Joints[shoulder].At,
		Lower = Rig.Joints[hand].At - Rig.Joints[elbow].At,
	}
end
-- Where a full smile takes the corner of the mouth on Tuft's right: out, up and back along the face.
local SMILE: Vector3
do
	local x, y = Shape.MouthWide, Shape.MouthHeight(Shape.MouthWide)
	SMILE = Vector3.new(0.008, 0.019, Shape.FaceFront(x + 0.008, y + 0.019) - Shape.FaceFront(x, y))
end

-- Where a bent limb has its middle joint, `toward` the side it bends to. One too short for the way is stretched.
local function Bent(from: Vector3, to: Vector3, upper: number, lower: number, toward: Vector3): Vector3
	local reach = to - from
	local far = math.max(reach.Magnitude, 0.02)
	local way = reach / far
	if far >= upper + lower then
		return from + reach * (upper / (upper + lower))
	end
	local aside = (toward - way * toward:Dot(way)).Unit
	local near = math.max(far, math.abs(upper - lower) + 0.004)
	local along = (upper ^ 2 - lower ^ 2 + near ^ 2) / (2 * near)
	return from + way * along + aside * math.sqrt(math.max(upper ^ 2 - along ^ 2, 0))
end

local HIPS = Slot("Hips")
local HIPS_AT = Rig.Joints[HIPS].At

-- Puts the feet where the sheet has them and bends the legs to reach. A leg too short for that
-- stretches, which under a coat reads as spring and never as a foot torn off the ground.
local function PlaceLegs(sheet: Clips.Sheet, frames: { CFrame })
	local hips = frames[HIPS]
	local swims = sheet.swims or 0
	for _, leg in LEGS do
		local offset = Vector3.new(sheet["x" .. leg.Side] or 0, sheet["y" .. leg.Side] or 0, -(sheet["z" .. leg.Side] or 0))
		local target = leg.Rest + offset
		if swims > 0 then
			target = target:Lerp(hips:PointToWorldSpace(target - HIPS_AT), swims)
		end
		local hip = frames[leg.Hip].Position
		local knee = Bent(hip, target, leg.Upper, leg.Lower, hips.LookVector)
		local turn = hips.Rotation
		frames[leg.Hip] = CFrame.new(hip) * Between(turn * leg.Down, (knee - hip).Unit) * turn
		frames[leg.Knee] = CFrame.new(knee) * Between(turn * leg.Shin, (target - knee).Unit) * turn
		local flat: CFrame = if swims > 0 then CFrame.identity:Lerp(turn, swims) else CFrame.Angles(0, math.rad((sheet.spin or 0) * 0.3), 0)
		frames[leg.Foot] = CFrame.new(target) * flat * Turned(-(sheet["toe" .. leg.Side] or 0), 0, 0)
	end
end

-- Puts the hands where they hold on: `grip` at a place of the ground, the palm on it and the fingers ahead, and `peak`
-- over the brow, as the peak of a cap. Both are the share of it that counts against the arm's own angles.
local HEAD, CHEST = Slot("Head"), Slot("Chest")
local BROW = Vector3.new(0.18, 0.7, -0.18) - Rig.Joints[HEAD].At
local function PlaceHands(sheet: Clips.Sheet, frames: { CFrame })
	for side, arm in ARMS do
		local grip, peak = sheet["grip" .. side] or 0, sheet["peak" .. side] or 0
		local share = math.max(grip, peak)
		if share <= 0 then
			continue
		end
		local own = if side == "R" then 1 else -1
		local shoulder, elbow, hand = Slot("Arm" .. side), Slot("Elbow" .. side), Slot("Hand" .. side)
		local turn = frames[CHEST].Rotation
		local hold: CFrame
		local toward: Vector3
		if peak > 0 then
			local head = frames[HEAD]
			hold = head
				* CFrame.new(BROW * Vector3.new(own, 1, 1))
				* CFrame.fromMatrix(Vector3.zero, Vector3.yAxis * own, Vector3.new(0.8 * own, -0.1, 0.6).Unit)
			toward = turn:VectorToWorldSpace(Vector3.new(own, -0.15, 0.3))
		else
			hold = CFrame.new(own * (sheet["gripX" .. side] or 0), sheet["gripY" .. side] or 0, -(sheet["gripZ" .. side] or 0)) * Turned(0, 0, own * 90) * Turned(90, 0, 0)
			toward = turn:VectorToWorldSpace(Vector3.new(own, 0, 0.5))
		end
		local long = 1 + (sheet["long" .. side] or 0)
		local from = frames[shoulder].Position
		local bent = Bent(from, hold.Position, arm.Upper.Magnitude * long, arm.Lower.Magnitude * long, toward)
		frames[shoulder] = frames[shoulder]:Lerp(CFrame.new(from) * Between(turn:VectorToWorldSpace(arm.Upper.Unit), (bent - from).Unit) * turn, share)
		frames[elbow] = frames[elbow]:Lerp(CFrame.new(bent) * Between(turn:VectorToWorldSpace(arm.Lower.Unit), (hold.Position - bent).Unit) * turn, share)
		frames[hand] = frames[hand]:Lerp(hold, share)
	end
end

-- Metres a second the head goes up, as the ears feel it.
local function Rise(name: string, seconds: number): number
	local before, after = Clips.Sheet(name, seconds - 0.03), Clips.Sheet(name, seconds + 0.03)
	return ((after.up or 0) - (before.up or 0)) / 0.06 + (after.rush or 0)
end

export type Trail = { Near: number, Far: number, Older: number }

function Rigging.TrailOf(name: string, seconds: number): Trail
	return { Near = Rise(name, seconds - 0.03), Far = Rise(name, seconds - 0.085), Older = Rise(name, seconds - 0.14) }
end

function Rigging.MixTrails(from: Trail, to: Trail, weight: number): Trail
	return {
		Near = from.Near + (to.Near - from.Near) * weight,
		Far = from.Far + (to.Far - from.Far) * weight,
		Older = from.Older + (to.Older - from.Older) * weight,
	}
end

-- The angle itself while it is small, and never more than `limit` however large it gets.
local function Within(angle: number, limit: number): number
	local free = 0.6 * limit
	local over = math.abs(angle) - free
	if over <= 0 then
		return angle
	end
	local rest = limit - free
	return math.sign(angle) * (free + rest * (1 - math.exp(-over / rest)))
end

-- All joints in the model's space. `seconds` only drives what flutters in the wind.
function Rigging.Draw(sheet: Clips.Sheet, trail: Trail, face: Face, gaze: Gaze, seconds: number, frames: { CFrame }): { CFrame }
	local function Of(name: string): number
		return sheet[name] or 0
	end
	local pose: Rig.Pose = {}
	pose.Hips = CFrame.new(Of("side"), Of("up"), -Of("fore"))
		* CFrame.Angles(0, math.rad(Of("spin")), 0)
		* Turned(-Of("lean"), Of("barrel"), -Of("roll"))
	pose.Chest = Turned(-Of("bend"), Of("twist"), -Of("tilt"))
	local turn = Of("turn") + (gaze.Turn - Of("turn")) * gaze.Weight
	local nod = Of("nod") + (gaze.Nod - Of("nod")) * gaze.Weight
	pose.Head = Turned(0, turn, 0) * Turned(-nod, 0, -Of("cock"))

	-- What hangs from the body comes after it.
	local wind, floats = Of("wind"), Of("floats")
	local ear = math.clamp(-trail.Near * 26, -48, 52)
	local tip = math.clamp(-trail.Far * 34, -58, 58)
	local flutter = math.sin(seconds * 23) * 5 * wind
	for _, side in { "L", "R" } do
		local own = if side == "R" then 1 else -1
		local floating = floats * (12 + 11 * math.sin(seconds * 1.9 + own))
		pose["Ear" .. side] = Turned(0, -own * 42 * wind, own * (ear + Of("ear" .. side) + flutter + floating + 20 * wind + 5 * face.Brows) - Of("roll") * 0.6)
		pose["EarTip" .. side] = Turned(0, -own * 26 * wind, own * (tip + Of("ear" .. side) * 1.3 - flutter * 1.5 + floating * 1.3 + 30 * wind))
		pose["Arm" .. side] = CFrame.new(0, 0, -Of("shrug" .. side)) * Turned(0, 0, own * Of("raise" .. side)) * Turned(Of("swing" .. side), 0, 0)
		-- An arm that has to reach lengthens at both bones, as a leg does.
		local long = Of("long" .. side)
		pose["Elbow" .. side] = CFrame.new(ARMS[side].Upper * long) * Turned(Of("flex" .. side), own * Of("fold" .. side), own * Of("wag" .. side))
		pose["Hand" .. side] = CFrame.new(ARMS[side].Lower * long) * Turned(Of("wrist" .. side), -own * Of("palm" .. side), own * Of("wristWag" .. side))
		pose["Mouth" .. side] = CFrame.new(own * SMILE.X * face.Smile, SMILE.Y * face.Smile + 0.003 * face.Open, SMILE.Z * face.Smile)
		pose["Brow" .. side] = CFrame.new(0, 0.013 * face.Brows, 0) * Turned(0, 0, own * 16 * face.BrowTilt)
	end
	pose.Jaw = CFrame.new(0, -0.021 * face.Open, 0.003 * face.Open)
	local heave = math.clamp((trail.Far - trail.Near) * 0.011, -0.02, 0.02)
	pose.Belly = CFrame.new(0, heave, -math.abs(heave) * 0.3)
	pose.BrowTuft = Turned(math.clamp(trail.Near * 18, -28, 34) + 24 * wind + 4 * math.sin(seconds * 17) * wind, 0, 0)
	local drag = math.clamp(trail.Near * 20, -30, 36)
	local drop = Of("tailDrop")
	-- The hips leave the tail a little behind when they turn. Whatever a clip asks for, it stays at the back: an end that
	-- came round to the belly would look like a third paw. The limits are for each part's own way, from straight back,
	-- and keep the tip about 40 degrees from there.
	local left = Within(Of("spin"), 14)
	local root = Within(Of("tailWag") - left * 1.1, 28)
	local middle = Within(Of("tailWag") * 1.8 + Of("tailFar") - left * 2, 44)
	local tail = Within(Of("tailWag") * 2.5 + Of("tailFar") + Of("tailTip") - left * 2, 58)
	pose.Tail1 = Turned(drag * 0.6 - 10 * Of("swims") + drop, root, 0)
	-- On the wind it streams out level.
	pose.Tail2 = Turned(math.clamp(trail.Far * 24, -34, 40) + 12 * wind + 0.3 * drop, middle - root, 0)
	pose.Tail3 = Turned(math.clamp(trail.Older * 26, -36, 42) + 16 * wind, tail - middle, 0)

	Rig.Solve(pose, frames)
	PlaceLegs(sheet, frames)
	PlaceHands(sheet, frames)
	return frames
end

return Rigging
