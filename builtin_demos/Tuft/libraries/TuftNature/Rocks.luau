--!strict
-- Boulders, stepping stones, pillars, crags and cliff walls.
--
-- A boulder is a ball with a dozen flat cuts taken off it, which is what gives stone its faces, and then a
-- little noise. A crag is a clump of columns: the rock breaks along upright joints, and its beds step out
-- and in all the way up. A few of each are made and turned, stretched and shared.

local Shapes = require(script.Parent.Shapes)
local Skins = require(script.Parent.Skins)

local Rocks = {}

local VARIANTS = 5
local made: { [string]: Shapes.Shape } = {}

local function Direction(seed: number, index: number): Vector3
	local y = Shapes.Chance(seed, index, 1) * 2 - 1
	local turn = Shapes.Chance(seed, index, 2) * 2 * math.pi
	local flat = math.sqrt(1 - y * y)
	return Vector3.new(math.cos(turn) * flat, y, math.sin(turn) * flat)
end

-- A cube's six grids pushed out to a ball: even points everywhere, and corners that meet by weld.
local function Ball(name: string, steps: number, shape: (way: Vector3) -> (Vector3, number)): Shapes.Shape
	local b = Shapes.New(6 * (steps + 1) ^ 2)
	local seen: { [number]: number } = {}
	for face = 0, 5 do
		local axis, sign = face // 2, if face % 2 == 0 then 1 else -1
		local normal = Vector3.new(if axis == 0 then sign else 0, if axis == 1 then sign else 0, if axis == 2 then sign else 0)
		local right = Vector3.new(normal.Y, normal.Z, normal.X)
		local up = normal:Cross(right)
		local first = b.Count
		for row = 0, steps do
			for column = 0, steps do
				local x = math.tan((column / steps - 0.5) * math.pi / 2)
				local y = math.tan((row / steps - 0.5) * math.pi / 2)
				local way = (normal + right * x + up * y).Unit
				local at, moss = shape(way)
				local index = Shapes.Point(b, at, way, x, y)
				Shapes.Row(b, 0, moss, 0, 0, 0)
				if row == 0 or row == steps or column == 0 or column == steps then
					local key = math.round(way.X * 4000) * 100000000 + math.round(way.Y * 4000) * 10000 + math.round(way.Z * 4000)
					if seen[key] then
						Shapes.Weld(b, index, seen[key])
					else
						seen[key] = index
					end
				end
			end
		end
		for row = 0, steps - 1 do
			for column = 0, steps - 1 do
				local a = first + row * (steps + 1) + column
				local c = a + steps + 1
				Shapes.Triangle(b, a, a + 1, c)
				Shapes.Triangle(b, a + 1, c + 1, c)
			end
		end
	end
	return Shapes.Finish(b, name, true)
end

-- About one metre through, its middle at zero.
local function Boulder(seed: number, flat: number, cuts: number): Shapes.Shape
	local key = `Boulder{seed}:{flat}:{cuts}`
	local found = made[key]
	if found then
		return found
	end
	local ways: { Vector3 }, depths: { number } = {}, {}
	for index = 1, cuts do
		ways[index] = Direction(seed * 31 + 7, index)
		depths[index] = 0.33 + 0.13 * Shapes.Chance(seed, index, 5)
	end
	local shift = Vector3.new(seed * 3.7, seed * 1.9, seed * 5.3)
	local shape = Ball(key, 20, function(way: Vector3): (Vector3, number)
		local reach = 0.5
		for index, cut in ways do
			local facing = way:Dot(cut)
			if facing > 0.2 then
				local limit = depths[index] / facing
				-- The edge between two faces is worn round.
				local over = reach - limit
				if over > -0.05 then
					reach = if over > 0.05 then limit else reach - (over + 0.05) ^ 2 * 5
				end
			end
		end
		local p = way * 2.1 + shift
		local rough = math.noise(p.X, p.Y, p.Z) * 0.05 + math.noise(p.X * 3.1, p.Y * 3.1, p.Z * 3.1) * 0.02
		local at = way * (reach + rough)
		return Vector3.new(at.X, at.Y * flat, at.Z), 0
	end)
	made[key] = shape
	return shape
