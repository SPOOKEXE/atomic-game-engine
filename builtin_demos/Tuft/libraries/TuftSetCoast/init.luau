--!strict
-- The coast: a narrow canyon the sea runs into, and a cliff over the surf.
--
--   shot 11  Tuft glides down the canyon in the basket and under a bridge of great logs, out to the open sea
--   shot 15  Tuft leaps head first from a cliff, seen from straight above
--
-- The sea at rest is 0 in the set. The canyon runs along -Z from its mouth on the land to the open water, and the
-- cliff of shot 15 stands behind it, out of the first shot's picture.

local Bridge = require(script.Bridge)
local Cliffs = require(script.Cliffs)
local Growth = require(script.Growth)
local Gulls = require(script.Gulls)
local Lace = require(script.Lace)
local Nature = require(script.Parent.TuftNature)
local Light = require(script.Looks)
local Moves = require(script.Moves)
local Sea = require(script.Sea)
local Sky = require(script.Sky)
local Types = require(script.Parent.TuftShow.Types)

-- Where Tuft's feet are as shot 11 starts, and the foot of the cliff of shot 15.
local START, DIVE = Vector3.new(0.5, 10, 4), Vector3.new(0, 0, 300)
local EDGE = 30

local v2 = Vector2.new

-- The wall on the right has the sun on it, the one on the left is in its own shade. Both are low where the logs lie, and
-- the right one falls away and turns back at its end, or its shadow would lie far out on the sea.
local RIGHT: Cliffs.Wall = {
	Seed = 3, Height = 19, Batter = 2, Fine = 0.25,
	Places = { v2(9, 24), v2(8, 8), v2(10.5, -6), v2(8, -20), v2(9.5, -34), v2(9.5, -45), v2(14, -50.5), v2(30, -45) },
	Tops = { v2(0, 21), v2(0.4, 18), v2(0.62, 11.8), v2(0.72, 12.6), v2(0.84, 8), v2(1, 6) },
	Ledges = { { At = 12.5, Deep = 1.6 }, { At = 5.5, Deep = 0.9 } },
}
local LEFT: Cliffs.Wall = {
	Seed = 8, Height = 20, Batter = 2.4, Fine = 0.27,
	Places = { v2(-34, -76), v2(-18, -74), v2(-11, -66), v2(-10, -50), v2(-12, -36), v2(-9.5, -22), v2(-11, -8), v2(-9, 6), v2(-12, 24) },
	Tops = { v2(0, 15), v2(0.38, 17), v2(0.5, 12), v2(0.6, 13), v2(0.8, 20), v2(1, 21) },
	Ledges = { { At = 14, Deep = 1.3 }, { At = 7, Deep = 0.7 } },
}
-- Stacks and headlands: closed lines, their seam on the far side. The sea is to the left of the way round.
local function stack(seed: number, x: number, z: number, wide: number, deep: number, height: number, fine: number): Cliffs.Wall
	local places = {}
	for step = 0, 10 do
		local turn = -math.pi / 2 + step / 10 * 2 * math.pi
		local far = 0.85 + 0.3 * math.noise(math.cos(turn) * 1.3 + seed, math.sin(turn) * 1.3, 2.7)
		places[step + 1] = v2(x + math.cos(turn) * wide * far, z + math.sin(turn) * deep * far)
	end
	return {
		Seed = seed, Height = height, Batter = height * 0.14, Fine = fine, Places = places,
		Ledges = { { At = height * 0.62, Deep = math.min(wide, deep) * 0.12 } }, Shelf = 3, Heart = v2(x, z),
	}
end
local FAR = {
	stack(11, -5.6, -27, 1.7, 2.1, 5.2, 0.24),
	stack(12, -4, -150, 5, 4.5, 11, 0.6),
	stack(13, 92, -170, 34, 24, 22, 1.1),
	stack(14, -75, -260, 34, 16, 17, 1.3),
	stack(15, 30, -92, 6.5, 6, 12, 0.5),
}

