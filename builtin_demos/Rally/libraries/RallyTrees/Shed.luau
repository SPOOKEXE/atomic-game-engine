--!strict
-- What a tree loses when it is hit and when it lands: needles or leaves, bark, and the rain that hung in its crown. All
-- small and dark, and all of it falls.

local Shed = {}

type Emitters = { Crown: Part, Foot: Part, Needles: ParticleEmitter, Leaves: ParticleEmitter, Rain: ParticleEmitter, Bark: ParticleEmitter, Chips: ParticleEmitter }
local made: Emitters? = nil
-- Metres above the ground from which it falls at least: over the car's roof, which is past before it comes down.
local OVER = 2.7

local function Box(parent: Instance, name: string): Part
	local box = Instance.new("Part")
	box.Name = name
	box.Anchored = true
	box.CanCollide, box.CanQuery, box.CanTouch, box.CastShadow = false, false, false, false
	box.Transparency = 1
	box.Size = Vector3.one
	box.Parent = parent
	return box
end

local function Fade(...: number): NumberSequence
	local keys, values = {}, { ... }
	for index = 1, #values, 2 do
		table.insert(keys, NumberSequenceKeypoint.new(values[index], values[index + 1]))
	end
	return NumberSequence.new(keys)
end

-- Little solid pieces that tumble down.
local function Pieces(parent: Instance, name: string, near: Color3, far: Color3, size: number, squash: number, most: number): ParticleEmitter
	local one = Instance.new("ParticleEmitter")
	one.Name = name
	one.Rate = 0
	one.LightInfluence, one.LightEmission = 1, 0
	one.Mesh = "engine.Cube"
	one.MeshCastShadow = false
	one.MeshMaxDistance = 70
	one.MeshRoughness = 0.8
	one.Color = ColorSequence.new(near, far)
	one.Size = Fade(0, size, 0.8, size, 1, 0)
	one.Squash = Fade(0, squash, 1, squash)
	one.RotSpeed = NumberRange.new(-260, 260)
	one.Rotation = NumberRange.new(0, 360)
	one.SpreadAngle = Vector2.new(180, 180)
	one.MaxParticles = most
	one.Parent = parent
	return one
end

function Shed.Build(parent: Instance)
	local crown, foot = Box(parent, "RallyCrown"), Box(parent, "RallyFoot")
	local needles = Pieces(crown, "Needles", Color3.fromRGB(22, 30, 14), Color3.fromRGB(32, 28, 15), 0.012, 1.8, 700)
	needles.Lifetime = NumberRange.new(0.8, 1.9)
	needles.Speed = NumberRange.new(0.2, 1.6)
	needles.Acceleration = Vector3.new(0, -5, 0)
	needles.Drag = 1.6
	local leaves = Pieces(crown, "Leaves", Color3.fromRGB(40, 43, 16), Color3.fromRGB(52, 40, 16), 0.017, -0.94, 600)
	leaves.Lifetime = NumberRange.new(1, 2)
	leaves.Speed = NumberRange.new(0.3, 1.8)
	leaves.Acceleration = Vector3.new(0, -3.2, 0)
	leaves.Drag = 2.2
	-- Drops are dark specks as well: they hang before the wood.
	local rain = Pieces(crown, "Rain", Color3.fromRGB(58, 64, 66), Color3.fromRGB(58, 64, 66), 0.008, 1.5, 700)
	rain.Lifetime = NumberRange.new(0.7, 1.4)
	rain.Speed = NumberRange.new(0.2, 1.2)
	rain.Acceleration = Vector3.new(0, -9.8, 0)
	local bark = Pieces(foot, "Bark", Color3.fromRGB(38, 28, 19), Color3.fromRGB(20, 16, 12), 0.026, 0.6, 160)
	bark.Lifetime = NumberRange.new(0.3, 0.75)
	bark.Acceleration = Vector3.new(0, -9.8, 0)
	local chips = Pieces(foot, "Chips", Color3.fromRGB(128, 98, 62), Color3.fromRGB(98, 72, 44), 0.022, 1, 240)
	chips.Lifetime = NumberRange.new(0.3, 0.8)
	chips.Acceleration = Vector3.new(0, -9.8, 0)
	for _, one in { bark, chips } do
		one.EmissionDirection = Enum.NormalId.Front
		one.SpreadAngle = Vector2.new(16, 28)
	end
	made = { Crown = crown, Foot = foot, Needles = needles, Leaves = leaves, Rain = rain, Bark = bark, Chips = chips }
end

-- `share` of the most that a crown gives, over the piece of it that lies between two places.
local function Shake(from: Vector3, to: Vector3, wide: number, share: number, leaves: boolean)
	local held = made
	if held == nil then
		return
	end
	local along = to - from
	held.Crown.Size = Vector3.new(wide, math.max(along.Magnitude, 0.5), wide)
	held.Crown.CFrame = CFrame.lookAt((from + to) / 2, to, if math.abs(along.Unit.Y) > 0.9 then Vector3.xAxis else Vector3.yAxis) * CFrame.Angles(math.pi / 2, 0, 0)
	if leaves then
		held.Leaves:Emit(math.ceil(280 * share))
	else
		held.Needles:Emit(math.ceil(340 * share))
	end
	held.Rain:Emit(math.ceil(300 * share))
end

-- The hit: a jerk goes through the crown, and bark flies off the foot.
function Shed.Snap(at: Vector3, way: Vector3, speed: number, tall: number, radius: number, leaves: boolean)
	local size = math.clamp(tall / 18, 0.15, 1)
	-- Ahead of the car, or its camera drives through them.
	local off = at + way * (1.5 + tall * 0.12)
	local low = math.max(tall * 0.12, OVER)
	Shake(off + Vector3.new(0, low, 0), off + Vector3.new(0, math.max(tall * 0.5, low + 0.5), 0), 0.6 + tall * 0.14, size, leaves)
	local held = made
	if held ~= nil then
		held.Foot.Size = Vector3.new(radius * 2.4, 0.5, radius * 2.4)
		-- Ahead and up, as fast as the car comes: what flew slower would be in its cabin.
		local from = at + Vector3.new(0, 0.5, 0) + way * (radius * 2)
		held.Foot.CFrame = CFrame.lookAt(from, from + way + Vector3.new(0, 0.45, 0))
		held.Bark.Speed = NumberRange.new(speed, speed * 1.4)
		held.Chips.Speed = NumberRange.new(speed, speed * 1.6)
		held.Bark:Emit(math.ceil(8 + 260 * radius))
		held.Chips:Emit(math.ceil(14 + 420 * radius))
	end
end

function Shed.Land(at: Vector3, way: Vector3, tall: number, radius: number, leaves: boolean)
	local size = math.clamp(tall / 18, 0.15, 1)
	local lift = Vector3.new(0, 0.7, 0)
	Shake(at + way * (tall * 0.3) + lift, at + way * (tall * 0.9) + lift, 0.6 + tall * 0.12, size, leaves)
end

return Shed
