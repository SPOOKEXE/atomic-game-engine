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
}

local shelf = Instance.new("Folder")
shelf.Name = "DerelictExteriorStock"
shelf.Parent = ReplicatedStorage

-- What the small machinery wears: one dark mass of bare metal in which one thing in ten is pale.
local DARK = { "Metal", "Metal", "Black", "Metal", "Metal", "Black", "Metal", "Metal", "White", "Metal", "Black" }
local BLOCKS = { "Metal", "Metal", "Metal", "Black", "Metal", "Metal", "Aluminium", "Metal", "Black", "White", "Metal" }

local Stock = { Triangles = 0, Placed = 0, Draws = 0, Dark = DARK, Blocks = BLOCKS }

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

-- One item out of others that stand round it, so a hub is one arm five times and costs the
-- triangles of one. Copies of a mesh are one draw.
function Stock.Group(members: { { Item: Item, At: CFrame } }): Item
	local all: Item = {}
	for _, member in members do
		for _, piece in member.Item do
			table.insert(all, { Part = piece.Part, Offset = member.At * piece.Offset })
		end
	end
	return all
end

-- Stands an item at a frame, `scale` times its size, and answers its parts with their places on
-- that frame, for those that move later.
function Stock.Put(item: Item, parent: Instance, frame: CFrame, scale: number?): { [BasePart]: CFrame }
	local grown = scale or 1
	local placed: { [BasePart]: CFrame } = {}
	for _, piece in item do
		local from = piece.Part
		local part = Instance.new("MeshPart")
		part.Name = from.Name
		part.Anchored = true
		part.CanCollide, part.CanQuery, part.CanTouch = false, false, false
		part.CastShadow = from.CastShadow
		part.MeshId = from.MeshId
		part.Size = from.Size * grown
		local offset = piece.Offset.Rotation + piece.Offset.Position * grown
		part.CFrame = frame * offset
		part.Color = from.Color
		part.Transparency = from.Transparency
		part.EmissiveTint = from.EmissiveTint
		part.EmissiveStrength = from.EmissiveStrength
		part.MaterialInstance = from.MaterialInstance
		part.Parent = parent
		placed[part] = offset
		Stock.Draws += 1
		Stock.Placed += from.TrianglesCount
	end
	return placed
end

-- Shows or hides parts where they stand. What only one shot has waits in its place unseen, as a
-- part that is moved in at a cut is seen on its way for a tick.
function Stock.Show(parts: { [BasePart]: CFrame }, on: boolean)
	for part in parts do
		part.Visible = on
		for _, light in part:GetChildren() do
			if light:IsA("PointLight") then
				(light :: PointLight).Enabled = on
			end
		end
	end
end

-- For things that stand once.
function Stock.Build(name: string, parent: Instance, frame: CFrame, build: (batch: Kit.Batch) -> (), options: MakeOptions?): { [BasePart]: CFrame }
	return Stock.Put(Stock.Make(name, build, options), parent, frame)
end

return Stock
