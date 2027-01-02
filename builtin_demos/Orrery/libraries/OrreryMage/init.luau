--!strict
--!native
-- The mage: ten skinned meshes on one skeleton and a staff, made in source/mage. No clips: a pose says where her hands,
-- feet and staff are, and her limbs reach for them, so a spell can move her as it likes and nothing slides.
--
--     local mage = Mage.new(workspace)
--     mage.Frame = CFrame.new(place)          -- the floor between her feet; she faces +Z
--     mage.Pose = Pose.Rest                   -- see Pose.luau
--     mage:Step(seconds, wind)                -- once a frame
--
-- Under the pose she breathes, looks (`Gaze`), blinks, and her coat, scarf and hair swing.

local Kit = script.Parent :: any
local Looks = require(Kit.OrreryKit.Looks)
local Manifest = require(Kit.OrreryKit.Manifest)
local Limbs = require(script.Limbs)
local Pose = require(script.Pose)
local Skeleton = require(script.Skeleton)
local Swing = require(script.Swing)

local LID_SHUT = 35 -- degrees that close the upper lid
local UPPER_ARM, FOREARM = 0.275, 0.245
local THIGH, SHIN = 0.4132, 0.4078
local GRIP = Vector3.new(0, -0.080, -0.031) -- the middle of a held staff, in the hand's axes
local BLINK = 0.34 -- seconds
local JUMP = 1.5 -- metres she can move in one step before what hangs from her starts anew

local slotOf: { [string]: number } = {}
local rests: { CFrame } = {}
for index, joint in Skeleton.Joints do
	slotOf[joint.Name] = index
	rests[index] = if joint.Parent > 0 then rests[joint.Parent] * joint.Rest else joint.Rest
end
local FINGERS = { "Index", "Middle", "Ring", "Little" }
local CURL = { 58, 82, 52 } -- degrees of each finger joint in a fist
-- The turn between forearm and hand when neither is twisted.
local UNTWISTED = {
	Left = Limbs.Twist(rests[slotOf.LeftLowerArm], rests[slotOf.LeftHand]),
	Right = Limbs.Twist(rests[slotOf.RightLowerArm], rests[slotOf.RightHand]),
}

local BLUE, GOLD = Color3.new(0.12, 0.42, 1), Color3.new(1, 0.55, 0.16) -- the light of the stone

local Mage = {}
Mage.__index = Mage

export type Mage = typeof(setmetatable(
	{} :: {
		Model: Model,
		Frame: CFrame,
		Pose: Pose.Pose,
		Gaze: Vector3?, -- a place in the world she looks at
		StaffFrame: CFrame?, -- where the staff is in the world while no hand holds it
		Staff: CFrame, -- where it is, in the world
		Warmth: number, -- the colour of that light: blue at 0, gold at 1
		Glow: number, -- how strongly the stone and the silver thread shine; 1 at ease
		_parts: { BasePart },
		_worn: { { Slot: number, Bone: Bone } },
		_staff: { { Part: BasePart, Middle: CFrame } },
		_stone: BasePart,
		_light: PointLight,
		_skirt: Material,
		_frames: { CFrame },
		_chains: Swing.Chains?,
		_from: Vector3,
		_clock: number,
		_warm: number,
		_look: Vector2,
		_eyes: Vector2,
		_nextBlink: number,
		_blink: number,
		_random: Random,
	},
	Mage
))

-- A slow wave between -1 and 1 that does not repeat for a long time.
local function Drift(clock: number, pace: number, seed: number): number
	return 0.6 * math.sin(clock * pace + seed) + 0.4 * math.sin(clock * pace * 1.618 + seed * 2.7)
end

local function Turned(degrees: Vector3): CFrame
	return CFrame.Angles(math.rad(degrees.X), math.rad(degrees.Y), math.rad(degrees.Z))
end

local function Still(part: BasePart)
	part.Anchored = true
	part.CanCollide = false
	part.CanQuery = false
	part.CanTouch = false
