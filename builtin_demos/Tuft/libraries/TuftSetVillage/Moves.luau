--!strict
-- What moves in the village: the acorn and its sparks, the caps that give under Tuft, the swinging bridge,
-- lanterns, flags and the water wheel, and the neighbours. All of it follows from the shot and its clock.
--
-- The engine draws between two ticks, so a part that jumps is drawn for a moment where it was, or on the way. Only a
-- part that comes into sight is drawn at once where it is. So what is there in some shots only is hidden in the others
-- and never put out of the way, and what does not hide waits in the pose its shot begins with.

local Critter = require(script.Parent.Parent.TuftCritter) :: any
local Nature = require(script.Parent.Parent.TuftNature)
local Shapes = require(script.Parent.Parent.TuftNature.Shapes)
local Pace = require(script.Parent.Parent.TuftShow.Pace)

local Catch = require(script.Parent.Catch)
local Film = require(script.Parent.Film)
local Joinery = require(script.Parent.Joinery)
local Layout = require(script.Parent.Layout)
local Paint = require(script.Parent.Paint)
local Props = require(script.Parent.Props)

local Moves = {}

local Chance = Shapes.Chance
local Smooth = Layout.Smooth
local TAU = 2 * math.pi

local function V(x: number, y: number, z: number): Vector3
	return Vector3.new(x, y, z)
end

type Mover = (shot: number, seconds: number) -> ()

-- A part kept with the place it has in something that moves as one.
type Held = { Part: BasePart, Rest: CFrame }
local function hold(parts: { MeshPart }, frame: CFrame): { Held }
	local held = {}
	for index, part in parts do
		held[index] = { Part = part :: BasePart, Rest = frame:ToObjectSpace(part.CFrame) }
	end
	return held
end
local function put(held: { Held }, frame: CFrame)
	for _, one in held do
		one.Part.CFrame = frame * one.Rest
	end
end

local function show(parts: { BasePart }, shown: boolean)
	for _, part in parts do
		part.Visible = shown
	end
end

-- A spark: a star of four long points, the same from every side.
local function star(): Shapes.Shape
	local b = Shapes.New(80)
	for plane = 0, 2 do
		local x = if plane == 0 then Vector3.xAxis elseif plane == 1 then Vector3.yAxis else Vector3.zAxis
		local y = if plane == 0 then Vector3.yAxis elseif plane == 1 then Vector3.zAxis else Vector3.xAxis
		local out = x:Cross(y)
		for side = 1, -1, -2 do
			local first = Shapes.Point(b, Vector3.zero, out * side, 0, 0)
			for step = 0, 8 do
				local angle = step / 8 * TAU
				local reach = if step % 2 == 0 then 0.5 else 0.075
				Shapes.Point(b, (x * math.cos(angle) + y * math.sin(angle)) * reach, out * side, 0, 0)
			end
			for step = 1, 8 do
				if side > 0 then
					Shapes.Triangle(b, first, first + step, first + step + 1)
				else
					Shapes.Triangle(b, first, first + step + 1, first + step)
				end
			end
		end
	end
	return Shapes.Finish(b, "VillageSpark")
end

local SPARKS = 46
-- The acorn as Tuft holds it: it fills the room between the paws and leaves the smile free above it.
local ACORN = Vector3.one * 0.96

