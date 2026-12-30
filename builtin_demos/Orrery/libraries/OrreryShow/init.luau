--!strict
-- The director: it has the place, the mage and the cameras, waits for a key, and plays the film of a spell.
--
--     local show = Show.new(options)
--     show:Aim(place)      -- where the mouse points
--     show:Cast(3)         -- plays spell 3 at once
--     show:Step(seconds)   -- once a tick

local Libraries = script.Parent :: any
local Fx = require(Libraries.OrreryKit.Fx)
local Looks = require(Libraries.OrreryKit.Looks)
local Shapes = require(Libraries.OrreryKit.Shapes)
local Mage = require(Libraries.OrreryMage)
local Pose = require(Libraries.OrreryMage.Pose)
local Set = require(Libraries.OrrerySet)
local Sounds = require(script.Sounds)
local Stage = require(script.Stage)
local Lighting = game:GetService("Lighting")
local Players = game:GetService("Players")

local NEAREST, FARTHEST = 7, 16 -- metres from her to a target
local DIP = 0.35 -- seconds of black round a film
local WARM = 1.3 -- seconds that the looks are shown behind the black
local WHITE = Color3.new(1, 1, 1)
local NAMES = { "CometLance", "Tidecall", "EmberKiln", "Glasswood", "StormLoom", "Lodestone", "HollowStar", "AuroraVeil", "MothChoir", "Daybreak" }

local Show = {}
Show.__index = Show

type Playing = { Spell: Stage.Spell, Stage: Stage.Stage, Step: (number, number) -> (), Events: { { any } }, Next: number, Now: number, Shot: number }

export type Options = { Eye: Vector3?, Look: Vector3?, Lens: number? }

export type Show = typeof(setmetatable(
	{} :: {
		Set: any,
		Mage: any,
		Spells: { Stage.Spell },
		_cameras: { Camera },
		_side: number,
		_options: Options,
		_playing: Playing?,
		_idle: number,
		_held: number, -- seconds that the picture stays black before the wait begins
		_clock: number,
		_aim: Vector3,
		_ring: BasePart,
		_ringLook: Material,
		_key: PointLight,
		_keyMount: Part,
		_rim: PointLight,
		_rimMount: Part,
		_cover: Frame,
		_flash: Frame,
		_flashing: number,
		_black: number,
		_focus: DepthOfFieldEffect,
		_bars: { Frame },
		_list: Frame,
		_bar: number,
	},
	Show
))

local function Drift(clock: number, seed: number): number
	return 0.6 * math.sin(clock * 0.9 + seed) + 0.3 * math.sin(clock * 2.13 + seed * 2.7) + 0.1 * math.sin(clock * 5.1 + seed * 1.3)
end

local function Sheet(name: string, order: number, colour: Color3, parent: Instance): Frame
	local frame = Instance.new("Frame")
	frame.Name = name
	frame.Size = UDim2.fromScale(1, 1)
	frame.BackgroundColor3 = colour
	frame.BorderSizePixel = 0
	frame.ZIndex = order
	frame.Parent = parent
	return frame
end

