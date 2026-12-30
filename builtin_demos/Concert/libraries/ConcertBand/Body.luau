--!native
--!strict
-- One person of the band: the skinned pieces, and a skeleton that is posed anew for every second. All joints stand
-- unturned at rest, feet at the origin and face to +Z, so the left hand is towards +X.

local Mesh = require(script.Parent.Parent.ConcertKit.Mesh)
local People = require(script.Parent.People)

local Body = {}
Body.__index = Body

export type Limb = { Top: number, Middle: number, End: number, Upper: number, Lower: number, Bend: CFrame, Fore: CFrame }
export type Body = typeof(setmetatable(
	{} :: {
		Model: Model,
		-- Where each joint is, in the space of the body, once `Solve` has run.
		Frames: { CFrame },
		-- How each joint is turned against its parent.
		Turns: { CFrame },
		Rest: { Vector3 },
		-- Where the feet's zero is in the world.
		Place: CFrame,
		-- Moves the hips.
		Hips: Vector3,
		Pieces: { [string]: SkinnedMeshPart },
		_offsets: { CFrame },
		_bones: { { Slot: number, Bone: Bone } },
		_parts: { SkinnedMeshPart },
		_middle: CFrame,
		_limbs: { [string]: Limb },
		_hands: { [string]: CFrame },
		_curls: { [string]: { { Slot: number, Axis: Vector3, Share: number } } },
	},
	Body
))

local SLOT: { [string]: number } = {}
for index, name in People.Names do
	SLOT[name] = index
end
Body.Slot = SLOT

-- A frame whose X is `along` and whose Y leans to `up`.
local function basis(along: Vector3, up: Vector3): CFrame
	local x = along.Unit
	local z = x:Cross(up).Unit
	return CFrame.fromMatrix(Vector3.zero, x, z:Cross(x), z)
end
Body.Basis = basis

function Body.new(who: string, dress: (piece: string, part: SkinnedMeshPart) -> (), parent: Instance): Body
	local person = (People.List :: any)[who]
	local rest: { Vector3 } = person.Rest
	local model = Instance.new("Model")
	model.Name = who
	local size = People.High - People.Low
	local bones, parts, pieces = {}, {}, {}
	for _, piece in person.Pieces do
		local part = Instance.new("SkinnedMeshPart")
		part.Name = piece.Name
		part.MeshId = `demoassets/Concert/mesh/people/{who}-{piece.Name}.amesh`
		part.Size = size
		part.Anchored = true
		part.CanCollide = false
		part.CanTouch = false
		part.CanQuery = false
		part.AutoLodEnabled = false
		part.Color = Color3.new(1, 1, 1)
		dress(piece.Name, part)
		part.Parent = model
		local own: { Bone } = {}
		for index, name in piece.Joints do
			local slot = SLOT[name]
			local bone = Instance.new("Bone")
			bone.Name = name
			bone.InverseBindCFrame = CFrame.new(-rest[slot])
			bone.Parent = part
			own[index] = bone
			table.insert(bones, { Slot = slot, Bone = bone })
		end
		part:SetBones(own :: { any })
		table.insert(parts, part)
		pieces[piece.Name] = part
	end
	model.Parent = parent

	local offsets, turns = {}, {}
	for index, place in rest do
		local before = People.Parents[index]
		offsets[index] = CFrame.new(if before > 0 then place - rest[before] else place)
		turns[index] = CFrame.identity
	end
	local limbs = {}
	for name, joints in ({
		ArmL = { "upperarm_l", "lowerarm_l", "hand_l" },
		ArmR = { "upperarm_r", "lowerarm_r", "hand_r" },
		LegL = { "thigh_l", "calf_l", "foot_l" },
		LegR = { "thigh_r", "calf_r", "foot_r" },
	} :: { [string]: { string } }) do
		local a, b, c = SLOT[joints[1]], SLOT[joints[2]], SLOT[joints[3]]
		local upper, lower = rest[b] - rest[a], rest[c] - rest[b]
		-- Which way the elbow or the knee points at rest.
		local pole = rest[b] - (rest[a] + rest[c]) / 2
		limbs[name] = {
			Top = a,
			Middle = b,
			End = c,
			Upper = upper.Magnitude,
			Lower = lower.Magnitude,
			Bend = basis(upper, pole):Inverse(),
			Fore = basis(lower, pole):Inverse(),
		}
	end
	local hands, curls = {}, {}
	for _, side in { "l", "r" } do
		local hand = rest[SLOT[`hand_{side}`]]
		local along = rest[SLOT[`middle_01_{side}`]] - hand
		local across = rest[SLOT[`pinky_01_{side}`]] - rest[SLOT[`index_01_{side}`]]
		-- Out of the palm.
		local palm = if side == "l" then across:Cross(along).Unit else along:Cross(across).Unit
		hands[side] = basis(along, palm):Inverse()
		local list = {}
		for _, finger in { "index", "middle", "ring", "pinky" } do
			for joint = 1, 3 do
				table.insert(list, { Slot = SLOT[`{finger}_0{joint}_{side}`], Axis = along:Cross(palm).Unit, Share = if joint == 2 then 1.15 else 0.9 })
			end
		end
		curls[side] = list
	end
	return setmetatable({
		Model = model,
		Frames = table.clone(turns),
		Turns = turns,
		Rest = rest,
		Place = CFrame.identity,
		Hips = Vector3.zero,
		Pieces = pieces,
		_offsets = offsets,
		_bones = bones,
		_parts = parts,
		_middle = CFrame.new((People.High + People.Low) / 2),
		_limbs = limbs,
		_hands = hands,
		_curls = curls,
	}, Body)
