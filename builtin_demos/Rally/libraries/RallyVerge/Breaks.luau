--!strict
-- What stops a car, and what becomes of it once it is hit hard enough. The car's side of it is `RallyDrive.Vehicle`.
--
-- Loose pieces are moved here and not by the engine: each is a few balls on a stiff part, which fall, roll, push one
-- another and are pushed by the car. One that lies still costs nothing.

local Pace = require(script.Parent.Parent.RallyShared.Pace)
local Path = require(script.Parent.Parent.RallyTrack.Path)

local Breaks = {}

-- How a thing was hit: where, which way the car goes, level and one long, and the metres a second into the thing.
export type Hit = { At: Vector3, Way: Vector3, Speed: number }

-- All circles of one thing hold the same table. `Down` belongs to the car, which sets it before `Break` and takes it back
-- before `Mend`. A fence sets it too, for wires that lie because their post was run down.
export type Thing = {
	Breaks: number, -- metres a second into it from which it breaks
	Costs: number, -- metres a second that the car loses by it
	Sound: string, -- "Wood", "Metal", "Wire" or "Stone"
	Size: number, -- 0 to 1, for the sound and the shake
	Down: boolean,
	Break: (hit: Hit) -> (),
	Mend: () -> (),
}

-- A circle seen from above. Without a thing it never gives way.
export type Collider = { X: number, Z: number, Radius: number, Thing: Thing? }

export type Ball = { At: Vector3, Thick: number } -- from the middle of the part

export type Body = {
	Part: MeshPart,
	Balls: { Ball },
	Light: Vector3, -- one over how hard it is to turn about each of its axes, for a mass of one
	Reach: number, -- of its balls from its middle
	At: Vector3,
	Turn: CFrame,
	Velocity: Vector3,
	Spin: Vector3,
	Since: number, -- it came loose
	Calm: number, -- seconds for which it has hardly moved
	Asleep: boolean,
	Log: boolean, -- its first and last ball are the ends of a log, which pushes other logs
	Touched: boolean, -- the ground or another log
	Heavy: boolean, -- as against the car: it takes less of its speed, and slips off its nose
}

export type Heap = { Bodies: { Body } }

-- Twice a tick: a log at 20 m/s moves by half its thickness.
local STEPS = 2
local GRAVITY = 9.81
-- Tussocks, ruts and wet earth: things slide badly on it, hardly bounce and soon stop rolling.
local GRIP, BOUNCE = 0.85, 0.15
local ROLLS, SLIDES = 2.4, 1
-- Metres a second and seconds: slower than this for so long and it lies.
local SLOW, CALM = 0.22, 0.35
-- As fast as anything leaves the ground: a gate that spins on one corner would be thrown over the trees.
local RISES = 5
-- Nothing rolls down a hill for ever.
local LONGEST = 5

-- The car as a box in its own frame, like `RallyDrive.Posts` has it. What lies lower than `LOW` passes below the floor.
local WIDE, LONG, LOW = 0.95, 2.1, 0.14
local ROOF, BONNET, SCREEN = 1.41, 1.05, 0.9
-- What it pushes leaves it with this share of its speed, and one that is heavy with this.
local PASSES, HEAVY = 0.8, 0.45
-- Metres that a heavy one gets aside for each that it is pushed ahead.
local SLIPS = 0.55

local heaps: { Heap } = {}

local function Pose(body: Body)
	body.Part.CFrame = CFrame.new(body.At) * body.Turn
end

-- Lets a part go. `balls` are its places that touch the ground, from its middle, and `log` says that they lie in a row.
local function Loose(part: MeshPart, balls: { Ball }, log: boolean, heavy: boolean): Body
	local size, reach = part.Size, 0
	for _, ball in balls do
		reach = math.max(reach, ball.At.Magnitude + ball.Thick)
	end
	return {
		Part = part,
		Balls = balls,
		Light = Vector3.new(12 / (size.Y ^ 2 + size.Z ^ 2), 12 / (size.X ^ 2 + size.Z ^ 2), 12 / (size.X ^ 2 + size.Y ^ 2)),
		Reach = reach,
		At = part.Position,
		Turn = part.CFrame.Rotation,
		Velocity = Vector3.zero,
		Spin = Vector3.zero,
		Since = 0,
		Calm = 0,
		Asleep = false,
		Log = log,
		Heavy = heavy,
		Touched = false,
	}