local function acorn(origin: CFrame, parent: Instance): Mover
	local bench = Joinery.New()
	Joinery.Turned(bench.Clay, CFrame.identity, {
		Vector2.new(0.001, -0.17), Vector2.new(0.018, -0.15), Vector2.new(0.05, -0.125), Vector2.new(0.088, -0.07), Vector2.new(0.1, 0), Vector2.new(0.094, 0.05), Vector2.new(0.001, 0.06),
	}, 36, function(row, turn)
		-- Light from within: pale in the belly, deep amber at the tip and under the cup, with the ribs of an acorn.
		local belly = math.exp(-((row - 4.6) / 1.5) ^ 2)
		return V(0.75, 0.2, 0.008):Lerp(V(1, 0.5, 0.05), belly) * (0.45 + 0.6 * belly) * (0.88 + 0.12 * math.cos(turn * TAU * 12))
	end)
	Joinery.Turned(bench.Bark, CFrame.identity, {
		Vector2.new(0.09, 0.028), Vector2.new(0.118, 0.035), Vector2.new(0.116, 0.07), Vector2.new(0.085, 0.108), Vector2.new(0.03, 0.128), Vector2.new(0.001, 0.13),
	}, 20, function(row, turn)
		return Joinery.Wood * (0.9 + 0.4 * ((math.floor(turn * 20) + row) % 2))
	end)
	Joinery.Stick(bench, { V(0, 0.12, 0), V(0.012, 0.17, 0), V(0.035, 0.2, 0.01) }, 0.014, 0.01)
	local nut = Paint.Carried(Paint.Colours(bench.Clay), "Acorn", Paint.Material({ Rough = 0.3, Glow = 0.95, Edge = 0.85, Metal = 0.2, Grain = 40, Show = 0.12 }), parent, ACORN)
	local cup = Paint.Carried(bench.Bark, "AcornCup", Nature.Material("BarkRedwood", { Metres = 0.2, Along = true, Tint = Color3.new(1.4, 1.2, 0.8), Glow = Color3.new(0.03, 0.014, 0.002) }), parent, ACORN)
	nut.CastShadow = false
	-- Both have their own middle in the acorn's.
	local held: { Held } = { { Part = nut, Rest = CFrame.identity }, { Part = cup, Rest = CFrame.identity } }
	local lamp = Instance.new("PointLight")
	lamp.Color = Color3.new(1, 0.78, 0.3)
	lamp.Range = 5
	lamp.Shadows = false
	lamp.Parent = nut

	local shape = star()
	local gold = Nature.Material("Canvas", { Metres = 1, Tint = Color3.new(1, 0.8, 0.3), Glow = Color3.new(2.6, 1.7, 0.42) })
	local sparks: { BasePart } = {}
	for index = 1, SPARKS do
		local part = Shapes.Part("Spark", shape, gold, origin, parent)
		part.CastShadow = false
		sparks[index] = part
	end
	local here = true

	return function(shot, seconds)
		if here ~= (shot == 3) then
			here = shot == 3
			show({ nut, cup }, here)
			lamp.Enabled = here
			if not here then
				show(sparks, false)
			end
		end
		if not here then
			return
		end
		local caught = Film.CAUGHT
		local since = seconds - caught
		-- It floats up and down, and is still when the paws close on it.
		local at = Film.Acorn + V(0, 0.05 * math.sin(seconds * 3) * (1 - Smooth(-0.3, 0, since)), 0)
		if since > 0 then
			-- Between the paws all the way, from over the horns to before the chest, where it lights the smile.
			local clip = seconds - Film.CATCHES
			local hands = Catch.Between(clip):Lerp(V(0, 0.365, -0.335), Smooth(1.1, Catch.HUGGED, clip))
			at = Film.Feet(seconds):PointToWorldSpace(hands)
		end
		put(held, origin * CFrame.new(at) * CFrame.Angles(0.15, seconds * 2.4, 0.12))
		lamp.Brightness = 5 + 26 * math.exp(-math.max(since, 0) * 5) * (if since > 0 then 1 else 0)
		for index, spark in sparks do
			local size, place = 0, Vector3.zero
			if index <= 14 then
				-- Those that circle it all the time.
				local life = (seconds * 0.55 + index / 14) % 1
				local turn = index * 2.4 + seconds * 1.3
				local out = 0.16 + 0.26 * life
				place = at + V(math.cos(turn) * out, 0.32 * life - 0.1 + 0.1 * math.sin(index * 3.3), math.sin(turn) * out)
				size = 0.075 * math.sin(life * math.pi) * (0.6 + 0.6 * Chance(index, 1, 91))
			elseif since > 0 then
				-- The burst: thrown out all round, held back by the air, and then sinking.
				local turn, up = index * 2.39996, 1 - 2 * Chance(index, 2, 91)
				local flat = math.sqrt(1 - up * up)
				local reach = (0.9 + 1.5 * Chance(index, 3, 91)) * (1 - math.exp(-since * 3.2))
				place = Film.Acorn + V(math.cos(turn) * flat, up * 0.75 + 0.12, math.sin(turn) * flat) * reach - Vector3.yAxis * 0.22 * since * since
				local life = since / (1.3 + 1.5 * Chance(index, 4, 91))
				local twinkle = 0.65 + 0.35 * math.sin(seconds * 14 + index * 2)
				size = if life < 1 then (0.1 + 0.12 * Chance(index, 5, 91)) * (1 - life) ^ 0.7 * twinkle * math.min(since * 14, 1) else 0
			end
			local lit = size > 0.002
			if lit then
				spark.Size = Vector3.one * size
				spark.CFrame = origin * CFrame.new(place) * CFrame.Angles(0, seconds * 1.5 + index, 0)
			end
			if spark.Visible ~= lit then
				spark.Visible = lit
			end
		end
	end
