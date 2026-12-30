--!strict
-- Blue morphos: butterflies wider than a hand, some together in the gaps between the trees. Above they are blue with
-- a black hem, below duller, so they flash as they fly. They keep low, where the eye looks down on the blue.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)

local c = Color3.new

-- The hem of the right pair of wings, {out, back}, for half a span of 1: the fore wing from its root to its tip, and the
-- round hind wing back to the body.
local HEM = {
	{ 0.00, -0.14 }, { 0.36, -0.42 }, { 0.80, -0.62 }, { 0.98, -0.55 }, { 0.93, -0.26 }, { 0.74, -0.01 },
	{ 0.80, 0.24 }, { 0.68, 0.52 }, { 0.42, 0.62 }, { 0.18, 0.48 }, { 0.00, 0.20 },
}
local MIDDLE = Vector3.new(0.40, 0, 0)
local WIDE, FLY = 0.12, 1.1
local ROOM = Vector3.new(2.0, 0.35, 2.0)
-- What the shader calls a point of a swarm, and the bytes of a point before and within its free rows: see `Body`.
local MOTE, STRIDE, FREE = 4, 96, 48

local Morpho: Kinds.Species = {
	Name = "Rain Forest Morpho",
	Rig = "Swarm",
	Way = "Hover",
	PerKm2 = 300,
	Count = { 1, 2 },
	Spread = 8,
	Roam = 20,
	Length = 3,
	Size = { 0.95, 1.15 },
	Speed = { 1, 2, 3 },
	Stride = { 1, 1, 1 },
	Shy = 0,
	Reach = 90,
	Slope = 35,
	Air = { Height = { 1.5, 2.2 }, Speed = 1, Beat = 1 },
	Coat = {
		Roughness = 0.4,
		Shag = 0,
		Paint = function(_p: Vector3, out: Vector3, part: string): Color3
			if part == "Hem" then
				return c(0.014, 0.014, 0.022)
			end
			return if out.Y > 0 then c(0.012, 0.23, 1.0) else c(0.07, 0.17, 0.55)
		end,
	},
	-- The kit's own motes are squares. These have the outline of a butterfly, and move by the same rows.
	Build = function(body: any, level: number)
		local rows: { [number]: { number } } = {}
		local random = Random.new(4711)
		for _ = 1, ({ 9, 7, 5 })[level] do
			local home = Vector3.new(random:NextNumber(-1, 1), random:NextNumber(-1, 1), random:NextNumber(-1, 1)) * ROOM
			local own, size = random:NextNumber(), WIDE * random:NextNumber(0.85, 1.15)
			local function point(at: Vector3, up: number, part: string): number
				local index = body.Point(home + at * size, Vector3.yAxis * up, part)
				rows[index] = { MOTE, own, at.X * size, home.X, home.Y, home.Z, FLY, 0 }
				return index
			end
			for side = -1, 1, 2 do
				for up = 1, -1, -2 do
					-- A blue leaf inside, and a black hem round it: far off the leaf is all there is.
					local middle = point(MIDDLE * Vector3.new(side, 0, 0), up, "Wing")
					local inner, outer: { number } = {}, {}
					local step = if level == 3 then 3 else 1
					for index = 1, #HEM, step do
						local edge = Vector3.new(HEM[index][1], 0, HEM[index][2])
						local within = if level == 1 then MIDDLE:Lerp(edge, 0.72) else edge
						local turn = Vector3.new(side, 1, 1)
						table.insert(inner, point(within * turn, up, "Wing"))
						if level == 1 then
							table.insert(outer, point(edge * turn, up, "Hem"))
						end
					end
					local function triangle(a: number, b: number, d: number)
						if side * up > 0 then
							body.Triangle(a, d, b)
						else
							body.Triangle(a, b, d)
						end
					end
					for index = 1, #inner do
						local next = index % #inner + 1
						triangle(middle, inner[index], inner[next])
						if level == 1 then
							triangle(inner[index], outer[index], outer[next])
							triangle(inner[index], outer[next], inner[next])
						end
					end
				end
			end
		end
		local finish = body.Finish
		body.Finish = function(): any
			local built = finish()
			for index, row in rows do
				for place, value in row do
					-- The fourth number is the point's distance from the mesh's zero, which the kit wrote.
					local at = if place > 3 then place else place - 1
					buffer.writef32(built.Points, index * STRIDE + FREE + at * 4, value)
				end
			end
			return built
		end
	end,
}

return Morpho
