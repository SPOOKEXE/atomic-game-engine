--!strict
-- Trunks, trees, logs and stumps.
--
-- Bark is seen from a hand's width away, so a trunk is a mesh of its own with cords and buttresses in it, and
-- wears a skin with real relief. Needles and leaves are foliage hung on it. Spruces are foliage altogether,
-- trunk too, and turn into pictures of themselves far away, so thousands cost little.

local Plants = require(script.Parent.Plants)
local Shapes = require(script.Parent.Shapes)
local Skins = require(script.Parent.Skins)

local Trees = {}

local Chance = Shapes.Chance
local TAU = 2 * math.pi

local REDWOOD: Skins.Look = { Skin = "Redwood", Metres = 1.5, Along = true, Moss = 0.42, Relief = 1.5, Patches = 0.5 }
local OAK: Skins.Look = { Skin = "Oak", Metres = 1.5, Along = true, Moss = 0.5, Relief = 1.3, Patches = 0.4 }
local WOOD: Skins.Look = { Skin = "Planks", Metres = 1.6, Tint = Color3.new(1, 0.85, 0.7), Relief = 0.8, Moss = 0.3 }

export type TrunkOptions = {
	-- Metres from the middle to the bark at breast height, and how high the trunk goes.
	Radius: number?,
	Height: number?,
	-- How far the roots run, in radii. 0 for none.
	Roots: number?,
	-- Needle boughs from this height up; none when left out of the picture with false.
	Boughs: (number | false)?,
	-- The height of the ground near the tree, in the tree's own space, for roots that follow it.
	Ground: ((x: number, z: number) -> number)?,
}

local trunks: { [string]: Shapes.Shape } = {}

-- A trunk one metre through the half and 24 m high, with the feet it stands on.
local function RedwoodShape(seed: number): Shapes.Shape
	local key = `Redwood{seed}`
	local found = trunks[key]
	if found then
		return found
	end
	local lobes = 7 + seed % 3
	local knots: { Shapes.Knot } = {}
	local rows = 52
	for row = 0, rows do
		local up = (row / rows) ^ 2.1 * 24.5 - 0.5
		local lean = math.max(up, 0) * 0.008
		knots[row + 1] = {
			At = Vector3.new(lean * math.sin(seed + up * 0.12), up, lean * math.cos(seed * 2 + up * 0.1)),
			Radius = (0.86 + 0.14 * math.exp(-math.max(up, 0) * 0.5)) * (1 - math.max(up, 0) * 0.013),
		}
	end
	local b = Shapes.New(6200)
	Shapes.Tube(b, knots, {
		Sides = 110,
		Relief = function(turn: number, along: number, _knot: number): number
			local up = math.max(along - 0.5, 0)
			local x, z = math.cos(turn * TAU), math.sin(turn * TAU)
			-- Buttresses: broad ridges that run into the ground and fade in the trunk.
			local wander = 0.13 * math.noise(up * 0.35, seed, 0.4)
			local lobe = 0.5 + 0.5 * math.cos((turn + wander) * lobes * TAU + 1.4 * math.noise(x * 1.2, z * 1.2, seed * 3.1))
			local foot = math.exp(-up * 1.15)
			local flare = foot * (0.2 + 0.62 * lobe ^ 1.6) + math.exp(-up * 0.24) * 0.15 * lobe
			-- Cords: narrow furrows that run up with the grain and slowly wind.
			local grain = turn + up * 0.006
			local gx, gz = math.cos(grain * TAU), math.sin(grain * TAU)
			local cord = math.abs(math.noise(gx * 6.5 + seed, up * 0.18, gz * 6.5)) * 0.19
			local fine = math.abs(math.noise(gx * 12, up * 0.3, gz * 12 + seed)) * 0.07
			return flare + cord + fine - 0.06
		end,
		Paint = function(turn: number, along: number): (number, number)
			local up = math.max(along - 0.5, 0)
			local side = math.noise(math.cos(turn * TAU) * 1.3, up * 0.5, math.sin(turn * TAU) * 1.3 + seed)
			return 0.75 * math.exp(-up * 0.75) + side * 0.35 - 0.1, 0.35 * math.exp(-along * 2.5)
		end,
	})
	local shape = Shapes.Finish(b, key, true)
	trunks[key] = shape
	return shape
end

