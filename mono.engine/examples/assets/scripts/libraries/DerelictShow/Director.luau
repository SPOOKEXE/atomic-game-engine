--!strict
-- Plays the shots: which one, how far in, and all that follows from those two numbers.
--
-- **One clock.** A shot and its seconds say where the camera, the astronaut and the moving
-- things are, so any frame can be made again. `Hold` stops that clock and nothing else.
--
-- **A cut is one tick.** Look, space, lamps and the view change together. Between ticks
-- the engine blends a thing from where it was to where it is, so anything that jumps at a
-- cut would streak through the first frames. For that reason two astronauts take turns, and
-- the next one, with the next set, is posed for its first moment while the shot before is
-- still on.
--
-- **An astronaut is blended here.** The engine draws a skinned mesh from its bones, and those
-- stand where the last tick put them, while the parts round it are on their way. In a cockpit
-- that flies along, the pilot would shake in the seat. `Draw` puts the hips on the same way
-- before each frame.
--
-- **The view is told, not set.** A camera belongs to whoever watches, so this writes where
-- it should be on a folder, and `client/DemoCameras/Derelict.client.luau` follows just
-- before each frame. The attributes: `View` in the world, `From` for where the eye is blended
-- from between two ticks, `Fov`, `Near`, `Far`, `Hide` for
-- the tags to leave out, `Cut` which goes up by one at each cut, and `Shot`, `Seconds` and
-- `Held` for whoever wants to know.
local CollectionService = game:GetService("CollectionService")
local CameraPath = require(script.Parent.CameraPath)
local Looks = require(script.Parent.Looks)
local Types = require(script.Parent.Types)

-- Seconds before a cut from when on the next shot stands ready: two ticks, one to get there
-- and one to have been there.
local READY_BEFORE = 0.035
-- With 1 or 2 behind it, what an astronaut's parts are tagged by.
local FIGURE_TAG = "DerelictFigure"
-- Where an astronaut nobody sees is kept.
local AWAY = CFrame.new(0, -900, 9000)

export type Set = { Module: Types.SetModule, Origin: CFrame, Root: Instance }

type Scene = { Shot: Types.Shot, Set: Set }

-- `SETTLE_TICKS` after a cut whatever jumped has stopped being blended, and a picture of a
-- shot that is held shows it as it is. `Held` says so from then on.
local Director = { SETTLE_TICKS = 3 }
Director.__index = Director

-- How far on its way from the last tick to this one a frame is, no script is told. So a part
-- no one sees steps a metre to and fro, once a tick, and is asked where it is drawn.
local function pacer(): Part
	local pace = Instance.new("Part")
	pace.Name = "DerelictPace"
	pace.Anchored, pace.Visible, pace.CastShadow = true, false, false
	pace.CanCollide, pace.CanQuery, pace.CanTouch = false, false, false
	pace.CFrame = AWAY
	pace.Parent = workspace
	return pace
end

-- How much of its way from the last tick to this one a part has gone in this frame, 0 to 1.
local function gone(pace: Part): number
	return 1 - math.clamp(math.abs(pace:GetRenderCFrame().X - pace.CFrame.X), 0, 1)
end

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
		elseif instance:IsA("Volume") then
			power.Lamps[instance :: Volume] = (instance :: Volume).Enabled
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

-- A tag hides an astronaut but not its shadow, so the one who gets ready beside the one on
-- screen has none until its cut.
local function shade(figure: Types.Figure, casts: boolean)
	for _, instance in figure.Model:GetDescendants() do
		if instance:IsA("BasePart") then
			(instance :: BasePart).CastShadow = casts
		end
	end
end

-- Sets an attribute that has another value. The engine passes on every write, equal or not.
function Director.Put(on: Instance, name: string, value: any)
	if on:GetAttribute(name) ~= value then
		on:SetAttribute(name, value)
	end
end

