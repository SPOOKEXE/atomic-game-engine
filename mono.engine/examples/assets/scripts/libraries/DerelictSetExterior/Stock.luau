--!strict
-- Pieces of the station that are built once and placed many times. The station is 700 m long
-- and mostly repeats of a few dozen modules, so a module's triangles are made and kept once
-- and every place of it is only a part that wears the same mesh.
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local Kit = require(script.Parent.Parent.DerelictKit)

type Look = { Material: Material, Color: Color3?, Glow: number? }
export type Item = { { Part: MeshPart, Offset: CFrame } }
export type MakeOptions = {
	-- 1 beside the camera, 0.5 and 0.25 further off.
	Detail: number?,
	Seed: number?,
	-- What the parts of a kit surface wear instead of it.
	Wear: { [string]: Look }?,
	-- Surfaces that throw no shadow.
	Bright: { [string]: boolean }?,
}

local shelf = Instance.new("Folder")
shelf.Name = "DerelictExteriorStock"
shelf.Parent = ReplicatedStorage

local Stock = { Triangles = 0, Placed = 0, Draws = 0 }

-- Builds one item. `build` writes into the batch round the item's own origin.
function Stock.Make(name: string, build: (batch: Kit.Batch) -> (), options: MakeOptions?): Item
	local choice: MakeOptions = options or {}
	local batch = Kit.Batch(choice.Detail or 1, choice.Seed or 1)
	build(batch)
	Stock.Triangles += Kit.Triangles(batch)
	local item: Item = {}
	for surface, part in Kit.Place(batch, shelf, CFrame.identity, { Name = name }) do
		local look = if choice.Wear ~= nil then choice.Wear[surface] else nil
		if look ~= nil then
			part.MaterialInstance = look.Material
			part.Color = look.Color or Color3.new(1, 1, 1)
			part.EmissiveStrength = look.Glow or 0
		end
		-- Lamps and paint are thin things on something that throws the same shadow already.
		if string.find(surface, "Lamp", 1, true) ~= nil or string.find(surface, "Ink", 1, true) ~= nil then
			part.CastShadow = false
		end
		table.insert(item, { Part = part, Offset = part.CFrame })
	end
	return item
end

-- Stands an item at a frame and answers its parts, for those that move later.
function Stock.Put(item: Item, parent: Instance, frame: CFrame): { [BasePart]: CFrame }
	local placed: { [BasePart]: CFrame } = {}
	for _, piece in item do
		local from = piece.Part
		local part = Instance.new("MeshPart")
		part.Name = from.Name
		part.Anchored = true
		part.CanCollide, part.CanQuery, part.CanTouch = false, false, false
		part.CastShadow = from.CastShadow
		part.MeshId = from.MeshId
		part.Size = from.Size
		part.CFrame = frame * piece.Offset
		part.Color = from.Color
		part.Transparency = from.Transparency
		part.EmissiveTint = from.EmissiveTint
		part.EmissiveStrength = from.EmissiveStrength
		part.MaterialInstance = from.MaterialInstance
		part.Parent = parent
		placed[part] = piece.Offset
		Stock.Draws += 1
		Stock.Placed += from.TrianglesCount
	end
	return placed
end

-- For things that stand once.
function Stock.Build(name: string, parent: Instance, frame: CFrame, build: (batch: Kit.Batch) -> (), options: MakeOptions?): { [BasePart]: CFrame }
	return Stock.Put(Stock.Make(name, build, options), parent, frame)
end

return Stock
