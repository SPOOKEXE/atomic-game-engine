--!strict
-- Where the solid things of the verge stand: stones, a wall, fences, markers and signs at the bends, logs, drains.
-- `Strew.Prepare` comes first, as they stand on the ground it read.

local Path = require(script.Parent.Parent.RallyTrack.Path)
local Pen = require(script.Parent.Pen)
local Shapes = require(script.Parent.Shapes)
local Skin = require(script.Parent.Skin)
local Strew = require(script.Parent.Strew)

local Things = {}

export type Collider = { X: number, Z: number, Radius: number }

-- One over the radius from which a bend gets reflectors, a warning, and chevrons.
local BEND, WARNED, TIGHT = 1 / 330, 1 / 110, 1 / 85
local POSTS_APART = 3
local SPANS_A_MESH = 8
-- What casts a shadow. The sun of this day is too weak for the rest, which are thin or stand deep in grass.
local CASTS: { [string]: boolean } = { Boulder = true, Marker = true, Logs = true }
local WIRES = { 0.28, 0.5, 0.72, 0.94, 1.1 }

local colliders: { Collider } = {}
-- Round what must stay free of plants.
local clear: { Strew.Clear } = {}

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
	local set = Shapes.Make(store)
	local material = Skin.Make(store)
	local random = Random.new(5519)

	local function Put(name: string, shape: Shapes.Shape, at: CFrame, scale: number)
		local part = Instance.new("MeshPart")
		part.Name = name
		part.Anchored = true
		part.CanCollide = false
		part.CanTouch = false
		part.CanQuery = false
		part.CastShadow = CASTS[name] == true
		part.Size = shape.Size * scale
		part.CFrame = at * CFrame.new(shape.Middle * scale)
		part.MeshId = shape.Id
		part.Color = Color3.new(1, 1, 1)
		part.MaterialInstance = material
		part.Parent = parent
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
	local function Stop(at: Vector3, radius: number)
		table.insert(colliders, { X = at.X, Z = at.Z, Radius = radius })
	end

	-- Stones: groups of a few round a larger one, more of them where the ground is open.
	for hand = 1, 2 do
		local along = 20 * random:NextNumber()
		while along < Path.Length do
			local spruce, birch, bracken, open = Strew.Stand(along, hand)
			local rocky = bracken + 0.8 * open + 0.35 * birch + 0.25 * spruce
			if random:NextNumber() < rocky * 0.75 then
				local past = 1.9 + 9 * random:NextNumber() ^ 1.4
				if random:NextNumber() < 0.2 * (bracken + open) and past > 3.6 then
					local scale = 0.85 + 0.7 * random:NextNumber()
					local at = Place(along, hand, past + 1.5)
					Put("Outcrop", set.Outcrops[random:NextInteger(1, 3)], CFrame.new(at - Vector3.yAxis * 0.25) * CFrame.Angles(0, random:NextNumber() * 6.28, 0), scale)
					Stop(at, 1.7 * scale)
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
					Put("Boulder", set.Boulders[random:NextInteger(1, 7)], CFrame.new(at - Vector3.yAxis * 0.12 * scale) * tilt, scale)
					if scale > 0.55 then
						Stop(at, 0.55 * scale)
						table.insert(clear, { Along = along + offAlong, Hand = hand, Past = there, Reach = 0.75 * scale })
					end
				end
			end
			along += 9 + 26 * random:NextNumber()
		end
	end

	-- Open ground is fenced, and the longest piece of it has a wall instead.
	type Run = { From: number, To: number, Hand: number }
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
			for along = run.From, math.min(run.To, run.From + 190), Shapes.WALL do
				local from, to = Place(along, run.Hand, past), Place(along + Shapes.WALL, run.Hand, past)
				local side = (to - from).Unit
				local at = CFrame.fromMatrix((from + to) * 0.5 - Vector3.yAxis * 0.06, side, Vector3.yAxis, side:Cross(Vector3.yAxis).Unit)
				Put("Wall", set.Walls[random:NextInteger(1, 3)], at, 1.04)
				for step = 0, 2 do
					Stop(from:Lerp(to, step / 3), 0.4)
				end
				table.insert(clear, { Along = along + Shapes.WALL / 2, Hand = run.Hand, Past = past, Reach = 1.5 })
			end
			continue
		end
		-- Wires hang from post to post. A few spans share a mesh: one for the whole fence would be a box over the road, which
		-- every ray there has to search.
		local wires: Shapes.Sheet, start, spans = Shapes.New(), Vector3.zero, 0
		local before: Vector3? = nil
		local function Hang()
			if spans > 0 then
				Put("Wires", Shapes.Finish(wires, "Wires", store, false), CFrame.new(start), 1)
			end
			spans = 0
		end
		for along = run.From, run.To, POSTS_APART do
			local past = 4.7 + 0.5 * math.sin(along / 37)
			local at = Place(along + 0.3 * random:NextNumber(), run.Hand, past)
			local lean = CFrame.Angles(0.14 * (random:NextNumber() - 0.5), random:NextNumber() * 6.28, 0.14 * (random:NextNumber() - 0.5))
			Put("Post", set.Post[random:NextInteger(1, 3)], CFrame.new(at) * lean, 1)
			if before then
				if spans == 0 then
					wires, start = Shapes.New(), before
					wires.Colour, wires.Made, wires.Rough = Pen.Colour(96, 98, 98), Skin.PAINT, 0.35
				end
				for _, high in WIRES do
					local from, to = before - start + Vector3.yAxis * high, at - start + Vector3.yAxis * high
					local slack = (from + to) * 0.5 - Vector3.yAxis * (0.015 + 0.05 * random:NextNumber())
					Shapes.Rod(wires, from, slack, 0.0022, 0.0022, 3, nil, true)
					Shapes.Rod(wires, slack, to, 0.0022, 0.0022, 3, nil, true)
				end
				spans += 1
				if spans == SPANS_A_MESH then
					Hang()
				end
			end
			before = at
		end
		Hang()
	end

	-- Bends: white posts on the outside, white stones at a few, a warning before the sharp ones, chevrons in the tight.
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
		local stones = random:NextNumber() < 0.45 and sharpest < TIGHT
		for post = from, along, if stones then 9 else 17 do
			if stones then
				Put("Marker", set.Marker, Facing(post, outer, 0.35, 1, 1.5 + 0.35 * (random:NextNumber() - 0.5)), 0.85 + 0.35 * random:NextNumber())
				Stop(Place(post, outer, 0.35), 0.4)
			else
				local lean = CFrame.Angles(0.07 * (random:NextNumber() - 0.5), 0, 0.12 * (random:NextNumber() - 0.5))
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
				local sign = if random:NextNumber() < 0.2 then set.Caution elseif bends * way > 0 then set.BendRight else set.BendLeft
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
				Put("Logs", set.Logs, Facing(at, hand, 3.3, 1, 0.06), 1)
				for step = -2, 2 do
					Stop(Place(at + step, hand, 3.3), 1.1)
				end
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
end

return Things
