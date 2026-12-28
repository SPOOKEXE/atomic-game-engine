--!strict
-- The sea of the coast: the engine's ocean with a swell, a pale floor under it that makes it turquoise, and spray where
-- a crest comes to a wall. What is white on the water is in `Lace`.

local Fracture = require(script.Parent.Fracture)
local Lace = require(script.Parent.Lace)
local Pace = require(script.Parent.Parent.TuftShow.Pace)
local Shapes = require(script.Parent.Parent.TuftNature.Shapes)
local Skins = require(script.Parent.Parent.TuftNature.Skins)

local Sea = {}

local chance = Fracture.Chance

export type Breaker = { At: Vector3, Out: Vector3, Strength: number }
type Spray = { Emitters: { { Emitter: ParticleEmitter, Most: number } }, Place: Vector3, Last: number }

-- What the sea does in a shot, as properties of its body.
type Mood = { [string]: any }
local MOODS: { [number]: Mood } = {
	-- A storm swell. The engine shares a fixed steepness out among the waves, so few of them come near breaking most often.
	[11] = { WaveHeight = 2.8, WaveCount = 4, WaveSteepness = 1, Roughness = 0.35, Color = Color3.fromRGB(30, 118, 106), Turbidity = 0.13 },
	-- Round waves and matt water: from above, the sun on a sharp or smooth crest is a long bright smear.
	[15] = { WaveHeight = 1.4, WaveCount = 8, WaveSteepness = 0.35, Roughness = 0.6, Color = Color3.fromRGB(22, 100, 96), Turbidity = 0.1 },
}

local LENGTH, DIRECTION, SPREAD, DEPTH = 17, 80, 42, 40

-- The waves of a shot, for what rides on them.
function Sea.Swell(shot: number): Lace.Swell
	local wanted = MOODS[shot]
	return {
		Height = wanted.WaveHeight, Count = wanted.WaveCount, Steepness = wanted.WaveSteepness,
		Length = LENGTH, Direction = DIRECTION, Spread = SPREAD, Depth = DEPTH,
	}
end

local body: WaterBody? = nil
local mood = 0

-- Puts the sea of a shot on. A cut hides the change.
local function change(shot: number)
	local sea, wanted = body, MOODS[shot]
	if sea ~= nil and wanted ~= nil and mood ~= shot then
		mood = shot
		for name, value in wanted do
			(sea :: any)[name] = value
		end
	end
end

function Sea.Water(at: CFrame, parent: Instance): WaterBody
	local sea = Instance.new("WaterBody")
	sea.Name = "Sea"
	sea.Shape = Enum.WaterShape.Ocean
	sea.CFrame = at
	sea.Size = Vector3.new(1, DEPTH, 1)
	sea.Density = 1025
	sea.WaveModel = Enum.WaterWaveModel.Swell
	sea.WaveLength = LENGTH
	-- From the open water into the canyon, a little aslant.
	sea.WaveDirection = DIRECTION
	sea.WaveSpread = SPREAD
	sea.WindSpeed = 9
	sea.Ripples = 1
	-- `Lace` makes the foam.
	sea.Foam = 0
	sea.ShoreFoamDepth = 0
	sea.WetShore = 1.6
	sea.Absorption = Color3.new(0.34, 0.052, 0.062)
	body, mood = sea, 0
	change(11)
	sea.Parent = parent
	return sea
end

