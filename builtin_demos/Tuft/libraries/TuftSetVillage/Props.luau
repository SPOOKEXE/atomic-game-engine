--!strict
-- What stands about in the village: the market stall, the plank bridge, ladders, lanterns, the water wheel,
-- the tree house and the caps on the great trunk. Benches are in set space.

local Nature = require(script.Parent.Parent.TuftNature)
local Shapes = require(script.Parent.Parent.TuftNature.Shapes)

local Joinery = require(script.Parent.Joinery)
local Layout = require(script.Parent.Layout)
local Paint = require(script.Parent.Paint)

local Props = {}

local Chance = Shapes.Chance
local TAU = 2 * math.pi
local Wood, Dark, Pale = Joinery.Wood, Joinery.Dark, Joinery.Pale

local function V(x: number, y: number, z: number): Vector3
	return Vector3.new(x, y, z)
end

local function V2(x: number, y: number): Vector2
	return Vector2.new(x, y)
end

local BLUE, OCHRE, WINE, GREEN = V(0.1, 0.24, 0.3), V(0.85, 0.5, 0.1), V(0.42, 0.06, 0.05), V(0.14, 0.26, 0.09)

-- A round thatched roof in tiers. Its eaves are at the frame's height, `reach` metres out.
local function thatch(bench: Joinery.Bench, at: CFrame, reach: number, tall: number)
	local TIERS = 6
	for tier = 0, TIERS - 1 do
		local low, high = tier / TIERS, math.min((tier + 1.7) / TIERS, 1)
		local count = math.round(46 * (1 - low * 0.72))
		for index = 1, count do
			local seed = tier * 100 + index
			local turn = (index + Chance(seed, 1, 81) * 0.8) / count * TAU
			local way = V(math.cos(turn), 0, math.sin(turn))
			local function on(t: number, out: number): Vector3
				-- The roof is hollow like a hat: steep at the top.
				return at:PointToWorldSpace((way * (reach * (1 - t) ^ 1.15 + 0.06 + out) + Vector3.yAxis * (tall * t + out * 0.8)))
			end
			local lift = 0.05 * (Chance(seed, 2, 81) - 0.3)
			Shapes.Tube(bench.Bark, {
				{ At = on(high, 0), Radius = 0.03 },
				{ At = on(low + (high - low) * 0.45, 0.05), Radius = 0.055 + 0.03 * Chance(seed, 3, 81) },
				{ At = on(low, 0.07 + lift) - Vector3.yAxis * 0.05 * Chance(seed, 4, 81), Radius = 0.05 },
				{ At = on(low, 0.13 + lift) - Vector3.yAxis * (0.09 + 0.06 * Chance(seed, 5, 81)), Radius = 0.012 },
			}, { Sides = 6, Colour = (if index % 7 == 0 then Pale else Wood) * (0.55 + 0.6 * Chance(seed, 6, 81)), Paint = function() return 0.1, if tier == 0 then 0 else 0.08 end })
		end
	end
	-- What is under the straw, seen from below.
	Joinery.Turned(bench.Bark, at, { V2(0.02, tall * 0.96), V2(reach * 0.5, tall * 0.42), V2(reach * 0.98, -0.02) }, 24, function()
		return Dark * 0.4
	end)
	for ring = 0, 4 do
		local knots: { Shapes.Knot } = {}
		for step = 0, 14 do
			local angle = step / 14 * TAU
			knots[step + 1] = { At = at:PointToWorldSpace(V(math.cos(angle) * (0.15 - 0.008 * ring), tall - 0.03 + ring * 0.055, math.sin(angle) * (0.15 - 0.008 * ring))), Radius = 0.04 }
		end
		Shapes.Tube(bench.Bark, knots, { Sides = 6, Colour = Wood })
	end
	Joinery.Ball(bench, at:PointToWorldSpace(V(0, tall + 0.27, 0)), 0.14, V(0.2, 0.12, 0.06), 0.8)
end

