--!strict
-- All that is heard in the ice palace: two air beds that change over at the doors, wind in the doorway, fires, humming
-- crystal, now and then the ice settling, and the sounds the player and the queen make.
--
-- `local sound = Sound.new(workspace, Layout.SCALE)` on the client, then `sound:Step(camera.CFrame.Position, dt)` every
-- frame. Places are the brief's metres times `scale`, round the world origin. DemoAssets/throne-audio/source makes the files.
-- The engine begins a sound a tenth of a second after `Play`, so call it that much before the picture where they must meet.

local Sound = {}
Sound.__index = Sound

local PREFIX = "demoassets/throne-audio/"
local VOICES = 12 -- all that may sound at once
local KEPT = 3 -- voices that steps, cloth and settling ice leave free for magic
local BED_APART = 11 -- seconds between the two sides of an air bed: one mono file, wide because its sides never agree

type Clip = {
	Takes: number, -- 0 for one file without a number
	Volume: number,
	Near: number, -- metres of full loudness
	Far: number, -- metres where it is silent
	Pitch: number, -- the most it is tuned up or down
	Small: boolean?, -- gives way when voices are short
	Duck: number?, -- what is left of the air beds while it sounds
}

local CLIPS: { [string]: Clip } = {
	["step-ice"] = { Takes = 6, Volume = 0.55, Near = 5, Far = 32, Pitch = 0.08, Small = true },
	["step-carpet"] = { Takes = 4, Volume = 0.36, Near = 5, Far = 24, Pitch = 0.08, Small = true },
	["cloth"] = { Takes = 3, Volume = 0.13, Near = 5, Far = 18, Pitch = 0.1, Small = true },
	["ice-creak"] = { Takes = 4, Volume = 0.95, Near = 9, Far = 60, Pitch = 0.18, Small = true },
	["ice-crack"] = { Takes = 3, Volume = 0.8, Near = 9, Far = 70, Pitch = 0.14, Small = true },
	["crystal-chime"] = { Takes = 6, Volume = 0.3, Near = 8, Far = 50, Pitch = 0.004, Small = true },
	["rune-wake"] = { Takes = 0, Volume = 0.35, Near = 8, Far = 50, Pitch = 0.03 },
	["cast-rise"] = { Takes = 0, Volume = 0.65, Near = 10, Far = 70, Pitch = 0.03 },
	["cast-burst"] = { Takes = 0, Volume = 1.4, Near = 14, Far = 90, Pitch = 0.05, Duck = 0.45 },
	["shard-fly"] = { Takes = 3, Volume = 0.36, Near = 6, Far = 40, Pitch = 0.12 },
	["freeze-spread"] = { Takes = 0, Volume = 0.6, Near = 9, Far = 55, Pitch = 0.06 },
}

type Place = { File: string, At: Vector3, Volume: number, Near: number, Far: number, Speed: number }

-- Loops that stand somewhere. The two fires run at speeds that never fall into step.
local PLACES: { Place } = {
	{ File = "wind-door", At = Vector3.new(0, 5, 19), Volume = 0.75, Near = 5, Far = 24, Speed = 1 },
	{ File = "brazier", At = Vector3.new(-3.2, 1.3, -9.5), Volume = 1, Near = 4, Far = 19, Speed = 0.94 },
	{ File = "brazier", At = Vector3.new(3.2, 1.3, -9.5), Volume = 1, Near = 4, Far = 19, Speed = 1.05 },
	{ File = "crystal-hum", At = Vector3.new(0, 8, 0), Volume = 0.42, Near = 6, Far = 17, Speed = 1 },
	{ File = "crystal-hum", At = Vector3.new(0, 1, 42), Volume = 0.34, Near = 5, Far = 17, Speed = 0.89 },
}
local BED_VOLUME = 0.42
local BED_THRONE, BED_HALL = 15, 23 -- metres along z between which one air gives way to the other

type Loop = {
	Row: Sound,
	Volume: number,
	Speed: number,
	Phase: number,
	Start: number, -- seconds into the file; negative for anywhere
	Level: number, -- 0..1, follows what it should be slowly, so nothing starts or stops with a click
	At: Vector3?, -- none for a bed
	Far: number,
	Throne: boolean,
}

type Take = { Row: Sound, Part: Part }

type Fields = {
	Root: Folder,
	Scale: number,
	Random: Random,
	Loops: { Loop },
	Takes: { [string]: { Take } },
	Last: { [string]: number },
	Clock: number,
	Tuned: number,
	NextCreak: number,
	NextChime: number,
	Duck: number,
}

export type IceSound = typeof(setmetatable({} :: Fields, Sound))
export type Surface = "Ice" | "Carpet"

