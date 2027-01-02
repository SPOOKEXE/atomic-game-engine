--!strict
-- The sounds themselves: loops that fade to a level and follow a place, and one-shots that end by themselves. Nothing
-- here starts, stops or moves at once, and no more than `MOST` sound together.
local SoundService = game:GetService("SoundService")

local Clips = require("./Clips")

local Voices = {}

Voices.MOST = 24
-- Voices that small sounds leave free.
local KEPT = 4
-- Seconds a loop takes from silence to full, and the metres a second its place may glide.
local FADE = 1.6
local GLIDE = 60

type Loop = {
	Name: string,
	Rows: { Sound },
	Part: Part?,
	At: Vector3?,
	-- Where it has glided to on its way to `At`.
	Here: Vector3,
	-- Where its part stands.
	Put: Vector3,
	Level: number,
	Wanted: number,
	Speed: number,
	WantedSpeed: number,
	Written: number,
	-- 1 to fade in the usual time, more to go sooner.
	Haste: number,
}
type Shot = { Row: Sound, Part: Part?, Until: number, Hush: boolean }

local root: Folder? = nil
local groups: { [string]: SoundGroup } = {}
local loops: { [string]: Loop } = {}
local shots: { Shot } = {}
local last: { [string]: number } = {}
local clock = 0
local random = Random.new(17)
local counted = 0

local function row(clip: Clips.Clip, file: string, parent: Instance): Sound
	local sound = Instance.new("Sound")
	sound.Name = file
	sound.SoundId = `demoassets/shared/audio/{clip.Folder or "wild"}/{file}.{clip.Form}`
	sound.SoundGroup = groups[clip.Group]
	sound.RollOffMinDistance = clip.Near
	sound.RollOffMaxDistance = clip.Far
	sound.Parent = parent
	return sound
end

local function emitter(name: string, at: Vector3): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Size = Vector3.new(0.05, 0.05, 0.05)
	part.Anchored = true
	part.CanCollide, part.CanQuery, part.CanTouch = false, false, false
	part.CastShadow = false
	part.Transparency = 1
	part.Position = at
	part.Parent = root :: Folder
	return part
end

-- Makes the groups: `SoundService.WildSound` for all of it, `Beds`, `Life` and `Body` under it.
function Voices.Open()
	if root ~= nil then
		return
	end
	local folder = Instance.new("Folder")
	folder.Name = "WildSound"
	folder.Parent = workspace
	root = folder
	local all = Instance.new("SoundGroup")
	all.Name = "WildSound"
	all.Volume = 1.4
	all.Parent = SoundService
	groups = { All = all }
	for _, name in { "Beds", "Life", "Body" } do
		local group = Instance.new("SoundGroup")
		group.Name = name
		group.Volume = 1
		group.Parent = all
		groups[name] = group
	end
end

function Voices.Close()
	if root ~= nil then
		root:Destroy()
		groups.All:Destroy()
	end
	root = nil
	loops, shots, groups, last = {}, {}, {}, {}
	counted = 0
end

function Voices.Count(): number
	return counted
end

-- How loud a loop should be from now on, 0 to 1 and a little over. One without `at` is a bed that is everywhere: two
-- sides of the same file, far apart in it, so that it is wide.
--
-- @param key  Which loop, so that one clip may sound in two places.
-- @param haste How many times sooner than usual it fades.
function Voices.Hold(key: string, name: string, level: number, at: Vector3?, speed: number?, haste: number?)
	local loop = loops[key]
	if loop == nil then
		if level <= 0 or root == nil then
			return
		end
		local made: Loop = {
			Name = name,
			Rows = {},
			Part = nil,
			At = at,
			Here = at or Vector3.zero,
			Put = at or Vector3.zero,
			Level = 0,
			Wanted = 0,
			Speed = speed or 1,
			WantedSpeed = 1,
			Written = -1,
			Haste = 1,
		}
		loops[key] = made
		loop = made
	end
	-- Another clip under the same key waits until the old one has gone.
	loop.Wanted = if loop.Name == name then math.max(level, 0) else 0
	loop.WantedSpeed = speed or 1
	loop.Haste = haste or 1
	if at ~= nil then
		loop.At = at
	end
end