-- The market stall. Answers where its lanterns hang.
function Props.Stall(bench: Joinery.Bench): { Vector3 }
	local foot = Layout.Stall
	local ground = Layout.Height(foot.X, foot.Z)
	local at = CFrame.new(0, ground, 0) * foot
	local corners = { V(-1.25, 0, -0.95), V(1.25, 0, -0.95), V(1.25, 0, 0.95), V(-1.25, 0, 0.95) }
	for index, corner in corners do
		local world = at:PointToWorldSpace(corner)
		local low = Layout.Height(world.X, world.Z) - 0.2
		local top = at:PointToWorldSpace((corner * 0.92 + Vector3.yAxis * 2.1))
		Joinery.Stick(bench, { V(world.X, low, world.Z), at:PointToWorldSpace((corner * V(1.03, 1, 1.05) + Vector3.yAxis * 1.1)), top }, 0.085, 0.06, Dark * 1.3, 0.1, 0.2)
		local other = corners[index % 4 + 1]
		Joinery.Stick(bench, { top, at:PointToWorldSpace((other * 0.92 + Vector3.yAxis * 2.1)) }, 0.05, 0.05, Dark * 1.4, 0.05)
		-- A brace, and the lashing.
		Joinery.Stick(bench, { at:PointToWorldSpace((corner * 0.97 + Vector3.yAxis * 1.55)), at:PointToWorldSpace(((corner * 0.72 + other * 0.24) + Vector3.yAxis * 2.08)) }, 0.034, 0.03, Wood)
		Joinery.Tie(bench, top - Vector3.yAxis * 0.05, Vector3.yAxis, 0.085)
	end
	thatch(bench, at * CFrame.new(0, 2.08, 0), 2, 1.25)
	-- The counter, a shelf under it and one behind.
	for board = 0, 3 do
		Joinery.Board(bench, at * CFrame.new(0, 0.82, -1.05 + board * 0.17) * CFrame.Angles(0, math.pi / 2, 0), V(0.16, 0.04, 2.7))
		Joinery.Board(bench, at * CFrame.new(0, 0.3, -0.98 + board * 0.17) * CFrame.Angles(0, math.pi / 2, 0), V(0.16, 0.035, 2.35))
	end
	for board = 0, 1 do
		Joinery.Board(bench, at * CFrame.new(0, 1.35, 0.72 + board * 0.17) * CFrame.Angles(0, math.pi / 2, 0), V(0.16, 0.035, 2.3))
	end
	local jars = { { -1.15, 2, 1, OCHRE }, { -0.92, 1, 1, BLUE }, { -0.62, 2, 0.82, OCHRE * 0.8 }, { -0.42, 3, 0.8, WINE }, { 0.92, 1, 0.8, GREEN }, { 1.15, 2, 1.1, BLUE * 1.4 } } :: { { any } }
	for _, jar in jars do
		Joinery.Jar(bench, at * CFrame.new(jar[1], 0.845, -0.72 + (jar[1] * 7 % 0.24)), jar[2], jar[3], jar[4])
	end
	for index = 0, 6 do
		Joinery.Jar(bench, at * CFrame.new(-1 + index * 0.33, 1.37, 0.8), index * 5 % 3 + 1, 0.62 + 0.14 * (index % 3), ({ BLUE, OCHRE, WINE, GREEN })[index % 4 + 1])
	end
	Joinery.Basket(bench, at * CFrame.new(0, 0.84, -0.78), 0.23, 0.15)
	Joinery.Fruit(bench, at:PointToWorldSpace(V(0, 0.95, -0.78)), 15, 0.19, 0.055, V(0.62, 0.05, 0.03))
	Joinery.Basket(bench, at * CFrame.new(0.52, 0.84, -0.82), 0.2, 0.13)
	Joinery.Fruit(bench, at:PointToWorldSpace(V(0.52, 0.94, -0.82)), 12, 0.16, 0.055, V(0.95, 0.42, 0.05))
	Joinery.Basket(bench, at * CFrame.new(-0.5, 0.32, -0.75), 0.24, 0.2)
	Joinery.Fruit(bench, at:PointToWorldSpace(V(-0.5, 0.5, -0.75)), 13, 0.19, 0.06, V(0.2, 0.33, 0.06))
	for index, place in { V(-1.75, 0, -1.15), V(-1.95, 0, -0.45), V(1.75, 0, -1.0) } do
		local world = at:PointToWorldSpace(place)
		Joinery.Barrel(bench, CFrame.new(world.X, Layout.Height(world.X, world.Z) - 0.03, world.Z), 0.3 + 0.03 * index, 0.72)
	end
	local fruit = at:PointToWorldSpace(V(-1.75, 0, -1.15))
	Joinery.Fruit(bench, V(fruit.X, Layout.Height(fruit.X, fruit.Z) + 0.66, fruit.Z), 14, 0.22, 0.07, V(0.62, 0.05, 0.03))
	-- Onions and herbs on strings under the eaves.
	for index = 0, 5 do
		local x = -1.05 + index * 0.42
		local top = at:PointToWorldSpace(V(x, 2.02, -0.9))
		Joinery.Rope(bench, top, top - Vector3.yAxis * 0.2, 0, 0.008)
		for bead = 0, 4 do
			Joinery.Ball(bench, top - Vector3.yAxis * (0.22 + bead * 0.05) + V(0.012 * (bead % 2 * 2 - 1), 0, 0), 0.042 - bead * 0.003, if index % 2 == 0 then V(0.75, 0.36, 0.09) else V(0.7, 0.62, 0.4), 0.95)
		end
	end
	return { at:PointToWorldSpace(V(-1.55, 1.92, -1.25)), at:PointToWorldSpace(V(1.5, 1.92, -1.2)), at:PointToWorldSpace(V(0.1, 1.95, -0.2)) }