local function emitter(name: string, at: Vector3, parent: Instance): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = Vector3.new(0.05, 0.05, 0.05)
	part.Position = at
	part.Anchored = true
	part.CanCollide, part.CanQuery, part.CanTouch = false, false, false
	part.CastShadow = false
	part.Transparency = 1
	part.Parent = parent
	return part
end

local function row(file: string, parent: Instance): Sound
	local sound = Instance.new("Sound")
	sound.Name = file
	sound.SoundId = `{PREFIX}{file}.wav`
	sound.Volume = 0
	sound.Parent = parent
	return sound
end

-- Makes every Sound at once, silent, so the client fetches all files before the first one is wanted.
function Sound.new(parent: Instance, scale: number): IceSound
	local random = Random.new()
	local root = Instance.new("Folder")
	root.Name = "IceThroneSound"
	root.Parent = parent

	local loops: { Loop } = {}
	local function loop(file: string, volume: number, speed: number, place: Place?): Loop
		local at = if place then place.At * scale else nil
		local sound = row(file, if at then emitter(file, at, root) else root)
		sound.Looped = true
		sound.PlaybackSpeed = speed
		if place then
			sound.RollOffMinDistance, sound.RollOffMaxDistance = place.Near * scale, place.Far * scale
		end
		local made: Loop = {
			Row = sound,
			Volume = volume,
			Speed = speed,
			Phase = random:NextNumber(0, 2 * math.pi),
			Start = -1,
			Level = 0,
			At = at,
			Far = if place then place.Far * scale else 0,
			Throne = file == "air-throne",
		}
		table.insert(loops, made)
		return made
	end
	for _, file in { "air-hall", "air-throne" } do
		for side = 0, 1 do
			local bed = loop(file, BED_VOLUME, 1)
			bed.Row.Pan = if side == 0 then -0.8 else 0.8
			bed.Start = side * BED_APART
		end
	end
	for _, place in PLACES do
		loop(place.File, place.Volume, place.Speed, place)
	end

	local takes: { [string]: { Take } } = {}
	for name, clip in CLIPS do
		local list: { Take } = {}
		for index = 1, math.max(clip.Takes, 1) do
			local file = if clip.Takes == 0 then name else `{name}-{index}`
			local part = emitter(file, Vector3.zero, root)
			local sound = row(file, part)
			sound.RollOffMinDistance, sound.RollOffMaxDistance = clip.Near * scale, clip.Far * scale
			table.insert(list, { Row = sound, Part = part })
		end
		takes[name] = list
	end

	local fields: Fields = {
		Root = root,
		Scale = scale,
		Random = random,
		Loops = loops,
		Takes = takes,
		Last = {},
		Clock = 0,
		Tuned = 0,
		NextCreak = random:NextNumber(6, 14),
		NextChime = random:NextNumber(3, 8),
		Duck = 1,
	}
	return setmetatable(fields, Sound)
end

-- How many voices sound now, loops too.
function Sound.Voices(self: IceSound): number
	local count = 0
	for _, loop in self.Loops do
		if loop.Row.IsPlaying then
			count += 1
		end
	end
	for _, list in self.Takes do
		for _, take in list do
			if take.Row.IsPlaying then
				count += 1
			end
		end
	end
	return count
end

