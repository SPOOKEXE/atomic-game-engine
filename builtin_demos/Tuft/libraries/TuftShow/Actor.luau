--!strict
-- Plays the cues of a shot on Tuft: where the feet are, which clip, how far into it, and the blend from
-- one clip to the next. Everything follows from the shot and its clock, so any moment can be shown again.

local Types = require(script.Parent.Types)

local Actor = {}

local BLEND_SECONDS = 0.15

-- Metres one second of a clip goes, for the clips that keep step with the ground. `TuftCritter` can say
-- its own in a table `Paces`.
local PACES: { [string]: number } = { Run = 3, Sprint = 5, ArmsOut = 3, Wade = 1.2, Climb = 0.8 }
-- In the air nothing speeds up along the arc: the way over the ground is even and the fall does the rest.
local AIRBORNE: { [string]: boolean } =
	{ Jump = true, LeapWide = true, AirStroke = true, Fall = true, Bounce = true, HopStone = true, CatchAcorn = true, Dive = true }

type Track = {
	Cue: Types.Cue,
	Way: Spline?,
	Length: number,
	-- Distances along the way at even steps over the ground, for a clip in the air.
	Even: { number }?,
	Turned: boolean,
	-- The clip's own time when the cue starts: a run goes on in step from one cue to the next.
	Phase: number,
	Pace: number?,
}
export type Score = { Tracks: { Track }, Origin: CFrame, Blinks: { number } }

local EVEN_STEPS = 32

local function evenOverGround(way: Spline, length: number): { number }?
	local travelled = { 0 }
	local last = way:PositionAtDistance(0)
	for step = 1, EVEN_STEPS do
		local here = way:PositionAtDistance(length * step / EVEN_STEPS)
		travelled[step + 1] = travelled[step] + ((here - last) * Vector3.new(1, 0, 1)).Magnitude
		last = here
	end
	local across = travelled[EVEN_STEPS + 1]
	-- Straight up or straight down has no ground to be even over.
	if across < length * 0.2 then
		return nil
	end
	local even = {}
	local step = 1
	for index = 0, EVEN_STEPS do
		local wanted = across * index / EVEN_STEPS
		while step < EVEN_STEPS and travelled[step + 1] < wanted do
			step += 1
		end
		local span = travelled[step + 1] - travelled[step]
		local part = if span > 0 then (wanted - travelled[step]) / span else 0
		even[index + 1] = length * (step - 1 + part) / EVEN_STEPS
	end
	return even
end

-- How much of a cue's way is done after `seconds`, 0 to 1, with its soft start and end.
local function progress(cue: Types.Cue, seconds: number): number
	local total = math.max(cue.Seconds, 1e-3)
	local rise, rest = cue.EaseIn or 0, cue.EaseOut or 0
	local soft = rise + rest
	if soft > total then
		rise, rest = rise * total / soft, rest * total / soft
	end
	local top = 1 / (total - (rise + rest) / 2)
	local now = math.clamp(seconds, 0, total)
	if now < rise then
		return top * now * now / (2 * rise)
	elseif now > total - rest and rest > 0 then
		local left = total - now
		return 1 - top * left * left / (2 * rest)
	end
	return top * (now - rise / 2)
end

local function distanceAt(track: Track, seconds: number): number
	local done = progress(track.Cue, seconds)
	local even = track.Even
	if even == nil then
		return done * track.Length
	end
	local at = done * EVEN_STEPS
	local index = math.min(math.floor(at), EVEN_STEPS - 1)
	return even[index + 1] + (even[index + 2] - even[index + 1]) * (at - index)
end

-- The clip's own time so many seconds into the cue.
local function clipSeconds(track: Track, seconds: number): number
	local pace = track.Pace
	if pace ~= nil then
		return track.Phase + distanceAt(track, seconds) / pace
	end
	return track.Phase + seconds * (track.Cue.Speed or 1)
end

local LEVEL = Vector3.new(1, 0, 1)