-- @param sets The sets, built and in place.
-- @param space What is outside.
-- @param figures Two astronauts.
-- @param film Where the view is written.
function Director.new(sets: { Set }, space: Types.SpaceModule, figures: { Types.Figure }, film: Instance)
	local scenes: { Scene } = {}
	local powers: { [Set]: Power } = {}
	local tags: { string } = {}
	local bodies: { SkinnedMeshPart | false } = {}
	for _, set in sets do
		for _, shot in set.Module.Shots do
			table.insert(scenes, { Shot = shot, Set = set })
		end
		powers[set] = powerOf(set.Root)
		lamps(powers[set], false)
		shadows(powers[set], false)
		-- Cameras leave the other sets out by this tag. Parts a set makes later get it too.
		local tag = "Derelict" .. set.Module.Name
		table.insert(tags, tag)
		local function mark(instance: Instance)
			if instance:IsA("BasePart") then
				CollectionService:AddTag(instance, tag)
			end
		end
		for _, instance in set.Root:GetDescendants() do
			mark(instance)
		end
		set.Root.DescendantAdded:Connect(mark)
	end
	for index, figure in figures do
		for _, instance in figure.Model:GetDescendants() do
			if instance:IsA("BasePart") then
				CollectionService:AddTag(instance, FIGURE_TAG .. index)
			end
		end
		shade(figure, false)
		figure:Pose("Float", 0, AWAY)
		local body = figure.Model:FindFirstChildWhichIsA("SkinnedMeshPart")
		bodies[index] = if body ~= nil then body :: SkinnedMeshPart else false
	end
	table.sort(scenes, function(a: Scene, b: Scene)
		return a.Shot.Id < b.Shot.Id
	end)
	local self = setmetatable({
		Scenes = scenes,
		Sets = sets,
		Powers = powers,
		Tags = tags,
		Space = space,
		Figures = figures,
		-- The part of each with the bones, or false where a plain figure stands in.
		Bodies = bodies,
		-- Where the hips of each were a tick ago and are now, or nil for one who is away.
		Hips = {} :: { [number]: { From: CFrame, To: CFrame } },
		Pace = pacer(),
		Film = film,
		Cuts = 0,
		-- Ticks since the last of them.
		Stood = 0,
		-- What each of them has in hand.
		Held = { {}, {} } :: { { [string]: BasePart } },
		-- Which of the two astronauts is on, 1 or 2.
		Turn = 1,
		Index = 0,
		Seconds = 0,
		Hold = false,
		-- Where the eye was a tick ago, or nil when it was in another shot.
		Eye = nil :: Vector3?,
		-- Whether the shot starts over at its end in place of the next one.
		Loop = false,
		Lit = nil :: Set?,
	}, Director)
	return self
end

export type Director = typeof(Director.new({}, (nil :: any) :: Types.SpaceModule, {}, (nil :: any) :: Instance))

-- Poses the set and one astronaut for a moment of a scene.
local function pose(self: Director, scene: Scene, seconds: number, turn: number, step: boolean)
	local module, figure = scene.Set.Module, self.Figures[turn]
	if step and module.Step ~= nil then
		module.Step(scene.Shot.Id, seconds)
	end
	local clip, second, frame = CameraPath.CueAt(scene.Shot, seconds)
	-- In a shot without an astronaut both stay where their last cut has put them.
	if clip == nil then
		return
	end
	local hips = scene.Set.Origin * frame
	local was = self.Hips[turn]
	self.Hips[turn] = { From = if was ~= nil then was.To else hips, To = hips }
	figure:Pose(clip, second, hips)
	if module.Follow ~= nil then
		module.Follow(scene.Shot.Id, seconds, figure)
	end
end

-- Gives an astronaut what a shot has it hold, and takes from it what it had.
local function equip(self: Director, turn: number, scene: Scene?)
	local figure, had = self.Figures[turn], self.Held[turn]
	for name in had do
		figure:Hold(name, nil)
	end
	table.clear(had)
	local held = if scene ~= nil then scene.Set.Module.Held else nil
	if scene ~= nil and held ~= nil then
		for name, part in held(scene.Shot.Id) do
			figure:Hold(name, part)
			had[name] = part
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
	pose(self, scene, self.Seconds, self.Turn, true)
	local view = CameraPath.At(scene.Shot, self.Seconds, look.Hand)
	local film = self.Film
	local frame = scene.Set.Origin * view.Frame
	Director.Put(film, "View", frame)
	Director.Put(film, "From", if scene.Set.Module.See == nil and self.Eye ~= nil then self.Eye else frame.Position)
	self.Eye = frame.Position
	for _, set in self.Sets do
		if set.Module.See ~= nil then
			set.Module.See(if set == scene.Set then frame else nil)
		end
	end
	Director.Put(film, "Fov", view.Fov)
	Director.Put(film, "Shot", scene.Shot.Id)
	Director.Put(film, "Seconds", self.Seconds)
	Director.Put(film, "Held", self.Hold and self.Stood >= Director.SETTLE_TICKS)
	Looks.Focus(look, view.Focus)
	if self.Space.Step ~= nil then
		self.Space.Step(self.Seconds, frame)
	end
