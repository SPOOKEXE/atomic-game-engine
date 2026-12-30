--!strict
-- The brook of the large island: a pool on its top, a run to the rim, and a fall that the air tears to mist long before
-- it could land. `source/make.py` digs the bed, and its numbers are those of `POOL` here.
--
--   IslandFalls.Pour(folder, home)                     -- pool, run and fall, in the frame of the island "great"
--   IslandFalls.Veil(folder, rim, out, 40, 0.6)        -- only what is left of a fall seen from afar
local ReplicatedStorage = game:GetService("ReplicatedStorage")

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

-- Water in the air: strands that hang together at the rim, part on their way and are gone at the foot. V is seconds since
-- it left the rim, so a strand gets longer as it gets faster. U goes across.
local SHEET = [[
#include "engine/look"
#pragma parameter float lasts = 6   // seconds until nothing is left
#pragma parameter float full = 1
void Surface(SurfaceInput i, inout SurfaceOutput o) {
	float across = i.MeshUV.x, since = i.MeshUV.y, gone = clamp(since / lasts, 0.0, 1.0);
	float run = since - i.Time, sheet = i.Tint.r * 37.0;
	// It sways, more the further it has come.
	across += (LookNoise(vec3(since * 0.8, run * 0.5, sheet)) - 0.5) * 0.35 * gone;
	float strand = LookNoise(vec3(across * 9.0, run * 2.2, sheet)) * 0.5 + LookNoise(vec3(across * 24.0, run * 4.6, sheet + 5.0)) * 0.32 + LookNoise(vec3(across * 60.0, run * 9.0, sheet + 9.0)) * 0.18;
	// Bursts that went over the rim together.
	float burst = LookNoise(vec3(across * 3.0, run * 2.6, sheet + 20.0));
	float body = smoothstep(mix(0.38, 0.50, sqrt(gone)), mix(0.62, 0.74, gone), strand * 0.68 + burst * 0.32);
	float side = 1.0 - pow(abs(across * 2.0 - 1.0), 2.2);
	float ragged = smoothstep(0.1, 0.9, side + (strand - 0.5) * 2.4) * smoothstep(0.02, 0.3, side);
	o.Albedo = mix(vec3(0.42, 0.50, 0.56), vec3(0.95), smoothstep(0.3, 0.62, strand));
	// Drops send light on in every direction, so it is as bright from each side.
	o.Normal = normalize(vec3(0.0, 1.0, 0.0) + i.View * 0.7);
	o.Roughness = 0.9;
	o.Specular = 0.1;
	float there = clamp(body * ragged * full * (1.0 - smoothstep(0.15, 0.95, gone)) * mix(0.52, 0.4, gone), 0.0, 1.0);
	// Solid with holes, other ones in every frame, which the smoothing of the picture makes one veil of. So it has a
	// depth, and the sky and the mist know that it hangs before them.
	// Each pixel goes through all shares evenly from frame to frame, which leaves the least to smooth.
	float lot = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))) + 0.61803399 * mod(floor(i.Time * 60.0), 512.0) + sheet);
	if (there <= lot) discard;
	o.Alpha = 1.0;
}
]]

-- Metres a drop has fallen, and how far it went out, after so many seconds: free at first, and then as fast as the air
-- lets it.
local FREE, FASTEST = 1.3, 12.7
local function fallen(seconds: number): (number, number)
	local first = math.min(seconds, FREE)
	return 4.9 * first * first + FASTEST * (seconds - first), 1.9 * first + 0.45 * (seconds - first)
end