-- Roots that leave the foot, snake over the ground and go under. In units of the trunk's radius.
local function RootShape(seed: number, reach: number, ground: ((number, number) -> number)?): Shapes.Shape
	local key = `Roots{seed}:{reach}`
	local found = trunks[key]
	if found and ground == nil then
		return found
	end
	local b = Shapes.New(3000)
	local count = 9 + seed % 3
	local function root(from: Vector3, angle: number, long: number, thick: number, number_: number)
		local knots: { Shapes.Knot } = {}
		local steps = 13
		local place, heading = from, angle
		local base = if ground then ground(from.X, from.Z) else 0
		local start = from.Y - base
		for step = 0, steps do
			local t = step / steps
			local floor = if ground then ground(place.X, place.Z) else 0
			local radius = thick * (1 - t) ^ 0.75 * (if number_ > 20 then math.min(0.3 + t * 5, 1) else 1) + 0.012
			local wave = math.sin(t * 9 + number_ * 1.7) * thick * 0.35 * (1 - t)
			local over = start * (1 - math.min(t * 2.6, 1)) ^ 2 + radius * (0.42 - 0.95 * t) + wave
			knots[step + 1] = { At = Vector3.new(place.X, floor + over, place.Z), Radius = radius }
			heading += (Chance(seed * 13 + number_, step, 71) - 0.5) * 0.85
			place += Vector3.new(math.cos(heading), 0, math.sin(heading)) * long / steps
		end
		Shapes.Tube(b, knots, {
			Sides = 9,
			Relief = function(turn: number, along: number, knot: number): number
				return knots[knot].Radius * (0.3 * math.noise(turn * 5, along * 1.6, number_) - 0.1)
			end,
			Paint = function(): (number, number)
				return 0.28, 0.05
			end,
		})
		return knots
	end
	for index = 1, count do
		local angle = (index + (Chance(seed, index, 72) - 0.5) * 0.7) / count * TAU
		local long = reach * (0.55 + 0.6 * Chance(seed, index, 73))
		local from = Vector3.new(math.cos(angle) * 1.02, 0.3, math.sin(angle) * 1.02)
		if ground then
			from += Vector3.yAxis * ground(from.X, from.Z)
		end
		local thick = 0.2 + 0.12 * Chance(seed, index, 74)
		local knots = root(from, angle, long, thick, index)
		local fork = knots[5 + index % 3]
		root(fork.At, angle + (if index % 2 == 0 then 0.8 else -0.8), long * 0.55, fork.Radius * 0.72, index + 20)
	end
	local shape = Shapes.Finish(b, if ground then `{key}G{b.Count}` else key, true)
	if ground == nil then
		trunks[key] = shape
	end
	return shape
end

-- A great redwood: the trunk, its roots, and boughs that hang into the picture.
function Trees.Trunk(seed: number, at: CFrame, parent: Instance?, options: TrunkOptions?): Model
	local wish: TrunkOptions = options or {}
	local radius, height = wish.Radius or 1.1, wish.Height or 26
	local model = Instance.new("Model")
	model.Name = "Redwood"
	-- First of all, since a field takes plants only once it is in the world.
	model.Parent = parent :: Instance
	local shape = RedwoodShape(seed % 3 + 1)
	local material = Skins.Make(REDWOOD)
	local turn = at * CFrame.Angles(0, Chance(seed, 1, 75) * TAU, 0)
	Shapes.Part("Trunk", shape, material, turn, model, Vector3.new(radius, height / 24, radius))
	local reach = wish.Roots or 3.6
	if reach > 0 then
		local ground = wish.Ground
		local under: ((number, number) -> number)? = nil
		if ground then
			under = function(x: number, z: number): number
				return ground(x * radius, z * radius) / radius
			end
		end
		local frame = if under then at else turn
		Shapes.Part("Roots", RootShape(seed % 3 + 1, reach, under), material, frame, model, Vector3.one * radius)
	end
	if wish.Boughs ~= false then
		local from = (wish.Boughs or 5) :: number
		local bed = Plants.Bed(model, at, "Boughs")
		local count = math.clamp(math.round((height - from) * 3.2), 0, 70)
		for index = 1, count do
			local own = seed * 97 + index
			-- Thickest low down, where the picture is. Heights and lengths go by chance: no whorls, no rows.
			local up = from + (height - from) * ((index - Chance(own, 1, 76)) / count) ^ 1.25
			local angle = index * 2.39996 + seed + Chance(own, 2, 76)
			local thin = radius * (1 - up / height * 0.3) * 0.85
			local out = CFrame.Angles(0, angle, 0.18 - 0.62 * Chance(own, 3, 76))
			local long = 0.55 + 1.05 * Chance(own, 4, 76) ^ 1.4
			Plants.Put(bed, "Bough", own, CFrame.new(0, up, 0) * out * CFrame.new(thin, 0, 0) * CFrame.Angles((Chance(own, 5, 76) - 0.5) * 0.9, 0, 0), long * (1.15 - 0.3 * index / count))
		end
		for index = 1, 4 do
			local own = seed * 89 + index
			local up = 1.4 + from * Chance(own, 1, 77)
			local out = CFrame.Angles(0, Chance(own, 2, 77) * TAU, 0.25 - 0.6 * Chance(own, 3, 77))
			Plants.Put(bed, "Stub", own, CFrame.new(0, up, 0) * out * CFrame.new(radius * 0.86, 0, 0))
		end
		Plants.Flush(bed)
	end
	return model
