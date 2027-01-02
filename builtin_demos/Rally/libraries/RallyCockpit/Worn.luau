--!strict
-- The driver's gloves and sleeves as they come from Blender. Until all are there, and wherever the pack is missing, the hands
-- and arms that Hand.luau and Driver.luau make are shown in their place.

local ContentService = game:GetService("ContentService")

local Driver = require(script.Parent.Driver)
local Hand = require(script.Parent.Hand)
local Shaders = require(script.Parent.Shaders)
local Slots = require(script.Parent.Slots)

local Worn = {}
Worn.__index = Worn

local PACK = "demoassets/Rally/"
-- How far the elbow is bent in the sleeve's mesh.
local ELBOW = math.rad(75)
-- Where in the car the parts stand, the wheel's middle. Only their bones move, in the drawn frame; the engine leaves a part out
-- by where it stands, and this place is in the picture whenever a hand is.
Worn.Stand = CFrame.new(Slots.WheelFrame.Position)

-- What tex.py in the pack's source/cockpit/<kind> built the meshes with: the middle of the right one and of the left one's mirror
-- in the frame of the bone it hangs on, and its joints there as { name, parent, pivot, the left one's pivot }. "Half" turns half
-- as far as the one after it.
type Kind = { Shader: string, Middle: { Vector3 }, Joints: { { any } } }
local WRIST = Vector3.new(0.033, -0.031, 0.072)
local GLOVE: Kind = {
	Shader = "RallyGlove",
	Middle = { Vector3.new(0.022465, -0.018806, 0.042013), Vector3.new(0.02177, -0.021225, 0.042854) },
	Joints = {
		{ "Hand", 0, WRIST, WRIST },
		{ "Half", 1, WRIST, WRIST },
		{ "Cuff", 1, WRIST, WRIST },
		{ "Middle", 1, Vector3.new(0.0266, 0.0112, -0.0317), Vector3.new(0.0266, 0.0116, -0.0317) },
		{ "MiddleOuter", 4, Vector3.new(-0.0225, 0.0118, -0.0254), Vector3.new(-0.0223, 0.0122, -0.0241) },
		{ "MiddleTip", 5, Vector3.new(-0.0324, 0.0106, 0.0039), Vector3.new(-0.031, 0.0112, 0.0057) },
		{ "Index", 1, Vector3.new(0.0308, 0.035, -0.0258), Vector3.new(0.0269, 0.0328, -0.0299) },
		{ "IndexOuter", 7, Vector3.new(-0.0145, 0.036, -0.0338), Vector3.new(-0.0189, 0.0326, -0.0256) },
		{ "IndexTip", 8, Vector3.new(-0.0332, 0.035, -0.013), Vector3.new(-0.0297, 0.0308, 0.0001) },
		{ "Ring", 1, Vector3.new(0.0233, -0.0094, -0.0333), Vector3.new(0.0266, -0.011, -0.0306) },
		{ "RingOuter", 10, Vector3.new(-0.0221, -0.009, -0.0232), Vector3.new(-0.0198, -0.0124, -0.0292) },
		{ "RingTip", 11, Vector3.new(-0.0306, -0.009, 0.005), Vector3.new(-0.0338, -0.013, -0.0032) },
		{ "Little", 1, Vector3.new(0.0119, -0.029, -0.0366), Vector3.new(0.0157, -0.0312, -0.0352) },
		{ "LittleOuter", 13, Vector3.new(-0.0191, -0.0294, -0.0204), Vector3.new(-0.0171, -0.0322, -0.023) },
		{ "LittleTip", 14, Vector3.new(-0.0264, -0.0292, -0.0005), Vector3.new(-0.0268, -0.0316, -0.0041) },
		{ "Thumb", 1, Vector3.new(0.0147, -0.005, 0.0511), Vector3.new(0.0147, -0.003, 0.0511) },
		{ "ThumbTip", 16, Vector3.new(-0.007, 0.0412, 0.0359), Vector3.new(-0.0093, 0.0398, 0.0348) },
	},
}
local ELBOW_AT = Vector3.new(0, 0, -0.285)
local SLEEVE: Kind = {
	Shader = "RallySleeve",
	Middle = { Vector3.new(-0.001660, 0.073772, -0.162624), Vector3.new(-0.001489, 0.075107, -0.169200) },
	Joints = { { "Upper", 0, ELBOW_AT, ELBOW_AT }, { "Half", 1, ELBOW_AT, ELBOW_AT }, { "Fore", 1, ELBOW_AT, ELBOW_AT } },
}
local HALF, LOWER, THUMB, THUMB_TIP = 2, 3, 16, 17
-- The first bone of each finger in the order of `Grip.Fingers`, the next two follow it. `Apart` is how far it spreads from the
-- others in a hand that holds nothing, in radians about the way out from the back of the hand, in a right one.
local FINGERS = { { First = 7, Apart = 0.15 }, { First = 4, Apart = -0.02 }, { First = 10, Apart = -0.01 }, { First = 13, Apart = -0.17 } }
-- How far the three joints of a finger turn for one of `Grip.Fingers`, in radians.
local TURNS = { 0.74, 0.84, 0.36 }
local OUTWARD = Vector3.new(0.64, 0, -0.768)

type Piece = {
	Mesh: string,
	Part: SkinnedMeshPart,
	Paint: Material,
	Bones: { Bone },
	Home: CFrame, -- from the root bone's place at rest back to the bone it hangs on
	Pivot: CFrame,
	Upper: number, -- the slot of the bone it hangs on
	Lower: number, -- and of the one beyond the joint
	Back: CFrame, -- undoes how the lower one lies in the upper one at rest
	Side: number, -- 1 for the right glove and -1 for the left, 0 for a sleeve, which has no fingers
	Bend: CFrame,
}
type Fields = { Pieces: { Piece }, Ready: boolean }
export type Worn = typeof(setmetatable({} :: Fields, Worn))

-- From up along the rim, as the glove is made, towards the bent first finger, as it hangs in a hand that holds nothing, but clear of
-- it: the axis in a right hand and radians.
local BESIDE, BESIDE_BY = Vector3.new(-0.288, 0.888, -0.358):Cross(Vector3.new(0, 0.649, -0.761)).Unit, 0.52
-- How far its last joint opens then: on the rim it is hooked.
local THUMB_BENT = -0.10

-- A thumb that lies round the rim shifts about the way from the rim's middle out to its last joint: about any other it would lift off
-- the rim or go into it. The axis in a right hand.
local ROUND = Vector3.new(-0.5, 0, 0.866)

-- How a thumb lies when its hand is so far open and tucked, turned by `lies` along the rim, and `loose`, 0 to 1, off the rim.
local function Thumb(side: number, grip: Driver.Grip): CFrame
	local open, tuck, loose = grip.Open, grip.Tuck, grip.Loose
	local own = CFrame.Angles(0, side * (0.7 * math.max(open, 0) * (1 - 0.5 * loose) - 0.12 * tuck), 0) * CFrame.fromAxisAngle(ROUND * Vector3.new(1, side, side), side * grip.Thumb)
	return own * CFrame.fromAxisAngle(BESIDE * Vector3.new(1, side, side), BESIDE_BY * loose)
end

function Worn.new(parent: Instance, settle: (part: BasePart, name: string) -> ()): Worn
	local pieces: { Piece } = {}
	local function Add(kind: Kind, stem: string, side: number, upper: number, lower: number, rest: CFrame)
		local hand, own = if side > 0 then "right" else "left", if side > 0 then 3 else 4
		local flip, middle = Vector3.new(side, 1, 1), kind.Middle[if side > 0 then 1 else 2]
		local part = Instance.new("SkinnedMeshPart")
		settle(part, `{stem}-{hand}`)
		part.Transparency = 1
		-- Real bones and not a bend in the shader: only bones tell the upscaler where a point was a picture ago.
		local bones: { Bone } = {}
		for index, joint in kind.Joints do
			local pivot = (joint[own] - middle) * flip
			local above = kind.Joints[joint[2]]
			local bone = Instance.new("Bone")
			bone.Name = joint[1]
			local offset: Vector3 = if above then (joint[own] - above[own]) * flip else pivot
			bone.RestCFrame = CFrame.new(offset)
			bone.InverseBindCFrame = CFrame.new(-pivot :: Vector3)
			bone.Parent = if above then bones[joint[2]] else part
			bones[index] = bone
		end
		part:SetBones(bones :: { any })
		part.MeshId = `{PACK}mesh/{stem}-{hand}.amesh`
		local paint = Instance.new("Material")
		paint.Name = "Paint"
		paint.Shader = kind.Shader
		paint.Parent = part
		paint:SetMaterialTexture("cloth", `{PACK}image/{stem}-cloth-{hand}.atex`)
		paint:SetMaterialTexture("light", `{PACK}image/{stem}-light-{hand}.atex`)
		paint:SetMaterialParameter("carAt", Worn.Stand.Position)
		paint:SetMaterialParameter("ownWear", if side > 0 then 0 else 1)
		part.Parent = parent
		table.insert(pieces, {
			Mesh = part.MeshId,
			Part = part,
			Paint = paint,
			Bones = bones,
			Home = CFrame.new(middle * flip) * bones[1].RestCFrame,
			Pivot = bones[1].RestCFrame:Inverse() * Worn.Stand:Inverse(),
			Upper = upper,
			Lower = lower,
			Back = rest:Inverse(),
			Side = if kind == GLOVE then side else 0,
			Bend = CFrame.identity,
		})
	end
	for _, side in { 1, -1 } do
		local hand = if side > 0 then Slots.HandRight else Slots.HandLeft
		local cuff = CFrame.lookAlong(Vector3.zero, Hand.Arm * Vector3.new(side, 1, 1), Vector3.yAxis)
		Add(GLOVE, "glove", side, hand, hand + Hand.Bones.Cuff, cuff)
		local arm = if side > 0 then Slots.UpperRight else Slots.UpperLeft
		Add(SLEEVE, "sleeve", side, arm, arm + 1, CFrame.Angles(ELBOW, 0, 0))
	end
	return setmetatable({ Pieces = pieces, Ready = false }, Worn)
end

-- Whether a slot is of the hands and arms that make way.
function Worn.Replaces(slot: number): boolean
	return slot >= Slots.HandRight and slot <= Slots.ForeLeft
end

function Worn.Show(self: Worn, shown: boolean)
	for _, piece in self.Pieces do
		piece.Part.Transparency = if shown and self.Ready then 0 else 1
	end
end

-- Asks whether all have come. True once, in the tick it happens.
function Worn.Arrive(self: Worn): boolean
	if self.Ready then
		return false
	end
	for _, piece in self.Pieces do
		local size = ContentService:GetMeshSize(piece.Mesh)
		if size.Magnitude <= 0 then
			return false
		end
		piece.Part.Size = size
	end
	self.Ready = true
	return true
end

-- Where the engine draws the car in this frame, between two ticks.
function Worn.Car(self: Worn): CFrame
	return self.Pieces[1].Part:GetRenderCFrame() * Worn.Stand:Inverse()
end

-- One drawn frame: bends the pieces to where the bones are, given in the car's frame, and the fingers as each grip says, the
-- right one first.
function Worn.Pose(self: Worn, frames: { [number]: CFrame }, grips: { Driver.Grip })
	for _, piece in self.Pieces do
		local bone = frames[piece.Upper]
		piece.Bones[1].Transform = piece.Pivot * bone * piece.Home
		local bend = (bone:Inverse() * frames[piece.Lower] * piece.Back).Rotation
		if bend ~= piece.Bend then
			piece.Bend = bend
			piece.Bones[HALF].Transform = CFrame.identity:Lerp(bend, 0.5)
			piece.Bones[LOWER].Transform = bend
		end
		local side = piece.Side
		if side ~= 0 then
			local grip = grips[if side > 0 then 1 else 2]
			for which, finger in FINGERS do
				local open, tips = grip.Fingers[which], grip.Tips[which]
				for joint, turn in TURNS do
					local bent = CFrame.Angles(0, side * -turn * (if joint == 1 then open else tips), 0)
					if joint == 1 then
						bent = CFrame.fromAxisAngle(OUTWARD * Vector3.new(1, side, side), side * finger.Apart * grip.Loose) * bent
					end
					piece.Bones[finger.First + joint - 1].Transform = bent
				end
			end
			piece.Bones[THUMB].Transform = Thumb(side, grip)
			piece.Bones[THUMB_TIP].Transform = CFrame.fromAxisAngle(BESIDE * Vector3.new(1, side, side), THUMB_BENT * grip.Loose)
		end
	end
end

return Worn
