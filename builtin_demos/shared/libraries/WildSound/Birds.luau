--!strict
-- The birds round the ear: each sits in a real crown, sings, rests, and after a while flies to another. One falls silent
-- and leaves when somebody comes near, and all of them do in the rain. Gulls hang over the water's edge instead.
local Choose = require("./Choose")
local Senses = require("./Senses")
local Voices = require("./Voices")

local Birds = {}

-- Metres at which a bird leaves, and how far away the next one may sit.
local SHY = 9
local FARTHEST = 95
-- And at which nobody listens to it any more.
local LOST = 200

type Bird = { Kind: string, At: Vector3, Next: number, Songs: number, Row: Sound? }

local flock: { Bird } = {}
local random = Random.new(29)
local clock = 0

-- Seconds a bird rests between two songs.
local REST: { [string]: NumberRange } = {
	chaffinch = NumberRange.new(5, 11),
	tit = NumberRange.new(3, 8),
	wren = NumberRange.new(6, 13),
	robin = NumberRange.new(3, 7),
	blackbird = NumberRange.new(3, 7),
	cuckoo = NumberRange.new(6, 25),
	woodpecker = NumberRange.new(9, 26),
	pigeon = NumberRange.new(9, 24),
	crow = NumberRange.new(8, 25),
	gull = NumberRange.new(3, 11),
	owl = NumberRange.new(12, 35),
}

function Birds.Reset()
	flock = {}
	clock = 0
end

-- These carry far, so they sit far: heard over the near ones, not among them.
local AFAR = { cuckoo = true, crow = true, owl = true, woodpecker = true, pigeon = true }

local function perch(kind: string, ear: Vector3): Vector3?
	local sensed = Senses.Now()
	if kind == "gull" then
		local sea = sensed.Sea
		if sea == nil then
			return nil
		end
		local out = Vector3.new(random:NextNumber(-45, 45), random:NextNumber(8, 24), random:NextNumber(-45, 45))
		return sea.Position + out
	end
	if AFAR[kind] and (kind == "crow" or #sensed.Crowns > 0) then
		local angle, far = random:NextNumber(0, 2 * math.pi), random:NextNumber(40, FARTHEST)
		return ear + Vector3.new(math.cos(angle) * far, random:NextNumber(6, 16), math.sin(angle) * far)
	end
	for _ = 1, 6 do
		if #sensed.Crowns == 0 then
			return nil
		end
		local crown = sensed.Crowns[random:NextInteger(1, #sensed.Crowns)]
		local free = (crown.Position - ear).Magnitude > SHY + 4
		for _, other in flock do
			free = free and (other.At - crown.Position).Magnitude > 7
		end
		if free then
			return crown.Position
		end
	end
	return nil
end

-- A few times a second.
function Birds.Step(seconds: number, ear: Vector3, place: Choose.Place)
	clock += seconds
	local weights = Choose.Birds(place)
	local wanted = Choose.Flock(place)
	for index = #flock, 1, -1 do
		local bird = flock[index]
		local close = bird.Kind ~= "gull" and (bird.At - ear).Magnitude < SHY
		local lost = (bird.At - ear).Magnitude > LOST
		if close or lost or weights[bird.Kind] == nil or bird.Songs <= 0 then
			-- A song that has begun ends where it is, unless somebody walks up to it.
			if close and bird.Row ~= nil and bird.Row.Parent ~= nil then
				Voices.Hush(bird.Row)
			end
			table.remove(flock, index)
		elseif clock >= bird.Next then
			local loud = 1 - 0.75 * place.Roof
			bird.Row = Voices.Shoot(bird.Kind, bird.At, loud, 1, ear)
			local rest = REST[bird.Kind]
			bird.Next = clock + 3 + random:NextNumber(rest.Min, rest.Max)
			bird.Songs -= 1
			-- Now and then a gull is somewhere else for every cry.
			if bird.Kind == "gull" then
				bird.At = perch("gull", ear) or bird.At
			end
		end
	end
	if #flock < wanted and random:NextNumber() < seconds * 0.6 then
		local free = table.clone(weights)
		for _, bird in flock do
			-- A second of the same kind is rarer, except for gulls.
			if bird.Kind ~= "gull" and free[bird.Kind] ~= nil then
				free[bird.Kind] *= 0.25
			end
		end
		local kind = Choose.Draw(free, random:NextNumber())
		local at = if kind ~= nil then perch(kind, ear) else nil
		if kind ~= nil and at ~= nil then
			table.insert(flock, {
				Kind = kind,
				At = at,
				Next = clock + random:NextNumber(0.3, 4),
				Songs = random:NextInteger(3, 9),
				Row = nil,
			})
		end
	end
end

function Birds.Shift(delta: Vector3)
	for _, bird in flock do
		bird.At += delta
	end
end

-- Who is about, for the log: "chaffinch 23 m".
function Birds.List(ear: Vector3): { string }
	local out: { string } = {}
	for _, bird in flock do
		table.insert(out, string.format("%s %.0f m", bird.Kind, (bird.At - ear).Magnitude))
	end
	table.sort(out)
	return out
end

return Birds