end

function Props.Bridge(bench: Joinery.Bench)
	local bridge = Layout.Bridge
	local long = bridge.High - bridge.Low
	for side = -1, 1, 2 do
		local z = bridge.Z + side * (bridge.Half - 0.16)
		local beam, rail = {}, {}
		for step = 0, 8 do
			local x = bridge.Low - 0.25 + (long + 0.5) * step / 8
			beam[step + 1] = V(x, Layout.BridgeTop(x) - 0.15, z)
			rail[step + 1] = V(x, Layout.BridgeTop(x) + 0.5 + 0.05 * math.sin(step * 2.1 + side), bridge.Z + side * (bridge.Half - 0.03))
		end
		Joinery.Stick(bench, beam, 0.1, 0.09, Dark, 0, 0.35)
		-- Only the far side has a rail: this side is where Tuft lands.
		for post = 0, 3 do
			local x = bridge.Low + long * post / 3
			local tall = if side < 0 then 0.62 else 0.2
			local out = bridge.Z + side * (bridge.Half - 0.03)
			local low = math.max(math.min(Layout.Height(x, out), 0.6), -0.6) - 0.1
			Joinery.Stick(bench, { V(x, low, out), V(x + 0.03, Layout.BridgeTop(x) + tall, out + side * 0.03) }, 0.055, 0.045, Wood, 0.03, 0.2)
			Joinery.Tie(bench, V(x, Layout.BridgeTop(x) - 0.1, out), Vector3.yAxis, 0.065)
		end
		if side < 0 then
			Joinery.Stick(bench, rail, 0.03, 0.03, Wood, 0)
		end
	end
	local count = 30
	for index = 0, count - 1 do
		local x = bridge.Low + long * (index + 0.5) / count
		local rise = (Layout.BridgeTop(x + 0.05) - Layout.BridgeTop(x - 0.05)) / 0.1
		Joinery.Board(
			bench,
			CFrame.new(x, Layout.BridgeTop(x) - 0.022, bridge.Z + (Chance(index, 1, 82) - 0.5) * 0.12)
				* CFrame.Angles(0, (Chance(index, 2, 82) - 0.5) * 0.09, math.atan(rise)),
			V(long / count * 0.93, 0.044, bridge.Half * 2 + 0.14 * Chance(index, 3, 82)),
			V(1.15, 1.05, 0.9)
		)
	end
