--!strict
-- Pieces of the station that are built once and placed many times. The station is 700 m long
-- and mostly repeats of a few dozen modules, so a module's triangles are made and kept once
-- and every place of it is only a part that wears the same mesh.
local ReplicatedStorage = game:GetService("ReplicatedStorage")
local Kit = require(script.Parent.Parent.DerelictKit)
local Machine = require(script.Parent.Machine)

type Look = { Material: Material, Color: Color3?, Glow: number? }
type Member = { Item: Item, At: CFrame }
-- Either parts of its own or others that stand round it.
type Piece = { Part: MeshPart, Offset: CFrame }
export type Item = { Pieces: { Piece }, Members: { Member } }
export type MakeOptions = {
	-- 1 beside the camera, 0.5 and 0.25 further off.
	Detail: number?,
	Seed: number?,
	-- Paint on kit surfaces in place of their metal. Things of low detail have grey on all of it.
	Paint: { [string]: Color3 }?,
	-- Whether it stands an arm's length from the lens, so that its paint is knocked off its edges.
	Near: boolean?,
	-- What the parts of a kit surface wear instead of it.
	Wear: { [string]: Look }?,
}

local shelf = Instance.new("Folder")
shelf.Name = "DerelictExteriorStock"
shelf.Parent = ReplicatedStorage

-- What the small machinery wears: one mass of metal with a few dark things and a few paler ones.
-- No white in it: from far off a block is a pixel, and white ones beside black ones sparkle.
local DARK = { "Metal", "Metal", "Metal", "Metal", "Metal", "Black", "Metal", "Metal", "Aluminium", "Metal", "Black" }
local BLOCKS = { "Metal", "Metal", "Metal", "Metal", "Metal", "Metal", "Aluminium", "Metal", "Black", "Aluminium", "Metal" }

-- The head is a hull and not machinery: a white plate now and then lies between its dark ones.
local HULL = { "Metal", "White", "Metal", "Aluminium", "Metal", "Black", "Metal", "White", "Metal", "Metal", "Aluminium", "Black" }

local Stock = { Triangles = 0, Placed = 0, Parts = 0, Runs = 0, Dark = DARK, Blocks = BLOCKS, Hull = HULL }

-- A paint by the numbers a colour picker shows. The engine takes the numbers of a Color3 as
-- amounts of light, and half the light is still a pale grey.
function Stock.Shade(red: number, green: number, blue: number): Color3
	return Color3.new((red / 255) ^ 2.2, (green / 255) ^ 2.2, (blue / 255) ^ 2.2)
end

-- Thin trim. On all that stands far off its shadow is smaller than a pixel and still one more draw.
local TRIM: { [string]: boolean } = { Rubber = true, Hose = true, Copper = true, Aluminium = true, Sage = true, Red = true, Cloth = true, Yellow = true, Orange = true }

-- Bare metal shows what is round it, and that is black space: a hull of it is a hole beside the
-- white rings. What stands far off wears paint in its place, dark enough that only the rings are
-- white: that is what makes them look big.
local PAINT: { [string]: Color3 } = {
	Metal = Stock.Shade(88, 88, 89),
	Aluminium = Stock.Shade(118, 116, 112),
	Copper = Stock.Shade(104, 77, 57),
	Sage = Stock.Shade(50, 60, 47),
	-- The letters on the head, which are grey on orange without it.
	InkBlack = Stock.Shade(30, 29, 28),
}

type Order = { Batch: Kit.Batch, Name: string, Wear: { [string]: Look }?, Item: Item, Far: boolean, Near: boolean, Paint: { [string]: Color3 }? }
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
	table.insert(orders, { Batch = batch, Name = name, Wear = choice.Wear, Item = item, Far = batch.Detail <= 0.5, Near = choice.Near == true, Paint = choice.Paint or (if batch.Detail <= 0.5 then PAINT else nil) })
	return item
end

-- One item out of others that stand round it, so a hub is one arm five times and costs the
-- triangles of one.
function Stock.Group(members: { Member }): Item
	return { Pieces = {}, Members = members }
end

-- What standing a part up is worth in points of `Kit.Pace`, as much as a copy of the kit's own.
local STANDING = 100

type Place = { Piece: Piece, Inner: CFrame, Wish: Wish }

-- Every piece of an item with its place, the pieces of its members included.
local function gather(item: Item, wish: Wish, inner: CFrame, into: { Place })
	for _, member in item.Members do
		gather(member.Item, wish, inner * member.At, into)
	end
	for _, piece in item.Pieces do
		table.insert(into, { Piece = piece, Inner = inner, Wish = wish })
	end
end

