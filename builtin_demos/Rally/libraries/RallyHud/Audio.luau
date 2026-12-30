--!strict
-- What the Rally demo sounds like, mixed from the car's state each frame. `scripts/assets/make-rally-audio.py` makes the files
-- and levels them: every loop is as loud as every other and every single sound as high, so the numbers here are the mix.
--
-- The mixer sets the tone of it in three ways. It has no filter, so the engine has a file for inside and one for
-- outside, and the road a low and a high part. A volume jumps to what it is given, so all of them are eased here. And a
-- sound's first start comes a tenth of a second late, so every voice runs from the beginning: a single sound waits in
-- its own silent tail with the volume down, and is sent back to its start when it is wanted.

local Types = require("../RallyShared/Types")
local Vehicle = require("../RallyDrive/Vehicle")

local Audio = {}
Audio.__index = Audio

local FILES = "demoassets/Rally/audio/"
local MASTER = 1.15

-- Samples in one engine cycle of each band, as in the script that makes them. Two turns of the crank make a cycle.
local CYCLE_SAMPLES = { 5120, 2160, 1280, 832 }
local RPM_SAMPLES = 48000 * 120
local BAND_RPM: { number } = {}
for index, samples in CYCLE_SAMPLES do
	BAND_RPM[index] = RPM_SAMPLES / samples
end

-- Teeth that mesh in each gear, reverse first, then neutral. Straight cut, so each gear has a song of its own.
local TEETH = { 13, 0, 13, 16, 18, 20, 22, 24 }
local WHINE_HERTZ = 800

local EASE_SECONDS = 0.035
local CUT_SECONDS = 0.13

-- What the car runs down: one sound at a time this far apart, and from this loss of speed on it was a sign, not a post.
local STRIKE_SECONDS = 0.06
local SIGN_STRUCK = 1
local HUSH_SECONDS = 0.1

-- What breaks: one sound of a kind at a time this far apart.
local BREAK_SECONDS = 0.08
-- A tree from this size on falls as a thick one. How long the two take to lie is measured on the trees' own falls, and
-- the script puts the thud of each file there. So a fall is played as it is, and never faster or slower.
local LARGE_FROM = 0.32
local SMALL_LANDS, LARGE_LANDS = 1.12, 1.47
-- Metres from the car at which a fall is half as loud: the car drives on while the tree comes down behind it.
local FALL_HALF = 35

-- Metres a second that a tyre turns ahead of the road: from here on it is heard, and from here on it hisses all it can.
local SPINS_FROM, SPINS_FULL = 1.5, 8

type Voice = { Sound: Sound, Near: number, Volume: number, Given: number }
type Single = { Sound: Sound, Seconds: number, Left: number, Hushed: boolean }

-- Things of one kind that break: the sound outside, the same inside, and how loud it is there. What broke and has not been
-- heard yet waits here: the sum of the squares of the sizes, and the largest with its place.
type Break = {
	Out: { Single },
	In: { Single },
	OutVolume: number,
	InVolume: number,
	Power: number,
	Largest: number,
	At: Vector3,
	Since: number,
}
type Fall = { Single: Single, At: Vector3, Volume: number }

local function Ease(now: number, wanted: number, dt: number, seconds: number): number
	return now + (wanted - now) * (1 - math.exp(-dt / seconds))
end

-- From 0 at `from` to 1 at `to`, soft at both ends.
local function Ramp(value: number, from: number, to: number): number
	local share = math.clamp((value - from) / (to - from), 0, 1)
	return share * share * (3 - 2 * share)
end

export type Audio = typeof(setmetatable(
	{} :: {
		Group: SoundGroup,
		Engine: { [string]: { Voice } }, -- by place and load, four bands each
		Loops: { [string]: Voice },
		Shifts: { Single },
		Pops: { Single },
		Flutters: { Single },
		Splashes: { Single },
		Wipers: { Single },
		Signs: { Single },
		Posts: { Single },
		Breaks: { [string]: Break }, -- by what `state.Broke` calls them
		SmallFalls: { [string]: { Single } }, -- by place
		LargeFalls: { [string]: { Single } },
		Falls: { Fall }, -- the trees on their way down
		Singles: { Single },
		Random: Random,
		WiperAngle: ((seconds: number) -> number)?,
		WiperLast: number,
		WiperWay: number,
		Cabin: number, -- 1 inside, 0 outside
		Load: number,
		Boost: number,
		Pressed: number, -- the throttle a moment ago
		Crackle: number, -- seconds of pops still to come
		Struck: number, -- the hardest strike that has not been heard yet
		SinceStrike: number,
		Rpm: number,
		Gear: number,
		Resets: number,
	},
	Audio
))

