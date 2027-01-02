--!strict
-- Packs patches and hairs into the one interleaved vertex buffer a skinned mesh is made from.
--
-- What the two channels hold is told where they are written: hide and gear in `Pack`, hairs in `Fur`.
-- `Shaders` reads them.

local Rig = require(script.Parent.Rig)
local Shape = require(script.Parent.Shape)

local Skin = {}

Skin.STRIDE = 88
-- A part's box, in metres each way from the ground between the feet. It holds every pose, since the
-- engine culls by it.
Skin.HALF = 1.1

function Skin.Layout(vertices: number): EditableMeshBufferLayout
	return {
		VertexCount = vertices,
		IndexFormat = "u32",
		Stride = Skin.STRIDE,
		Position = 0,
		Normal = 12,
		UV = 24,
		Joints = 32,
		Weights = 40,
		Attribute0 = 56,
		Attribute1 = 72,
	} :: any
end

-- Palette places by joint name, for a mesh with joints of its own.
export type Slots = { [string]: number }

-- The four strongest joints of a point, written at `at`.
function Skin.WriteWeights(bytes: buffer, at: number, weights: Shape.Weights, slots: Slots?)
	local palette = slots or Rig.Slots
	local names: { string } = {}
	for name, weight in weights do
		if weight > 0.004 then
			table.insert(names, name)
		end
	end
	table.sort(names, function(a, b)
		return if weights[a] == weights[b] then a < b else weights[a] > weights[b]
	end)
	for slot = 0, 3 do
		local name = names[slot + 1]
		buffer.writeu16(bytes, at + slot * 2, if name ~= nil then palette[name] else 0)
		buffer.writef32(bytes, at + 8 + slot * 4, if name ~= nil then weights[name] else 0)
	end
end

-- The same for a point of a hair that sways: `bend` is how far it goes, 1 for a tip of 7 cm, and
-- `phase` when. It hangs on the twins of its strongest joint that has them.
function Skin.WriteSwaying(bytes: buffer, at: number, weights: Shape.Weights, phase: number, bend: number)
	local names: { string } = {}
	for name, weight in weights do
		if weight > 0.004 then
			table.insert(names, name)
		end
	end
	table.sort(names, function(a, b)
		return if weights[a] == weights[b] then a < b else weights[a] > weights[b]
	end)
	local first: number? = nil
	for _, name in names do
		first = Rig.TwinSlots[name]
		if first ~= nil then
			break
		end
	end
	if first == nil or bend <= 0 then
		Skin.WriteWeights(bytes, at, weights)
		return
	end
	-- Two neighbours of the three phases, weighted so that they add up to this one.
	local third = 2 * math.pi / Rig.TWINS
	local turn = (phase / third) % Rig.TWINS
	local low = math.floor(turn)
	local share = bend / Rig.TWIN_REACH / math.sin(third)
	local near, far = share * math.sin((1 - turn + low) * third), share * math.sin((turn - low) * third)
	local held = weights[names[1]] + (if names[2] ~= nil then weights[names[2]] else 0)
	for slot = 0, 1 do
		local name = names[slot + 1]
		buffer.writeu16(bytes, at + slot * 2, if name ~= nil then Rig.Slots[name] else 0)
		buffer.writef32(bytes, at + 8 + slot * 4, if name ~= nil then weights[name] / held * (1 - near - far) else 0)
	end
	buffer.writeu16(bytes, at + 4, first + low)
	buffer.writef32(bytes, at + 16, near)
	buffer.writeu16(bytes, at + 6, first + (low + 1) % Rig.TWINS)
	buffer.writef32(bytes, at + 20, far)
end

-- Two points no triangle uses, which make the mesh's box the part's.
function Skin.WriteCorners(bytes: buffer, first: number, half: number?)
	local reach = half or Skin.HALF
	for corner = 0, 1 do
		local at = (first + corner) * Skin.STRIDE
		for axis = 0, 2 do
			buffer.writef32(bytes, at + axis * 4, if corner == 0 then -reach else reach)
		end
		buffer.writef32(bytes, at + 16, 1)
		buffer.writef32(bytes, at + 40, 1)
	end
end