end

export type TangleOptions = {
	-- Of the trunk, as in `Trunk`.
	Radius: number?,
	-- How far the roots run, in radii, and how many leave the trunk.
	Reach: number?,
	Count: number?,
	-- The part of the ring they fill, in degrees to each side of -Z. 180 is all round.
	Fan: number?,
	-- The height of the ground in the tree's own space. Roots flow down over a bank and into the water.
	Ground: ((x: number, z: number) -> number)?,
}

-- A great tangle of mossy roots that flows off a trunk and over the land: many strands that part, cross and
-- lie on each other. It goes round a `Trunk` made with `Roots = 0` at the same place and radius.
function Trees.Roots(seed: number, at: CFrame, parent: Instance?, options: TangleOptions?): MeshPart
	local wish: TangleOptions = options or {}
	local radius, reach, fan = wish.Radius or 1.1, wish.Reach or 4.5, math.rad(wish.Fan or 180)
	local count = wish.Count or 34
	local ground = wish.Ground
	local function floor(x: number, z: number): number
		return if ground then ground(x * radius, z * radius) / radius else 0
	end
	local key = `Tangle{seed}:{reach}:{fan}:{count}`
	local shape = if ground then nil else trunks[key]
	if shape == nil then
		local b = Shapes.New(24000)
		local made = 0
		local function strand(from: Vector3, angle: number, long: number, thick: number, depth: number)
			made += 1
			local own = seed * 57 + made
			local steps = math.clamp(math.round(long * 7), 9, 38)
			local stride = long / steps
			local knots: { Shapes.Knot } = {}
			local place, heading = from, angle
			-- Strands lie at heights of their own, so some go over others.
			local lie = 0.25 + 1.5 * Chance(own, 1, 61) * (if depth == 0 then 1 else 0.6)
			for step = 0, steps do
				local t = step / steps
				local girth = thick * (1 - 0.78 * t ^ 0.8) * (1 + 0.22 * math.noise(t * 9, own * 1.7, 3.3)) * (if depth == 0 then math.min(0.12 + t * 4.5, 1) else math.min(0.35 + t * 5, 1)) + 0.012
				knots[step + 1] = { At = place, Radius = girth }
				-- It wanders, and always comes back to its way out.
				heading += (angle - heading) * 0.22 + 0.62 * math.noise(t * long * 1.5, own * 2.9, 7.7)
				local out = Vector3.new(math.cos(heading), 0, math.sin(heading))
				local ahead = place + out * stride
				local rest = floor(ahead.X, ahead.Z) + girth * (lie * (1 - t) ^ 0.6 + 0.25 - 1.1 * math.max(t - 0.75, 0) * 4)
				local over = place.Y - rest
				if over > stride * 0.25 then
					-- On the trunk, or over the lip of a bank: down more than out.
					local fall = math.min(over, stride * 0.92)
					local slip = math.sqrt(math.max(stride * stride - fall * fall, stride * stride * 0.1))
					place = Vector3.new(place.X + out.X * slip, place.Y - fall, place.Z + out.Z * slip)
				else
					place = Vector3.new(ahead.X, rest, ahead.Z)
				end
				-- Never inside the trunk, but it grows out of the bark.
				local up = math.max(place.Y, 0)
				local bark = 0.96 + 0.42 * math.exp(-up * 1.15) + 0.07 * math.exp(-up * 0.24) + girth * (if depth == 0 then math.min(t * 3, 1) * 0.55 - 0.45 else 0.2)
				local flat = Vector3.new(place.X, 0, place.Z)
				if flat.Magnitude < bark then
					flat = flat.Unit * bark
					place = Vector3.new(flat.X, place.Y, flat.Z)
				end
			end
			Shapes.Tube(b, knots, {
				Sides = if thick > 0.09 then 9 else 6,
				Relief = function(turn: number, along: number, knot: number): number
					-- Cords along it, and knuckles.
					return knots[knot].Radius * (0.34 * math.abs(math.noise(math.cos(turn * TAU) * 1.8 + own, along * 0.5, math.sin(turn * TAU) * 1.8)) + 0.3 * math.noise(own, along * 3.1, turn * 2) - 0.08)
				end,
				Paint = function(_turn: number, along: number): (number, number)
					return 0.12 + 0.75 * math.noise(along * 0.8, own * 3.7, 5.1), 0.12
				end,
			})
			if depth < 2 then
				for fork = 1, 2 - depth do
					local knot = knots[math.clamp(math.round(steps * (0.28 + 0.4 * Chance(own, fork, 62))), 2, steps)]
					local aside = (if (own + fork) % 2 == 0 then 1 else -1) * (0.45 + 0.6 * Chance(own, fork, 63))
					strand(knot.At, angle + aside, long * (0.42 + 0.25 * Chance(own, fork, 64)), knot.Radius * 0.72, depth + 1)
				end
			end
		end
		for index = 1, count do
			local angle = -math.pi / 2 + ((index - 0.5 + 0.8 * (Chance(seed, index, 65) - 0.5)) / count * 2 - 1) * fan
			-- Most leave low; a few come down the trunk from well above a head's height.
			local high = 0.25 + 2 * Chance(seed, index, 66) ^ 1.8
			local bark = 0.92 + 0.42 * math.exp(-high * 1.15) + 0.07 * math.exp(-high * 0.24)
			local from = Vector3.new(math.cos(angle) * bark, high + math.max(floor(math.cos(angle), math.sin(angle)), 0), math.sin(angle) * bark)
			strand(from, angle, high + reach * (0.45 + 0.6 * Chance(seed, index, 67)), 0.1 + 0.13 * Chance(seed, index, 68) ^ 1.5, 0)
		end
		shape = Shapes.Finish(b, if ground then `{key}G{b.Count}` else key, true)
		if ground == nil then
			trunks[key] = shape
		end
	end
	local look = table.clone(REDWOOD)
	look.Moss = 0.55
	return Shapes.Part("Tangle", shape :: Shapes.Shape, Skins.Make(look), at, parent, Vector3.one * radius)
