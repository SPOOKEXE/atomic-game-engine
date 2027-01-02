--!strict
-- Plays the shots: which one, how far in, and all that follows from those two numbers.
--
-- **One clock.** A shot and its seconds say where the camera, the astronaut and the moving
-- things are, so any frame can be made again. `Hold` stops that clock and nothing else.
--
-- **One picture is one moment.** `Step` is called in the render step, where the engine draws
-- a thing where a script has put it and not on its way from the last tick. Set, astronaut,
-- light and view are all placed there together, so a cut is whole in one picture too.
--
-- **What a shot shows may come later.** `Stand` tells that a set is built, `Add` brings what only
-- some of its shots show, and `Release` says that this is ready. A cut into a shot that misses
-- something of its own is made as soon as that is there, and `Waits` is true until then.
--
-- The view is in `View`, for whoever has the camera.
local CollectionService = game:GetService("CollectionService")
local CameraPath = require(script.Parent.CameraPath)
local Looks = require(script.Parent.Looks)
local Types = require(script.Parent.Types)

-- Where the astronaut is kept in a shot without one.
local AWAY = CFrame.new(0, -900, 9000)

-- `Root` is nil until the set stands.
export type Set = { Module: Types.SetModule, Origin: CFrame, Root: Instance? }

type Scene = { Shot: Types.Shot, Set: Set }

local Director = {}
Director.__index = Director

-- What a set off screen must not have: lamps, which take the places of those on screen,
-- volumes of haze, which the card walks through wherever they are, and shadows, which are
-- drawn even of what a camera leaves out by a tag.
type Power = {
	-- Every lamp and volume, and whether the set itself has it on.
	Lamps: { [Light | Volume]: boolean },
	Casters: { BasePart },
}

local function powerOf(root: Instance): Power
	local power: Power = { Lamps = {}, Casters = {} }
	for _, instance in root:GetDescendants() do
		if instance:IsA("Light") then
			power.Lamps[instance :: Light] = (instance :: Light).Enabled
		elseif instance:IsA("FogVolume") then
			power.Lamps[instance :: FogVolume] = (instance :: FogVolume).Enabled
		elseif instance:IsA("BasePart") and (instance :: BasePart).CastShadow then
			table.insert(power.Casters, instance :: BasePart)
		end
	end
	return power
end

-- Lights a set as it had itself last, or darkens it and keeps in mind how it was. A set
-- switches its own lamps in `Step`, so nobody else may decide which of them are on.
local function lamps(power: Power, on: boolean)
	for lamp, was in power.Lamps do
		if on then
			lamp.Enabled = was
		else
			power.Lamps[lamp] = lamp.Enabled
			lamp.Enabled = false
		end
	end
end

local function shadows(power: Power, on: boolean)
	for _, part in power.Casters do
		part.CastShadow = on
	end
end

-- @param sets The sets, each to be told to `Stand` when it is built.
-- @param space What is outside.
function Director.new(sets: { Set }, space: Types.SpaceModule)
	local scenes: { Scene } = {}
	local tags: { string } = {}
	for _, set in sets do
		for _, shot in set.Module.Shots do
			table.insert(scenes, { Shot = shot, Set = set })
		end
		table.insert(tags, "Derelict" .. set.Module.Name)
	end
	table.sort(scenes, function(a: Scene, b: Scene)
		return a.Shot.Id < b.Shot.Id
	end)
	local self = setmetatable({
		Scenes = scenes,
		Sets = sets,
		Powers = {} :: { [Set]: Power },
		-- How many pieces a shot still waits for, by its number, and the clips it cannot be shown with
		-- yet.
		Owed = {} :: { [number]: number },
		Unfinished = {} :: { [string]: boolean },
		Tags = tags,
		Space = space,
		-- Who plays in it, to be set before the first cut.
		Figure = (nil :: any) :: Types.Figure,
		-- What it has in hand.
		Held = {} :: { [string]: BasePart },
		Index = 0,
		Seconds = 0,
		Hold = false,
		View = {
			Cut = 0,
			Frame = CFrame.identity,
			Fov = 50,
			Near = 0.1,
			Far = 1000,
			Hide = "",
			Shot = 0,
			Seconds = 0,
			Held = false,
		} :: Types.View,
		-- Whether the shot starts over at its end in place of the next one.
		Loop = false,
		Lit = nil :: Set?,
		-- The cut that waits for what it shows.
		Next = nil :: { Index: number, Seconds: number }?,
	}, Director)
	return self