-- A part that draws a mesh made in the model's space at its own size.
function Skin.Part(name: string, mesh: EditableMesh, material: string, parent: Instance, half: number?): SkinnedMeshPart
	local part = Instance.new("SkinnedMeshPart")
	part.Name = name
	part.MeshId = mesh.ContentId
	part.Size = Vector3.one * (half or Skin.HALF) * 2
	part.Anchored = true
	part.CanCollide = false
	part.CanQuery = false
	part.CanTouch = false
	-- A shorter copy of the mesh would lose the channels the shaders read.
	part.AutoLodEnabled = false
	local paint = Instance.new("Material")
	paint.Name = "Paint"
	paint.Shader = material
	paint.Parent = part
	part.Parent = parent
	return part
end

-- A mesh before the engine has it: `Vertices` places of `STRIDE` bytes and u32 corners.
export type Raw = { Vertices: number, Bytes: buffer, Order: buffer }

-- The patches given, packed.
function Skin.Pack(patches: { Shape.Patch }, slots: Slots?, half: number?): Raw
	local vertices, corners = 0, 0
	for _, patch in patches do
		vertices += #patch.Positions
		corners += #patch.Triangles
	end
	local bytes = buffer.create((vertices + 2) * Skin.STRIDE)
	local order = buffer.create(corners * 4)
	local first, filled = 0, 0
	for _, patch in patches do
		for index, position in patch.Positions do
			local at = (first + index - 1) * Skin.STRIDE
			local normal, along = patch.Normals[index], patch.Along[index]
			buffer.writef32(bytes, at, position.X)
			buffer.writef32(bytes, at + 4, position.Y)
			buffer.writef32(bytes, at + 8, position.Z)
			buffer.writef32(bytes, at + 12, normal.X)
			buffer.writef32(bytes, at + 16, normal.Y)
			buffer.writef32(bytes, at + 20, normal.Z)
			Skin.WriteWeights(bytes, at + 32, patch.Skin(position, along), slots)
			buffer.writef32(bytes, at + 56, patch.Region)
			buffer.writef32(bytes, at + 60, along)
			-- Hide says how black it is here, and gear how far round the piece.
			local dark, stitches, loose = patch.Dark, patch.Stitches, patch.Loose
			local round = ((index - 1) % patch.Round) / patch.Round
			buffer.writef32(bytes, at + 64, if dark ~= nil then dark(along) elseif slots ~= nil or stitches ~= nil then round else 0)
			local shelter = if patch.Shelter ~= nil then patch.Shelter(position, normal, along) else 0
			buffer.writef32(bytes, at + 68, stitches or shelter)
			buffer.writef32(bytes, at + 84, if loose ~= nil then loose(position) else 0)
			local extra = if patch.Extra ~= nil then patch.Extra[index] else position
			buffer.writef32(bytes, at + 72, extra.X)
			buffer.writef32(bytes, at + 76, extra.Y)
			buffer.writef32(bytes, at + 80, extra.Z)
		end
		for index, corner in patch.Triangles do
			buffer.writeu32(order, (filled + index - 1) * 4, first + corner - 1)
		end
		first += #patch.Positions
		filled += #patch.Triangles
	end
	Skin.WriteCorners(bytes, vertices, half)
	return { Vertices = vertices + 2, Bytes = bytes, Order = order }
end

-- Meshes on their way to the engine, and the names of those it would not take.
local coming = 0
local refused: { string } = {}

-- Sends a mesh off. The engine takes it at the end of a frame, so many are sent at once and `Settle`
-- waits for all of them together.
function Skin.MeshOf(name: string, raw: Raw, parent: Instance): EditableMesh
	local mesh = Instance.new("EditableMesh")
	mesh.Name = name
	mesh.Parent = parent
	coming += 1
	task.spawn(function()
		local ran, taken = pcall(function(): boolean
			return mesh:SetGeometryFromBuffer(Skin.Layout(raw.Vertices), raw.Bytes, raw.Order)
		end)
		if not ran or not taken then
			table.insert(refused, name)
		end
		coming -= 1
	end)
	return mesh
end

-- Waits until every mesh sent off is in. One that was refused is an error.
function Skin.Settle()
	while coming > 0 do
		task.wait()
	end
	if #refused > 0 then
		local names = table.concat(refused, ", ")
		table.clear(refused)
		error(`the engine refused the geometry of {names}`)
	end
end

return Skin
