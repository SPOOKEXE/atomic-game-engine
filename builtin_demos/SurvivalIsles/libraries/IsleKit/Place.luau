--!strict
-- Puts pieces and colliders into a model. A `Place.Set` is one building in the making: it knows its scale, its frame and
-- its colours, counts what it makes, and gives the script a rest between pieces when it is asked to.

local Manifest = require(script.Parent.Manifest)
local Materials = require(script.Parent.Materials)

export type Options = {
	Stretch: Vector3?, -- along the piece's own axes
	Color: Color3?, -- of everything with a coat
	Colors: { [string]: Color3 }?, -- by the look the mesh names
	Looks: { [string]: string }?, -- wears another look: { Wood = "WoodDry" }
	Far: number?, -- metres from the eye past which it is not drawn, for small things
	NoShadow: boolean?,
	Foot: boolean?, -- a wall that stands on the ground, wet at its foot
}

export type Set = {
	Model: Model,
	Anchor: Part, -- a hidden point at the building's origin, which holds its marks
	Frame: CFrame, -- of the building, in the world
	Scale: number,
	Parts: number,
	Colliders: number,
	Triangles: number,
	Rest: (() -> ())?,
	Looks: { [string]: string }, -- what the whole building wears instead
	Colors: { [string]: Color3 },
	Groups: { [string]: Model },
	Lit: boolean, -- somebody is in, and by night the lamps burn
	Ways: number, -- how many places of the walk are marked
	Ground: ((x: number, z: number) -> number)?, -- how high the land lies, in the building's own metres; level when absent
}

-- Parts between two rests.
local BATCH = 24

local Place = {}

function Place.Has(asset: string): boolean
	return Manifest[asset] ~= nil
end

-- The box of a piece in its own axes, in metres: its middle and its size.
function Place.Bounds(asset: string): (Vector3, Vector3)
	local pieces = assert(Manifest[asset], `no piece named '{asset}'`)
	local low: Vector3, high: Vector3 = pieces[1].Middle - pieces[1].Size / 2, pieces[1].Middle + pieces[1].Size / 2
	for _, piece in pieces do
		low = low:Min(piece.Middle - piece.Size / 2) :: Vector3
		high = high:Max(piece.Middle + piece.Size / 2) :: Vector3
	end
	return (low + high) / 2, high - low
end

function Place.New(name: string, frame: CFrame, scale: number, rest: (() -> ())?): Set
	local model = Instance.new("Model")
	model.Name = name
	-- While it is empty, so its pivot is its frame and `PivotTo` moves the whole of it.
	model:PivotTo(frame)
	Materials.SetScale(scale)
	local anchor = Instance.new("Part")
	anchor.Name = "Anchor"
	anchor.Size = Vector3.one * 0.1
	anchor.CFrame = frame
	anchor.Anchored = true
	anchor.Transparency = 1
	anchor.CanCollide, anchor.CanQuery, anchor.CanTouch, anchor.CastShadow = false, false, false, false
	anchor.Parent = model
	return { Model = model, Anchor = anchor, Frame = frame, Scale = scale, Parts = 0, Colliders = 0, Triangles = 0, Rest = rest, Looks = {}, Colors = {}, Groups = {}, Lit = false, Ways = 0 }
end

-- The model that holds things seen as far as `far` metres, so that the distance hangs on it and not on each part.
-- Automatic levels of detail stay off: they draw each part of many triangles by itself, while parts that share a mesh and a
-- material are one draw without them. Twelve buildings took 20 469 draws with them and take 1 339 without.
local function group(set: Set, far: number): Model
	local key = tostring(far)
	local known = set.Groups[key]
	if known then
		return known
	end
	local model = Instance.new("Model")
	model.Name = if far > 0 then `Within{far}` else "Shell"
	if far > 0 then
		model.LODHideDistance = far * set.Scale
	end
	model.Parent = set.Model
	set.Groups[key] = model
	return model
end

