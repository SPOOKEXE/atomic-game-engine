--!strict
--!optimize 2
-- The meshes of the road and the land beside it. Layers, each finer than the one below it:
--
-- - the strip follows the road, with columns where the road's cross-section bends, and reaches into the wood
-- - the land is an even grid over the corridor, and a coarser one where trees and haze hide the difference
-- - the apron is a coarse grid under both, for what a gap between the trees may show beyond the corridor
--
-- A layer dives under the finer one before that one ends, so there is no edge to stitch.
--
-- Vertices carry (metres along, metres aside, x and z of the way to the road's right) in Attribute0: the shaders paint from it.
-- For what the wet road mirrors, the strip's UV says how high the wood stands to the road's left and right, Attribute1 and 2
-- how far to the right the road lies at `Ground.Nodes` ahead and back, and Attribute3 how high the wood stands there: on the
-- left and right ahead, then back.

local Stands = require(script.Parent.Parent.RallyTrees.Stands)
local Path = require(script.Parent.Path)

local Ground = {}

-- `Pending` counts the parts whose geometry the engine has not taken yet, and `Threads` are what hands it over.
export type Stats = { Parts: number, Vertices: number, Triangles: number, Pending: number, Threads: { thread } }

local STRIDE = 48 -- position, normal, uv, attribute
local STRIP_STRIDE = 96 -- three more attributes
local RIM = Path.HalfWidth + Path.Shoulder

-- One side of the road's cross-section, metres from its middle. The middle is added once.
local COLUMNS = {
	1.65,
	3.3,
	4.95,
	6.6,
	Path.HalfWidth,
	Path.HalfWidth + 0.5,
	Path.HalfWidth + 1.05,
	RIM,
	RIM + 0.6,
	RIM + 1.2,
	RIM + 1.8,
	RIM + 2.4,
	RIM + 3.1,
	RIM + 4,
	RIM + 5.2,
	RIM + 6.8,
	RIM + 8.6,
	RIM + 10.6,
	RIM + 13,
	RIM + 16,
	RIM + 19.5,
	RIM + 23,
}
Ground.StripReach = COLUMNS[#COLUMNS]
local SKIRT = 0.9 -- how far the strip's last column goes under the land
local ROWS = 40 -- steps of the road in one part
Ground.PartLength = ROWS * Path.Spacing

local CELL = 5
local TILE = 32 -- cells to a side of one part of the land
local FINE = 110 -- metres aside where the land's cells get twice as wide
Ground.Reach = 260 -- metres of land to each side of the road
local DIVE = 1.6 -- how far the land goes under what is finer

local APRON_CELL = 60
local APRON_TILE = 14
local APRON_SPAN = 2100
local APRON_DIVE = 9

-- Metres ahead and back at which a place knows where the road has bent to. The mirrored ray is straight between two of them.
Ground.Nodes = { 22, 48, 90, 160 }
local FARTHEST = 1.5 -- metres aside for each metre ahead, at most: a road that turns back never comes so far ahead
local WOODS_AHEAD = 70

-- How high the wood seems from the road, as a share of a full wall of firs: a clearing's own far edge looks low.
local SEEMS: { [Stands.Stand]: number } = { Wall = 1, Pines = 0.85, Birches = 0.65, Plantation = 0.3, Clearing = 0.15 }
local WALLS: { [Stands.Stand]: boolean } = { Wall = true, Pines = true, Birches = true }
local STAND_ASIDE = Path.HalfWidth + 9
local NEAREST = 12 -- metres from the road's middle to the first trunks where it runs straight

-- How high the wood seems from the road at `along`, 0 to 1 for a wall of firs, on the left (`side` -1) or the right (1).
-- It is a mean over some way along the road, so that no puddle shows where one stand ends. Where the first trunks
-- stand back they look lower.
function Ground.WoodAt(along: number, side: number): number
	local sum = 0
	for step = -1, 1 do
		local at = (along + step * 12) % Path.Length
		local stand = Stands.At(at, side * STAND_ASIDE)
		sum += SEEMS[stand] * (if WALLS[stand] then NEAREST / math.max(Stands.Front(at, side), NEAREST) else 1)
	end
	return sum / 3
end

-- How far the asphalt's end wanders off its straight line, as a share of what the shader is drawn for. 0 is a clean edge.
Ground.Broken = 1

-- Metres from the road's middle at which the asphalt ends on the left (`side` -1) or the right (1): frost and wheels have
-- bitten pieces out of it. The road's shader reckons the same and lays crumbs of up to a quarter of a metre over it. The waves
-- go round the loop a whole number of times.
function Ground.TarEdge(along: number, side: number): number
	local turn, shift = along * 2 * math.pi / Path.Length, side * 1.7
	local wave = 0.42 * math.sin(311 * turn + shift)
		+ 0.33 * math.sin(803 * turn + 2.3 * shift + 1.1 * math.sin(97 * turn))
		+ 0.25 * math.sin(1987 * turn + 5.1 * shift + 1.3 * math.sin(311 * turn))
	local bite = math.max(0.5 + 0.62 * wave, 0)
	return Path.HalfWidth + Ground.Broken * (0.12 - 0.80 * bite * bite)
end

local function Smooth(low: number, high: number, value: number): number
	local share = math.clamp((value - low) / (high - low), 0, 1)
	return share * share * (3 - 2 * share)
end

-- Vertices of one part, written straight into a buffer.
type Patch = {
	Bytes: buffer,
	Stride: number,
	Count: number,
	Low: { number }, -- x, y and z
	High: { number },
}

local function NewPatch(most: number, stride: number): Patch
	return {
		Bytes = buffer.create(most * stride),
		Stride = stride,
		Count = 0,
		Low = { math.huge, math.huge, math.huge },
		High = { -math.huge, -math.huge, -math.huge },
	}
end

-- Plain numbers and not vectors: a third of a million places go through here.
local function Add(
	patch: Patch,
	x: number,
	y: number,
	z: number,
	normal: Vector3,
	along: number,
	aside: number,
	rightX: number,
	rightZ: number,
	u: number,
	v: number
)
	local bytes, at = patch.Bytes, patch.Count * patch.Stride
	buffer.writef32(bytes, at, x)
	buffer.writef32(bytes, at + 4, y)
	buffer.writef32(bytes, at + 8, z)
	buffer.writef32(bytes, at + 12, normal.X)
	buffer.writef32(bytes, at + 16, normal.Y)
	buffer.writef32(bytes, at + 20, normal.Z)
	buffer.writef32(bytes, at + 24, u)
	buffer.writef32(bytes, at + 28, v)
	buffer.writef32(bytes, at + 32, along)
	buffer.writef32(bytes, at + 36, aside)
	buffer.writef32(bytes, at + 40, rightX)
	buffer.writef32(bytes, at + 44, rightZ)
	patch.Count += 1
	local low, high = patch.Low, patch.High
	low[1], low[2], low[3] = math.min(low[1], x), math.min(low[2], y), math.min(low[3], z)
	high[1], high[2], high[3] = math.max(high[1], x), math.max(high[2], y), math.max(high[3], z)
end

local function Dress(parent: Instance, name: string, patch: Patch, mesh: EditableMesh, material: Material): MeshPart
	local part = Instance.new("MeshPart")
	part.Name = name
	part.Anchored = true
	part.CanCollide = false
	part.CastShadow = false
	part.Color = Color3.new(1, 1, 1)
	local low = Vector3.new(patch.Low[1], patch.Low[2], patch.Low[3])
	local high = Vector3.new(patch.High[1], patch.High[2], patch.High[3])
	part.Size = high - low
	part.Position = (high + low) / 2
	part.MeshId = mesh.ContentId
	part.MaterialInstance = material
	part.Parent = parent
	return part
end

-- `order` holds the corners of the triangles, 32 bits each. `made` is told the part once it stands.
local function Publish(
	parent: Instance,
	name: string,
	patch: Patch,
	order: buffer,
	material: Material,
	stats: Stats,
	made: ((part: MeshPart) -> ())?
)
	local stride = patch.Stride
	local bytes = buffer.create(patch.Count * stride)
	buffer.copy(bytes, 0, patch.Bytes, 0, patch.Count * stride)
	local mirrors = stride == STRIP_STRIDE

	stats.Parts += 1
	stats.Vertices += patch.Count
	stats.Triangles += buffer.len(order) // 12
	stats.Pending += 1

	-- The engine takes a mesh at the next tick and holds the caller until then, so each part waits by itself.
	local thread = task.spawn(function()
		local mesh = Instance.new("EditableMesh")
		mesh.Name = name .. "Mesh"
		assert(
			mesh:SetGeometryFromBuffer({
				VertexCount = patch.Count,
				IndexFormat = "u32",
				Stride = stride,
				Position = 0,
				Normal = 12,
				UV = 24,
				Attribute0 = 32,
				Attribute1 = if mirrors then 48 else nil,
				Attribute2 = if mirrors then 64 else nil,
				Attribute3 = if mirrors then 80 else nil,
			}, bytes, order),
			`{name}: the geometry was refused`
		)
		mesh.Parent = parent
		local part = Dress(parent, name, patch, mesh, material)
		if made ~= nil then
			made(part)
		end
		stats.Pending -= 1
	end)
	table.insert(stats.Threads, thread)
end

-- Lets the engine have a turn after every few pieces of work: it takes the meshes of the last ones, and what is left of the
-- surfaces is painted on the card meanwhile.
local pieces = 0
local function Breathe(every: number)
	pieces += 1
	if pieces % every == 0 then
		task.wait()
	end
end

-- The road, its shoulders, ditches and the first metres of the wood, in parts of `ROWS` steps. The table
-- fills with those parts, in their order along the road, as the engine takes them.
function Ground.Strip(parent: Instance, material: Material, stats: Stats): { [number]: MeshPart }
	local across: { number } = {}
	for index = #COLUMNS, 1, -1 do
		table.insert(across, -COLUMNS[index])
	end
	table.insert(across, 0)
	for _, aside in COLUMNS do
		table.insert(across, aside)
	end
	local columns = #across

	-- The whole loop first, so that a normal at a part's edge knows the ground past it.
	local places: { { Vector3 } } = {}
	for row = 1, Path.Count do
		local along = (row - 1) * Path.Spacing
		local line = table.create(columns, Vector3.zero)
		local middle = Path.Point(along, 0)
		local toRight = Path.Point(along, 1) - middle
		for column, aside in across do
			if math.abs(aside) <= RIM then
				line[column] = Path.Point(along, aside)
			else
				local x, z = middle.X + toRight.X * aside, middle.Z + toRight.Z * aside
				line[column] = Vector3.new(x, Path.HeightBy(x, z, along, aside), z)
			end
		end
		places[row] = line
		Breathe(400)
	end
	local function Turn(row: number): number
		return (row - 1) % Path.Count + 1
	end
	local function Line(row: number): { Vector3 }
		return places[Turn(row)]
	end

	-- How high the wood seems at every row, on the left and the right.
	local woods: { { number } } = { table.create(Path.Count, 0), table.create(Path.Count, 0) }
	for row = 1, Path.Count do
		woods[1][row], woods[2][row] = Ground.WoodAt((row - 1) * Path.Spacing, -1), Ground.WoodAt((row - 1) * Path.Spacing, 1)
	end
	local woodsAhead = WOODS_AHEAD // Path.Spacing

	-- Where the road lies at each node, metres to the right of the line on which it leaves row `row`. `way` is 1 ahead and
	-- -1 back. The answers go to `bends`, from `into` on.
	local middle = (columns + 1) // 2
	local bends = table.create(12, 0)
	local function Bend(row: number, way: number, into: number, rightX: number, rightZ: number)
		local here = Line(row)[middle]
		local aheadX, aheadZ = rightZ * way, -rightX * way
		local steps, before, aside = 0, 0, 0
		for index, node in Ground.Nodes do
			local most = FARTHEST * node
			local found: number? = nil
			while found == nil do
				local place = Line(row + way * (steps + 1))[middle]
				local offX, offZ = place.X - here.X, place.Z - here.Z
				local onward, across = offX * aheadX + offZ * aheadZ, offX * rightX + offZ * rightZ
				if onward >= node then
					found = math.clamp(aside + (across - aside) * (node - before) / (onward - before), -most, most)
				elseif onward < before then
					-- It turns back before it comes so far.
					found = if across > 0 then most else -most
				else
					steps += 1
					before, aside = onward, across
				end
			end
			bends[into + index - 1] = found :: number
		end
	end

	-- All parts but the last have the same triangles.
	local orders: { [number]: buffer } = {}
	local function Order(rows: number): buffer
		local known = orders[rows]
		if known ~= nil then
			return known
		end
		local order = buffer.create(rows * (columns - 1) * 24)
		local offset = 0
		for row = 0, rows - 1 do
			for column = 0, columns - 2 do
				local at = row * columns + column
				local beyond = at + columns
				buffer.writeu32(order, offset, at)
				buffer.writeu32(order, offset + 4, at + 1)
				buffer.writeu32(order, offset + 8, beyond)
				buffer.writeu32(order, offset + 12, at + 1)
				buffer.writeu32(order, offset + 16, beyond + 1)
				buffer.writeu32(order, offset + 20, beyond)
				offset += 24
			end
		end
		orders[rows] = order
		return order
	end

	local parts: { [number]: MeshPart } = {}
	for first = 1, Path.Count, ROWS do
		local last = math.min(first + ROWS, Path.Count + 1)
		local patch = NewPatch((last - first + 1) * columns, STRIP_STRIDE)
		for row = first, last do
			local line, before, after = Line(row), Line(row - 1), Line(row + 1)
			-- The last row of the loop lies on its first, but at the far end of the measure.
			local along = (row - 1) * Path.Spacing
			local toRight = Path.Point(along, 1) - Path.Point(along, 0)
			local woodLeft, woodRight = woods[1][Turn(row)], woods[2][Turn(row)]
			Bend(row, 1, 1, toRight.X, toRight.Z)
			Bend(row, -1, 5, toRight.X, toRight.Z)
			local ahead, back = Turn(row + woodsAhead), Turn(row - woodsAhead)
			bends[9], bends[10] = woods[1][ahead], woods[2][ahead]
			bends[11], bends[12] = woods[1][back], woods[2][back]
			for column, aside in across do
				local left = line[math.max(column - 1, 1)]
				local right = line[math.min(column + 1, columns)]
				local normal = (right - left):Cross(after[column] - before[column]).Unit
				local edge = column == 1 or column == columns
				local place = line[column]
				local y = place.Y - (if edge then SKIRT else 0)
				local more = patch.Count * STRIP_STRIDE + STRIDE
				Add(patch, place.X, y, place.Z, normal, along, aside, toRight.X, toRight.Z, woodLeft, woodRight)
				for index, number in bends do
					buffer.writef32(patch.Bytes, more + index * 4 - 4, number)
				end
			end
		end
		Publish(parent, `Road{first}`, patch, Order(last - first), material, stats, function(part)
			parts[first // ROWS + 1] = part
		end)
		Breathe(16)
	end
	return parts
end

-- An even grid of square cells, cut into parts, between two distances from the road. `sink` is how far a place lies under
-- its true height. Where the road is comes from a coarse lattice when it is far off, and heights are asked for only where
-- something is drawn: those two questions are nearly all the time this file takes.
local function Grid(
	parent: Instance,
	name: string,
	material: Material,
	stats: Stats,
	cell: number,
	tile: number,
	span: number,
	inner: number,
	outer: number,
	sink: (aside: number) -> number
)
	local width = cell * tile
	local tiles = math.ceil(span * 2 / width)
	-- One more row to each side than is drawn, for the slopes at the edge.
	local side = tile + 3
	local heights = table.create(side * side, 0)
	local asides = table.create(side * side, 0)
	-- Every fourth place of a part, from one before its first to past its last.
	local STEP = 4
	local coarseSide = math.ceil((side - 1) / STEP) + 1
	local coarse = table.create(coarseSide * coarseSide, 0)
	local coarseCell = cell * STEP
	for tileZ = 0, tiles - 1 do
		for tileX = 0, tiles - 1 do
			local cornerX, cornerZ = tileX * width - span, tileZ * width - span
			local _, middle = Path.Nearest(cornerX + width / 2, cornerZ + width / 2)
			if math.abs(middle) - width * 0.71 > outer then
				continue
			end
			for row = 0, coarseSide - 1 do
				for column = 0, coarseSide - 1 do
					local _, aside =
						Path.Nearest(cornerX + (column * STEP - 1) * cell, cornerZ + (row * STEP - 1) * cell)
					coarse[row * coarseSide + column + 1] = aside
				end
			end
			local at = 0
			for row = 0, side - 1 do
				local lowRow = math.min(row // STEP, coarseSide - 2)
				local down = row / STEP - lowRow
				for column = 0, side - 1 do
					at += 1
					local lowColumn = math.min(column // STEP, coarseSide - 2)
					local across = column / STEP - lowColumn
					local corner = lowRow * coarseSide + lowColumn + 1
					local a, b = coarse[corner], coarse[corner + 1]
					local c, d = coarse[corner + coarseSide], coarse[corner + coarseSide + 1]
					local aside = (a + (b - a) * across) * (1 - down) + (c + (d - c) * across) * down
					local x, z = cornerX + (column - 1) * cell, cornerZ + (row - 1) * cell
					local near = math.min(math.abs(a), math.abs(b), math.abs(c), math.abs(d))
					local along: number? = nil
					if near < inner + coarseCell then
						along, aside = Path.Nearest(x, z)
					end
					asides[at] = aside
					local off = math.abs(aside)
					local drawn = off > inner - 3 * cell and off < outer + 3 * cell
					heights[at] = if not drawn then 0 elseif along then Path.HeightBy(x, z, along, aside) else Path.Height(x, z)
				end
			end
			local numbers: { [number]: number } = {}
			local patch = NewPatch((tile + 1) * (tile + 1), STRIDE)
			local function Vertex(row: number, column: number): number
				local index = (row + 1) * side + column + 2
				local known = numbers[index]
				if known ~= nil then
					return known
				end
				local normal = Vector3.new(
					heights[index - 1] - heights[index + 1],
					2 * cell,
					heights[index - side] - heights[index + side]
				).Unit
				local y = heights[index] - sink(math.abs(asides[index]))
				Add(patch, cornerX + column * cell, y, cornerZ + row * cell, normal, 0, asides[index], 1, 0, 1, 1)
				numbers[index] = patch.Count - 1
				return patch.Count - 1
			end
			local order = buffer.create(tile * tile * 24)
			local written = 0
			for row = 0, tile - 1 do
				for column = 0, tile - 1 do
					local index = (row + 1) * side + column + 2
					local a, b = math.abs(asides[index]), math.abs(asides[index + 1])
					local c, d = math.abs(asides[index + side]), math.abs(asides[index + side + 1])
					if math.min(a, b, c, d) > outer or math.max(a, b, c, d) < inner then
						continue
					end
					local near, right = Vertex(row, column), Vertex(row, column + 1)
					local far, both = Vertex(row + 1, column), Vertex(row + 1, column + 1)
					for _, vertex in { near, far, right, right, far, both } do
						buffer.writeu32(order, written, vertex)
						written += 4
					end
				end
			end
			if written > 0 then
				local trimmed = buffer.create(written)
				buffer.copy(trimmed, 0, order, 0, written)
				Publish(parent, `{name}{tileX}x{tileZ}`, patch, trimmed, material, stats)
				Breathe(10)
			end
		end
	end
end

-- The wood's floor out to `Ground.Reach`, and the apron under it.
function Ground.Land(parent: Instance, material: Material, stats: Stats)
	local strip = Ground.StripReach
	Grid(parent, "Land", material, stats, CELL, TILE, 1600, strip - 7, FINE, function(aside)
		return DIVE * (1 - Smooth(strip - 6, strip - 1, aside))
	end)
	Grid(parent, "FarLand", material, stats, 2 * CELL, TILE, 1600, FINE - 20, Ground.Reach, function(aside)
		return DIVE * (1 - Smooth(FINE - 18, FINE - 2, aside))
	end)
	Grid(
		parent,
		"Apron",
		material,
		stats,
		APRON_CELL,
		APRON_TILE,
		APRON_SPAN,
		Ground.Reach - 90,
		math.huge,
		function(aside)
			return APRON_DIVE * (1 - Smooth(Ground.Reach - 60, Ground.Reach + 60, aside))
		end
	)
end

return Ground
