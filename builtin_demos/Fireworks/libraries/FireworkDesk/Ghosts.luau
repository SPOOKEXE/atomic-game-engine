--!strict
--!native
-- What a show looks like at a second it stands still at. Every star's way is worked out from the
-- numbers of its firework, as the particles go it, and drawn with a pen. The same pen's sister
-- draws where a cue will go: the way up and a ring as wide as it opens.

local Desk = require(script.Parent.Desk)
local Pen = require(script.Parent.Pen)
type Cue = Desk.Cue

local Ghosts = {}

-- How many times as large as its numbers say a shell opens. `Shell.luau` has the same.
local GRAND = 1.35
-- Lines in one frame. Beyond it trails are drawn with fewer.
local MOST = 7000

-- The stars are far brighter than white and glow, and what they leave is not, or it had no colour.
local stars, fire, plan = Pen.New("ShowStars", 7), Pen.New("ShowTrails", 1.5), Pen.New("ShowPlan", 1.1)

local function Hash(seed: number): number
	local value = math.sin(seed * 12.9898 + 4.1414) * 43758.5453
	return value - math.floor(value)
end
local function Mid(span: { number }, share: number): number
	return span[1] + (span[2] - span[1]) * share
end
-- Where something thrown is after a time, when the air slows it and it falls.
local function Thrown(from: Vector3, speed: Vector3, drag: number, gravity: number, time: number): Vector3
	local slowed = if drag > 1e-3 then (1 - math.exp(-drag * time)) / drag else time
	local fallen = if drag > 1e-3 then gravity * (time - slowed) / drag else gravity * time * time / 2
	return from + speed * slowed - Vector3.new(0, fallen, 0)
end
local function Faster(speed: Vector3, drag: number, gravity: number, time: number): Vector3
	local left = math.exp(-drag * time)
	return speed * left - Vector3.new(0, if drag > 1e-3 then gravity * (1 - left) / drag else gravity * time, 0)
end
local function Tint(stops: { { number } }, age: number, light: number): Color3
	local before = stops[1]
	local red, green, blue = before[2], before[3], before[4]
	for _, stop in stops do
		if stop[1] > age then
			local share = if stop == before then 0 else (age - before[1]) / (stop[1] - before[1])
			red, green, blue = before[2] + (stop[2] - before[2]) * share, before[3] + (stop[3] - before[3]) * share, before[4] + (stop[4] - before[4]) * share
			break
		end
		before = stop
		red, green, blue = stop[2], stop[3], stop[4]
	end
	return Color3.new(red * light, green * light, blue * light)
end

local parts = 4
-- Where it is seen from, and how wide a line has to be a metre away to cover a pixel and a half.
local seenFrom, fine = Vector3.zero, 0.002
-- A star and what it leaves behind, at `time` after it was lit. It is out at `life`.
local function Streak(from: Vector3, speed: Vector3, drag: number, gravity: number, time: number, life: number, whole: number, star: any, scale: number, loud: number)
	local spark = star.Spark
	local last = math.min(time, life)
	local trail = if spark then Mid(spark.Life, 0.6) else 0.05
	local first = math.max(time - trail, 0)
	if first >= last then
		return
	end
	local size = math.max(star.Size or 0.3, 0.3) * 0.7 * math.sqrt(scale)
	local segments = if spark then parts else 1
	local before = Thrown(from, speed, drag, gravity, last)
	if time < life then
		local age = time / whole
		local fade = 1 - math.clamp((age - star.FadeFrom) / math.max(1 - star.FadeFrom, 0.01), 0, 1)
		if star.Strobe == nil or Hash(math.floor(time * star.Strobe[2]) + life * 97) > 0.5 then
			-- The star itself is a short stroke along its way.
			local tail = Thrown(from, speed, drag, gravity, math.max(time - 0.035, 0))
			local way = before - tail
			if way.Magnitude < size * 0.6 then
				tail = before - Vector3.new(0, size * 0.6, 0)
			end
			-- Never thinner than what one can see, as the glow comes of what is drawn.
			stars.Line(tail, before, math.max(size * (0.35 + 0.65 * fade), (before - seenFrom).Magnitude * fine), Tint(star.Tints, age, 0.25 + 0.75 * fade))
		end
	end
	if spark then
		for step = 1, segments do
			local at = last + (first - last) * step / segments
			local age = math.clamp((time - at) / trail, 0, 1)
			local after = Thrown(from, speed, drag, gravity, at)
			local wide = math.max(size * 0.42, (after - seenFrom).Magnitude * fine * 0.7) * (1 - age * 0.6)
			fire.Line(before, after, wide, Tint(spark.Tints, age, loud * (1 - age) ^ 1.5), wide * 0.7)
			before = after
		end
	end
