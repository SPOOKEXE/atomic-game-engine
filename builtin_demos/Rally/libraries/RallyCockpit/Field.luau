--!strict
-- Turns round cones melted into each other into one smooth mesh, for what has no seams to hide between pieces: hands,
-- a body in its overall.
--
-- Only cells near the surface are looked at: blocks of eight cells a side are thrown out by their middle's distance,
-- and each block asks only the cones that can reach it. One vertex a cell ("surface nets") gives even quads.

local Builder = require(script.Parent.Builder)
local Pace = require(script.Parent.Parent.RallyShared.Pace)

local Field = {}

export type Cone = {
	From: Vector3,
	To: Vector3,
	Start: number, -- radius at `From`
	Finish: number, -- radius at `To`
	Joint: number, -- what it moves with
	Melt: number?, -- metres over which it runs into the others
	Free: number?, -- the vertex's free number near it
}
export type Options = {
	Cell: number,
	Melt: number,
	Bumps: ((at: Vector3) -> number)?, -- metres added outward
	Cut: ((at: Vector3) -> number)?, -- outside where positive
	Open: ((at: Vector3) -> number)?,
	Coordinates: ((at: Vector3) -> (number, number))?,
	WeightReach: number?, -- metres over which two joints share the skin
	Crease: number?, -- how far ahead of the skin its own folds are looked for
}

local BLOCK = 8
-- Microseconds that it takes to ask one cone how far a point is, for `Pace`.
local ASK = 0.22

function Field.Distance(cone: Cone, at: Vector3): number
	local along = cone.To - cone.From
	local share = math.clamp((at - cone.From):Dot(along) / math.max(along:Dot(along), 1e-9), 0, 1)
	return (at - cone.From - along * share).Magnitude - cone.Start - (cone.Finish - cone.Start) * share
end