end

-- How far a cap is down, `since` seconds after Tuft landed on it. While Tuft stands on it the feet in `Film` go
-- the same way at the same time.
local function give(since: number): number
	if since < 0 then
		return 0
	elseif since < Film.LEAVES then
		local down, up = Film.DIP, Film.DIP + 0.01
		local go = since / Film.LEAVES * (down + up)
		return if go < down then go else down - (go - down)
	end
	local free = since - Film.LEAVES
	return -0.075 * math.sin(free * 19) * math.exp(-free * 4.5)
end

local function caps(origin: CFrame, parent: Instance): Mover
	local foot = Layout.On(Layout.CapTrunk.X, Layout.CapTrunk.Y).Position
	local movers: { { Held: { Held }, Rest: CFrame, Far: number } } = {}
	for index, cap in Layout.Caps do
		local at = foot + cap.At
		local inward = -cap.At * V(1, 0, 1)
		local far = inward.Magnitude - 0.9
		local rest = CFrame.fromMatrix(at, inward.Unit, Vector3.yAxis)
		local bench = Props.Cap(cap.Radius, cap.Red, index)
		-- The bough it sits on, which bends where it leaves the trunk.
		Joinery.Stick(bench, { V(-0.02, -0.36 * cap.Radius, 0), V(0.3, -0.5 * cap.Radius, 0.03), V(far * 0.6, -0.54 * cap.Radius - 0.14, 0), V(far + 0.35, -0.52 * cap.Radius - 0.06, 0) }, 0.13 * cap.Radius, 0.28 * cap.Radius, Joinery.Dark * 1.3, 0.05, 0.55)
		local parts = Joinery.Finish(bench, `Cap{index}`, origin * rest, parent)
		Props.CapSkin(parts)
		movers[index] = { Held = hold(parts, origin * rest), Rest = rest, Far = far }
	end
	-- Others that nobody jumps on, higher and round the back.
	for index = 1, 7 do
		local turn, up = 2.2 + index * 1.15, 1.6 + index * 1.25
		local reach = 1.75 + 0.3 * Chance(index, 1, 92)
		local inward = V(math.cos(turn), 0, math.sin(turn))
		local radius = 0.3 + 0.35 * Chance(index, 2, 92)
		local rest = CFrame.fromMatrix(foot + V(0, up, 0) - inward * reach, inward, Vector3.yAxis)
		local bench = Props.Cap(radius, index % 2 == 0, index + 9)
		Joinery.Stick(bench, { V(0, -0.36 * radius, 0), V(reach - 0.8, -0.62 * radius, 0) }, 0.16 * radius + 0.02, 0.32 * radius, Joinery.Dark, 0.03, 0.4)
		Props.CapSkin(Joinery.Finish(bench, "SmallCap", origin * rest, parent))
	end
	return function(shot, seconds)
		for index, mover in movers do
			local down = 0
			if shot == 4 then
				local landed = (index - 1) * Film.BOUNCE
				if index == #movers then
					-- The last one is landed on and stood on: down and back at the pace of Tuft's feet.
					local since = seconds - landed
					down = if since < 0 then 0 else Film.DIP * math.max(1 - math.abs(2 * since / Film.SETTLES - 1), 0)
				else
					down = give(seconds - landed)
				end
			end
			local pivot = CFrame.new(mover.Far, 0, 0)
			put(mover.Held, origin * mover.Rest * pivot * CFrame.Angles(0, 0, math.asin(math.clamp(down / mover.Far, -0.5, 0.5))) * pivot:Inverse())
		end
	end