end

function Mage.new(parent: Instance): Mage
	local model = Instance.new("Model")
	model.Name = "Mage"
	local parts: { BasePart } = {}
	local worn: { { Slot: number, Bone: Bone } } = {}
	local skirt: Material? = nil
	for material, slots in Skeleton.Parts do
		local part = Instance.new("SkinnedMeshPart")
		part.Name = material
		part.MeshId = `demoassets/Orrery/mesh/mage/mage__{material}.amesh`
		part.Size = Skeleton.Size
		part.CFrame = CFrame.new(Skeleton.Middle)
		part.AutoLodEnabled = false
		Still(part)
		local look = Looks.Apply(part, material)
		if material == "Skirt" then
			skirt = look
		end
		part.Parent = model
		local bones: { Bone } = {}
		for index, slot in slots do
			local bone = Instance.new("Bone")
			bone.Name = Skeleton.Joints[slot].Name
			bone.InverseBindCFrame = rests[slot]:Inverse()
			bone.Parent = part
			bones[index] = bone
			table.insert(worn, { Slot = slot, Bone = bone })
		end
		part:SetBones(bones :: { any })
		table.insert(parts, part)
	end
	local staff: { { Part: BasePart, Middle: CFrame } } = {}
	local stone: BasePart? = nil
	for _, piece in Manifest.staff do
		local part = Instance.new("MeshPart")
		part.Name = "Staff" .. piece.Look
		part.MeshId = piece.Mesh
		part.Size = piece.Size
		Still(part)
		Looks.Apply(part, piece.Look)
		part.Parent = model
		table.insert(staff, { Part = part, Middle = CFrame.new(piece.Middle.X, piece.Middle.Y, piece.Middle.Z) })
		if piece.Look == "Stone" then
			stone = part
		end
	end
	local light = Instance.new("PointLight")
	light.Color = Color3.new(0.30, 0.55, 1)
	light.Range = 7
	light.Shadows = false
	light.Parent = stone :: BasePart
	model.Parent = parent
	local self = setmetatable({
		Model = model,
		Frame = CFrame.identity,
		Pose = Pose.Rest,
		Gaze = nil :: Vector3?,
		StaffFrame = nil :: CFrame?,
		Staff = CFrame.identity,
		Glow = 1,
		Warmth = 0,
		_parts = parts,
		_worn = worn,
		_staff = staff,
		_stone = stone :: BasePart,
		_light = light,
		_skirt = skirt :: Material,
		_frames = {},
		_chains = nil :: Swing.Chains?,
		_from = Vector3.zero,
		_clock = 0,
		_warm = 0,
		_look = Vector2.zero,
		_eyes = Vector2.zero,
		_nextBlink = 2.2,
		_blink = -1,
		_random = Random.new(5),
	}, Mage) :: Mage
	self:Step(0)
	return self
end

-- A joint's frame in the world.
function Mage.Joint(self: Mage, name: string): CFrame
	return self.Frame * self._frames[assert(slotOf[name], `the mage has no joint named {name}`)]
end

-- The middle of the staff's stone in the world.
function Mage.Stone(self: Mage): Vector3
	return self.Staff:PointToWorldSpace(Vector3.new(0.012, 0.690, 0))
end

-- What hangs from her starts anew where her pose has it: for a cut to another scene.
function Mage.Settle(self: Mage)
	self._chains = nil
end