end

export type Director = typeof(Director.new({}, (nil :: any) :: Types.SpaceModule))

-- Cameras leave the other sets out by this tag.
local function mark(instance: Instance, set: Set)
	if instance:IsA("BasePart") then
		CollectionService:AddTag(instance, "Derelict" .. set.Module.Name)
	end
end

-- Takes in a set that is built, dark and unseen until a shot is in it. Call it before `root`
-- comes into the world. Its shots wait from then on for what is in `Later`.
--
-- @param module What the set is after all, when a grey one stands in for it.
function Director.Stand(self: Director, set: Set, root: Instance, module: Types.SetModule)
	for _, scene in self.Scenes do
		if scene.Set == set then
			for _, shot in module.Shots do
				if shot.Id == scene.Shot.Id then
					scene.Shot = shot
				end
			end
		end
	end
	set.Module, set.Root = module, root
	local power = powerOf(root)
	lamps(power, false)
	shadows(power, false)
	self.Powers[set] = power
	for _, later in module.Later or {} do
		for _, id in later.Shots do
			self.Owed[id] = (self.Owed[id] or 0) + 1
		end
	end
	for _, instance in root:GetDescendants() do
		mark(instance, set)
	end
	-- Parts a set makes later are its own too.
	root.DescendantAdded:Connect(function(instance: Instance)
		mark(instance, set)
	end)
	if module.See ~= nil then
		module.See(nil)
	end
end