end

-- A ladder from a place on the ground to one above it.
function Props.Ladder(bench: Joinery.Bench, foot: Vector3, top: Vector3, wide: number)
	local way = (top - foot).Unit
	local side = way:Cross(Vector3.yAxis).Unit * wide * 0.5
	for hand = -1, 1, 2 do
		Joinery.Stick(bench, { foot + side * hand * 1.1 - way * 0.2, (foot + top) * 0.5 + side * hand, top + side * hand * 0.9 + way * 0.35 }, 0.042, 0.032, Dark * 1.5, 0.06, 0.15)
	end
	local count = math.floor((top - foot).Magnitude / 0.33)
	for index = 1, count do
		local at = foot:Lerp(top, (index - 0.3) / count)
		local tilt = way * (Chance(index, 1, 83) - 0.5) * 0.06
		Joinery.Stick(bench, { at - side * 1.35 - tilt, at + side * 1.35 + tilt }, 0.027, 0.024, Pale * 0.6)
		for hand = -1, 1, 2 do
			Joinery.Tie(bench, at + side * hand, side, 0.034)
		end
	end
end

-- A crooked post with an arm; answers the arm's end, for a lantern.
function Props.Post(bench: Joinery.Bench, at: Vector3, tall: number, toward: Vector3): Vector3
	local way = (toward * V(1, 0, 1)).Unit
	local top = at + Vector3.yAxis * tall
	Joinery.Stick(bench, { at - Vector3.yAxis * 0.3, at + Vector3.yAxis * tall * 0.5 - way * 0.04, top }, 0.06, 0.04, Dark * 1.3, 0.12, 0.2)
	local tip = top + way * 0.45 + Vector3.yAxis * 0.02
	Joinery.Stick(bench, { top - Vector3.yAxis * 0.38, top + way * 0.2 - Vector3.yAxis * 0.06, tip + way * 0.08 }, 0.03, 0.022, Dark * 1.3)
	Joinery.Tie(bench, top - Vector3.yAxis * 0.35, Vector3.yAxis, 0.055)
	return tip
end