end

-- The rope bridge: planks, posts and hand ropes, each a piece that swings. Tuft's feet go exactly `Give` under the
-- line of the bridge at rest, so the wave is still where Tuft is and runs out from there.
local PLANKS, POSTS = 52, 13
local ROPE_TILE = 0.09
local function bridge(origin: CFrame, parent: Instance): Mover
	local run = Layout.RopeRun
	local long = (Layout.RopeTo - Layout.RopeFrom).Magnitude
	local function deck(t: number, seconds: number): CFrame
		local at = Layout.RopeAt(t)
		local way = (Layout.RopeAt(t + 0.01) - Layout.RopeAt(t - 0.01)).Unit
		local held = math.min(t, 1 - t, 0.12) / 0.12
		local roll = 0.012 * math.sin(seconds * 1.4 + t * 5)
		local tuft = run.From + (run.To - run.From) * math.clamp(seconds / run.Seconds, 0, 1)
		local apart = (t - tuft) * long
		local drop = run.Give * math.exp(-(apart / 2.2) ^ 2)
		local far = 1 - math.exp(-(apart / 0.7) ^ 2)
		-- Two steps to a round of the run, one to each side.
		local pace = seconds / 0.44 * TAU
		drop += far * 0.045 * math.sin(pace * 2 - math.abs(apart) * 1.9) * math.exp(-math.abs(apart) / 5)
		roll += (0.35 + 0.65 * far) * 0.055 * math.sin(pace - math.abs(apart) * 1.1) * math.exp(-math.abs(apart) / 4.5)
		-- The whole bridge lurches when a plank gives.
		local since = math.max(seconds - Film.GIVES, 0)
		roll += 0.085 * math.sin(since * 8) * math.exp(-since * 2.4 - math.abs(apart) / 5)
		return CFrame.lookAlong(at - Vector3.yAxis * drop * held, way) * CFrame.Angles(0, 0, roll * held)
	end
	local boardMaterial = Joinery.Planks()
	local barkMaterial = Nature.Material("BarkRedwood", { Metres = 0.7, Along = true, Moss = 0.2, Tint = Color3.new(1.1, 1.1, 1) })
	local ropeMaterial = Nature.Material("Rope", { Metres = ROPE_TILE, Along = true })
	local shapes: { Shapes.Shape } = {}
	for index = 1, 5 do
		local bench = Joinery.New()
		-- A board's grain runs along its Z: across the bridge.
		for _ = 1, index do
			bench.Count += 1
		end
		Joinery.Board(bench, CFrame.Angles(0, math.pi / 2, 0), V(0.205, 0.05, 1.36 + 0.03 * (index % 3)), V(1.25, 1.12, 0.92))
		shapes[index] = Shapes.Finish(bench.Board, `VillagePlank{index}`)
	end
	local postBench = Joinery.New()
	-- A little higher than the hand rope and thicker than it, so that the ropes end inside the posts.
	local FOOT, HEAD = -0.16, 0.77
	Joinery.Stick(postBench, { V(0, FOOT, 0), V(0.015, 0.3, 0.01), V(0, HEAD, 0) }, 0.036, 0.031)
	local post = Shapes.Finish(postBench.Bark, "VillagePost", true)
	local function cord(name: string, thick: number, pieces: number): Shapes.Shape
		local bench = Joinery.New()
		Joinery.Cord(bench, thick, long / (POSTS - 1) / pieces, ROPE_TILE)
		return Shapes.Finish(bench.Rope, name, true)
	end
	local hand, middle, low = cord("VillageHandRope", 0.02, 4), cord("VillageMiddleRope", 0.012, 1), cord("VillageLowRope", 0.02, 1)

	local planks: { { Part: MeshPart, T: number, Turn: number } } = {}
	for index = 1, PLANKS do
		local part = Shapes.Part("Plank", shapes[index % 5 + 1], boardMaterial, origin, parent)
		planks[index] = { Part = part, T = (index - 0.5) / PLANKS, Turn = (Chance(index, 1, 93) - 0.5) * 0.09 }
	end
	local posts: { { Part: MeshPart, T: number, Side: number } } = {}
	local ropes: { { Part: MeshPart, From: number, To: number, Side: number, Up: number, Sag: number } } = {}
	for side = -1, 1, 2 do
		for index = 0, POSTS - 1 do
			local t = index / (POSTS - 1)
			table.insert(posts, { Part = Shapes.Part("Post", post, barkMaterial, origin, parent), T = t, Side = side })
			if index > 0 then
				-- The hand rope hangs between posts, so it is four straight pieces from one to the next. A thinner
				-- one runs half way up, and one under the planks.
				local before = (index - 1) / (POSTS - 1)
				for piece = 0, 3 do
					local from, to = before + (t - before) * piece / 4, before + (t - before) * (piece + 1) / 4
					table.insert(ropes, { Part = Shapes.Part("HandRope", hand, ropeMaterial, origin, parent), From = from, To = to, Side = side, Up = 0.72, Sag = 0.13 })
				end
				table.insert(ropes, { Part = Shapes.Part("MiddleRope", middle, ropeMaterial, origin, parent), From = before, To = t, Side = side, Up = 0.33, Sag = 0 })
				table.insert(ropes, { Part = Shapes.Part("LowRope", low, ropeMaterial, origin, parent), From = before, To = t, Side = side, Up = -0.06, Sag = 0 })
			end
		end
	end
	local HALF = 0.68
	-- The plank under the step at which it gives: its left end comes off, and it hangs from the right rope and swings.
	local weak = math.floor((run.From + (run.To - run.From) * Film.GIVES / run.Seconds) * PLANKS) + 1
	local function hanging(seconds: number): CFrame
		local since = math.max(seconds - Film.GIVES - 0.04, 0)
		local down = 1.35 * (1 - math.exp(-since * 2.6) * math.cos(since * 7.5))
		return CFrame.new(HALF, 0, 0) * CFrame.Angles(0, 0, down) * CFrame.new(-HALF, 0, 0)
	end
	local waits = false
	return function(shot, seconds)
		-- When the film begins again the plank is back in its place, and must not be seen on its way there. No camera is
		-- near the bridge in shot 1.
		local whole = shot ~= 1
		if planks[weak].Part.Visible ~= whole then
			planks[weak].Part.Visible = whole
		end
		-- In all other shots it hangs still, as Tuft finds it.
		if shot ~= 6 then
			if waits then
				return
			end
			seconds = 0
		end
		waits = shot ~= 6
		for index, plank in planks do
			local rest = deck(plank.T, seconds)
			if index == weak then
				rest *= hanging(seconds)
			end
			plank.Part.CFrame = origin * rest * CFrame.new(0, -0.026, 0) * CFrame.Angles(0, plank.Turn, 0)
		end
		for _, one in posts do
			one.Part.CFrame = origin * deck(one.T, seconds) * CFrame.new(one.Side * HALF, (FOOT + HEAD) * 0.5, 0)
		end
		for _, rope in ropes do
			local function on(t: number): Vector3
				local place = t * (POSTS - 1) % 1
				local sag = rope.Sag * 4 * place * (1 - place)
				return deck(t, seconds):PointToWorldSpace(V(rope.Side * HALF, rope.Up - sag, 0))
			end
			local from, to = on(rope.From), on(rope.To)
			rope.Part.Size = V(rope.Part.Size.X, rope.Part.Size.Y, (to - from).Magnitude + 0.012)
			rope.Part.CFrame = origin * CFrame.lookAt((from + to) * 0.5, to)
		end
	end
