--!strict
-- The brook of the large island: a pool on its top, a run to the rim, and a fall that the air tears to mist long before
-- it could land. `source/make.py` digs the bed, and its numbers are those of `POOL` here.
--
--   IslandFalls.Pour(folder, home)                     -- pool, run and fall, in the frame of the island "great"
--   IslandFalls.Veil(folder, rim, out, 40, 0.6)        -- only what is left of a fall seen from afar
local IslandFalls = {}

local POOL = { Middle = Vector3.new(-7, -0.72, 5), Radius = 5.2, Way = Vector3.new(-14, 0, 8).Unit }
-- Metres along the way from the middle of the pool, height, width, depth and speed.
local RUN: { { number } } = {
	{ 3, -0.72, 3.4, 0.6, 0.4 }, { 8, -0.76, 2.8, 0.5, 0.8 }, { 13, -0.86, 2.4, 0.35, 1.2 }, { 16, -1.0, 2.2, 0.2, 1.8 }, { 17, -1.25, 1.9, 0.08, 2.4 },
}

local function water(name: string, shape: Enum.WaterShape): WaterBody
	local body = Instance.new("WaterBody")
	body.Name = name
	body.Shape = shape
	-- Clear water over dark stone, as in the falls of `WildForest`.
	body.Absorption = Color3.new(0.46, 0.125, 0.085)
	body.Color = Color3.fromRGB(12, 62, 74)
	body.Turbidity = 0.07
	body.ShoreFoamDepth = 0.05
	body.Caustics = 0.8
	body.WaveModel = Enum.WaterWaveModel.Swell
	body.WaveHeight = 0.02
	body.WaveLength = 1.5
	body.ShoreFade = 0.7
	body.Spray = 0
	return body
end

local function source(name: string, frame: CFrame, size: Vector3, parent: Instance): ParticleEmitter
	local part = Instance.new("Part")
	part.Name = name
	part.Size = size
	part.CFrame = frame
	part.Anchored = true
	part.Transparency = 1
	part.CanCollide, part.CanTouch, part.CanQuery, part.CastShadow = false, false, false, false
	part.Parent = parent
	local emitter = Instance.new("ParticleEmitter")
	emitter.Texture = "engine.Spray"
	emitter.FlipbookLayout = Enum.ParticleFlipbookLayout.Grid4x4
	emitter.FlipbookMode = Enum.ParticleFlipbookMode.OneShot
	emitter.EmissionDirection = Enum.NormalId.Bottom
	emitter.Shape = Enum.ParticleEmitterShape.Box
	emitter.Rotation = NumberRange.new(0, 360)
	emitter.RotSpeed = NumberRange.new(-25, 25)
	emitter.LightInfluence = 1
	emitter.Color = ColorSequence.new(Color3.new(0.86, 0.9, 0.94))
	emitter.DepthFade = 0.6
	emitter.Parent = part
	return emitter
end

-- What falls as drops and ends as mist, from a place on a rim.
--
-- @param out  Which way it leaves the rock.
-- @param deep Metres until nothing is left of it.
-- @param full 1 is a brook, less a trickle.
function IslandFalls.Veil(parent: Instance, from: Vector3, out: Vector3, deep: number, full: number)
	local flat = Vector3.new(out.X, 0, out.Z).Unit
	local frame = CFrame.lookAlong(from, flat)
	-- Drops soon fall no faster than the air lets them: some ten metres a second.
	local lasts = deep / 9.5
	local drops = source("Drops", frame, Vector3.new(1.7 * full + 0.3, 0.3, 0.4), parent)
	drops.Rate = 150 * full
	drops.Lifetime = NumberRange.new(lasts * 0.55, lasts)
	drops.Speed = NumberRange.new(0.5, 7)
	drops.SpreadAngle = Vector2.new(5, 5)
	drops.Acceleration = flat * 0.9 + Vector3.new(0, -9.8, 0)
	drops.Drag = 0.9
	drops.Size = NumberSequence.new({ NumberSequenceKeypoint.new(0, 1.1, 0.4), NumberSequenceKeypoint.new(0.4, 2.1, 0.8), NumberSequenceKeypoint.new(1, 4.6, 1.6) })
	drops.Transparency = NumberSequence.new({ NumberSequenceKeypoint.new(0, 0.3), NumberSequenceKeypoint.new(0.12, 0.62), NumberSequenceKeypoint.new(0.35, 0.82), NumberSequenceKeypoint.new(0.65, 0.93), NumberSequenceKeypoint.new(1, 1) })
	local mist = source("Mist", frame - Vector3.new(0, deep * 0.35, 0) + flat * 2, Vector3.new(3, deep * 0.5, 3), parent)
	mist.Rate = 9 * full
	mist.Lifetime = NumberRange.new(4, 7)
	mist.Speed = NumberRange.new(1, 4)
	mist.SpreadAngle = Vector2.new(35, 35)
	mist.Drag = 0.5
	mist.Acceleration = Vector3.new(0.5, -0.8, 0.2)
	mist.Size = NumberSequence.new({ NumberSequenceKeypoint.new(0, 3, 1), NumberSequenceKeypoint.new(1, 10, 3) })
	mist.Transparency = NumberSequence.new({ NumberSequenceKeypoint.new(0, 1), NumberSequenceKeypoint.new(0.3, 0.9), NumberSequenceKeypoint.new(1, 1) })
end

function IslandFalls.Pour(parent: Instance, home: CFrame)
	local pool = water("Pool", Enum.WaterShape.Ellipse)
	pool.Size = Vector3.new(POOL.Radius * 2.5, 2, POOL.Radius * 2.5)
	pool.CFrame = home * CFrame.new(POOL.Middle)
	pool.Ripples = 1.2
	pool.Parent = parent
	local brook = water("Brook", Enum.WaterShape.River)
	brook.FoamColor = Color3.fromRGB(178, 190, 200)
	for index, step in RUN do
		local point = Instance.new("WaterPoint")
		point.Name = string.format("%03d", index)
		point.Position = home:PointToWorldSpace(POOL.Middle * Vector3.new(1, 0, 1) + POOL.Way * step[1] + Vector3.new(0, step[2], 0))
		point.Width, point.Depth, point.Speed = step[3], step[4], step[5]
		point.Parent = brook
	end
	brook.Parent = parent
	local rim = RUN[5]
	IslandFalls.Veil(parent, home:PointToWorldSpace(POOL.Middle * Vector3.new(1, 0, 1) + POOL.Way * rim[1] + Vector3.new(0, rim[2], 0)), home:VectorToWorldSpace(POOL.Way), 78, 1)
end

return IslandFalls
