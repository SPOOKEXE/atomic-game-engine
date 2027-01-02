--!strict
-- How each kind of thing of the verge breaks: from which speed, what that costs the car, and what flies.
--
-- All dice are fixed, so a hit of one kind always starts the same way.

local Breaks = require(script.Parent.Breaks)
local Chips = require(script.Parent.Chips)
local Shapes = require(script.Parent.Shapes)

local Loose = {}

export type Put = (name: string, shape: Shapes.Shape, at: CFrame, scale: number, stretch: Vector3?) -> MeshPart

local KMH = 1 / 3.6

-- Balls at places of a shape.
local function Balls(shape: Shapes.Shape, thick: number, places: { Vector3 }): { Breaks.Ball }
	local balls = {}
	for index, at in places do
		balls[index] = { At = at - shape.Middle, Thick = thick }
	end
	return balls
end

-- A push at a height over the middle of a body: it goes with the car and tips over.
local function Kick(body: Breaks.Body, hit: Breaks.Hit, share: number, up: number, tips: number)
	body.Velocity = hit.Way * hit.Speed * share + Vector3.yAxis * up
	body.Spin = Vector3.yAxis:Cross(hit.Way) * tips
end

-- Off its hinges, and carried along until it goes down before the car or beside it.
function Loose.Gate(part: MeshPart, shape: Shapes.Shape): Breaks.Thing
	local places = {}
	for _, high in { 0.26, 0.69, 1.12 } do
		for step = 0, 4 do
			table.insert(places, Vector3.new(0.08 + (Shapes.GATE - 0.08) * step / 4, high, 0))
		end
	end
	local kind: Breaks.Kind = { Breaks = 25 * KMH, Costs = 1.6, Sound = "Metal", Size = 0.6 }
	return Breaks.Whole({ { Part = part, Balls = Balls(shape, 0.025, places) } }, kind, function(hit, bodies)
		local body = bodies[1]
		-- It turns round the end that was not hit.
		local off = part.CFrame:PointToObjectSpace(hit.At).X
		local round = part.CFrame.RightVector:Cross(hit.Way) * math.clamp(off, -1.5, 1.5)
		Kick(body, hit, 0.5, 1, 0.5)
		body.Spin += round * hit.Speed * 0.1
	end)
end

function Loose.GatePost(part: MeshPart, shape: Shapes.Shape): Breaks.Thing
	local balls = Balls(shape, 0.1, { Vector3.new(0, -0.2, 0), Vector3.new(0, 0.3, 0), Vector3.new(0, 0.8, 0), Vector3.new(0.02, 1.32, 0) })
	local kind: Breaks.Kind = { Breaks = 28 * KMH, Costs = 1.6, Sound = "Wood", Size = 0.45 }
	return Breaks.Whole({ { Part = part, Balls = balls } }, kind, function(hit, bodies)
		Kick(bodies[1], hit, 0.5, 1.4, 3)
		Chips.Splinters(hit.At, hit.Way, hit.Speed)
	end)
end

function Loose.Taped(post: MeshPart, shape: Shapes.Shape, tape: MeshPart, line: Shapes.Shape): Breaks.Thing
	local balls = Balls(shape, 0.055, { Vector3.new(0, -0.2, 0), Vector3.new(0.02, 0.3, -0.01), Vector3.new(0.06, 0.8, -0.03), Vector3.new(0.09, 1.17, -0.05) })
	local ends = Balls(line, 0.02, { Vector3.new(0, 0.98, 0.1), Vector3.new(0, 0.55, 1.3), Vector3.new(-0.03, -0.1, 2.6), Vector3.new(0.05, 0.84, 2.66) })
	local kind: Breaks.Kind = { Breaks = 20 * KMH, Costs = 0.6, Sound = "Wood", Size = 0.2 }
	return Breaks.Whole({ { Part = post, Balls = balls }, { Part = tape, Balls = ends } }, kind, function(hit, bodies)
		Kick(bodies[1], hit, 0.8, 1.5, 4)
		Kick(bodies[2], hit, 0.4, 0.5, 2)
		Chips.Splinters(hit.At, hit.Way, hit.Speed)
	end)