end

-- Lanterns and strings of flags, which the evening wind rocks.
function Moves.Lamps(origin: CFrame, lamps: { Props.Lamp }): Mover
	return function(_shot, seconds)
		for _, lamp in lamps do
			local swing = CFrame.new(lamp.At) * CFrame.Angles(0.07 * math.sin(seconds * 1.9 + lamp.Seed * 1.7), 0, 0.09 * math.sin(seconds * 1.5 + lamp.Seed * 2.3))
			lamp.Cloth.CFrame = swing * lamp.ClothRest
			lamp.Frame.CFrame = swing * lamp.FrameRest
		end
	end
end

local STRINGS: { { From: Vector3, To: Vector3, Sag: number } } = {
	{ From = V(4.4, 2.75, -10.4), To = V(4.1, 4.2, -11.6), Sag = 0.15 },
	{ From = V(3.6, 3.4, -16.2), To = V(-3.4, 3.7, -17), Sag = 0.75 },
	{ From = V(3.6, 3.4, -16.2), To = V(9.9, 3.9, -18.8), Sag = 0.6 },
	{ From = V(-3.4, 3.7, -17), To = V(-11.2, 4.4, -20.4), Sag = 0.8 },
	{ From = V(9.9, 3.9, -18.8), To = V(6.4, 4.4, -27.8), Sag = 0.8 },
	{ From = V(-6, 4.2, -17.4), To = V(-4, 4.2, -25.8), Sag = 0.7 },
	{ From = V(12, 4.6, -12.2), To = V(9.9, 3.9, -7.5), Sag = 0.35 },
	{ From = V(-1.6, 4.1, -27), To = V(3.2, 4.1, -28.6), Sag = 0.6 },
}
local function flags(origin: CFrame, parent: Instance): Mover
	local all: { { Held: { Held }, At: CFrame, Seed: number } } = {}
	for index, string_ in STRINGS do
		local from, to, sag = string_.From, string_.To, string_.Sag
		local at = CFrame.lookAt(from, to)
		-- The bench hangs from zero along the way, with the world's own up.
		local parts = Joinery.Finish(Joinery.Bunting(from, to, sag, index), "Flags", origin * CFrame.new(from), parent)
		all[index] = { Held = hold(parts, origin * at), At = at, Seed = index }
	end
	return function(_shot, seconds)
		for _, one in all do
			put(one.Held, origin * one.At * CFrame.Angles(0, 0, 0.13 * math.sin(seconds * 1.7 + one.Seed * 2.1) + 0.05 * math.sin(seconds * 3.9 + one.Seed)))
		end
	end