end

local Burst: (burst: any, from: Vector3, speed: Vector3, turned: CFrame, scale: number, time: number, seed: number) -> ()
function Burst(burst: any, from: Vector3, speed: Vector3, turned: CFrame, scale: number, time: number, seed: number)
	for index, star in burst.Stars do
		local again = star.Again
		local plane = if star.Lean ~= nil then turned * CFrame.Angles(0, 0, math.rad(star.Lean)) else turned
		for round = 0, if again ~= nil then again[1] else 0 do
			local since = time - (if again ~= nil then round * again[2] else 0)
			if since <= 0 then
				break
			end
			for number = 1, star.Count do
				local own = seed * 7.13 + index * 31.7 + round * 57.1 + number
				local whole = Mid(star.Life, Hash(own))
				local life = whole * (if star.Cut ~= nil then Mid(star.Cut, Hash(own + 0.3)) else 1)
				local fast = Mid(star.Speed, Hash(own + 0.6)) * scale
				local around = number * 2.399963 + round
				local way: Vector3
				if star.Cone ~= nil then
					local off = math.rad(star.Cone) * math.sqrt(Hash(own + 0.8))
					way = Vector3.new(math.sin(off) * math.cos(around), math.cos(off), math.sin(off) * math.sin(around))
				elseif star.Ring then
					local angle = (number - 0.5) / star.Count * 2 * math.pi
					way = Vector3.new(math.cos(angle), 0, math.sin(angle))
				else
					local up = 1 - 2 * (number - 0.5) / star.Count
					local flat = math.sqrt(1 - up * up)
					way = Vector3.new(flat * math.cos(around), up, flat * math.sin(around))
				end
				local start = plane:VectorToWorldSpace(way) * fast + speed * (star.Inherit or 0)
				local gravity = star.Gravity * scale
				Streak(from, start, star.Drag, gravity, since, life, whole, star, scale, 0.75)
				for _, pop in star.Pops or {} do
					local at = if pop.At ~= nil then life * Mid(pop.At, Hash(own + 0.9)) else life
					local skip, every = pop.Skip or 0, pop.Every or 1
					if since > at and number > skip and (number - skip - 1) % every == 0 and Hash(own + 1.7) <= (pop.Chance or 1) then
						Burst(pop.Burst, Thrown(from, start, star.Drag, gravity, at), Faster(start, star.Drag, gravity, at), turned, scale * (pop.Scale or 1), since - at, own)
					end
				end
			end
		end
	end
end

local GOLD = { FadeFrom = 0.8, Size = 0.4, Tints = { { 0, 1, 0.86, 0.5 }, { 1, 1, 0.6, 0.25 } } }
local function Shot(cue: Cue, mouth: CFrame, time: number)
	local preset = (Desk.Catalogue.Get(cue.Work) :: Desk.Entry).Preset :: any
	local launch = preset.Launch
	local up = mouth.UpVector * launch.Speed
	if preset.Mine ~= nil then
		Burst(preset.Mine, mouth.Position, Vector3.zero, mouth.Rotation, GRAND, time, cue.Id)
		return
	end
	local head: any = table.clone(GOLD)
	head.Spark = launch.Spark
	if launch.Tint ~= nil then
		head.Tints = { { 0, launch.Tint[1], launch.Tint[2], launch.Tint[3] } }
	end
	Streak(mouth.Position, up, launch.Drag, launch.Gravity, time, launch.Time, launch.Time, head, 1, 0.8)
	for index, pop in preset.Pops do
		local at = launch.Time * (if pop.At ~= nil then Mid(pop.At, 0.5) else 1)
		if time > at then
			Burst(
				pop.Burst,
				Thrown(mouth.Position, up, launch.Drag, launch.Gravity, at),
				Faster(up, launch.Drag, launch.Gravity, at),
				mouth.Rotation,
				GRAND * (pop.Scale or 1),
				time - at,
				cue.Id + index * 0.37
			)
		end
	end
end