function Mage._Fingers(self: Mage, side: string, curl: number, spread: number, point: number)
	local frames = self._frames
	local sign = if side == "Left" then 1 else -1
	for order, finger in FINGERS do
		local own = if finger == "Index" then curl * (1 - point) else curl + (1 - curl) * point * 0.85
		own += 0.03 * Drift(self._clock, 0.6, order + sign)
		for joint = 1, 3 do
			local slot = slotOf[`{side}{finger}{joint}`]
			local above = frames[Skeleton.Joints[slot].Parent]
			local aside = if joint == 1 then spread * (2.4 - order) * 7 * sign else 0
			frames[slot] = above * Skeleton.Joints[slot].Rest * CFrame.Angles(math.rad(own * CURL[joint]), 0, math.rad(aside))
		end
	end
	for joint = 1, 3 do
		local slot = slotOf[`{side}Thumb{joint}`]
		local bend = math.max(curl, point * 0.8) * (if joint == 1 then 22 else 34) - spread * 6
		frames[slot] = frames[Skeleton.Joints[slot].Parent] * Skeleton.Joints[slot].Rest * CFrame.Angles(math.rad(bend), 0, 0)
	end
end

function Mage._Arm(self: Mage, side: string, hand: CFrame, elbow: Vector3)
	local frames = self._frames
	local shoulder = frames[slotOf[side .. "Shoulder"]]
	local root = shoulder:PointToWorldSpace(Skeleton.Joints[slotOf[side .. "UpperArm"]].Rest.Position)
	local upper, lower, finish = Limbs.Reach(root, hand.Position, elbow, UPPER_ARM, FOREARM)
	local placed = CFrame.new(finish) * hand.Rotation
	local turn = Limbs.Twist(lower, placed) - (UNTWISTED :: any)[side]
	turn = (turn + math.pi) % (2 * math.pi) - math.pi
	-- The forearm carries a part of the hand's turn over its whole length, and the rest near the wrist.
	lower *= CFrame.Angles(0, turn * 0.3, 0)
	frames[slotOf[side .. "UpperArm"]] = upper
	frames[slotOf[side .. "LowerArm"]] = lower
	local middle = slotOf[side .. "ForearmTwist"]
	frames[middle] = lower * Skeleton.Joints[middle].Rest * CFrame.Angles(0, turn * 0.4, 0)
	frames[slotOf[side .. "Hand"]] = placed
end

function Mage._Leg(self: Mage, side: string, ankle: Vector3, turn: Vector3)
	local frames = self._frames
	local root = frames[slotOf.Hips]:PointToWorldSpace(Skeleton.Joints[slotOf[side .. "UpperLeg"]].Rest.Position)
	local foot = Turned(turn)
	local ahead = foot:VectorToWorldSpace(Vector3.zAxis)
	local upper, lower, finish = Limbs.Reach(root, ankle, ahead + Vector3.new(0, 0.2, 0), THIGH, SHIN)
	frames[slotOf[side .. "UpperLeg"]] = upper
	frames[slotOf[side .. "LowerLeg"]] = lower
	frames[slotOf[side .. "Foot"]] = CFrame.new(finish) * foot.Rotation
end

