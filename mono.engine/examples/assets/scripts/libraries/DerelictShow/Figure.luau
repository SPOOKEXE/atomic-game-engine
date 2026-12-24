--!strict
-- A plain grey figure of an astronaut's size, for the film to be framed with before
-- `DerelictAstronaut` is there. Limbs are capsules laid along lines between joints, and a
-- clip is one posture.
local Types = require(script.Parent.Types)

local CLOTH = Color3.fromRGB(196, 192, 182)
local BAND = Color3.fromRGB(196, 78, 34)
local VISOR = Color3.fromRGB(190, 140, 50)

-- Where hands and feet are from the hips, in metres: X right, Y up, -Z ahead.
type Posture = { LeftHand: Vector3, RightHand: Vector3, LeftFoot: Vector3, RightFoot: Vector3, Lean: number }

local STANDING_LEFT, STANDING_RIGHT = Vector3.new(-0.14, -0.92, 0), Vector3.new(0.14, -0.92, 0)
local ADRIFT: Posture = {
	LeftHand = Vector3.new(-0.5, 0.35, -0.35),
	RightHand = Vector3.new(0.52, 0.2, -0.3),
	LeftFoot = Vector3.new(-0.18, -0.78, 0.3),
	RightFoot = Vector3.new(0.2, -0.66, 0.5),
	Lean = -8,
}
local SEATED: Posture = {
	LeftHand = Vector3.new(-0.42, 0.2, -0.55),
	RightHand = Vector3.new(0.42, 0.2, -0.55),
	LeftFoot = Vector3.new(-0.16, -0.4, -0.8),
	RightFoot = Vector3.new(0.16, -0.4, -0.8),
	Lean = 0,
}

local function standing(left: Vector3, right: Vector3, lean: number): Posture
	return { LeftHand = left, RightHand = right, LeftFoot = STANDING_LEFT, RightFoot = STANDING_RIGHT, Lean = lean }
end

local POSTURES: { [string]: Posture } = {
	Float = ADRIFT,
	Tether = ADRIFT,
	GripRail = standing(Vector3.new(-0.2, 0.15, -0.6), Vector3.new(0.45, 0.02, 0.05), 6),
	Fly = SEATED,
	FlyLean = {
		LeftHand = SEATED.LeftHand,
		RightHand = SEATED.RightHand,
		LeftFoot = SEATED.LeftFoot,
		RightFoot = SEATED.RightFoot,
		Lean = 14,
	},
	CatchPhoto = {
		LeftHand = Vector3.new(-0.45, 0.1, -0.1),
		RightHand = Vector3.new(0.22, 0.45, -0.6),
		LeftFoot = ADRIFT.LeftFoot,
		RightFoot = ADRIFT.RightFoot,
		Lean = 10,
	},
	PushOff = {
		LeftHand = Vector3.new(-0.66, 0.35, 0.25),
		RightHand = Vector3.new(0.3, 0.5, -0.7),
		LeftFoot = Vector3.new(-0.12, -0.8, 0.45),
		RightFoot = Vector3.new(0.12, -0.7, 0.6),
		Lean = 35,
	},
	PullModule = standing(Vector3.new(-0.15, 0.35, -0.55), Vector3.new(0.2, 0.35, -0.55), 4),
	TorchWalk = standing(Vector3.new(-0.42, -0.05, 0), Vector3.new(0.3, 0.2, -0.5), 4),
	GuideCrate = standing(Vector3.new(-0.3, 0.1, -0.5), Vector3.new(0.45, 0.45, -0.55), 8),
	RailWalk = standing(Vector3.new(-0.4, -0.05, 0.05), Vector3.new(0.5, 0.1, -0.2), 4),
	FitChip = standing(Vector3.new(-0.18, 0.18, -0.55), Vector3.new(0.18, 0.24, -0.52), 14),
	ReadWrist = standing(Vector3.new(0, 0.42, -0.42), Vector3.new(0.2, 0.3, -0.35), 4),
}

local Figure = {}
Figure.__index = Figure

local function part(model: Model, name: string, shape: Enum_PartType, size: Vector3, colour: Color3): Part
	local made = Instance.new("Part")
	made.Name = name
	made.Shape = shape
	made.Size = size
	made.Color = colour
	made.Anchored = true
	made.CanCollide = false
	made.Parent = model
	return made
end

-- Lays a bone from one joint to another. A cylinder is long along its Y.
local function lay(bone: BasePart, from: Vector3, to: Vector3)
	local along = to - from
	bone.CFrame = CFrame.lookAt((from + to) / 2, to, Vector3.xAxis) * CFrame.Angles(math.pi / 2, 0, 0)
	bone.Size = Vector3.new(bone.Size.X, along.Magnitude + bone.Size.X * 0.6, bone.Size.Z)
end

-- The middle joint of a limb of two bones of one length, bent towards `towards`.
local function bend(from: Vector3, to: Vector3, bone: number, towards: Vector3): Vector3
	local along = to - from
	local half = along.Magnitude / 2
	local aside = towards - along * (towards:Dot(along) / math.max(along:Dot(along), 1e-6))
	local out = math.sqrt(math.max(bone * bone - half * half, 0))
	return from + along / 2 + (if aside.Magnitude > 1e-4 then aside.Unit * out else Vector3.zero)
end

