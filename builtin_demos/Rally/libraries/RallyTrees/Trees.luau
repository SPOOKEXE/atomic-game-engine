--!strict
-- The wood along the whole loop of the Rally demo. `Trees.Build(parent)` plants all of it from one seed, in pieces with a
-- frame between them: it returns when every tree stands. `Trees.Build(parent, at)` returns once the trees stand that
-- can be seen from a place of the road, and `Trees.Rest` plants the others while the car drives.

local Day = require(script.Parent.Parent.RallyWeather.Day)
local Fall = require(script.Parent.Fall)
local Kinds = require(script.Parent.Kinds)
local Pace = require(script.Parent.Parent.RallyShared.Pace)
local Path = require(script.Parent.Parent.RallyTrack.Path)
local Stands = require(script.Parent.Stands)
local Types = require(script.Parent.Parent.RallyShared.Types)
local Vehicle = require(script.Parent.Parent.RallyDrive.Vehicle)

local Trees = {}

-- `Slice` and `Plant` say where the wood has its plant: the field, and which one in `reached`.
export type Trunk = Vehicle.Collider & { Kind: Kinds.Kind, Slice: number, Plant: number }

-- Trunks a car could reach.
local HITTABLE = 33
local trunks: { Trunk } = {}
local fields: { FoliageField } = {}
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
-- The plants of all trunks, as the fields got them.
local reached: Heap = { Data = buffer.create(0), Count = 0 }

-- How fast the car must be for a stem to break and how much speed that costs, in metres a second, by the stem's radius.
local BREAKS = { { 0.03, 2.2 }, { 0.055, 5.6 }, { 0.08, 8.3 }, { 0.13, 12.5 }, { 0.18, 14.5 }, { 0.25, 20.8 } }
local COSTS = { { 0.03, 0.5 }, { 0.055, 1.2 }, { 0.08, 1.8 }, { 0.13, 3.6 }, { 0.18, 4.5 }, { 0.25, 6.5 } }

local function Between(rows: { { number } }, at: number): number
	for index = 2, #rows do
		local low, high = rows[index - 1], rows[index]
		if at <= high[1] or index == #rows then
			return low[2] + (high[2] - low[2]) * math.clamp((at - low[1]) / (high[1] - low[1]), 0, 1)
		end
	end
	return rows[1][2]
end

-- What breaks is made when the car first comes near: twenty thousand of them would only lie in memory.
local Breakable = {}
Breakable.__index = function(trunk: Trunk, key: string): any
	if key ~= "Thing" then
		return nil
	end
	local kind, scale = trunk.Kind, buffer.readf32(reached.Data, trunk.Plant * PLANT_BYTES + 12)
	local plant = buffer.create(PLANT_BYTES)
	buffer.copy(plant, 0, reached.Data, trunk.Plant * PLANT_BYTES, PLANT_BYTES)
	local tree: Fall.Tree = {
		Field = fields[trunk.Slice],
		Species = `Rally{kind.Name}`,
		Plant = plant,
		At = Vector3.new(buffer.readf32(plant, 0), buffer.readf32(plant, 4), buffer.readf32(plant, 8)),
		Radius = trunk.Radius,
		Breaks = Between(BREAKS, trunk.Radius),
		Costs = Between(COSTS, trunk.Radius),
		Tall = (kind.Tall or 10) * scale,
		Bare = if kind.Crown ~= nil then kind.Crown[1] * scale else 0,
		Reach = if kind.Crown ~= nil then kind.Crown[2] * scale else 0,
		Stump = kind.Stump or "RallyBroken1",
		Leaves = kind.Glow > 0.3,
	}
	local thing: Vehicle.Thing = {
		Breaks = tree.Breaks,
		Costs = tree.Costs,
		Sound = "Tree",
		Size = math.clamp(trunk.Radius / 0.25, 0.1, 1),
		Down = false,
		Break = function(hit)
			Fall.Break(tree, hit)
		end,
		Mend = function()
			Fall.Mend(tree)
		end,
	}
	rawset(trunk :: any, "Thing", thing)
	return thing