end

type OakPlan = { Shape: Shapes.Shape, Ends: { Vector3 } }
local oaks: { [number]: OakPlan } = {}

-- A dark, twisted oak about seven metres high: limbs that wind, and an open crown.
local function OakShape(seed: number): OakPlan
	local found = oaks[seed]
	if found then
		return found
	end
	local b = Shapes.New(8000)
	local ends: { Vector3 } = {}
	local number_ = 0
	-- One limb: it winds, forks along its outer half, and ends in twigs that carry the leaves.
	local function limb(from: Vector3, way: Vector3, long: number, thick: number, level: number, up: number)
		number_ += 1
		local own = number_
		local steps = ({ 14, 9, 6, 4 })[level + 1]
		local knots: { Shapes.Knot } = {}
		local ways: { Vector3 } = {}
		local at, heading = from, way
		for step = 0, steps do
			local t = step / steps
			local foot = if level == 0 then 0.7 * math.exp(-t * 8) else 0.25 * math.exp(-t * 9)
			knots[step + 1] = { At = at, Radius = thick * (1 - (if level == 0 then 0.38 else 0.6) * t) * (1 + foot) }
			ways[step + 1] = heading
			local swing = Vector3.new(
				Chance(seed * 7 + own, step, 81) - 0.5,
				Chance(seed * 7 + own, step, 82) - 0.5,
				Chance(seed * 7 + own, step, 83) - 0.5
			)
			-- Limbs reach out first and turn up to the light at their ends.
			heading = (heading + swing * (if level == 0 then 0.55 else 0.8) + Vector3.yAxis * up * (0.4 + t)).Unit
			at += heading * long / steps
		end
		Shapes.Tube(b, knots, {
			Sides = ({ 34, 14, 7, 4 })[level + 1],
			Relief = if level > 1
				then nil
				else function(turn: number, along: number, knot: number): number
					local wind = turn * TAU + along * 0.8
					local x, z = math.cos(wind), math.sin(wind)
					local cord = math.abs(math.noise(x * 2.2 + own, along * 0.35, z * 2.2)) * 0.7
					local knob = math.max(math.noise(x * 1.1, along * 1.3 + own, z * 1.1) - 0.15, 0) * 0.7
					local lobes = if level == 0 then 0.75 * math.exp(-along * 1.9) * math.max(math.cos(wind * 6 + seed), -0.2) else 0
					return knots[knot].Radius * (cord + knob + lobes - 0.15)
				end,
			Paint = function(turn: number, along: number): (number, number)
				local side = math.noise(math.cos(turn * TAU), along * 0.7 + own, math.sin(turn * TAU))
				return (if level == 0 then 0.55 * math.exp(-along * 0.7) else 0.12) + side * 0.4 - 0.08, 0
			end,
		})
		if level == 3 then
			table.insert(ends, at)
			return
		end
		local children = ({ 6, 4, 2 })[level + 1]
		for child = 1, children do
			local along = if level == 0 then 0.62 + 0.38 * child / children else 0.42 + 0.58 * child / children
			local place = math.clamp(math.round(along * steps), 1, steps) + 1
			local spot = knots[place]
			local out: Vector3
			if level == 0 then
				local angle = child * 2.39996 + seed * 1.7
				out = (Vector3.new(math.cos(angle), 0, math.sin(angle)) * 1.3 + Vector3.yAxis * (0.25 + 0.5 * along)).Unit
			else
				-- To one side and the other in turn, and a little up or down.
				local side = ways[place]:Cross(Vector3.yAxis).Unit * (if child % 2 == 0 then 1 else -1)
				out = (ways[place] * 0.8 + side * 0.85 + Vector3.yAxis * (Chance(seed, own * 9 + child, 84) - 0.35) * 0.8).Unit
			end
			local reach = ({ 3, 1.7, 0.95 })[level + 1] * (0.8 + 0.4 * Chance(seed, own * 9 + child, 88))
			limb(spot.At, out, reach, spot.Radius * ({ 0.62, 0.62, 0.6 })[level + 1], level + 1, 0.06)
		end
	end
	limb(Vector3.new(0, -0.3, 0), Vector3.new(0.22 * math.cos(seed * 2), 1, 0.22 * math.sin(seed * 2)).Unit, 3.7, 0.46, 0, 0.16)
	local shape = Shapes.Finish(b, `Oak{seed}`, true)
	local plan = { Shape = shape, Ends = ends }
	oaks[seed] = plan
	return plan
