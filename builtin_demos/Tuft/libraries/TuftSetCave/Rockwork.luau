--!strict
-- The cave's own stone: a shell seen from inside, flat slabs to hop on, and roots that hang from a roof.

local Nature = require(script.Parent.Parent.TuftNature)
local Shapes = require(script.Parent.Parent.TuftNature.Shapes)

local Rockwork = {}

local Chance = Shapes.Chance
local TAU = 2 * math.pi

-- One station along a cave: the middle of its floor, half its width and its height.
export type Station = { At: Vector3, Half: number, High: number }

-- A step from one value to the next that is over in a fifth of the way: the joint between two blocks of rock.
local function blocks(seed: number, along: number, up: number): number
	local first, second = math.floor(along), math.floor(up)
	local a, b = along - first, up - second
	local edge = math.min(a * 6, (1 - a) * 6, b * 4, (1 - b) * 4, 1)
	return (Chance(seed, first * 37 + second * 5 + 4000, 3) - 0.42) * edge
end

export type Shell = {
	Part: MeshPart,
	-- The place on the left (-1) or right (1) wall that is nearest to a height and a Z, and the way out of the rock there.
	Wall: (side: number, y: number, z: number) -> (Vector3, Vector3),
}

-- A cave along its stations, open at both ends and below. `rough` is how far, in metres, blocks stand out.
function Rockwork.Shell(name: string, seed: number, stations: { Station }, rings: number, rough: number, at: CFrame, parent: Instance, material: Material): Shell
	local SIDES = 60
	local b = Shapes.New((rings + 1) * (SIDES + 1))
	local along = 0
	local last: Vector3? = nil
	for ring = 0, rings do
		local place = ring / rings * (#stations - 1)
		local index = math.min(math.floor(place), #stations - 2)
		local t = place - index
		local soft = t * t * (3 - 2 * t)
		local from, to = stations[index + 1], stations[index + 2]
		local middle = from.At:Lerp(to.At, t)
		local half, high = from.Half + (to.Half - from.Half) * soft, from.High + (to.High - from.High) * soft
		along += if last then (middle - last).Magnitude else 0
		last = middle
		for side = 0, SIDES do
			local turn = -0.1 + 1.2 * side / SIDES
			local angle = turn * math.pi
			local x, y = math.cos(angle), math.sin(angle)
			-- Walls stand upright and the roof is flat, more a hall than a pipe.
			local square = 1 / math.max(math.abs(x) ^ 3.2 + math.abs(y) ^ 3.2, 1e-3) ^ (1 / 3.2)
			local out = Vector3.new(x * half * square, y * high * square, 0)
			local round = turn * (half + high) * 1.5
			local bed = round * 0.42 + along * 0.05 + math.noise(along * 0.3, seed, round * 0.1)
			local stand = blocks(seed, along * 0.33 + math.noise(round * 0.12, seed, 1.5) * 1.1, bed) * 1.5
				+ blocks(seed + 9, along * 0.95 + math.floor(bed) * 0.37, bed * 2.6) * 0.42
				+ math.noise(along * 0.45, round * 0.4, seed) * 0.8
				+ math.noise(along * 1.5, round * 1.3, seed + 5) * 0.3
			local away = Vector3.new(x, y, 0)
			local point = middle + out - away * stand * rough + Vector3.new(0, 0, math.noise(round * 0.5, along * 0.5, seed + 2) * rough * 0.5)
			Shapes.Point(b, point, -away, along, round)
			Shapes.Row(b, 0, 0.12 * math.noise(along * 0.3, round * 0.3, seed + 7) - 0.1, 0, 0, 0)
		end
	end
	for ring = 0, rings - 1 do
		for side = 0, SIDES - 1 do
			local a = ring * (SIDES + 1) + side
			local c = a + SIDES + 1
			Shapes.Triangle(b, a, a + 1, c)
			Shapes.Triangle(b, a + 1, c + 1, c)
		end
	end
	return {
		Part = Shapes.Part(name, Shapes.Finish(b, name, true), material, at, parent),
		Wall = function(side, y, z)
			local best, found = math.huge, 0
			for ring = 1, rings - 1 do
				for step = 2, SIDES // 2 - 8 do
					local index = ring * (SIDES + 1) + (if side > 0 then step else SIDES - step)
					local place = Shapes.Place(b, index)
					local away = (place.Y - y) ^ 2 + (place.Z - z) ^ 2
					if away < best then
						best, found = away, index
					end
				end
			end
			local across = Shapes.Place(b, found + 1) - Shapes.Place(b, found - 1)
			local along_ = Shapes.Place(b, found + SIDES + 1) - Shapes.Place(b, found - SIDES - 1)
			return Shapes.Place(b, found), across:Cross(along_).Unit
		end,
	}
end

-- A wall across a cave with a ragged way out in it, `thick` metres deep, so that one sees into the rock at its rim. The
-- opening stands on `at` and is `half` metres wide to each side and `high`; the wall goes on for five metres around it.
function Rockwork.Gate(name: string, seed: number, at: Vector3, half: number, high: number, thick: number, origin: CFrame, parent: Instance, material: Material): MeshPart
	local SIDES = 110
	-- From the wall's outer edge in to the rim and through the rock: metres out from the opening, and along Z.
	local profile = {
		{ 5, 1.1 }, { 3.4, 0.9 }, { 2.2, 0.75 }, { 1.4, 0.5 }, { 0.8, 0.35 }, { 0.36, 0.1 }, { 0.08, -0.2 }, { 0, -0.6 },
		{ 0.05, -1 }, { 0.16, -thick * 0.75 }, { 0.4, -thick },
	}
	local b = Shapes.New(#profile * (SIDES + 1))
	for row, one in profile do
		for side = 0, SIDES do
			local turn = -0.12 + 1.24 * side / SIDES
			local angle = turn * math.pi
			local x, y = math.cos(angle), math.sin(angle)
			local square = 1 / math.max(math.abs(x) ^ 4 + math.abs(y) ^ 4, 1e-3) ^ (1 / 4)
			-- The rim itself: long broken edges, not teeth. The same all the way through, so the rock has a depth.
			local rim = blocks(seed, turn * 7 + 0.4, 0.5) * 0.9 + 0.3 * math.noise(turn * 5, seed, 0.5) + 0.12 * math.noise(turn * 17, seed, 3.5)
			local stand = blocks(seed + 5, turn * 9, row * 0.55) * 0.5 + 0.35 * math.noise(turn * 9, row * 0.6, seed) + 0.12 * math.noise(turn * 26, row * 1.3, seed)
			local out = one[1] + rim + stand * math.min(0.3 + one[1] * 0.5, 1)
			local place = at + Vector3.new(x * (half * square + out), y * (high * square + out), one[2] + stand * 0.9)
			Shapes.Point(b, place, Vector3.zAxis, turn * 12, one[1])
			Shapes.Row(b, 0, 0, 0, 0, 0)
		end
	end
	for row = 0, #profile - 2 do
		for side = 0, SIDES - 1 do
			local a = row * (SIDES + 1) + side
			local c = a + SIDES + 1
			Shapes.Triangle(b, a, a + 1, c)
			Shapes.Triangle(b, a + 1, c + 1, c)
		end
	end
	return Shapes.Part(name, Shapes.Finish(b, name, true), material, origin, parent)
end

export type Slab = {
	Part: MeshPart,
	-- Height of its top over a place, in the space of `at`'s parent.
	Top: (x: number, z: number) -> number,
}

-- A flat rock whose top is at `at`, `wide` and `deep` metres to its rim, that stands `tall` metres down and is eaten
-- away below: by `under` of its width, or a third. Its top is wavy, and `Top` knows how.
function Rockwork.Slab(name: string, seed: number, at: Vector3, wide: number, deep: number, tall: number, origin: CFrame, parent: Instance, material: Material, under: number?): Slab
	local SIDES, ROWS = 56, 15
	local eaten = under or 0.3
	local TOPS = { 0, 0.18, 0.36, 0.54, 0.7, 0.84, 0.94, 1 }
	local function rim(angle: number): number
		local x, z = math.cos(angle), math.sin(angle)
		-- Seven straight edges, not all as long.
		local corner = angle / TAU * 7 + seed + 0.35 * math.sin(angle * 2 + seed)
		local face = math.abs(corner % 1 - 0.5) * 2
		return 0.9 + 0.13 * math.noise(x * 1.3 + seed, z * 1.3, 0.5) * 2 + 0.15 * face * face - 0.05 + 0.05 * math.noise(x * 5, z * 5, seed)
	end
	local function top(x: number, z: number, out: number): number
		return 0.2 * math.noise(x * 0.42, seed * 1.3, z * 0.42) + 0.07 * math.noise(x * 1.3, seed * 2.1, z * 1.3) - 0.16 * out ^ 7
	end
	local b = Shapes.New((SIDES + 1) * (#TOPS + ROWS))
	local function ring(place: (angle: number, turn: number) -> Vector3, moss: number)
		for step = 0, SIDES do
			local turn = step % SIDES / SIDES
			local angle = turn * TAU
			local index = Shapes.Point(b, place(angle, turn), Vector3.yAxis, turn, 0)
			Shapes.Row(b, 0, moss, 0, 0, 0)
			if step == SIDES then
				Shapes.Weld(b, index, index - SIDES)
			end
		end
	end
	for _, out in TOPS do
		ring(function(angle)
			local reach = rim(angle) * out
			local x, z = math.cos(angle) * reach * wide, math.sin(angle) * reach * deep
			return Vector3.new(x, top(x, z, out), z)
		end, if out > 0.8 then 0.1 else 0)
	end
	for row = 1, ROWS do
		local down = row / ROWS
		ring(function(angle, turn)
			local bed = down * tall * 1.5 + math.noise(turn * 4, seed, 3.5) * 0.7
			local inside = bed % 1
			local hard = (Chance(seed, math.floor(bed) + 90, 5) - 0.4) * math.min(inside * 7, (1 - inside) * 5, 1)
			local block = (Chance(seed, math.floor(turn * 11 + math.floor(bed) * 0.4) + 300, 6) - 0.5) * 0.1
			local reach = rim(angle) * (1 - eaten * down ^ 0.8 + 0.1 * hard + block * math.min(down * 5, 1))
			local x, z = math.cos(angle), math.sin(angle)
			return Vector3.new(x * reach * wide, top(x * wide * 0.9, z * deep * 0.9, 1) - down * tall, z * reach * deep)
		end, -0.35)
	end
	for row = 0, #TOPS + ROWS - 2 do
		for step = 0, SIDES - 1 do
			local a = row * (SIDES + 1) + step
			local c = a + SIDES + 1
			Shapes.Triangle(b, a, a + 1, c)
			Shapes.Triangle(b, a + 1, c + 1, c)
		end
	end
	local part = Shapes.Part(name, Shapes.Finish(b, name, true), material, origin * CFrame.new(at), parent)
	return {
		Part = part,
		Top = function(x, z)
			local dx, dz = x - at.X, z - at.Z
			local angle = math.atan2(dz / deep, dx / wide)
			local out = math.sqrt((dx / wide) ^ 2 + (dz / deep) ^ 2) / rim(angle % TAU)
			return at.Y + top(dx, dz, math.min(out, 1))
		end,
	}
end

export type Root = { From: Vector3, Long: number, Thick: number }

-- Roots that hang down, all in one mesh, each with a few thin ones of its own. `tint` is the colour laid over the bark.
function Rockwork.Roots(name: string, seed: number, roots: { Root }, at: CFrame, parent: Instance, tint: Color3?)
	local b = Shapes.New(#roots * 240)
	for index, root in roots do
		local round = Chance(seed, index, 1) * TAU
		local lean = Vector3.new(math.cos(round), 0, math.sin(round)) * root.Long * 0.16
		local function place(t: number): Vector3
			return root.From - Vector3.yAxis * root.Long * t + lean * t * t
				+ Vector3.new(math.noise(t * 3.5, index, seed), 0, math.noise(t * 3.5, index + 40, seed)) * root.Long * 0.14 * math.min(t * 3, 1)
		end
		local knots: { Shapes.Knot } = {}
		for step = 0, 9 do
			local t = step / 9
			knots[step + 1] = { At = place(t), Radius = root.Thick * (1 - t) ^ 0.7 + 0.004 }
		end
		Shapes.Tube(b, knots, { Sides = 6 })
		for twig = 1, 3 do
			local t = 0.25 + 0.55 * Chance(seed, index * 9 + twig, 2)
			local from = place(t)
			local own = Chance(seed, index * 9 + twig, 3) * TAU
			local out = Vector3.new(math.cos(own), 0, math.sin(own)) * root.Long * 0.16
			local long = root.Long * (0.2 + 0.25 * Chance(seed, index * 9 + twig, 4))
			Shapes.Tube(b, {
				{ At = from, Radius = root.Thick * 0.32 + 0.002 },
				{ At = from + out * 0.7 - Vector3.yAxis * long * 0.4, Radius = root.Thick * 0.2 + 0.002 },
				{ At = from + out - Vector3.yAxis * long, Radius = 0.003 },
			}, { Sides = 4 })
		end
	end
	Shapes.Part(name, Shapes.Finish(b, name, true), Nature.Material("BarkOak", { Tint = tint or Color3.new(0.6, 0.55, 0.5), Metres = 0.5 }), at, parent)
end

return Rockwork
