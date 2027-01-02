--!strict
--!native
--!optimize 2
-- Land: one mesh from a height function, a path cut in it, painted with four surfaces that say what grows
-- where, and a skirt that hangs from its edge so that no picture looks under it.

local Shapes = require(script.Parent.Shapes)
local Skins = require(script.Parent.Skins)

local Ground = {}

export type Path = {
	Points: { Vector2 },
	Width: number,
	Depth: number,
	-- Metres from the middle of the path, and metres along it.
	Distance: (x: number, z: number) -> (number, number),
}

export type Weights = (x: number, z: number, slope: number, fromPath: number) -> (number, number, number)

export type Plan = {
	-- Metres along X and Z, its middle at the frame.
	Size: Vector2,
	Height: (x: number, z: number) -> number,
	-- Metres between points. At most 200 points a side are made.
	Cell: number?,
	Path: Path?,
	-- Trunks that stand on it: X, metres of bare soil round it, Z. Litter lies there and little grows.
	Bare: { Vector3 }?,
	-- Four surfaces, and how much of the first three shows. The fourth takes the rest.
	Paint: { string }?,
	Weights: Weights?,
	-- How far the skirt hangs down.
	Skirt: number?,
	-- The height in the world where water stands on it, so the shore is wet.
	Waterline: number?,
	Wet: number?,
	Relief: number?,
	Name: string?,
}

export type Surface = {
	Part: MeshPart,
	Frame: CFrame,
	Size: Vector2,
	Paint: { string },
	Path: Path?,
	-- How bare the land is at a place, 0 to 1.
	Bare: ((x: number, z: number) -> number)?,
	-- The height and the normal at a place, in the surface's own space.
	At: (x: number, z: number) -> (number, Vector3),
	-- How much of each of the four surfaces shows there.
	Shown: (x: number, z: number) -> (number, number, number, number),
	-- The same place in the world, standing upright.
	Stand: (x: number, z: number) -> CFrame,
}

local function Smooth(low: number, high: number, x: number): number
	local t = math.clamp((x - low) / (high - low), 0, 1)
	return t * t * (3 - 2 * t)
end

-- Pieces of a path that share a box.
local RUN = 8