end

-- `leanX` and `leanZ` as `Stands.Plant` has them.
local function Put(
	heap: Heap,
	at: Vector3,
	scale: number,
	turn: number,
	tint: number,
	leanX: number,
	leanZ: number
)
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

local function Of(heaps: { [string]: Heap }, kind: string): Heap
	local heap = heaps[kind]
	if heap == nil then
		heap = { Data = buffer.create(256 * PLANT_BYTES), Count = 0 }
		heaps[kind] = heap
	end
	return heap
end

-- Microseconds that the engine works in the frame after: on a plant that a field gets, and on the meshes of a kind that no
-- field had before.
local PLANT_COST, KIND_COST = 3, 6000
-- And on a trunk that is put into squares.
local SQUARED_COST = 0.75
-- Trunks that `Rest` tells of at a time, and what those who hear of one do with it.
local TOLD, TOLD_COST = 250, 2.5

-- Metres from the car's place at which a slice of the wood may still be missing. No kind is drawn from further than 280 at the
-- camera's widest, some 340 for the lens of the cockpit, and the car sets off before the rest has grown.
local SEEN = 450

-- What of the wood is not planted yet: the slices, the nearest first. `Met` holds the kinds that the engine has read.
type Rest = { Folder: Folder, Kinds: { [string]: Kinds.Kind }, Met: { [string]: boolean }, Wood: Stands.Wood, Slices: { number } }
local rest: Rest? = nil

-- `met` as `Rest` has it.
local function Plant(parent: Instance, name: string, heaps: { [string]: Heap }, met: { [string]: boolean }): FoliageField
	local field = Instance.new("FoliageField")
	field.Name = name
	field.Parent = parent
	for kind, heap in heaps do
		Pace.Spend(heap.Count * PLANT_COST + (if met[kind] then 0 else KIND_COST))
		met[kind] = true
		local plants = buffer.create(heap.Count * PLANT_BYTES)
		buffer.copy(plants, 0, heap.Data, 0, heap.Count * PLANT_BYTES)
		if not field:AddPlants(kind, plants) then
			warn(`RallyTrees: field {name} has no room for {kind}`)
		end
	end
	return field
end

-- Plants one slice and tells of its trunks. With `shades` it adds what the rays meet to those heaps. Gives the number of trees.
local function Slice(from: Rest, slice: number, shades: { { [string]: Heap } }?): number
	local heaps: { [string]: Heap } = {}
	local total, first = 0, #trunks + 1
	from.Wood.Grow(slice, function(name, at, scale, turn, tint, aside, leanX, leanZ)
		local kind = from.Kinds[name]
		local off = math.abs(aside)
		Put(Of(heaps, `Rally{name}`), at, scale, turn, tint, leanX, leanZ)
		total += 1
		-- Raster never looks at these, and nothing switches to rays while the demo runs. Who sets `Day` to a traced profile
		-- gets them with it.
		if shades ~= nil and kind.Heft ~= nil then
			local index = SHADES
			if off < TIGHT then
				index = 1 + at.X // 32 % 2 + 2 * (at.Z // 32 % 2) + (if aside < 0 then 4 else 0)
			end
			Put(Of(shades[index], Kinds.Unseen), at, scale * kind.Heft, turn, tint, leanX, leanZ)
			if off > DARK and off < TIGHT then
				Put(Of(shades[index], Kinds.Unseen), at, scale * kind.Heft, turn, tint, leanX, leanZ)
			end
		end
		if kind.Trunk > 0 and off < HITTABLE then
			Put(reached, at, scale, turn, tint, leanX, leanZ)
			local trunk = { X = at.X, Z = at.Z, Radius = kind.Trunk * scale, Kind = kind, Slice = slice, Plant = reached.Count - 1 }
			table.insert(trunks, setmetatable(trunk, Breakable) :: any)
		end
	end)
	fields[slice] = Plant(from.Folder, `RallyWood{slice}`, heaps, from.Met)
	for index = first, #trunks do
		if index % 500 == 0 then
			Pace.Spend(500 * SQUARED_COST)
		end
		local trunk = trunks[index]
		Fall.Stands(trunk.X, trunk.Z, trunk.Radius)
	end
	return total
