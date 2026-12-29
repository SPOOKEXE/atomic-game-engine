--!strict
-- Tuft: a small round creature in a long white coat, and everything Tuft can do.
--
--     local tuft = Critter.new(workspace)
--     tuft.Pose("Run", seconds, feetFrame)
--
-- `Pose` is a function of its arguments and of the last `Face`, `Look`, `Blink` and `Wear`: the same call
-- draws the same Tuft, whatever came before. `feetFrame` is the ground between the feet, looking
-- the way Tuft faces. Lengths are metres.

local Clips = require(script.Clips)
local Fur = require(script.Fur)
local Rig = require(script.Rig)
local Rigging = require(script.Rigging)
local Shaders = require(script.Shaders)
local Shape = require(script.Shape)
local Skin = require(script.Skin)
local Wear = require(script.Wear)

local Critter = {}

-- Clip names to length, ground speed and when the feet leave and land. See `Clips.Clip`.
Critter.Clips = Clips.All

-- Metres that one second of a clip goes, for the clips that keep step with the ground.
Critter.Paces = {} :: { [string]: number }
for name, clip in Clips.All do
	if clip.Speed > 0 then
		Critter.Paces[name] = clip.Speed
	end
end

export type Tuft = {
	Model: Model,
	-- Draws a clip at a moment, standing on `feet`.
	Pose: (clip: string, seconds: number, feet: CFrame) -> (),
	-- Draws a moment between two clips: all of the first at 0 and all of the second at 1.
	Blend: (from: string, fromSeconds: number, to: string, toSeconds: number, weight: number, feet: CFrame) -> (),
	-- Neutral, Happy, Joy, Surprise, Sleepy, Focus, Sad. `amount` is 0 to 1.
	Face: (expression: string, amount: number) -> (),
	-- Turns head and eyes to a point of the world, or lets the clip lead again.
	Look: (at: Vector3?) -> (),
	-- For a film that says itself when Tuft blinks, away from its cuts: how many seconds the next poses are
	-- from the middle of the nearest blink. With nil Tuft blinks by the clip's clock again.
	Blink: (from: number?) -> (),
	-- Backpack or Glider. Tuft stands in the glider's basket, whose floor is at the feet.
	Wear: (item: string, on: boolean) -> (),
	-- The vertical field of view Tuft is seen through, in degrees. It only decides how near a coat of
	-- fewer hairs is good enough.
	Lens: (degrees: number) -> (),
	-- Where a joint was drawn by the last `Pose`, in the world, for a thing held in a hand.
	Joint: (name: string) -> CFrame,
}

local FACES: { [string]: Rigging.Face } = {
	Neutral = { Smile = 0.4, Open = 0, Lids = 0.2, Cheeks = 0, Brows = 0, BrowTilt = 0 },
	Happy = { Smile = 1, Open = 0, Lids = 0.2, Cheeks = 0.6, Brows = 0.35, BrowTilt = 0.15 },
	Joy = { Smile = 1.15, Open = 0.85, Lids = 0.2, Cheeks = 1, Brows = 0.8, BrowTilt = 0.2 },
	Surprise = { Smile = 0, Open = 0.7, Lids = -0.2, Cheeks = 0, Brows = 1, BrowTilt = 0.1 },
	Sleepy = { Smile = 0.35, Open = 0, Lids = 0.62, Cheeks = 0.1, Brows = -0.3, BrowTilt = 0.2 },
	Focus = { Smile = 0.1, Open = 0, Lids = 0.3, Cheeks = 0.3, Brows = -0.6, BrowTilt = -0.7 },
	Sad = { Smile = -0.6, Open = 0, Lids = 0.3, Cheeks = 0, Brows = 0.3, BrowTilt = 1 },
}

-- How shut the eyes are so many seconds from the middle of a blink, 0 to 1. A blink takes 0.13 seconds.
local function BlinkAt(from: number): number
	return math.clamp((1 - math.abs(from) / 0.065) * 1.4, 0, 1)
end

-- The blinks of a Tuft whom nobody tells when: one, a wait and two quick ones, from the clip's clock.
local function OwnBlink(seconds: number): number
	local round = seconds % 4.3
	local shut = 0
	for _, at in { 1.55, 3.6, 3.86 } do
		shut = math.max(shut, BlinkAt(round - at))
	end
	return shut
end

-- Hairs on a square metre of the finest coat, in locks, and the share of them in each coat for further
-- away. A coat takes over at `From` metres under a lens of 70 degrees, and further away under a longer
-- one. By then the wider hairs of a thinner coat are two pixels across, as close hairs are.
local DENSITY = 4600
-- The lens until `Lens` says another: long, so an untold Tuft has too many hairs and not too few.
local LENS = 35
local COATS = { { Share = 0.32, From = 2.4 }, { Share = 0.1, From = 6 }, { Share = 0.035, From = 15 } }

type Meshes = { Hide: EditableMesh, Fur: { EditableMesh }, Backpack: EditableMesh, Glider: EditableMesh }

