--!strict
-- Places the assets of DemoAssets/ice and DemoAssets/queen by name. `Kit.Place("ice/pillar", CFrame.new(4, 0, 0), hall)`
-- stands the asset's own origin on that frame, as it was modelled in Blender.

local Manifest = require(script.Parent.Manifest)
local Materials = require(script.Parent.Materials)

export type Options = {
	Scale: number?,
	Stretch: Vector3?, -- along the asset's own axes, so a wall bay can fill an uneven gap
	Name: string?,
	Collide: Enum.ShapeKind?, -- off unless asked for; invisible walls carry most collisions
	Looks: { [string]: string }?, -- wears another look: { Ice = "IceDark" }
}

local Kit = {}

-- Whether the pack holds this asset yet.
function Kit.Has(asset: string): boolean
	return Manifest[asset] ~= nil
end

-- The asset's box in its own axes, at scale 1: its middle and its size.
function Kit.Bounds(asset: string): (Vector3, Vector3)
	local pieces = assert(Manifest[asset], `no asset named '{asset}'`)
	local low, high = Vector3.new(math.huge, math.huge, math.huge), Vector3.new(-math.huge, -math.huge, -math.huge)
	for _, piece in pieces do
		low = low:Min(piece.Middle - piece.Size / 2)
		high = high:Max(piece.Middle + piece.Size / 2)
	end
	return (low + high) / 2, high - low
end

-- Builds the asset and answers its folder and its parts by look.
function Kit.Place(asset: string, frame: CFrame, parent: Instance, options: Options?): (Model, { [string]: MeshPart })
	local pieces = assert(Manifest[asset], `no asset named '{asset}'`)
	local chosen: Options = options or {}
	local scale = (chosen.Stretch or Vector3.one) * (chosen.Scale or 1)
	local model = Instance.new("Model")
	model.Name = chosen.Name or asset
	local parts: { [string]: MeshPart } = {}
	for _, piece in pieces do
		local part = Instance.new("MeshPart")
		part.Name = piece.Material
		part.MeshId = piece.Mesh
		part.Size = piece.Size * scale
		part.CFrame = frame * CFrame.new(piece.Middle * scale)
		part.Anchored = true
		part.CanCollide = chosen.Collide ~= nil
		part.CanQuery = chosen.Collide ~= nil
		part.CanTouch = false
		if chosen.Collide then
			part.CollisionShape = chosen.Collide
		end
		local looks = chosen.Looks
		Materials.Apply(part, looks and looks[piece.Material] or piece.Material)
		part.Parent = model
		parts[piece.Material] = part
	end
	model.Parent = parent
	return model, parts
end

return Kit