-- Stands a piece on `at`, a frame in the building's own metres. Answers its parts by the look their mesh names.
function Place.Piece(set: Set, asset: string, at: CFrame, options: Options?): { [string]: MeshPart }
	local pieces = assert(Manifest[asset], `no piece named '{asset}'`)
	local chosen: Options = options or {}
	local scale = set.Scale
	local stretch = chosen.Stretch or Vector3.one
	local world = set.Frame * (at.Rotation + at.Position * scale)
	local parent = group(set, chosen.Far or 0)
	local parts: { [string]: MeshPart } = {}
	for _, piece in pieces do
		local part = Instance.new("MeshPart")
		part.Name = piece.Mesh
		part.MeshId = `demoassets/SurvivalIsles/mesh/{piece.Mesh}.amesh`
		part.Size = piece.Size * stretch * scale
		part.CFrame = world * CFrame.new(piece.Middle * stretch * scale)
		part.Anchored = true
		part.CanCollide = false
		part.CanTouch = false
		part.CanQuery = false
		-- Nothing touches it, but a shape is made for every part, and a box costs nothing.
		part.CollisionShape = Enum.ShapeKind.Box
		local named = piece.Material
		local look = chosen.Looks and chosen.Looks[named] or set.Looks[named] or named
		local color = chosen.Colors and chosen.Colors[named] or (named == "Paint" and chosen.Color or nil) or set.Colors[named]
		if chosen.Foot and Materials.Looks[look .. "Foot"] then
			look ..= "Foot"
		end
		Materials.Apply(part, look, color)
		if chosen.NoShadow then
			part.CastShadow = false
		end
		part.Parent = parent
		parts[named] = part
		set.Parts += 1
		set.Triangles += piece.Triangles
		if set.Rest and (set.Parts + set.Colliders) % BATCH == 0 then
			set.Rest()
		end
	end
	return parts
end

-- An unseen box that stops and carries people: `size` in metres, its middle at `at`. `step` says what a foot on it stands
-- on, such as "Stone"; without it the box sounds like boards.
function Place.Collider(set: Set, at: CFrame, size: Vector3, name: string?, step: string?): Part
	local part = Instance.new("Part")
	part.Name = name or "Collider"
	part.Size = size * set.Scale
	part.CFrame = set.Frame * (at.Rotation + at.Position * set.Scale)
	part.Anchored = true
	part.Transparency = 1
	part.CastShadow = false
	part.CanTouch = false
	if step ~= nil then
		part:SetAttribute("Step", step)
	end
	part.Parent = set.Model
	set.Colliders += 1
	if set.Rest and (set.Parts + set.Colliders) % BATCH == 0 then
		set.Rest()
	end
	return part
end

-- How high the land lies at a place of the building's own.
function Place.Land(set: Set, x: number, z: number): number
	return if set.Ground then set.Ground(x, z) else 0
end

-- A mark for the game, such as a place where things may be found: an `Attachment` under `Anchor`, `at` in metres.
function Place.Mark(set: Set, name: string, at: CFrame, attributes: { [string]: any }?): Attachment
	local mark = Instance.new("Attachment")
	mark.Name = name
	mark.CFrame = at.Rotation + at.Position * set.Scale
	for key, value in attributes or {} :: { [string]: any } do
		mark:SetAttribute(key, value)
	end
	mark.Parent = set.Anchor
	return mark
end

-- A lamp that may burn: `kind` is "room" (somebody is in and the windows shine), "door", "post", "table", "pier", "fire" or
-- "tower". The kit makes no light. Whoever draws the night puts one there, see `IsleLamps`.
function Place.Lamp(set: Set, at: CFrame, kind: string)
	Place.Mark(set, "Lamp", at, { Lamp = kind })
end

-- A place where one stands on the walk in from the door and up the stairs. Their `Order` counts from 1.
function Place.Way(set: Set, at: CFrame)
	set.Ways += 1
	Place.Mark(set, "Way", at, { Order = set.Ways })
end

-- A place to look for things. `kind` says into what one looks: "crate", "chest", "shelf", "barrel", "table", "bed" and so on.
function Place.Loot(set: Set, at: CFrame, kind: string)
	Place.Mark(set, "Loot", at, { Loot = kind })
end

return Place
