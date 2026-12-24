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

local Surfaces = require(script.Parent.Surfaces)

export type Bag = {
	Vertices: buffer,
	VertexCount: number,
	Indices: buffer,
	IndexCount: number,
	Low: Vector3,
	High: Vector3,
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
			Low = Vector3.one * math.huge,
			High = Vector3.one * -math.huge,
		}
		batch.Bags[surface] = bag
	end
	return bag
end

-- A new piece: it gets its own tone and stains.
function Mesh.Piece(batch: Batch)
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
	bag.Low = bag.Low:Min(at)
	bag.High = bag.High:Max(at)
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
}

type Pending = {
	Parts: { [string]: MeshPart },
	-- Meshes the engine has not answered for yet.
	Open: number,
	Fault: string?,
}

-- The engine takes a mesh over in a later tick, whatever its size. So every mesh is handed
-- over at once and Finish waits for all of them together; one after another, a set of two
-- hundred meshes stood still for seven seconds.
local function Begin(batch: Batch, parent: Instance, origin: CFrame?, options: PlaceOptions?): Pending
	local at = origin or CFrame.identity
	local choice: PlaceOptions = options or {}
	local pending: Pending = { Parts = {}, Open = 0 }
	-- The batch is empty from here on, so other threads may fill it again meanwhile.
	local bags = batch.Bags
	batch.Bags = {}
	for surface, bag in bags do
		if bag.IndexCount == 0 then
			continue
		end
		local size = bag.VertexCount * STRIDE
		local vertices = bag.Vertices
		local across = 1 / Surfaces.Span(surface)
		for offset = 24, size - 1, STRIDE do
			buffer.writef32(vertices, offset, buffer.readf32(vertices, offset) * across)
			buffer.writef32(vertices, offset + 4, buffer.readf32(vertices, offset + 4) * across)
		end
		local exact = buffer.create(size)
		buffer.copy(exact, 0, vertices, 0, size)
		local order = buffer.create(bag.IndexCount * 4)
		buffer.copy(order, 0, bag.Indices, 0, bag.IndexCount * 4)

		local function build()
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
			part.Size = (bag.High - bag.Low):Max(Vector3.one * 1e-4)
			part.CFrame = at * CFrame.new((bag.High + bag.Low) * 0.5)
			if choice.Hide ~= nil then
				part.LODHideDistance = choice.Hide
			end
			mesh.Parent = part
			Surfaces.Wear(part, surface)
			part.Parent = parent
			pending.Parts[surface] = part
		end
		pending.Open += 1
		task.spawn(function()
			-- A refusal belongs to the caller, who would wait for ever if this thread just died.
			local fine, fault = pcall(build)
			if not fine then
				pending.Fault = pending.Fault or tostring(fault)
			end
			pending.Open -= 1
		end)
	end
	return pending
end

local function Finish(pending: Pending): { [string]: MeshPart }
	-- The engine ends a scene script that yields with nothing of its own set to wake it.
	while pending.Open > 0 do
		task.wait()
	end
	if pending.Fault ~= nil then
		error(pending.Fault, 0)
	end
	return pending.Parts
end

-- Makes the parts, one for each surface, and empties the batch. Batch space becomes
-- `origin`. Answers the parts by surface name. It waits some two ticks, once for the whole
-- batch; several threads may call it at the same time.
function Mesh.Place(batch: Batch, parent: Instance, origin: CFrame?, options: PlaceOptions?): { [string]: MeshPart }
	return Finish(Begin(batch, parent, origin, options))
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
	local begun: { Pending } = {}
	for index, item in list do
		begun[index] = Begin(item.Batch, item.Parent, item.Origin, item.Options)
	end
	local answers: { { [string]: MeshPart } } = {}
	for index, pending in begun do
		answers[index] = Finish(pending)
	end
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
