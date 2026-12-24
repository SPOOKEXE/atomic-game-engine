--!strict
-- Where the camera of a shot is at a moment, from the shot's keys and nothing else.
local Types = require(script.Parent.Types)

export type View = { Frame: CFrame, Fov: number, Focus: number }

local CameraPath = {}

-- How a value goes through its keys at key `index`, in units per shot: the slope between
-- the neighbours. At either end it is that of the first or last stretch, so a shot of two
-- keys moves evenly and is still moving at both cuts.
local function slope<T>(keys: { Types.CameraKey }, index: number, read: (Types.CameraKey) -> any): any
	local before, after = math.max(index - 1, 1), math.min(index + 1, #keys)
	return (read(keys[after]) - read(keys[before])) / math.max(keys[after].At - keys[before].At, 1e-6)
end

-- A cubic through the keys that has no corner in it, for a number or a vector.
local function through(keys: { Types.CameraKey }, index: number, at: number, read: (Types.CameraKey) -> any): any
	local from, to = keys[index], keys[index + 1]
	if to == nil then
		return read(from)
	end
	local length = math.max(to.At - from.At, 1e-6)
	local t = math.clamp((at - from.At) / length, 0, 1)
	local t2, t3 = t * t, t * t * t
	return read(from) * (2 * t3 - 3 * t2 + 1)
		+ slope(keys, index, read) * (length * (t3 - 2 * t2 + t))
		+ read(to) * (3 * t2 - 2 * t3)
		+ slope(keys, index + 1, read) * (length * (t3 - t2))
end

local function eyeOf(key: Types.CameraKey): any
	return key.Eye
end
local function aimOf(key: Types.CameraKey): any
	return key.Aim
end
local function fovOf(key: Types.CameraKey): any
	return key.Fov
end
local function rollOf(key: Types.CameraKey): any
	return key.Roll or 0
end
local function focusOf(key: Types.CameraKey): any
	return key.Focus or (key.Aim - key.Eye).Magnitude
end

-- Three slow waves whose lengths share no beat, so the hand never seems to repeat. The
-- fastest is under two a second: any faster looks like an engine and not a hand.
local function sway(seconds: number, seed: number): number
	return math.sin(seconds * 1.9 + seed * 7.1) * 0.5
		+ math.sin(seconds * 4.3 + seed * 3.7) * 0.3
		+ math.sin(seconds * 9.7 + seed * 5.3) * 0.2
end

-- @param shot The shot, its keys in order of `At`.
-- @param seconds Seconds into it.
-- @param hand Degrees the hand that holds the camera turns it by, 0 for none.
function CameraPath.At(shot: Types.Shot, seconds: number, hand: number): View
	local keys = shot.Keys
	local at = math.clamp(seconds / shot.Seconds, 0, 1)
	local index = 1
	while index < #keys - 1 and keys[index + 1].At <= at do
		index += 1
	end
	local eye: Vector3, aim: Vector3 = through(keys, index, at, eyeOf), through(keys, index, at, aimOf)
	local roll: number = through(keys, index, at, rollOf)
	local seed = shot.Id
	local held = CFrame.lookAt(eye, aim)
		* CFrame.Angles(
			math.rad(sway(seconds, seed) * hand),
			math.rad(sway(seconds, seed + 20) * hand),
			math.rad(sway(seconds, seed + 40) * hand * 0.5 - roll)
		)
	return {
		Frame = held,
		Fov = through(keys, index, at, fovOf),
		Focus = math.max(through(keys, index, at, focusOf), 0.05),
	}
end

-- Where a cue has the astronaut, in set space.
--
-- @return The clip, its second and the frame, or nil for a shot without an astronaut.
function CameraPath.CueAt(shot: Types.Shot, seconds: number): (string?, number, CFrame)
	local cues = shot.Cues
	if cues == nil or #cues == 0 then
		return nil, 0, CFrame.identity
	end
	local index = 1
	while index < #cues and cues[index + 1].At <= seconds do
		index += 1
	end
	local cue = cues[index]
	local ends = if index < #cues then cues[index + 1].At else shot.Seconds
	local since = math.max(seconds - cue.At, 0)
	local share = math.clamp(since / math.max(ends - cue.At, 1e-6), 0, 1)
	local frame = if cue.To ~= nil then cue.From:Lerp(cue.To, share) else cue.From
	-- The clip goes on from the cues before that play the same one.
	local second = since * (cue.Speed or 1)
	for earlier = index - 1, 1, -1 do
		local passed = cues[earlier]
		if passed.Clip ~= cue.Clip then
			break
		end
		second += (cues[earlier + 1].At - passed.At) * (passed.Speed or 1)
	end
	return cue.Clip, second, frame
end

return CameraPath
