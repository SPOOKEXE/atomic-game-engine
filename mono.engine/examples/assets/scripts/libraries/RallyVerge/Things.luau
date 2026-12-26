--!strict
-- Where the solid things of the verge stand: stones, a wall, fences and gates, markers and signs at the bends, logs, fallen
-- wood, drains.
-- `Strew.Prepare` comes first, as they stand on the ground it read.

local Path = require(script.Parent.Parent.RallyTrack.Path)
local Breaks = require(script.Parent.Breaks)
local Chips = require(script.Parent.Chips)
local Fence = require(script.Parent.Fence)
local Loose = require(script.Parent.Loose)
local Pace = require(script.Parent.Parent.RallyShared.Pace)
local Shapes = require(script.Parent.Shapes)
local Skin = require(script.Parent.Skin)
local Strew = require(script.Parent.Strew)

local Things = {}

export type Collider = Breaks.Collider

-- One over the radius from which a bend gets reflectors, a warning, and chevrons.
local BEND, WARNED, TIGHT = 1 / 330, 1 / 110, 1 / 85
-- What casts a shadow. The sun of this day is too weak for the rest, which are thin or stand deep in grass.
local CASTS: { [string]: boolean } = { Boulder = true, Marker = true, Logs = true, Trunk = true }
-- The strip on the right where the filmed car runs on the grass. Nothing new stands there.
local FILMED = { Hand = 2, From = 125, To = 200 }
-- Metres from the ground to the lower edge of the car's bumper, and some.
local BUMPER = 0.3
-- Metres from the middle of a stone to its sides from which it is rock and does not give way.
local ROCK = 0.35
-- Metres of road in which one thing is not seen twice.
local VIEW = 150

local colliders: { Collider } = {}
-- Round what must stay free of plants.
local clear: { Strew.Clear } = {}
local fences: Fence.Fence? = nil

-- Boughs on the ground, by square of `CELL` metres. A car goes over them and leaves them flat.
type Limb = { Part: MeshPart, Half: number }
local CELL = 8
local limbs: { [number]: { Limb } } = {}

local function CellOf(x: number, z: number): number
	return math.floor(x / CELL) * 65536 + math.floor(z / CELL)
end

function Things.Colliders(): { Collider }
	return colliders
end

-- Places a tall plant would hide or grow through.
function Things.Clearings(): { Strew.Clear }
	return clear
end

