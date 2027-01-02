--!strict
-- Blue dragonflies over the edge of the water, as long as a finger and a half, where the reeds end and the eye is.

local Kinds = require(script.Parent.Parent.PlanetLife.Kinds)

local c = Color3.new

-- Half a span of 1. Both pairs of wings, {out, back} round their edge from the root on, and the slim body, {back, half
-- its width}.
local FORE = { { 0.03, -0.10 }, { 0.34, -0.20 }, { 0.78, -0.24 }, { 1.00, -0.17 }, { 0.92, -0.07 }, { 0.45, -0.02 } }
local HIND = { { 0.03, 0.02 }, { 0.40, -0.01 }, { 0.80, 0.08 }, { 0.94, 0.17 }, { 0.72, 0.27 }, { 0.26, 0.24 } }
local TRUNK = { { -0.36, 0.030 }, { -0.29, 0.085 }, { -0.20, 0.050 }, { -0.08, 0.080 }, { 0.10, 0.055 }, { 0.32, 0.032 }, { 0.72, 0.030 }, { 1.02, 0.038 }, { 1.08, 0.012 } }
local HALF, FLY = 0.075, 1.0
local ROOM = Vector3.new(2.4, 0.45, 2.4)
-- What the shader calls a point of a swarm, and the bytes of a point before and within its free rows: see `Body`.
local MOTE, STRIDE, FREE = 4, 96, 48

local Dragonfly: Kinds.Species = {
	Name = "Wetland Dragonfly",
	Rig = "Swarm",
	Way = "Hover",
	PerKm2 = 150,
	Count = { 1, 3 },
	Spread = 9,
	Roam = 20,
	Length = 3,
	Size = { 0.95, 1.1 },
	Speed = { 1, 2, 3 },
	Stride = { 1, 1, 1 },
	Shy = 0,
	Reach = 70,
	Slope = 35,
	Shore = 1.6,
	Wade = 1.2,
	Air = { Height = { 1.5, 2.3 }, Speed = 1, Beat = 1 },
	Coat = {
		Roughness = 0.25,
		Shag = 0,
		Paint = function(p: Vector3, out: Vector3, part: string): Color3
			if part == "Wing" then
				return c(0.42, 0.50, 0.52)
			elseif part == "Mark" then
				return c(0.035, 0.030, 0.025)
			elseif part == "Head" then
				return c(0.06, 0.30, 0.10)
			end
			-- A green chest and a blue tail, darker below.
			return (if part == "Chest" then c(0.10, 0.34, 0.07) else c(0.015, 0.24, 0.85)):Lerp(c(0.02, 0.05, 0.08), if out.Y < 0 then 0.5 else 0.12 * math.abs(math.sin(p.Z * 90)))
		end,
	},
	-- The kit's own motes are squares. These have a body and two pairs of wings, and move by the same rows.
	Build = function(body: any, level: number)
		local rows: { [number]: { number } } = {}
		local random = Random.new(9173)
		for _ = 1, ({ 10, 8, 5 })[level] do
			local home = Vector3.new(random:NextNumber(-1, 1), random:NextNumber(-1, 1), random:NextNumber(-1, 1)) * ROOM
			local own, size = random:NextNumber(), HALF * random:NextNumber(0.85, 1.15)
			-- `beats` is how much of the wing's beat the point takes: the wings blur, the body hangs still.
			local function point(at: Vector3, normal: Vector3, part: string, beats: number): number
				local index = body.Point(home + at * size, normal, part)
				rows[index] = { MOTE, own, at.X * size * beats, home.X, home.Y, home.Z, FLY, 0 }
				return index
			end
			for side = -1, 1, 2 do
				for up = 1, -1, -2 do
					for _, wing in { FORE, HIND } do
						local edge: { number } = {}
						for index, at in wing do
							-- The dark mark near the tip that all dragonflies have.
							local tip = index == 4 and level == 1
							edge[index] = point(Vector3.new(side * at[1], 0, at[2]), Vector3.yAxis * up, if tip then "Mark" else "Wing", 0.45)
						end
						for index = 2, #edge - 1 do
							if side * up > 0 then
								body.Triangle(edge[1], edge[index + 1], edge[index])
							else
								body.Triangle(edge[1], edge[index], edge[index + 1])
							end
						end
					end
				end
			end
			-- The body is a slim roof above and one below.
			local step = if level == 1 then 1 else 2
			for up = 1, -1, -2 do
				local last: { number }? = nil
				for index = 1, #TRUNK, step do
					local z, wide = TRUNK[index][1], TRUNK[index][2]
					local part = if z < -0.24 then "Head" elseif z < 0.2 then "Chest" else "Body"
					local ring = {
						point(Vector3.new(-wide, 0, z), Vector3.new(-0.9, 0.4 * up, 0), part, 0),
						point(Vector3.new(0, wide * up, z), Vector3.yAxis * up, part, 0),
						point(Vector3.new(wide, 0, z), Vector3.new(0.9, 0.4 * up, 0), part, 0),
					}
					if last ~= nil then
						for cell = 1, 2 do
							local a, b, d, e = last[cell], last[cell + 1], ring[cell], ring[cell + 1]
							if up > 0 then
								body.Triangle(a, d, b)
								body.Triangle(b, d, e)
							else
								body.Triangle(a, b, d)
								body.Triangle(b, e, d)
							end
						end
					end
					last = ring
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

return Dragonfly