-- Plays `name` ("ice-creak" for any of its takes, "ice-creak-2" for that one) at a world position, or everywhere alike
-- without one. `volume` multiplies its place in the mix. A sound that has not arrived yet or finds no voice is left out.
function Sound.Play(self: IceSound, name: string, at: Vector3?, volume: number?)
	local family, chosen = name, 0
	if not CLIPS[name] then
		local base, number = string.match(name, "^(.+)%-(%d+)$")
		family, chosen = base or name, tonumber(number) or 0
	end
	local clip = CLIPS[family]
	assert(clip and chosen <= clip.Takes, `no sound named '{name}'`)

	if self:Voices() >= (if clip.Small then VOICES - KEPT else VOICES) then
		return
	end
	local free: { number } = {}
	for index, take in self.Takes[family] do
		local wanted = chosen == 0 or chosen == index
		if wanted and take.Row.IsLoaded and not take.Row.IsPlaying then
			table.insert(free, index)
		end
	end
	if #free == 0 then
		return
	end
	local pick = self.Random:NextInteger(1, #free)
	if free[pick] == self.Last[family] and #free > 1 then
		pick = pick % #free + 1
	end
	self.Last[family] = free[pick]

	local take = self.Takes[family][free[pick]]
	local sound = take.Row
	if at then
		take.Part.Position = at
	end
	sound.Parent = if at then take.Part else self.Root
	sound.Volume = clip.Volume * (volume or 1) * self.Random:NextNumber(0.88, 1.06)
	sound.PlaybackSpeed = 1 + self.Random:NextNumber(-clip.Pitch, clip.Pitch)
	sound:Play()
	if clip.Duck then
		self.Duck = math.min(self.Duck, clip.Duck)
	end
end

-- One foot coming down. Now and then the gown is heard with it.
function Sound.Footstep(self: IceSound, at: Vector3, surface: Surface)
	self:Play(if surface == "Carpet" then "step-carpet" else "step-ice", at)
	if self.Random:NextNumber() < 0.3 then
		self:Play("cloth", at + Vector3.new(0, 0.8 * self.Scale, 0))
	end
end

-- A place in the vault, `near` to `far` metres from the listener and inside the walls.
local function overhead(self: IceSound, listener: Vector3, near: number, far: number, low: number, high: number): Vector3
	local turn, reach = self.Random:NextNumber(0, 2 * math.pi), self.Random:NextNumber(near, far)
	local x = math.clamp(listener.X / self.Scale + math.cos(turn) * reach, -13, 13)
	local z = math.clamp(listener.Z / self.Scale + math.sin(turn) * reach, -19, 91)
	return Vector3.new(x, listener.Y / self.Scale + self.Random:NextNumber(low, high), z) * self.Scale
end

local function stepLoop(self: IceSound, loop: Loop, listener: Vector3, throne: number, dt: number)
	local target = 1
	if loop.At then
		target = if (listener - loop.At).Magnitude < loop.Far then 1 else 0
	else
		-- Equal power, so the change over is neither a dip nor a bump.
		target = if loop.Throne then math.sin(throne * math.pi / 2) else math.cos(throne * math.pi / 2)
		if target < 0.01 then
			target = 0
		end
	end
	loop.Level += math.clamp(target - loop.Level, -dt / 1.5, dt / 1.5)

	local sound = loop.Row
	if loop.Level <= 0 then
		if sound.IsPlaying then
			sound:Stop()
		end
		return
	end
	-- A slow breath of its own hides how short the smaller loops are.
	local breath = 0.86 + 0.14 * math.sin(self.Clock * 0.37 * loop.Speed + loop.Phase)
	local volume = loop.Volume * loop.Level * (if loop.At then breath else self.Duck)
	if math.abs(volume - sound.Volume) > 0.001 or (volume == 0) ~= (sound.Volume == 0) then
		sound.Volume = volume
	end
	if not sound.IsPlaying and sound.IsLoaded then
		loop.Level, sound.Volume = 0, 0
		sound:Play()
		sound.TimePosition = if loop.Start >= 0 then loop.Start else self.Random:NextNumber(0, sound.TimeLength * 0.95)
	end
end

-- Moves everything on by `dt` seconds for ears at `listener`.
function Sound.Step(self: IceSound, listener: Vector3, dt: number)
	dt = math.min(dt, 0.1)
	self.Clock += dt
	self.Duck = math.min(1, self.Duck + dt * 0.5)

	local z = listener.Z / self.Scale
	local throne = math.clamp((BED_HALL - z) / (BED_HALL - BED_THRONE), 0, 1)
	for _, loop in self.Loops do
		stepLoop(self, loop, listener, throne, dt)
	end

	-- The placed loops also drift in pitch, a few times a second: that is all the ear needs.
	if self.Clock - self.Tuned > 0.25 then
		self.Tuned = self.Clock
		for _, loop in self.Loops do
			if loop.At and loop.Row.IsPlaying then
				local drift = if loop.Row.Name == "crystal-hum" then 0.008 else 0.06
				loop.Row.PlaybackSpeed = loop.Speed * (1 + drift * math.sin(self.Clock * 0.23 + loop.Phase * 2))
			end
		end
	end

	if self.Clock > self.NextCreak then
		self.NextCreak = self.Clock + self.Random:NextNumber(14, 38)
		local name = if self.Random:NextNumber() < 0.7 then "ice-creak" else "ice-crack"
		self:Play(name, overhead(self, listener, 7, 24, 2, 11), self.Random:NextNumber(0.5, 1))
	end
	if self.Clock > self.NextChime then
		-- Often a second one answers the first, as hung crystals touch in pairs.
		local answer = self.Random:NextNumber() < 0.4
		self.NextChime = self.Clock + (if answer then self.Random:NextNumber(0.25, 0.9) else self.Random:NextNumber(7, 19))
		self:Play("crystal-chime", overhead(self, listener, 4, 16, 4, 10), self.Random:NextNumber(0.4, 1))
	end
end

return Sound