function Things.Build(parent: Instance, store: Instance)
	table.clear(colliders)
	table.clear(clear)
	table.clear(limbs)
	Pace.Spend(30000)
	local set = Shapes.Make(store)
	-- A client builds the shader in one go, so that gets a frame of its own.
	Pace.Spend(27000)
	local material = Skin.Make(store)
	local random = Random.new(5519)
	-- For what was put there later, so that all the rest stays where it was.
	local loose = Random.new(2261)

	local function Put(name: string, shape: Shapes.Shape, at: CFrame, scale: number, stretch: Vector3?): MeshPart
		local size = Vector3.one * scale * (stretch or Vector3.one)
		local part = Instance.new("MeshPart")
		part.Name = name
		part.Anchored = true
		part.CanCollide = false
		part.CanTouch = false
		part.CanQuery = false
		part.CastShadow = CASTS[name] == true
		part.Size = shape.Size * size
		part.CFrame = at * CFrame.new(shape.Middle * size)
		part.MeshId = shape.Id
		part.Color = Color3.new(1, 1, 1)
		part.MaterialInstance = material
		part.Parent = parent
		return part
	end
	local function Place(along: number, hand: number, past: number): Vector3
		local x, y, z = Strew.Ground(along, hand, past)
		return Vector3.new(x, y, z)
	end
	-- Upright there, with its face to whoever drives with the road's direction (`way` 1) or against it (-1).
	local function Facing(along: number, hand: number, past: number, way: number, turn: number): CFrame
		local at = Place(along, hand, past)
		local ahead = Path.Point(along + 1, 0) - Path.Point(along - 1, 0)
		local flat = Vector3.new(ahead.X, 0, ahead.Z).Unit * way
		return CFrame.lookAt(at, at + flat) * CFrame.Angles(0, turn, 0)
	end
	-- Without a thing it is as solid as rock.
	local function Stop(at: Vector3, radius: number, thing: Breaks.Thing?)
		table.insert(colliders, { X = at.X, Z = at.Z, Radius = radius, Thing = thing })
	end

	-- What grows against wood that has lain there for years: grass that leans in over it from both sides, low bushes, dead
	-- bracken, twigs. In bunches, so that it hides the wood here and there and shows it between. `turn` 0 lies along the road.
	local over = Random.new(9147)
	local function Overgrow(along: number, hand: number, past: number, turn: number, half: number, wide: number)
		local seed = along * 0.13
		for step = -half, half, 0.24 do
			for side = -1, 1, 2 do
				local thick = math.noise(step * 0.9, seed, side * 3.5) + 0.35 * (over:NextNumber() - 0.5)
				local off = step + 0.2 * (over:NextNumber() - 0.5)
				local out = side * wide * (0.75 + 0.6 * over:NextNumber())
				local pick, size, tone, warm = over:NextNumber(), over:NextNumber(), over:NextNumber(), over:NextNumber()
				if thick < -0.1 then
					continue
				end
				local place, own = along + off * math.cos(turn) - out * math.sin(turn), past + off * math.sin(turn) + out * math.cos(turn)
				local x, _, z = Strew.Ground(place, hand, own)
				local farX, _, farZ = Strew.Ground(place, hand, own + 1)
				-- Its own X to the wood.
				local heading = math.atan2(-(farZ - z), farX - x) + (if side < 0 then 0 else math.pi) + 1.1 * (warm - 0.5)
				local kind, scale = "Bilberry", 0.55 + 0.4 * size
				if pick < 0.36 then
					kind, scale = if pick < 0.18 then "GrassLean1" else "GrassLean2", 0.42 + 0.34 * size
				elseif pick < 0.58 then
					kind, scale = if pick < 0.47 then "GrassStraw1" else "GrassLong2", 0.42 + 0.3 * size
				elseif pick < 0.7 then
					kind, scale = "BrackenDead1", 0.42 + 0.3 * size
				elseif pick < 0.78 then
					kind, scale = "Sticks", 0.6 + 0.5 * size
				end
				Strew.Plant(kind, place, hand, own, scale, 0.5, 0.72 + 0.2 * tone, 0.3 + 0.5 * warm, nil, heading)
			end
		end
	end

	-- Circles along the wood of a part that is as large as its shape, as thick as the wood and with none past its ends. Taken
	-- from the part and not from the road, so that a car hits what is seen on either hand.
	local function StopAlong(part: MeshPart, shape: Shapes.Shape, thing: Breaks.Thing)
		local wood = assert(shape.Wood, "only a trunk knows its wood")
		for index = 1, #wood - 1 do
			local a, b = wood[index], wood[index + 1]
			local count = math.ceil((b.At - a.At).Magnitude / 0.4)
			for step = if index == 1 then 0 else 1, count do
				local thick = a.Thick + (b.Thick - a.Thick) * step / count
				local at = a.At:Lerp(b.At, step / count)
				if index == 1 and step == 0 then
					at += (b.At - a.At).Unit * thick
				elseif index == #wood - 1 and step == count then
					at -= (b.At - a.At).Unit * thick
				end
				Stop(part.CFrame:PointToWorldSpace(at - shape.Middle), thick, thing)
			end
		end
	end

	-- The circles that fill a part's shape, where the part stands.
	local function StopAll(part: MeshPart, shape: Shapes.Shape, scale: number, thing: Breaks.Thing?)
		for _, stop in assert(shape.Stops, "only what is solid has circles") do
			Stop(part.CFrame:PointToWorldSpace((stop.At - shape.Middle) * scale), stop.Thick * scale, thing)
		end
	end
	-- For a stone that lies aslant on `ground`. One lower than the bumper goes under the car.
	local function StopStone(part: MeshPart, shape: Shapes.Shape, scale: number, ground: number)
		local half, turned = part.Size / 2, part.CFrame
		-- Its box leans, and it does not reach into the corners of that.
		local tall = math.abs(turned.UpVector.Y) * half.Y + 0.5 * (math.abs(turned.RightVector.Y) * half.X + math.abs(turned.LookVector.Y) * half.Z)
		if part.Position.Y + tall - ground > BUMPER then
			StopAll(part, shape, scale, if (half.X + half.Z) / 2 < ROCK then Loose.Stone(part) else nil)
		end
	end

	-- Flat on the ground there, its +X away from the road before `turn`. `span` metres of ground say how it lies.
	local function Bed(along: number, hand: number, past: number, turn: number, span: number): CFrame
		local half = span / 2
		local out = Place(along, hand, past + half) - Place(along, hand, past - half)
		local ahead = (Place(along + half, hand, past) - Place(along - half, hand, past)) * (hand * 2 - 3)
		local up = out:Cross(ahead).Unit
		return CFrame.fromMatrix(Place(along, hand, past), out.Unit, up, out.Unit:Cross(up)) * CFrame.Angles(0, turn, 0)
	end
	local function Free(along: number, hand: number, past: number, reach: number): boolean
		for _, one in clear do
			if one.Hand == hand and (one.Along - along) ^ 2 + (one.Past - past) ^ 2 < (one.Reach + reach) ^ 2 then
				return false
			end
		end
		return true
	end
	local function Filmed(hand: number, from: number, to: number): boolean
		return hand == FILMED.Hand and from < FILMED.To and to > FILMED.From
	end

	-- Stones: groups of a few round a larger one, more of them where the ground is open.
	for hand = 1, 2 do
		local along = 20 * random:NextNumber()
		while along < Path.Length do
			Pace.Spend(15)
			local spruce, birch, bracken, open = Strew.Stand(along, hand)
			local rocky = bracken + 0.8 * open + 0.35 * birch + 0.25 * spruce
			if random:NextNumber() < rocky * 0.75 then
				local past = 1.9 + 9 * random:NextNumber() ^ 1.4
				if random:NextNumber() < 0.2 * (bracken + open) and past > 3.6 then
					local scale = 0.85 + 0.7 * random:NextNumber()
					local at = Place(along, hand, past + 1.5)
					local shape = set.Outcrops[random:NextInteger(1, 3)]
					StopAll(Put("Outcrop", shape, CFrame.new(at - Vector3.yAxis * 0.25) * CFrame.Angles(0, random:NextNumber() * 6.28, 0), scale), shape, scale)
					table.insert(clear, { Along = along, Hand = hand, Past = past + 1.5, Reach = 2.2 * scale })
				end
				for index = 1, random:NextInteger(1, 4) do
					local scale = if index == 1 then 0.6 + 1.3 * random:NextNumber() ^ 2 else 0.2 + 0.45 * random:NextNumber()
					local offAlong, offPast = 0, 0
					if index > 1 then
						offAlong, offPast = (random:NextNumber() - 0.5) * 5, (random:NextNumber() - 0.5) * 3.2
					end
					local there = math.max(past + offPast, 1.2 + scale * 0.6)
					local at = Place(along + offAlong, hand, there)
					local tilt = CFrame.Angles((random:NextNumber() - 0.5) * 0.5, random:NextNumber() * 6.28, (random:NextNumber() - 0.5) * 0.5)
					local shape = set.Boulders[random:NextInteger(1, 7)]
					StopStone(Put("Boulder", shape, CFrame.new(at - Vector3.yAxis * 0.12 * scale) * tilt, scale), shape, scale, at.Y)
					if scale > 0.55 then
						table.insert(clear, { Along = along + offAlong, Hand = hand, Past = there, Reach = 0.75 * scale })
					end
				end
			end
			along += 9 + 26 * random:NextNumber()
		end
	end

	-- Open ground is fenced, and the longest piece of it has a wall instead.
	type Run = { From: number, To: number, Hand: number }
	Chips.Make(parent)
	local wire = Fence.new(store, Put, Stop)
	fences = wire
	local lines: { Run } = {}
	local gates: { number } = {}

	-- A field gate between two thick posts, from `along` on, and the two wheel tracks that lead to it. It gives the posts.
	local function Gate(along: number, hand: number, past: number): (Fence.Post, Fence.Post)
		local wide = Shapes.GATE + 0.25
		local a, b = Place(along, hand, past), Place(along + wide, hand, past)
		local side = (b - a).Unit
		local x, _, z = Strew.Ground(along, hand, past + 1)
		local out = (Vector3.new(x, a.Y, z) - a).Unit
		-- Some were left open, where the ground behind lets them.
		local turn = if random:NextNumber() < 0.8 then 0.18 + 0.5 * random:NextNumber() else 0
		if turn > 0 and Place(along + wide * math.cos(turn), hand, past + wide * math.sin(turn)).Y > a.Y + 0.12 then
			turn = 0
		end
		local way = (side * math.cos(turn) + out * math.sin(turn)).Unit
		local back = way:Cross(Vector3.yAxis).Unit
		local gate = Put("Gate", set.Gate, CFrame.fromMatrix(a + way * 0.1, way, back:Cross(way), back) * CFrame.Angles(0, 0, -0.012 - 0.03 * loose:NextNumber()), 1)
		local swings = Loose.Gate(gate, set.Gate)
		for step = 1, 4 do
			Stop(a + way * (Shapes.GATE * step / 4), 0.28, swings)
		end
		local heading = math.atan2(-out.Z, out.X)
		for track = -1, 1, 2 do
			local place = along + wide / 2 + track * 0.8
			for own = -0.7, past + 1, 0.55 do
				if own > 0.5 then
					Strew.Plant(if random:NextNumber() < 0.5 then "Rut1" else "Rut2", place, hand, own, 1.05, 1, 1, 0.5, nil, heading + 0.1 * (random:NextNumber() - 0.5))
				end
				Strew.Plant("Grit", place + 0.5 * (random:NextNumber() - 0.5), hand, own, 0.7 + 0.4 * random:NextNumber(), 1, 1, 0.5)
			end
			for own = -0.4, past, 0.9 do
				table.insert(clear, { Along = place, Hand = hand, Past = own, Reach = 0.62 })
			end
		end
		table.insert(clear, { Along = along + wide / 2, Hand = hand, Past = past, Reach = 1.9 })
		table.insert(gates, along)
		local function Stand(at: Vector3): Fence.Post
			local lean = CFrame.Angles(0.06 * (random:NextNumber() - 0.5), random:NextNumber() * 6.28, 0.06 * (random:NextNumber() - 0.5))
			local part = Put("GatePost", set.GatePost, CFrame.new(at) * lean, 1)
			Stop(at, 0.28, Loose.GatePost(part, set.GatePost))
			return wire:Post(at, part, nil, false)
		end
		return Stand(a), Stand(b)
	end

	-- A wire fence. Posts stand unevenly and some out of line; every so often a length of it lies in the grass.
	local function Row(run: Run, past: (along: number) -> number, apart: number, gate: number?)
		table.insert(lines, run)
		local before: Fence.Post? = nil
		local along = run.From
		local breaks = along + 16 + 55 * random:NextNumber()
		local fallen = 0
		while along <= run.To do
			Pace.Spend(65)
			local own = past(along)
			if gate and along + apart > gate then
				-- The wires end at one of its posts and begin again at the other.
				local first, second = Gate(gate, run.Hand, past(gate))
				if before then
					wire:Join(before, first)
				end
				before, along = second, gate + Shapes.GATE + 0.25 + apart
				gate = nil
				continue
			end
			if along > breaks then
				fallen = random:NextInteger(1, 3)
				breaks = along + 45 + 70 * random:NextNumber()
			end
			local odd = random:NextNumber() < 0.16
			own += (random:NextNumber() - 0.5) * (if odd then 0.7 else 0.12)
			local at = Place(along, run.Hand, own)
			if fallen > 0 then
				-- It rotted through, and lies more or less along the fence.
				fallen -= 1
				local top = Place(along + 1.2 * random:NextNumber() + 0.4, run.Hand, own + (random:NextNumber() - 0.3) * 1.6)
				local way = (top - at).Unit
				local right = way:Cross(Vector3.yAxis).Unit
				Put("OldPost", set.Post[random:NextInteger(1, 3)], CFrame.fromMatrix(at + Vector3.yAxis * 0.05, right, way, right:Cross(way)), 1)
				before = wire:Post(at, nil, before, false)
			else
				local tilt = if odd then 0.62 else 0.2
				local lean = CFrame.Angles(tilt * (random:NextNumber() - 0.5), random:NextNumber() * 6.28, tilt * (random:NextNumber() - 0.5))
				local part = Put("Post", set.Post[random:NextInteger(1, 3)], CFrame.new(at) * lean, 0.86 + 0.24 * random:NextNumber())
				before = wire:Post(at, part, before, random:NextNumber() < 0.34)
			end
			along += apart * (0.86 + 0.28 * random:NextNumber())
		end
		wire:Close()
	end
	-- A place for a gate in a run, away from stones and from the last gate.
	local function GateIn(run: Run, past: (along: number) -> number): number?
		for _ = 1, 6 do
			local at = run.From + 6 + math.max(run.To - run.From - 16, 0) * random:NextNumber()
			local alone = run.To - run.From > 30 and Free(at + 1.8, run.Hand, past(at), 1.6)
			for _, other in gates do
				alone = alone and math.abs(other - at) > 2 * VIEW
			end
			if alone then
				return at
			end
		end
		return nil
	end

	local runs: { Run } = {}
	for hand = 1, 2 do
		local from: number? = nil
		for along = 0, Path.Length, 6 do
			local _, _, bracken, open = Strew.Stand(along, hand)
			if open > 0.17 and open + bracken > 0.5 and along < Path.Length - 6 then
				from = from or along
			elseif from then
				if along - from > 60 then
					table.insert(runs, { From = from + 8, To = along - 8, Hand = hand })
				end
				from = nil
			end
		end
	end
	table.sort(runs, function(a: Run, b: Run)
		return a.To - a.From > b.To - b.From
	end)
	for index, run in runs do
		if index <= 3 then
			local past = 3.4
			table.insert(lines, run)
			for along = run.From, math.min(run.To, run.From + 190), Shapes.WALL do
				Pace.Spend(15)
				local from, to = Place(along, run.Hand, past), Place(along + Shapes.WALL, run.Hand, past)
				local side = (to - from).Unit
				local at = CFrame.fromMatrix((from + to) * 0.5 - Vector3.yAxis * 0.06, side, Vector3.yAxis, side:Cross(Vector3.yAxis).Unit)
				Put("Wall", set.Walls[random:NextInteger(1, 3)], at, 1.04)
				for step = 0, 2 do
					Stop(from:Lerp(to, step / 3), 0.4)
				end
				if along + Shapes.WALL > math.min(run.To, run.From + 190) then
					Stop(to, 0.4)
				end
				table.insert(clear, { Along = along + Shapes.WALL / 2, Hand = run.Hand, Past = past, Reach = 1.5 })
			end
			continue
		end
		local function Past(at: number): number
			return 4.7 + 0.5 * math.sin(at / 37)
		end
		Row(run, Past, 3, GateIn(run, Past))
	end

	-- Bends: white posts on the outside, white stones at a few, a warning before the sharp ones, chevrons in the tight.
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
			Pace.Spend(40)
			if stones then
				Put("Marker", set.Marker, Facing(post, outer, 0.35, 1, 1.5 + 0.35 * (bending:NextNumber() - 0.5)), 0.85 + 0.35 * bending:NextNumber())
				Stop(Place(post, outer, 0.35), 0.4)
			else
				local lean = CFrame.Angles(0.07 * (bending:NextNumber() - 0.5), 0, 0.12 * (bending:NextNumber() - 0.5))
				Put("Reflector", set.Reflector, Facing(post, outer, 0.05, 1, 0) * lean, 1)
			end
		end
		if sharpest > TIGHT then
			for step = -1, 1 do
				-- Seen from both ways, so there are two boards at each place, each turned to the road and to who comes.
				-- They stand a little apart, or they would cut through each other.
				for _, way in { 1, -1 } do
					local at = Facing(apex + step * 11 - way * 0.5, outer, 1.5, way, bends * way * 0.35)
					Put("Chevron", if bends * way > 0 then set.ChevronRight else set.ChevronLeft, at, 1)
				end
				table.insert(clear, { Along = apex + step * 11, Hand = outer, Past = 1.5, Reach = 1.8 })
			end
		end
		if sharpest > WARNED then
			for _, way in { 1, -1 } do
				local before = if way > 0 then from - 75 else along + 75
				local hand = if way > 0 then 2 else 1
				local sign = if bending:NextNumber() < 0.2 then set.Caution elseif bends * way > 0 then set.BendRight else set.BendLeft
				Put("Sign", sign, Facing(before, hand, 0.9, way, 0), 1)
				table.insert(clear, { Along = before, Hand = hand, Past = 0.9, Reach = 1.4 })
			end
		end
		along += 4
	end

	for hand = 1, 2 do
		local at = 300 + 400 * random:NextNumber()
		while at < Path.Length - 100 do
			local spruce = Strew.Stand(at, hand)
			if spruce > 0.35 and math.abs(Path.Curve(at)) < BEND then
				StopAll(Put("Logs", set.Logs[1], Facing(at, hand, 3.3, 1, 0.06), 1), set.Logs[1], 1)
				table.insert(clear, { Along = at, Hand = hand, Past = 3.3, Reach = 3.2 })
				at += 500
			end
			at += 90 + 200 * random:NextNumber()
		end
		for drain = 60 * hand, Path.Length, 130 do
			local ground = Facing(drain, hand, -0.75, 1, 0)
			Put("Drain", set.Drain, ground * CFrame.new(0, 0.005, 0), 1)
		end
	end

	-- Things that stand there once and nowhere else, along the first kilometre: a road where each stone and post has a
	-- brother is a pattern, and these are what one remembers of it.
	Pace.Spend(6000)
	local single = Shapes.Single(store)
	local function Once(name: string, shape: Shapes.Shape, along: number, past: number, turn: number, reach: number): MeshPart
		table.insert(clear, { Along = along, Hand = 2, Past = past, Reach = reach })
		return Put(name, shape, Facing(along, 2, past, 1, turn), 1)
	end
	StopAll(Once("Slab", single.Slab, 66, 1.7, 0.5, 1.15), single.Slab, 1)
	do
		-- Its post alone stops a car: the stick breaks and the tape gives way.
		local post = Once("Taped", single.Taped, 77, 1.15, 0.06, 0.5)
		local tape = Put("Tape", single.Tape, Facing(77, 2, 1.15, 1, 0.06), 1)
		Stop(Place(77, 2, 1.15), 0.09, Loose.Taped(post, single.Taped, tape, single.Tape))
	end
	table.insert(clear, { Along = 74.4, Hand = 2, Past = 1.15, Reach = 0.5 })
	do
		local coil = Once("Coil", single.Coil, 258, 0.9, 0.4, 1.5)
		StopAll(coil, single.Coil, 1, Loose.Coil(coil, single.Coil))
	end

	-- Old fences at the edge of the wood, a short piece now on this side and now on that.
	local function Crossed(hand: number, from: number, to: number): boolean
		for _, line in lines do
			if line.Hand == hand and from < line.To and to > line.From then
				return true
			end
		end
		return false
	end
	local function Wooded(from: number, long: number, hand: number, gate: number?)
		local run = { From = from, To = from + long, Hand = hand }
		local function Past(at: number): number
			return 2.75 + 0.45 * math.sin(at / 11) + 0.2 * math.sin(at / 4.3)
		end
		Row(run, Past, 3.6, gate or GateIn(run, Past))
	end
	Wooded(82, 47, 1, 104)
	-- One close beside the gravel, whose wires fan out as a driver passes. It draws from the loose dice, so that nothing
	-- after it moves.
	do
		local kept = random
		random = loose
		Row({ From = 8, To = 56, Hand = 2 }, function(at: number): number
			return 1.95 + 0.25 * math.sin(at / 9)
		end, 3.4)
		random = kept
	end
	local place = 330
	while place < Path.Length - 160 do
		local long = 40 + 60 * random:NextNumber()
		local hand = random:NextInteger(1, 2)
		local open = not Crossed(hand, place - 6, place + long + 6) and not Filmed(hand, place, place + long)
		for step = 0, long, 3 do
			open = open and Free(place + step, hand, 2.75, 0.3)
		end
		if open then
			Wooded(place, long, hand)
			place += 230 + 260 * random:NextNumber()
		end
		place += 25
	end

	-- Stones that the plough pushed aside and the grass has grown round, one or a few in a place and then none for long.
	local rolled, side = 33, 1
	while rolled < Path.Length - 20 do
		local own = 1.5 + 1.5 * loose:NextNumber()
		if Free(rolled, side, own, 0.8) and not Crossed(side, rolled - 2, rolled + 2) and not Filmed(side, rolled - 2, rolled + 2) then
			for index = 1, loose:NextInteger(1, 3) do
				local scale = if index == 1 then 0.75 + 0.6 * loose:NextNumber() else 0.25 + 0.3 * loose:NextNumber()
				local along = rolled + (if index == 1 then 0 else (loose:NextNumber() - 0.5) * 3)
				local past = own + (if index == 1 then 0 else 0.9 * loose:NextNumber())
				local at = Place(along, side, past)
				local tilt = CFrame.Angles((loose:NextNumber() - 0.5) * 0.5, loose:NextNumber() * 6.28, (loose:NextNumber() - 0.5) * 0.5)
				-- The third and the sixth shape carry the most moss.
				local shape = set.Boulders[if loose:NextNumber() < 0.6 then 3 * loose:NextInteger(1, 2) else loose:NextInteger(1, 7)]
				StopStone(Put("Boulder", shape, CFrame.new(at - Vector3.yAxis * 0.16 * scale) * tilt, scale), shape, scale, at.Y)
				if scale > 0.55 then
					table.insert(clear, { Along = along, Hand = side, Past = past, Reach = 0.4 * scale })
				end
			end
			rolled += 70 + 110 * loose:NextNumber()
			side = loose:NextInteger(1, 2)
		else
			rolled += 5
		end
	end

	Pace.Spend(20000)
	-- What wind, water and people leave there. One thing after another along the road at uneven steps, on either hand, and
	-- none again before the last of its shape is out of sight.
	type Card = { Name: string, Shape: Shapes.Shape, Half: number, Seen: number }
	local deck: { Card } = {}
	local function Deal(name: string, shapes: { Shapes.Shape })
		for _, shape in shapes do
			table.insert(deck, { Name = name, Shape = shape, Half = math.max(shape.Size.X, shape.Size.Z) / 2, Seen = -1000 })
		end
	end
	Deal("Limb", set.Limbs)
	Deal("Trunk", set.Trunks)
	Deal("OldLogs", { set.Logs[2], set.Logs[3] })
	Deal("Stump", set.Stumps)
	-- Another shape of the same thing comes sooner, boughs soonest.
	local last: { [string]: number } = {}
	place = 24
	while place < Path.Length - 20 do
		local card = deck[random:NextInteger(1, #deck)]
		local hand = random:NextInteger(1, 2)
		if place - card.Seen < VIEW or place - (last[card.Name] or -1000) < (if card.Name == "Limb" then 28 else 0.75 * VIEW) then
			place += 1.5
			continue
		end
		local name, half = card.Name, card.Half
		local spruce, birch = Strew.Stand(place, hand)
		local wood = spruce + birch
		local past, turn, reach = 0, 0, 0
		if name == "Limb" then
			turn, reach = random:NextNumber() * 6.28, half * 0.8
			past = 0.8 + half * math.abs(math.cos(turn)) + 1.3 * random:NextNumber()
		elseif name == "Trunk" then
			turn = 0.22 * (random:NextNumber() - 0.5)
			past, reach = 3.75 + half * math.abs(math.sin(turn)) + 0.7 * random:NextNumber(), 1.3
			turn += math.pi / 2
		elseif name == "OldLogs" then
			past, turn, reach = 3.6 + 0.8 * random:NextNumber(), 0.3 * (random:NextNumber() - 0.5), 1.9
		else
			past, turn, reach = 3.4 + 1.3 * random:NextNumber(), random:NextNumber() * 6.28, 0.7
		end
		-- Wood lies where trees are, and what cannot be driven over keeps out of fences.
		local solid = name ~= "Limb"
		if random:NextNumber() > wood + 0.25 or Filmed(hand, place - half, place + half) or not Free(place, hand, past, reach * 0.7) or (solid and Crossed(hand, place - half - 1, place + half + 1)) then
			place += 2
			continue
		end
		card.Seen, last[name] = place, place
		local size = if name == "Limb" then 1.15 + 0.55 * random:NextNumber() else 1
		-- A bough hangs in the grass by its twigs, one end of it off the ground.
		local rest = if solid then CFrame.new(0, -0.02, 0) else CFrame.new(0, 0.1, 0) * CFrame.Angles(0, 0, 0.1 + 0.12 * loose:NextNumber())
		local part = Put(name, card.Shape, Bed(place, hand, past, turn, if solid then 2.4 else 1.6) * rest, size)
		if name == "Limb" then
			local cell = CellOf(part.Position.X, part.Position.Z)
			local held = limbs[cell] or {}
			limbs[cell] = held
			table.insert(held, { Part = part, Half = half * size })
			table.insert(clear, { Along = place, Hand = hand, Past = past, Reach = reach * 0.3 })
		elseif name == "Trunk" then
			Overgrow(place, hand, past, (turn - math.pi / 2) * (3 - hand * 2), half * 0.96, 0.3)
			StopAlong(part, card.Shape, Loose.Trunk(part, card.Shape, Put))
			-- Only roughly along the wood, and mirrored on the left. Every plant of the loop hangs on these places, so they stay.
			for step = -4, 4 do
				local off = half * 0.95 * step / 4
				table.insert(clear, { Along = place + off * math.sin(turn), Hand = hand, Past = past + off * math.cos(turn), Reach = 0.7 })
			end
		elseif name == "OldLogs" then
			Overgrow(place, hand, past, turn * (3 - hand * 2), half * 0.9, card.Shape.Size.X * 0.42)
			StopAll(part, card.Shape, size, Loose.Pile(part, card.Shape, Put))
			table.insert(clear, { Along = place, Hand = hand, Past = past, Reach = 2.1 })
		else
			Stop(Place(place, hand, past), 0.34, Loose.Stump(part, card.Shape))
			table.insert(clear, { Along = place, Hand = hand, Past = past, Reach = 0.8 })
		end
		-- Two may lie close together, and then there is nothing for a while.
		place += if random:NextNumber() < 0.3 then 5 + 6 * random:NextNumber() else 13 + 32 * random:NextNumber()
	end
end

-- One tick with the car at `frame`, which goes at `goes`: what it broke moves, and boughs break under it.
function Things.Step(frame: CFrame, goes: Vector3, seconds: number)
	if fences then
		fences:Step(frame.Position, seconds)
	end
	Breaks.Step(frame, goes, seconds)
	for across = -1, 1 do
		for along = -1, 1 do
			local held = limbs[CellOf(frame.X + across * CELL, frame.Z + along * CELL)]
			if held == nil then
				continue
			end
			for index = #held, 1, -1 do
				local limb = held[index]
				local part = limb.Part
				local under = false
				for step = -2, 2 do
					local at = frame:PointToObjectSpace((part.CFrame * CFrame.new(limb.Half * step / 2, 0, 0)).Position)
					under = under or math.abs(at.X) < 1.4 and math.abs(at.Z) < 2.8
				end
				if under then
					-- Flat enough to pass below its floor.
					local flat = math.min(0.11 / part.Size.Y, 1)
					part.CFrame *= CFrame.new(0, -part.Size.Y * (1 - flat) / 2, 0)
					part.Size *= Vector3.new(1, flat, 1)
					table.remove(held, index)
				end
			end
		end
	end
end

return Things