local function Make(): Meshes
	local home = Instance.new("Folder")
	home.Name = "TuftMeshes"
	home.Parent = game:GetService("ReplicatedStorage")
	local shape = Shape.Build()
	local bare = table.clone(shape.Bare)
	for _, patch in Shape.Mouth() do
		table.insert(bare, patch)
	end
	local shares = { 1 }
	for _, coat in COATS do
		table.insert(shares, coat.Share)
	end
	local fur: { EditableMesh } = {}
	-- Each coat goes off when it is grown. Together they are too much for the frame that takes them in.
	Fur.Grow(shape.Coats, DENSITY, shares, function(raw)
		table.insert(fur, Skin.MeshOf(`TuftFur{#fur + 1}`, raw, home))
	end)
	local result: Meshes = {
		Hide = Skin.MeshOf("TuftHide", Skin.Pack(bare), home),
		Fur = fur,
		Backpack = Skin.MeshOf("TuftBackpack", Skin.Pack(Wear.Backpack()), home),
		Glider = Skin.MeshOf("TuftGlider", Skin.Pack(Wear.Glider(), Wear.GliderSlots, Wear.GLIDER_HALF), home),
	}
	Skin.Settle()
	return result
end

local made: Meshes?
local making = false

-- The meshes are the same for every Tuft, so they are made once. It waits for the engine to take them,
-- and whoever asks meanwhile waits for the same ones.
local function MeshesOf(): Meshes
	while making do
		task.wait()
	end
	if made ~= nil then
		return made
	end
	making = true
	local ran, result = pcall(Make)
	making = false
	if not ran then
		error(result, 0)
	end
	made = result
	return result
end

-- Makes ahead of time what every Tuft shares, and waits until it is there.
function Critter.Prepare()
	MeshesOf()
end