end

function Trees.Oak(seed: number, at: CFrame, parent: Instance?, height: number?, leaves: number?): Model
	local plan = OakShape(seed % 3 + 1)
	local grow = (height or 7) / 7
	local model = Instance.new("Model")
	model.Name = "Oak"
	model.Parent = parent :: Instance
	local frame = at * CFrame.Angles(0, Chance(seed, 1, 85) * TAU, 0)
	Shapes.Part("Trunk", plan.Shape, Skins.Make(OAK), frame, model, Vector3.one * grow)
	local bed = Plants.Bed(model, frame, "Crown")
	for index, tip in plan.Ends do
		if Chance(seed, index, 86) < (leaves or 0.9) then
			local turn = CFrame.Angles(0, Chance(seed, index, 87) * TAU, 0)
			Plants.Put(bed, "OakSpray", seed * 31 + index, CFrame.new(tip * grow) * turn, grow)
		end
	end
	Plants.Flush(bed)
	return model
end

-- A log that lies along the frame's X axis.
function Trees.Log(seed: number, at: CFrame, parent: Instance?, length: number?, radius: number?): Model
	local kind = seed % 3 + 1
	local key = `Log{kind}`
	local shape = trunks[key]
	if shape == nil then
		local knots: { Shapes.Knot } = {}
		for step = 0, 24 do
			local t = step / 24
			knots[step + 1] = { At = Vector3.new((t - 0.5) * 4, 0.05 * math.sin(t * 5 + kind), 0.07 * math.cos(t * 4 + kind)), Radius = 0.42 - 0.08 * t }
		end
		local b = Shapes.New(2000)
		Shapes.Tube(b, knots, {
			Sides = 34,
			Relief = function(turn: number, along: number): number
				local x, z = math.cos(turn * TAU), math.sin(turn * TAU)
				local broken = math.max(math.abs(along - 2) - 1.75, 0)
				return math.abs(math.noise(x * 3 + kind, along * 0.5, z * 3)) * 0.13
					+ math.noise(x * 1.5, along * 0.8, z * 1.5 + kind) * 0.07
					- broken * (0.2 + 0.5 * Chance(kind, math.floor(turn * 34), 91))
			end,
			Paint = function(): (number, number)
				return 0.2, 0
			end,
		})
		shape = Shapes.Finish(b, key, true)
		trunks[key] = shape
	end
	local long, thick = length or 4, radius or 0.42
	local scale = Vector3.new(long / 4, thick / 0.42, thick / 0.42)
	local frame = at * CFrame.new(0, thick * 0.72, 0)
	local model = Instance.new("Model")
	model.Name = "Log"
	Shapes.Part("Bark", shape, Skins.Make({ Skin = "Oak", Metres = 1.2, Along = true, Moss = 0.72, Relief = 1.2 }), frame, model, scale)
	for side = -1, 1, 2 do
		local cut = trunks.Disc
		if cut == nil then
			local b = Shapes.New(64)
			Shapes.Tube(b, { { At = Vector3.zero, Radius = 1 }, { At = Vector3.new(0.05, 0, 0), Radius = 0.98 } }, { Sides = 24, Close = true })
			cut = Shapes.Finish(b, "Disc")
			trunks.Disc = cut
		end
		local rim = if side < 0 then 0.42 else 0.34
		Shapes.Part("Cut", cut, Skins.Make(WOOD), frame * CFrame.new(side * long * 0.485, 0, 0), model, Vector3.new(1, thick / 0.42 * rim, thick / 0.42 * rim))
	end
	model.Parent = parent :: Instance
	return model