-- A path through places, X and Z in metres. `depth` is how far it is trodden into the land.
function Ground.Path(places: { Vector2 }, width: number, depth: number?): Path
	assert(#places >= 2, "a path needs two places")
	local points: { Vector2 } = {}
	local function place(index: number): Vector2
		return places[math.clamp(index, 1, #places)]
	end
	for index = 1, #places - 1 do
		local a, b, c, d = place(index - 1), place(index), place(index + 1), place(index + 2)
		local steps = math.clamp(math.ceil((c - b).Magnitude / 1.2), 2, 24)
		for step = 0, steps - 1 do
			local t = step / steps
			table.insert(points, (b * 2 + (c - a) * t + (a * 2 - b * 5 + c * 4 - d) * t * t + (b * 3 - a - c * 3 + d) * t * t * t) * 0.5)
		end
	end
	table.insert(points, places[#places])
	local lengths = { 0 }
	for index = 2, #points do
		lengths[index] = lengths[index - 1] + (points[index] - points[index - 1]).Magnitude
	end
	-- Numbers only, as `distance` is asked for every place that something may grow. Pieces come in runs with a box round
	-- each run: one that lies further off than the best piece so far is passed over whole.
	local pieces = #points - 1
	local startX, startZ = table.create(pieces, 0), table.create(pieces, 0)
	local wayX, wayZ, square = table.create(pieces, 0), table.create(pieces, 0), table.create(pieces, 0)
	for index = 1, pieces do
		local from, to = points[index], points[index + 1]
		startX[index], startZ[index] = from.X, from.Y
		wayX[index], wayZ[index] = to.X - from.X, to.Y - from.Y
		square[index] = wayX[index] ^ 2 + wayZ[index] ^ 2
	end
	local lowX, lowZ, highX, highZ = {}, {}, {}, {}
	for first = 1, pieces, RUN do
		local left, back, right, front = math.huge, math.huge, -math.huge, -math.huge
		for index = first, math.min(first + RUN, pieces + 1) do
			local at = points[index]
			left, back = math.min(left, at.X), math.min(back, at.Y)
			right, front = math.max(right, at.X), math.max(front, at.Y)
		end
		table.insert(lowX, left)
		table.insert(lowZ, back)
		table.insert(highX, right)
		table.insert(highZ, front)
	end
	local function distance(x: number, z: number): (number, number)
		local best, along = math.huge, 0
		for run = 1, #lowX do
			local offX = math.max(lowX[run] - x, x - highX[run], 0)
			local offZ = math.max(lowZ[run] - z, z - highZ[run], 0)
			-- A little less than the box is off, so that rounding cannot hide a piece.
			if (offX * offX + offZ * offZ) * 0.999 > best then
				continue
			end
			for index = (run - 1) * RUN + 1, math.min(run * RUN, pieces) do
				local wx, wz = wayX[index], wayZ[index]
				local px, pz = x - startX[index], z - startZ[index]
				local t = math.clamp((px * wx + pz * wz) / square[index], 0, 1)
				local dx, dz = px - wx * t, pz - wz * t
				local d = dx * dx + dz * dz
				if d < best then
					best, along = d, lengths[index] + (lengths[index + 1] - lengths[index]) * t
				end
			end
		end
		return math.sqrt(best), along
	end
	return { Points = points, Width = width, Depth = depth or 0.14, Distance = distance }
end

-- Wood floor: moss in broad drifts, litter between, turf where nothing shades it.
local function WoodWeights(x: number, z: number, slope: number, _fromPath: number): (number, number, number)
	local drift = math.noise(x * 0.16, 3.7, z * 0.16) + 0.45 * math.noise(x * 0.5, 9.1, z * 0.5)
	local moss = Smooth(-0.22, 0.2, drift) * (1 - 0.5 * slope)
	local soil = Smooth(-0.1, 0.34, math.noise(x * 0.23, 17.3, z * 0.23) - 0.25 * drift)
	return moss * (1 - soil * 0.75), soil, 0
end

function Ground.Ground(plan: Plan, at: CFrame, parent: Instance?): Surface
	local size = plan.Size
	local cell = math.max(plan.Cell or 0.3, math.max(size.X, size.Y) / 200)
	local columns, rows = math.ceil(size.X / cell), math.ceil(size.Y / cell)
	local wide, deep = size.X / columns, size.Y / rows
	local path = plan.Path
	local across = columns + 1
	local paint = plan.Paint or { "Moss", "Soil", "Path", "Turf" }
	local weigh = plan.Weights or WoodWeights
	-- How far each point is from the path. Only the points beside a piece of it are asked.
	local near = buffer.create(across * (rows + 1) * 4)
	for index = 0, across * (rows + 1) - 1 do
		buffer.writef32(near, index * 4, 1000)
	end
	if path then
		local reach = path.Width * 0.5 + 2.5
		for index = 1, #path.Points - 1 do
			local from, to = path.Points[index], path.Points[index + 1]
			local wx, wz = to.X - from.X, to.Y - from.Y
			local long = wx * wx + wz * wz
			local left = math.max(math.floor((math.min(from.X, to.X) - reach + size.X / 2) / wide), 0)
			local right = math.min(math.ceil((math.max(from.X, to.X) + reach + size.X / 2) / wide), columns)
			local back = math.max(math.floor((math.min(from.Y, to.Y) - reach + size.Y / 2) / deep), 0)
			local front = math.min(math.ceil((math.max(from.Y, to.Y) + reach + size.Y / 2) / deep), rows)
			for row = back, front do
				for column = left, right do
					local px = column * wide - size.X / 2 - from.X
					local pz = row * deep - size.Y / 2 - from.Y
					local t = math.clamp((px * wx + pz * wz) / long, 0, 1)
					local dx, dz = px - wx * t, pz - wz * t
					local offset = (row * across + column) * 4
					buffer.writef32(near, offset, math.min(buffer.readf32(near, offset), math.sqrt(dx * dx + dz * dz)))
				end
			end
		end
	end
	local trunks = plan.Bare
	local function bare(x: number, z: number): number
		local most = 0
		if trunks then
			for _, trunk in trunks do
				local dx, dz = x - trunk.X, z - trunk.Z
				if math.abs(dx) < trunk.Y * 1.3 and math.abs(dz) < trunk.Y * 1.3 then
					local from = math.sqrt(dx * dx + dz * dz) + trunk.Y * 0.35 * math.noise(x * 0.7, 21.5, z * 0.7)
					most = math.max(most, 1 - Smooth(trunk.Y * 0.55, trunk.Y, from))
				end
			end
		end
		return most
	end
	local heights = buffer.create(across * (rows + 1) * 4)
	local shares = buffer.create(across * (rows + 1) * 12)
	for row = 0, rows do
		local z = row * deep - size.Y / 2
		for column = 0, columns do
			local x = column * wide - size.X / 2
			local index = row * across + column
			local height = plan.Height(x, z)
			if path then
				local d = buffer.readf32(near, index * 4)
				if d < 1000 then
					local half = path.Width * 0.5
					height -= path.Depth * (1 - Smooth(half * 0.45, half * 1.25, d))
					height += path.Depth * 0.35 * Smooth(half * 0.9, half * 1.4, d) * (1 - Smooth(half * 1.4, half * 2.4, d))
				end
			end
			buffer.writef32(heights, index * 4, height)
		end
	end
	local function height(column: number, row: number): number
		return buffer.readf32(heights, (math.clamp(row, 0, rows) * across + math.clamp(column, 0, columns)) * 4)
	end
	local b = Shapes.New(across * (rows + 1) + 2 * (columns + rows) + 8)
	for row = 0, rows do
		local z = row * deep - size.Y / 2
		for column = 0, columns do
			local x = column * wide - size.X / 2
			local index = row * across + column
			local dx = (height(column + 1, row) - height(column - 1, row)) / (2 * wide)
			local dz = (height(column, row + 1) - height(column, row - 1)) / (2 * deep)
			local normal = Vector3.new(-dx, 1, -dz).Unit
			local fromPath = buffer.readf32(near, index * 4)
			local first: number, second: number, third: number = weigh(x, z, math.clamp((1 - normal.Y) * 4, 0, 1), fromPath)
			local litter = bare(x, z)
			first *= 1 - litter
			second = math.max(second, litter)
			if path and fromPath < 1000 then
				local half = path.Width * 0.5
				local trod = 1 - Smooth(half * 0.55, half * 1.3, fromPath + 0.35 * math.noise(x * 0.9, 5.5, z * 0.9) + 0.15 * math.noise(x * 3, 2.5, z * 3))
				first *= 1 - trod
				second *= 1 - trod
				third = math.max(third, trod)
			end
			local sum = math.max(first + second + third, 1)
			first /= sum
			second /= sum
			third /= sum
			buffer.writef32(shares, index * 12, first)
			buffer.writef32(shares, index * 12 + 4, second)
			buffer.writef32(shares, index * 12 + 8, third)
			local place = Vector3.new(x, height(column, row), z)
			Shapes.Point(b, place, normal, x, z)
			Shapes.Row(b, 0, first, second, third, 1)
			Shapes.Row(b, 1, place.X, place.Y, place.Z, 0)
		end
	end
	for row = 0, rows - 1 do
		for column = 0, columns - 1 do
			local a = row * across + column
			local c = a + across
			Shapes.Triangle(b, a, c, a + 1)
			Shapes.Triangle(b, a + 1, c, c + 1)
		end
	end
	-- The skirt, once round.
	local rim: { number } = {}
	for column = 0, columns - 1 do
		table.insert(rim, column)
	end
	for row = 0, rows - 1 do
		table.insert(rim, row * across + columns)
	end
	for column = columns, 1, -1 do
		table.insert(rim, rows * across + column)
	end
	for row = rows, 1, -1 do
		table.insert(rim, row * across)
	end
	local drop = plan.Skirt or 6
	local first = b.Count
	for _, index in rim do
		local place = Shapes.Place(b, index)
		local below = Vector3.new(place.X * (1 + 1 / size.X), place.Y - drop, place.Z * (1 + 1 / size.Y))
		Shapes.Point(b, below, Vector3.new(place.X, 0.01, place.Z).Unit, place.X, place.Z)
		Shapes.Row(b, 0, 0, 1, 0, 1)
		Shapes.Row(b, 1, below.X, below.Y, below.Z, 0)
	end
	for index = 0, #rim - 1 do
		local after = (index + 1) % #rim
		Shapes.Triangle(b, rim[index + 1], rim[after + 1], first + index)
		Shapes.Triangle(b, rim[after + 1], first + after, first + index)
	end
	local name = plan.Name or "Ground"
	local shape = Shapes.Finish(b, name)
	local part = Shapes.Part(name, shape, Skins.Make({
		Skin = paint[1],
		Metres = 1.5,
		Paint = paint,
		Waterline = plan.Waterline,
		Wet = plan.Wet,
		Relief = plan.Relief or 1.2,
		Patches = 0.6,
	}), at, parent)
	-- What stands on the land can be found with a ray.
	part.CanQuery = true
	part.CollisionShape = Enum.ShapeKind.Mesh
	part.CollisionGeometry = shape.Id

	local function cellOf(x: number, z: number): (number, number, number, number)
		local cx = math.clamp((x + size.X / 2) / wide, 0, columns - 0.0001)
		local cz = math.clamp((z + size.Y / 2) / deep, 0, rows - 0.0001)
		local column, row = math.floor(cx), math.floor(cz)
		return column, row, cx - column, cz - row
	end
	local function look(x: number, z: number): (number, Vector3)
		local column, row, s, t = cellOf(x, z)
		local a, c = height(column, row), height(column + 1, row)
		local d, e = height(column, row + 1), height(column + 1, row + 1)
		local dx = ((c - a) * (1 - t) + (e - d) * t) / wide
		local dz = ((d - a) * (1 - s) + (e - c) * s) / deep
		-- The two triangles of the cell meet from its far corner to its near one.
		local y = if s + t < 1 then a + (c - a) * s + (d - a) * t else e + (d - e) * (1 - s) + (c - e) * (1 - t)
		return y, Vector3.new(-dx, 1, -dz).Unit
	end
	local function shown(x: number, z: number): (number, number, number, number)
		local column, row, s, t = cellOf(x, z)
		local offset = ((row + math.round(t)) * across + column + math.round(s)) * 12
		local p, q, r = buffer.readf32(shares, offset), buffer.readf32(shares, offset + 4), buffer.readf32(shares, offset + 8)
		return p, q, r, 1 - p - q - r
	end
	return {
		Part = part,
		Frame = at,
		Size = size,
		Paint = paint,
		Path = path,
		Bare = if trunks then bare else nil,
		At = look,
		Shown = shown,
		Stand = function(x: number, z: number): CFrame
			return at * CFrame.new(x, (look(x, z)), z)
		end,
	}
end

return Ground