function Field.Mesh(builder: Builder.Builder, cones: { Cone }, options: Options)
	local cell, melt = options.Cell, options.Melt
	local bumps, cut = options.Bumps, options.Cut
	local low, high = Vector3.one * math.huge, -Vector3.one * math.huge
	for _, cone in cones do
		local reach = Vector3.one * (math.max(cone.Start, cone.Finish) + melt + cell * 2)
		low = low:Min(cone.From - reach):Min(cone.To - reach)
		high = high:Max(cone.From + reach):Max(cone.To + reach)
	end
	local size = (high - low) / (cell * BLOCK)
	local blocksX, blocksY, blocksZ = math.ceil(size.X), math.ceil(size.Y), math.ceil(size.Z)
	local wide, tall = blocksX * BLOCK + 1, blocksY * BLOCK + 1

	-- Cones each block asks, with what every distance to them needs. Set before `Sample` is called.
	local near: { Cone } = {}
	local froms: { Vector3 }, alongs: { Vector3 }, starts: { number }, grows: { number }, softs: { number } = {}, {}, {}, {}, {}
	local asked = 0
	local function Sample(at: Vector3): number
		asked += #froms + 2
		local sum = math.huge
		for index, from in froms do
			local along = alongs[index]
			local way = at - from
			local share = math.clamp(way:Dot(along) / math.max(along:Dot(along), 1e-9), 0, 1)
			local distance = (way - along * share).Magnitude - starts[index] - grows[index] * share
			local soft = softs[index]
			local gap = soft - math.abs(sum - distance)
			sum = math.min(sum, distance)
			if gap > 0 then
				sum -= gap * gap / (4 * soft)
			end
		end
		if bumps ~= nil and sum < cell * 3 then
			sum -= bumps(at)
		end
		if cut ~= nil then
			sum = math.max(sum, cut(at))
		end
		return sum
	end

	local vertexOf: { [number]: number } = {}
	local values: { [number]: number } = {}
	local cells: { number } = {}
	local reach = cell * BLOCK * 0.8661 + cell
	local weightReach = options.WeightReach or 0.006
	local crease = options.Crease or 0.012
	local kept = builder.Skin

	for blockZ = 0, blocksZ - 1 do
		for blockY = 0, blocksY - 1 do
			for blockX = 0, blocksX - 1 do
				Pace.Spend((asked + #cones) * ASK)
				asked = 0
				local corner = Vector3.new(blockX, blockY, blockZ) * BLOCK
				local middle = low + (corner + Vector3.one * BLOCK / 2) * cell
				near = {}
				local least = math.huge
				for _, cone in cones do
					local distance = Field.Distance(cone, middle)
					least = math.min(least, distance)
					if distance < reach + (cone.Melt or melt) + 0.004 then
						table.insert(near, cone)
					end
				end
				table.clear(froms)
				table.clear(alongs)
				table.clear(starts)
				table.clear(grows)
				table.clear(softs)
				for index, cone in near do
					froms[index], alongs[index] = cone.From, cone.To - cone.From
					starts[index], grows[index], softs[index] = cone.Start, cone.Finish - cone.Start, cone.Melt or melt
				end
				if least > reach + melt or least < -reach - 0.004 and cut == nil then
					continue
				end
				-- The block's corners, shared by hash with its neighbours.
				for z = corner.Z, corner.Z + BLOCK do
					for y = corner.Y, corner.Y + BLOCK do
						local row = (z * tall + y) * wide
						for x = corner.X, corner.X + BLOCK do
							if values[row + x] == nil then
								values[row + x] = Sample(low + Vector3.new(x, y, z) * cell)
							end
						end
					end
				end
				for z = corner.Z, corner.Z + BLOCK - 1 do
					for y = corner.Y, corner.Y + BLOCK - 1 do
						for x = corner.X, corner.X + BLOCK - 1 do
							local key = (z * tall + y) * wide + x
							local inside = 0
							local sum, crossings = Vector3.zero, 0
							local corners = {
								values[key],
								values[key + 1],
								values[key + wide],
								values[key + wide + 1],
								values[key + wide * tall],
								values[key + wide * tall + 1],
								values[key + wide * tall + wide],
								values[key + wide * tall + wide + 1],
							}
							for _, value in corners do
								if value < 0 then
									inside += 1
								end
							end
							if inside == 0 or inside == 8 then
								continue
							end
							for index = 0, 7 do
								for axis = 0, 2 do
									local bit = bit32.lshift(1, axis)
									if bit32.band(index, bit) ~= 0 then
										continue
									end
									local a, b = corners[index + 1], corners[index + bit + 1]
									if (a < 0) == (b < 0) then
										continue
									end
									local share = a / (a - b)
									sum += Vector3.new(
										bit32.band(index, 1) + (if axis == 0 then share else 0),
										bit32.band(bit32.rshift(index, 1), 1) + (if axis == 1 then share else 0),
										bit32.band(bit32.rshift(index, 2), 1) + (if axis == 2 then share else 0)
									)
									crossings += 1
								end
							end
							local at = low + (Vector3.new(x, y, z) + sum / crossings) * cell
							local step = cell * 0.5
							local here = Sample(at)
							local slope = Vector3.new(
								Sample(at + Vector3.new(step, 0, 0)) - here,
								Sample(at + Vector3.new(0, step, 0)) - here,
								Sample(at + Vector3.new(0, 0, step)) - here
							)
							local normal = if slope.Magnitude > 1e-9 then slope.Unit else Vector3.yAxis
							at -= normal * here
							local weights: Builder.Weights = {}
							local closest, total = math.huge, 0
							for _, cone in near do
								local distance = Field.Distance(cone, at)
								if distance < closest then
									closest = distance
									builder.Free = cone.Free or 0
								end
							end
							for _, cone in near do
								-- It ends: skin that moves with one joint alone goes into a part that never bends.
								local share = (math.exp((closest - Field.Distance(cone, at)) / weightReach) - 0.3) / 0.7
								if share > 0 then
									weights[cone.Joint] = math.max(weights[cone.Joint] or 0, share)
								end
							end
							for _, share in weights do
								total += share
							end
							for joint, share in weights do
								weights[joint] = share / total
							end
							builder.Skin = function()
								return weights
							end
							local u, v = 0, 0
							if options.Coordinates ~= nil then
								u, v = options.Coordinates(at)
							end
							-- How far the shape itself lies away in front of the skin says how deep in a crease it is.
							local open = math.clamp(Sample(at + normal * crease) / crease, 0, 1)
							open = builder.Open * (0.25 + 0.75 * open)
							if options.Open ~= nil then
								open *= options.Open(at)
							end
							vertexOf[key] = builder:Vertex(at, normal, u, v, open)
							table.insert(cells, key)
						end
					end
				end
			end
		end
	end
	builder.Skin = kept

	-- A quad for every grid edge the surface crosses, among the four cells round it.
	local steps = { 1, wide, wide * tall }
	for _, key in cells do
		for axis = 1, 3 do
			local along, one, two = steps[axis], steps[axis % 3 + 1], steps[(axis + 1) % 3 + 1]
			local from, to = values[key], values[key + along]
			if (from < 0) == (to < 0) then
				continue
			end
			local a, b, c, d = vertexOf[key], vertexOf[key - one], vertexOf[key - one - two], vertexOf[key - two]
			if a == nil or b == nil or c == nil or d == nil then
				continue
			end
			if from < 0 then
				builder:Quad(a, b, c, d)
			else
				builder:Quad(a, d, c, b)
			end
		end
	end
end

return Field
