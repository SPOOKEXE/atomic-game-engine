--!strict
--!native
-- Geometry gathered by surface. Shapes write into a Batch, and Place turns each
-- surface's triangles into one MeshPart, so a hull costs a draw for each surface and
-- not one for each box.
--
-- Texture coordinates are in metres. Place divides them by the metres one picture of
-- the surface covers, so every shape has the same texels on a metre.
--
-- Each vertex carries four numbers for the worn shader: the piece's own random
-- number, how much of an edge it is (paint chips there), how sheltered it is (dirt
-- stays there), and a free one that is 0.

local Parts = require(script.Parent.Parts)
local Surfaces = require(script.Parent.Surfaces)

export type Bag = {
	Vertices: buffer,
	VertexCount: number,
	Indices: buffer,
	IndexCount: number,
}
export type Batch = {
	Bags: { [string]: Bag },
	-- Goes in front of everything written, so a shape can be built round its own origin.
	Frame: CFrame,
	-- The random number of the piece being written.
	Seed: number,
	-- 1 for near, 0.5 for a middle distance, 0.25 for far: sides and small parts go away.
	Detail: number,
	Random: Random,
	-- How many of its vertices `Parts.Breathe` was told of.
	Told: number,
}

local STRIDE = 48

local Mesh = {}

-- `detail` is 1, 0.5 or 0.25; `seed` picks the random numbers of the pieces.
function Mesh.Batch(detail: number?, seed: number?): Batch
	return {
		Bags = {},
		Frame = CFrame.identity,
		Seed = 0.5,
		Detail = detail or 1,
		Random = Random.new(seed or 1),
		Told = 0,
	}
end

-- The bag of one surface, made on first use.
function Mesh.Bag(batch: Batch, surface: string): Bag
	local bag = batch.Bags[surface]
	if bag == nil then
		bag = {
			Vertices = buffer.create(STRIDE * 1024),
			VertexCount = 0,
			Indices = buffer.create(4 * 4096),
			IndexCount = 0,
		}
		batch.Bags[surface] = bag
	end
	return bag
end

-- A new piece: it gets its own tone and stains.
function Mesh.Piece(batch: Batch)
	local written = 0
	for _, bag in batch.Bags do
		written += bag.VertexCount
	end
	Parts.Breathe(math.max(written - batch.Told, 0))
	batch.Told = written
	batch.Seed = batch.Random:NextNumber()
end

local function Grown(old: buffer): buffer
	local new = buffer.create(buffer.len(old) * 2)
	buffer.copy(new, 0, old)
	return new
end

-- One vertex, already in the batch's space; answers its index.
function Mesh.Vertex(bag: Bag, at: Vector3, normal: Vector3, u: number, v: number, seed: number, edge: number, shelter: number): number
	local index = bag.VertexCount
	local offset = index * STRIDE
	if offset + STRIDE > buffer.len(bag.Vertices) then
		bag.Vertices = Grown(bag.Vertices)
	end
	local b = bag.Vertices
	buffer.writef32(b, offset, at.X)
	buffer.writef32(b, offset + 4, at.Y)
	buffer.writef32(b, offset + 8, at.Z)
	buffer.writef32(b, offset + 12, normal.X)
	buffer.writef32(b, offset + 16, normal.Y)
	buffer.writef32(b, offset + 20, normal.Z)
	buffer.writef32(b, offset + 24, u)
	buffer.writef32(b, offset + 28, v)
	buffer.writef32(b, offset + 32, seed)
	buffer.writef32(b, offset + 36, edge)
	buffer.writef32(b, offset + 40, shelter)
	bag.VertexCount = index + 1
	return index
end

-- A triangle, its corners turning left seen from outside.
function Mesh.Triangle(bag: Bag, a: number, b: number, c: number)
	local offset = bag.IndexCount * 4
	if offset + 12 > buffer.len(bag.Indices) then
		bag.Indices = Grown(bag.Indices)
	end
	buffer.writeu32(bag.Indices, offset, a)
	buffer.writeu32(bag.Indices, offset + 4, b)
	buffer.writeu32(bag.Indices, offset + 8, c)
	bag.IndexCount += 3
end

function Mesh.Quad(bag: Bag, a: number, b: number, c: number, d: number)
	Mesh.Triangle(bag, a, b, c)
	Mesh.Triangle(bag, a, c, d)
end

export type PlaceOptions = {
	-- Shadows cost one more draw for each surface; false for small things.
	Shadow: boolean?,
	-- Metres past which the parts are not drawn.
	Hide: number?,
	Name: string?,
	-- Gives a part its look in place of the kit's surface, which is then not painted for it.
	Dress: ((part: MeshPart, surface: string) -> ())?,
}

type Made = { [string]: MeshPart }