end

local KINDS: { [string]: { Look: Skins.Look, Flat: number, Cuts: number, Sink: number } } = {
	Boulder = { Look = { Skin = "Stone", Metres = 1.6, Moss = 0.55 }, Flat = 0.82, Cuts = 13, Sink = 0.22 },
	Mossy = { Look = { Skin = "Stone", Metres = 1.6, Moss = 0.86 }, Flat = 0.78, Cuts = 13, Sink = 0.25 },
	Bare = { Look = { Skin = "Stone", Metres = 1.6, Moss = 0.12 }, Flat = 0.8, Cuts = 14, Sink = 0.2 },
	Step = { Look = { Skin = "Stone", Metres = 1.3, Moss = 0.42, Wet = 0.12 }, Flat = 0.34, Cuts = 9, Sink = 0.1 },
	River = { Look = { Skin = "Stone", Metres = 1.2, Moss = 0.2, Wet = 0.45 }, Flat = 0.6, Cuts = 5, Sink = 0.25 },
	Cliff = { Look = { Skin = "CliffWarm", Metres = 3, Moss = 0.35 }, Flat = 0.95, Cuts = 14, Sink = 0.2 },
	Grey = { Look = { Skin = "CliffGrey", Metres = 3, Moss = 0.35 }, Flat = 0.95, Cuts = 14, Sink = 0.2 },
	Cave = { Look = { Skin = "Cave", Metres = 2.2, Wet = 0.5 }, Flat = 0.75, Cuts = 11, Sink = 0.25 },
}
Rocks.Kinds = KINDS

-- `size` is metres across. `at` is a place on the ground: the stone sits a little in it.
function Rocks.Rock(kind: string, seed: number, size: number, at: CFrame, parent: Instance?, wet: Skins.Look?): MeshPart
	local plan = assert(KINDS[kind], `TuftNature has no rock "{kind}"`)
	local shape = Boulder(seed % VARIANTS + 1, plan.Flat, plan.Cuts)
	local wide = size * (0.88 + 0.3 * Shapes.Chance(seed, 1, 11))
	local tall = size * (0.85 + 0.35 * Shapes.Chance(seed, 2, 11))
	local deep = size * (0.88 + 0.3 * Shapes.Chance(seed, 3, 11))
	local tip = if plan.Flat < 0.5 then 0.05 else 0.22
	local turn = CFrame.Angles(
		(Shapes.Chance(seed, 4, 11) - 0.5) * tip,
		Shapes.Chance(seed, 5, 11) * 6.28,
		(Shapes.Chance(seed, 6, 11) - 0.5) * tip
	)
	local lift = tall * plan.Flat * (0.5 - plan.Sink)
	local material = Skins.Make(wet or plan.Look)
	return Shapes.Part(`{kind}Rock`, shape, material, at * CFrame.new(0, lift, 0) * turn, parent, Vector3.new(wide, tall, deep))
end