local function NewSound(folder: Instance, group: SoundGroup, name: string): Sound
	local sound = Instance.new("Sound")
	sound.Name = name
	sound.SoundId = `{FILES}{name}.wav`
	sound.Looped = true
	sound.Volume = 0
	sound.SoundGroup = group
	sound.Parent = folder
	sound.Playing = true
	return sound
end

function Audio.new(parent: Instance): Audio
	local folder = Instance.new("Folder")
	folder.Name = "RallySounds"
	local group = Instance.new("SoundGroup")
	group.Name = "RallyMix"
	group.Volume = MASTER
	group.Parent = folder
	-- A sound under something with a place is heard from there. These are heard as they are.
	folder.Parent = if parent:IsA("PVInstance") and not parent:IsA("WorldRoot") then workspace else parent

	local function NewVoice(name: string): Voice
		return { Sound = NewSound(folder, group, name), Near = 0, Volume = 0, Given = 0 }
	end
	local singles: { Single } = {}
	local function NewSingles(seconds: number, ...: string): { Single }
		local set: { Single } = {}
		for _, name in { ... } do
			local single = { Sound = NewSound(folder, group, name), Seconds = seconds, Left = 0, Hushed = false }
			table.insert(set, single)
			table.insert(singles, single)
		end
		return set
	end

	local function NewBreak(
		outVolume: number,
		inVolume: number,
		seconds: number,
		out: { string },
		inside: { string }
	): Break
		return {
			Out = NewSingles(seconds, table.unpack(out)),
			In = NewSingles(seconds, table.unpack(inside)),
			OutVolume = outVolume,
			InVolume = inVolume,
			Power = 0,
			Largest = 0,
			At = Vector3.zero,
			Since = BREAK_SECONDS,
		}
	end

	local engine: { [string]: { Voice } } = {}
	for _, place in { "in", "out" } do
		for _, load in { "load", "coast" } do
			local bands: { Voice } = {}
			for band = 1, #CYCLE_SAMPLES do
				bands[band] = NewVoice(`engine-{place}-{load}-{band}`)
			end
			engine[`{place}-{load}`] = bands
		end
	end
	local loops: { [string]: Voice } = {}
	for _, name in
		{ "whine", "turbo", "road-low", "road-wet", "skid", "gravel", "grass", "wind", "rain-roof", "rain-open" }
	do
		loops[name] = NewVoice(name)
	end

	-- The blade's sound follows the weather's own wiper, where the demo has one.
	local wiperAngle = nil
	local weather = script.Parent.Parent:FindFirstChild("RallyWeather")
	local glass = if weather ~= nil then weather:FindFirstChild("Glass") else nil
	if glass ~= nil then
		wiperAngle = (require(glass) :: any).Angle
	end

	return setmetatable({
		Group = group,
		Engine = engine,
		Loops = loops,
		Shifts = NewSingles(0.36, "shift", "shift", "shift"),
		Pops = NewSingles(0.42, "pop-1", "pop-2", "pop-3"),
		Flutters = NewSingles(0.62, "flutter-1", "flutter-2"),
		Splashes = NewSingles(0.62, "splash-1", "splash-2"),
		Wipers = NewSingles(0.62, "wiper", "wiper"),
		Signs = NewSingles(0.6, "sign-1", "sign-2", "sign-1"),
		Posts = NewSingles(0.26, "post", "post", "post", "post"),
		Breaks = {
			Tree = NewBreak(
				0.95,
				0.8,
				0.8,
				{ "tree-out-1", "tree-out-2", "tree-out-1" },
				{ "tree-in-1", "tree-in-2", "tree-in-1" }
			),
			Wood = NewBreak(
				0.8,
				0.5,
				0.75,
				{ "wood-out-1", "wood-out-2", "wood-out-1", "wood-out-2" },
				{ "wood-in-1", "wood-in-2", "wood-in-1", "wood-in-2" }
			),
			Metal = NewBreak(
				0.7,
				0.45,
				0.95,
				{ "metal-out-1", "metal-out-2", "metal-out-1" },
				{ "metal-in-1", "metal-in-2", "metal-in-1" }
			),
			Stone = NewBreak(
				0.85,
				0.45,
				0.3,
				{ "stone-out-1", "stone-out-2", "stone-out-1", "stone-out-2" },
				{ "stone-in-1", "stone-in-2", "stone-in-1", "stone-in-2" }
			),
			Wire = NewBreak(0.55, 0.32, 0.8, { "wire-out", "wire-out" }, { "wire-in", "wire-in" }),
		},
		SmallFalls = {
			Out = NewSingles(SMALL_LANDS + 0.85, "fall-out-1", "fall-out-1", "fall-out-1"),
			In = NewSingles(SMALL_LANDS + 0.85, "fall-in-1", "fall-in-1", "fall-in-1"),
		},
		LargeFalls = {
			Out = NewSingles(LARGE_LANDS + 0.85, "fall-out-2", "fall-out-2"),
			In = NewSingles(LARGE_LANDS + 0.85, "fall-in-2", "fall-in-2"),
		},
		Falls = {},
		Singles = singles,
		Random = Random.new(4207),
		WiperAngle = wiperAngle,
		WiperLast = 0,
		WiperWay = 0,
		Cabin = 1,
		Load = 0,
		Boost = 0,
		Pressed = 0,
		Crackle = 0,
		Struck = 0,
		SinceStrike = STRIKE_SECONDS,
		Rpm = 0,
		Gear = 1,
		Resets = -1,
	}, Audio)