-- Empties the batch into one job for each surface, for Together to run, and says in `points` what
-- each is worth. The parts appear in the answered table as their jobs end.
local function JobsOf(batch: Batch, parent: Instance, origin: CFrame?, options: PlaceOptions?, jobs: { () -> () }, points: { number }): Made
	local at = origin or CFrame.identity
	local choice: PlaceOptions = options or {}
	local made: Made = {}
	-- The batch is empty from here on, so other threads may fill it again meanwhile.
	local bags = batch.Bags
	batch.Bags = {}
	batch.Told = 0
	for surface, bag in bags do
		if bag.IndexCount == 0 then
			continue
		end
		Parts.Breathe(bag.VertexCount)
		local size = bag.VertexCount * STRIDE
		local vertices = bag.Vertices
		local across = 1 / Surfaces.Span(surface)
		local lowX, lowY, lowZ = math.huge, math.huge, math.huge
		local highX, highY, highZ = -math.huge, -math.huge, -math.huge
		for offset = 0, size - 1, STRIDE do
			local x, y, z = buffer.readf32(vertices, offset), buffer.readf32(vertices, offset + 4), buffer.readf32(vertices, offset + 8)
			lowX, lowY, lowZ = math.min(lowX, x), math.min(lowY, y), math.min(lowZ, z)
			highX, highY, highZ = math.max(highX, x), math.max(highY, y), math.max(highZ, z)
			buffer.writef32(vertices, offset + 24, buffer.readf32(vertices, offset + 24) * across)
			buffer.writef32(vertices, offset + 28, buffer.readf32(vertices, offset + 28) * across)
		end
		local low, high = Vector3.new(lowX, lowY, lowZ), Vector3.new(highX, highY, highZ)
		local exact = buffer.create(size)
		buffer.copy(exact, 0, vertices, 0, size)
		local order = buffer.create(bag.IndexCount * 4)
		buffer.copy(order, 0, bag.Indices, 0, bag.IndexCount * 4)

		-- The engine checks and sends each vertex too, in the tick it is handed over.
		table.insert(points, bag.VertexCount // 2)
		table.insert(jobs, function()
			local mesh = Instance.new("EditableMesh")
			mesh.Name = surface
			assert(
				mesh:SetGeometryFromBuffer(
					{
						VertexCount = bag.VertexCount,
						IndexFormat = "u32",
						Stride = STRIDE,
						Position = 0,
						Normal = 12,
						UV = 24,
						Attribute0 = 32,
					},
					exact,
					order
				),
				`{surface}: the geometry was refused`
			)
			local part = Instance.new("MeshPart")
			part.Name = if choice.Name ~= nil then `{choice.Name} {surface}` else surface
			part.Anchored = true
			part.CanCollide = false
			part.CanQuery = false
			part.CanTouch = false
			part.CastShadow = choice.Shadow ~= false
			part.MeshId = mesh.ContentId
			-- A flat mesh still needs some size on its thin side.
			part.Size = (high - low):Max(Vector3.one * 1e-4)
			part.CFrame = at * CFrame.new((high + low) * 0.5)
			if choice.Hide ~= nil then
				part.LODHideDistance = choice.Hide
			end
			mesh.Parent = part
			if choice.Dress ~= nil then
				choice.Dress(part, surface)
			else
				Surfaces.Wear(part, surface)
			end
			part.Parent = parent
			made[surface] = part
		end)
	end
	return made
end

-- Makes the parts, one for each surface, and empties the batch. Batch space becomes
-- `origin`. Answers the parts by surface name. It waits some two ticks, once for the whole
-- batch; several threads may call it at the same time.
function Mesh.Place(batch: Batch, parent: Instance, origin: CFrame?, options: PlaceOptions?): { [string]: MeshPart }
	local jobs: { () -> () }, points: { number } = {}, {}
	local made = JobsOf(batch, parent, origin, options, jobs, points)
	Parts.Together(jobs, nil, points)
	return made
end

export type Placing = {
	Batch: Batch,
	Parent: Instance,
	Origin: CFrame?,
	Options: PlaceOptions?,
}

-- Places many batches and waits once for all: what a set should do with everything it has
-- built. Answers the parts of each in the same order.
function Mesh.PlaceAll(list: { Placing }): { { [string]: MeshPart } }
	local jobs: { () -> () }, points: { number } = {}, {}
	local answers: { Made } = {}
	for index, item in list do
		answers[index] = JobsOf(item.Batch, item.Parent, item.Origin, item.Options, jobs, points)
	end
	Parts.Together(jobs, nil, points)
	return answers
end

-- How many triangles the batch holds now, over all surfaces.
function Mesh.Triangles(batch: Batch): number
	local total = 0
	for _, bag in batch.Bags do
		total += bag.IndexCount // 3
	end
	return total
end

return Mesh