function Critter.new(parent: Instance): Tuft
	Shaders.Install()
	local meshes = MeshesOf()
	local model = Instance.new("Model")
	model.Name = "Tuft"
	local hide = Skin.Part("Hide", meshes.Hide, "TuftHide", model)
	local fur = Skin.Part("Fur", meshes.Fur[1], "TuftFur", model)
	fur.CustomLodLevels = 4
	-- Only the distances choose. The part's box is far bigger than Tuft, so its size on the screen would
	-- say little.
	fur.CustomLodTargetQuadArea = 0.0001
	for index, coat in COATS do
		(fur :: any)[`CustomLod{index}MeshId`] = meshes.Fur[index + 1].ContentId
	end
	-- The engine compares plain metres with a perspective camera, so a zoom has to move the distances.
	local lens = 0
	local function Lens(degrees: number)
		if math.abs(degrees - lens) < 0.2 then
			return
		end
		lens = degrees
		local zoom = math.tan(math.rad(35)) / math.tan(math.rad(math.clamp(degrees, 1, 170) / 2))
		for index, coat in COATS do
			(fur :: any)[`Lod{index}Distance`] = coat.From * zoom
		end
	end
	Lens(LENS)
	-- The body casts for the hairs, or each hair would stand in the shadow of the ones around it.
	fur.CastShadow = false
	local pack = Skin.Part("Backpack", meshes.Backpack, "TuftGear", model)
	local glider = Skin.Part("Glider", meshes.Glider, "TuftGear", model, Wear.GLIDER_HALF)
	-- The cloth lets the sun through, and a shadow map cannot say so: Tuft would fly in the dark.
	glider.CastShadow = false
	pack.Visible = false
	glider.Visible = false
	model.Parent = parent
	local wearers = {
		{ Part = hide, Bones = Rig.Bind(hide) },
		{ Part = pack, Bones = Rig.Bind(pack) },
	}
	local coat = Rig.Bind(fur, Rig.CoatJoints)
	local wing = Rig.Bind(glider, Wear.GliderJoints)

	local frames: { CFrame } = {}
	local face = table.clone(FACES.Neutral)
	local target: Vector3? = nil
	local blink: number? = nil
	local worn: { [string]: boolean } = {}
	local stood = CFrame.identity
	local scale = Vector3.one

	local function Draw(sheet: Clips.Sheet, trail: Rigging.Trail, seconds: number, feet: CFrame)
		local squash = (sheet.squash or 0) * (1 - (sheet.swims or 0))
		scale = Vector3.new(1 + 0.5 * squash, 1 - squash, 1 + 0.5 * squash)
		local shown = table.clone(face)
		shown.Lids = math.max(shown.Lids, if blink ~= nil then BlinkAt(blink) else OwnBlink(seconds))
		local laugh = sheet.laugh or 0
		shown.Open = math.max(shown.Open, 0.9 * laugh)
		shown.Smile = math.max(shown.Smile, 1.15 * laugh)

		-- The head goes most of the way and the eyes do the rest.
		local gaze: Rigging.Gaze = { Turn = 0, Nod = 0, Weight = 0 }
		local look = Vector3.new(-(sheet.turn or 0) * 0.006, 0, 0)
		if target ~= nil then
			Rigging.Draw(sheet, trail, shown, gaze, seconds, frames)
			local chest, head = frames[Rig.Slots.Chest + 1], frames[Rig.Slots.Head + 1]
			local eyes = head:PointToWorldSpace(Vector3.new(0, 0.645, -0.15) - Rig.Joints[Rig.Slots.Head + 1].At)
			local away = chest:VectorToObjectSpace(feet:PointToObjectSpace(target) - eyes)
			local turn = math.deg(math.atan2(-away.X, -away.Z))
			local nod = -math.deg(math.atan2(away.Y, math.sqrt(away.X ^ 2 + away.Z ^ 2)))
			gaze = { Turn = math.clamp(turn * 0.8, -68, 68), Nod = math.clamp(nod * 0.8, -40, 40), Weight = 1 }
			look = Vector3.new(-math.clamp(turn - gaze.Turn, -24, 24) / 57, -math.clamp(nod - gaze.Nod, -18, 18) / 57, 0)
		end
		Rigging.Draw(sheet, trail, shown, gaze, seconds, frames)

		for _, wearer in wearers do
			Rig.Wear(wearer.Bones, frames)
			wearer.Part.Size = scale * Skin.HALF * 2
			wearer.Part.CFrame = feet
		end
		if worn.Glider then
			Rig.Wear(wing, Wear.PoseGlider(seconds))
			glider.CFrame = feet
			glider:SetMaterialParameter("clock", seconds)
		end
		hide:SetMaterialParameter("look", Vector3.new(look.X, look.Y, 1))
		hide:SetMaterialParameter("lids", Rigging.LidsOf(shown))
		hide:SetMaterialParameter("shut", Shape.Smooth(0.3, 0.7, shown.Lids))
		local wind = sheet.wind or 0
		local floats = sheet.floats or 0
		-- Water moves hair a third of a round a second, and slower than air does.
		local clock = if floats > 0.5 then seconds * 0.75 else seconds * (if wind > 0.5 then 2 else 1)
		local breeze = 0.0025 + 0.004 * wind + 0.013 * floats
		local drag = Vector3.new(0, math.clamp(-trail.Near * 0.011, -0.02, 0.024) + 0.008 * floats, 0.014 * wind)
		Rig.WearCoat(coat, frames, function(phase)
			return drag
				+ breeze * Vector3.new(math.sin(clock * 2.6 + phase), 0.3 * math.sin(clock * 3.7 + phase), math.cos(clock * 2.1 + phase))
		end)
		fur.Size = scale * Skin.HALF * 2
		fur.CFrame = feet
		fur:SetMaterialParameter("worn", if worn.Backpack then 1 else 0)
		stood = feet
	end

	local tuft: Tuft = {
		Model = model,
		Pose = function(clip, seconds, feet)
			Draw(Clips.Sheet(clip, seconds), Rigging.TrailOf(clip, seconds), seconds, feet)
		end,
		Blend = function(from, fromSeconds, to, toSeconds, weight, feet)
			Draw(
				Clips.Blend(Clips.Sheet(from, fromSeconds), Clips.Sheet(to, toSeconds), weight),
				Rigging.MixTrails(Rigging.TrailOf(from, fromSeconds), Rigging.TrailOf(to, toSeconds), weight),
				if weight < 0.5 then fromSeconds else toSeconds,
				feet
			)
		end,
		Face = function(expression, amount)
			local wanted = FACES[expression]
			if wanted == nil then
				error(`Tuft has no face named {expression}`, 2)
			end
			local rest = FACES.Neutral
			local function Between(from: number, to: number): number
				return from + (to - from) * math.clamp(amount, 0, 1)
			end
			face = {
				Smile = Between(rest.Smile, wanted.Smile),
				Open = Between(rest.Open, wanted.Open),
				Lids = Between(rest.Lids, wanted.Lids),
				Cheeks = Between(rest.Cheeks, wanted.Cheeks),
				Brows = Between(rest.Brows, wanted.Brows),
				BrowTilt = Between(rest.BrowTilt, wanted.BrowTilt),
			}
		end,
		Look = function(at)
			target = at
		end,
		Blink = function(from)
			blink = from
		end,
		Wear = function(item, on)
			if item ~= "Backpack" and item ~= "Glider" then
				error(`Tuft wears no {item}`, 2)
			end
			worn[item] = on
			local part = if item == "Backpack" then pack else glider
			part.Visible = on
		end,
		Lens = Lens,
		Joint = function(name)
			local slot = Rig.Slots[name]
			if slot == nil then
				error(`Tuft has no joint named {name}`, 2)
			end
			local frame = frames[slot + 1]
			return stood * CFrame.new(frame.Position * scale) * frame.Rotation
		end,
	}
	tuft.Pose("Idle", 0, CFrame.identity)
	return tuft
end

return Critter
