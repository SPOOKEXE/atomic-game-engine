--!strict
-- The brook of the large island: a pool on its top, a run to the rim, and a fall that the air tears to mist long before
-- it could land. `source/make.py` digs the bed, and its numbers are those of `POOL` here.
--
--   IslandFalls.Pour(folder, home)                     -- pool, run and fall, in the frame of the island "great"
--   IslandFalls.Veil(folder, rim, out, 40, 0.6)        -- only what is left of a fall seen from afar
--   IslandFalls.Light(bright, shade)                   -- draws them, again after every change of the air
local Lighting = game:GetService("Lighting")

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
	body.Color = Color3.fromRGB(22, 44, 44)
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

-- Seconds a drop falls freely, and metres a second once the air holds it.
local FREE, FASTEST = 1.3, 12.7

-- Water in the air, a soft body along the way its drops take. Every pixel looks for where it passes nearest to that way,
-- so there is no sheet with edges, and rock and leaves stand before it or behind it as they should. It is laid over the
-- mist, for a surface that lets light through is lost under the passes of the sky.
local STREAM = [[
#pragma parameter vec4 bright = 1, 1, 1, 0
#pragma parameter vec4 shade = 0.6, 0.65, 0.7, 0

float Dot(vec2 p) {
	p = fract(p * vec2(0.1031, 0.1147));
	p += dot(p, p.yx + 33.33);
	return fract((p.x + p.y) * p.x * 17.0);
}
float Noise(vec2 p) {
	vec2 c = floor(p), f = fract(p);
	f = f * f * (3.0 - 2.0 * f);
	return mix(mix(Dot(c), Dot(c + vec2(1, 0)), f.x), mix(Dot(c + vec2(0, 1)), Dot(c + vec2(1, 1)), f.x), f.y);
}

// How far out and how far down a drop is after so many seconds.
vec2 Fallen(float since) {
	float first = min(since, FREE), rest = since - first;
	return vec2(1.9 * first + 0.45 * rest, 4.9 * first * first + FASTEST * rest);
}

// @param from Its place on the rim and the metres it falls.
// @param way  Where it goes, level, and how much water it is.
vec4 Stream(vec4 from, vec4 way, vec3 eye, vec3 ray, float ends, float time) {
	if (from.w <= 0.0) return vec4(0.0);
	float lasts = FREE + (from.w - 8.3) / FASTEST;
	// The nearest place, first among some and then between the best and its neighbours.
	float best = 1e9, since = 0.0, span = lasts / 14.0;
	for (int k = 0; k <= 14; ++k) {
		float s = span * float(k);
		vec2 f = Fallen(s);
		vec3 to = from.xyz + way.xyz * f.x - vec3(0.0, f.y, 0.0) - eye;
		float off = length(to - ray * max(dot(to, ray), 0.0));
		if (off < best) { best = off; since = s; }
	}
	if (best > 14.0) return vec4(0.0);
	vec3 to = vec3(0.0);
	for (int k = 0; k < 7; ++k) {
		span *= 0.5;
		float least = 1e9, chosen = since;
		for (int side = -1; side <= 1; ++side) {
			float s = clamp(since + span * float(side), 0.0, lasts);
			vec2 f = Fallen(s);
			vec3 at = from.xyz + way.xyz * f.x - vec3(0.0, f.y, 0.0) - eye;
			float off = length(at - ray * max(dot(at, ray), 0.0));
			if (off < least) { least = off; chosen = s; to = at; }
		}
		since = chosen;
	}
	float far = dot(to, ray), gone = since / lasts;
	if (far < 0.3) return vec4(0.0);
	vec3 off = ray * far - to;
	// Metres to the side of the middle, as seen.
	float aside = dot(off, normalize(cross(ray, vec3(0.0, 1.0, 0.0)) + vec3(1e-5)));
	aside += (Noise(vec2(since * 0.9 - time * 0.35, way.w * 9.0)) - 0.5) * 3.2 * gone;
	float wide = way.w * (0.46 + 2.7 * gone), run = since - time;
	// Off its ends there is nothing.
	float past = length(off - dot(off, vec3(0.0, 1.0, 0.0)) * vec3(0.0, 1.0, 0.0));
	float body = exp(-1.5 * (aside * aside) / (wide * wide)) * (1.0 - smoothstep(0.15, 0.6, length(off) - past));
	// Strands that came over the rim together. What is finer than a pixel is left out.
	float pixel = far * 0.0011, salt = way.w * 40.0;
	float strands = 0.5 + (Noise(vec2(aside * 2.2 / (0.6 + gone), run * 2.2 + salt)) - 0.5) * 0.9
		+ (Noise(vec2(aside * 6.0 / (0.6 + gone) + 9.0, run * 5.0 + salt)) - 0.5) * 0.6 * (1.0 - smoothstep(0.05, 0.16, pixel))
		+ (Noise(vec2(aside * 17.0 / (0.6 + gone) + 5.0, run * 9.0 + salt)) - 0.5) * 0.45 * (1.0 - smoothstep(0.02, 0.06, pixel));
	float there = smoothstep(0.0, 1.0, body * 1.25 - 0.28 * (1.0 - body) + (strands - 0.5) * mix(0.9, 1.5, gone));
	there *= mix(0.82, 0.5, smoothstep(0.0, 0.5, gone)) * (1.0 - smoothstep(0.35, 1.0, gone)) * smoothstep(0.0, 0.06, since + 0.02);
	there *= smoothstep(-0.25, 0.35, ends - far) * exp(-far / 1100.0) * smoothstep(0.02, 0.2, body);
	return vec4(mix(shade.rgb, bright.rgb, smoothstep(0.25, 0.75, strands + 0.25 * gone)), there);
}

vec4 Before(vec4 sum, vec4 next) {
	return sum + vec4(next.rgb, 1.0) * next.a * (1.0 - sum.a);
}

vec4 Pass(PassInput i) {
	vec3 eye = CameraPosition(), ray = CameraRay(i.UV);
	float ends = IsSky(i.UV) ? 1e6 : i.Depth / max(dot(ray, CameraRay(vec2(0.5))), 0.2);
	vec4 sum = vec4(0.0);
//STREAMS
	return vec4(sum.a > 0.0001 ? sum.rgb / sum.a : vec3(0.0), sum.a);
}
]]

