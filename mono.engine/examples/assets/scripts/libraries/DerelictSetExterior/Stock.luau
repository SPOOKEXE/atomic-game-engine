--!strict
-- Pieces of the station that are built once and placed many times. The station is 700 m long
-- and mostly repeats of a few dozen modules, so a module's triangles are made and kept once
-- and every place of it is only a part that wears the same mesh.
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local Kit = require(script.Parent.Parent.DerelictKit)

type Look = { Material: Material, Color: Color3?, Glow: number? }
type Member = { Item: Item, At: CFrame }
-- Either parts of its own or others that stand round it.
export type Item = { Pieces: { { Part: MeshPart, Offset: CFrame } }, Members: { Member } }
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

-- Thin trim. On all that stands far off its shadow is smaller than a pixel and still one more draw.
local TRIM: { [string]: boolean } = { Rubber = true, Hose = true, Copper = true, Aluminium = true, Sage = true, Red = true, Cloth = true, Yellow = true, Orange = true }

type Order = { Batch: Kit.Batch, Name: string, Wear: { [string]: Look }?, Item: Item, Far: boolean }
type Wish = { Item: Item, Parent: Instance, Frame: CFrame, Scale: number, Placed: { [BasePart]: CFrame } }
-- What was built and placed since the last Finish.
local orders: { Order } = {}
local wishes: { Wish } = {}

-- Builds one item. `build` writes into the batch round the item's own origin. The engine takes
-- some ticks to accept a mesh however many it is given, so the item has no parts until Finish
-- hands all of them over together.
function Stock.Make(name: string, build: (batch: Kit.Batch) -> (), options: MakeOptions?): Item
	local choice: MakeOptions = options or {}
	local batch = Kit.Batch(choice.Detail or 1, choice.Seed or 1)
	build(batch)
	Stock.Triangles += Kit.Triangles(batch)
	local item: Item = { Pieces = {}, Members = {} }
	table.insert(orders, { Batch = batch, Name = name, Wear = choice.Wear, Item = item, Far = batch.Detail <= 0.5 })
	return item
end

-- One item out of others that stand round it, so a hub is one arm five times and costs the
-- triangles of one. Copies of a mesh are one draw.
function Stock.Group(members: { Member }): Item
	return { Pieces = {}, Members = members }
end

local function stand(item: Item, wish: Wish, inner: CFrame)
	for _, member in item.Members do
		stand(member.Item, wish, inner * member.At)
	end
	for _, piece in item.Pieces do
		local from = piece.Part
		local part = Instance.new("MeshPart")
		part.Name = from.Name
		part.Anchored = true
		part.CanCollide, part.CanQuery, part.CanTouch = false, false, false
		part.CastShadow = from.CastShadow
		part.MeshId = from.MeshId
		part.Size = from.Size * wish.Scale
		local offset = inner * piece.Offset
		offset = offset.Rotation + offset.Position * wish.Scale
		part.CFrame = wish.Frame * offset
		part.Color = from.Color
		part.Transparency = from.Transparency
		part.EmissiveTint = from.EmissiveTint
		part.EmissiveStrength = from.EmissiveStrength
		part.MaterialInstance = from.MaterialInstance
		part.Parent = wish.Parent
		wish.Placed[part] = offset
		Stock.Draws += 1
		Stock.Placed += from.TrianglesCount
	end
end

-- Stands an item at a frame, `scale` times its size, and answers its parts with their places on
-- that frame, for those that move later. While meshes wait for Finish the answer is empty until then.
function Stock.Put(item: Item, parent: Instance, frame: CFrame, scale: number?): { [BasePart]: CFrame }
	local wish: Wish = { Item = item, Parent = parent, Frame = frame, Scale = scale or 1, Placed = {} }
	if #orders == 0 then
		stand(item, wish, CFrame.identity)
	else
		table.insert(wishes, wish)
	end
	return wish.Placed
end

-- Hands every mesh to the engine, waits once for all, and stands what was put.
function Stock.Finish()
	local list = {}
	for index, order in orders do
		list[index] = { Batch = order.Batch, Parent = shelf, Options = { Name = order.Name } }
	end
	for index, parts in Kit.PlaceAll(list) do
		local order = orders[index]
		for surface, part in parts do
			local look = if order.Wear ~= nil then order.Wear[surface] else nil
			if look ~= nil then
				part.MaterialInstance = look.Material
				part.Color = look.Color or Color3.new(1, 1, 1)
				part.EmissiveStrength = look.Glow or 0
			end
			-- Lamps and paint are thin things on something that throws the same shadow already.
			if string.find(surface, "Lamp", 1, true) ~= nil or string.find(surface, "Ink", 1, true) ~= nil or (order.Far and TRIM[surface]) then
				part.CastShadow = false
			end
			table.insert(order.Item.Pieces, { Part = part, Offset = part.CFrame })
		end
	end
	for _, wish in wishes do
		stand(wish.Item, wish, CFrame.identity)
	end
	table.clear(orders)
	table.clear(wishes)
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