end

-- Moves these from now on, until `Clear`.
local function Add(bodies: { Body }): Heap
	local heap = { Bodies = bodies }
	table.insert(heaps, heap)
	return heap
end

local function Clear(heap: Heap)
	local at = table.find(heaps, heap)
	if at then
		table.remove(heaps, at)
	end
end

-- What a push of one does to a body's turning.
local function Turned(body: Body, twist: Vector3): Vector3
	return body.Turn:VectorToWorldSpace(body.Turn:VectorToObjectSpace(twist) * body.Light)
end

local function Push(body: Body, arm: Vector3, push: Vector3)
	body.Velocity += push
	body.Spin += Turned(body, arm:Cross(push))
end

-- How much of a push along `way` goes into speed there and not into turning.
local function Heft(body: Body, arm: Vector3, way: Vector3): number
	return 1 / (1 + Turned(body, arm:Cross(way)):Cross(arm):Dot(way))
end

-- Stops what comes at `arm` against `out` faster than `goes`, a surface's own speed, and rubs. Gives whether it came.
local function Meet(body: Body, arm: Vector3, out: Vector3, goes: Vector3, bounce: number, grip: number)
	local speed = body.Velocity + body.Spin:Cross(arm) - goes
	local into = speed:Dot(out)
	if into >= 0 then
		return
	end
	local push = -into * (1 + (if into < -1.5 then bounce else 0)) * Heft(body, arm, out)
	Push(body, arm, out * push)
	local slide = speed - out * into
	local fast = slide.Magnitude
	if fast > 1e-3 then
		local along = slide / fast
		Push(body, arm, along * -math.min(grip * push, fast * Heft(body, arm, along)))
	end
end

-- The ground below a body: which way is up there, and how high it is below each of its balls.
type Floor = { Up: Vector3, High: { number } }

local function Land(body: Body, floor: Floor)
	local up = floor.Up
	for index, ball in body.Balls do
		local arm = body.Turn:VectorToWorldSpace(ball.At)
		local deep = ball.Thick - (body.At.Y + arm.Y - floor.High[index]) * up.Y
		if deep > 0 then
			body.Touched = true
			Meet(body, arm - up * ball.Thick, up, Vector3.zero, BOUNCE, GRIP)
			body.At += up * math.min(deep * 0.35, 0.12)
		end
	end
end

-- The places nearest to one another of two straight pieces, as shares of the way along each.
local function Nearest(a: Vector3, along: Vector3, b: Vector3, other: Vector3): (number, number)
	local between = a - b
	local aa, bb, ab = along:Dot(along), other:Dot(other), along:Dot(other)
	local ac, bc = along:Dot(between), other:Dot(between)
	local under = aa * bb - ab * ab
	local s = if under > 1e-4 * aa * bb then math.clamp((ab * bc - ac * bb) / under, 0, 1) else 0.5
	local t = math.clamp((ab * s + bc) / bb, 0, 1)
	return math.clamp((ab * t - ac) / aa, 0, 1), t
end