-- Lets every loop fade whose key begins with `prefix`, except those in `keep`.
function Voices.Release(prefix: string, keep: { [string]: any })
	for key, loop in loops do
		if string.sub(key, 1, #prefix) == prefix and keep[key] == nil then
			loop.Wanted = 0
		end
	end
end

-- Where a sound is put so that it is heard from `at`. The mixer gives what lies straight to one side to that ear alone,
-- which no water and no bird does: heads are small and echoes come from all round. Lifted over the ear, at its true
-- distance, it keeps to its side and the other ear hears it too. What is near is wide, so it is lifted more.
local function heardAt(at: Vector3, near: number, ear: Vector3): Vector3
	local way = at - ear
	local far = way.Magnitude
	if far < 0.2 then
		return at
	end
	local side = 0.4 + 0.4 * math.clamp(far / (2.5 * near), 0, 1)
	return ear + (way.Unit * side + Vector3.new(0, math.sqrt(1 - side * side), 0)).Unit * far
end

local function open(loop: Loop)
	local clip = Clips[loop.Name]
	local at = loop.At
	if at ~= nil then
		loop.Here, loop.Put = at, at
		local part = emitter(loop.Name, at)
		loop.Part = part
		loop.Rows = { row(clip, loop.Name, part) }
	else
		loop.Rows = { row(clip, loop.Name, root :: Folder), row(clip, loop.Name, root :: Folder) }
		loop.Rows[1].Pan, loop.Rows[2].Pan = -0.75, 0.75
	end
	for index, sound in loop.Rows do
		sound.Looped = true
		sound.Volume = 0
		-- The second side runs a hair slower, so the two never fall into step.
		sound.PlaybackSpeed = loop.Speed * (1 - 0.013 * (index - 1))
	end
end

local function shut(loop: Loop)
	for _, sound in loop.Rows do
		sound:Destroy()
	end
	if loop.Part then
		loop.Part:Destroy()
	end
	loop.Rows, loop.Part = {}, nil
end

-- Plays one take of a clip at a place, or everywhere alike without one.
--
-- @return The sound, or nil when voices are short, it is out of earshot, or there is no such clip.
function Voices.Shoot(name: string, at: Vector3?, volume: number, pitch: number, listener: Vector3): Sound?
	local clip = Clips[name]
	if clip == nil or root == nil then
		return nil
	end
	if at ~= nil and (at - listener).Magnitude > clip.Far then
		return nil
	end
	if counted >= (if clip.Small then Voices.MOST - KEPT else Voices.MOST) then
		return nil
	end
	local file = name
	if clip.Takes > 0 then
		local take = random:NextInteger(1, clip.Takes)
		if take == last[name] then
			take = take % clip.Takes + 1
		end
		last[name] = take
		file = `{name}-{take}`
	end
	local part = if at ~= nil then emitter(file, heardAt(at, clip.Near, listener)) else nil
	local sound = row(clip, file, part or (root :: Folder))
	sound.Volume = clip.Volume * volume * random:NextNumber(0.85, 1.05)
	sound.PlaybackSpeed = pitch * (1 + random:NextNumber(-clip.Pitch, clip.Pitch))
	sound:Play()
	-- Its length is not known until the file is here, so this is only the end of waiting for it.
	table.insert(shots, { Row = sound, Part = part, Until = clock + 12, Hush = false })
	counted += 1
	return sound
end

-- Lets a one-shot fall silent in a fifth of a second.
function Voices.Hush(sound: Sound)
	for _, shot in shots do
		if shot.Row == sound then
			shot.Hush = true
		end
	end
end

local function finished(shot: Shot): boolean
	local sound = shot.Row
	if clock > shot.Until then
		return true
	end
	return sound.IsLoaded and not sound.IsPlaying
end

-- Moves everything on by `seconds` for ears at `ear`.
function Voices.Step(seconds: number, ear: Vector3)
	if root == nil then
		return
	end
	clock += seconds
	local voices = 0
	for key, loop in loops do
		local change = seconds / FADE * loop.Haste
		loop.Level += math.clamp(loop.Wanted - loop.Level, -change, change)
		if loop.Level <= 0 and loop.Wanted <= 0 then
			shut(loop)
			loops[key] = nil
			continue
		end
		if #loop.Rows == 0 then
			if counted + (if loop.At then 1 else 2) > Voices.MOST then
				loop.Level = 0
				continue
			end
			open(loop)
		end
		voices += #loop.Rows
		local first = loop.Rows[1]
		if not first.IsLoaded then
			loop.Level = 0
			continue
		end
		if not first.Playing then
			local start = random:NextNumber(0, first.TimeLength)
			for index, sound in loop.Rows do
				sound.TimePosition = (start + (index - 1) * 0.47 * first.TimeLength) % first.TimeLength
				sound:Play()
			end
		end
		-- Two sides that disagree add up as power does.
		local volume = Clips[loop.Name].Volume * loop.Level * (if #loop.Rows == 2 then 0.71 else 1)
		if math.abs(volume - loop.Written) > 0.0015 or (volume == 0) ~= (loop.Written == 0) then
			loop.Written = volume
			for _, sound in loop.Rows do
				sound.Volume = volume
			end
		end
		local slide = (loop.WantedSpeed - loop.Speed) * math.min(1, seconds * 1.5)
		if math.abs(loop.WantedSpeed - loop.Speed) > 0.004 then
			loop.Speed += slide
			for index, sound in loop.Rows do
				sound.PlaybackSpeed = loop.Speed * (1 - 0.013 * (index - 1))
			end
		end
		local part, at = loop.Part, loop.At
		if part ~= nil and at ~= nil then
			local way = at - loop.Here
			local far = way.Magnitude
			if far > 400 then
				loop.Here = at
			elseif far > 0.05 then
				loop.Here += way * math.min(1, math.max(GLIDE / far, 2) * seconds)
			end
			local put = heardAt(loop.Here, Clips[loop.Name].Near, ear)
			if (put - loop.Put).Magnitude > 0.02 then
				loop.Put, part.Position = put, put
			end
		end
	end
	for index = #shots, 1, -1 do
		local shot = shots[index]
		if shot.Hush then
			shot.Row.Volume = math.max(shot.Row.Volume - seconds * 5 * Clips[string.gsub(shot.Row.Name, "%-%d+$", "")].Volume, 0)
			if shot.Row.Volume <= 0 then
				shot.Until = 0
			end
		end
		if finished(shot) then
			shot.Row:Destroy()
			if shot.Part then
				shot.Part:Destroy()
			end
			table.remove(shots, index)
		else
			voices += 1
		end
	end
	counted = voices
end

-- Moves every place after the world's zero has moved. The engine moves the parts.
function Voices.Shift(delta: Vector3)
	for _, loop in loops do
		if loop.At then
			loop.At += delta
			loop.Here += delta
			loop.Put += delta
		end
	end
end

-- What sounds now, as "name level" for loops and "name" for one-shots, sorted.
function Voices.List(): { string }
	local out: { string } = {}
	for _, loop in loops do
		if loop.Level > 0 then
			table.insert(out, string.format("%s %.2f", loop.Name, loop.Level))
		end
	end
	for _, shot in shots do
		table.insert(out, shot.Row.Name)
	end
	table.sort(out)
	return out
end

return Voices
