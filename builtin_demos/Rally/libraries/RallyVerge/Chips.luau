--!strict
-- The small things that fly for half a second when a fence is hit: splinters of a post that snaps, drops off wires that tear.
--
-- They are drawn like the clods that the tyres throw, so that no shader is built at the moment of a hit.

local Chips = {}

-- So many places can be hit within one lifetime before the first is used again.
local PLACES = 6
local SPLINTERS, DROPS = 11, 30

type Place = { Part: Part, Splinters: ParticleEmitter, Drops: ParticleEmitter }
local places: { Place } = {}
local last = 0

local function Emitter(part: Part, name: string, colour: Color3, size: number, squash: number, lives: NumberRange): ParticleEmitter
	local made = Instance.new("ParticleEmitter")
	made.Name = name
	made.Rate = 0
	made.EmissionDirection = Enum.NormalId.Front
	made.LightInfluence, made.LightEmission = 1, 0
	made.Mesh = "engine.Cube"
	made.MeshCastShadow = false
	made.MeshMaxDistance = 60
	made.MeshRoughness = 0.6
	made.Color = ColorSequence.new(colour)
	made.Size = NumberSequence.new({ NumberSequenceKeypoint.new(0, size), NumberSequenceKeypoint.new(0.85, size), NumberSequenceKeypoint.new(1, 0) })
	made.Squash = NumberSequence.new(squash)
	made.Lifetime = lives
	made.Acceleration = Vector3.new(0, -9.8, 0)
	made.MaxParticles = 60
	made.Parent = part
	return made
end

function Chips.Make(parent: Instance)
	table.clear(places)
	for index = 1, PLACES do
		local part = Instance.new("Part")
		part.Name = "Chips"
		part.Anchored = true
		part.CanCollide, part.CanQuery, part.CanTouch, part.CastShadow = false, false, false, false
		part.Transparency = 1
		part.Parent = parent
		local splinters = Emitter(part, "Splinters", Color3.fromRGB(150, 124, 88), 0.05, 1.7, NumberRange.new(0.35, 0.75))
		splinters.RotSpeed = NumberRange.new(-900, 900)
		splinters.SpreadAngle = Vector2.new(32, 42)
		local drops = Emitter(part, "Drops", Color3.fromRGB(176, 186, 190), 0.016, 0.5, NumberRange.new(0.25, 0.55))
		drops.MeshRoughness = 0.15
		drops.SpreadAngle = Vector2.new(60, 50)
		places[index] = { Part = part, Splinters = splinters, Drops = drops }
	end
end

local function Next(): Place
	last = last % PLACES + 1
	return places[last]
end

-- A post snapped at `at` and what hit it goes along `way` at `speed`.
function Chips.Splinters(at: Vector3, way: Vector3, speed: number)
	local place = Next()
	place.Part.Size = Vector3.new(0.12, 0.35, 0.12)
	-- They leave a little upwards, or the grass would swallow them.
	place.Part.CFrame = CFrame.lookAt(at, at + way + Vector3.yAxis * 0.45)
	place.Splinters.Speed = NumberRange.new(speed * 0.35, speed * 0.95)
	place.Splinters:Emit(SPLINTERS)
end

-- Wires that hung from `from` to `to` tore, and shake off the rain that hung on them.
function Chips.Drops(from: Vector3, to: Vector3, way: Vector3, speed: number)
	local place = Next()
	local line = (to - from) * Vector3.new(1, 0, 1)
	local ahead = line:Cross(Vector3.yAxis).Unit
	if ahead:Dot(way) < 0 then
		ahead = -ahead
	end
	local middle = (from + to) * 0.5 + Vector3.yAxis * 0.7
	place.Part.Size = Vector3.new(line.Magnitude, 0.8, 0.06)
	place.Part.CFrame = CFrame.lookAt(middle, middle + ahead)
	place.Drops.Speed = NumberRange.new(0.6, 1.2 + speed * 0.2)
	place.Drops:Emit(DROPS)
end

return Chips