end

-- Plays the one of a set that has rung out the longest. While all of them still ring there is no more: to start one over
-- would cut it, and a cut is a click. Gives the one that plays.
function Audio.Hit(_self: Audio, set: { Single }, volume: number, speed: number): Single?
	local single = set[1]
	for _, other in set do
		if other.Left < single.Left then
			single = other
		end
	end
	if single.Left > 0 then
		return nil
	end
	-- Behind the others the next time, when all are quiet.
	table.remove(set, table.find(set, single))
	table.insert(set, single)
	single.Sound.PlaybackSpeed = speed
	single.Sound.Volume = volume
	single.Sound.TimePosition = 0
	-- A little of the silent tail goes by before the volume does, whatever the frame's length.
	single.Left = (single.Seconds + 0.1) / speed
	single.Hushed = false
	return single
end

-- Lets what still rings of a set die away at once, but not in one step.
local function Hush(set: { Single })
	for _, single in set do
		if single.Left > 0 then
			single.Left = math.min(single.Left, HUSH_SECONDS)
			single.Hushed = true
		end
	end
end

local function Give(voice: Voice, wanted: number, speed: number, dt: number)
	-- Twice over: once would still start with its largest step, and a step in a loud tone is a click.
	voice.Near = Ease(voice.Near, wanted, dt, EASE_SECONDS)
	voice.Volume = Ease(voice.Volume, voice.Near, dt, EASE_SECONDS)
	local volume = if voice.Volume < 2e-4 then 0 else voice.Volume
	if volume ~= voice.Given then
		voice.Given = volume
		voice.Sound.Volume = volume
	end
	-- One nobody hears keeps its speed all the same: the engine's bands stay in step with each other that way.
	voice.Sound.PlaybackSpeed = speed
end

function Audio.StepEngine(self: Audio, state: Types.CarState, dt: number)
	local cutting = state.SinceShift < CUT_SECONDS
	local throttle = if cutting then 0 else state.Throttle
	self.Load = Ease(self.Load, throttle, dt, if throttle > self.Load then 0.05 else 0.07)
	self.Rpm = Ease(self.Rpm, state.Rpm, dt, 0.015)
	local rpm = math.max(self.Rpm, 300)
	local revs = math.clamp(rpm / math.max(state.MaxRpm, 1), 0, 1)
	local cabin, load = self.Cabin, self.Load

	local above = 1
	while above < #BAND_RPM - 1 and rpm > BAND_RPM[above + 1] do
		above += 1
	end
	local share = math.clamp(math.log(rpm / BAND_RPM[above]) / math.log(BAND_RPM[above + 1] / BAND_RPM[above]), 0, 1)

	local loudness = (0.34 + 0.5 * revs) * (if cutting then 0.7 else 1)
	local places: { [string]: number } = { ["in"] = 0.95 * cabin ^ 0.5, ["out"] = 0.8 * (1 - cabin) ^ 0.5 }
	local kinds: { [string]: number } = { load = load ^ 0.7, coast = 0.6 * (1 - load) ^ 0.7 }
	for place, near in places do
		for kind, part in kinds do
			for band, voice in self.Engine[`{place}-{kind}`] do
				local weight = if band == above then (1 - share) ^ 0.75 elseif band == above + 1 then share ^ 0.75 else 0
				Give(voice, loudness * near * part * weight, rpm / BAND_RPM[band], dt)
			end
		end
	end

	local teeth = TEETH[math.clamp(state.Gear, -1, 6) + 2]
	local rolling = Ramp(math.abs(state.Speed), 1, 12)
	local song = rolling * (0.35 + 0.65 * load) * (0.3 + 0.7 * revs)
	Give(
		self.Loops.whine,
		if teeth > 0 then song * (0.024 + 0.076 * cabin) else 0,
		math.max(rpm / 60 * teeth / WHINE_HERTZ, 0.1),
		dt
	)

	local blown = throttle * math.clamp((rpm - 1500) / 2500, 0, 1)
	self.Boost = Ease(self.Boost, blown, dt, if blown > self.Boost then 0.35 else 0.12)
	Give(self.Loops.turbo, 0.055 * self.Boost ^ 2, 0.55 + 0.75 * self.Boost, dt)