function Figure.new(parent: Instance): Types.Figure
	local model = Instance.new("Model")
	model.Name = "StandInAstronaut"
	local bones: { [string]: Part } = {}
	for _, side in { "Left", "Right" } do
		bones[side .. "UpperArm"] = part(model, side .. "UpperArm", Enum.PartType.Cylinder, Vector3.new(0.17, 0.3, 0.17), CLOTH)
		bones[side .. "Forearm"] = part(model, side .. "Forearm", Enum.PartType.Cylinder, Vector3.new(0.15, 0.3, 0.15), BAND)
		bones[side .. "Hand"] = part(model, side .. "Hand", Enum.PartType.Ball, Vector3.one * 0.17, CLOTH)
		bones[side .. "Thigh"] = part(model, side .. "Thigh", Enum.PartType.Cylinder, Vector3.new(0.22, 0.45, 0.22), CLOTH)
		bones[side .. "Shin"] = part(model, side .. "Shin", Enum.PartType.Cylinder, Vector3.new(0.19, 0.45, 0.19), CLOTH)
		bones[side .. "Boot"] = part(model, side .. "Boot", Enum.PartType.Block, Vector3.new(0.15, 0.13, 0.32), CLOTH)
	end
	bones.Chest = part(model, "Chest", Enum.PartType.Block, Vector3.new(0.46, 0.56, 0.32), CLOTH)
	bones.Pack = part(model, "Pack", Enum.PartType.Block, Vector3.new(0.42, 0.66, 0.24), CLOTH)
	bones.Helmet = part(model, "Helmet", Enum.PartType.Ball, Vector3.one * 0.36, CLOTH)
	bones.Visor = part(model, "Visor", Enum.PartType.Ball, Vector3.new(0.3, 0.26, 0.3), VISOR)
	bones.Visor.Material = Enum.Material.Metal
	model.Parent = parent
	local self = setmetatable({ Model = model, Bones = bones, Held = {} :: { [string]: BasePart } }, Figure)
	return (self :: any) :: Types.Figure
end

function Figure.Play(self: any, clip: string, frame: CFrame?)
	self:Pose(clip, 0, frame or self.Frame or CFrame.identity)
end

-- Places on the body, near enough to those of the real one.
local MARKS: { [string]: CFrame } = {
	Tether = CFrame.new(0, 0.05, -0.2),
	Visor = CFrame.new(0, 0.78, -0.17),
	WristUnit = CFrame.new(-0.15, 0.45, -0.4),
}
function Figure.At(self: any, name: string): CFrame
	return (self.Frame or CFrame.identity) * (MARKS[name] or CFrame.identity)
end

function Figure.Pose(self: any, clip: string, seconds: number, frame: CFrame)
	local posture = POSTURES[clip] or ADRIFT
	local bones: { [string]: Part } = self.Bones
	self.Frame = frame
	local trunk = frame * CFrame.Angles(math.rad(-posture.Lean), 0, 0)
	-- A figure that walks swings its feet, so the eye reads the pace of a shot.
	local walking = clip == "TorchWalk" or clip == "RailWalk"
	local stride = if walking then math.sin(seconds * 5) * 0.26 else 0
	bones.Chest.CFrame = trunk * CFrame.new(0, 0.32, 0)
	bones.Pack.CFrame = trunk * CFrame.new(0, 0.34, 0.27)
	bones.Helmet.CFrame = trunk * CFrame.new(0, 0.78, 0)
	bones.Visor.CFrame = trunk * CFrame.new(0, 0.78, -0.06)
	for _, side in { "Left", "Right" } do
		local sign = if side == "Left" then -1 else 1
		local shoulder = trunk:PointToWorldSpace(Vector3.new(0.27 * sign, 0.5, 0))
		local hand = frame:PointToWorldSpace(if side == "Left" then posture.LeftHand else posture.RightHand)
		local reach = hand - shoulder
		if reach.Magnitude > 0.62 then
			hand = shoulder + reach.Unit * 0.62
		end
		local elbow = bend(shoulder, hand, 0.32, frame:VectorToWorldSpace(Vector3.new(0.5 * sign, -1, 0.4)))
		lay(bones[side .. "UpperArm"], shoulder, elbow)
		lay(bones[side .. "Forearm"], elbow, hand)
		bones[side .. "Hand"].CFrame = CFrame.new(hand :: Vector3) * frame.Rotation
		local hip = frame:PointToWorldSpace(Vector3.new(0.12 * sign, 0, 0))
		local foot = frame:PointToWorldSpace(
			(if side == "Left" then posture.LeftFoot else posture.RightFoot) + Vector3.new(0, 0, stride * sign)
		)
		local knee = bend(hip, foot, 0.5, frame:VectorToWorldSpace(-Vector3.zAxis))
		lay(bones[side .. "Thigh"], hip, knee)
		lay(bones[side .. "Shin"], knee, foot)
		bones[side .. "Boot"].CFrame = CFrame.new(foot) * frame.Rotation * CFrame.new(0, -0.05, -0.06)
		local held: BasePart? = self.Held[side]
		if held ~= nil then
			held.CFrame = bones[side .. "Hand"].CFrame
		end
	end
end

-- Whatever is held sits in the right hand, unless its name has "Left" in it.
function Figure.Hold(self: any, name: string, held: BasePart?)
	self.Held[if string.find(name, "Left") ~= nil then "Left" else "Right"] = held
end

return { new = Figure.new } :: Types.FigureModule