end

function Body.Turn(self: Body, name: string, turn: CFrame)
	self.Turns[SLOT[name]] = turn
end

-- Closes the fingers by an angle a joint, 0 for a flat hand and 1.4 for a fist.
function Body.Curl(self: Body, side: string, angle: number, first: number?)
	for index, joint in self._curls[side] do
		local amount = if first and index <= 3 then first else angle
		self.Turns[joint.Slot] = CFrame.fromAxisAngle(joint.Axis, amount * joint.Share)
	end
end

-- Works out where every joint is from the turns, from joint `from` on.
function Body.Solve(self: Body, from: number?)
	local frames, turns, offsets, parents = self.Frames, self.Turns, self._offsets, People.Parents
	for index = from or 1, #offsets do
		local before = parents[index]
		if before > 0 then
			frames[index] = frames[before] * offsets[index] * turns[index]
		else
			frames[index] = CFrame.new(self.Hips) * offsets[index] * turns[index]
		end
	end
end

-- Puts the end of an arm or a leg at a place in the space of the body, elbow or knee towards `pole`. `hand` turns the end:
-- its X is the way of the fingers and its Y comes out of the palm. Run it after `Solve`.
function Body.Reach(self: Body, name: string, target: Vector3, pole: Vector3, hand: CFrame?)
	local limb = self._limbs[name]
	local frames = self.Frames
	local top = frames[limb.Top].Position
	local way = target - top
	local far = math.clamp(way.Magnitude, math.abs(limb.Upper - limb.Lower) + 0.02, (limb.Upper + limb.Lower) * 0.999)
	local along = way.Unit
	local out = pole - along * pole:Dot(along)
	out = if out.Magnitude > 1e-4 then out.Unit else Vector3.zAxis
	local cosine = (limb.Upper ^ 2 + far ^ 2 - limb.Lower ^ 2) / (2 * limb.Upper * far)
	local lift = math.sqrt(math.max(0, 1 - cosine * cosine)) * limb.Upper
	local middle = top + along * cosine * limb.Upper + out * lift
	local last = top + along * far
	local bend = middle - (top + last) / 2
	if bend.Magnitude < 1e-4 then
		bend = out
	end
	frames[limb.Top] = CFrame.new(top) * basis(middle - top, bend) * limb.Bend
	frames[limb.Middle] = CFrame.new(middle) * basis(last - middle, bend) * limb.Fore
	local side = string.lower(string.sub(name, 4, 4))
	if hand then
		frames[limb.End] = CFrame.new(last) * hand * self._hands[side]
	else
		frames[limb.End] = CFrame.new(last) * frames[limb.Middle].Rotation
	end
	-- What hangs on the end comes along.
	local parents, turns, offsets = People.Parents, self.Turns, self._offsets
	for index = limb.End + 1, #offsets do
		if parents[index] < limb.End then
			break
		end
		frames[index] = frames[parents[index]] * offsets[index] * turns[index]
	end
end

-- A foot flat on the floor, turned out by an angle, its heel raised by another.
function Body.Foot(self: Body, side: string, at: Vector3, out: number, heel: number?)
	local slot = SLOT[`foot_{side}`]
	local ankle = at + Vector3.yAxis * self.Rest[slot].Y
	self:Reach(if side == "l" then "LegL" else "LegR", ankle, Vector3.new(if side == "l" then 0.25 else -0.25, 0, 1))
	self.Frames[slot] = CFrame.new(self.Frames[slot].Position) * CFrame.Angles(0, if side == "l" then out else -out, 0) * CFrame.Angles(heel or 0, 0, 0)
	self.Frames[slot + 1] = self.Frames[slot] * self._offsets[slot + 1]
end

-- Hands the pose to the engine.
function Body.Show(self: Body)
	local frames = self.Frames
	for _, worn in self._bones do
		worn.Bone.Transform = frames[worn.Slot]
	end
	local at = self.Place * self._middle
	for _, part in self._parts do
		part.CFrame = at
	end
end

-- Where a joint is in the world.
function Body.At(self: Body, name: string): CFrame
	return self.Place * self.Frames[SLOT[name]]
end

function Body.Free(self: Body)
	self.Model:Destroy()
end

Body.Chance = Mesh.Chance

return Body
