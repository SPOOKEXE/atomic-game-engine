--!native
--!strict
--!optimize 2
-- Many copies of a few meshes in one `InstanceGroup`, written again whenever they move.

local ReplicatedStorage = game:GetService("ReplicatedStorage")

local Mesh = require(script.Parent.Mesh)

local Swarm = {}
Swarm.__index = Swarm

-- Bytes of a point, as the engine's guide to instance groups has them, and the mesh that is not drawn.
local POINT = 48
local HIDDEN = 0xFFFFFFFF

export type Swarm = typeof(setmetatable(
	{} :: { Group: InstanceGroup, Points: buffer, Count: number, _middles: { Vector3 }, _dirty: boolean },
	Swarm
))

export type Kind = { Shape: Mesh.Shape, Material: Material, Shade: boolean?, Clear: boolean?, LightInfluence: number? }

function Swarm.new(name: string, count: number, kinds: { Kind }, parent: Instance): Swarm
	local group = Instance.new("InstanceGroup")
	group.Name = name
	local folder = Instance.new("Folder")
	folder.Name = `{name}Templates`
	folder.Parent = ReplicatedStorage
	local middles = {}
	for index, kind in kinds do
		local part = Mesh.Part(`{name}{index}`, kind.Shape, kind.Material, CFrame.identity)
		part.CastShadow = kind.Shade == true
		if kind.Clear then
			part.Transparency = 0.01
		end
		part.Parent = folder
		local mesh = Instance.new("InstanceMesh")
		mesh.Name = part.Name
		mesh.Template = part
		mesh.Index = index
		mesh.Parent = group
		middles[index] = (kind.Shape.High + kind.Shape.Low) / 2
	end
	local points = buffer.create(count * POINT)
	for index = 0, count - 1 do
		buffer.writeu32(points, index * POINT + 40, HIDDEN)
	end
	group.Parent = parent
	local self = setmetatable({ Group = group, Points = points, Count = count, _middles = middles, _dirty = true }, Swarm)
	return self
end

-- Puts copy `index`, from 1, of mesh `kind` where the mesh's own zero is at `at`.
function Swarm.Put(self: Swarm, index: number, kind: number, at: CFrame, scale: Vector3?, colour: Color3?, value: number?)
	local offset = (index - 1) * POINT
	local points = self.Points
	local grow = scale or Vector3.one
	local place = at:PointToWorldSpace(self._middles[kind] * grow)
	local axis, angle = at:ToAxisAngle()
	local turn = axis * math.sin(angle * 0.5) * (if math.cos(angle * 0.5) < 0 then -1 else 1)
	buffer.writef32(points, offset, place.X)
	buffer.writef32(points, offset + 4, place.Y)
	buffer.writef32(points, offset + 8, place.Z)
	buffer.writef32(points, offset + 12, turn.X)
	buffer.writef32(points, offset + 16, turn.Y)
	buffer.writef32(points, offset + 20, turn.Z)
	buffer.writef32(points, offset + 24, grow.X)
	buffer.writef32(points, offset + 28, grow.Y)
	buffer.writef32(points, offset + 32, grow.Z)
	local tint = colour or Color3.new(1, 1, 1)
	buffer.writeu8(points, offset + 36, math.clamp(math.round(tint.R * 255), 1, 255))
	buffer.writeu8(points, offset + 37, math.clamp(math.round(tint.G * 255), 1, 255))
	buffer.writeu8(points, offset + 38, math.clamp(math.round(tint.B * 255), 1, 255))
	buffer.writeu8(points, offset + 39, 255)
	buffer.writeu32(points, offset + 40, kind)
	buffer.writef32(points, offset + 44, math.clamp(value or 0, 0, 1))
	self._dirty = true
end

function Swarm.Hide(self: Swarm, index: number)
	local offset = (index - 1) * POINT + 40
	if buffer.readu32(self.Points, offset) ~= HIDDEN then
		buffer.writeu32(self.Points, offset, HIDDEN)
		self._dirty = true
	end
end

-- Only the name of the mesh, for a copy that stays where it is.
function Swarm.Swap(self: Swarm, index: number, kind: number)
	local offset = (index - 1) * POINT + 40
	if buffer.readu32(self.Points, offset) ~= kind then
		buffer.writeu32(self.Points, offset, kind)
		self._dirty = true
	end
end

function Swarm.Value(self: Swarm, index: number, value: number)
	buffer.writef32(self.Points, (index - 1) * POINT + 44, math.clamp(value, 0, 1))
	self._dirty = true
end

-- Hands the points to the engine if any changed.
function Swarm.Show(self: Swarm)
	if self._dirty then
		self._dirty = false
		if not self.Group:SetPoints(self.Points) then
			warn(`{self.Group.Name}: the points were refused`)
		end
	end
end

return Swarm
