--!strict
-- The driver's gloves and sleeves as they come from Blender. Until all are there, and wherever the pack is missing, the hands
-- and arms that Hand.luau and Driver.luau make are shown in their place.

local ContentService = game:GetService("ContentService")

local Hand = require(script.Parent.Hand)
local Shaders = require(script.Parent.Shaders)
local Slots = require(script.Parent.Slots)

local Worn = {}
Worn.__index = Worn

local PACK = "demoassets/rally/"
-- How far the left thumb lies down round the rim from where the mesh has it, in radians. 0 leaves it stretched out past the rim.
local CLASP = 0.62
-- How far the right one lies up along the rim, the same way: no two hands hold alike.
local RESTS = 0.40
-- How far the elbow is bent in the sleeve's mesh.
local ELBOW = math.rad(75)
-- Where in the car the parts stand, the wheel's middle. Only their bones move, in the drawn frame; the engine leaves a part out
-- by where it stands, and this place is in the picture whenever a hand is.
Worn.Stand = CFrame.new(Slots.WheelFrame.Position)

-- What tex.py in the pack's source/cockpit/<kind> built the meshes with: the middle of the right one and of the left one's mirror
-- in the frame of the bone it hangs on, and its joints there as { name, parent, pivot }. "Half" turns half as far as the one
-- after it. `Paired` is whether each side has a cloth picture of its own.
type Kind = { Shader: string, Middle: { Vector3 }, Paired: boolean, Joints: { { any } } }
local WRIST = Vector3.new(0.033, -0.031, 0.072)
local GLOVE: Kind = {
	Shader = "RallyGlove",
	Middle = { Vector3.new(0.025566, -0.026804, 0.052142), Vector3.new(0.024481, -0.028104, 0.051760) },
	Paired = true,
	Joints = {
		{ "Hand", 0, WRIST },
		{ "Half", 1, WRIST },
		{ "Cuff", 1, WRIST },
		{ "Knuckles", 1, Vector3.new(0.034, 0, -0.005) },
		{ "Outer", 4, Vector3.new(0.001, 0, -0.037) },
		{ "Thumb", 1, Vector3.new(0.012, 0.004, 0.046) },
	},
}
local ELBOW_AT = Vector3.new(0, 0, -0.285)
local SLEEVE: Kind = {
	Shader = "RallySleeve",
	Middle = { Vector3.new(0.000593, 0.077393, -0.160847), Vector3.new(0.000593, 0.077393, -0.160847) },
	Paired = false,
	Joints = { { "Upper", 0, ELBOW_AT }, { "Half", 1, ELBOW_AT }, { "Fore", 1, ELBOW_AT } },
}
local HALF, LOWER, KNUCKLES, OUTER, THUMB = 2, 3, 4, 5, 6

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
	Opens: boolean, -- only the right hand ever leaves the rim
	Bend: CFrame,
	Open: number,
	Tuck: number,
}
type Fields = { Pieces: { Piece }, Ready: boolean }
export type Worn = typeof(setmetatable({} :: Fields, Worn))

-- How the right thumb lies when the hand is so far open and tucked.
local function Thumb(open: number, tuck: number): CFrame
	local up = math.max(tuck, RESTS * (1 - math.clamp(open * 4, 0, 1)))
	return CFrame.Angles(0, 0.7 * math.max(open, 0) - 0.25 * up, 0) * CFrame.Angles(0, 0, -0.75 * up)
end

function Worn.new(parent: Instance, settle: (part: BasePart, name: string) -> ()): Worn
	local pieces: { Piece } = {}
	local function Add(kind: Kind, stem: string, side: number, upper: number, lower: number, rest: CFrame)
		local hand = if side > 0 then "right" else "left"
		local flip, middle = Vector3.new(side, 1, 1), kind.Middle[if side > 0 then 1 else 2]
		local part = Instance.new("SkinnedMeshPart")
		settle(part, `{stem}-{hand}`)
		part.Transparency = 1
		-- Real bones and not a bend in the shader: only bones tell the upscaler where a point was a picture ago.
		local bones: { Bone } = {}
		for index, joint in kind.Joints do
			local pivot = (joint[3] - middle) * flip
			local above = kind.Joints[joint[2]]
			local bone = Instance.new("Bone")
			bone.Name = joint[1]
			local offset: Vector3 = if above then (joint[3] - above[3]) * flip else pivot
			bone.RestCFrame = CFrame.new(offset)
			bone.InverseBindCFrame = CFrame.new(-pivot :: Vector3)
			bone.Parent = if above then bones[joint[2]] else part
			bones[index] = bone
		end
		part:SetBones(bones :: { any })
		if kind == GLOVE then
			bones[THUMB].Transform = if side < 0 then CFrame.Angles(0, CLASP, 0) else Thumb(0, 0)
		end
		part.MeshId = `{PACK}{stem}-{hand}.amesh`
		local paint = Instance.new("Material")
		paint.Name = "Paint"
		paint.Shader = kind.Shader
		paint.Parent = part
		paint:SetMaterialTexture("cloth", `{PACK}{stem}-cloth{if kind.Paired then "-" .. hand else ""}.atex`)
		paint:SetMaterialTexture("light", `{PACK}{stem}-light-{hand}.atex`)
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
			Opens = kind == GLOVE and side > 0,
			Bend = CFrame.identity,
			Open = 0,
			Tuck = 0,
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

-- One drawn frame: bends the pieces to where the bones are, given in the car's frame.
function Worn.Pose(self: Worn, frames: { [number]: CFrame }, open: number, tuck: number)
	for _, piece in self.Pieces do
		local bone = frames[piece.Upper]
		piece.Bones[1].Transform = piece.Pivot * bone * piece.Home
		local bend = (bone:Inverse() * frames[piece.Lower] * piece.Back).Rotation
		local opened, tucked = if piece.Opens then open else 0, if piece.Opens then tuck else 0
		if bend ~= piece.Bend then
			piece.Bend = bend
			piece.Bones[HALF].Transform = CFrame.identity:Lerp(bend, 0.5)
			piece.Bones[LOWER].Transform = bend
		end
		if opened ~= piece.Open or tucked ~= piece.Tuck then
			piece.Open, piece.Tuck = opened, tucked
			piece.Bones[KNUCKLES].Transform = CFrame.Angles(0, -0.8 * opened, 0)
			piece.Bones[OUTER].Transform = CFrame.Angles(0, -1.1 * opened, 0)
			piece.Bones[THUMB].Transform = Thumb(opened, tucked)
		end
	end
end

return Worn
