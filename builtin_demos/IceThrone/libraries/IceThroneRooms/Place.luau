--!strict
-- Puts things into the palace by drawn metres: assets of the ice pack, plain blocks, and the unseen shapes people
-- walk on and against.

local Kit = require(script.Parent.Parent.IceThroneKit.Kit)
local Materials = require(script.Parent.Parent.IceThroneKit.Materials)

local Layout = require(script.Parent.Layout)
local Moods = require(script.Parent.Moods)

local SCALE = Layout.SCALE

local Place = {}

export type Options = {
	Size: number?, -- times its drawn size
	Stretch: Vector3?,
}

-- Anything that grows, hangs or stands small is not in the camera's way.
local SEE_PAST = "IgnorePoppercam"

-- Stands an asset of the ice pack at a place, turned by degrees about up.
function Place.Put(parent: Instance, asset: string, x: number, y: number, z: number, turned: number?, options: Options?): Model
	local chosen: Options = options or {}
	local model, parts = Kit.Place(`ice/{asset}`, Layout.At(x, y, z, turned), parent, {
		Scale = (chosen.Size or 1) * SCALE,
		Stretch = chosen.Stretch,
		Looks = Moods.Looks(asset),
		Name = asset,
	})
	Moods.Set(asset, parts :: any)
	return model
end

-- Lays pieces that are `long` metres along their own Z end to end between two places on a level line, stretched a little
-- so that they come out even.
function Place.Run(parent: Instance, asset: string, long: number, from: Vector3, to: Vector3)
	local way = to - from
	local count = math.max(1, math.round(way.Magnitude / long))
	local turned = math.deg(math.atan2(way.X, way.Z))
	for index = 1, count do
		local at = from + way * ((index - 0.5) / count)
		Place.Put(parent, asset, at.X, at.Y, at.Z, turned, { Stretch = Vector3.new(1, 1, way.Magnitude / count / long) })
	end
end

-- A plain block with a look, for what lies behind and under the carved things. Cylinders stand upright.
function Place.Block(parent: Instance, name: string, size: Vector3, at: Vector3, look: string, shape: Enum.PartType?): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Shape = shape or Enum.PartType.Block
	part.Size = size * SCALE
	part.CFrame = Layout.At(at.X, at.Y, at.Z)
	part.Anchored, part.CanCollide, part.CanQuery, part.CanTouch = true, false, false, false
	Materials.Apply(part, look)
	part.Parent = parent
	return part
end

-- A shape nobody sees that bodies meet. It is not transparent but hidden, because the player's camera looks through
-- what is transparent. `small` ones the camera passes all the same.
function Place.Solid(parent: Instance, name: string, size: Vector3, frame: CFrame, shape: Enum.PartType?, small: boolean?): Part
	local part = Instance.new("Part")
	part.Name = name
	part.Shape = shape or Enum.PartType.Block
	part.Size = size * SCALE
	part.CFrame = frame
	part.Anchored, part.CanTouch = true, false
	part.Visible, part.CastShadow = false, false
	part.Parent = parent
	if small then
		part:AddTag(SEE_PAST)
	end
	return part
end

function Place.Folder(parent: Instance, name: string): Folder
	local folder = Instance.new("Folder")
	folder.Name = name
	folder.Parent = parent
	return folder
end

return Place