-- A floor of pale sand and dark stones from `low` to `high` on the map, as deep as `depth` says.
function Sea.Floor(name: string, low: Vector2, high: Vector2, step: number, depth: (x: number, z: number) -> number, at: CFrame, parent: Instance)
	local columns, rows = math.ceil((high.X - low.X) / step), math.ceil((high.Y - low.Y) / step)
	local b = Shapes.New((columns + 1) * (rows + 1))
	for column = 0, columns do
		Pace.Work(rows * 2)
		for row = 0, rows do
			local x, z = low.X + column * step, low.Y + row * step
			local stones = math.clamp(math.noise(x * 0.11, z * 0.11, 4.2) * 3, 0, 1)
			local tone = Vector3.new(1.5, 1.75, 1.6):Lerp(Vector3.new(0.35, 0.4, 0.36), stones)
			Shapes.Point(b, Vector3.new(x, depth(x, z) + stones * 0.9, z), Vector3.yAxis, 0, 0, tone)
			Shapes.Row(b, 0, -1, 0, 0, 0)
		end
	end
	for column = 0, columns - 1 do
		for row = 0, rows - 1 do
			local first = column * (rows + 1) + row
			local beside = first + rows + 1
			Shapes.Triangle(b, first, first + 1, beside)
			Shapes.Triangle(b, first + 1, beside + 1, beside)
		end
	end
	Shapes.Part(name, Shapes.Finish(b, name, true), Skins.Make({ Skin = "Sand", Metres = 3, Points = true }), at, parent)
end

-- A puff of broken water: a clot of drops, thick in the middle and torn at the rim.
local function Puff(): string
	local side = 128
	local pixels = buffer.create(side * side * 4)
	local drops: { Vector3 } = {}
	for index = 1, 90 do
		local turn, far = chance(index, 1, 3) * 2 * math.pi, chance(index, 2, 3) ^ 0.7 * 0.44
		drops[index] = Vector3.new(0.5 + math.cos(turn) * far, 0.5 + math.sin(turn) * far, 0.006 + 0.02 * chance(index, 3, 3) ^ 3)
	end
	local thick = table.create(side * side, 0)
	for y = 0, side - 1 do
		for x = 0, side - 1 do
			local u, v = (x + 0.5) / side, (y + 0.5) / side
			local far = math.sqrt((u - 0.5) ^ 2 + (v - 0.5) ^ 2) * 2
			local torn = math.noise(u * 5, v * 5, 1.3) * 0.55 + math.noise(u * 12, v * 12, 4.1) * 0.35 + math.noise(u * 27, v * 27, 7.7) * 0.25
			thick[y * side + x + 1] = math.clamp((0.62 - far + torn) * 1.9, 0, 1) * math.clamp((1 - far) * 5, 0, 1)
		end
	end
	for _, drop in drops do
		local reach = math.ceil(drop.Z * side)
		local middleX, middleY = drop.X * side, drop.Y * side
		for y = math.floor(middleY) - reach, math.floor(middleY) + reach do
			for x = math.floor(middleX) - reach, math.floor(middleX) + reach do
				if x >= 0 and y >= 0 and x < side and y < side then
					local far = math.sqrt((x + 0.5 - middleX) ^ 2 + (y + 0.5 - middleY) ^ 2) / (drop.Z * side)
					local index = y * side + x + 1
					thick[index] = math.max(thick[index], math.clamp((1 - far) * 2.5, 0, 1))
				end
			end
		end
	end
	for index, value in thick do
		buffer.writeu32(pixels, (index - 1) * 4, 0x00ffffff + math.round(value * 255) * 0x1000000)
	end
	local image = Instance.new("EditableImage")
	image.Name = "CoastPuff"
	image.Parent = Skins.Store
	image:Resize(side, side)
	image:FromBuffer(pixels)
	return image.ContentId
end

local function source(name: string, size: Vector3, at: CFrame, parent: Instance): Part
	local box = Instance.new("Part")
	box.Name = name
	box.Anchored = true
	box.CanCollide = false
	box.CanTouch = false
	box.CanQuery = false
	box.CastShadow = false
	box.Transparency = 1
	box.Size = size
	box.CFrame = at
	box.Parent = parent
	return box
end

local function emitter(texture: string?, edit: (ParticleEmitter) -> ()): ParticleEmitter
	local one = Instance.new("ParticleEmitter")
	one.Shape = Enum.ParticleEmitterShape.Box
	one.ShapeStyle = Enum.ParticleEmitterShapeStyle.Volume
	one.LightInfluence = 1
	one.SoftParticles = true
	one.Color = ColorSequence.new(Color3.new(0.95, 0.98, 1))
	one.Rotation = NumberRange.new(0, 360)
	if texture then
		one.Texture = texture
	end
	edit(one)
	return one