end

-- A broken stump with its roots, about a metre high.
function Trees.Stump(seed: number, at: CFrame, parent: Instance?, radius: number?, height: number?): Model
	local kind = seed % 3 + 1
	local key = `Stump{kind}`
	local shape = trunks[key]
	if shape == nil then
		local b = Shapes.New(2500)
		local knots: { Shapes.Knot } = {}
		-- Up the outside, then down the hollow inside.
		for step = 0, 18 do
			local up = step / 18
			knots[step + 1] = { At = Vector3.new(0, up * 1.5 - 0.3, 0), Radius = 0.72 + 0.4 * math.exp(-up * 4) - up * 0.08 }
		end
		local sides = 48
		local first = b.Count
		Shapes.Tube(b, knots, {
			Sides = sides,
			Relief = function(turn: number, along: number): number
				local x, z = math.cos(turn * TAU), math.sin(turn * TAU)
				return math.abs(math.noise(x * 4 + kind, along * 0.4, z * 4)) * 0.2
					+ 0.35 * math.exp(-along * 2) * (0.5 + 0.5 * math.cos(turn * TAU * 6 + kind))
			end,
			Paint = function(_turn: number, along: number): (number, number)
				return 0.45 * math.exp(-along * 1.1), 0
			end,
		})
		-- The top is torn: every row is pulled down where the break is low.
		for index = first, b.Count - 1 do
			local place = Shapes.Place(b, index)
			local turn = math.atan2(place.Z, place.X)
			local x, z = math.cos(turn), math.sin(turn)
			local torn = 0.62 + 0.38 * math.noise(x * 1.4, kind * 3, z * 1.4) + 0.3 * math.noise(x * 7, kind, z * 7)
			if place.Y > 0 then
				buffer.writef32(b.Points, index * 80 + 4, place.Y * math.clamp(torn, 0.3, 1.1))
			end
		end
		local rim = first + 18 * (sides + 1)
		for ring = 1, 3 do
			for step = 0, sides do
				local edge = Shapes.Place(b, rim + step % sides)
				local inside = 1 - ring * 0.3
				Shapes.Point(b, Vector3.new(edge.X * inside, edge.Y - 0.12 - ring * 0.1, edge.Z * inside), Vector3.yAxis, step * 0.06, ring * 0.3)
				Shapes.Row(b, 0, 0.25, 0.25 * ring, 0, 0)
			end
			local below = b.Count - (sides + 1)
			local above = if ring == 1 then rim else below - (sides + 1)
			for step = 0, sides - 1 do
				Shapes.Triangle(b, above + step, above + step + 1, below + step)
				Shapes.Triangle(b, above + step + 1, below + step + 1, below + step)
			end
		end
		local middle = Shapes.Point(b, Vector3.new(0, 0.2, 0), Vector3.yAxis, 0, 0)
		Shapes.Row(b, 0, 0.4, 0.75, 0, 0)
		for step = 0, sides - 1 do
			Shapes.Triangle(b, b.Count - 1 - (sides + 1) + step, b.Count - (sides + 1) + step, middle)
		end
		shape = Shapes.Finish(b, key, true)
		trunks[key] = shape
	end
	local wide = (radius or 0.75) / 0.8
	local model = Instance.new("Model")
	model.Name = "Stump"
	local material = Skins.Make({ Skin = "Oak", Metres = 1.4, Along = true, Moss = 0.62, Relief = 1.3, Tint = Color3.new(1.3, 1.15, 1) })
	Shapes.Part("Stump", shape, material, at, model, Vector3.new(wide, height or 1, wide))
	Shapes.Part("Roots", RootShape(kind, 2.4, nil), material, at, model, Vector3.one * wide * 0.8)
	model.Parent = parent :: Instance
	return model