-- Metres from the edge of the cliff of shot 15 to the sea: a point on either side and a cove where Tuft falls.
local function shore(x: number): number
	return 11 + 0.5 * x + 3.4 * math.noise(x * 0.13, 2.2, 0.7) - 5.2 * math.exp(-((x - 0.3) / 3.8) ^ 2) - 0.012 * math.max(x, 0) ^ 2
end

-- The cove is a little deeper, so Tuft falls towards green water with the surf round it.
local function drop(x: number): number
	return 1 + 1.2 * math.exp(-((x + 0.6) / 4.2) ^ 2)
end

-- What stands close by the lens as Tuft goes over the edge, by its place on the map: a plant and how much it is grown,
-- or a boulder and its metres.
local BESIDE: { { Plant: string?, Rock: string?, X: number, Z: number, Size: number } } = {
	{ Rock = "Mossy", X = -2.5, Z = 1.6, Size = 1.5 },
	{ Rock = "Mossy", X = -3.9, Z = 3.4, Size = 2.1 },
	{ Rock = "Mossy", X = 3.1, Z = 1.5, Size = 1.3 },
	{ Plant = "Bush", X = -1.9, Z = 0.5, Size = 1.5 },
	{ Plant = "Broadleaf", X = -2.1, Z = 2.5, Size = 1.6 },
	{ Plant = "Bush", X = -3.2, Z = 2.5, Size = 2 },
	{ Plant = "Fern", X = -1.6, Z = 1.4, Size = 1.6 },
	{ Plant = "Broadleaf", X = 2.4, Z = 0.9, Size = 1.5 },
	{ Plant = "Bush", X = 2.7, Z = 2.4, Size = 1.8 },
	{ Plant = "Fern", X = 1.9, Z = 1.9, Size = 1.6 },
}

