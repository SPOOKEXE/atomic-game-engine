--!strict
-- Everything between the shoulder of the road and the trees: undergrowth, stones, fences, markers.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Breaks = require(script.Parent.Breaks)
local Pace = require(script.Parent.Parent.RallyShared.Pace)
local Pen = require(script.Parent.Pen)
local Plants = require(script.Parent.Plants)
local Skin = require(script.Parent.Skin)
local Strew = require(script.Parent.Strew)
local Things = require(script.Parent.Things)
local Tread = require(script.Parent.Tread)
local Trees = require(script.Parent.Parent.RallyTrees.Trees)
local Types = require(script.Parent.Parent.RallyShared.Types)

local Verge = {}

export type Collider = Things.Collider

local tread: Tread.Tread? = nil

-- Metres: a lower bush hides no car from a camera over its roof.
local TALL = 1.3
type Bush = { At: Vector3, Tall: number, Reach: number }
local bushes: { Bush } = {}

-- Notes the tall bushes among plants of one kind.
local function Note(kind: string, plants: buffer)
	local own = string.gsub(kind, "Beside$", "")
	local tall = Plants.Tall[own]
	if tall == nil then
		return
	end
	for from = 0, buffer.len(plants) - 32, 32 do
		local scale = buffer.readf32(plants, from + 12)
		if tall * scale > TALL then
			table.insert(bushes, {
				At = Vector3.new(buffer.readf32(plants, from), buffer.readf32(plants, from + 4), buffer.readf32(plants, from + 8)),
				Tall = tall * scale,
				Reach = Plants.Reach[own] * scale,
			})
		end
	end
end

-- Makes the material under `parent` ahead of `Build`, so that its shader is compiled with those of the other libraries.
function Verge.Warm(parent: Instance)
	Skin.Warm(parent)
end

-- Builds it all once under `parent`, over some hundred frames, and returns when all of it can be drawn. Later only the car changes it, in `Step`.
function Verge.Build(parent: Instance)
	local folder = Instance.new("Folder")
	folder.Name = "RallyVerge"
	folder.Parent = parent
	local store = Instance.new("Folder")
	store.Name = "RallyVergeMeshes"
	store.Parent = ReplicatedStorage

	Strew.Prepare()
	Things.Build(folder, store)
	Strew.Keep(Things.Clearings())
	local species = Plants.Make(store, folder)
	local layers: { [string]: string } = {}
	for _, kind in Plants.Kinds do
		layers[kind.Name] = kind.Layer
		local twin = Plants.Twin[kind.Name]
		if twin then
			layers[twin] = kind.Layer
		end
	end
	-- A field for each layer of each stretch of land. A change to a field costs by its batches, one for each kind in each
	-- square of 64 metres, and the car changes some every half metre in the grass.
	local fields: { [number]: Tread.Fields } = {}
	table.clear(bushes)
	for stretch, kinds in Strew.Grow() do
		local own: Tread.Fields = {}
		fields[stretch] = own
		for kind, bytes in kinds do
			-- What the client does with them included, which is twice the work of the call.
			Pace.Spend(60 + buffer.len(bytes) / 530)
			local layer = layers[kind]
			local field = own[layer]
			if not field then
				field = Instance.new("FoliageField")
				field.Name = "Undergrowth"
				field.Parent = folder
				own[layer] = field
			end
			assert(field:AddPlants(species[kind].Name, bytes), `the verge has no room for its {kind}`)
			Note(kind, bytes)
		end
	end
	Pen.Settle()
	tread = Tread.new(folder, fields)
	-- The trees are built before.
	Breaks.Stand(Trees.Colliders() :: any)
	Breaks.Stand(Things.Colliders())
end

-- Trunks that stand since `Build`, so that what flies off the car stops at them as well.
function Verge.Learn(trunks: { Collider })
	Breaks.Stand(trunks)
end

-- One tick with the car where it is now: grass gives way to it, its wheels leave ruts, what it broke flies and falls.
function Verge.Step(state: Types.CarState, seconds: number)
	if tread ~= nil then
		tread:Step(state)
		Things.Step(state.Frame, state.Velocity, seconds)
	end
end

-- What stops a car, after `Build`: stones, walls, log piles, trunks, gates. In no useful order: put them into a table by square of
-- some 8 metres once, and look in the squares round the car.
function Verge.Colliders(): { Collider }
	return Things.Colliders()
end

-- The bushes that can hide a car, after `Build`, as they stood before the car drove any down.
function Verge.Bushes(): { Bush }
	return bushes
end

return Verge