end

-- Conifers by the thousand: `places` are in the frame's own space, one tree each. They are foliage, near ones
-- meshes and far ones pictures. `size` is the height of a middling tree in metres.
function Trees.Forest(seed: number, places: { Vector3 }, frame: CFrame, parent: Instance?, size: number?): FoliageField
	local bed = Plants.Bed(parent, frame, "Forest")
	for index, place in places do
		local turn = CFrame.Angles(0, Chance(seed, index, 95) * TAU, 0)
		Plants.Put(bed, "Spruce", seed * 131 + index, CFrame.new(place) * turn, (size or 18) / 18)
	end
	Plants.Flush(bed)
	return bed.Field
end

export type WoodOptions = {
	-- Metres from the frame where the wood behind begins and ends.
	Near: number?,
	Far: number?,
	-- The part of the ring that is filled, in degrees to each side of the frame's look direction. 180 is all round.
	Reach: number?,
	-- Trees and bushes to a square metre.
	Trees: number?,
	Bushes: number?,
	-- The height of the land, in the frame's own space.
	Ground: ((x: number, z: number) -> number)?,
	-- How much grows at a place, 0 to 1: leaves a gap for a path or a view.
	Keep: ((x: number, z: number) -> number)?,
}

-- The wood that closes the picture: whole trees and dark bushes in a ring before the camera, for the haze to
-- take. `frame` stands on the ground where the camera is and looks where it looks.
function Trees.Backdrop(seed: number, frame: CFrame, parent: Instance?, options: WoodOptions?): FoliageField
	local wish: WoodOptions = options or {}
	local near, far = wish.Near or 22, wish.Far or 75
	local reach = math.rad(wish.Reach or 60)
	local area = reach * (far * far - near * near)
	local bed = Plants.Bed(parent, frame, "Backdrop")
	for number_, kind in { "FarRedwood", "Bush" } do
		local count = math.round(area * (if number_ == 1 then wish.Trees or 0.035 else wish.Bushes or 0.09))
		for index = 1, count do
			local own = seed * 7919 + number_ * 104729 + index
			-- Even over the ring: steps of the golden angle's kind in both ways.
			local u, v = (index * 0.754877666 + Chance(seed, number_, 98)) % 1, (index * 0.569840291 + Chance(seed, number_, 99)) % 1
			local out = math.sqrt(near * near + (far * far - near * near) * u) + (Chance(own, 1, 98) - 0.5) * 3
			local angle = (v * 2 - 1) * reach
			local x, z = math.sin(angle) * out, -math.cos(angle) * out
			if wish.Keep and Chance(own, 2, 98) >= wish.Keep(x, z) then
				continue
			end
			local y = if wish.Ground then wish.Ground(x, z) else 0
			local turn = CFrame.Angles(0, Chance(own, 3, 98) * TAU, 0)
			local grow = if number_ == 1 then 0.75 + 0.6 * Chance(own, 4, 98) else 1.1 + 1.5 * Chance(own, 4, 98)
			Plants.Put(bed, kind, own, CFrame.new(x, y - 0.1, z) * turn, grow, if number_ == 2 then Vector3.new(0.6, 0.65, 0.7) else nil)
		end
	end
	Plants.Flush(bed)
	return bed.Field
end

return Trees
