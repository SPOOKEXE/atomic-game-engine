--!strict
-- What stands at the bends: white posts on the outside, white stones at a few, a warning before the sharp ones, chevrons in the
-- tight. `RallyVerge.Things` sets them, and the wet road shows the posts and warnings under themselves.

local Path = require(script.Parent.Path)

local Posts = {}

export type Stand = {
	Kind: string, -- the name of its part: "Reflector", "Marker", "Chevron" or "Sign"
	Shape: string, -- which of `RallyVerge.Shapes`
	Along: number,
	Hand: number, -- 1 left, 2 right
	Past: number, -- metres from the shoulder's outer edge
	Way: number, -- 1 when its back is to who drives with the road's direction
	Turn: number, -- about its foot, besides that
	Lean: CFrame?,
	Scale: number,
	Clear: { Along: number, Reach: number }?, -- metres round it that plants keep free
	Part: BasePart?, -- once it stands
	Home: CFrame?, -- where that is
}

-- Metres of road to each entry of the table that finds the first of them.
Posts.Cell = 32
-- So many in a row is the most that can be seen of them at once. Each has a bit of its own among these.
Posts.Bits = 10

-- One over the radius from which a bend gets posts, a warning, and chevrons.
Posts.Bend = 1 / 330
local BEND, WARNED, TIGHT = Posts.Bend, 1 / 110, 1 / 85
local RIM = Path.HalfWidth + Path.Shoulder
-- Metres behind the car from where the road still shows them.
local BEHIND = 8

-- All of them, bend by bend.
local all: { Stand } = {}
do
	local bending = Random.new(630)
	local along = 0
	while along < Path.Length do
		local curve = Path.Curve(along)
		if math.abs(curve) < BEND then
			along += 4
			continue
		end
		local bends = if curve > 0 then 1 else -1
		local from, sharpest, apex = along, 0, along
		while along < from + 600 and Path.Curve(along) * bends > BEND * 0.8 do
			local here = math.abs(Path.Curve(along))
			if here > sharpest then
				sharpest, apex = here, along
			end
			along += 4
		end
		local outer = if bends > 0 then 1 else 2
		local stones = bending:NextNumber() < 0.45 and sharpest < TIGHT
		for post = from, along, if stones then 9 else 17 do
			if stones then
				local turn = 1.5 + 0.35 * (bending:NextNumber() - 0.5)
				table.insert(all, { Kind = "Marker", Shape = "Marker", Along = post, Hand = outer, Past = 0.35, Way = 1, Turn = turn, Scale = 0.85 + 0.35 * bending:NextNumber() })
			else
				local lean = CFrame.Angles(0.07 * (bending:NextNumber() - 0.5), 0, 0.12 * (bending:NextNumber() - 0.5))
				table.insert(all, { Kind = "Reflector", Shape = "Reflector", Along = post, Hand = outer, Past = 0.05, Way = 1, Turn = 0, Lean = lean, Scale = 1 })
			end
		end
		if sharpest > TIGHT then
			for step = -1, 1 do
				-- Seen from both ways, so there are two boards at each place, each turned to the road and to who comes.
				-- They stand a little apart, or they would cut through each other.
				for _, way in { 1, -1 } do
					table.insert(all, {
						Kind = "Chevron", Shape = if bends * way > 0 then "ChevronRight" else "ChevronLeft",
						Along = apex + step * 11 - way * 0.5, Hand = outer, Past = 1.5, Way = way, Turn = bends * way * 0.35, Scale = 1,
						Clear = if way < 0 then { Along = apex + step * 11, Reach = 1.8 } else nil,
					})
				end
			end
		end
		if sharpest > WARNED then
			for _, way in { 1, -1 } do
				local before = if way > 0 then from - 75 else along + 75
				table.insert(all, {
					Kind = "Sign", Shape = if bending:NextNumber() < 0.2 then "Caution" elseif bends * way > 0 then "BendRight" else "BendLeft",
					Along = before, Hand = if way > 0 then 2 else 1, Past = 0.9, Way = way, Turn = 0, Scale = 1,
					Clear = { Along = before, Reach = 1.4 },
				})
			end
		end
		along += 4
	end
end

-- Those that the wet road shows, in its order. White stones are too low for that, and chevrons stand too far off.
local shown: { Stand } = {}
for _, stand in all do
	if stand.Kind == "Reflector" or stand.Kind == "Sign" then
		table.insert(shown, stand)
	end
end
table.sort(shown, function(a: Stand, b: Stand)
	return a.Along % Path.Length < b.Along % Path.Length
end)

-- For every `Cell` metres of road the place in `shown`, from 0, of the first that stands there or further on.
local firsts: { number } = {}
for cell = 0, math.ceil(Path.Length / Posts.Cell) do
	local first = firsts[cell] or 0
	while first < #shown and shown[first + 1].Along % Path.Length < cell * Posts.Cell do
		first += 1
	end
	firsts[cell + 1] = first
end

function Posts.All(): { Stand }
	return all
end

function Posts.Shown(): ({ Stand }, { number })
	return shown, firsts
end

-- Its foot.
function Posts.At(stand: Stand): Vector3
	return Path.Point(stand.Along % Path.Length, (stand.Hand * 2 - 3) * (RIM + stand.Past))
end

-- Says that `part` is the one at that place, where it stands now.
function Posts.Stand(stand: Stand, part: BasePart)
	stand.Part, stand.Home = part, part.CFrame
end

-- Which of those near a car a car has run down, a bit for each: the one at the place `n` in `Shown`, from 0, has the bit
-- `n % Posts.Bits`. Who runs one down moves its part, and puts it back where it stood.
function Posts.Fallen(along: number, onward: boolean): number
	local from = (along + (if onward then -BEHIND else BEHIND)) % Path.Length
	local place = firsts[math.floor(from / Posts.Cell) + 1]
	while place < #shown and shown[place + 1].Along % Path.Length < from do
		place += 1
	end
	if not onward then
		place -= Posts.Bits
	end
	local fallen = 0
	for near = place, place + Posts.Bits - 1 do
		local stand = shown[near % #shown + 1]
		if stand.Part and stand.Part.CFrame ~= stand.Home then
			fallen += 2 ^ (near % #shown % Posts.Bits)
		end
	end
	return fallen
end

return Posts