end

local sprays: { Spray } = {}

-- Spray at the places where the swell meets rock.
function Sea.Breakers(breakers: { Breaker }, at: CFrame, parent: Instance)
	local puff = Puff()
	for _, breaker in breakers do
		local strength = breaker.Strength
		local place = at:PointToWorldSpace(breaker.At)
		-- Up the wall and a little back from it.
		local frame = CFrame.lookAlong(place, breaker.Out)
		local box = source("Breaker", Vector3.new(4.4, 0.3, 0.7), frame, parent)
		local burst = emitter(puff, function(one)
			one.Lifetime = NumberRange.new(0.5, 1)
			one.Speed = NumberRange.new(2.5 * strength, 6.5 * strength)
			one.SpreadAngle = Vector2.new(24, 24)
			one.Acceleration = Vector3.new(0, -9.5, 0) + breaker.Out * 1.6
			one.Drag = 0.5
			one.Size = NumberSequence.new(0.5 * strength, 2.1 * strength)
			one.Transparency = NumberSequence.new({
				NumberSequenceKeypoint.new(0, 0.25),
				NumberSequenceKeypoint.new(0.3, 0.5),
				NumberSequenceKeypoint.new(1, 1),
			})
			one.RotSpeed = NumberRange.new(-40, 40)
			one.Rate = 0
			one.MaxParticles = 90
			one.Parent = box
		end)
		local drops = emitter(nil, function(one)
			one.Lifetime = NumberRange.new(0.6, 1.3)
			one.Speed = NumberRange.new(4 * strength, 9 * strength)
			one.SpreadAngle = Vector2.new(34, 34)
			one.Acceleration = Vector3.new(0, -9.8, 0) + breaker.Out * 1.2
			one.Size = NumberSequence.new(0.1 * strength, 0.05 * strength)
			one.Transparency = NumberSequence.new(0.1, 0.7)
			one.Rate = 0
			one.MaxParticles = 220
			one.Parent = box
		end)
		table.insert(sprays, { Emitters = { { Emitter = burst, Most = 60 }, { Emitter = drops, Most = 130 } }, Place = place, Last = -1 })
	end
end

-- Fine drops that hang in the wind of the canyon and fly past the lens.
function Sea.Flecks(size: Vector3, at: CFrame, parent: Instance)
	local box = source("Flecks", size, at, parent)
	emitter(nil, function(one)
		one.Lifetime = NumberRange.new(1.4, 2.4)
		one.Speed = NumberRange.new(0.3, 1.2)
		one.SpreadAngle = Vector2.new(80, 80)
		one.Acceleration = Vector3.new(0.2, -0.5, 1.4)
		one.Size = NumberSequence.new(0.022, 0.012)
		one.Transparency = NumberSequence.new({
			NumberSequenceKeypoint.new(0, 1),
			NumberSequenceKeypoint.new(0.2, 0.35),
			NumberSequenceKeypoint.new(1, 1),
		})
		one.Rate = 420
		one.MaxParticles = 1000
		one.Parent = box
	end)
end

-- Puts the sea of the shot on and lets the spray fly where the water stands high at a wall. The sea keeps a clock of its own, and spray that kept the
-- shot's would burst where no wave is.
function Sea.Step(shot: number)
	change(shot)
	Lace.Step()
	local swell: number = if body then body.WaveHeight else 1
	for _, spray in sprays do
		local water = workspace:GetWaterAt(spray.Place)
		local high = if water then water.Height - water.RestHeight else 0
		local share = math.clamp((high - swell * 0.14) / (swell * 0.3), 0, 1)
		if math.abs(share - spray.Last) > 0.04 or (share == 0 and spray.Last ~= 0) then
			spray.Last = share
			for _, one in spray.Emitters do
				one.Emitter.Rate = one.Most * share
			end
		end
	end
end

return Sea