-- Where the feet are in the set, so many seconds into the cue.
local function feetOf(track: Track, seconds: number): CFrame
	local frames = track.Cue.Path
	local way = track.Way
	if way == nil then
		return frames[1]
	end
	local distance = distanceAt(track, seconds)
	local place = way:PositionAtDistance(distance)
	if track.Turned then
		local at = way:ParameterAtDistance(distance) * (#frames - 1)
		local index = math.clamp(math.floor(at), 0, #frames - 2)
		local turn = frames[index + 1].Rotation:Lerp(frames[index + 2].Rotation, at - index)
		return CFrame.new(place) * turn
	end
	-- Over a step's length, so a bend turns Tuft and a wrinkle in the way does not.
	local reach = math.min(0.25, track.Length / 4)
	local ahead = way:PositionAtDistance(math.min(distance + reach, track.Length))
	local behind = way:PositionAtDistance(math.max(distance - reach, 0))
	local facing = (ahead - behind) * LEVEL
	if facing.Magnitude < 1e-3 then
		facing = (frames[#frames].Position - frames[1].Position) * LEVEL
	end
	if facing.Magnitude < 1e-3 then
		return CFrame.new(place)
	end
	return CFrame.lookAlong(place, facing.Unit)
end

-- When Tuft blinks in a shot that does not say so: at a moment of its own in every shot, and then every
-- 2.9 seconds. A cut in a blink would leave Tuft with shut eyes in the last picture one sees.
local function blinksOf(shot: Types.Shot): { number }
	if shot.Blinks ~= nil then
		return shot.Blinks
	end
	local blinks = {}
	for at = 0.9 + shot.Id * 0.37 % 0.5, shot.Seconds - 0.6, 2.9 do
		table.insert(blinks, at)
	end
	return blinks
end

-- Reads a shot's cues once. `paces` are the critter's own, when it says them.
function Actor.Read(shot: Types.Shot, origin: CFrame, paces: { [string]: number }?): Score
	local tracks: { Track } = {}
	for index, cue in shot.Cues do
		local points, turned = {}, false
		for _, frame in cue.Path do
			table.insert(points, frame.Position)
			turned = turned or not frame.Rotation:FuzzyEq(CFrame.identity, 1e-4)
		end
		local way = if #points > 1 then Spline.new(points) else nil
		local length = if way ~= nil then way.Length else 0
		if length < 1e-3 then
			way = nil
		end
		local track: Track = {
			Cue = cue,
			Way = way,
			Length = length,
			Turned = turned,
			Phase = 0,
			Pace = if cue.Speed == nil and way ~= nil then (paces and paces[cue.Clip]) or PACES[cue.Clip] else nil,
		}
		if way ~= nil and AIRBORNE[cue.Clip] then
			track.Even = evenOverGround(way, length)
		end
		local before = tracks[index - 1]
		if before ~= nil and before.Cue.Clip == cue.Clip then
			track.Phase = clipSeconds(before, cue.At - before.Cue.At)
		end
		table.insert(tracks, track)
	end
	return { Tracks = tracks, Origin = origin, Blinks = blinksOf(shot) }
end

local function trackAt(score: Score, seconds: number): number
	local found = 1
	for index, track in score.Tracks do
		if track.Cue.At <= seconds then
			found = index
		end
	end
	return found
end

-- Where Tuft's feet are in the set at a moment of the shot, or nil in a shot without Tuft.
function Actor.Feet(score: Score, seconds: number): CFrame?
	local index = trackAt(score, seconds)
	local track = score.Tracks[index]
	return if track ~= nil then feetOf(track, seconds - track.Cue.At) else nil
end

local function boneFrames(bones: { Bone }): { CFrame }
	local frames: { CFrame } = {}
	for index, bone in bones do
		frames[index] = bone.Transform
	end
	return frames
end

-- The face and the gaze a cue asks for. They are part of the next pose, so they are set before it.
local function express(critter: Types.Critter, score: Score, cue: Types.Cue, eye: Vector3)
	critter.Face(cue.Face or "Neutral", cue.FaceAmount or (if cue.Face ~= nil then 1 else 0))
	local gaze = cue.LookAt
	critter.Look(if gaze == nil then nil elseif type(gaze) == "string" then eye else score.Origin:PointToWorldSpace(gaze :: Vector3))
end

-- Whether two cues hold Tuft in different ways, so that the bones must be led over from one to the other.
local function unlike(one: Types.Cue, other: Types.Cue): boolean
	return one.Clip ~= other.Clip or one.Face ~= other.Face or one.FaceAmount ~= other.FaceAmount or one.LookAt ~= other.LookAt
end

-- Puts Tuft where the shot wants it. `bones` are the critter's, for the blend: both clips are posed and
-- the bones meet in between, so a critter needs no blending of its own.
function Actor.Play(score: Score, critter: Types.Critter, bones: { Bone }, seconds: number, eye: Vector3)
	local index = trackAt(score, seconds)
	local track = score.Tracks[index]
	if track == nil then
		return
	end
	local cue = track.Cue
	local inCue = math.max(seconds - cue.At, 0)
	local feet = feetOf(track, inCue)
	local before = score.Tracks[index - 1]
	local weight = 1
	if before ~= nil and inCue < BLEND_SECONDS then
		local linear = inCue / BLEND_SECONDS
		weight = linear * linear * (3 - 2 * linear)
		local turn = feetOf(before, seconds - before.Cue.At).Rotation:Lerp(feet.Rotation, weight)
		feet = CFrame.new(feet.Position) * turn
	end
	local world = score.Origin * feet
	local blink = critter.Blink
	if blink ~= nil then
		local from = math.huge
		for _, at in score.Blinks do
			from = math.min(from, math.abs(seconds - at))
		end
		blink(from)
	end

	if before ~= nil and weight < 1 and #bones > 0 and unlike(before.Cue, cue) then
		express(critter, score, before.Cue, eye)
		critter.Pose(before.Cue.Clip, clipSeconds(before, seconds - before.Cue.At), world)
		local from = boneFrames(bones)
		express(critter, score, cue, eye)
		critter.Pose(cue.Clip, clipSeconds(track, inCue), world)
		for bone, frame in from do
			bones[bone].Transform = frame:Lerp(bones[bone].Transform, weight)
		end
	else
		express(critter, score, cue, eye)
		critter.Pose(cue.Clip, clipSeconds(track, inCue), world)
	end
end

return Actor