end

-- Cuts to a shot by its place in the film, `seconds` into it. `ready` says that the next
-- shot was posed for its first moment. Then everything in it is drawn on its way from there
-- to here for one tick, and the eye has to be as well.
function Director.Cut(self: Director, index: number, seconds: number, ready: boolean?)
	local scene = self.Scenes[index]
	self.Eye = if ready
		then (scene.Set.Origin * CameraPath.At(scene.Shot, 0, Looks.All[scene.Shot.Look].Hand).Frame).Position
		else nil
	self.Index = index
	self.Seconds = seconds
	-- The one that was on leaves by its tag, as it would be blended on its way out.
	equip(self, self.Turn, nil)
	self.Figures[self.Turn]:Pose("Float", 0, AWAY)
	self.Hips[self.Turn] = nil
	shade(self.Figures[self.Turn], false)
	local hidden = { FIGURE_TAG .. self.Turn }
	self.Turn = 3 - self.Turn
	-- One who stood ready for another shot than this comes from nowhere.
	if not ready then
		self.Hips[self.Turn] = nil
	end
	equip(self, self.Turn, scene)
	shade(self.Figures[self.Turn], true)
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
	for _, tag in self.Tags do
		if tag ~= "Derelict" .. scene.Set.Module.Name then
			table.insert(hidden, tag)
		end
	end
	self.Cuts += 1
	self.Stood = 0
	local film = self.Film
	film:SetAttribute("Hide", table.concat(hidden, ", "))
	film:SetAttribute("Near", scene.Shot.Near or look.Near)
	film:SetAttribute("Far", look.Far)
	show(self)
	film:SetAttribute("Cut", self.Cuts)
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
--
-- @return Whether there was a cut.
function Director.Step(self: Director, delta: number): boolean
	local scene = self.Scenes[self.Index]
	self.Pace.CFrame = AWAY * CFrame.new(if self.Pace.CFrame.X > 0.5 then 0 else 1, 0, 0)
	self.Stood += 1
	if not self.Hold then
		self.Seconds += delta
	end
	local left = scene.Shot.Seconds - self.Seconds
	local after = if self.Loop then self.Index else self.Index % #self.Scenes + 1
	if left <= 0 then
		self:Cut(after, math.min(-left, 0.1), true)
		return true
	end
	if left <= READY_BEFORE and not self.Hold then
		local following = self.Scenes[after]
		-- In a loop the part is still in the other one's hand.
		if following ~= scene then
			equip(self, 3 - self.Turn, following)
		end
		-- A set two shots share is on screen and cannot be made ready for the second.
		local elsewhere = following.Set ~= scene.Set
		local power = self.Powers[following.Set]
		if elsewhere then
			lamps(power, true)
		end
		pose(self, following, 0, 3 - self.Turn, elsewhere)
		if elsewhere then
			lamps(power, false)
		end
	end
	show(self)
	return false
end

-- Before each frame on a machine that draws: puts the astronaut on screen as far on its way
-- as the parts. The bones go with it. Not where the eye goes by whole ticks as well.
function Director.Draw(self: Director)
	local body, hips = self.Bodies[self.Turn], self.Hips[self.Turn]
	local scene = self.Scenes[self.Index]
	if scene ~= nil and scene.Set.Module.See == nil and body and hips ~= nil and hips.From ~= hips.To then
		body.CFrame = hips.From:Lerp(hips.To, gone(self.Pace))
	end
end

return Director