end

local WHEEL = CFrame.new(3.15, 0.95, -24.4) * CFrame.Angles(0, math.rad(8), 0)
local function wheel(origin: CFrame, parent: Instance, bench: Joinery.Bench): Mover
	local held = hold(Joinery.Finish(Props.Wheel(), "Wheel", origin * WHEEL, parent), origin * WHEEL)
	for side = -1, 1, 2 do
		local top = WHEEL:PointToWorldSpace(V(0, 0, side * 0.62))
		Joinery.Stick(bench, { top - V(0.35, 1.7, 0), top }, 0.075, 0.06, Joinery.Dark, 0.03, 0.3)
		Joinery.Stick(bench, { top + V(0.35, -1.7, 0), top }, 0.075, 0.06, Joinery.Dark, 0.03, 0.3)
	end
	return function(_shot, seconds)
		put(held, origin * WHEEL * CFrame.Angles(0, 0, -seconds * 0.8))
	end
end

-- Neighbours far enough away that they are three spots of colour: what each does, where, which of Tuft's thinner coats
-- it wears, and in which shots it is in the picture.
type Neighbour = { Clip: string, At: Vector3, Toward: Vector3, Phase: number, Coat: number, Shots: { number }, Dye: Dye }
-- A coat's colour at the root and at the tip of a hair. None is white: that is Tuft alone.
type Dye = { Root: Vector3, Tip: Vector3 }
local BROWN: Dye = { Root = V(0.17, 0.105, 0.06), Tip = V(0.36, 0.235, 0.14) }
local GREY: Dye = { Root = V(0.2, 0.195, 0.2), Tip = V(0.37, 0.355, 0.35) }
local NEIGHBOURS: { Neighbour } = {
	{ Clip = "Idle", At = V(6.9, 0, -10.2), Toward = V(2, 0, -11), Phase = 0.4, Coat = 2, Shots = { 1, 2 }, Dye = BROWN },
	{ Clip = "Wave", At = V(6.2, 0, -19.4), Toward = V(0, 0, -11), Phase = 0.1, Coat = 3, Shots = { 1, 2 }, Dye = GREY },
	{ Clip = "Idle", At = V(-7.2, 0, -21.4), Toward = V(-12, 0, -8), Phase = 1.9, Coat = 3, Shots = { 1, 2, 6 }, Dye = BROWN },
}
-- Two that talk in the lane below in shot 3, turned to each other and a little to us.
local TALKERS: { Neighbour } = {
	{ Clip = "Idle", At = V(6, 0, -17.5), Toward = V(7.5, 0, -14.5), Phase = 0.4, Coat = 2, Shots = { 3 }, Dye = BROWN },
	{ Clip = "Wave", At = V(4.6, 0, -16.5), Toward = V(7.5, 0, -14.5), Phase = 0.1, Coat = 3, Shots = { 3 }, Dye = GREY },
}
local function neighbours(who: { Neighbour }, origin: CFrame, parent: Instance): Mover
	local function stand(at: Vector3, toward: Vector3): CFrame
		return origin * CFrame.lookAlong(Layout.On(at.X, at.Z).Position, (toward - at) * V(1, 0, 1))
	end
	local all = {}
	for index, one in who do
		local critter = Critter.new(parent)
		critter.Face("Happy", 1)
		-- One coat for good. A mesh with levels is drawn piece by piece, all levels of it, which costs as much as
		-- Tuft does; a mesh without them is a single call.
		local fur = critter.Model:FindFirstChild("Fur") :: any
		fur.MeshId = fur[`CustomLod{one.Coat}MeshId`]
		fur.CustomLodLevels = 1
		fur:SetMaterialParameter("root", one.Dye.Root)
		fur:SetMaterialParameter("tip", one.Dye.Tip)
		local hide = critter.Model:FindFirstChild("Hide") :: any
		hide:SetMaterialParameter("coat", one.Dye.Root:Lerp(one.Dye.Tip, 0.4))
		all[index] = {
			Critter = critter, Clip = one.Clip, Phase = one.Phase, Shots = one.Shots, Shown = true,
			Parts = { fur, hide },
			Feet = stand(one.At, one.Toward),
		}
		critter.Pose(one.Clip, one.Phase, all[index].Feet)
	end
	return function(shot, seconds)
		for _, one in all do
			local shown = table.find(one.Shots, shot) ~= nil
			if shown ~= one.Shown then
				one.Shown = shown
				show(one.Parts, shown)
			end
			if shown then
				one.Critter.Pose(one.Clip, seconds + one.Phase, one.Feet)
			end
		end
	end
end

-- What moves and first shows in shot 3 or after it.
function Moves.Later(origin: CFrame, parent: Instance): { Mover }
	local all = {}
	for index, make in { acorn, caps, bridge } do
		all[index] = make(origin, parent)
		Pace.Work(6000)
	end
	table.insert(all, neighbours(TALKERS, origin, parent))
	return all
end

-- Makes what moves in the first shots. What of it stands still goes on `bench`.
function Moves.Build(origin: CFrame, parent: Instance, bench: Joinery.Bench): { Mover }
	return {
		flags(origin, parent),
		wheel(origin, parent, bench),
		neighbours(NEIGHBOURS, origin, parent),
	}
end

return Moves