-- One line of the program for each fall. They stand still, so their places are written into it.
local streams = {} :: { string }
local function drawn(): RenderPass
	local found = Lighting:FindFirstChild("IslandStream")
	if found ~= nil then
		return found :: RenderPass
	end
	local source = STREAM
	source = string.gsub(source, "//STREAMS", table.concat(streams, "\n"))
	source = string.gsub(source, "FREE", string.format("%.2f", FREE))
	source = string.gsub(source, "FASTEST", string.format("%.2f", FASTEST))
	local shader = Instance.new("ShaderScript")
	shader.Name = "IslandStreamShader"
	shader.Source = source
	shader.Parent = Lighting
	local made = Instance.new("RenderPass")
	made.Name = "IslandStream"
	made.Shader = shader.Name
	made.Stage = Enum.PassStage.Transparent
	-- After the mist.
	made.Order = 7
	made.Parent = Lighting
	return made
end

-- The light on all falls, linear: where they are thick, and between their strands. It draws them too, so call it once
-- all have been made and after every change of the air.
function IslandFalls.Light(bright: Color3, shade: Color3)
	local pass = drawn()
	pass:SetMaterialParameter("bright", Rect.new(bright.R, bright.G, bright.B, 0))
	pass:SetMaterialParameter("shade", Rect.new(shade.R, shade.G, shade.B, 0))
end

-- What falls as strands and ends as mist, from a place on a rim.
--
-- @param out  Which way it leaves the rock.
-- @param deep Metres until nothing is left of it.
-- @param full 1 is a brook, less a trickle.
function IslandFalls.Veil(parent: Instance, from: Vector3, out: Vector3, deep: number, full: number)
	local flat = Vector3.new(out.X, 0, out.Z).Unit
	table.insert(streams, string.format("	sum = Before(sum, Stream(vec4(%.3f, %.3f, %.3f, %.2f), vec4(%.4f, 0.0, %.4f, %.2f), eye, ray, ends, i.Time));", from.X, from.Y, from.Z, deep, flat.X, flat.Z, full))
	local frame = CFrame.lookAlong(from, flat)
	-- The mist it leaves in the air, all along its way.
	local mist = source("Fall mist", frame - Vector3.new(0, deep * 0.5, 0) + flat * 4, Vector3.new(2.5, deep * 0.8, 2.5), parent)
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