-- The spells and their keys, in one line at the foot of the screen.
local function List(spells: { Stage.Spell }, screen: Instance): Frame
	local list = Instance.new("Frame")
	list.Name = "Spells"
	list.BackgroundColor3 = Color3.new()
	list.BackgroundTransparency = 0.35
	list.BorderSizePixel = 0
	list.AnchorPoint = Vector2.new(0, 1)
	list.Position = UDim2.fromScale(0, 1)
	list.Size = UDim2.new(1, 0, 0, 26)
	local row = Instance.new("UIListLayout")
	row.FillDirection = Enum.FillDirection.Horizontal
	row.HorizontalAlignment = Enum.HorizontalAlignment.Center
	row.VerticalAlignment = Enum.VerticalAlignment.Center
	row.SortOrder = Enum.SortOrder.LayoutOrder
	row.Padding = UDim.new(0, 6)
	row.Parent = list
	local function Word(text: string, colour: Color3, order: number, after: number)
		local word = Instance.new("TextLabel")
		word.BackgroundTransparency = 1
		word.Text = text
		word.TextSize = 13
		word.TextColor3 = colour
		word.TextXAlignment = Enum.TextXAlignment.Left
		word.LayoutOrder = order
		word.Size = UDim2.fromOffset(math.ceil(#text * 6.8) + after, 18)
		word.Parent = list
	end
	for index, spell in spells do
		Word(tostring(index % 10), Color3.new(1, 1, 1), index * 2, 0)
		Word(spell.Name, Color3.fromRGB(161, 161, 170), index * 2 + 1, 10)
	end
	list.Parent = screen
	return list
end

function Show.new(options: Options): Show
	local set = Set.new(workspace)
	local mage = Mage.new(workspace)
	local cameras = {}
	for index = 1, 2 do
		local camera = Instance.new("Camera")
		camera.Name = `OrreryCamera{index}`
		camera.CameraType = Enum.CameraType.Scriptable
		camera.NearPlaneZ = 0.05
		camera.FarPlaneZ = 6000
		camera.Parent = workspace
		cameras[index] = camera
	end
	workspace.CurrentCamera = cameras[1]

	-- Two lamps go with her: one on her face and one that draws her edge against the night.
	local keyMount, rimMount = Shapes.Mount(CFrame.identity, workspace), Shapes.Mount(CFrame.identity, workspace)
	local key, rim = Fx.Light(keyMount, WHITE, 1, 9), Fx.Light(rimMount, Color3.new(0.45, 0.65, 1), 1, 9)

	local spells: { Stage.Spell } = {}
	for index, name in NAMES do
		local module = (script :: any).Spells:FindFirstChild(name)
		if module then
			spells[index] = (require :: any)(module)
		end
	end
	local screen = Instance.new("ScreenGui")
	screen.Name = "OrreryFilm"
	screen.IgnoreGuiInset = true
	screen.DisplayOrder = 100
	local flash = Sheet("Flash", 1, WHITE, screen)
	local bars = { Sheet("Top", 2, Color3.new(), screen), Sheet("Bottom", 2, Color3.new(), screen) }
	flash.BackgroundTransparency = 1
	local cover = Sheet("Cover", 3, Color3.new(), screen)
	local list = List(spells, screen)
	screen.Parent = assert(Players.LocalPlayer:WaitForChild("PlayerGui", 60), "a player has no screen")

	local ring = Shapes.Part("Block", Vector3.new(1.9, 0.01, 1.9), CFrame.new(0, 0.02, 0), "Glyph", workspace, true)
	local ringLook = ring.MaterialInstance :: Material
	ringLook:SetMaterialParameter("radius", 0.92)
	ringLook:SetMaterialParameter("kind", 1)
	ringLook:SetMaterialParameter("power", 0.5)

	local focus = Instance.new("DepthOfFieldEffect")
	focus.Enabled = false
	focus.Parent = Lighting

	local self = setmetatable({
		Set = set,
		Mage = mage,
		Spells = spells,
		_cameras = cameras,
		_side = 1,
		_options = options,
		_playing = nil :: Playing?,
		_idle = 0,
		_held = WARM,
		_clock = 0,
		_aim = Vector3.new(0, 0, 11),
		_ring = ring,
		_ringLook = ringLook,
		_key = key,
		_keyMount = keyMount,
		_rim = rim,
		_rimMount = rimMount,
		_cover = cover,
		_flash = flash,
		_flashing = 0,
		_black = 1,
		_focus = focus,
		_bars = bars,
		_list = list,
		_bar = 0,
	}, Show) :: Show
	Sounds.Night(workspace)
	self:_Warm()
	return self
end

-- Every look is seen once behind the black, so no film waits for a shader.
function Show._Warm(self: Show)
	local folder = Instance.new("Folder")
	folder.Name = "Warm"
	folder.Parent = workspace
	local index = 0
	for name in Looks.List do
		index += 1
		if not string.find("Skin Eyes Hair Coat Skirt Hat Scarf Trousers", name) then
			Shapes.Part("Ball", Vector3.one * 0.3, CFrame.new(-3 + index * 0.22, 3.2, 3), name, folder, true)
		end
	end
	task.delay(WARM, function()
		folder:Destroy()
	end)
end

-- The camera on the screen. A cut goes to the other one, so nothing of the last picture shows in the next.
function Show._See(self: Show, frame: CFrame, lens: number, cut: boolean)
	if cut then
		self._side = 3 - self._side
	end
	local camera = self._cameras[self._side]
	camera.FieldOfView = lens
	if cut then
		camera:CutTo(frame)
		workspace.CurrentCamera = camera
	else
		camera.CFrame = frame
	end
end

-- Lights her: `at` in her own space.
function Show._Lamp(self: Show, at: Vector3, colour: Color3, bright: number, back: number)
	local frame = self.Mage.Frame :: CFrame
	self._keyMount.CFrame = CFrame.new(frame:PointToWorldSpace(at))
	self._key.Color = colour
	self._key.Brightness = bright
	self._rimMount.CFrame = CFrame.new(frame:PointToWorldSpace(Vector3.new(-at.X * 0.9, 2.7, -math.sign(at.Z) * 2.1)))
	self._rim.Brightness = back
end

-- Where the next aimed spell goes. A place too near or too far is moved along its line.
function Show.Aim(self: Show, place: Vector3)
	local flat = Vector3.new(place.X, 0, place.Z)
	local far = flat.Magnitude
	if far > 0.05 then
		self._aim = flat * (math.clamp(far, NEAREST, FARTHEST) / far)
	end
end

function Show.Busy(self: Show): boolean
	return self._playing ~= nil
end

local LIGHT = { Vector3.new(1.3, 2.1, 1.9), Color3.new(1, 0.86, 0.72), 3.2 }

function Show.Cast(self: Show, index: number)
	local spell = self.Spells[index]
	if spell == nil then
		return
	end
	self:_Clear()
	local aim = if spell.Aimed then self._aim else Vector3.new(0, 0, 11)
	local frame = CFrame.lookAt(Vector3.zero, -aim)
	self.Mage.Frame = frame
	self.Mage:Settle()
	local folder = Instance.new("Folder")
	folder.Name = spell.Name
	folder.Parent = workspace
	local stage: Stage.Stage = {
		Folder = folder,
		Mage = self.Mage,
		Set = self.Set,
		Frame = frame,
		AimFrame = CFrame.new(aim) * frame.Rotation,
		Aim = aim,
		Far = aim.Magnitude,
		Clock = 0,
		Wind = Vector3.new(0.8, 0, 0.3),
		Trauma = 0,
		Flash = function(colour, amount)
			self._flash.BackgroundColor3 = colour
			self._flashing = amount
		end,
		Sound = function(name, volume, pitch)
			Sounds.Play(name, folder, volume, pitch)
		end,
		Light = function(share, tint, dawn)
			self.Set:Light(share, tint or WHITE, dawn or 0)
		end,
		_shutter = 0,
	}
	local step, events = spell.Make(stage)
	local sorted = events or {}
	table.sort(sorted, function(a: { any }, b: { any }): boolean
		return (a[1] :: number) < b[1]
	end)
	self._playing = { Spell = spell, Stage = stage, Step = step, Events = sorted, Next = 1, Now = 0, Shot = 0 }
	self._ring.Transparency = 1
	self._black = 1
end

-- Takes the film that runs off the stage and puts the place in order.
function Show._Clear(self: Show)
	local playing = self._playing
	if playing then
		playing.Stage.Folder:Destroy()
		self._playing = nil
	end
	self.Mage.Pose = Pose.Rest
	self.Mage.Glow, self.Mage.Warmth = 1, 0
	self.Mage.StaffFrame = nil
	self.Mage.Gaze = nil
	self.Mage:Settle()
	self.Set.Pace = 1
	self.Set:Light(1, WHITE, 0)
	self.Set.Dial:SetMaterialParameter("wake", 0)
	self.Set.Dial:SetMaterialParameter("ring", -9)
	self.Set.Dial:SetMaterialParameter("wet", 0)
	self.Set.Dial:SetMaterialParameter("power", 1)
	self.Set.Dial:SetMaterialParameter("light", Vector3.new(0.25, 0.55, 1))
	self.Set.Dial:SetMaterialParameter("heart", Vector3.zero)
	self._focus.Enabled = false
	self._flashing = 0
	self._idle, self._held = 0, 0
end

function Show.Stop(self: Show)
	if self._playing then
		self:_Clear()
		self._black = 1
	end
end

local function At(pair: { any }, share: number): any
	local last = pair[2]
	if last == nil then
		return pair[1]
	end
	return if type(last) == "number" then pair[1] + (last - pair[1]) * share else pair[1]:Lerp(last, share)
end

function Show._Film(self: Show, playing: Playing, seconds: number)
	playing.Now += seconds
	local now, spell, stage = playing.Now, playing.Spell, playing.Stage
	stage.Clock = now

	-- Her pose.
	local moves = spell.Moves
	local index = 1
	while index < #moves and moves[index + 1].At <= now do
		index += 1
	end
	local pose = moves[index].Pose
	local after = moves[index + 1]
	if after then
		local over = math.min(after.Over or math.huge, after.At - moves[index].At)
		local share = math.clamp((now - (after.At - over)) / over, 0, 1)
		pose = if share > 0 then Pose.Mix(pose, after.Pose, Stage.Ease(after.Ease, share)) else pose
	end
	self.Mage.Pose = pose

	while playing.Next <= #playing.Events and playing.Events[playing.Next][1] <= now do
		local event = playing.Events[playing.Next]
		playing.Next += 1
		event[2]()
	end
	playing.Step(now, seconds)
	self.Mage:Step(seconds, stage.Wind)

	-- The camera.
	local shots = spell.Shots
	index = 1
	while index < #shots and shots[index + 1].At <= now do
		index += 1
	end
	local shot = shots[index]
	local ends = if shots[index + 1] then shots[index + 1].At else spell.Long
	local share = Stage.Ease(shot.Ease or "Both", math.clamp((now - shot.At) / (shot.Long or (ends - shot.At)), 0, 1))
	local function Space(name: Stage.Space?): CFrame
		return if name == "Aim" then stage.AimFrame else stage.Frame
	end
	local eye = Space(shot.Space):PointToWorldSpace(At(shot.Eye, share))
	local look = Space(shot.LookSpace or shot.Space):PointToWorldSpace(At(shot.Look, share))
	eye = Vector3.new(eye.X, math.max(eye.Y, 0.12), eye.Z)
	local hand = (shot.Shake or 1) * 0.0035
	stage.Trauma = math.max(stage.Trauma - seconds * 1.5, 0)
	local jolt = stage.Trauma * stage.Trauma
	local clock = self._clock
	local frame = CFrame.lookAt(eye, look)
		* CFrame.Angles(
			hand * Drift(clock, 1) + jolt * 0.035 * math.sin(clock * 47),
			hand * Drift(clock, 4) + jolt * 0.035 * math.sin(clock * 53 + 2),
			math.rad(if shot.Roll then At(shot.Roll, share) else 0) + jolt * 0.03 * math.sin(clock * 41 + 4)
		)
	local cut = index ~= playing.Shot
	local options = self._options
	if options.Eye and options.Look then
		frame = CFrame.lookAt(stage.Frame:PointToWorldSpace(options.Eye), stage.Frame:PointToWorldSpace(options.Look))
	end
	playing.Shot = index
	self:_See(frame, options.Lens or if shot.Lens then At(shot.Lens, share) else 40, cut)
	self._focus.Enabled = shot.Sharp ~= nil and options.Eye == nil
	if shot.Sharp then
		self._focus.FocusDistance = shot.Sharp
		self._focus.FocusRange = shot.Sharp * 0.35
		self._focus.Radius = 9
		self._focus.Intensity = 1
	end
	local key = shot.Key or LIGHT
	self:_Lamp(key[1] :: Vector3, key[2] :: Color3, key[3] :: number, 5)

	-- Black at both ends.
	local dark = math.max(1 - now / DIP, 1 - (spell.Long - now) / DIP, 0)
	self._black = math.min(dark, 1)
	if now >= spell.Long then
		self:_Clear()
		self._black = 1
	end
end

-- She waits, looks at the target, and the camera goes slowly about behind her.
function Show._Wait(self: Show, seconds: number)
	self._idle += seconds
	local now = self._idle
	local aim = self._aim
	local want = CFrame.lookAt(Vector3.zero, -aim)
	self.Mage.Frame = (self.Mage.Frame :: CFrame):Lerp(want, if seconds > 0 then 1 - math.exp(-3 * seconds) else 1)
	self.Mage.Gaze = aim + Vector3.new(0, 0.9, 0)
	self.Mage:Step(seconds, Vector3.new(0.9 + 0.7 * Drift(self._clock * 0.4, 2), 0, 0.4))
	local options = self._options
	if options.Eye and options.Look then
		self:_See(CFrame.lookAt(options.Eye, options.Look), options.Lens or 40, now == seconds)
	else
		local turn = 0.55 * math.sin(now * 0.11 + 0.9)
		local eye = Vector3.new(math.sin(math.pi + turn) * 6.4, 2.35 + 0.25 * math.sin(now * 0.17), math.cos(math.pi + turn) * 6.4)
		self:_See(CFrame.lookAt(eye, Vector3.new(0, 1.75, 4.5)), 50, now == seconds)
	end
	self:_Lamp(LIGHT[1] :: Vector3, LIGHT[2] :: Color3, 1.6, 1.8)
	self._ring.CFrame = CFrame.new(aim + Vector3.new(0, 0.02, 0))
	self._ring.Transparency = 0.02
	self._ringLook:SetMaterialParameter("draw", math.min(now * 1.4, 1))
	self._black = math.clamp(1 - (now - self._held) / DIP, 0, 1)
end

function Show.Step(self: Show, seconds: number)
	self._clock += seconds
	local playing = self._playing
	if playing then
		self:_Film(playing, seconds)
	else
		self:_Wait(seconds)
	end
	self.Set:Step(seconds)
	self._cover.BackgroundTransparency = 1 - self._black
	self._list.Visible = self._playing == nil and not self._options.Eye
	self._flashing *= math.exp(-7 * seconds)
	self._flash.BackgroundTransparency = 1 - math.clamp(self._flashing, 0, 1)
	-- A film is wider than a game.
	self._bar += ((if self._playing then 1 else 0) - self._bar) * (1 - math.exp(-9 * seconds))
	local size = self._cameras[self._side].ViewportSize
	local high = math.max((1 - size.X / 2.2 / math.max(size.Y, 1)) / 2, 0) * self._bar
	self._bars[1].Size = UDim2.fromScale(1, high)
	self._bars[2].Size = UDim2.fromScale(1, high)
	self._bars[2].Position = UDim2.fromScale(0, 1 - high)
end

return Show