function Ghosts.Mouth(cue: Cue): CFrame?
	local place = Desk.Document.Place(Desk.Show, cue.Place)
	local kind = if place ~= nil then Desk.Racks.Get(place.Rack) else nil
	if place == nil or kind == nil then
		return nil
	end
	return Desk.Racks.Mouth(kind, Desk.Document.Foot(place), cue.Lean, cue.Near, cue.Id)
end

local stale, drawnAt, drawnFrom, drawnLately = true, -1, Vector3.zero, false
Desk.On({ "Show", "Clock" }, function()
	stale = true
end)

-- Draws every cue that is in the air. While the show plays, only those that were already up when
-- it began are left to burn out: the server sends up all others.
-- `pixel` is how wide a pixel is a metre away.
function Ghosts.Step(eye: Vector3, pixel: number)
	local playing = Desk.Playing()
	local time, began = Desk.Time(), Desk.Began()
	if not playing and not stale and time == drawnAt and (eye - drawnFrom).Magnitude < 0.02 then
		return
	end
	if playing and not drawnLately and not stale then
		return
	end
	stale, drawnAt, drawnFrom = false, time, eye
	seenFrom, fine = eye, pixel * 1.5
	fire.Begin(eye)
	stars.Begin(eye)
	local up: { Cue } = {}
	for _, cue in Desk.Show.Cues do
		local entry = Desk.Catalogue.Get(cue.Work) :: Desk.Entry
		if cue.Time < time and time < cue.Time + entry.Lift + entry.Burn + 1 and (not playing or cue.Time < began) then
			table.insert(up, cue)
		end
	end
	parts = if #up > 24 then 2 elseif #up > 10 then 3 else 5
	for _, cue in up do
		local mouth = Ghosts.Mouth(cue)
		if mouth ~= nil and fire.Count() < MOST then
			Shot(cue, mouth, time - cue.Time)
		end
	end
	fire.Finish()
	stars.Finish()
	drawnLately = #up > 0
end

-- --- where a cue goes ----------------------------------------------------------------

local WHITE = Color3.new(0.5, 0.5, 0.52)
export type Planned = { Mouth: CFrame, Work: string, Tint: Color3? }
-- Draws the way of each of these, the ring it opens to, and a square round each of `feet`.
function Ghosts.Plan(eye: Vector3, pixel: number, shots: { Planned }, feet: { { At: CFrame, Size: Vector3, Tint: Color3 } })
	-- Where many go one sees their ways, and rings only of the first of them.
	local RINGS = 6
	plan.Begin(eye)
	for index, shot in shots do
		local entry = Desk.Catalogue.Get(shot.Work) :: Desk.Entry
		local launch = entry.Preset.Launch
		local tint = shot.Tint or WHITE
		local from = shot.Mouth.Position
		local at = from
		local function Wide(place: Vector3): number
			return (place - eye).Magnitude * pixel * 1.6
		end
		if entry.Preset.Mine == nil then
			local up = shot.Mouth.UpVector * launch.Speed
			for step = 1, 16 do
				local to = Thrown(from, up, launch.Drag, launch.Gravity, launch.Time * step / 16)
				plan.Line(at, to, Wide(at), tint)
				at = to
			end
		else
			at = from + shot.Mouth.UpVector * entry.High
			plan.Line(from, at, Wide(from), tint)
		end
		if entry.Wide > 1 and index <= RINGS then
			local face = CFrame.lookAt(at, eye)
			local before = at + face.RightVector * entry.Wide / 2
			for step = 1, 40 do
				local angle = step / 40 * 2 * math.pi
				local to = at + (face.RightVector * math.cos(angle) + face.UpVector * math.sin(angle)) * entry.Wide / 2
				plan.Line(before, to, Wide(before), tint)
				before = to
			end
		end
	end
	for _, foot in feet do
		local half = foot.Size / 2 + Vector3.one * 0.15
		local corners = { Vector3.new(-half.X, 0.03, -half.Z), Vector3.new(half.X, 0.03, -half.Z), Vector3.new(half.X, 0.03, half.Z), Vector3.new(-half.X, 0.03, half.Z) }
		for index, corner in corners do
			local from, to = foot.At:PointToWorldSpace(corner), foot.At:PointToWorldSpace(corners[index % 4 + 1])
			plan.Line(from, to, (from - eye).Magnitude * pixel * 2, foot.Tint)
		end
	end
	plan.Finish()
end

return Ghosts