end

function Loose.Coil(part: MeshPart, shape: Shapes.Shape): Breaks.Thing
	local places = { Vector3.new(0, 0.05, 0), Vector3.new(-0.12, 1.1, 0.04), Vector3.new(-0.3, 0.07, -0.9), Vector3.new(0.1, 0.12, 0.8), Vector3.new(-0.42, 0.2, 0.9) }
	for step = 1, 6 do
		local angle = step * math.pi / 3
		table.insert(places, Vector3.new(0.2, 0.31 + 0.27 * math.cos(angle), 0.03 + 0.27 * math.sin(angle)))
	end
	local kind: Breaks.Kind = { Breaks = 20 * KMH, Costs = 0.8, Sound = "Wire", Size = 0.4 }
	return Breaks.Whole({ { Part = part, Balls = Balls(shape, 0.04, places) } }, kind, function(hit, bodies)
		Kick(bodies[1], hit, 0.6, 1.8, 3)
	end)
end

-- Torn out of the ground with its roots, and over on its side.
function Loose.Stump(part: MeshPart, shape: Shapes.Shape): Breaks.Thing
	local high, thick = shape.Middle.Y + shape.Size.Y / 2, if shape.Size.Y > 0.6 then 0.3 else 0.25
	local balls = {
		{ At = Vector3.new(0, high - thick * 0.8, 0) - shape.Middle, Thick = thick * 0.8 },
		{ At = Vector3.new(0, thick * 0.8 - 0.05, 0) - shape.Middle, Thick = thick },
	}
	for root = 1, 5 do
		local angle = root * 1.26 + 0.3
		table.insert(balls, { At = Vector3.new(math.cos(angle) * thick * 2.2, 0.02, math.sin(angle) * thick * 2.2) - shape.Middle, Thick = 0.05 })
	end
	local kind: Breaks.Kind = { Breaks = 28 * KMH, Costs = 2.6, Sound = "Wood", Size = 0.5, Heavy = true }
	return Breaks.Whole({ { Part = part, Balls = balls, Torn = 0.35 } }, kind, function(hit, bodies)
		Kick(bodies[1], hit, 0.45, 2, 5)
	end)
end

-- A stone that sits in the turf no deeper than a hand: out it comes, and rolls or skips on.
function Loose.Stone(part: MeshPart): Breaks.Thing
	local half = part.Size / 2
	local thick = math.min(half.X, half.Y, half.Z) * 0.9
	local balls = { { At = Vector3.zero, Thick = thick } }
	for side = -1, 1, 2 do
		table.insert(balls, { At = Vector3.xAxis * side * (half.X - thick), Thick = thick * 0.85 })
		table.insert(balls, { At = Vector3.yAxis * side * (half.Y - thick), Thick = thick * 0.85 })
		table.insert(balls, { At = Vector3.zAxis * side * (half.Z - thick), Thick = thick * 0.85 })
	end
	-- 0 for one of a hand's breadth, 1 for the largest that still gives way.
	local large = math.clamp(((half.X + half.Z) / 2 - 0.15) / 0.2, 0, 1)
	local kind: Breaks.Kind = { Breaks = 20 * KMH, Costs = 0.6 + 0.9 * large, Sound = "Stone", Size = 0.15 + 0.2 * large, Heavy = true }
	return Breaks.Whole({ { Part = part, Balls = balls } }, kind, function(hit, bodies)
		Kick(bodies[1], hit, 0.45, 1.6 - 0.6 * large, 5)
	end)
end

-- As many balls along it as keep the car from getting between two of them.
local function Row(way: Vector3, thick: number): { Breaks.Ball }
	local long = way.Magnitude
	local count = math.clamp(math.ceil(long / 1.1), 3, 6)
	local balls = {}
	for step = 0, count - 1 do
		balls[step + 1] = { At = way.Unit * (long - thick) * (step / (count - 1) - 0.5), Thick = thick }
	end
	return balls
