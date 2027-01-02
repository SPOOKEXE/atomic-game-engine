--!strict
-- What happens in the ice palace: the queen's court of floating ice, her magic, the runes that wake, and the snow.
--
-- `local show = Show.new(workspace, queen, sound, Layout.SCALE)` on the client and `show:Step(camera, visitor, seconds)`
-- once a frame, after the queen's own step. `queen` and `sound` may be nil and be set later, as `show.Queen`. `visitor`
-- is where the visitor's head is in the world, or nil. She casts when somebody comes onto the great medallion and now
-- and then while they stay; `show:Cast()` asks for it, `show:Set("Burst", 0.5)` jumps to a moment for a picture.
--
-- `Beat` is the timeline, `Court` what floats, `Ground` the floor, `Motes` all particles and the two lamps, `Wake` the
-- runes. Everything is made once in `new`.

local Beat = require(script.Beat)
local Court = require(script.Court)
local Ground = require(script.Ground)
local Motes = require(script.Motes)
local Pieces = require(script.Pieces)
local Wake = require(script.Wake)
local Layout = require((script.Parent :: any).IceThroneRooms.Layout)

local v = Vector3.new

local Show = {}
Show.__index = Show

type Phase = "Rest" | "Rise" | "Cast"
type Cue = { At: number, Name: string, Where: "Hand" | "Circle" | "Queen", Volume: number }

export type Show = typeof(setmetatable(
	{} :: {
		Queen: any, -- of IceThroneQueen
		Sound: any, -- of IceThroneSound
		Phase: Phase,
		_scale: number,
		_folder: Folder,
		_pool: Pieces.Pool,
		_court: Court.Court,
		_ground: Ground.Ground,
		_motes: Motes.Motes,
		_doors: Wake.Wake,
		_hall: Wake.Wake,
		_clock: number,
		_at: number,
		_stands: boolean,
		_asked: boolean,
		_wait: number,
		_alone: number,
		_door: number,
		_doorLeft: number,
		_room: number,
		_lift: number,
		_dice: Random,
	},
	Show
))

-- Seconds between two casts for somebody who stays, and until she sits down again when nobody does.
local PAUSE_MIN, PAUSE_MAX = 11, 17
local ALONE = 7
-- How the waves in the runes run, in metres a second, and how far they go.
local WAVE, WAVE_END = 7, 17
local ASLEEP = 0.16

-- The engine begins a sound a tenth of a second after it is asked for, and the rise swells for 1.05 s up to the burst.
local LATE = 0.1
local CUES: { Cue } = {
	{ At = 0.05, Name = "cloth", Where = "Queen", Volume = 1 },
	{ At = Beat.BURST - 1.05 - LATE, Name = "cast-rise", Where = "Hand", Volume = 1 },
	{ At = Beat.BURST - LATE, Name = "cast-burst", Where = "Hand", Volume = 1 },
	{ At = Beat.BURST - 0.02, Name = "shard-fly", Where = "Queen", Volume = 1 },
	{ At = Beat.BURST + 0.2, Name = "shard-fly", Where = "Circle", Volume = 0.8 },
	{ At = Beat.Passes(9) - LATE, Name = "freeze-spread", Where = "Circle", Volume = 1 },
	{ At = Beat.BURST + 1.7, Name = "crystal-chime", Where = "Queen", Volume = 1 },
	{ At = Beat.SETTLE + 0.3, Name = "crystal-chime", Where = "Circle", Volume = 0.8 },
	{ At = Beat.SETTLE + 1.1, Name = "ice-crack", Where = "Circle", Volume = 0.5 },
}