-- The platform of the tree house, its struts and rails, and the landing the rope bridge leaves from.
function Props.TreeHouse(bench: Joinery.Bench)
	local nest = Layout.Nests[#Layout.Nests]
	local up = nest.Up :: number
	local middle = V(nest.At.X, up, nest.At.Y)
	local entry = Layout.RopeTo
	local reach = 2.65
	for index = -8, 8 do
		local x = index * 0.3
		local half = math.sqrt(math.max(reach * reach - x * x, 0.3))
		Joinery.Board(bench, CFrame.new(middle + V(x, -0.03, 0)) * CFrame.Angles(0, (Chance(index + 9, 1, 84) - 0.5) * 0.03, 0), V(0.28, 0.06, half * 2 * (0.97 + 0.06 * Chance(index + 9, 2, 84))))
	end
	for board = 0, 6 do
		Joinery.Board(bench, CFrame.new(entry + V(0, -0.03, -0.12 - board * 0.24)) * CFrame.Angles(0, math.pi / 2, 0), V(0.22, 0.05, 1.7))
	end
	local rim, rail = {}, {}
	for step = 0, 24 do
		local angle = step / 24 * TAU
		rim[step + 1] = middle + V(math.cos(angle) * reach, -0.12, math.sin(angle) * reach)
	end
	Joinery.Stick(bench, rim, 0.09, 0.09, Dark * 1.2, 0, 0.3)
	-- The gate is where the bridge comes in, to the south-east.
	for step = 0, 15 do
		local angle = math.rad(95 + step * 19)
		local foot = middle + V(math.cos(angle) * (reach - 0.05), 0, math.sin(angle) * (reach - 0.05))
		if step % 2 == 0 then
			Joinery.Stick(bench, { foot - Vector3.yAxis * 0.15, foot + Vector3.yAxis * 0.72 }, 0.045, 0.035, Wood, 0.04)
		end
		rail[step + 1] = foot + Vector3.yAxis * (0.62 + 0.05 * math.sin(step * 1.9))
	end
	Joinery.Stick(bench, rail, 0.032, 0.032, Wood, 0)
	for index = 0, 5 do
		local angle = index / 6 * TAU + 0.3
		local out = V(math.cos(angle), 0, math.sin(angle))
		local trunk = V(Layout.NestTrunk.X, up - 3, Layout.NestTrunk.Y)
		Joinery.Stick(bench, { middle + out * reach * 0.8 - Vector3.yAxis * 0.1, middle:Lerp(trunk, 0.75) + out * 0.35 - Vector3.yAxis * 0.9 }, 0.09, 0.13, Dark, 0.12, 0.4)
	end
	-- A stout stem under the house itself.
	Joinery.Stick(bench, { V(middle.X, Layout.Height(middle.X, middle.Z) - 0.4, middle.Z), middle + V(0.35, -3.2, 0.1), middle - Vector3.yAxis * 0.1 }, 0.5, 0.34, Dark, 0.3, 0.55)
	-- Square to the bridge, which does not go straight along Z.
	local from = CFrame.lookAlong(Layout.RopeFrom, (Layout.RopeTo - Layout.RopeFrom) * V(1, 0, 1))
	for board = 0, 7 do
		Joinery.Board(bench, from * CFrame.new(0, -0.03, 0.12 + board * 0.24) * CFrame.Angles(0, math.pi / 2, 0), V(0.22, 0.05, 1.8))
	end
end

-- The water wheel by the creek. Zero is its axle, along Z.
function Props.Wheel(): Joinery.Bench
	local bench = Joinery.New()
	for side = -1, 1, 2 do
		for _, reach in { 1.25, 0.95 } do
			local hoop = {}
			for step = 0, 20 do
				local angle = step / 20 * TAU
				hoop[step + 1] = V(math.cos(angle) * reach, math.sin(angle) * reach, side * 0.32)
			end
			Joinery.Stick(bench, hoop, 0.05, 0.05, Wood)
		end
		for spoke = 0, 3 do
			local angle = spoke / 4 * math.pi
			local way = V(math.cos(angle), math.sin(angle), 0)
			Joinery.Stick(bench, { way * -1.25 + V(0, 0, side * 0.32), way * 1.25 + V(0, 0, side * 0.32) }, 0.045, 0.045, Dark * 1.4)
		end
	end
	for paddle = 0, 11 do
		local angle = paddle / 12 * TAU
		Joinery.Board(bench, CFrame.Angles(0, 0, angle) * CFrame.new(1.14, 0, 0), V(0.42, 0.035, 0.72))
	end
	Joinery.Stick(bench, { V(0, 0, -0.75), V(0, 0, 0.75) }, 0.09, 0.09, Dark)
	return bench
end

-- How high a cap is `out` of the way from its middle to its rim: a shelf, level where Tuft lands.
local function Dome(radius: number, out: number): number
	return -0.2 * radius * out ^ 2.6
end

-- One cap of the great trunk. Zero is the middle of its top, +X towards the trunk.
function Props.Cap(radius: number, red: boolean, seed: number): Joinery.Bench
	local bench = Joinery.New()
	local b = bench.Clay
	local deep, light = if red then V(0.33, 0.018, 0.02) else V(0.5, 0.135, 0.028), if red then V(0.56, 0.085, 0.05) else V(0.72, 0.31, 0.09)
	local cream, tan = V(0.86, 0.72, 0.44), V(0.74, 0.47, 0.2)
	-- Nothing that grew is round: the rim waves up and down, in and out, and the whole of it leans a little, about the
	-- place where Tuft lands.
	local lean = CFrame.fromAxisAngle(V(math.cos(seed * 2.1), 0, math.sin(seed * 2.1)), math.rad(5 + 5 * Chance(seed, 1, 86)))
	local function grown(at: Vector3): Vector3
		local angle, out = math.atan2(at.Z, at.X), math.min((at * V(1, 0, 1)).Magnitude / radius, 1.1)
		local wide = 1 + 0.06 * out * (math.sin(angle * 3 + seed) + 0.6 * math.sin(angle * 5 + seed * 2.3))
		local lift = 0.05 * radius * out ^ 3 * (math.sin(angle * 2 + seed * 1.7) + 0.7 * math.sin(angle * 5 + seed))
		return lean:PointToWorldSpace(V(at.X * wide, at.Y + lift, at.Z * wide))
	end
	-- From the stem out along the pale gills, round a thin rim, and over the top to its middle.
	local outline = { V2(radius * 0.15, -0.46 * radius) }
	for row = 1, 7 do
		local t = row / 7
		outline[row + 1] = V2(radius * (0.15 + 0.78 * t), -radius * (0.38 - 0.09 * t))
	end
	table.insert(outline, V2(radius * 0.98, -0.275 * radius))
	table.insert(outline, V2(radius * 1.015, -0.24 * radius))
	local UNDER = #outline
	for row = 0, 11 do
		local out = math.cos(row / 11 * math.pi / 2) ^ 0.8
		table.insert(outline, V2(math.max(radius * out, 0.001), Dome(radius, out)))
	end
	local first = b.Count
	Joinery.Turned(b, CFrame.identity, outline, 72, function(row, turn)
		if row < UNDER then
			return cream * (0.5 + 0.05 * row) * (if row < UNDER - 1 and math.round(turn * 72) % 2 == 0 then 0.78 else 1)
		end
		local out = outline[row].X / radius
		local x, z = math.cos(turn * TAU), math.sin(turn * TAU)
		-- Faint streaks from the middle to the rim, and patches where it is paler.
		local streak = 1 + 0.5 * math.noise(x * 7, seed * 1.3, z * 7) * math.min(out * 1.6, 1)
		local patch_ = math.noise(x * 1.4 * out + seed, 3.1, z * 1.4 * out)
		local colour = deep:Lerp(light, math.clamp(0.25 + 0.55 * out ^ 3 + patch_ * 0.9, 0, 1)) * streak
		-- Pale in the middle, and where the skin ends at the rim.
		colour = colour:Lerp(tan, 0.75 * math.exp(-((out / 0.2) ^ 2)))
		return if row <= UNDER + 1 then colour:Lerp(cream, 0.55) else colour
	end)
	for index = first, b.Count - 1 do
		local at = grown(Shapes.Place(b, index))
		buffer.writef32(b.Points, index * 80, at.X)
		buffer.writef32(b.Points, index * 80 + 4, at.Y)
		buffer.writef32(b.Points, index * 80 + 8, at.Z)
	end
	-- Warts, as on a fly agaric, flat and few.
	for index = 1, 8 do
		local angle, out = index * 2.39996 + seed, math.sqrt((index + 0.6) / 9.5) * 0.88
		local at = grown(V(math.cos(angle) * out * radius, Dome(radius, out) - 0.004, math.sin(angle) * out * radius))
		Joinery.Ball(bench, at, radius * (0.035 + 0.035 * Chance(seed, index, 85)), cream * 0.95, 0.3)
	end
	return bench
end

-- The skin of the caps: dull and a little mottled.
function Props.CapSkin(parts: { MeshPart })
	for _, part in parts do
		if string.find(part.Name, "Clay") then
			part.MaterialInstance = Paint.Material({ Rough = 0.72, Grain = 26, Show = 0.3 })
		end
	end
end

export type Lamp = { Cloth: MeshPart, Frame: MeshPart, At: Vector3, Seed: number, ClothRest: CFrame, FrameRest: CFrame }

local lampShapes: { Cloth: Shapes.Shape, Frame: Shapes.Shape }? = nil
-- How far under its hook a lantern's middle hangs, for one a metre high.
local HANGS = 1.55

-- A paper lantern a metre high that hangs from zero.
local function lampOf(): { Cloth: Shapes.Shape, Frame: Shapes.Shape }
	local found = lampShapes
	if found then
		return found
	end
	local bench = Joinery.New()
	local function belly(up: number): number
		return 0.47 * math.sqrt(math.max(1 - ((up - 0.5) / 0.62) ^ 2, 0))
	end
	local outline = {}
	-- Oiled paper over nine hoops: it falls in between them, and each hoop shows as a dark line.
	for row = 0, 27 do
		outline[row + 1] = V2(belly(row / 27) * (if row % 3 == 0 then 1 else 0.968), row / 27 - HANGS - 0.5)
	end
	Joinery.Turned(bench.Clay, CFrame.identity, outline, 24, function(row)
		local middle = 1 - math.abs((row - 1) / 27 - 0.42) / 0.62
		return V(0.62, 0.17, 0.025):Lerp(V(1, 0.56, 0.15), math.clamp(middle, 0, 1) ^ 0.8) * (if (row - 1) % 3 == 0 then 0.42 else 1)
	end)
	local cloth = Paint.Finish(bench.Clay, "VillageLampCloth", true)
	for index = 0, 7 do
		local angle = index / 8 * TAU
		local rib = {}
		for row = 0, 6 do
			local up = row / 6
			rib[row + 1] = V(math.cos(angle) * (belly(up) + 0.012), up - HANGS - 0.5, math.sin(angle) * (belly(up) + 0.012))
		end
		Joinery.Stick(bench, rib, 0.014, 0.014, Dark)
	end
	for _, ring in { V2(0.31, -HANGS - 0.52), V2(0.31, -HANGS + 0.5), V2(0.24, -HANGS + 0.58) } do
		local knots = {}
		for step = 0, 16 do
			local angle = step / 16 * TAU
			knots[step + 1] = V(math.cos(angle) * ring.X, ring.Y, math.sin(angle) * ring.X)
		end
		Joinery.Stick(bench, knots, 0.045, 0.045, Dark * 1.3)
	end
	Joinery.Turned(bench.Bark, CFrame.new(0, -HANGS + 0.5, 0), { V2(0.3, 0), V2(0.18, 0.12), V2(0.02, 0.17) }, 14, function() return Dark end)
	Joinery.Turned(bench.Bark, CFrame.new(0, -HANGS - 0.54, 0), { V2(0.001, -0.02), V2(0.3, 0) }, 14, function() return Dark end)
	Joinery.Stick(bench, { V(0, -HANGS + 0.6, 0), Vector3.zero }, 0.02, 0.02, Pale)
	-- A tassel.
	Joinery.Stick(bench, { V(0, -HANGS - 0.5, 0), V(0.01, -HANGS - 0.72, 0), V(0, -HANGS - 0.95, 0.01) }, 0.03, 0.055, V(2.2, 0.5, 0.25))
	local result = { Cloth = cloth, Frame = Shapes.Finish(bench.Bark, "VillageLampFrame", true) }
	lampShapes = result
	return result
end

-- A lantern on a hook in the world. `light` is how far it shines, 0 for none.
function Props.Lantern(hook: Vector3, size: number, light: number, seed: number, parent: Instance): Lamp
	local shapes = lampOf()
	local at = CFrame.new(hook) * CFrame.Angles(0, seed * 1.7, 0)
	local cloth = Shapes.Part("LanternCloth", shapes.Cloth, Paint.Material({ Rough = 0.8, Glow = 1.7, Edge = 0.85, Grain = 16, Show = 0.22 }), at, parent, Vector3.one * size)
	cloth.CastShadow = false
	local frame = Shapes.Part("LanternFrame", shapes.Frame, Nature.Material("BarkRedwood", { Metres = 0.5, Along = true }), at, parent, Vector3.one * size)
	frame.CastShadow = false
	if light > 0 then
		local lamp = Instance.new("PointLight")
		lamp.Color = Color3.new(1, 0.6, 0.22)
		lamp.Brightness = 15
		lamp.Range = light
		lamp.Shadows = false
		lamp.Parent = cloth
	end
	return { Cloth = cloth, Frame = frame, At = hook, Seed = seed, ClothRest = CFrame.new(hook):ToObjectSpace(cloth.CFrame), FrameRest = CFrame.new(hook):ToObjectSpace(frame.CFrame) }
end

return Props