end

-- `at` is metres along the road to where the car will start. Without it all of the wood is planted here. So it is for rays as
-- well: what they meet lies in fields that go round the whole loop.
function Trees.Build(parent: Instance, at: number?)
	local folder = Instance.new("Folder")
	folder.Name = "RallyTrees"
	folder.Parent = parent
	table.clear(trunks)
	table.clear(fields)
	rest = nil
	reached = { Data = buffer.create(24576 * PLANT_BYTES), Count = 0 }

	local shades: { { [string]: Heap } }? = nil
	if Day.Traced then
		local made = {}
		for index = 1, SHADES do
			made[index] = {}
		end
		shades = made
	end
	local from: Rest = {
		Folder = folder,
		Kinds = Kinds.Build(folder, Day.Traced),
		Met = {},
		Wood = Stands.Cut(SLICES, Path.Point(at or 0, 0)),
		Slices = {},
	}
	-- It forgets what stood before, so it comes ahead of the first trunk.
	Fall.Build(folder)
	local function Show(kinds: { string })
		Pace.Spend(#kinds * KIND_COST)
		Fall.Show(kinds)
		for _, kind in kinds do
			from.Met[kind] = true
		end
	end
	Show(Kinds.Broken)
	local order = table.create(SLICES, 0)
	for slice = 1, SLICES do
		order[slice] = slice
	end
	if at ~= nil and shades == nil then
		table.sort(order, function(one, other)
			return from.Wood.Apart[one] < from.Wood.Apart[other]
		end)
		while #order > 0 and from.Wood.Apart[order[#order]] > SEEN do
			table.insert(from.Slices, 1, table.remove(order) :: number)
		end
	end
	local total = 0
	for _, slice in order do
		total += Slice(from, slice, shades)
	end
	for index, held in shades or {} do
		Plant(folder, `RallyShade{index}`, held, from.Met)
	end
	if #from.Slices > 0 then
		rest = from
		-- The engine reads a kind's meshes when it first stands somewhere, and that would hold up the drive.
		local strange: { string } = {}
		for name in from.Kinds do
			if not from.Met[`Rally{name}`] then
				table.insert(strange, `Rally{name}`)
			end
		end
		Show(strange)
	end
	print(`RallyTrees: {total} trees, {#trunks} trunks near the road, {#from.Slices} of {SLICES} slices to come`)
end

-- Plants what `Build` left, while the car drives. `told` gets the trunks of each slice once it stands, some at a time.
function Trees.Rest(told: (trunks: { Trunk }) -> ())
	local from = rest
	if from == nil then
		return
	end
	rest = nil
	local total = 0
	for _, slice in from.Slices do
		local first = #trunks + 1
		total += Slice(from, slice)
		for index = first, #trunks, TOLD do
			Pace.Spend(TOLD * TOLD_COST)
			told(table.move(trunks, index, math.min(index + TOLD - 1, #trunks), 1, {}))
		end
	end
	print(`RallyTrees: the other {total} trees stand, {#trunks} trunks near the road`)
end

-- Trunks within some 25 metres of the road, after `Build`. They come in no order that helps a search: put them into
-- a table by square of 8 metres once, and look in the squares round the car.
function Trees.Colliders(): { Trunk }
	return trunks
end

-- Circles of thick stems that came to lie since the last call: they are for `Vehicle.AddColliders` as well.
function Trees.Fresh(): { Vehicle.Collider }?
	return Fall.Fresh()
end

-- One tick of the trees that the car broke, after the car's own.
function Trees.Step(state: Types.CarState, seconds: number)
	Fall.Step(state.Frame, seconds)
end

return Trees