end

-- A pile of logs scatters into its logs, which roll until they lie.
function Loose.Pile(part: MeshPart, shape: Shapes.Shape, put: Put): Breaks.Thing
	local logs = assert(shape.Logs, "a pile knows its logs")
	local kind: Breaks.Kind = { Breaks = 28 * KMH, Costs = 3.2, Sound = "Wood", Size = 0.75, Heavy = true }
	return Breaks.Apart(part, kind, function(hit)
		local items = {}
		local struck = part.CFrame:PointToObjectSpace(hit.At) + shape.Middle
		for index, one in logs do
			local long = one.Way.Magnitude
			local piece = put("Logs", one.Shape, part.CFrame * CFrame.new(one.At - shape.Middle), 1)
			-- The bark comes off those that the car itself met.
			local along = math.clamp((struck - one.At):Dot(one.Way.Unit), -long / 2, long / 2)
			local near = ((struck - one.At - one.Way.Unit * along) * Vector3.new(1, 0, 1)).Magnitude < 0.75
			items[index] = { Part = piece, Balls = Row(one.Way, one.Thick * 0.96), Torn = if near then along + long / 2 else nil }
		end
		return items
	end, function(hit, bodies)
		local random = Random.new(31)
		for _, body in bodies do
			-- The nearer it lies to the car, the harder it is thrown.
			local near = math.exp(-((body.At - hit.At) * Vector3.new(1, 0, 1)):Dot(hit.Way) / 0.8)
			Kick(body, hit, 0.1 + 0.35 * math.min(near, 1) * random:NextNumber(), 0.4 + 2.2 * random:NextNumber(), 1.5)
			body.Spin += Vector3.yAxis * 2.4 * (random:NextNumber() - 0.5)
		end
	end)
end

-- A fallen trunk snaps at the knot nearest to where it was hit, and both halves are swept aside.
function Loose.Trunk(part: MeshPart, shape: Shapes.Shape, put: Put): Breaks.Thing
	local wood, halves = assert(shape.Wood, "a trunk knows its wood"), assert(shape.Halves, "and what it breaks into")
	local kind: Breaks.Kind = { Breaks = 50 * KMH, Costs = 4.2, Sound = "Wood", Size = 0.9, Heavy = true }
	return Breaks.Apart(part, kind, function(hit)
		local along = part.CFrame:PointToObjectSpace(hit.At).X + shape.Middle.X
		local cut, best = 0, math.huge
		for knot in halves do
			local far = math.abs(wood[knot].At.X - along)
			if far < best then
				cut, best = knot, far
			end
		end
		local items = {}
		local before = 0
		for knot = 2, cut do
			before += (wood[knot].At - wood[knot - 1].At).Magnitude
		end
		for side, half in halves[cut] do
			local balls = {}
			for knot = if side == 1 then 1 else cut, if side == 1 then cut else #wood do
				local at, thick = wood[knot].At, wood[knot].Thick
				if knot == cut then
					-- Not quite to the end, or the two would push each other away at once.
					at = at:Lerp(wood[if side == 1 then cut - 1 else cut + 1].At, 0.25)
				end
				table.insert(balls, { At = at - half.Middle, Thick = math.max(thick, 0.05) })
			end
			items[side] = { Part = put("Trunk", half, part.CFrame * CFrame.new(-shape.Middle), 1), Balls = balls, Torn = before }
		end
		return items
	end, function(hit, bodies)
		for _, body in bodies do
			Kick(body, hit, 0.35, 1.4, 0)
			-- The broken end goes first.
			local arm = (hit.At - body.At) * Vector3.new(1, 0, 1)
			body.Spin = arm:Cross(hit.Way) * hit.Speed * 0.14 / math.max(arm.Magnitude, 0.5)
		end
	end)
end

return Loose
