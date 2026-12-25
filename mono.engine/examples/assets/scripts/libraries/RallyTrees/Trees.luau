--!strict
-- The wood along the whole loop of the Rally demo. `Trees.Build(parent)` plants all of it from one seed, in pieces with a
-- frame between them: it returns when every tree stands.

local Day = require(script.Parent.Parent.RallyWeather.Day)
local Kinds = require(script.Parent.Kinds)
local Pace = require(script.Parent.Parent.RallyShared.Pace)
local Stands = require(script.Parent.Stands)

local Trees = {}

export type Trunk = { X: number, Z: number, Radius: number }

-- Trunks a car could reach.
local HITTABLE = 33
local trunks: { Trunk } = {}
-- A field holds 2048 batches and every tile of 64 metres is one for each kind in it, so the loop is cut like a cake.
local SLICES = 16

local PLANT_BYTES = 32

-- What the rays meet (`Kinds.Unseen`) becomes a box round all of its plants in one field and square of 64 metres. Near
-- the road each side has fields of its own, and each holds every other square of 32 metres both ways, so that no box
-- reaches over the asphalt and the wet road mirrors the sky. Further in one field is enough.
local TIGHT = 50
local SHADES = 9
-- From this many metres on till `TIGHT` two of them stand beside each tree. So the inside of the wood is dark behind its
-- front rows, with the same boxes, and the road keeps nearly all of its light.
local DARK = 24

type Heap = { Data: buffer, Count: number }

-- `leanX` and `leanZ` as `Stands.Each` gives them.
local function Put(
	heaps: { [string]: Heap },
	kind: string,
	at: Vector3,
	scale: number,
	turn: number,
	tint: number,
	leanX: number,
	leanZ: number
)
	local heap = heaps[kind]
	if heap == nil then
		heap = { Data = buffer.create(256 * PLANT_BYTES), Count = 0 }
		heaps[kind] = heap
	end
	if (heap.Count + 1) * PLANT_BYTES > buffer.len(heap.Data) then
		local larger = buffer.create(buffer.len(heap.Data) * 2)
		buffer.copy(larger, 0, heap.Data)
		heap.Data = larger
	end
	local data, o = heap.Data, heap.Count * PLANT_BYTES
	heap.Count += 1
	buffer.writef32(data, o, at.X)
	buffer.writef32(data, o + 4, at.Y)
	buffer.writef32(data, o + 8, at.Z)
	buffer.writef32(data, o + 12, scale)
	local sine, cosine = math.sin(turn / 2) * 32767, math.cos(turn / 2) * 32767
	local upright = math.sqrt(1 - leanX * leanX - leanZ * leanZ)
	buffer.writei16(data, o + 16, math.round(leanX * cosine - leanZ * sine))
	buffer.writei16(data, o + 18, math.round(upright * sine))
	buffer.writei16(data, o + 20, math.round(leanZ * cosine + leanX * sine))
	buffer.writei16(data, o + 22, math.round(upright * cosine))
	buffer.writeu32(data, o + 24, tint)
	buffer.writeu16(data, o + 28, 65535)
	buffer.writeu16(data, o + 30, math.floor(turn * 10000) % 65536)
end

-- Microseconds that the engine works in the frame after: on a field that is new, and on the meshes of a kind that no field
-- had before.
local FIELD_COST, KIND_COST = 6000, 6000

-- `met` holds the kinds that stand already.
local function Plant(parent: Instance, name: string, heaps: { [string]: Heap }, met: { [string]: boolean })
	Pace.Spend(FIELD_COST)
	local field = Instance.new("FoliageField")
	field.Name = name
	field.Parent = parent
	for kind, heap in heaps do
		local plants = buffer.create(heap.Count * PLANT_BYTES)
		buffer.copy(plants, 0, heap.Data, 0, heap.Count * PLANT_BYTES)
		if not field:AddPlants(kind, plants) then
			warn(`RallyTrees: field {name} has no room for {kind}`)
		end
		if not met[kind] then
			met[kind] = true
			Pace.Spend(KIND_COST)
		end
	end
end

function Trees.Build(parent: Instance)
	local folder = Instance.new("Folder")
	folder.Name = "RallyTrees"
	folder.Parent = parent
	local kinds = Kinds.Build(folder, Day.Traced)

	local heaps: { { [string]: Heap } } = {}
	for slice = 1, SLICES do
		heaps[slice] = {}
	end
	local shades: { { [string]: Heap } } = {}
	if Day.Traced then
		for index = 1, SHADES do
			shades[index] = {}
		end
	end
	table.clear(trunks)
	local total = 0
	Stands.Each(function(name, at, scale, turn, tint, aside, leanX, leanZ)
		local kind = kinds[name]
		local off = math.abs(aside)
		local slice = math.floor((math.atan2(at.Z, at.X) / (2 * math.pi) % 1) * SLICES) % SLICES + 1
		Put(heaps[slice], `Rally{name}`, at, scale, turn, tint, leanX, leanZ)
		total += 1
		-- Raster never looks at these, and nothing switches to rays while the demo runs. Who sets `Day` to a traced profile
		-- gets them with it.
		if Day.Traced and kind.Heft ~= nil then
			local index = SHADES
			if off < TIGHT then
				index = 1 + at.X // 32 % 2 + 2 * (at.Z // 32 % 2) + (if aside < 0 then 4 else 0)
			end
			Put(shades[index], Kinds.Unseen, at, scale * kind.Heft, turn, tint, leanX, leanZ)
			if off > DARK and off < TIGHT then
				Put(shades[index], Kinds.Unseen, at, scale * kind.Heft, turn, tint, leanX, leanZ)
			end
		end
		if kind.Trunk > 0 and off < HITTABLE then
			table.insert(trunks, { X = at.X, Z = at.Z, Radius = kind.Trunk * scale })
		end
	end)

	local met: { [string]: boolean } = {}
	for slice, held in heaps do
		Plant(folder, `RallyWood{slice}`, held, met)
	end
	for index, held in shades do
		Plant(folder, `RallyShade{index}`, held, met)
	end
	print(`RallyTrees: {total} trees, {#trunks} trunks near the road`)
end

-- Trunks within some 25 metres of the road, after `Build`. They come in no order that helps a search: put them into
-- a table by square of 8 metres once, and look in the squares round the car.
function Trees.Colliders(): { Trunk }
	return trunks
end

return Trees
