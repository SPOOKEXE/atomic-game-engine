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
-- How far the elbow is bent in the sleeve's mesh.
local ELBOW = math.rad(75)

-- What tex.py in the pack's source/cockpit/<kind> built the right meshes with: the middle of each in the frame of the bone it
-- hangs on, and its joints there as { name, parent, pivot }. "Half" turns half as far as the one after it.
type Kind = { Shader: string, Middle: Vector3, Joints: { { any } } }
local WRIST = Vector3.new(0.033, -0.031, 0.072)
local GLOVE: Kind = {
	Shader = "RallyGlove",
	Middle = Vector3.new(0.040136, -0.056791, 0.065101),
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
	Middle = Vector3.new(-0.001664, 0.046550, -0.150369),
	Joints = { { "Upper", 0, ELBOW_AT }, { "Half", 1, ELBOW_AT }, { "Fore", 1, ELBOW_AT } },
}
local HALF, LOWER, KNUCKLES, OUTER, THUMB = 2, 3, 4, 5, 6

type Piece = {
	Mesh: string,
	Part: SkinnedMeshPart,
	Paint: Material,
	Bones: { Bone },
	Middle: CFrame,
	Upper: number, -- the slot of the bone it hangs on
	Lower: number, -- and of the one beyond the joint
	Back: CFrame, -- undoes how the lower one lies in the upper one at rest
	Opens: boolean, -- only the right hand ever leaves the rim
	Told: CFrame,
	Bend: CFrame,
	Sky: number,
	Open: number,
}
type Fields = { Pieces: { Piece }, Ready: boolean }
export type Worn = typeof(setmetatable({} :: Fields, Worn))

function Worn.new(parent: Instance, settle: (part: BasePart, name: string) -> ()): Worn
	local pieces: { Piece } = {}
	local function Add(kind: Kind, stem: string, side: number, upper: number, lower: number, rest: CFrame)
		local hand = if side > 0 then "right" else "left"
		local flip = Vector3.new(side, 1, 1)
		local part = Instance.new("SkinnedMeshPart")
		settle(part, `{stem}-{hand}`)
		part.Transparency = 1
		-- Real bones and not a bend in the shader: only bones tell the upscaler where a point was a picture ago.
		local bones: { Bone } = {}
		for index, joint in kind.Joints do
			local pivot = (joint[3] - kind.Middle) * flip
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
		part.MeshId = `{PACK}{stem}-{hand}.amesh`
		local paint = Instance.new("Material")
		paint.Name = "Paint"
		paint.Shader = kind.Shader
		paint.Parent = part
		paint:SetMaterialTexture("cloth", `{PACK}{stem}-cloth.atex`)
		paint:SetMaterialTexture("light", `{PACK}{stem}-light-{hand}.atex`)
		part.Parent = parent
		table.insert(pieces, {
			Mesh = part.MeshId,
			Part = part,
			Paint = paint,
			Bones = bones,
			Middle = CFrame.new(kind.Middle * flip),
			Upper = upper,
			Lower = lower,
			Back = rest:Inverse(),
			Opens = kind == GLOVE and side > 0,
			Told = CFrame.new(0, -99, 0),
			Bend = CFrame.identity,
			Sky = 1,
			Open = 0,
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

-- Tells the shaders how the pieces lie in the car, and writes the parts' places in the world from `places[first]` on.
function Worn.Step(self: Worn, frames: { [number]: CFrame }, open: number, sky: number, day: number, car: CFrame, places: { CFrame }, first: number)
	for index, piece in self.Pieces do
		local bone = frames[piece.Upper]
		local frame = bone * piece.Middle
		places[first + index - 1] = car * frame
		if not self.Ready then
			continue
		end
		local bend = (bone:Inverse() * frames[piece.Lower] * piece.Back).Rotation
		local opened = if piece.Opens then open else 0
		local told = piece.Told
		if
			(frame.Position - told.Position).Magnitude > 0.004
			or frame.XVector:Dot(told.XVector) < 0.9998
			or frame.YVector:Dot(told.YVector) < 0.9998
			or math.abs(sky - piece.Sky) > 0.03
		then
			piece.Told, piece.Sky = frame, sky
			local paint = piece.Paint
			paint:SetMaterialParameter("carAt", frame.Position)
			paint:SetMaterialParameter("carSide", frame.XVector)
			paint:SetMaterialParameter("carUp", frame.YVector)
			paint:SetMaterialParameter("gap", sky)
			paint:SetMaterialParameter("day", day)
		end
		-- These two move the cloth itself, so they are kept closer.
		if bend.XVector:Dot(piece.Bend.XVector) < 0.999998 or bend.YVector:Dot(piece.Bend.YVector) < 0.999998 then
			piece.Bend = bend
			piece.Bones[HALF].Transform = CFrame.identity:Lerp(bend, 0.5)
			piece.Bones[LOWER].Transform = bend
		end
		if math.abs(opened - piece.Open) > 0.004 then
			piece.Open = opened
			piece.Bones[KNUCKLES].Transform = CFrame.Angles(0, -0.8 * opened, 0)
			piece.Bones[OUTER].Transform = CFrame.Angles(0, -1.1 * opened, 0)
			piece.Bones[THUMB].Transform = CFrame.Angles(0, 0.7 * opened, 0)
		end
	end
end

return Worn