function Show.new(parent: Instance, queen: any, sound: any, scale: number): Show
	local folder = Instance.new("Folder")
	folder.Name = "IceThroneShow"
	folder.Parent = parent
	local pool = Pieces.new(folder, scale)
	local seat = Layout.Throne.Throne
	local court = Court.new(pool, seat, scale)
	local stands = court:Stands()
	local self = setmetatable({
		Queen = queen,
		Sound = sound,
		Phase = "Rest" :: Phase,
		_scale = scale,
		_folder = folder,
		_pool = pool,
		_court = court,
		_ground = Ground.new(pool, folder, stands, scale),
		_motes = Motes.new(folder, seat, stands, scale),
		_doors = Wake.new("IceThroneDoorRunes", v(0, 0, Layout.Doorway.Z) * scale, scale, ASLEEP),
		_hall = Wake.new("IceThroneCourtRunes", stands * scale, scale, ASLEEP),
		_clock = 0,
		_at = 0,
		_stands = false,
		_asked = false,
		_wait = 0,
		_alone = 0,
		_door = 0,
		_doorLeft = 0,
		_room = 0,
		_lift = 0,
		_dice = Random.new(3),
	}, Show)
	-- The rooms come from the server and may still be on their way.
	task.spawn(function()
		local palace = workspace:WaitForChild("IcePalace", 60)
		if palace == nil then
			return
		end
		for name, wake in { Doorway = self._doors, Dais = self._hall, Floor = self._hall } :: { [string]: Wake.Wake } do
			task.spawn(function()
				local part = palace:WaitForChild(name, 60)
				if part then
					wake:Wear(part, folder)
				end
			end)
		end
	end)
	return self
end

-- Takes everything of the show out of the world.
function Show.Destroy(self: Show)
	self._folder:Destroy()
end

-- Asks for her magic. It begins at once if she is at rest, and answers whether it does.
function Show.Cast(self: Show): boolean
	if self.Phase ~= "Rest" then
		return false
	end
	self._asked = true
	return true
end

local function play(self: Show, clip: string, fade: number)
	if self.Queen then
		self.Queen:Play(clip, fade)
	end
end

local function begin(self: Show, phase: Phase)
	self.Phase, self._at = phase, 0
	if phase == "Rise" then
		play(self, "Rise", 0.5)
	elseif phase == "Cast" then
		self._stands = true
		play(self, "Cast", 0.35)
	end
end

-- Where a hand of hers is, in metres, or where it would be without her.
local function handOf(self: Show, side: string, x: number): Vector3
	if self.Queen then
		return (self.Queen:Frame(`{side}Hand`) :: CFrame).Position / self._scale
	end
	return self._court:Stands() + v(x, 1.7, 0.25)
end

-- What of a cast lies between two moments of it: sounds, and motes that are thrown at once.
local function pass(self: Show, before: number, at: number)
	self._motes:Burst(before, at)
	if self.Sound == nil then
		return
	end
	for _, cue in CUES do
		if before < cue.At and cue.At <= at then
			local place = if cue.Where == "Circle" then v(0, 1, 0) elseif cue.Where == "Hand" then handOf(self, "Right", -0.3) else self._court:Stands() + v(0, 1.5, 0)
			self.Sound:Play(cue.Name, place * self._scale, cue.Volume)
		end
	end
end

-- Whether to rise, cast, wait or sit down, for a visitor at `head` in metres.
local function decide(self: Show, head: Vector3?, seconds: number)
	local half = Layout.Throne.Medallion / 2
	-- On the medallion or anywhere between it and her.
	local before = head ~= nil and math.abs(head.X) < half and head.Z < half
	self._alone = if before then 0 else self._alone + seconds
	if self.Phase == "Rest" then
		self._wait = math.max(self._wait - seconds, 0)
		if self._asked or (before and self._wait <= 0) then
			self._asked = false
			begin(self, if self._stands then "Cast" else "Rise")
			if self.Sound then
				self.Sound:Play("rune-wake", v(0, 0.5, 0) * self._scale, 1)
			end
		elseif self._stands and self._alone > ALONE then
			self._stands = false
			play(self, "Sit", 2.4)
		end
		return
	end
	local past = self._at
	self._at = past + seconds
	if self.Phase == "Rise" then
		-- Her clip goes on into "Stand" by itself, and only from there may the next one start.
		if self._at >= Beat.RISE and (self.Queen == nil or self.Queen.Clip == "Stand" or self._at > Beat.RISE + 1) then
			begin(self, "Cast")
		end
		return
	end
	pass(self, past, self._at)
	if self._at >= Beat.END then
		begin(self, "Rest")
		self._wait = self._dice:NextNumber(PAUSE_MIN, PAUSE_MAX)
	end
end