-- A wall or a pillar as a sheet of points round `sides` and up `rows`. `reach` says how far out the rock
-- stands at a turn and a height, both 0 to 1.
local function Column(name: string, sides: number, rows: number, height: number, reach: (turn: number, up: number) -> (number, number)): Shapes.Shape
	local b = Shapes.New((sides + 1) * (rows + 4))
	for row = 0, rows do
		local up = (row / rows)
		for step = 0, sides do
			local turn = (step % sides) / sides
			local out, moss = reach(turn, up)
			local angle = turn * 2 * math.pi
			local way = Vector3.new(math.cos(angle), 0, math.sin(angle))
			local index = Shapes.Point(b, way * out + Vector3.yAxis * up * height, way, turn * sides, up * height)
			Shapes.Row(b, 0, moss, 0, 0, 0)
			if step == sides then
				Shapes.Weld(b, index, index - sides)
			end
		end
	end
	for row = 0, rows - 1 do
		for step = 0, sides - 1 do
			local a = row * (sides + 1) + step
			local c = a + sides + 1
			Shapes.Triangle(b, a, c, a + 1)
			Shapes.Triangle(b, a + 1, c, c + 1)
		end
	end
	-- The top: two rings in to a point, a little domed and rough.
	local last = rows * (sides + 1)
	for ring = 1, 2 do
		for step = 0, sides do
			local place = Shapes.Place(b, last + step % sides)
			local inside = Vector3.new(place.X, 0, place.Z) * (1 - ring / 3)
			local lift = height * 0.012 * ring + math.noise(inside.X * 0.7, ring, inside.Z * 0.7) * height * 0.03
			local index = Shapes.Point(b, inside + Vector3.yAxis * (height + lift), Vector3.yAxis, inside.X, inside.Z)
			Shapes.Row(b, 0, 0.35, 0, 0, 0)
			if step == sides then
				Shapes.Weld(b, index, index - sides)
			end
		end
		for step = 0, sides - 1 do
			local a = last + (ring - 1) * (sides + 1) + step
			local c = a + sides + 1
			Shapes.Triangle(b, a, c, a + 1)
			Shapes.Triangle(b, a + 1, c, c + 1)
		end
	end
	local middle = Shapes.Point(b, Vector3.yAxis * height * 1.03, Vector3.yAxis, 0, 0)
	Shapes.Row(b, 0, 0.35, 0, 0, 0)
	for step = 0, sides - 1 do
		Shapes.Triangle(b, last + 2 * (sides + 1) + step, middle, last + 2 * (sides + 1) + step + 1)
	end
	return Shapes.Finish(b, name, true)
end

-- How far the beds of a rock step out at a height in metres: hard beds stand proud, soft ones are eaten back.
local function Beds(metres: number, seed: number): number
	local bed = metres * 0.55 + math.noise(metres * 0.21, seed * 1.7, 0.5) * 1.6
	local index = math.floor(bed)
	local inside = bed - index
	local hard = Shapes.Chance(seed, index + 500, 3)
	return (hard - 0.5) * math.min(inside * 7, (1 - inside) * 5, 1)
end