local function stand(place: Place)
	local from, wish = place.Piece.Part, place.Wish
	local part = Instance.new("MeshPart")
	part.Name = from.Name
	part.Anchored = true
	part.CanCollide, part.CanQuery, part.CanTouch = false, false, false
	part.CastShadow = from.CastShadow
	part.MeshId = from.MeshId
	part.Size = from.Size * wish.Scale
	local offset = place.Inner * place.Piece.Offset
	offset = offset.Rotation + offset.Position * wish.Scale
	part.CFrame = wish.Frame * offset
	part.Color = from.Color
	part.Transparency = from.Transparency
	part.EmissiveTint = from.EmissiveTint
	part.EmissiveStrength = from.EmissiveStrength
	part.MaterialInstance = from.MaterialInstance
	part.Parent = wish.Parent
	Kit.Breathe(STANDING)
	wish.Placed[part] = offset
	Stock.Parts += 1
	Stock.Placed += from.TrianglesCount
end

-- Stands an item at a frame, `scale` times its size, and answers its parts with their places on
-- that frame, for those that move later. While meshes wait for Finish the answer is empty until then.
function Stock.Put(item: Item, parent: Instance, frame: CFrame, scale: number?): { [BasePart]: CFrame }
	local wish: Wish = { Item = item, Parent = parent, Frame = frame, Scale = scale or 1, Placed = {} }
	if #orders == 0 then
		local places: { Place } = {}
		gather(item, wish, CFrame.identity, places)
		for _, place in places do
			stand(place)
		end
	else
		table.insert(wishes, wish)
	end
	return wish.Placed
end

-- Gives a part the one look it is seen in. Most of the station wears paint or plates in place of the
-- kit's surface, whose picture would take the card longer than the part and never be looked at.
local function wear(order: Order, part: MeshPart, surface: string)
	local look = if order.Wear ~= nil then order.Wear[surface] else nil
	local paint = if order.Paint ~= nil then order.Paint[surface] else nil
	if look ~= nil then
		part.MaterialInstance = look.Material
		part.Color = look.Color or Color3.new(1, 1, 1)
		part.EmissiveStrength = look.Glow or 0
	elseif paint ~= nil and string.find(surface, "Ink", 1, true) == nil then
		Machine.Paint(part, paint, order.Near)
	else
		Kit.Apply(part, surface, { Tint = paint })
	end
end

-- Hands every mesh to the engine, waits once for all, and stands what was put.
function Stock.Finish()
	local list = {}
	for index, order in orders do
		list[index] = {
			Batch = order.Batch,
			Parent = shelf,
			Options = {
				Name = order.Name,
				Dress = function(part: MeshPart, surface: string)
					wear(order, part, surface)
				end,
			},
		}
	end
	for index, parts in Kit.PlaceAll(list) do
		local order = orders[index]
		for surface, part in parts do
			-- Lamps and paint are thin things on something that throws the same shadow already.
			if string.find(surface, "Lamp", 1, true) ~= nil or string.find(surface, "Ink", 1, true) ~= nil or (order.Far and TRIM[surface]) then
				part.CastShadow = false
			end
			table.insert(order.Item.Pieces, { Part = part, Offset = part.CFrame })
		end
	end
	task.wait()
	-- All copies of a piece stand up one after the other, whichever item they are of. The renderer
	-- joins neighbours of one look into one draw, and sorts by look itself only when there are many.
	local places: { Place } = {}
	for _, wish in wishes do
		gather(wish.Item, wish, CFrame.identity, places)
	end
	local copies: { [Piece]: { Place } } = {}
	for _, place in places do
		local same = copies[place.Piece]
		if same == nil then
			same = {}
			copies[place.Piece] = same
		end
		table.insert(same, place)
	end
	for _, order in orders do
		for _, piece in order.Item.Pieces do
			local same = copies[piece]
			if same ~= nil then
				Stock.Runs += 1
				for _, place in same do
					stand(place)
				end
				-- Some two thousand parts are too many for one tick.
				if Stock.Runs % 40 == 0 then
					task.wait()
				end
			end
		end
	end
	table.clear(orders)
	table.clear(wishes)
end

-- Shows or hides parts where they stand. What only one shot has waits in its place unseen.
function Stock.Show(parts: { [BasePart]: CFrame }, on: boolean)
	for part in parts do
		part.Visible = on
		for _, light in part:GetChildren() do
			if light:IsA("PointLight") then
				(light :: PointLight).Enabled = on
			elseif light:IsA("SpotLight") then
				(light :: SpotLight).Enabled = on
			end
		end
	end
end

-- For things that stand once.
function Stock.Build(name: string, parent: Instance, frame: CFrame, build: (batch: Kit.Batch) -> (), options: MakeOptions?): { [BasePart]: CFrame }
	return Stock.Put(Stock.Make(name, build, options), parent, frame)
end

return Stock
