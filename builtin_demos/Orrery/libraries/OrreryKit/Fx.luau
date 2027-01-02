--!strict
-- Light, particles and bolts for the spells, in few words. Everything goes under a part or attachment that is given.

local Shapes = require(script.Parent.Shapes)

local Fx = {}

local function Picture(name: string): string
	return `demoassets/Orrery/image/fx/{name}.atex`
end
Fx.Picture = Picture

-- A curve of numbers: time, value, time, value ...
function Fx.Curve(...: number): NumberSequence
	local given = { ... }
	local keys = {}
	for index = 1, #given, 2 do
		table.insert(keys, NumberSequenceKeypoint.new(given[index], given[index + 1]))
	end
	return NumberSequence.new(keys)
end

-- A run of colours, evenly spaced.
function Fx.Hues(...: Color3): ColorSequence
	local given = { ... }
	local keys = {}
	for index, colour in given do
		table.insert(keys, ColorSequenceKeypoint.new((index - 1) / math.max(#given - 1, 1), colour))
	end
	return if #given == 1 then ColorSequence.new(given[1]) else ColorSequence.new(keys)
end

export type Kind = { [string]: any }

-- What each kind of particle starts from; a spell names only what is different.
local KINDS: { [string]: Kind } = {
	-- Points of light that drift.
	Mote = { Texture = "glow", Additive = true, Size = { 0, 0, 0.2, 1, 1, 0 }, Scale = 0.05, Lifetime = NumberRange.new(1, 2.4), Speed = NumberRange.new(0.1, 0.5), SpreadAngle = Vector2.new(180, 180), NoiseStrength = 0.6, NoiseFrequency = 0.6 },
	-- Hot specks that fly and fall.
	Spark = { Texture = "streak", Additive = true, Size = { 0, 1, 1, 0 }, Scale = 0.10, Squash = { 0, 1.2, 1, 0.4 }, Lifetime = NumberRange.new(0.4, 1.3), Speed = NumberRange.new(3, 11), SpreadAngle = Vector2.new(60, 60), Acceleration = Vector3.new(0, -7, 0), Drag = 1.2, Orientation = Enum.ParticleOrientation.VelocityParallel },
	Star = { Texture = "flare", Additive = true, Size = { 0, 0, 0.15, 1, 1, 0 }, Scale = 0.22, Lifetime = NumberRange.new(0.6, 1.6), Speed = NumberRange.new(0.2, 1.2), SpreadAngle = Vector2.new(180, 180), Flicker = 0.5, FlickerRate = 9 },
	Smoke = { Texture = "puff", FlipbookLayout = Enum.ParticleFlipbookLayout.Grid4x4, FlipbookMode = Enum.ParticleFlipbookMode.Random, FlipbookFramerate = NumberRange.new(0), FlipbookStartRandom = true, Size = { 0, 0.35, 1, 1 }, Scale = 2, Clear = { 0, 1, 0.12, 0.45, 1, 1 }, Lifetime = NumberRange.new(1.6, 3.4), Speed = NumberRange.new(0.6, 2.4), SpreadAngle = Vector2.new(180, 40), Drag = 1.4, LightInfluence = 0.8, RotSpeed = NumberRange.new(-22, 22), Rotation = NumberRange.new(0, 360), DepthFade = 0.6 },
	Fire = { Texture = "flame", Additive = true, FlipbookLayout = Enum.ParticleFlipbookLayout.Grid4x4, FlipbookMode = Enum.ParticleFlipbookMode.OneShot, Size = { 0, 0.5, 0.4, 1, 1, 0.8 }, Scale = 1, Lifetime = NumberRange.new(0.5, 1.0), Speed = NumberRange.new(0.6, 1.8), SpreadAngle = Vector2.new(14, 14), Orientation = Enum.ParticleOrientation.FacingCameraWorldUp, DepthFade = 0.2 },
	Ring = { Texture = "ring", Additive = true, Size = { 0, 0.1, 1, 1 }, Scale = 4, Clear = { 0, 0.1, 1, 1 }, Lifetime = NumberRange.new(0.5), Speed = NumberRange.new(0), Rate = 0 },
	Glow = { Texture = "glow", Additive = true, Size = { 0, 1, 1, 0.6 }, Scale = 3, Clear = { 0, 0, 1, 1 }, Lifetime = NumberRange.new(0.35), Speed = NumberRange.new(0), Rate = 0 },
	Wisp = { Texture = "wisp", Additive = true, Size = { 0, 0.4, 1, 1 }, Scale = 0.8, Clear = { 0, 1, 0.25, 0.4, 1, 1 }, Lifetime = NumberRange.new(0.8, 1.6), Speed = NumberRange.new(0.5, 2), Rotation = NumberRange.new(0, 360), RotSpeed = NumberRange.new(-60, 60) },
	Moth = { Texture = "moth", FlipbookLayout = Enum.ParticleFlipbookLayout.Grid2x2, FlipbookMode = Enum.ParticleFlipbookMode.Loop, FlipbookFramerate = NumberRange.new(16, 26), FlipbookStartRandom = true, Additive = true, Size = { 0, 0, 0.1, 1, 0.9, 1, 1, 0 }, Scale = 0.16, Lifetime = NumberRange.new(3, 6), Speed = NumberRange.new(0.4, 1.6), Orientation = Enum.ParticleOrientation.VelocityParallel, NoiseStrength = 2.6, NoiseFrequency = 0.5, NoiseScrollSpeed = 0.4, Drag = 0.5 },
	Chip = { Mesh = "demoassets/Orrery/mesh/set/shard1__Rock.amesh", Size = { 0, 1, 0.8, 1, 1, 0 }, Scale = 0.2, Lifetime = NumberRange.new(0.9, 2.2), Speed = NumberRange.new(4, 12), SpreadAngle = Vector2.new(50, 50), Acceleration = Vector3.new(0, -12, 0), Rotation = NumberRange.new(0, 360), RotSpeed = NumberRange.new(-420, 420), LightInfluence = 1, MeshRoughness = 0.9, Rate = 0 },
}

-- An emitter of a kind. `changes` take the place of what the kind says: `Scale` multiplies sizes, `Size`, `Squash` and
-- `Clear` are curves as flat lists, `Color` is a colour or a run of them.
function Fx.Emit(parent: Instance, kind: string, changes: Kind?): ParticleEmitter
	local all: Kind = table.clone(KINDS[kind])
	for key, value in changes or {} :: Kind do
		all[key] = value
	end
	local emitter = Instance.new("ParticleEmitter")
	local scale = all.Scale or 1
	for key, value in all do
		if key == "Size" then
			local sized = table.clone(value)
			for index = 2, #sized, 2 do
				sized[index] *= scale
			end
			emitter.Size = Fx.Curve(table.unpack(sized))
		elseif key == "Clear" then
			emitter.Transparency = Fx.Curve(table.unpack(value))
		elseif key == "Squash" then
			emitter.Squash = Fx.Curve(table.unpack(value))
		elseif key == "Texture" then
			emitter.Texture = Picture(value)
		elseif key == "Color" then
			emitter.Color = if typeof(value) == "Color3" then ColorSequence.new(value) else value
		elseif key ~= "Scale" then
			(emitter :: any)[key] = value
		end
	end
	emitter.Parent = parent
	return emitter
end

function Fx.Light(parent: Instance, colour: Color3, bright: number, range: number, shadows: boolean?): PointLight
	local light = Instance.new("PointLight")
	light.Color = colour
	light.Brightness = bright
	light.Range = range
	light.Shadows = shadows == true
	light.Parent = parent
	return light
end

-- A streak of light behind a part that flies along its Z: two ribbons across each other, so it is seen from every side.
function Fx.Streak(part: BasePart, wide: number, long: number, colour: ColorSequence): { Trail }
	local trails: { Trail } = {}
	for index, side in { Vector3.xAxis, Vector3.yAxis } do
		local a, b = Instance.new("Attachment"), Instance.new("Attachment")
		a.Position, b.Position = side * wide / 2, side * -wide / 2
		a.Parent, b.Parent = part, part
		local trail = Instance.new("Trail")
		trail.Attachment0, trail.Attachment1 = a, b
		trail.Lifetime = long
		trail.Additive = true
		trail.Texture = Picture("glow")
		trail.Color = colour
		trail.Transparency = Fx.Curve(0, 0, 0.3, 0.45, 1, 1)
		trail.MinLength = 0.02
		trail.Enabled = false
		trail.Parent = part
		trails[index] = trail
	end
	return trails
end

-- ---- bolts: a jagged line of light that jumps -------------------------------------------------------------------

export type Bolt = { Points: { Attachment }, Beams: { Beam }, Wide: number, Bright: number }

function Fx.Bolt(parent: Instance, colour: Color3, wide: number, pieces: number): Bolt
	local mount = Shapes.Mount(CFrame.identity, parent)
	local points: { Attachment } = {}
	local beams: { Beam } = {}
	for index = 0, pieces do
		local point = Instance.new("Attachment")
		point.Parent = mount
		points[index + 1] = point
		if index > 0 then
			local beam = Instance.new("Beam")
			beam.Attachment0 = points[index]
			beam.Attachment1 = point
			beam.Texture = Picture("bolt")
			beam.TextureLength = 1
			beam.Additive = true
			beam.FaceCamera = true
			beam.Color = ColorSequence.new(colour)
			beam.Width0 = wide
			beam.Width1 = wide
			beam.Enabled = false
			beam.Parent = mount
			beams[index] = beam
		end
	end
	return { Points = points, Beams = beams, Wide = wide, Bright = 0 }
end

-- Lays a bolt from one place to another. `jag` is how far it strays, a share of its length; `bright` 0 puts it out. The
-- same `seed` gives the same path.
function Fx.Strike(bolt: Bolt, from: Vector3, to: Vector3, jag: number, bright: number, seed: number)
	local count = #bolt.Beams
	local on = bright > 0.02
	if on then
		local way = to - from
		local long = way.Magnitude
		local ahead = if long > 1e-3 then way / long else Vector3.yAxis
		local side = ahead:Cross(if math.abs(ahead.Y) > 0.9 then Vector3.xAxis else Vector3.yAxis).Unit
		local up = ahead:Cross(side)
		local random = Random.new(math.floor(seed * 7919) % 100000 + 1)
		local offs: { Vector2 } = table.create(count + 1, Vector2.zero)
		-- Halves of halves: each split strays half as far as the last one.
		local span, stray = count, jag * long
		while span >= 2 do
			local half = span // 2
			for index = 0, count - span, span do
				local a, b = offs[index + 1], offs[index + span + 1]
				offs[index + half + 1] = (a + b) / 2 + Vector2.new(random:NextNumber(-1, 1), random:NextNumber(-1, 1)) * stray
			end
			span = half
			stray *= 0.52
		end
		for index, point in bolt.Points do
			local off = offs[index]
			point.Position = from + way * ((index - 1) / count) + side * off.X + up * off.Y
		end
	end
	for index, beam in bolt.Beams do
		beam.Enabled = on
		if on then
			local thin = 1 - 0.45 * index / count
			beam.Width0 = bolt.Wide * bright * thin
			beam.Width1 = bolt.Wide * bright * thin
		end
	end
	bolt.Bright = bright
end

return Fx