-- One pillar, a metre across at the foot and `tall` metres high. Upright joints part it into blades that
-- break off at heights of their own, so it ends in steps and a spire. Cracks run through many beds at once,
-- and the beds are of every thickness and fade out on their way round.
local function Pillar(seed: number, tall: number): Shapes.Shape
	local key = `Pillar{seed}:{tall}`
	local found = made[key]
	if found then
		return found
	end
	local corners = 5 + seed % 3
	-- Where each blade ends. The highest goes on to the top.
	local ends: { number } = {}
	for face = 0, corners - 1 do
		ends[face] = 0.5 + 0.42 * Shapes.Chance(seed, face, 24)
	end
	ends[seed % corners] = 1.2
	local cracks: { Vector3 } = {}
	for index = 1, 5 do
		-- A turn, and the heights it runs between.
		local from = Shapes.Chance(seed, index, 26) * 0.6 - 0.1
		cracks[index] = Vector3.new((index + 0.7 * Shapes.Chance(seed, index, 25)) / 5, from, from + 0.35 + 0.4 * Shapes.Chance(seed, index, 27))
	end
	local shape = Column(key, 72, math.clamp(math.round(tall * 13), 36, 84), tall, function(turn: number, up: number): (number, number)
		local place = turn * corners + math.noise(up * tall * 0.5, seed * 2.3, 1.5) * 0.14 + 0.2
		local face = math.floor(place) % corners
		local across = (place - math.floor(place) - 0.5) * 2 * math.pi / corners
		local flat = math.cos(math.pi / corners) / math.cos(across)
		local angle = turn * 6.2831853
		local x, z = math.cos(angle), math.sin(angle)
		-- Blocks have fallen off each face, large and small ones by turns.
		local steps = up * tall * 1.5 + math.noise(up * tall * 0.9, seed, face * 3.1) * 1.3 + Shapes.Chance(seed, face, 22) * 2
		local block = math.floor(steps)
		local rise = math.min((steps - block) * 8, 1)
		local gone = 0.15 * (Shapes.Chance(seed * 7 + face, block, 23) * rise + Shapes.Chance(seed * 7 + face, block - 1, 23) * (1 - rise))
		-- Over its end a blade is gone, and the rock behind it goes on, narrower.
		local broken = math.clamp((up - ends[face] - 0.02 * math.noise(turn * 30, seed, 8.5)) * 26, 0, 1)
		local spire = math.clamp((up - 0.5) / 0.5, 0, 1)
		local set = 0.47 + 0.08 * Shapes.Chance(seed, face, 21) - gone - 0.08 * up - broken * (0.14 + 0.12 * Shapes.Chance(seed, face, 28)) - 0.13 * spire * spire
		local joint = math.clamp((math.abs(place % 1 - 0.5) - 0.42) * 13, 0, 1)
		local split = 0
		for _, crack in cracks do
			local aside = math.abs((turn - crack.X + 0.012 * math.noise(up * tall * 1.7, seed, crack.X * 9) + 0.5) % 1 - 0.5)
			local along = math.min((up - crack.Y) * 9, (crack.Z - up) * 9, 1)
			if along > 0 then
				split = math.max(split, along * math.clamp(1 - aside / 0.017, 0, 1))
			end
		end
		local proud = Beds(up * tall * 5 + math.noise(up * tall * 1.1, seed, 2.2) * 2.4, seed * 7) * math.clamp(0.5 + math.noise(x * 1.3 + seed, up * tall, z * 1.3) * 1.6, 0, 1)
		local rough = math.noise(x * 2.4 + seed, up * tall * 2.4, z * 2.4) * 0.07 + math.noise(x * 7 + seed, up * tall * 8, z * 7) * 0.028
		local ledge = math.max((1 - rise) * 0.75, if broken > 0 and broken < 1 then 1 else 0)
		return math.max(set * flat + proud * 0.026 + rough - joint * 0.06 - split * 0.075, 0.07), ledge - 0.25
	end)
	made[key] = shape
	return shape
end

-- A clump of pillars. `size` is metres across and height; `warm` is brown rock, without it grey.
function Rocks.Crag(seed: number, size: Vector3, at: CFrame, parent: Instance?, warm: boolean?): Model
	local model = Instance.new("Model")
	model.Name = "Crag"
	local tall = math.max(size.Y / math.max(math.min(size.X, size.Z) * 0.55, 0.1), 0.6)
	local material = Skins.Make({
		Skin = if warm then "CliffWarm" else "CliffGrey",
		Metres = math.clamp(size.Y * 0.16, 2, 7),
		Moss = 0.42,
		Patches = 0.7,
		Relief = 1.2,
	})
	local count = 10
	for index = 0, count - 1 do
		local out = if index == 0 then 0 else 0.2 + 0.2 * (index / count) + 0.05 * Shapes.Chance(seed, index, 31)
		local angle = index * 2.39996 + seed
		local up = if index == 0 then 1 else (1 - 0.6 * index / count) * (0.72 + 0.35 * Shapes.Chance(seed, index, 32))
		local wide = if index == 0 then 0.55 else 0.36 + 0.16 * Shapes.Chance(seed, index, 33)
		local shape = Pillar((seed + index) % VARIANTS + 1, math.clamp(math.round(tall), 1, 6))
		local high = shape.High.Y
		Shapes.Part(
			"Pillar",
			shape,
			material,
			at
				* CFrame.new(math.cos(angle) * out * size.X, -size.Y * 0.04, math.sin(angle) * out * size.Z)
				* CFrame.Angles((Shapes.Chance(seed, index, 34) - 0.5) * 0.1, Shapes.Chance(seed, index, 35) * 6.28, (Shapes.Chance(seed, index, 36) - 0.5) * 0.1),
			model,
			Vector3.new(wide * size.X, size.Y * up / high, wide * size.Z)
		)
	end
	model.Parent = parent :: Instance
	return model