end

function Audio.StepBox(self: Audio, state: Types.CarState, dt: number)
	local cabin, random = self.Cabin, self.Random
	local revs = state.Rpm / math.max(state.MaxRpm, 1)
	if state.Gear ~= self.Gear then
		local up = state.Gear > self.Gear
		self.Gear = state.Gear
		local hard = 0.35 + 0.65 * math.max(self.Pressed, state.Throttle)
		self:Hit(self.Shifts, hard * (0.10 + 0.34 * cabin), random:NextNumber(0.94, 1.05) - 0.08 * cabin)
		if up and hard > 0.8 and revs > 0.6 then
			self:Hit(self.Pops, 0.42 - 0.26 * cabin, random:NextNumber(0.95, 1.08) - 0.15 * cabin)
		elseif not up and revs > 0.55 then
			self:Hit(self.Pops, 0.24 - 0.14 * cabin, random:NextNumber(1.05, 1.2) - 0.15 * cabin)
		end
	end

	-- The foot comes off with the pressure still up. A change of gear is no lift.
	if self.Pressed > 0.55 and state.Throttle < 0.35 then
		if self.Boost > 0.35 and state.SinceShift > 0.2 then
			self:Hit(self.Flutters, self.Boost * (0.24 - 0.06 * cabin), random:NextNumber(0.95, 1.05) - 0.1 * cabin)
			self.Crackle = if revs > 0.6 then 0.9 else 0
		end
		self.Pressed = state.Throttle
	end
	self.Pressed = math.max(state.Throttle, Ease(self.Pressed, state.Throttle, dt, 0.08))

	if self.Crackle > 0 then
		self.Crackle = if state.Throttle > 0.35 then 0 else self.Crackle - dt
		if random:NextNumber() < 1 - math.exp(-5 * dt) then
			local volume = random:NextNumber(0.10, 0.26) * (1 - 0.6 * cabin)
			self:Hit(self.Pops, volume, random:NextNumber(1.05, 1.35) - 0.15 * cabin)
		end
	end
end