local function Jostle(one: Body, other: Body)
	local apart = one.At - other.At
	local reach = one.Reach + other.Reach
	if apart:Dot(apart) > reach * reach then
		return
	end
	local a, b = one.Balls[1], other.Balls[1]
	local armA, armB = one.Turn:VectorToWorldSpace(a.At), other.Turn:VectorToWorldSpace(b.At)
	local wayA = one.Turn:VectorToWorldSpace(one.Balls[#one.Balls].At) - armA
	local wayB = other.Turn:VectorToWorldSpace(other.Balls[#other.Balls].At) - armB
	local s, t = Nearest(one.At + armA, wayA, other.At + armB, wayB)
	armA += wayA * s
	armB += wayB * t
	local gap = (one.At + armA) - (other.At + armB)
	local far = gap.Magnitude
	local deep = a.Thick + b.Thick - far
	if deep <= 0 or far < 1e-4 then
		return
	end
	local out = gap / far
	armA -= out * a.Thick
	armB += out * b.Thick
	local speed = (one.Velocity + one.Spin:Cross(armA)) - (other.Velocity + other.Spin:Cross(armB))
	local into = speed:Dot(out)
	if other.Asleep and into < -0.5 then
		other.Asleep, other.Calm = false, 0
	end
	one.Touched, other.Touched = true, true
	-- One that sleeps is as good as ground.
	local shareB = if other.Asleep then 0 else 0.5
	one.At += out * math.min(deep * 0.4, 0.05) * (1 - shareB)
	other.At -= out * math.min(deep * 0.4, 0.05) * shareB
	if into >= 0 then
		return
	end
	local push = -into * 1.1 / (1 / Heft(one, armA, out) + (if other.Asleep then 0 else 1 / Heft(other, armB, out)))
	local slide = speed - out * into
	local rub = if slide.Magnitude > 1e-3 then slide.Unit * -math.min(0.35 * push, slide.Magnitude * 0.3) else Vector3.zero
	Push(one, armA, out * push + rub)
	if not other.Asleep then
		Push(other, armB, out * -push - rub)
	end
end

-- Keeps a body out of the car, which weighs so much more that only the body gives way.
-- Trees and rock, by square of `CELL` metres: what stands in the way of pieces.
local CELL = 8
local standing: { [number]: { Collider } } = {}

local function CellOf(x: number, z: number): number
	return math.floor(x / CELL) * 65536 + math.floor(z / CELL)
end

-- Adds what stands. Wires are too weak to hold anything up.
function Breaks.Stand(list: { Collider })
	for index, one in list do
		if index % 500 == 0 then
			Pace.Spend(400)
		end
		if one.Thing == nil or one.Thing.Sound ~= "Wire" then
			local cell = CellOf(one.X, one.Z)
			local held = standing[cell] or {}
			standing[cell] = held
			table.insert(held, one)
		end
	end
end

-- Keeps a body out of a round thing that stands at `x`, `z`. `arm` is the place of the body that is nearest to it.
local function Bump(body: Body, arm: Vector3, thick: number, one: Collider)
	local gap = Vector3.new(body.At.X + arm.X - one.X, 0, body.At.Z + arm.Z - one.Z)
	local far = gap.Magnitude
	local deep = one.Radius + thick - far
	if deep > 0 and far > 1e-3 then
		local out = gap / far
		body.At += out * math.min(deep, 0.15)
		Meet(body, arm - out * thick, out, Vector3.zero, 0.15, 0.3)
	end
end

local function Stay(body: Body)
	local at = body.At
	local first = body.Turn:VectorToWorldSpace(body.Balls[1].At)
	local whole = body.Turn:VectorToWorldSpace(body.Balls[#body.Balls].At) - first
	local long = whole.X * whole.X + whole.Z * whole.Z
	for across = -1, 1 do
		for along = -1, 1 do
			for _, one in standing[CellOf(at.X + across * CELL, at.Z + along * CELL)] or {} do
				local offX, offZ = one.X - at.X, one.Z - at.Z
				local reach = body.Reach + one.Radius
				if offX * offX + offZ * offZ > reach * reach or (one.Thing and one.Thing.Down) then
					continue
				end
				if body.Log then
					-- Anywhere along it, and not only at its balls: a trunk is thinner than they are apart.
					local share = if long > 1e-3 then math.clamp(((offX - first.X) * whole.X + (offZ - first.Z) * whole.Z) / long, 0, 1) else 0.5
					Bump(body, first + whole * share, body.Balls[1].Thick, one)
				else
					for _, ball in body.Balls do
						Bump(body, body.Turn:VectorToWorldSpace(ball.At), ball.Thick, one)
					end
				end
			end
		end
	end
end

local inside: { [number]: boolean } = {}
local function Shove(body: Body, frame: CFrame, goes: Vector3)
	local near = frame:PointToObjectSpace(body.At)
	if math.abs(near.X) > WIDE + body.Reach or math.abs(near.Z) > LONG + body.Reach or math.abs(near.Y) > 2 + body.Reach then
		return
	end
	-- How far it would have to go to be clear of the car, by its left, its right, its nose, its tail and over it. All of it goes
	-- the same way, or a log across the nose would be pushed to both sides at once.
	local ways = { 0, 0, 0, 0, 0 }
	table.clear(inside)
	for index, ball in body.Balls do
		local at = near + frame:VectorToObjectSpace(body.Turn:VectorToWorldSpace(ball.At))
		local thick = ball.Thick
		local roof = if at.Z < -SCREEN then BONNET else ROOF
		if at.Y + thick < LOW or at.Y - thick > roof then
			continue
		end
		-- One that is beside the car may come into it as the rest is pushed out.
		local beside, before = math.abs(at.Z) < LONG + thick, math.abs(at.X) < WIDE + thick
		if beside then
			ways[1] = math.max(ways[1], WIDE + thick + at.X)
			ways[2] = math.max(ways[2], WIDE + thick - at.X)
		end
		if before then
			ways[3] = math.max(ways[3], LONG + thick + at.Z)
			ways[4] = math.max(ways[4], LONG + thick - at.Z)
		end
		if beside and before then
			inside[index] = true
			ways[5] = math.max(ways[5], roof + thick - at.Y)
		end
	end
	if next(inside) == nil then
		return
	end
	-- What comes down on it stays on it for a moment, and slips off to a side.
	local best = if ways[5] < 0.3 then 5 else 1
	for way = 1, 4 do
		if ways[way] < ways[best] then
			best = way
		end
	end
	local aside = math.clamp(near.X, -1.5, 1.5)
	local out = if best == 1 then Vector3.new(-1, 0, 0)
		elseif best == 2 then Vector3.new(1, 0, 0)
		-- The nose slants, so it throws up, and aside what it does not meet with its middle.
		elseif best == 3 then Vector3.new(aside * 0.35, 0.3, -1).Unit
		elseif best == 4 then Vector3.zAxis
		else Vector3.new(if aside < 0 then -0.5 else 0.5, 0.87, 0)
	out = frame:VectorToWorldSpace(out)
	body.At += out * ways[best] * (if best == 3 then 1.1 else 1)
	if body.Heavy and best == 3 then
		body.At += frame.RightVector * (ways[best] * SLIPS * (if aside < 0 then -1 else 1))
	end
	body.Asleep, body.Calm = false, 0
	for index in inside do
		local ball = body.Balls[index]
		Meet(body, body.Turn:VectorToWorldSpace(ball.At) - out * ball.Thick, out, goes * (if body.Heavy then HEAVY else PASSES), 0.1, 0.2)
	end
end

-- Kept from tick to tick, so that a heap that moves makes no new tables.
local floors: { Floor } = {}

local function Move(heap: Heap, frame: CFrame, goes: Vector3, seconds: number)
	local bodies = heap.Bodies
	local awake = false
	for index, body in bodies do
		if body.Asleep then
			continue
		end
		awake = true
		body.Since += seconds
		body.Touched = false
		local x, z = body.At.X, body.At.Z
		local here = Path.Height(x, z)
		local up = Vector3.new(here - Path.Height(x + 0.5, z), 0.5, here - Path.Height(x, z + 0.5)).Unit
		local floor = floors[index] or { Up = up, High = {} }
		floors[index], floor.Up = floor, up
		for number, ball in body.Balls do
			local arm = body.Turn:VectorToWorldSpace(ball.At)
			floor.High[number] = Path.Height(x + arm.X, z + arm.Z)
		end
	end
	local short = seconds / STEPS
	for _ = 1, if awake then STEPS else 0 do
		for index, body in bodies do
			if not body.Asleep then
				body.Velocity -= Vector3.yAxis * GRAVITY * short
				Land(body, floors[index])
				Stay(body)
			end
		end
		for index, body in bodies do
			if body.Log and not body.Asleep then
				for number, other in bodies do
					if other.Log and (number > index or (other.Asleep and number ~= index)) then
						Jostle(body, other)
					end
				end
			end
		end
		for _, body in bodies do
			if body.Asleep then
				continue
			end
			body.At += body.Velocity * short
			local turn = body.Spin.Magnitude * short
			if turn > 1e-5 then
				body.Turn = (CFrame.fromAxisAngle(body.Spin.Unit, turn) * body.Turn):Orthonormalize()
			end
		end
	end
	for _, body in bodies do
		-- Last, so that none is drawn inside the car. It wakes one that lies.
		Shove(body, frame, goes)
		if body.Asleep then
			continue
		end
		if body.Velocity.Y > RISES then
			body.Velocity = Vector3.new(body.Velocity.X, RISES, body.Velocity.Z)
		end
		if body.Touched then
			-- Harder and harder to move as time goes by, so that all of it lies in the end.
			local late = 1 + math.max(body.Since - 1.5, 0) * 2.5
			body.Velocity *= math.exp(-SLIDES * late * seconds)
			body.Spin *= math.exp(-ROLLS * late * seconds)
		end
		if body.Touched and body.Velocity.Magnitude < SLOW and body.Spin.Magnitude * body.Reach < SLOW * 2 then
			body.Calm += seconds
		else
			body.Calm = 0
		end
		body.Asleep = body.Calm > CALM or (body.Touched and body.Since > LONGEST)
		if body.Asleep then
			body.Velocity, body.Spin = Vector3.zero, Vector3.zero
		end
		Pose(body)
	end
end

-- One tick with the car at `frame`, which goes at `goes`.
function Breaks.Step(frame: CFrame, goes: Vector3, seconds: number)
	for _, heap in heaps do
		Move(heap, frame, goes, seconds)
	end
end

-- The skin takes its grain from where a part stands, so on one that moves it would swim. This gives a part the grain that
-- what stands at `home` has, for good, and wood the place along it where it was hit.
local GRAIN = Vector3.new(0.137, 0.219, 0.173)
local function Grain(part: MeshPart, home: Vector3, stone: boolean, torn: number?)
	local at = home * GRAIN
	-- `Skin` undoes this. White, as all parts are, says that there is nothing to read.
	if stone then
		part.Color = Color3.new((at.X % 1 * 9 + 4) / 17, (at.Y % 1 * 9 + 4) / 17, (at.Z % 1 * 9 + 4) / 17)
	else
		local hit = if torn then math.clamp(math.round(torn / 0.03) + 1, 1, 254) else 0
		part.Color = Color3.fromRGB(math.floor(at.X % 1 * 32) * 7 + 8, math.floor(at.Y % 1 * 32) * 7 + 8, hit)
	end
end

-- For a post, which others knock over: it keeps the grain it has where it stands now.
function Breaks.Keep(post: MeshPart)
	Grain(post, post.Position, false)
end

export type Kind = { Breaks: number, Costs: number, Sound: string, Size: number, Heavy: boolean? }

-- `Torn` is how many metres along the wood the bark is torn off it.
export type Item = { Part: MeshPart, Balls: { Ball }, Torn: number? }

-- A thing that comes loose as it is, in one part or some. `start` gives them their first speed.
function Breaks.Whole(items: { Item }, kind: Kind, start: (hit: Hit, bodies: { Body }) -> ()): Thing
	local homes, heap = {}, nil :: Heap?
	local grains = {}
	for index, item in items do
		homes[index] = item.Part.CFrame
	end
	return {
		Breaks = kind.Breaks, Costs = kind.Costs, Sound = kind.Sound, Size = kind.Size, Down = false,
		Break = function(hit)
			local bodies = {}
			for index, item in items do
				-- A post may lean by now.
				item.Part.CFrame = homes[index]
				grains[index] = item.Part.Color
				Grain(item.Part, item.Part.Position, kind.Sound == "Stone", item.Torn)
				bodies[index] = Loose(item.Part, item.Balls, false, kind.Heavy == true)
			end
			start(hit, bodies)
			heap = Add(bodies)
		end,
		Mend = function()
			if heap then
				Clear(heap)
				heap = nil
			end
			for index, item in items do
				item.Part.CFrame, item.Part.Color = homes[index], grains[index]
			end
		end,
	}
end

-- A thing that comes apart: `pieces` makes what it falls into, right where it is, and `start` gives them their first speed.
-- They are logs, or parts of one.
function Breaks.Apart(part: MeshPart, kind: Kind, pieces: (hit: Hit) -> { Item }, start: (hit: Hit, bodies: { Body }) -> ()): Thing
	local heap: Heap? = nil
	return {
		Breaks = kind.Breaks, Costs = kind.Costs, Sound = kind.Sound, Size = kind.Size, Down = false,
		Break = function(hit)
			local bodies = {}
			for index, item in pieces(hit) do
				Grain(item.Part, part.Position, false, item.Torn)
				bodies[index] = Loose(item.Part, item.Balls, true, kind.Heavy == true)
			end
			start(hit, bodies)
			heap = Add(bodies)
			part.Transparency = 1
		end,
		Mend = function()
			if heap then
				Clear(heap)
				for _, body in heap.Bodies do
					body.Part:Destroy()
				end
				heap = nil
			end
			part.Transparency = 0
		end,
	}
end

return Breaks