-- Turns neck, head and eyes to where she looks. The eyes get there first.
function Mage._Look(self: Mage, seconds: number, pose: Pose.Pose)
	local frames, clock = self._frames, self._clock
	local chest = frames[slotOf.Chest]
	local wanted = Vector2.zero
	if self.Gaze then
		local eye = chest:PointToWorldSpace(Vector3.new(0, 0.45, 0.07))
		local away = chest:VectorToObjectSpace(self.Frame:PointToObjectSpace(self.Gaze) - eye)
		wanted = Vector2.new(
			math.clamp(-math.deg(math.atan2(away.Y, math.sqrt(away.X ^ 2 + away.Z ^ 2))), -50, 38),
			math.clamp(math.deg(math.atan2(away.X, away.Z)), -74, 74)
		)
	end
	local soft = if seconds > 0 then 1 - math.exp(-4.5 * seconds) else 1
	self._look = self._look:Lerp(wanted, soft)
	self._eyes = self._eyes:Lerp(wanted, if seconds > 0 then 1 - math.exp(-16 * seconds) else 1)
	local look = self._look
	local function Set(name: string, turn: CFrame)
		local slot = slotOf[name]
		frames[slot] = frames[Skeleton.Joints[slot].Parent] * Skeleton.Joints[slot].Rest * turn
	end
	Set("Neck", Turned(pose.Neck + Vector3.new(look.X * 0.35 + 0.4 * Drift(clock, 0.31, 3), look.Y * 0.38 + 0.6 * Drift(clock, 0.23, 6), 0)))
	Set("Head", Turned(pose.Head + Vector3.new(look.X * 0.5 + 0.5 * Drift(clock, 0.37, 8), look.Y * 0.47 + 0.6 * Drift(clock, 0.29, 9), look.Y * 0.05)))
	Set("Jaw", CFrame.Angles(math.rad(pose.Jaw), 0, 0))
	local dart = math.floor(clock * 0.9)
	local up = math.clamp(self._eyes.X - look.X * 0.85 + 0.9 * math.sin(dart * 12.9), -14, 14)
	local round = math.clamp(self._eyes.Y - look.Y * 0.85 + 1.4 * math.sin(dart * 7.3), -22, 22)
	if clock >= self._nextBlink then
		self._blink = clock
		self._nextBlink = clock + self._random:NextNumber(2.2, 6)
	end
	local since = (clock - self._blink) / BLINK
	local shut = if since < 0 or since > 1 then 0 elseif since < 0.3 then since / 0.3 elseif since < 0.42 then 1 else 1 - (since - 0.42) / 0.58
	shut = math.max(shut * shut * (3 - 2 * shut), pose.Lids)
	for _, side in { "Left", "Right" } do
		Set("Eye" .. side, CFrame.Angles(math.rad(up), math.rad(round), 0))
		Set("LidUpper" .. side, CFrame.Angles(math.rad(up * 0.5 * (1 - shut) + LID_SHUT * shut), 0, 0))
		Set("LidLower" .. side, CFrame.Angles(math.rad(up * 0.2 - 3 * shut), 0, 0))
		Set("Brow" .. side, CFrame.new(0, pose.Brow * 0.004, 0) * CFrame.Angles(0, 0, math.rad((if side == "Left" then 1 else -1) * math.min(pose.Brow, 0) * -9)))
	end
end

