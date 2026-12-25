--!strict
-- The ice queen: five skinned meshes on one skeleton, made in DemoAssets/queen, that breathe, look, blink and swing.
--
-- `Queen.new(parent, frame, scale)` stands her origin, the floor between her feet, on `frame`; she faces its +Z. The clip
-- "Sit" sits her on the ice throne whose own origin is that frame. The engine's bones hang flat from each mesh and are
-- posed in the model's metres, so a place in the world comes from `Frame`, which has the scale in it, not from a bone.

local Kit = require((script.Parent :: any).IceThroneKit.Kit)
local Manifest = require((script.Parent :: any).IceThroneKit.Manifest)
local Materials = require((script.Parent :: any).IceThroneKit.Materials)
local Clips = require(script.Clips)
local Sheer = require(script.Sheer)
local Skeleton = require(script.Skeleton)
local Springs = require(script.Springs)
local Strand = require(script.Strand)
local Wear = require(script.Wear)

export type Pose = { [number]: CFrame }
type Layer = { Clip: Clips.Clip, Time: number, Weight: number, Rate: number, Away: number }
type Hung = { Part: BasePart, Middle: CFrame, Slot: number, Offset: CFrame }
type Swinging = { Slot: number, Offset: CFrame, Parts: { { Part: BasePart, Middle: CFrame } }, At: Vector3, Was: Vector3, Length: number }

local ASSET = "queen/queen"

local slotOf: { [string]: number } = {}
local inverse: { CFrame } = {}
do
	local rest: { CFrame } = {}
	for index, joint in Skeleton.Joints do
		slotOf[joint.Name] = index
		rest[index] = if joint.Parent > 0 then rest[joint.Parent] * joint.Rest else joint.Rest
		inverse[index] = rest[index]:Inverse()
	end
end

local Queen = {}
Queen.__index = Queen

export type Queen = typeof(setmetatable(
	{} :: {
		Model: Model,
		Clip: string,
		_frame: CFrame,
		_scale: number,
		_parts: { { Part: BasePart, Middle: CFrame } },
		_worn: { { Slot: number, Bone: Bone } },
		_bones: { [string]: Bone },
		_frames: { CFrame },
		_layers: { Layer },
		_away: number,
		_chains: { Springs.Chain }?,
		_hung: { Hung },
		_swinging: { Swinging },
		_look: Vector3?,
		_gaze: Vector3,
		_eyes: Vector3,
		_clock: number,
		_blink: number,
		_nextBlink: number,
		_random: Random,
	},
	Queen
))

-- A slow wave between -1 and 1 that does not repeat for a long time.
local function Drift(clock: number, pace: number, seed: number): number
	return 0.6 * math.sin(clock * pace + seed) + 0.4 * math.sin(clock * pace * 1.618 + seed * 2.7)
end