-- The two waves in the runes. The doors wake for whoever comes near and go to sleep some time after; the throne wakes for
-- whoever is past the doors, and the ring of light of a cast runs through its runes as it runs over the floor.
local function wake(self: Show, near: Vector3, seconds: number)
	local far = (near - v(0, 1, Layout.Doorway.Z)).Magnitude
	if far < 9.5 or (far < 15 and self._door > 0) then
		if self._door <= 0 and self.Sound then
			self.Sound:Play("rune-wake", v(0, 3, Layout.Doorway.Z) * self._scale, 1)
		end
		self._doorLeft = 1
		self._door = math.min(self._door + WAVE * seconds, WAVE_END)
	else
		self._doorLeft = math.max(self._doorLeft - seconds / 4, 0)
		if self._doorLeft <= 0 then
			self._door = 0
		else
			self._door = math.min(self._door + (if self._door > 0 then WAVE * seconds else 0), WAVE_END)
		end
	end
	self._doors:Set(self._door, ASLEEP + (1 - ASLEEP) * self._doorLeft, 5 * (1 - self._door / WAVE_END) + 0.2, ASLEEP)

	if near.Z < Layout.Throne.South - 1 then
		self._room = math.min(self._room + WAVE * 1.6 * seconds, 30)
	elseif near.Z > Layout.Throne.South + 6 then
		self._room = math.max(self._room - WAVE * seconds, 0)
	end
	if self.Phase == "Cast" and self._at > Beat.BURST then
		local lit = ASLEEP + (1 - ASLEEP) * math.min(self._room / 30, 1)
		self._hall:Set(Beat.Front(self._at), lit, 5 * Beat.Ring(self._at), lit)
	else
		self._hall:Set(self._room, 1, 3 * (1 - self._room / 30), ASLEEP)
	end
end

-- Goes on by `seconds`. `visitor` is a head in the world; without one the doors open their eyes for the camera.
function Show.Step(self: Show, camera: CFrame, visitor: Vector3?, seconds: number)
	debug.profilebegin("IceThroneShow")
	local scale = self._scale
	self._clock += seconds
	local head = if visitor then visitor / scale else nil
	local near = head or camera.Position / scale
	decide(self, head, seconds)
	wake(self, near, seconds)

	-- The ring rises over whoever comes up to the throne, so nothing passes through them or the eye behind them.
	local close = (near - Layout.Throne.Throne) * v(1, 0, 1)
	local lifted = if near.Y > Layout.Throne.DaisHigh and close.Magnitude < 6.5 then 1 else 0
	self._lift += (lifted - self._lift) * (1 - math.exp(-1.8 * seconds))

	local at = if self.Phase == "Cast" then self._at else 0
	local risen = if self.Phase == "Rise" then self._at / Beat.RISE elseif self.Phase == "Cast" then 1 else 0
	local left, right = handOf(self, "Left", 0.4), handOf(self, "Right", -0.3)
	local heart = left:Lerp(right, 0.5 + 0.5 * Beat.Smooth(0.85, 1.4, at)) + v(0, 0.28, 0.1)
	self._court:Step(self._pool, self._clock, at, self._lift, left, right)
	self._ground:Step(self._pool, self._clock, at, risen)
	self._pool:Move()
	self._motes:Step(at, risen, self._door > 1 and self._doorLeft > 0.3, left, right, heart)
	debug.profileend()
end

-- Jumps to a moment, for pictures and tests: "Rest", "Rise" or "Cast" and how long into it, "Burst" and how long after
-- it, or "Doors" and how far their wave has run. Particles cannot be jumped into: enter a little earlier for those.
function Show.Set(self: Show, name: string, at: number?)
	local since = at or 0
	if name == "Doors" then
		self._door, self._doorLeft = math.clamp(since * WAVE, 0, WAVE_END), 1
		return
	end
	local phase: Phase = if name == "Burst" then "Cast" else name :: Phase
	assert(phase == "Rest" or phase == "Rise" or phase == "Cast", `the show has no moment named '{name}'`)
	if name == "Burst" then
		since += Beat.BURST
	end
	local queen = self.Queen
	local function run(seconds: number)
		if queen then
			for _ = 1, math.ceil(seconds * 30) do
				queen:Step(1 / 30)
			end
		end
	end
	if phase == "Rest" then
		self._stands = false
		play(self, "Sit", 0)
	else
		play(self, "Sit", 0)
		play(self, "Rise", 0)
		if phase == "Cast" then
			run(Beat.RISE + 0.7)
		end
	end
	begin(self, phase)
	run(since)
	self._at = since
	self._wait = PAUSE_MIN
end

return Show