-- Lines of a grid from `low` to `high`: `fine` metres apart between `from` and `to`, and then further and further.
local function lines(low: number, from: number, to: number, high: number, fine: number, most: number): { number }
	local list = {}
	local step, at = fine, from
	while at > low do
		step = math.min(step * 1.07, most)
		at -= step
		table.insert(list, 1, at)
	end
	for index = 0, math.ceil((to - from) / fine) do
		table.insert(list, from + index * fine)
	end
	step, at = fine, list[#list]
	while at < high do
		step = math.min(step * 1.07, most)
		at += step
		table.insert(list, at)
	end
	return list
end

local function build(parent: Instance, origin: CFrame)
	local right = Cliffs.Wall("Right", RIGHT, origin, parent)
	local left = Cliffs.Wall("Left", LEFT, origin, parent)
	local near = table.move(left.Treads, 1, #left.Treads, #right.Treads + 1, right.Treads)
	local far: { Cliffs.Tread } = {}
	local pillar: { Cliffs.Foot }, island: { Cliffs.Foot } = {}, {}
	local rock = { right.Places, left.Places }
	for index, plan in FAR do
		local sheet = Cliffs.Wall(`Stack{index}`, plan, origin, parent)
		table.insert(rock, sheet.Places)
		if index == 1 then
			pillar = sheet.Feet
		else
			table.move(sheet.Treads, 1, #sheet.Treads, #far + 1, far)
		end
		if index == #FAR then
			island = sheet.Feet
		end
	end
	Growth.Plant("CanyonGrowth", 1, near, {
		{ Kind = "Grass", Density = 2.6, Scale = 1.25 },
		{ Kind = "Fern", Density = 0.5, Scale = 1.3 },
		{ Kind = "Ivy", Density = 0.5, Scale = 1.4 },
		{ Kind = "Bush", Density = 0.13, Scale = 1.4, Keep = function(place: Vector3): number
			return if place.X > 0 and place.Z < -47 then 0 else 1
		end },
		{ Kind = "Spruce", Density = 0.055, Scale = 0.5, Keep = function(place: Vector3): number
			-- Not on ledges, not where they would hide the logs, and not at the mouth, where their shadows would lie on
			-- the open sea.
			local mouth = if place.X > 0 then -47 else -56
			return if place.Y > 11 and (place.Z < -39 or place.Z > -31) and place.Z > mouth then 1 else 0
		end },
	}, origin, parent)
	Growth.Plant("FarGrowth", 2, far, {
		{ Kind = "Bush", Density = 0.05, Scale = 2.4 },
		{ Kind = "Spruce", Density = 0.03, Scale = 0.42, Keep = function(place: Vector3): number
			return if place.Y > 9 then 1 else 0
		end },
	}, origin, parent)

	Bridge.Build({
		{ From = Vector3.new(-14.5, 12.5, -36.6), To = Vector3.new(14, 13, -35), Radius = 1.15, Stubs = 17 },
		{ From = Vector3.new(14.5, 13.3, -37.4), To = Vector3.new(-13.5, 13, -38.6), Radius = 0.72, Stubs = 11 },
		{ From = Vector3.new(-13, 14.4, -36.8), To = Vector3.new(12.5, 14.3, -37.6), Radius = 0.42, Stubs = 8 },
	}, origin, parent)

	local cliff = origin + DIVE
	local slope = Cliffs.Slope("Dive", { Seed = 5, Height = EDGE, Shore = shore, Drop = drop, Low = v2(-38, -5), High = v2(36, 30), Fine = 0.24 }, cliff, parent)
	-- Nothing tall where Tuft and the lens go over the edge.
	local function clear(place: Vector3): number
		return if math.abs(place.X) < 3.4 and place.Z < 5 then 0 else 1
	end
	Growth.Plant("DiveGrowth", 3, slope.Treads, {
		{ Kind = "Grass", Density = 2.4, Scale = 1.3 },
		{ Kind = "Fern", Density = 0.4, Scale = 1.6, Keep = clear },
		{ Kind = "Ivy", Density = 0.2, Scale = 1.4 },
		{ Kind = "Bush", Density = 0.07, Scale = 2.2, Keep = clear },
	}, cliff, parent)
	-- Boulders lie on the wider steps.
	local placed = 0
	for index, tread in slope.Treads do
		if index % 977 == 0 and placed < 22 and clear(tread.At) > 0 then
			placed += 1
			Nature.Rock(if placed % 3 == 0 then "Cliff" else "Mossy", placed, 0.8 + 1.5 * (index * 0.618 % 1), cliff + tread.At, parent)
		end
	end

	local bed = Nature.Bed(parent, cliff, "DiveEdge")
	for index, one in BESIDE do
		local from = v2(one.X, one.Z)
		local best, least = nil :: Vector3?, math.huge
		for _, tread in slope.Treads do
			local away = (v2(tread.At.X, tread.At.Z) - from).Magnitude
			if away < least then
				best, least = tread.At, away
			end
		end
		local at = assert(best, "the cliff of shot 15 has no tread")
		if one.Rock then
			Nature.Rock(one.Rock, 40 + index, one.Size, cliff + at, parent)
		elseif one.Plant then
			Nature.Put(bed, one.Plant, 40 + index, CFrame.new(at - Vector3.yAxis * 0.05) * CFrame.Angles(0, index * 2.4, 0), one.Size)
		end
	end
	Nature.Flush(bed)

	-- Pale shallows by the rock that sink away on every side, so that no edge of a floor shows.
	Sea.Floor("CanyonFloor", v2(-110, -250), v2(130, 60), 4, function(x: number, z: number): number
		local out = math.max((-z - 50) / 90, (math.abs(x) - 24) / 60, 0)
		return -4.6 + 0.9 * math.noise(x * 0.08, z * 0.08, 1.4) - 11 * math.min(out, 1.2)
	end, origin, parent)
	Sea.Floor("DiveFloor", v2(-130, 8), v2(130, 150), 4, function(x: number, z: number): number
		local out = math.max((z - 22) / 70, (math.abs(x) - 28) / 60, 0)
		return -4.6 + 1.1 * math.noise(x * 0.1, z * 0.1, 6.4) - 10 * math.min(out, 1.3)
	end, cliff, parent)
	Sea.Water(origin, parent)
	Lace.Lay({
		Name = "CanyonLace", Swell = Sea.Swell(11), Rock = rock, Reach = 3.4, Crest = 1,
		Columns = lines(-90, -15, 15, 100, 0.6, 2.4), Rows = lines(-240, -62, 12, 14, 0.6, 2.4),
		Lift = function(x: number, z: number): number
			return 0.12 + 0.004 * math.max(-z - 50, math.abs(x) - 20, 0)
		end,
	}, origin, parent)
	Lace.Lay({
		Name = "DiveLace", Swell = Sea.Swell(15), Rock = { slope.Places }, Reach = 3, Crest = 0,
		Columns = lines(-34, -26, 26, 32, 0.4, 0.8), Rows = lines(0, 2, 28, 30, 0.4, 0.8),
		-- The engine leaves the shortest waves out of water as far off as this, and the net would dip under it.
		Lift = function(): number
			return 0.22
		end,
	}, cliff, parent)
	Sky.Build(Light.CanyonStorm.Sun, assert(Light.CanyonStorm.Fog).Color)

	-- Spray stands where the rock really meets the water, a breaker every few metres of it.
	local breakers: { Sea.Breaker } = {}
	local function surf(feet: { Cliffs.Foot }, from: Vector3, apart: number, strength: number, keep: (Vector3) -> boolean)
		local last: Vector3? = nil
		for index, foot in feet do
			local at = from + foot.At
			if keep(at) and (last == nil or (at - last).Magnitude > apart) then
				last = at
				table.insert(breakers, { At = at + foot.Out * 0.35, Out = foot.Out, Strength = strength * (0.85 + 0.12 * (index % 4)) })
			end
		end
	end
	local function canyon(at: Vector3): boolean
		return at.Z < 0 and at.Z > -72
	end
	surf(right.Feet, Vector3.zero, 5, 1, canyon)
	surf(left.Feet, Vector3.zero, 5, 1.05, canyon)
	surf(pillar, Vector3.zero, 3.4, 1.05, function(at: Vector3): boolean
		return at.Z > -28
	end)
	surf(island, Vector3.zero, 7, 1.6, function(at: Vector3): boolean
		return at.Z > -92
	end)
	surf(slope.Feet, DIVE, 4.2, 1.15, function(at: Vector3): boolean
		return at.X > -24 and at.X < 24
	end)
	Sea.Breakers(breakers, origin, parent)
	Sea.Flecks(Vector3.new(11, 9, 56), origin * CFrame.new(0, 8, -28), parent)

	Gulls.Build(11, {
		{ Middle = Vector3.new(3, 14, -62), Far = 7, Round = 7, Start = 0.1 },
		{ Middle = Vector3.new(6, 12, -70), Far = 9, Round = -8, Start = 0.45 },
		{ Middle = Vector3.new(-2, 17, -76), Far = 11, Round = 9, Start = 0.7 },
		{ Middle = Vector3.new(14, 15, -90), Far = 13, Round = -11, Start = 0.2 },
		{ Middle = Vector3.new(-3, 10, -88), Far = 8, Round = 8, Start = 0.9 },
	}, origin, parent)
	Gulls.Build(15, {
		{ Middle = Vector3.new(-7, 11.5, 18), Far = 6, Round = 7, Start = 0.5 },
		{ Middle = Vector3.new(-13, 7, 21), Far = 7, Round = 8, Start = 0.3 },
	}, cliff, parent)
end

local function step(shot: number, seconds: number)
	Sea.Step(shot)
	Sky.Step(seconds)
	Gulls.Step(shot, seconds)
end

-- A place on Tuft's way, facing `heading` degrees to the right of the open sea and leaning `bank` degrees into it.
local function flight(x: number, y: number, z: number, heading: number, bank: number): CFrame
	return CFrame.new(x, y, z) * CFrame.Angles(0, -math.rad(heading), 0) * CFrame.Angles(math.rad(-4), 0, -math.rad(bank))
end

Moves.Join()

local shots: { Types.Shot } = {
	-- Behind Tuft all the way down the canyon, swaying after the wing, and the bridge goes by close overhead.
	{
		Id = 11, Seconds = 5, Look = "CanyonStorm", Follow = 1, Wear = { "Glider" }, Handheld = 2,
		-- Not while the face is seen.
		Blinks = { 1.3, 4.7 },
		Keys = {
			{ At = 0, Eye = START + Vector3.new(1.3, 2, 5), Aim = START + Vector3.new(-0.1, 0.45, -3), Fov = 58, Focus = 5.2, Roll = 5 },
			{ At = 0.3, Eye = START + Vector3.new(0.8, 1.9, 4.6), Aim = START + Vector3.new(0.2, 0.55, -3), Fov = 60, Focus = 4.8, Roll = -4 },
			{ At = 0.6, Eye = START + Vector3.new(-0.5, 1.7, 4.2), Aim = START + Vector3.new(0, 0.75, -2.6), Fov = 65, Focus = 4.3, Roll = 3 },
			{ At = 1, Eye = START + Vector3.new(0.2, 1.6, 4.2), Aim = START + Vector3.new(0.2, 0.75, -2.6), Fov = 62, Focus = 4.3 },
		},
		Cues = {
			{
				At = 0, Clip = "CanyonSteer", Seconds = 5, Speed = Moves.TEMPO, Face = "Joy",
				Path = {
					flight(START.X, START.Y, START.Z, 0, 0),
					flight(-0.8, 9.5, -8, 6, 9),
					flight(1.2, 8.7, -20, -5, -12),
					flight(0.2, 7.7, -32, -3, 7),
					flight(-0.4, 7.4, -44, 4, 3),
					flight(1, 8.1, -56, 8, 10),
				},
			},
		},
	},
	-- Straight down. Tuft leaves the edge and falls past the ledges towards the surf. The lens falls after, but slower, so
	-- that Tuft gets a third smaller, and it stays behind, or the feet would be seen against the rock.
	{
		Id = 15, Seconds = 3, Look = "CoveStorm", Follow = 1, Wear = { "Backpack" }, Handheld = 1.5, Blinks = { 1.4 },
		Keys = {
			{ At = 0, Eye = DIVE + Vector3.new(1, EDGE + 2.3, -0.9), Aim = DIVE + Vector3.new(0.1, EDGE + 0.55, 0), Fov = 60, Focus = 2.2, Roll = 16 },
			{ At = 0.3, Eye = DIVE + Vector3.new(0.7, EDGE + 2.55, -1.05), Aim = DIVE + Vector3.new(0.1, EDGE + 0.3, 0.55), Fov = 60, Focus = 2.4, Roll = 24 },
			{ At = 0.65, Eye = DIVE + Vector3.new(0.35, EDGE + 3.1, -0.95), Aim = DIVE + Vector3.new(0.1, EDGE, 0.35), Fov = 60, Focus = 2.8, Roll = 36 },
			{ At = 1, Eye = DIVE + Vector3.new(0, EDGE + 3.7, -0.85), Aim = DIVE + Vector3.new(0.1, EDGE, 0.35), Fov = 60, Focus = 3.4, Roll = 50 },
		},
		Cues = {
			{
				At = 0, Clip = "Dive", Seconds = 3, Face = "Joy",
				Path = {
					CFrame.new(DIVE + Vector3.new(0, EDGE, -0.4)),
					CFrame.new(DIVE + Vector3.new(0, EDGE + 1, 2)),
					CFrame.new(DIVE + Vector3.new(0, EDGE - 3, 5.36)),
					CFrame.new(DIVE + Vector3.new(0, EDGE - 11, 8.72)),
					CFrame.new(DIVE + Vector3.new(0, EDGE - 21, 11.36)),
				},
			},
		},
	},
}

return { Name = "Coast", Build = build, Shots = shots, Step = step } :: Types.SetModule