-- The pose of a clip at a time, written over `into`.
local function Sample(clip: Clips.Clip, seconds: number, into: Pose)
	local keys = clip.Keys
	local count = #keys
	local time = if clip.Loops then seconds % clip.Length else math.min(seconds, clip.Length)
	for slot, track in clip.Joints do
		-- Hips lead, then the back, the arms and the fingers, so no two parts start together.
		local at = time - track.Delay
		if clip.Loops then
			at %= clip.Length
		end
		local values = track.Values
		if track.Every then
			local place = math.clamp(at / track.Every, 0, #values - 1)
			local before = math.min(math.floor(place), #values - 2)
			into[slot] = values[before + 1]:Lerp(values[before + 2], place - before)
			continue
		end
		local index = 1
		while index < count and keys[index + 1] <= at do
			index += 1
		end
		if index >= count or at <= keys[1] then
			into[slot] = if at <= keys[1] then values[1] else values[count]
		else
			local t = (at - keys[index]) / (keys[index + 1] - keys[index])
			into[slot] = values[index]:Lerp(values[index + 1], t * t * (3 - 2 * t))
		end
	end
end

local function Solve(pose: Pose, frames: { CFrame })
	for index, joint in Skeleton.Joints do
		local frame = if joint.Parent > 0 then frames[joint.Parent] * joint.Rest else joint.Rest
		local move = pose[index]
		frames[index] = if move then frame * move else frame
	end
end

function Queen.new(parent: Instance, frame: CFrame, scale: number?): Queen
	local size = scale or 1
	local model = Instance.new("Model")
	model.Name = "Queen"
	local parts: { { Part: BasePart, Middle: CFrame } } = {}
	local worn: { { Slot: number, Bone: Bone } } = {}
	local bones: { [string]: Bone } = {}
	for _, piece in Manifest[ASSET] do
		local part = Instance.new("SkinnedMeshPart")
		part.Name = piece.Material
		part.MeshId = piece.Mesh
		part.Size = piece.Size * size
		part.CFrame = frame * CFrame.new((piece.Middle :: Vector3) * size)
		part.Anchored = true
		part.CanCollide = false
		part.CanQuery = false
		part.CanTouch = false
		part.AutoLodEnabled = false
		Materials.Apply(part, piece.Material)
		if piece.Material == "Veil" then
			Sheer.Apply(part, size)
		elseif piece.Material == "Hair" then
			Strand.Apply(part, size)
		end
		part.Parent = model
		local own: { Bone } = {}
		for index, slot in Skeleton.Parts[piece.Material] do
			local bone = Instance.new("Bone")
			bone.Name = Skeleton.Joints[slot].Name
			bone.InverseBindCFrame = inverse[slot]
			bone.Parent = part
			own[index] = bone
			bones[bone.Name] = bones[bone.Name] or bone
			table.insert(worn, { Slot = slot, Bone = bone })
		end
		part:SetBones(own :: { any })
		table.insert(parts, { Part = part, Middle = CFrame.new((piece.Middle :: Vector3) * size) })
	end
	model.Parent = parent
	local self = setmetatable({
		Model = model,
		Clip = "Stand",
		_frame = frame,
		_scale = size,
		_parts = parts,
		_worn = worn,
		_bones = bones,
		_frames = {},
		_layers = {},
		_away = 0,
		_chains = nil :: { Springs.Chain }?,
		_hung = {},
		_swinging = {},
		_look = nil :: Vector3?,
		_gaze = Vector3.zero,
		_eyes = Vector3.zero,
		_clock = 0,
		_blink = 0,
		_nextBlink = 2,
		_random = Random.new(7),
	}, Queen) :: Queen
	for _, item in Wear.Fixed do
		if Kit.Has(item.Asset) then
			self:Attach(item.Asset, item.Bone, item.Offset)
		end
	end
	for _, item in Wear.Hanging do
		if Kit.Has(item.Asset) then
			self:_Swing(item.Asset, item.Bone, item.Offset, item.Length, item.Size)
		end
	end
	self:Play("Stand", 0)
	self:Step(0)
	return self
end

-- Fades to a clip over `fade` seconds; 0 jumps to it. "Rise" goes on into "Stand" by itself, where she stands clear of the throne.
-- From there "Sit" takes her back down in a clip of its own, 2.8 seconds long whatever the fade.
function Queen.Play(self: Queen, name: string, fade: number?)
	local clip = Clips.List[name]
	if clip == nil then
		error(`the queen has no clip named {name}`, 2)
	end
	local over = fade or 0.6
	if name == "Sit" and self._away ~= 0 and over > 0 then
		clip = Clips.List.Settle
		over = math.min(over, 0.35)
	end
	if name == "Sit" or name == "Rise" then
		self._away = 0
	end
	if over <= 0 then
		-- A jump, not a move: hair and train start where the new clip has them, or they would whip across to it.
		table.clear(self._layers)
		self._chains = nil
	end
	table.insert(self._layers, {
		Clip = clip,
		Time = 0,
		Weight = if #self._layers == 0 then 1 else 0,
		Rate = if over > 0 then 1 / over else math.huge,
		Away = self._away,
	})
	self.Clip = name
end

-- Moves her origin. A jump of more than a metre lets nothing trail behind.
function Queen.Move(self: Queen, frame: CFrame)
	local far = (frame.Position - self._frame.Position).Magnitude / self._scale
	self._frame = frame
	if far > 1 then
		self._chains = nil
	end
end

-- Where her head and eyes turn, a place in the world, or nil for straight ahead.
function Queen.Look(self: Queen, at: Vector3?)
	self._look = at
end

-- The first bone of that name on her meshes. It is posed at scale 1: use `Frame` for a place in the world.
function Queen.Bone(self: Queen, name: string): Bone
	return assert(self._bones[name], `no mesh of the queen follows a joint named {name}`)
end

-- A joint's frame in the world, scale in its place and none in its turn.
function Queen.Frame(self: Queen, name: string): CFrame
	local frame = self._frames[assert(slotOf[name], `the queen has no joint named {name}`)]
	return self._frame * CFrame.new(frame.Position * self._scale) * frame.Rotation
end

-- Hangs an asset of the pack from a joint; `offset` is in the joint's axes, metres at scale 1.
function Queen.Attach(self: Queen, asset: string, name: string, offset: CFrame): Model
	local model, parts = Kit.Place(asset, CFrame.identity, self.Model, { Scale = self._scale })
	local slot = assert(slotOf[name], `the queen has no joint named {name}`)
	for _, part in parts do
		table.insert(self._hung, { Part = part, Middle = part.CFrame, Slot = slot, Offset = offset })
	end
	return model
end

-- Takes off what `Attach` answered.
function Queen.Detach(self: Queen, model: Model)
	for index = #self._hung, 1, -1 do
		if self._hung[index].Part:IsDescendantOf(model) then
			table.remove(self._hung, index)
		end
	end
	model:Destroy()
end

-- Hangs an asset, `size` times as large as it was made, so that it swings like a pendulum `length` long.
function Queen._Swing(self: Queen, asset: string, name: string, offset: CFrame, length: number, size: number)
	local _, placed = Kit.Place(asset, CFrame.identity, self.Model, { Scale = self._scale * size })
	local parts: { { Part: BasePart, Middle: CFrame } } = {}
	for _, part in placed do
		table.insert(parts, { Part = part, Middle = part.CFrame })
	end
	table.insert(self._swinging, { Slot = slotOf[name], Offset = offset, Parts = parts, At = Vector3.zero, Was = Vector3.zero, Length = length })
end

-- Breath, small shifts of weight, the lids and the gaze, over what the clips say.
function Queen._Live(self: Queen, pose: Pose, seconds: number)
	local clock = self._clock
	local function Add(name: string, x: number, y: number, z: number)
		local slot = slotOf[name]
		local turn = CFrame.Angles(math.rad(x), math.rad(y), math.rad(z))
		pose[slot] = if pose[slot] then pose[slot] * turn else turn
	end
	local breath = math.sin(clock * 1.35)
	Add("Spine", -0.35 * breath, 0.5 * Drift(clock, 0.21, 1), 0.4 * Drift(clock, 0.17, 4))
	Add("Chest", -0.95 * breath, 0, 0)
	Add("LeftShoulder", 0, 0, 0.9 * breath)
	Add("RightShoulder", 0, 0, -0.9 * breath)
	Add("LeftUpperArm", 0.7 * Drift(clock, 0.5, 2), 0, -0.5 * breath)
	Add("RightUpperArm", 0.7 * Drift(clock, 0.47, 5), 0, 0.5 * breath)
	for index, finger in { "Index1", "Middle1", "Ring1", "Little1" } do
		Add("Left" .. finger, 1.8 * Drift(clock, 0.6, index), 0, 0)
		Add("Right" .. finger, 1.8 * Drift(clock, 0.55, index + 3), 0, 0)
	end

	-- The neck goes a third of the way and the head another third; the eyes do the rest and get there first.
	local wanted = Vector3.zero
	if self._look then
		local head = self._frames[slotOf.Head]
		local chest = self._frames[slotOf.Chest]
		if head and chest then
			local eye = head:PointToWorldSpace(Vector3.new(0, 0.1, 0.07))
			local target = self._frame:PointToObjectSpace(self._look) / self._scale
			local away = chest:VectorToObjectSpace(target - eye)
			wanted = Vector3.new(
				math.clamp(-math.deg(math.atan2(away.Y, math.sqrt(away.X ^ 2 + away.Z ^ 2))), -28, 28),
				math.clamp(math.deg(math.atan2(away.X, away.Z)), -62, 62),
				0
			)
		end
	end
	self._gaze = self._gaze:Lerp(wanted, 1 - math.exp(-2.6 * seconds))
	self._eyes = self._eyes:Lerp(wanted, 1 - math.exp(-11 * seconds))
	local gaze = self._gaze
	Add("Neck", gaze.X * 0.3 + 0.5 * Drift(clock, 0.31, 3), gaze.Y * 0.36 + 0.8 * Drift(clock, 0.23, 6), 0)
	Add("Head", gaze.X * 0.42 + 0.6 * Drift(clock, 0.37, 8), gaze.Y * 0.44 + 0.7 * Drift(clock, 0.29, 9), gaze.Y * 0.05)
	-- Eyes jump a little now and then, as living ones do.
	local dart = math.floor(clock * 0.9)
	local left = Vector3.new(
		math.clamp(self._eyes.X - gaze.X * 0.72 + 1.2 * math.sin(dart * 12.9), -16, 16),
		math.clamp(self._eyes.Y - gaze.Y * 0.8 + 1.8 * math.sin(dart * 7.3), -24, 24),
		0
	)
	Add("EyeLeft", left.X, left.Y, 0)
	Add("EyeRight", left.X, left.Y, 0)

	if clock >= self._nextBlink then
		self._blink = clock
		self._nextBlink = clock + self._random:NextNumber(2.4, 6.5)
	end
	local since = clock - self._blink
	local shut = if since < 0.08 then since / 0.08 elseif since < 0.13 then 1 elseif since < 0.33 then 1 - (since - 0.13) / 0.2 else 0
	shut = shut * shut * (3 - 2 * shut)
	for _, side in { "Left", "Right" } do
		-- The lids ride on the eye: they follow its height, and a blink closes what the clip left open.
		local upper = slotOf["LidUpper" .. side]
		local sheet = pose[upper]
		local open = if sheet then math.deg((sheet:ToEulerAnglesXYZ())) else 0
		pose[upper] = CFrame.Angles(math.rad((open + left.X * 0.55) * (1 - shut) + Clips.LidShut * shut), 0, 0)
		Add("LidLower" .. side, left.X * 0.2 - 3 * shut, 0, 0)
	end
end

-- Goes on by `seconds`: clips, breath, gaze, everything that hangs, then the bones. Call it once a frame.
function Queen.Step(self: Queen, seconds: number)
	self._clock += seconds
	local pose: Pose = {}
	local layers = self._layers
	for index, layer in layers do
		layer.Time += seconds
		layer.Weight = math.min(layer.Weight + seconds * layer.Rate, 1)
		local own: Pose = {}
		Sample(layer.Clip, layer.Time, own)
		if layer.Away ~= 0 then
			own[1] = CFrame.new(0, 0, layer.Away) * (own[1] or CFrame.identity)
		end
		if index == 1 then
			pose = own
		else
			local share = layer.Weight * layer.Weight * (3 - 2 * layer.Weight)
			for slot in pose do
				own[slot] = own[slot] or CFrame.identity
			end
			for slot, value in own do
				pose[slot] = (pose[slot] or CFrame.identity):Lerp(value, share)
			end
		end
	end
	-- A clip under one that has come in fully is done.
	for index = #layers, 2, -1 do
		if layers[index].Weight >= 1 then
			for _ = 1, index - 1 do
				table.remove(layers, 1)
			end
			break
		end
	end
	local top = layers[#layers]
	if top.Clip.Next and top.Time >= top.Clip.Length then
		self._away = top.Away + top.Clip.Travel
		self:Play(top.Clip.Next, 0.5)
	end

	self:_Live(pose, seconds)
	local frames = self._frames
	Solve(pose, frames)
	local place = self._frame
	local origin = CFrame.new(place.Position / self._scale) * place.Rotation
	local chains = self._chains or Springs.Hang(frames, origin)
	self._chains = chains
	local clock = self._clock
	local breeze = place:VectorToWorldSpace(Vector3.new(Drift(clock, 0.7, 1), 0.25 * Drift(clock, 0.9, 3), Drift(clock, 0.55, 5)))
	if seconds > 0 then
		Springs.Step(chains, frames, origin, seconds, breeze * 0.35)
	end

	for _, wear in self._worn do
		wear.Bone.Transform = frames[wear.Slot]
	end
	for _, entry in self._parts do
		entry.Part.CFrame = place * entry.Middle
	end
	local scale = self._scale
	local function World(slot: number, offset: CFrame): CFrame
		local frame = frames[slot] * offset
		return place * CFrame.new(frame.Position * scale) * frame.Rotation
	end
	for _, hung in self._hung do
		hung.Part.CFrame = World(hung.Slot, hung.Offset) * hung.Middle
	end
	for _, charm in self._swinging do
		self:_Hang(charm, World(charm.Slot, charm.Offset), seconds)
	end
end

-- One charm on its thread: a point that falls, held at its length from where it is tied.
function Queen._Hang(self: Queen, charm: Swinging, tied: CFrame, seconds: number)
	local length = charm.Length * self._scale
	local top = tied.Position
	if (charm.At - top).Magnitude > length * 4 then
		charm.At = top - Vector3.new(0, length, 0)
		charm.Was = charm.At
	end
	local steps = math.clamp(math.round(seconds * 60), 0, 4)
	for _ = 1, steps do
		local now = charm.At
		local fresh = now + (now - charm.Was) * 0.965 - Vector3.new(0, 9.8 * self._scale / 3600, 0)
		charm.Was = now
		charm.At = top + (fresh - top).Unit * length
	end
	local down = (charm.At - top).Unit
	-- It hangs plumb and shows its face, however the arm it is tied to turns.
	local frame = CFrame.new(top) * CFrame.fromRotationBetweenVectors(-Vector3.yAxis, down) * self._frame.Rotation
	for _, piece in charm.Parts do
		piece.Part.CFrame = frame * piece.Middle
	end
end

return Queen