-- Goes on by `seconds`. `wind` is in the world, metres a second squared.
function Mage.Step(self: Mage, seconds: number, wind: Vector3?)
	self._clock += seconds
	local clock, pose, frames = self._clock, self.Pose, self._frames
	local breath = math.sin(clock * 1.5)
	local function Set(name: string, turn: CFrame)
		local slot = slotOf[name]
		frames[slot] = frames[Skeleton.Joints[slot].Parent] * Skeleton.Joints[slot].Rest * turn
	end
	frames[1] = CFrame.identity
	frames[slotOf.Hips] = CFrame.new(rests[slotOf.Hips].Position + pose.Hips + Vector3.new(0.004 * Drift(clock, 0.4, 2), 0, 0)) * Turned(pose.Turn)
	Set("Spine", Turned(pose.Spine + Vector3.new(-0.3 * breath, 0.4 * Drift(clock, 0.21, 1), 0.3 * Drift(clock, 0.17, 4))))
	Set("Chest", Turned(pose.Chest + Vector3.new(-0.9 * breath, 0, 0)))

	-- The staff is where her hand is, or the hand is somewhere else.
	local held = pose.Hold
	local root = self.Frame
	local up = pose.StaffUp.Unit
	local reach = (pose.StaffReach - up * pose.StaffReach:Dot(up)).Unit
	local grip = Limbs.Hand(Vector3.zero, reach, up:Cross(reach))
	grip = CFrame.new(pose.StaffAt - grip:VectorToWorldSpace(GRIP)) * grip.Rotation
	local free = Limbs.Hand(pose.RightAt, pose.RightFingers, pose.RightPalm)
	local right = if held >= 1 then grip elseif held <= 0 then free else free:Lerp(grip, held)
	local staff = CFrame.fromMatrix(pose.StaffAt, up:Cross(reach), up, reach)
	local loose = self.StaffFrame
	self.Staff = if loose and held < 1 then loose:Lerp(root * staff, math.max(held, 0)) else root * staff

	-- A raised hand takes its shoulder along.
	for _, side in { "Left", "Right" } do
		local hand = if side == "Left" then pose.LeftAt else right.Position
		local sign = if side == "Left" then 1 else -1
		local lift = math.clamp((hand.Y - 1.38) * 34, -4, 20)
		local ahead = math.clamp((hand.Z - 0.12) * 24, -10, 12)
		Set(side .. "Shoulder", Turned(Vector3.new(0, -ahead * sign, (lift + 0.8 * breath) * sign)))
	end
	self:_Look(seconds, pose)
	self:_Arm("Left", Limbs.Hand(pose.LeftAt + Vector3.new(0, 0.003 * breath, 0), pose.LeftFingers, pose.LeftPalm), pose.LeftElbow)
	self:_Arm("Right", right, pose.RightElbow)
	self:_Fingers("Left", pose.LeftCurl, pose.LeftSpread, pose.LeftPoint)
	self:_Fingers("Right", if held > 0 then math.max(pose.RightCurl, 0.80 * held) else pose.RightCurl, 0, 0)
	self:_Leg("Left", pose.LeftFoot, pose.LeftFootTurn)
	self:_Leg("Right", pose.RightFoot, pose.RightFootTurn)

	-- What hangs rests where the joint above it takes it.
	for index, joint in Skeleton.Joints do
		if frames[index] == nil or index >= slotOf.CoatFrontLeft1 then
			frames[index] = frames[joint.Parent] * joint.Rest
		end
	end
	if self._chains == nil or (root.Position - self._from).Magnitude > JUMP then
		self._chains = Swing.Hang(frames, root)
	end
	self._from = root.Position
	local function Between(from: string, to: string, wide: number, off: Vector3?): Swing.Capsule
		local out = root:VectorToWorldSpace(off or Vector3.zero)
		return { From = root:PointToWorldSpace(frames[slotOf[from]].Position) + out, To = root:PointToWorldSpace(frames[slotOf[to]].Position) + out, Wide = wide }
	end
	Swing.Step(self._chains :: Swing.Chains, frames, root, seconds, wind or Vector3.zero, {
		Between("LeftUpperLeg", "LeftLowerLeg", 0.105),
		Between("RightUpperLeg", "RightLowerLeg", 0.105),
		Between("LeftLowerLeg", "LeftFoot", 0.085),
		Between("RightLowerLeg", "RightFoot", 0.085),
	}, { Between("Hips", "Chest", 0.150), Between("Chest", "Neck", 0.125, Vector3.new(0, -0.03, 0)) })

	for _, wear in self._worn do
		wear.Bone.Transform = frames[wear.Slot]
	end
	local middle = root * CFrame.new(Skeleton.Middle)
	for _, part in self._parts do
		part.CFrame = middle
	end
	for _, piece in self._staff do
		piece.Part.CFrame = self.Staff * piece.Middle
	end
	local glow = self.Glow * (1 + 0.06 * Drift(clock, 2.3, 1))
	self._stone.EmissiveStrength = 1.6 * glow
	if self.Warmth ~= self._warm then
		self._warm = self.Warmth
		local colour = BLUE:Lerp(GOLD, self.Warmth)
		self._stone.EmissiveTint = colour
		self._stone.Color = colour
		self._light.Color = Color3.new(0.30, 0.55, 1):Lerp(Color3.new(1, 0.72, 0.38), self.Warmth)
		self._skirt:SetMaterialParameter("light", Vector3.new(0.35, 0.62, 1):Lerp(Vector3.new(1, 0.62, 0.26), self.Warmth))
	end
	self._light.Brightness = 1.1 * glow
	self._skirt:SetMaterialParameter("power", 0.10 + 0.5 * math.max(glow - 1, 0))
end

return Mage