end

-- A cliff along places on the ground, `height` metres high; its face looks to the left of the way they go.
function Rocks.Cliff(seed: number, places: { Vector3 }, height: number, at: CFrame, parent: Instance?, skin: string?): MeshPart
	local rows = math.clamp(math.round(height * 3), 16, 60)
	local lengths = { 0 }
	for index = 2, #places do
		lengths[index] = lengths[index - 1] + (places[index] - places[index - 1]).Magnitude
	end
	local whole = lengths[#places]
	local columns = math.clamp(math.round(whole * 2.2), 16, 150)
	local b = Shapes.New((rows + 6) * (columns + 1))
	local span = 1
	for column = 0, columns do
		local along = column / columns * whole
		while span < #places - 1 and lengths[span + 1] < along do
			span += 1
		end
		local way = (places[span + 1] - places[span]).Unit
		local foot = places[span] + way * (along - lengths[span])
		local out = Vector3.yAxis:Cross(way).Unit
		local buttress = along * 0.34 + math.noise(along * 0.13, seed, 0.3) * 1.4
		local block = math.floor(buttress)
		local inside = buttress - block
		local set = (Shapes.Chance(seed, block, 41) - 0.35) * 1.7 * math.min(inside * 6, (1 - inside) * 6, 1)
		local high = height * (0.8 + 0.2 * Shapes.Chance(seed, block, 42) + 0.12 * math.noise(along * 0.4, seed, 7.1))
		for row = 0, rows + 5 do
			local up = math.min(row / rows, 1)
			local back = math.max(row - rows, 0)
			local y = up * high
			local beds = Beds(y + along * 0.06, seed * 3 + block % 3)
			local rough = math.noise(along * 0.8, y * 0.7, seed) * 0.5 + math.noise(along * 2.3, y * 2.1, seed + 4) * 0.2
			local steps = y * 0.45 + Shapes.Chance(seed, block, 43) * 2
			local tread = math.floor(steps)
			local gone = Shapes.Chance(seed * 3 + block, tread, 44) * math.min((steps - tread) * 6, 1) + Shapes.Chance(seed * 3 + block, tread - 1, 44) * (1 - math.min((steps - tread) * 6, 1))
			local lean = -up * height * 0.13 - gone * 0.8
			local place = foot + out * (set + beds * 0.3 + rough + lean - back * back * 0.3) + Vector3.yAxis * (y + back * (0.12 + 0.3 * math.noise(along * 0.3, back, seed)))
			Shapes.Point(b, place, out, along, y)
			Shapes.Row(b, 0, if back > 0 then 0.5 else (1 - math.min((steps - tread) * 4, 1)) * 0.7 - 0.2, 0, 0, 0)
		end
	end
	for column = 0, columns - 1 do
		for row = 0, rows + 4 do
			local a = column * (rows + 6) + row
			local c = a + rows + 6
			Shapes.Triangle(b, a, a + 1, c)
			Shapes.Triangle(b, a + 1, c + 1, c)
		end
	end
	local shape = Shapes.Finish(b, `Cliff{seed}`, true)
	return Shapes.Part("Cliff", shape, Skins.Make({
		Skin = skin or "CliffWarm",
		Metres = math.clamp(height * 0.3, 2, 6),
		Moss = 0.42,
		Patches = 0.7,
		Relief = 1.2,
		Wet = if skin == "Cave" then 0.5 else nil,
	}), at, parent)
end

return Rocks