-- Takes a piece of `Later` into its set, which may be on screen. `holder` is not in the world yet.
function Director.Add(self: Director, set: Set, holder: Instance)
	for _, instance in holder:GetDescendants() do
		mark(instance, set)
	end
	local more, power = powerOf(holder), self.Powers[set]
	if self.Lit ~= set then
		lamps(more, false)
		shadows(more, false)
	end
	for lamp, on in more.Lamps do
		power.Lamps[lamp] = on
	end
	table.move(more.Casters, 1, #more.Casters, #power.Casters + 1, power.Casters)
	holder.Parent = set.Root
end

-- Says that shots need not wait for one of their pieces any more.
function Director.Release(self: Director, shots: { number })
	for _, id in shots do
		self.Owed[id] = math.max((self.Owed[id] or 0) - 1, 0)
	end
end

-- Whether all that the shot at this place in the film shows is there.
function Director.Ready(self: Director, index: number): boolean
	local scene = self.Scenes[index]
	if scene.Set.Root == nil or (self.Owed[scene.Shot.Id] or 0) > 0 then
		return false
	end
	for _, cue in scene.Shot.Cues or {} do
		if self.Unfinished[cue.Clip] then
			return false
		end
	end
	return true
end

-- Whether a cut waits for what it shows.
function Director.Waits(self: Director): boolean
	return self.Next ~= nil
end

-- The place in the film of the shot on screen, or of the one that is waited for.
function Director.Place(self: Director): number
	return if self.Next ~= nil then self.Next.Index else self.Index
end

-- Poses the set and the astronaut for the moment the clock says.
local function pose(self: Director, scene: Scene)
	local module, seconds = scene.Set.Module, self.Seconds
	if module.Step ~= nil then
		module.Step(scene.Shot.Id, seconds)
	end
	local clip, second, frame = CameraPath.CueAt(scene.Shot, seconds)
	-- In a shot without an astronaut it stays where the cut has put it.
	if clip == nil then
		return
	end
	self.Figure:Pose(clip, second, scene.Set.Origin * frame)
	if module.Follow ~= nil then
		module.Follow(scene.Shot.Id, seconds, self.Figure)
	end
end

-- Gives the astronaut what a shot has it hold, and takes from it what it had.
local function equip(self: Director, scene: Scene)
	for name in self.Held do
		self.Figure:Hold(name, nil)
	end
	table.clear(self.Held)
	local held = scene.Set.Module.Held
	if held ~= nil then
		for name, part in held(scene.Shot.Id) do
			self.Figure:Hold(name, part)
			self.Held[name] = part
		end
	end
end

-- The number of the shot on screen, or 0 before the first.
function Director.Shot(self: Director): number
	local scene = self.Scenes[self.Index]
	return if scene ~= nil then scene.Shot.Id else 0
end

function Director.Length(self: Director): number
	local scene = self.Scenes[self.Index]
	return if scene ~= nil then scene.Shot.Seconds else 0
end

-- Puts astronaut, set and view where the clock says.
local function show(self: Director)
	local scene = self.Scenes[self.Index]
	local look = Looks.All[scene.Shot.Look]
	pose(self, scene)
	local seen = CameraPath.At(scene.Shot, self.Seconds, look.Hand)
	local frame = scene.Set.Origin * seen.Frame
	for _, set in self.Sets do
		if set.Root ~= nil and set.Module.See ~= nil then
			set.Module.See(if set == scene.Set then frame else nil)
		end
	end
	local view = self.View
	view.Frame, view.Fov = frame, seen.Fov
	view.Shot, view.Seconds, view.Held = scene.Shot.Id, self.Seconds, self.Hold
	Looks.Focus(look, seen.Focus)
	if self.Space.Step ~= nil then
		self.Space.Step(self.Seconds, frame)
	end
end

-- Cuts to a shot by its place in the film, `seconds` into it, now or when it is ready.
function Director.Cut(self: Director, index: number, seconds: number)
	local scene = self.Scenes[index]
	if not self:Ready(index) then
		self.Next = { Index = index, Seconds = seconds }
		return
	end
	self.Next = nil
	self.Index = index
	self.Seconds = seconds
	equip(self, scene)
	self.Figure:Pose("Float", 0, AWAY)
	if self.Lit ~= scene.Set then
		if self.Lit ~= nil then
			lamps(self.Powers[self.Lit], false)
			shadows(self.Powers[self.Lit], false)
		end
		lamps(self.Powers[scene.Set], true)
		shadows(self.Powers[scene.Set], true)
		self.Lit = scene.Set
	end
	local look = Looks.Set(scene.Shot.Look, self.Space)
	local hidden: { string } = {}
	for _, tag in self.Tags do
		if tag ~= "Derelict" .. scene.Set.Module.Name then
			table.insert(hidden, tag)
		end
	end
	local view = self.View
	view.Cut += 1
	view.Hide = table.concat(hidden, ", ")
	view.Near, view.Far = scene.Shot.Near or look.Near, look.Far
	show(self)
end

-- Cuts to the shot with this number, or to the first one.
function Director.CutTo(self: Director, id: number, seconds: number)
	local found = 1
	for index, scene in self.Scenes do
		if scene.Shot.Id == id then
			found = index
		end
	end
	self:Cut(found, math.clamp(seconds, 0, self.Scenes[found].Shot.Seconds))
end

-- Goes on by some seconds, over a cut if need be.
function Director.Step(self: Director, delta: number)
	if self.Next ~= nil then
		self:Cut(self.Next.Index, self.Next.Seconds)
		return
	end
	if self.Hold then
		show(self)
		return
	end
	self.Seconds += delta
	local left = self:Length() - self.Seconds
	if left <= 0 then
		self:Cut(if self.Loop then self.Index else self.Index % #self.Scenes + 1, math.min(-left, 0.1))
	else
		show(self)
	end
end

return Director
