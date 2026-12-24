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
-- **The view is told, not set.** A camera belongs to whoever watches, so this writes where
-- it should be on a folder, and `client/DemoCameras/Derelict.client.luau` follows just
-- before each frame. The attributes: `View` in the world, `From` for where the eye was a
-- tick ago, `Fov`, `Near`, `Far`, `Hide` for
-- the tags to leave out, `Cut` which goes up by one at each cut, and `Shot`, `Seconds` and
-- `Held` for whoever wants to know. `Noisy` says that the look's light is traced, so its
-- first frames are rough.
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

-- Every light of a set, so only the set on screen has its own on.
local function lightsOf(root: Instance): { Light }
	local lights = {}
	for _, instance in root:GetDescendants() do
		if instance:IsA("Light") and (instance :: Light).Enabled then
			table.insert(lights, instance :: Light)
		end
	end
	return lights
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

-- @param sets The sets, built and in place.
-- @param space What is outside.
-- @param figures Two astronauts.
-- @param film Where the view is written.
function Director.new(sets: { Set }, space: Types.SpaceModule, figures: { Types.Figure }, film: Instance)
	local scenes: { Scene } = {}
	local lights: { [Set]: { Light } } = {}
	local tags: { string } = {}
	for _, set in sets do
		for _, shot in set.Module.Shots do
			table.insert(scenes, { Shot = shot, Set = set })
		end
		lights[set] = lightsOf(set.Root)
		for _, light in lights[set] do
			light.Enabled = false
		end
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
	end
	table.sort(scenes, function(a: Scene, b: Scene)
		return a.Shot.Id < b.Shot.Id
	end)
	local self = setmetatable({
		Scenes = scenes,
		Lights = lights,
		Tags = tags,
		Space = space,
		Figures = figures,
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
local function pose(self: Director, scene: Scene, seconds: number, figure: Types.Figure, step: boolean)
	local module = scene.Set.Module
	if step and module.Step ~= nil then
		module.Step(scene.Shot.Id, seconds)
	end
	local clip, second, frame = CameraPath.CueAt(scene.Shot, seconds)
	if clip ~= nil then
		figure:Pose(clip, second, scene.Set.Origin * frame)
	else
		figure:Pose("Float", 0, AWAY)
	end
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
	pose(self, scene, self.Seconds, self.Figures[self.Turn], true)
	local view = CameraPath.At(scene.Shot, self.Seconds, look.Hand)
	local film = self.Film
	local frame = scene.Set.Origin * view.Frame
	film:SetAttribute("View", frame)
	film:SetAttribute("From", self.Eye or frame.Position)
	self.Eye = frame.Position
	film:SetAttribute("Fov", view.Fov)
	film:SetAttribute("Shot", scene.Shot.Id)
	film:SetAttribute("Seconds", self.Seconds)
	film:SetAttribute("Held", self.Hold and self.Stood >= Director.SETTLE_TICKS)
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
	shade(self.Figures[self.Turn], false)
	local hidden = { FIGURE_TAG .. self.Turn }
	self.Turn = 3 - self.Turn
	equip(self, self.Turn, scene)
	shade(self.Figures[self.Turn], true)
	if self.Lit ~= scene.Set then
		if self.Lit ~= nil then
			for _, light in self.Lights[self.Lit] do
				light.Enabled = false
			end
		end
		for _, light in self.Lights[scene.Set] do
			light.Enabled = true
		end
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
	local _, traced = Looks.ProfileOf(look)
	film:SetAttribute("Noisy", traced)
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
		pose(self, following, 0, self.Figures[3 - self.Turn], following.Set ~= scene.Set)
	end
	show(self)
	return false
end

return Director