function Audio.StepRoad(self: Audio, state: Types.CarState, dt: number)
	local cabin, loops = self.Cabin, self.Loops
	local pace = math.abs(state.Speed)
	local count = math.max(#state.Wheels, 1)
	local asphalt, stones, soil, sliding, rubbing = 0, 0, 0, 0, 0
	-- Of the front and the rear axle.
	local slips, spins = { 0, 0 }, { 0, 0 }
	for index, wheel in state.Wheels do
		if wheel.Grounded then
			if wheel.Surface == "Gravel" then
				stones += 1 / count
			elseif wheel.Surface == "Grass" then
				soil += 1 / count
			else
				asphalt += 1 / count
			end
			sliding += wheel.Slip / count
			local ahead = wheel.SpinSpeed * Vehicle.WheelRadius - state.Speed
			rubbing = math.max(rubbing, math.abs(ahead))
			local axle = if index <= 2 then 1 else 2
			slips[axle] += wheel.Slip / 2
			-- Only while it spins much more than it slides: a drift squeals as it always did.
			local across = state.Velocity:Dot(wheel.Frame.RightVector)
			local straight = ahead ^ 2 / math.max(ahead ^ 2 + across ^ 2, 0.01)
			spins[axle] += Ramp(ahead, SPINS_FROM, SPINS_FULL) * Ramp(straight, 0.5, 1) / 2
		end
	end
	local spin = math.max(spins[1], spins[2])

	-- Cabin air takes the top off, which the mixer can not: inside, the high parts are down and everything turns slower.
	local dull = 1 - 0.18 * cabin
	local fast = math.clamp(pace / 50, 0, 1.2)
	local touch = asphalt + stones + soil
	Give(loops["road-low"], touch * fast ^ 0.8 * (0.20 + 0.20 * cabin), (0.75 + 0.5 * fast) * dull, dt)
	-- On a wet road a tyre that spins hisses more than it squeals.
	local hiss = fast ^ 1.2 * (0.34 - 0.25 * cabin) + spin * (0.3 - 0.08 * cabin)
	Give(loops["road-wet"], asphalt * hiss, (0.8 + 0.3 * fast + 0.15 * spin) * dull, dt)

	-- Slip of the whole car sideways, or of wheels that spin or stand while it moves.
	local moving = math.clamp(math.max(pace, rubbing) / 9, 0, 1)
	local slide = Ramp(sliding, 0.22, 0.85) * moving
	-- One axle that slides or spins alone is heard as well as both.
	local squeal = Ramp(math.max(slips[1], slips[2]), 0.22, 0.85) * moving * (1 - 0.6 * spin)
	Give(loops.skid, squeal * asphalt * (0.38 - 0.117 * cabin), (0.86 + 0.16 * fast + 0.1 * squeal) * dull, dt)
	local churn = math.clamp(fast ^ 0.7 + 0.6 * slide, 0, 1.3)
	Give(loops.gravel, stones * churn * (0.62 - 0.12 * cabin), (0.78 + 0.35 * fast) * dull, dt)
	Give(loops.grass, soil * churn * (0.55 - 0.15 * cabin), (0.8 + 0.35 * fast) * dull, dt)

	Give(loops.wind, fast ^ 2 * (0.24 - 0.06 * cabin), (0.75 + 0.45 * fast) * dull, dt)
	Give(loops["rain-roof"], cabin * 0.15, 1, dt)
	Give(loops["rain-open"], 0.075 - 0.062 * cabin, 1, dt)

	-- Standing water lies where the wheels run. The faster, the more often one meets it.
	if asphalt > 0 and pace > 8 and self.Random:NextNumber() < 1 - math.exp(-0.28 * fast * dt) then
		local volume = self.Random:NextNumber(0.4, 1) * fast * (0.3 - 0.08 * cabin)
		self:Hit(self.Splashes, volume, self.Random:NextNumber(0.9, 1.15) - 0.2 * cabin)
	end
end

-- A sign or a post that the car ran down. One that falls too soon after another waits its turn, the hardest of them.
function Audio.StepStrike(self: Audio, state: Types.CarState, dt: number)
	self.SinceStrike += dt
	self.Struck = math.max(self.Struck, state.Struck)
	-- Half a tick of grace, or the sum of the ticks may miss the time by a hair.
	if self.Struck <= 0 or self.SinceStrike < STRIKE_SECONDS - dt / 2 then
		return
	end
	local cabin, random = self.Cabin, self.Random
	local fast = math.clamp(math.abs(state.Speed) / 32, 0, 1)
	local speed = random:NextNumber(0.94, 1.06) - 0.12 * cabin
	if self.Struck >= SIGN_STRUCK then
		self:Hit(self.Signs, (0.2 + 0.5 * fast) * (1 - 0.15 * cabin), speed)
	else
		local weight = 0.6 + 0.4 * math.min(self.Struck / 0.7, 1)
		self:Hit(self.Posts, weight * (0.12 + 0.28 * fast) * (1 - 0.25 * cabin), speed)
	end
	self.Struck, self.SinceStrike = 0, 0
end

-- A tree of this size starts to come down.
function Audio.Fell(self: Audio, size: number, at: Vector3, volume: number, place: string)
	local falls = if size >= LARGE_FROM then self.LargeFalls else self.SmallFalls
	local single = self:Hit(falls[place], volume, 1)
	if single ~= nil then
		table.insert(self.Falls, { Single = single, At = at, Volume = volume })
	end
end

-- What broke in this tick. All of one kind make one sound that is louder and deeper the more it is, and what comes too
-- soon after another waits and joins the next.
function Audio.StepBreak(self: Audio, state: Types.CarState, dt: number)
	for _, broken in state.Broke do
		local kind = self.Breaks[broken.Sound]
		if kind ~= nil then
			local size = math.clamp(broken.Size, 0, 1)
			-- Even the smallest thing is heard to break.
			kind.Power += math.max(size, 0.1) ^ 2
			if size >= kind.Largest then
				kind.Largest, kind.At = size, broken.At
			end
		end
	end

	-- The car leaves a falling tree behind. Before the new ones, which may take the voice of one that is down.
	for index = #self.Falls, 1, -1 do
		local fall = self.Falls[index]
		if fall.Single.Left <= 0 or fall.Single.Hushed then
			table.remove(self.Falls, index)
		else
			local away = (state.Frame.Position - fall.At).Magnitude
			fall.Single.Sound.Volume = fall.Volume / (1 + away / FALL_HALF)
		end
	end

	local random = self.Random
	local place = if self.Cabin > 0.6 then "In" else "Out"
	local fast = math.clamp(math.abs(state.Speed) / 25, 0, 1)
	-- Several kinds at once share one sound's strength.
	local kinds = 0
	for _, kind in self.Breaks do
		kind.Since += dt
		kinds += if kind.Power > 0 then 1 else 0
	end
	local share = 1 / math.max(kinds, 1) ^ 0.5
	for name, kind in self.Breaks do
		if kind.Power > 0 and kind.Since >= BREAK_SECONDS - dt / 2 then
			local size = math.min(math.sqrt(kind.Power), 1)
			local loud = (0.5 + 0.5 * size) * (0.65 + 0.35 * fast) * share
			local volume = loud * (if place == "In" then kind.InVolume else kind.OutVolume)
			self:Hit(
				if place == "In" then kind.In else kind.Out,
				volume,
				random:NextNumber(0.95, 1.05) * (1.14 - 0.24 * size)
			)
			if name == "Tree" then
				self:Fell(kind.Largest, kind.At, (0.65 + 0.25 * size) * share, place)
			end
			kind.Power, kind.Largest, kind.Since = 0, 0, 0
		end
	end
end

-- A stroke begins where the blade turns back.
function Audio.StepWiper(self: Audio, state: Types.CarState)
	local angle = self.WiperAngle
	if angle == nil then
		return
	end
	local at = angle(state.Seconds)
	local way = if at > self.WiperLast then 1 elseif at < self.WiperLast then -1 else 0
	if way ~= 0 and way ~= self.WiperWay then
		self.WiperWay = way
		self:Hit(self.Wipers, 0.012 + 0.085 * self.Cabin, if way > 0 then 1 else 0.95)
	end
	self.WiperLast = at
end

function Audio.Step(self: Audio, state: Types.CarState, dt: number)
	if self.Resets ~= state.Resets then
		-- Put back at the start: what was going on is over, and the new gear is not a shift.
		self.Resets = state.Resets
		self.Gear = state.Gear
		self.Pressed, self.Boost, self.Crackle, self.Load, self.Struck = 0, 0, 0, 0, 0
		Hush(self.Signs)
		Hush(self.Posts)
		for _, kind in self.Breaks do
			kind.Power, kind.Largest = 0, 0
			Hush(kind.Out)
			Hush(kind.In)
		end
		for _, set in { self.SmallFalls.Out, self.SmallFalls.In, self.LargeFalls.Out, self.LargeFalls.In } do
			Hush(set)
		end
		self.Rpm = state.Rpm
	end
	local inside = if state.View == "Cockpit" then 1 elseif state.View == "Bonnet" then 0.35 else 0
	self.Cabin = Ease(self.Cabin, inside, dt, 0.05)

	-- Before the engine, which lets the turbo's pressure fall: how much of it is left at a lift makes the flutter.
	self:StepBox(state, dt)
	self:StepEngine(state, dt)
	self:StepRoad(state, dt)
	self:StepWiper(state)
	self:StepStrike(state, dt)
	self:StepBreak(state, dt)

	for _, single in self.Singles do
		if single.Left > 0 then
			if single.Hushed then
				single.Sound.Volume *= math.max(1 - dt / single.Left, 0)
			end
			single.Left -= dt
			if single.Left <= 0 then
				-- Not below nothing, or one that has played would go before one that never has.
				single.Left = 0
				single.Sound.Volume = 0
			end
		end
	end
end

return Audio