local function sheet(parent: Instance, from: Vector3, flat: Vector3, deep: number, full: number)
	local lasts = FREE + (deep - 8.3) / FASTEST
	local shader = ReplicatedStorage:FindFirstChild("IslandFall") :: ShaderScript?
	if shader == nil then
		local made = Instance.new("ShaderScript")
		made.Name = "IslandFall"
		made.Source = SHEET
		made.Parent = ReplicatedStorage
	end
	local aside = flat:Cross(Vector3.yAxis).Unit
	local ROWS, ACROSS = 60, 6
	-- One behind the other, each turned a little, so it is a body from every side.
	for layer, turned in { -0.5, 0.35, 1.15 } do
		local wide = (aside * math.cos(turned) + flat * math.sin(turned)).Unit
		local bytes, order = buffer.create((ROWS + 1) * (ACROSS + 1) * 32), buffer.create(ROWS * ACROSS * 48)
		local low, high = Vector3.one * math.huge, -Vector3.one * math.huge
		for row = 0, ROWS do
			local since = lasts * row / ROWS
			local down, out = fallen(since)
			local width = (1.25 * full + 0.2) * (1 + 3.4 * (row / ROWS)) * (if layer == 3 then math.min(0.35 + row / 20, 1) else 1)
			for column = 0, ACROSS do
				local at = flat * (out + (layer - 2) * 0.16) - Vector3.yAxis * down + wide * width * (column / ACROSS - 0.5)
				low, high = low:Min(at) :: any, high:Max(at) :: any
				for index, value in { at.X, at.Y, at.Z, flat.X, flat.Y, flat.Z, column / ACROSS, since } do
					buffer.writef32(bytes, (row * (ACROSS + 1) + column) * 32 + (index - 1) * 4, value)
				end
			end
		end
		for row = 0, ROWS - 1 do
			for column = 0, ACROSS - 1 do
				local a, o = row * (ACROSS + 1) + column, (row * ACROSS + column) * 48
				local b = a + ACROSS + 1
				-- Seen from both sides.
				for index, corner in { a, a + 1, b, a + 1, b + 1, b, a, b, a + 1, a + 1, b, b + 1 } do
					buffer.writeu32(order, o + (index - 1) * 4, corner)
				end
			end
		end
		local mesh = Instance.new("EditableMesh")
		mesh.Name = `Fall {layer}`
		mesh.Parent = ReplicatedStorage
		assert(mesh:SetGeometryFromBuffer({ VertexCount = (ROWS + 1) * (ACROSS + 1), IndexFormat = "u32", Stride = 32, Position = 0, Normal = 12, UV = 24 }, bytes, order), "a fall was refused")
		local material = Instance.new("Material")
		material.Shader = "IslandFall"
		material:SetMaterialParameter("lasts", lasts)
		material:SetMaterialParameter("full", if layer == 3 then 0.7 else 1)
		local part = Instance.new("MeshPart")
		part.Name = mesh.Name
		part.MeshId = mesh.ContentId
		part.Size = high - low
		part.Position = from + (low + high) / 2
		part.Anchored = true
		-- What the strands of this one are drawn from.
		part.Color = Color3.new(0.2 + 0.25 * layer, 1, 1)
		part.CastShadow = false
		part.CanCollide, part.CanQuery, part.CanTouch = false, false, false
		material.Parent = part
		part.Parent = parent
	end
end

-- What falls as strands and ends as mist, from a place on a rim.
--
-- @param out  Which way it leaves the rock.
-- @param deep Metres until nothing is left of it.
-- @param full 1 is a brook, less a trickle.
function IslandFalls.Veil(parent: Instance, from: Vector3, out: Vector3, deep: number, full: number)
	local flat = Vector3.new(out.X, 0, out.Z).Unit
	sheet(parent, from, flat, deep, full)
	local frame = CFrame.lookAlong(from, flat)
	-- The mist it leaves in the air, all along its way.
	local mist = source("Mist", frame - Vector3.new(0, deep * 0.5, 0) + flat * 4, Vector3.new(2.5, deep * 0.8, 2.5), parent)
	mist.Rate = 22 * full
	mist.Lifetime = NumberRange.new(2.5, 5)
	mist.Speed = NumberRange.new(3, 8)
	mist.SpreadAngle = Vector2.new(20, 20)
	mist.Drag = 0.6
	mist.Acceleration = Vector3.new(0.5, -1.6, 0.2)
	mist.Size = NumberSequence.new({ NumberSequenceKeypoint.new(0, 2, 0.7), NumberSequenceKeypoint.new(1, 8, 2.5) })
	mist.Transparency = NumberSequence.new({ NumberSequenceKeypoint.new(0, 1), NumberSequenceKeypoint.new(0.3, 0.88), NumberSequenceKeypoint.new(1, 1) })
end

function IslandFalls.Pour(parent: Instance, home: CFrame)
	local pool = water("Pool", Enum.WaterShape.Ellipse)
	pool.Size = Vector3.new(POOL.Radius * 2.16, 2, POOL.Radius * 2.16)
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
