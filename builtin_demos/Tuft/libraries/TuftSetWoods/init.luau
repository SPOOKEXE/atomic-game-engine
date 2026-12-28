--!strict
-- The wood: a path that climbs under old trees (shot 5), a stream that runs out to the evening sea
-- (shot 8), and a river with stepping stones (shot 10).
--
-- The three places stand side by side, three hundred metres apart, each laid out for its own camera.

local Acts = require(script.Acts)
local Kit = require(script.Kit)
local Path = require(script.Path)
local River = require(script.River)
local Stream = require(script.Stream)
local Types = require(script.Parent.TuftShow.Types)

-- The film looks its clips up by name.
Acts.Join()

local PLACES: { Kit.Place } = { Path, Stream, River }

local shots: { Types.Shot } = {}
local steps: { [number]: (seconds: number) -> () } = {}

-- A shot told in a place's own metres, told in the set's.
local function moved(shot: Types.Shot, by: Vector3): Types.Shot
	for _, key in shot.Keys do
		key.Eye += by
		key.Aim += by
	end
	for _, cue in shot.Cues do
		local path: { CFrame } = {}
		for index, frame in cue.Path do
			path[index] = frame + by
		end
		cue.Path = path
		if typeof(cue.LookAt) == "Vector3" then
			cue.LookAt = (cue.LookAt :: Vector3) + by
		end
	end
	return shot
end

-- The shots stand on the land, so they are known once it is made.
local function build(parent: Instance, origin: CFrame)
	for _, place in PLACES do
		local shot = moved(place.Build(parent, origin * CFrame.new(place.At)), place.At)
		table.insert(shots, shot)
		if place.Step then
			steps[shot.Id] = place.Step
		end
	end
end

local function step(shot: number, seconds: number)
	local move = steps[shot]
	if move ~= nil then
		move(seconds)
	end
end

return { Name = "Woods", Build = build, Shots = shots, Step = step } :: Types.SetModule
